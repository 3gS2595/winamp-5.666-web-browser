// Where a browser window's controls go: the tab strip along the top, the toolbar
// under it, and the active tab's webview in what is left.
#include "browser.h"

#include <algorithm>
#include <initializer_list>
#include <utility>

namespace exodium {

namespace {

constexpr int kTabTop = 1;
constexpr int kTabHeight = kTabBarHeight - 2;
// The address bar keeps this much of a narrow window before the buttons stop shrinking.
constexpr int kUrlReservedWidth = 160;
constexpr int kToolbarButtonCount = 4;
constexpr int kBookmarkButtonWidth = 28; // the star's; as wide as the downloads button
constexpr int kZoomSignWidth = 22;       // the − and the + on either side of the page's zoom
constexpr int kZoomLevelWidth = 44;      // and the percentage between them, up to "500%"
// The three side by side, each sharing a border with the next.
constexpr int kZoomButtonsWidth = 2 * kZoomSignWidth + kZoomLevelWidth - 2;
// How far past the right edge of a window's inside a webview that stays drawn out of view is put.
constexpr int kOutOfViewGap = 64;

[[nodiscard]] int TabCount(const BrowserWindow& win) noexcept {
    return static_cast<int>(win.tabs.size());
}

void SetControlFont(HWND control) noexcept {
    ::SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(g_app.theme.font), TRUE);
}

HWND CreateControl(const BrowserWindow& win, const wchar_t* className, const wchar_t* text, DWORD style, int id) {
    const HWND control = ::CreateWindowExW(0, className, text, WS_CHILD | style, 0, 0, 0, 0, win.client,
                                           reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), g_app.instance, nullptr);
    SetControlFont(control);
    return control;
}

HWND CreateButton(const BrowserWindow& win, const wchar_t* text, int id, DWORD style = WS_VISIBLE) {
    const HWND button = CreateControl(win, L"BUTTON", text, BS_OWNERDRAW | style, id);
    SubclassControl(button);
    return button;
}

void ShowControl(HWND control, bool show) noexcept {
    if (control) ::ShowWindow(control, show ? SW_SHOWNA : SW_HIDE);
}

// Lays out the buttons at the toolbar's right end. Some of them come and go: the extensions',
// at the very end, and the downloads button, while there are downloads, left of them. The
// star that bookmarks the page in view is always there, left of them all.
// Left of the star, and right up against the address bar, is the page's zoom while that is
// anything but 100%: −, the percentage and +. A window too narrow for them and the address
// bar both, which begins at `left`, goes without them. Says where the address bar has to end.
int LayoutToolbarEnd(BrowserWindow& win, int left, int top, int height) {
    int right = LayoutExtensionButtons(win, left, ClientRectOf(win.client).right - kMargin, top, height);
    right = LayoutDownloads(win, right, top, height);
    ::MoveWindow(win.bookmarkButton, right - kBookmarkButtonWidth, top, kBookmarkButtonWidth, height, TRUE);
    right -= kBookmarkButtonWidth + kButtonGap;

    const Tab* const tab = ActiveTab(win);
    const bool zoomed = tab && !SameZoom(tab->zoom, SiteZoom::kNormal) && !win.isFullscreen &&
                        right - kZoomButtonsWidth - kButtonGap - left >= kUrlMinWidth;
    if (zoomed) {
        int x = right - kZoomButtonsWidth;
        for (const auto& [button, width] :
             {std::pair{win.zoomOutButton, kZoomSignWidth}, std::pair{win.zoomLevelButton, kZoomLevelWidth},
              std::pair{win.zoomInButton, kZoomSignWidth}}) {
            ::MoveWindow(button, x, top, width, height, TRUE);
            x += width - 1;
        }
        right -= kZoomButtonsWidth + kButtonGap;
    }
    for (const HWND button : {win.zoomOutButton, win.zoomLevelButton, win.zoomInButton}) ShowControl(button, zoomed);
    return right;
}

