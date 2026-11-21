// Claude Code's window and tabs. Its browser tools (tools\exodium_mcp.mjs) open a tab on
// kToolStartPage for every page an agent works in, so its tabs are known from the start,
// and these things set them apart:
//
// - They are gathered in one window, Claude's, whichever session and agent they are for,
//   rather than a window each all over the screen. The window is made for the first of
//   them and goes with the last.
// - It comes up without the keyboard, behind every other window (but in front of the
//   desktop). A session may open a tab at any moment, and it would otherwise take over
//   from whatever the user is doing. The user can bring it forward from the taskbar.
// - Their pages go on drawing while their tab is out of view (StaysDrawn). The tools take
//   pictures of a page and click in it wherever its tab is, and several agents work at
//   once, each in its own; a page that is hidden draws nothing and answers neither.
// - They go when their session does. The tools give their process's id in the start
//   page's address, and the session's tabs, the pages theirs opened included, are closed
//   once that process has ended, however it ended. The tools close them sooner, as each
//   agent finishes.
// - A tab an agent is working in right now shows Claude's mark lit, so that the user knows
//   to leave it alone, and one of Claude's that no agent is in shows it dim. That goes for
//   a tab of the user's that Claude was pointed at too. The tools say which those are, in
//   a file: see FollowClaudeTabsInUse.
#include "browser.h"

#include "embed_frame.h"
#include "json_reader.h"
#include "text_util.h"

#include <algorithm>
#include <fstream>
#include <iterator>
#include <system_error>

