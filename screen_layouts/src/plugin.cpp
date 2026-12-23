// gen_screen_layouts: Winamp's windows where they were last left on each screen.
//
// Winamp keeps one place for each of its windows. When the screen gets smaller, as when a
// 4K desktop is used from a laptop over Parsec at 1080p, Winamp moves every window that is
// off the screen to within ten pixels of its edge, and those are the places it keeps when it
// exits: the arrangement made on the large screen is gone, and the one made on the small
// screen goes the same way the next time.
//
// This plugin keeps an arrangement for each arrangement of screens (layouts.h): where each
// window is, how large, and whether Winamp is in double size. It looks twice a second. While
// the screens stay as they are, where the windows are now is what is kept for those screens.
// Once the screens have changed, while Winamp ran or since it last did, each window is put
// where it was last left on the screens there are now, and one that was never on them is
// brought onto them if it hangs off (FitOntoScreen). Hidden windows are put there too, for
// when they are shown; one that is minimized or maximized at the time, once it is neither.
#include "layouts.h"
#include "text_util.h"
#include "winamp_windows.h"

#include <windows.h>

#include <gen.h>
#include <wa_ipc.h>

#include <algorithm>
#include <filesystem>
#include <iterator>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace layouts {

namespace {

int __cdecl Init();
void __cdecl Config();
void __cdecl Quit();

char g_description[] = "Screen Layouts v1.0";
winampGeneralPurposePlugin g_plugin{
    .version = GPPHDR_VER,
    .description = g_description,
    .init = Init,
    .config = Config,
    .quit = Quit,
};

constexpr wchar_t kHostClass[] = L"ScreenLayoutsHost";
constexpr UINT_PTR kLookTimer = 1;
constexpr UINT kLookEveryMs = 500;
// A change is written once nothing more has changed for this many looks: two seconds.
constexpr int kLooksBeforeSaving = 4;
constexpr ULONG_PTR kTestCopyData = 0x534C5431; // 'SLT1': the test script's commands

HWND g_host = nullptr; // the plugin's own window (message-only), for its timer
std::filesystem::path g_file;
Store g_store;
bool g_looked = false;     // whether the windows have been looked at since Winamp started
std::wstring g_seen;       // the screens at the last look
std::wstring g_cameFrom;   // the screens the windows were arranged for before the ones there are now
std::set<HWND> g_arranged; // the windows that are arranged for the screens there are now
// The places of windows without a name, which last as long as the window: by its screens.
std::map<HWND, std::map<std::wstring, RECT, std::less<>>> g_nameless;
int g_looksSinceChange = -1; // -1: nothing to write

void Changed() noexcept {
    g_looksSinceChange = 0;
}

void Save() {
    g_looksSinceChange = -1;
    exodium::WriteTextFile(g_file, SerializeLayouts(g_store));
}

// Where a window was last left on some screens, if it ever was on them.
[[nodiscard]] const RECT* PlaceOn(const Window& window, std::wstring_view screens) {
    if (window.name.empty()) {
        const auto places = g_nameless.find(window.handle);
        if (places == g_nameless.end()) return nullptr;
        const auto place = places->second.find(screens);
        return place == places->second.end() ? nullptr : &place->second;
    }
    const auto layout = g_store.layouts.find(screens);
    if (layout == g_store.layouts.end()) return nullptr;
    const auto place = layout->second.places.find(window.name);
    return place == layout->second.places.end() ? nullptr : &place->second;
}

void Remember(const Window& window, const std::wstring& screens) {
    if (window.name.empty()) {
        g_nameless[window.handle][screens] = window.place;
        return;
    }
    RECT& kept = g_store.layouts[screens].places[window.name];
    if (::EqualRect(&kept, &window.place)) return;
    kept = window.place;
    Changed();
}

// Puts windows that aren't arranged for the screens yet where they belong on them.
void Arrange(const std::vector<Window>& arriving, const std::wstring& screens) {
    for (const Window& window : arriving) {
        RECT place{};
        if (const RECT* kept = PlaceOn(window, screens)) {
            place = *kept;
        } else {
            // Never on these screens: from where it was on the ones before, which is where it
            // still would be had Winamp not moved it since, onto these if it hangs off them.
            const RECT* before = g_cameFrom.empty() ? nullptr : PlaceOn(window, g_cameFrom);
            const RECT from = before ? *before : window.place;
            place = FitOntoScreen(from, window.kind == Kind::Frame, ScreenFor(from));
        }
        PutWindow(g_plugin.hwndParent, window, place);
        g_arranged.insert(window.handle);
    }
}

void Look() {
    const HWND winamp = g_plugin.hwndParent;
    // Not while the mouse is held on one of Winamp's windows: a window being dragged is on its
    // way, and putting another somewhere would take the mouse from it.
    if (::GetCapture()) return;
    const std::wstring screens = ScreensName(Monitors());
    // Screens that have only just changed are left to settle, and Winamp to its own moving of
    // windows for them, which comes a quarter of a second after.
    if (screens.empty() || screens != std::exchange(g_seen, screens)) return;

    std::vector<Window> windows = FindWindows(winamp);
    if (windows.empty()) return;
    const auto isThere = [&windows](HWND handle) {
        return std::ranges::any_of(windows, [handle](const Window& window) { return window.handle == handle; });
    };
    std::erase_if(g_arranged, [&](HWND handle) { return !isThere(handle); });
    std::erase_if(g_nameless, [&](const auto& places) { return !isThere(places.first); });

    if (screens != g_store.arrangedFor) {
        g_cameFrom = std::exchange(g_store.arrangedFor, screens);
        g_arranged.clear();
        Changed();
        const auto layout = g_store.layouts.find(screens);
        if (layout != g_store.layouts.end() && layout->second.doubleSize != IsDoubleSize(winamp)) {
            SetDoubleSize(winamp, layout->second.doubleSize);
            windows = FindWindows(winamp);
        }
    } else if (!g_looked) {
        // Winamp has just put its windows where it kept them, on the screens it kept them for.
        for (const Window& window : windows) {
            if (window.hasPlace) g_arranged.insert(window.handle);
        }
    }
    g_looked = true;

    std::vector<Window> arriving;
    std::ranges::copy_if(windows, std::back_inserter(arriving),
                         [](const Window& window) { return window.hasPlace && !g_arranged.contains(window.handle); });
    if (!arriving.empty()) {
        Arrange(arriving, screens);
        windows = FindWindows(winamp);
    }

    for (const Window& window : windows) {
        if (window.hasPlace && g_arranged.contains(window.handle)) Remember(window, screens);
    }
    if (Layout& layout = g_store.layouts[screens]; layout.doubleSize != IsDoubleSize(winamp)) {
        layout.doubleSize = !layout.doubleSize;
        Changed();
    }
    if (g_looksSinceChange >= 0 && ++g_looksSinceChange > kLooksBeforeSaving) Save();
}

// ---- The test script's commands (tools\screen-layouts-test.ps1), which can't change the real
// screen: a verb and what it takes, with tabs between them.

LRESULT TestCommand(std::wstring_view text) {
    const std::vector<std::wstring_view> parts = exodium::SplitColumns(text);
    const auto number = [&parts](std::size_t i) {
        return i < parts.size() ? exodium::ParseNumber<int>(parts[i]).value_or(0) : 0;
    };
    if (parts.empty()) return 0;
    const std::wstring_view verb = parts[0];
    if (verb == L"look") { // as the timer does
        Look();
        return 1;
    }
    if (verb == L"save") {
        Save();
        return 1;
    }
    if (verb == L"screens") { // one monitor of this size from now on; without a size, the real ones
        PretendMonitors(parts.size() >= 3 ? std::vector<RECT>{{0, 0, number(1), number(2)}} : std::vector<RECT>());
        return 1;
    }
    if (verb == L"put" && parts.size() >= 6) { // a window, by its handle, at a place
        const HWND handle = reinterpret_cast<HWND>(static_cast<INT_PTR>(number(1)));
        for (const Window& window : FindWindows(g_plugin.hwndParent)) {
            if (window.handle == handle) {
                return PutWindow(g_plugin.hwndParent, window, {number(2), number(3), number(4), number(5)});
            }
        }
        return 0;
    }
    if (verb == L"dump" && parts.size() >= 2) { // what the plugin sees, into a file, as a layout is kept
        std::wstring out = L"screens\t" + ScreensName(Monitors());
        out += IsDoubleSize(g_plugin.hwndParent) ? L"\tdouble\n" : L"\tsingle\n";
        for (const Window& window : FindWindows(g_plugin.hwndParent)) {
            out.append(L"window\t").append(std::to_wstring(reinterpret_cast<INT_PTR>(window.handle)));
            out.append(1, L'\t').append(window.name).append(window.hasPlace ? L"\t1" : L"\t0");
            for (const LONG edge : {window.place.left, window.place.top, window.place.right, window.place.bottom}) {
                out.append(1, L'\t').append(std::to_wstring(edge));
            }
            out.append(1, L'\n');
        }
        return exodium::WriteTextFile(std::filesystem::path(parts[1]), out);
    }
    return 0;
}

// ---- The plugin's own window

LRESULT CALLBACK HostProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
    case WM_TIMER:
        if (wParam == kLookTimer) Look();
        return 0;
    case WM_COPYDATA: {
        const auto* data = reinterpret_cast<const COPYDATASTRUCT*>(lParam);
        if (!data || data->dwData != kTestCopyData || !data->lpData) return 0;
        return TestCommand(
            std::wstring_view(static_cast<const wchar_t*>(data->lpData), data->cbData / sizeof(wchar_t)));
    }
    default:
        return ::DefWindowProcW(window, message, wParam, lParam);
    }
}