// Where a window's tab strip begins and ends: clear of the ornaments on its corners.
[[nodiscard]] int TabStripLeft(const BrowserWindow& win) noexcept {
    return OrnamentStripCover(win).left;
}
[[nodiscard]] int TabStripRight(const BrowserWindow& win) noexcept {
    return ClientRectOf(win.client).right - OrnamentStripCover(win).right;
}

} // namespace

void CreateControls(BrowserWindow& win) {
    // The strip's background goes first, so that it stays behind the tabs laid over it.
    win.tabBar = CreateControl(win, L"STATIC", L"", WS_VISIBLE, kIdTabBar);
    // The buttons that scroll the strip are only shown while it has tabs out of sight.
    win.tabsLeftButton = CreateButton(win, L"<", kIdTabsLeft, 0);
    win.tabsRightButton = CreateButton(win, L">", kIdTabsRight, 0);
    win.newTabButton = CreateButton(win, L"+", kIdNewTab);

    win.backButton = CreateButton(win, kGlyphBack, kIdBack);
    win.forwardButton = CreateButton(win, kGlyphForward, kIdForward);
    win.reloadButton = CreateButton(win, kGlyphReload, kIdReload);
    win.closeTabButton = CreateButton(win, L"X", kIdCloseTab);
    CreateAddressBar(win);
    // The zoom's three are only shown while the page in view is zoomed; see LayoutToolbarEnd.
    win.zoomOutButton = CreateButton(win, kGlyphZoomOut, kIdZoomOut, 0);
    win.zoomLevelButton = CreateButton(win, L"", kIdZoomLevel, 0);
    win.zoomInButton = CreateButton(win, kGlyphZoomIn, kIdZoomIn, 0);
    win.bookmarkButton = CreateButton(win, kGlyphBookmark, kIdBookmark);
    CreateDownloadsControls(win);
    CreateTabTips(win);
    CreateExtensionButtons(win); // after the tips, which they have too
    CreateDevToolsControls(win); // as do its buttons
}

RECT WebViewBounds(const BrowserWindow& win) {
    const RECT client = ClientRectOf(win.client);
    // Maximized, the page goes right to the screen's edges, as the window does.
    const int margin = IsMaximized(win) ? 0 : kMargin;
    return {margin, kTabBarHeight + kToolbarHeight, client.right - margin, client.bottom - margin};
}

void LayoutActiveWebView(BrowserWindow& win) {
    if (win.isFullscreen) return; // bounds/parent are driven by the fullscreen window instead
    Tab* const tab = ActiveTab(win);
    // The pages that go on drawing out of view are the size they would be in view, so that
    // one looks the same to its page wherever its tab is.
    for (Tab& other : win.tabs) {
        if (&other != tab && StaysDrawn(other)) PutWebViewOutOfView(win, other);
    }
    // The tab's DevTools, while they are docked, have their side of the page's place.
    const RECT page = LayoutDevTools(win, tab, WebViewBounds(win));
    if (!tab || !tab->controller) return;
    tab->controller->put_Bounds(page);
    tab->controller->put_IsVisible(TRUE);
    // A webview made or brought into the window since the panel opened is in front of it.
    RaiseDownloadsPanel(win);
}

// A hidden webview's page is told it is hidden, and stops drawing: nothing can take a
// picture of it, and a click sent to it waits for a frame that never comes. A webview that
// is to go on drawing stays visible, and is put past the right edge of the window's
// inside instead, which cuts all of it off. Nothing tells the page.
void PutWebViewOutOfView(BrowserWindow& win, Tab& tab) {
    if (!tab.controller) return;
    if (!StaysDrawn(tab)) {
        tab.controller->put_IsVisible(FALSE);
        return;
    }
    RECT bounds = WebViewBounds(win);
    ::OffsetRect(&bounds, ClientRectOf(win.client).right + kOutOfViewGap - bounds.left, 0);
    tab.controller->put_Bounds(bounds);
    tab.controller->put_IsVisible(TRUE);
}

void HideAllWebViews(BrowserWindow& win) {
    for (Tab& tab : win.tabs) {
        PutWebViewOutOfView(win, tab);
        if (tab.devtools.controller) tab.devtools.controller->put_IsVisible(FALSE);
    }
}

