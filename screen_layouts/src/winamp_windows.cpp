#include "winamp_windows.h"

#include "layouts.h"
#include "text_util.h"

#include <wa_ipc.h>

#include <algorithm>
#include <iterator>

namespace layouts {

namespace {

// An embed frame: the library, a visualizer, a browser window...
constexpr std::wstring_view kFrameClass = L"Winamp Gen";
constexpr int kToggleDoubleSize = 40165; // WINAMP_OPTIONS_DSIZE, from Winamp's menu
constexpr int kSingleWidth = 275;        // the main window and the equalizer, when not at double size
constexpr int kShadedHeight = 14;        // a window rolled up into its title bar

// Where a window is taken hold of to drag it, from its top left corner: on the title bar,
// left of its text, where no window of Winamp's has a button, rolled up or not.
constexpr POINT kGrab{40, 1};
// How far in from a sizable window's bottom right corner its grip is taken hold of.
constexpr int kGripInset = 5;
// A window that isn't where it was put is put there again, this often at most. A change can
// be taken by something else once: Jump to File Extra does that with a frame's width, and
// the playlist editor lets the first drag after Winamp starts go by.
constexpr int kAttempts = 3;

std::vector<RECT> g_pretendMonitors;

[[nodiscard]] LRESULT Ipc(HWND winamp, WPARAM wParam, LPARAM command) noexcept {
    return ::SendMessageW(winamp, WM_WA_IPC, wParam, command);
}

[[nodiscard]] RECT RectOf(HWND window) noexcept {
    RECT rect{};
    ::GetWindowRect(window, &rect);
    return rect;
}

[[nodiscard]] constexpr LONG Width(const RECT& rect) noexcept {
    return rect.right - rect.left;
}

[[nodiscard]] constexpr LONG Height(const RECT& rect) noexcept {
    return rect.bottom - rect.top;
}

// A modern skin takes Winamp's windows into windows of its own.
[[nodiscard]] bool IsTopLevel(HWND window) noexcept {
    return ::GetAncestor(window, GA_PARENT) == ::GetDesktopWindow();
}

[[nodiscard]] bool HasPlace(HWND window) noexcept {
    return !::IsIconic(window) && !::IsZoomed(window);
}

[[nodiscard]] std::wstring ClassOf(HWND window) {
    wchar_t name[64];
    const int length = ::GetClassNameW(window, name, static_cast<int>(std::size(name)));
    return std::wstring(name, static_cast<std::size_t>(std::max(length, 0)));
}

[[nodiscard]] std::wstring TitleOf(HWND window) {
    wchar_t title[128];
    const int length = ::GetWindowTextW(window, title, static_cast<int>(std::size(title)));
    return std::wstring(title, static_cast<std::size_t>(std::max(length, 0)));
}

// A frame is known by the GUID its plugin gave it, or else by its title.
[[nodiscard]] std::wstring FrameName(HWND frame) {
    auto* const state = reinterpret_cast<embedWindowState*>(::GetWindowLongPtrW(frame, GWLP_USERDATA));
    if (state && state->me == frame && (state->flags & EMBED_FLAGS_GUID)) {
        // As a GUID is written: {6B0EDF80-C9A5-11D3-9F26-00C04F39FFC6} is the library's.
        const GUID& id = GET_EMBED_GUID(state);
        const auto hex = [](unsigned long value, std::size_t digits) { return exodium::ToHex(value, digits, true); };
        std::wstring name = L"frame {" + hex(id.Data1, 8) + L'-' + hex(id.Data2, 4) + L'-' + hex(id.Data3, 4) + L'-';
        for (std::size_t i = 0; i < std::size(id.Data4); ++i) {
            if (i == 2) name += L'-';
            name += hex(id.Data4[i], 2);
        }
        return name + L'}';
    }
    const std::wstring title = CleanName(TitleOf(frame));
    return title.empty() ? title : L"frame " + title;
}

// Winamp snaps a dragged window to the others and to the screen's edges, and takes the windows
// docked to the main window along with it, unless Shift is held. With snapping turned off in
// its preferences it is the other way round.
[[nodiscard]] bool SnapsWindows(HWND winamp) {
    const auto* ini = reinterpret_cast<const wchar_t*>(Ipc(winamp, 0, IPC_GETINIFILEW));
    return !ini || ::GetPrivateProfileIntW(L"Winamp", L"snap", 1, ini) != 0;
}

// The mouse pressed on a window at one point of it, moved to another and let go.
void Drag(HWND window, POINT from, POINT to, bool shift) noexcept {
    const WPARAM keys = shift ? MK_SHIFT : 0;
    const auto at = [](POINT point) { return MAKELPARAM(static_cast<WORD>(point.x), static_cast<WORD>(point.y)); };
    ::SendMessageW(window, WM_LBUTTONDOWN, keys | MK_LBUTTON, at(from));
    ::SendMessageW(window, WM_MOUSEMOVE, keys | MK_LBUTTON, at(to));
    ::SendMessageW(window, WM_LBUTTONUP, keys, at(to));
}

// The main window and the equalizer halve the mouse's coordinates while they are drawn at
// double size, which the equalizer can be set not to follow.
[[nodiscard]] int MouseScale(Kind kind, const RECT& now) noexcept {
    return (kind == Kind::Main || kind == Kind::Equalizer) && Width(now) > kSingleWidth ? 2 : 1;
}

[[nodiscard]] bool IsSizable(Kind kind) noexcept {
    return kind == Kind::Playlist || kind == Kind::Video || kind == Kind::Frame;
}

// Winamp sizes the playlist editor and the video window from the grip in their corner, and
// keeps their sizes as it keeps their places; a frame's size it takes from the frame.
void Resize(const Window& window, const RECT& now, const RECT& place) noexcept {
    if (window.kind == Kind::Frame) {
        ::SetWindowPos(window.handle, nullptr, 0, 0, Width(place), Height(place),
                       SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        return;
    }
    Drag(window.handle, {Width(now) - kGripInset, Height(now) - kGripInset},
         {Width(place) - kGripInset, Height(place) - kGripInset}, false);
}

} // namespace

std::vector<Window> FindWindows(HWND winamp) {
    std::vector<Window> found;
    const auto add = [&found](HWND handle, Kind kind, std::wstring name, bool hasPlace) {
        found.push_back({handle, kind, std::move(name), RectOf(handle), hasPlace});
    };
    // The main window, closed from Winamp's menu, is still there, put away far off the screen.
    add(winamp, Kind::Main, L"main", HasPlace(winamp) && Ipc(winamp, 0, IPC_ISMAINWNDVISIBLE) != 0);

    const std::pair<WPARAM, std::pair<Kind, const wchar_t*>> own[] = {
        {IPC_GETWND_EQ, {Kind::Equalizer, L"eq"}},
        {IPC_GETWND_PE, {Kind::Playlist, L"pe"}},
        {IPC_GETWND_VIDEO, {Kind::Video, L"video"}},
    };
    for (const auto& [which, what] : own) {
        const HWND handle = reinterpret_cast<HWND>(Ipc(winamp, which, IPC_GETWND));
        if (!handle) continue;
        if (!IsTopLevel(handle)) return {};
        add(handle, what.first, what.second, HasPlace(handle));
    }

    std::vector<HWND> frames;
    ::EnumThreadWindows(
        ::GetWindowThreadProcessId(winamp, nullptr),
        [](HWND window, LPARAM list) -> BOOL {
            if (ClassOf(window) == kFrameClass) reinterpret_cast<std::vector<HWND>*>(list)->push_back(window);
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&frames));
    for (const HWND frame : frames) {
        std::wstring name = ::GetWindow(frame, GW_OWNER) == winamp ? FrameName(frame) : std::wstring();
        // Two frames of one name can't be told apart the next time: only the first has it.
        if (std::ranges::any_of(found, [&name](const Window& other) { return other.name == name; })) name.clear();
        add(frame, Kind::Frame, std::move(name), HasPlace(frame));
    }
    return found;
}

bool IsDoubleSize(HWND winamp) {
    return Ipc(winamp, 0, IPC_ISDOUBLESIZE) != 0;
}

void SetDoubleSize(HWND winamp, bool on) {
    if (IsDoubleSize(winamp) != on) ::SendMessageW(winamp, WM_COMMAND, kToggleDoubleSize, 0);
}

bool PutWindow(HWND winamp, const Window& window, const RECT& place) {
    const HWND handle = window.handle;
    const bool shift = SnapsWindows(winamp); // to the place itself, and nothing else along

    // A rolled up window has no height of its own to give or take.
    const auto sizesTo = [&](const RECT& now) {
        return IsSizable(window.kind) && Height(now) != kShadedHeight && Height(place) != kShadedHeight;
    };
    const auto isThere = [&](const RECT& now) {
        const bool sameSize = Width(now) == Width(place) && Height(now) == Height(place);
        return now.left == place.left && now.top == place.top && (sameSize || !sizesTo(now));
    };

    for (int attempt = 0; attempt < kAttempts; ++attempt) {
        RECT now = RectOf(handle);
        if (isThere(now)) return true;
        if (sizesTo(now) && (Width(now) != Width(place) || Height(now) != Height(place))) {
            Resize(window, now, place);
            now = RectOf(handle);
        }
        if (now.left == place.left && now.top == place.top) continue;
        const int scale = MouseScale(window.kind, now);
        const POINT grab{kGrab.x * scale, kGrab.y * scale};
        Drag(handle, grab, {grab.x + (place.left - now.left) * scale, grab.y + (place.top - now.top) * scale}, shift);
    }
    return isThere(RectOf(handle));
}

std::vector<RECT> Monitors() {
    if (!g_pretendMonitors.empty()) return g_pretendMonitors;
    std::vector<RECT> found;
    ::EnumDisplayMonitors(
        nullptr, nullptr,
        [](HMONITOR, HDC, LPRECT rect, LPARAM list) -> BOOL {
            reinterpret_cast<std::vector<RECT>*>(list)->push_back(*rect);
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&found));
    return found;
}

RECT ScreenFor(const RECT& place) {
    if (!g_pretendMonitors.empty()) {
        // The one the window's middle is on, or nearest to.
        const POINT middle{(place.left + place.right) / 2, (place.top + place.bottom) / 2};
        const auto apart = [&middle](const RECT& monitor) {
            const LONG across = std::max<LONG>({monitor.left - middle.x, middle.x - monitor.right, 0});
            const LONG down = std::max<LONG>({monitor.top - middle.y, middle.y - monitor.bottom, 0});
            return across + down;
        };
        return *std::ranges::min_element(g_pretendMonitors, {}, apart);
    }
    MONITORINFO monitor{.cbSize = sizeof(monitor)};
    ::GetMonitorInfoW(::MonitorFromRect(&place, MONITOR_DEFAULTTONEAREST), &monitor);
    return monitor.rcWork;
}

void PretendMonitors(std::vector<RECT> monitors) {
    g_pretendMonitors = std::move(monitors);
}

} // namespace layouts