int __cdecl Init() {
    const auto* settings =
        reinterpret_cast<const wchar_t*>(::SendMessageW(g_plugin.hwndParent, WM_WA_IPC, 0, IPC_GETINIDIRECTORYW));
    if (!settings) return GEN_INIT_FAILURE;
    const std::filesystem::path plugins = std::filesystem::path(settings) / L"Plugins";
    ::CreateDirectoryW(plugins.c_str(), nullptr);
    g_file = plugins / L"screen_layouts.txt";
    if (const auto text = exodium::ReadTextFile(g_file)) g_store = ParseLayouts(*text);

    WNDCLASSEXW windowClass{sizeof(windowClass)};
    windowClass.lpfnWndProc = HostProc;
    windowClass.hInstance = g_plugin.hDllInstance;
    windowClass.lpszClassName = kHostClass;
    ::RegisterClassExW(&windowClass);
    g_host =
        ::CreateWindowExW(0, kHostClass, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, g_plugin.hDllInstance, nullptr);
    if (!g_host) return GEN_INIT_FAILURE;
    ::SetTimer(g_host, kLookTimer, kLookEveryMs, nullptr);
    return GEN_INIT_SUCCESS;
}

void __cdecl Config() {
    // Nothing to set: the layouts make themselves.
}

void __cdecl Quit() {
    if (g_host) ::DestroyWindow(g_host);
    g_host = nullptr;
    ::UnregisterClassW(kHostClass, g_plugin.hDllInstance);
    if (g_looksSinceChange >= 0) Save();
}

} // namespace

} // namespace layouts

extern "C" __declspec(dllexport) winampGeneralPurposePlugin* __cdecl winampGetGeneralPurposePlugin() {
    return &layouts::g_plugin;
}