void HideWebViewsOfMinimized(BrowserWindow& win) {
    // Those that stay drawn are left just as they are: the window's inside keeps its size
    // while the window is minimized.
    for (Tab& tab : win.tabs) {
        if (tab.controller && !StaysDrawn(tab)) tab.controller->put_IsVisible(FALSE);
        if (tab.devtools.controller) tab.devtools.controller->put_IsVisible(FALSE);
    }
}

void StartTabSpinners(BrowserWindow& win) {
    if (win.client) ::SetTimer(win.client, kSpinTimer, kSpinTickMs, nullptr);
}

void OnSpinTimer(BrowserWindow& win) {
    // Turns the spinners of the busy tabs, and gives a tab that has stopped being
    // busy one more repaint to take its spinner away. Claude's mark on a tab it is working
    // in pulses by the same timer.
    bool anyBusy = false;
    for (Tab& tab : win.tabs) {
        const bool busy = TickClaudeMark(win, tab) || tab.busy();
        if ((busy || tab.spinning) && tab.button) ::InvalidateRect(tab.button.get(), nullptr, FALSE);
        tab.spinning = busy;
        anyBusy = anyBusy || busy;
    }
    if (!anyBusy) ::KillTimer(win.client, kSpinTimer);
}

// Tabs are full width while they all fit and squeeze evenly once they don't. At
// their narrowest the strip scrolls instead: it shows as many as it has room for,
// from win.firstTab on, and the rest are hidden.
TabStripFit FitTabStrip(const BrowserWindow& win) {
    const int count = TabCount(win);
    int room = TabStripRight(win) - kNewTabSlot - kMargin - TabStripLeft(win); // up to the new tab button
    TabStripFit fit{.tabWidth = kTabWidth, .shown = count, .scrolls = false};
    if (count > 0) fit.tabWidth = std::max(kTabMinWidth, std::min(kTabWidth, room / count - kTabGap));
    // They don't grow into the room a tab closed with the mouse leaves: see tab_drag.cpp.
    if (win.keptTabWidth > 0) fit.tabWidth = std::min(fit.tabWidth, win.keptTabWidth);
    if (count * (kTabMinWidth + kTabGap) > room) {
        room -= 2 * (kTabArrowWidth + kTabArrowGap); // the scroll buttons
        fit.scrolls = true;
        fit.shown = std::max(1, std::min(count, room / (kTabMinWidth + kTabGap)));
    }
    return fit;
}

void LayoutTabStrip(BrowserWindow& win) {
    const TabStripFit fit = FitTabStrip(win);
    const int count = TabCount(win);
    win.firstTab = std::max(0, std::min(win.firstTab, count - fit.shown));

    int x = TabStripLeft(win) + kMargin;
    for (int i = 0; i < count; ++i) {
        Tab& tab = win.tabs[i];
        const int id = kTabButtonIdBase + i;
        if (!tab.button) {
            tab.button.reset(
                CreateControl(win, L"BUTTON", tab.title.empty() ? kNewTabTitle : tab.title.c_str(), BS_OWNERDRAW, id));
            SubclassControl(tab.button.get());
            SubclassTabButton(tab.button.get());
            AddTabTip(win, tab.button.get());
        } else {
            ::SetWindowLongPtrW(tab.button.get(), GWLP_ID, id);
        }
        const bool shown = i >= win.firstTab && i < win.firstTab + fit.shown;
        if (shown) {
            ::MoveWindow(tab.button.get(), x, kTabTop, fit.tabWidth, kTabHeight, TRUE);
            x += fit.tabWidth + kTabGap;
        }
        ShowControl(tab.button.get(), shown && !win.isFullscreen);
    }

    const int arrowX = TabStripRight(win) - kNewTabSlot - 2 * (kTabArrowWidth + kTabArrowGap);
    ::MoveWindow(win.tabsLeftButton, arrowX, kTabTop, kTabArrowWidth, kTabHeight, TRUE);
    ::MoveWindow(win.tabsRightButton, arrowX + kTabArrowWidth + kTabArrowGap, kTabTop, kTabArrowWidth, kTabHeight,
                 TRUE);
    for (const HWND arrow : {win.tabsLeftButton, win.tabsRightButton}) {
        ShowControl(arrow, fit.scrolls && !win.isFullscreen);
    }

    // A tab may have come in busy, dragged over from another window, or with Claude at work in it.
    if (std::ranges::any_of(win.tabs, [](const Tab& tab) { return tab.busy() || IsClaudeUsing(tab); })) {
        StartTabSpinners(win);
    }
}