namespace exodium {

namespace {

// Posted to Winamp's main window, from the thread pool, when a session's process ends.
UINT SessionEndedMessage() {
    static const UINT message = ::RegisterWindowMessageW(L"Exodium.ClaudeSessionEnded");
    return message;
}

void CALLBACK OnProcessEnded(void* pid, BOOLEAN) {
    ::PostMessageW(g_app.winamp, SessionEndedMessage(), reinterpret_cast<WPARAM>(pid), 0);
}

void Unwatch(App::ClaudeSession& session) {
    // Waits for a call of OnProcessEnded under way, so that none comes after this.
    if (session.wait) ::UnregisterWaitEx(session.wait, INVALID_HANDLE_VALUE);
    if (session.process) ::CloseHandle(session.process);
    session = {};
}

// The desktop's own windows, which lie under all the others: the shell's, and the WorkerW
// windows that hold the wallpaper and the icons just above it.
[[nodiscard]] bool IsDesktopWindow(HWND hwnd) {
    wchar_t name[16] = {};
    ::GetClassNameW(hwnd, name, static_cast<int>(std::size(name)));
    return hwnd == ::GetShellWindow() || std::wstring_view(name) == L"WorkerW";
}

// What a window put at the back goes in behind: the window just above the desktop's,
// which may be that window itself. Behind the desktop it would never be seen. Without a
// desktop, as on a desktop of its own, the very back.
[[nodiscard]] HWND InFrontOfTheDesktop() {
    const HWND shell = ::GetShellWindow();
    if (!shell) return HWND_BOTTOM;
    HWND desktop = shell;
    for (HWND above = ::GetWindow(shell, GW_HWNDPREV); above && IsDesktopWindow(above);
         above = ::GetWindow(above, GW_HWNDPREV)) {
        desktop = above;
    }
    const HWND after = ::GetWindow(desktop, GW_HWNDPREV);
    return after ? after : HWND_TOP; // nothing but the desktop: in front of it is the top
}

// ---- the tabs in use ----

// Claude's tools say which pages their agents are working in with a file for each session,
// named after the tools' process: <pid>.json in this folder, which is the debugging port's
// own so that two Winamps don't hear each other's. It holds the pages' DevTools target ids
// and for how many seconds from when it was written that holds, unless it is written
// again first:
//
//     {"for": 360, "targets": ["8F0C...", "41AA..."]}
//
// A file rather than a message, because nothing a page can do writes one: a page that
// could say "Claude is working here" could keep the user's hands off itself.
[[nodiscard]] std::filesystem::path InUseDir() {
    std::error_code error;
    const std::filesystem::path temp = std::filesystem::temp_directory_path(error);
    if (error) return {};
    return temp / L"exodium-mcp" / (L"in-use-" + std::to_wstring(g_app.debuggingPort));
}

constexpr int kMostInUseSeconds = 60 * 60;       // no file is believed for longer than this
constexpr std::uintmax_t kMostInUseBytes = 65536; // nor read if it is larger

HANDLE g_inUseChanges = INVALID_HANDLE_VALUE; // signalled when the folder's files change
HANDLE g_inUseWait = nullptr;                 // the thread pool's wait for that

// Posted to Winamp's main window, from the thread pool, when the folder has changed.
UINT TabsInUseMessage() {
    static const UINT message = ::RegisterWindowMessageW(L"Exodium.ClaudeTabsInUse");
    return message;
}

void CALLBACK OnInUseChanged(void*, BOOLEAN) {
    ::PostMessageW(g_app.winamp, TabsInUseMessage(), 0, 0);
}

// Waits for the folder's next change. Once for each: the wait is set again from Winamp's
// thread, after the change has been heard of, so changes can't pile up unheard.
void WaitForInUseChange() {
    if (g_inUseWait) ::UnregisterWaitEx(std::exchange(g_inUseWait, nullptr), INVALID_HANDLE_VALUE);
    if (g_inUseChanges == INVALID_HANDLE_VALUE) return;
    ::RegisterWaitForSingleObject(&g_inUseWait, g_inUseChanges, OnInUseChanged, nullptr, INFINITE,
                                  WT_EXECUTEONLYONCE);
}

[[nodiscard]] bool IsRunning(std::uint32_t pid) noexcept {
    const HANDLE process = ::OpenProcess(SYNCHRONIZE, FALSE, pid);
    if (!process) return ::GetLastError() == ERROR_ACCESS_DENIED; // there, but not ours to wait on
    const bool running = ::WaitForSingleObject(process, 0) == WAIT_TIMEOUT;
    ::CloseHandle(process);
    return running;
}

// How long ago a file was written, in milliseconds; nothing if that can't be told.
[[nodiscard]] std::optional<ULONGLONG> AgeOf(const std::filesystem::path& file) noexcept {
    WIN32_FILE_ATTRIBUTE_DATA data{};
    if (!::GetFileAttributesExW(file.c_str(), GetFileExInfoStandard, &data)) return std::nullopt;
    FILETIME nowTime{};
    ::GetSystemTimeAsFileTime(&nowTime);
    const auto ticks = [](const FILETIME& time) {
        return (static_cast<ULONGLONG>(time.dwHighDateTime) << 32) | time.dwLowDateTime;
    };
    const ULONGLONG now = ticks(nowTime), written = ticks(data.ftLastWriteTime);
    return now > written ? (now - written) / 10000 : 0; // from hundreds of nanoseconds
}

// What one session's file says: its pages in use, and for how many seconds from when it
// was written. Nothing for a file that isn't as the tools write it.
struct InUseFile {
    int seconds = 0;
    std::vector<std::wstring> targets;
};
[[nodiscard]] std::optional<InUseFile> ReadInUseFile(const std::filesystem::path& path) {
    std::error_code error;
    if (std::filesystem::file_size(path, error) > kMostInUseBytes || error) return std::nullopt;
    std::ifstream file(path, std::ios::binary);
    const std::string bytes{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
    const std::wstring text = FromUtf8(bytes);

    InUseFile said;
    JsonReader reader(text);
    const bool read = reader.AtObject() && reader.Object([&](const std::wstring& key) {
        if (key == L"for") {
            const std::optional<int> seconds = reader.Integer();
            if (seconds) said.seconds = *seconds;
            return seconds.has_value();
        }
        if (key == L"targets") {
            return reader.Array([&] {
                std::optional<std::wstring> target = reader.String();
                if (target) said.targets.push_back(std::move(*target));
                return target.has_value();
            });
        }
        return reader.Skip();
    });
    if (!read) return std::nullopt;
    said.seconds = std::clamp(said.seconds, 0, kMostInUseSeconds);
    return said;
}

// A tab's mark comes or goes. Its button is drawn again, and its page is put where it
// goes on drawing out of view, or is hidden there after all, as StaysDrawn now says.
void SetClaudeUsing(BrowserWindow& win, Tab& tab, ULONGLONG until) {
    const bool was = tab.claudeUsingUntil != 0, is = until != 0;
    tab.claudeUsingUntil = until;
    if (was == is) return;
    if (tab.button) ::InvalidateRect(tab.button.get(), nullptr, FALSE);
    if (is) StartTabSpinners(win); // the mark pulses by that timer, which also sees its time out
    const bool inView = ActiveTab(win) == &tab && !win.minimized;
    if (!inView && !win.isFullscreen) PutWebViewOutOfView(win, tab);
}

// Gives every tab the mark App::claudeTabsInUse has for it, or takes it away.
void ApplyTabsInUse() {
    const ULONGLONG now = ::GetTickCount64();
    for (const auto& win : g_app.windows) {
        for (Tab& tab : win->tabs) {
            const auto found = tab.targetId.empty() ? g_app.claudeTabsInUse.end()
                                                    : g_app.claudeTabsInUse.find(tab.targetId);
            const bool inUse = found != g_app.claudeTabsInUse.end() && found->second > now;
            SetClaudeUsing(*win, tab, inUse ? found->second : 0);
        }
    }
}

// Reads every session's file afresh. A session that has ended says nothing any more,
// and its file goes.
void ReadTabsInUse() {
    g_app.claudeTabsInUse.clear();
    const std::filesystem::path dir = InUseDir();
    std::error_code error;
    const ULONGLONG now = ::GetTickCount64();
    for (const auto& entry : std::filesystem::directory_iterator(dir, error)) {
        const std::filesystem::path& path = entry.path();
        if (path.extension() != L".json") continue;
        const std::optional<std::uint32_t> pid = ParseNumber<std::uint32_t>(path.stem().wstring());
        if (!pid || *pid == 0) continue;
        if (!IsRunning(*pid)) {
            std::error_code ignored;
            std::filesystem::remove(path, ignored);
            continue;
        }
        const std::optional<InUseFile> said = ReadInUseFile(path);
        const std::optional<ULONGLONG> age = AgeOf(path);
        if (!said || !age) continue;
        // Heard of again when the session ends, which is when its file is looked at again.
        WatchClaudeSession(*pid);
        const ULONGLONG lasts = static_cast<ULONGLONG>(said->seconds) * 1000;
        if (*age >= lasts) continue;
        for (const std::wstring& target : said->targets) {
            ULONGLONG& until = g_app.claudeTabsInUse[target];
            until = std::max(until, now + lasts - *age);
        }
    }
    ApplyTabsInUse();
}

} // namespace

void ShowWithoutFocus(BrowserWindow& win) {
    // Shown and put in its place at once. ShowWindow, even without activating, brings a
    // window to the front as it shows it.
    UINT flags = SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW;
    const HWND after = InFrontOfTheDesktop();
    if (after == win.frame) flags |= SWP_NOZORDER;
    ::SetWindowPos(win.frame, after == win.frame ? nullptr : after, 0, 0, 0, 0, flags);
    // Which ShowWindow would have seen to, by way of WM_SHOWWINDOW.
    if (win.menuId) embed::CheckMenuItems(*win.menuId, true);
}

void OpenClaudeTab(const std::wstring& url) {
    // Claude's window, if there is one already.
    const auto found = std::ranges::find_if(g_app.windows,
                                            [](const auto& open) { return open->forClaude && !open->closing; });
    BrowserWindow* win = found == g_app.windows.end() ? nullptr : found->get();
    const bool newWindow = win == nullptr;
    if (newWindow) {
        // Where the last one was, if the user put it somewhere.
        const std::optional<RECT> place = g_app.claudeWindowPlace ? std::optional(KeptOnScreen(*g_app.claudeWindowPlace))
                                                                  : std::nullopt;
        win = CreateBrowserWindow(false, place ? &*place : nullptr);
        if (!win) return;
        win->forClaude = true;
        UpdateFrameTitle(*win);
    } else {
        AddTab(*win, kNewTabTitle);
    }
    // Its webview is made after this, so it isn't too late to say whose it is and where it goes.
    Tab& tab = win->tabs.back();
    const int tabId = tab.id;
    tab.forClaude = true;
    tab.pendingUrl = url;
    if (const auto session = ToolSessionOf(url)) {
        tab.claudeSession = *session;
        WatchClaudeSession(*session);
    }
    if (newWindow) {
        UpdateUrlBox(*win);
        ShowWithoutFocus(*win);
        return; // its webview is on its way: the window asked for it as it was made
    }
    LayoutToolbarAndTabs(*win);
    // The new tab comes into view, as a new tab does, unless the user is in the window and
    // looking at another: it loads and draws just the same behind that one.
    if (::GetForegroundWindow() != ::GetAncestor(win->frame, GA_ROOT)) SwitchToTab(*win, TabIndexById(*win, tabId));
    CreateWebViewForTab(*win, tabId);
}

void WatchClaudeSession(std::uint32_t pid) {
    if (pid == 0 || g_app.claudeSessions.contains(pid) || SessionEndedMessage() == 0) return;
    App::ClaudeSession session;
    session.process = ::OpenProcess(SYNCHRONIZE, FALSE, pid);
    if (!session.process) {
        // Gone already, and its window with it. Any other failure, such as a session
        // running as administrator, leaves the window to be closed by hand.
        if (::GetLastError() == ERROR_INVALID_PARAMETER) ::PostMessageW(g_app.winamp, SessionEndedMessage(), pid, 0);
        return;
    }
    if (!::RegisterWaitForSingleObject(&session.wait, session.process, OnProcessEnded,
                                       reinterpret_cast<void*>(static_cast<UINT_PTR>(pid)), INFINITE,
                                       WT_EXECUTEONLYONCE)) {
        ::CloseHandle(session.process);
        return;
    }
    g_app.claudeSessions.emplace(pid, session);
}

bool OnClaudeSessionMessage(UINT msg, WPARAM wParam) {
    if (msg == 0) return false;
    if (msg == TabsInUseMessage()) {
        if (g_app.shutDown) return true;
        // Listening again before reading, so that nothing written meanwhile is missed.
        if (g_inUseChanges != INVALID_HANDLE_VALUE) ::FindNextChangeNotification(g_inUseChanges);
        WaitForInUseChange();
        ReadTabsInUse();
        return true;
    }
    if (msg != SessionEndedMessage()) return false;
    const auto pid = static_cast<std::uint32_t>(wParam);
    if (const auto found = g_app.claudeSessions.find(pid); found != g_app.claudeSessions.end()) {
        Unwatch(found->second);
        g_app.claudeSessions.erase(found);
    }
    if (g_app.shutDown) return true;
    // Closing a window only hides it until the message loop comes round, so the list of
    // windows stays as it is while this goes through it.
    for (const auto& win : g_app.windows) {
        std::vector<int> ids;
        for (const Tab& tab : win->tabs) {
            if (tab.claudeSession == pid) ids.push_back(tab.id);
        }
        if (!ids.empty()) CloseTabs(*win, ids);
    }
    // Whatever tabs of the user's it was working in, it isn't any more.
    if (g_inUseChanges != INVALID_HANDLE_VALUE) ReadTabsInUse();
    return true;
}

void StopWatchingClaudeSessions() {
    if (g_inUseWait) ::UnregisterWaitEx(std::exchange(g_inUseWait, nullptr), INVALID_HANDLE_VALUE);
    if (g_inUseChanges != INVALID_HANDLE_VALUE) {
        ::FindCloseChangeNotification(std::exchange(g_inUseChanges, INVALID_HANDLE_VALUE));
    }
    for (auto& [pid, session] : g_app.claudeSessions) Unwatch(session);
    g_app.claudeSessions.clear();
}

void FollowClaudeTabsInUse() {
    // The tools reach the browser through the debugging port, and there are none without it.
    if (g_app.debuggingPort == 0 || g_inUseChanges != INVALID_HANDLE_VALUE || TabsInUseMessage() == 0) return;
    const std::filesystem::path dir = InUseDir();
    std::error_code error;
    std::filesystem::create_directories(dir, error);
    if (dir.empty()) return;
    g_inUseChanges = ::FindFirstChangeNotificationW(
        dir.c_str(), FALSE, FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_LAST_WRITE | FILE_NOTIFY_CHANGE_SIZE);
    if (g_inUseChanges == INVALID_HANDLE_VALUE) {
        LogFailure(L"Listening for the tabs Claude Code is working in", HRESULT_FROM_WIN32(::GetLastError()));
        return;
    }
    WaitForInUseChange();
    // What is there already, from sessions that were at work before Winamp started.
    ::PostMessageW(g_app.winamp, TabsInUseMessage(), 0, 0);
}

bool IsClaudeUsing(const Tab& tab) noexcept {
    return tab.claudeUsingUntil != 0 && tab.claudeUsingUntil > ::GetTickCount64();
}

bool StaysDrawn(const Tab& tab) noexcept {
    return tab.forClaude || tab.claudeUsingUntil != 0;
}

bool TickClaudeMark(BrowserWindow& win, Tab& tab) {
    if (tab.claudeUsingUntil == 0) return false;
    if (tab.claudeUsingUntil > ::GetTickCount64()) return true;
    SetClaudeUsing(win, tab, 0); // the tools didn't say so again in time
    return false;
}

void AskTabTarget(int tabId) {
    const TabLocation at = FindTab(tabId);
    // Only the tools ask for a tab by it, and there are none without the port.
    if (!at || !at.tab().webview || g_app.debuggingPort == 0) return;
    AskTargetId(at.tab().webview.Get(), [tabId](std::optional<std::wstring> id) {
        const TabLocation at = FindTab(tabId);
        if (!at || !id) return;
        at.tab().targetId = std::move(*id);
        ApplyTabsInUse(); // the tools may have named it already
    });
}

} // namespace exodium