void ScrollTabStrip(BrowserWindow& win, int by) {
    win.firstTab += by; // LayoutTabStrip keeps it in range
    LayoutTabStrip(win);
}

void ShowTabInStrip(BrowserWindow& win, int index) {
    const TabStripFit fit = FitTabStrip(win);
    int first = win.firstTab;
    if (index < first) first = index;
    else if (index >= first + fit.shown) first = index - fit.shown + 1;
    if (first == win.firstTab) return;
    win.firstTab = first;
    LayoutTabStrip(win);
}

void LayoutToolbarAndTabs(BrowserWindow& win) {
    if (!win.client) return; // still being created
    const RECT client = ClientRectOf(win.client);

    ::MoveWindow(win.tabBar, 0, 0, client.right, kTabBarHeight, TRUE);
    LayoutTabStrip(win);
    ::MoveWindow(win.newTabButton, TabStripRight(win) - kNewTabSlot, kTabTop, kNewTabWidth, kTabHeight, TRUE);

    // In a narrow window the buttons give up width before the address bar does.
    const int y = kTabBarHeight + kMargin;
    const int height = kToolbarHeight - kMargin * 2;
    const int available = (client.right - 2 * kMargin - kUrlReservedWidth) / kToolbarButtonCount - kButtonGap;
    const int buttonWidth = std::max(kButtonMinWidth, std::min(kButtonWidth, available));
    int x = kMargin;
    for (const HWND button : {win.backButton, win.forwardButton, win.reloadButton, win.closeTabButton}) {
        ::MoveWindow(button, x, y, buttonWidth, height, TRUE);
        x += buttonWidth + kButtonGap;
    }
    const int urlRight = LayoutToolbarEnd(win, x, y, height);
    ::MoveWindow(win.urlEdit, x, y, std::max(kUrlMinWidth, urlRight - x), height, TRUE);

    HideSuggestions(win);
    LayoutActiveWebView(win);
}

void FitAddressBar(BrowserWindow& win) {
    RECT edit = WindowRectOf(win.urlEdit);
    ::MapWindowPoints(nullptr, win.client, reinterpret_cast<POINT*>(&edit), 2);
    const int right = LayoutToolbarEnd(win, edit.left, edit.top, Height(edit));
    ::MoveWindow(win.urlEdit, edit.left, edit.top, std::max(kUrlMinWidth, right - static_cast<int>(edit.left)),
                 Height(edit), TRUE);
}

void SetToolbarControlsVisible(BrowserWindow& win, bool visible) {
    ShowControl(win.tabBar, visible);
    ShowControl(win.newTabButton, visible);
    // Which tabs and scroll buttons a strip shows is up to LayoutTabStrip, and whether the
    // page's zoom shows to LayoutToolbarEnd; here they only go.
    if (!visible) {
        for (const HWND control :
             {win.tabsLeftButton, win.tabsRightButton, win.zoomOutButton, win.zoomLevelButton, win.zoomInButton}) {
            ShowControl(control, false);
        }
    }
    for (const Tab& tab : win.tabs) ShowControl(tab.button.get(), visible);
    for (const HWND control :
         {win.backButton, win.forwardButton, win.reloadButton, win.closeTabButton, win.urlEdit, win.bookmarkButton}) {
        ShowControl(control, visible);
    }
    ShowDownloadsButton(win, visible);
    ShowExtensionButtons(win, visible);
    if (!visible) {
        HideSuggestions(win);
        HideDevTools(win); // they come back with the page, when the window is laid out again
    }
}

} // namespace exodium
