// The extensions' buttons on the toolbar, one for each that is on and has a popup, and the
// popup a button opens: the extension's own page, the one Chrome shows under its icon, in a
// window of its own under the button. WebView2 has no toolbar for extensions to sit on, so
// this stands in for it.
//
// The popup goes as Chrome's does: when another window is clicked, on Escape, when the
// button is pressed again, and when its page closes itself.
//
// A popup asks the browser which tab it is over. A webview is a browser window of its own
// with a tab in it, so the answer would be the popup itself. A script of Exodium's, put into
// the popup's page before any of its own runs, answers as Chrome does: with the tab in view,
// by the number the tabs API knows that by, and that the popup is in no tab. Only extensions can find that number out: Exodium's helper extension
// (extensions.cpp) is opened in the popup first and turns the tab's DevTools target id into
// it. The script also opens the extension's settings in a tab, where WebView2 would open a
// browser window that has nothing to do with Exodium, and says how large the page is.
#include "browser.h"

#include "json_reader.h"
#include "text_util.h"

#include <windowsx.h>

#include <algorithm>

namespace exodium {

namespace {

using Microsoft::WRL::Callback;

constexpr int kExtensionButtonWidth = 28; // its height is the toolbar's
// What the buttons leave of the toolbar, however many there are: an address bar that can
// still be read, with the star and the downloads button beside it.
constexpr int kRestOfToolbarWidth = 200;
// The least and the most a popup is, in the page's pixels: Chrome's own.
constexpr SIZE kLeastPopup{25, 25};
constexpr SIZE kMostPopup{800, 600};
constexpr int kPopupGap = 2; // between the button and the popup
// How often a popup gets shorter with its page, each step of an animation counted. One whose
// height goes by its window's could go up and down for ever.
constexpr int kMostShrinks = 1000;

// Posted to the popup window, to close it after the event that asked has returned. wParam:
// whether the page in view is to have the keyboard back.
constexpr UINT kMsgClosePopup = WM_APP + 1;
// Runs from when the page first says its size until the popup is shown: it is laid out
// again at the width it asked for, and may say another height for that.
constexpr UINT_PTR kShowTimer = 1;
constexpr UINT kShowAfterMs = 60;

struct Popup {
    UniqueWindow window;
    HWND owner = nullptr; // the frame of the browser window it belongs to
    std::string id;       // the extension it is of
    WebViewController controller;
    ComPtr<ICoreWebView2> webview;
    std::wstring targetId; // the DevTools target id of the tab it is for, if it is for one
    PopupWatcher watcher;
    SIZE size = kLeastPopup; // the page's, in its own pixels
    int shrinks = 0;         // how often it has got shorter
};
Popup g_popup;
int g_generation = 0; // goes up whenever a popup goes, so that late answers for it are let be

[[nodiscard]] BrowserWindow* OwnerWindow() noexcept {
    if (!g_popup.owner) return nullptr;
    const auto found = std::ranges::find(g_app.windows, g_popup.owner, [](const auto& win) { return win->frame; });
    return found == g_app.windows.end() ? nullptr : found->get();
}

[[nodiscard]] bool IsOpenFor(const BrowserWindow* win, std::string_view id) noexcept {
    return win && g_popup.window && g_popup.owner == win->frame && g_popup.id == id;
}

[[nodiscard]] HWND ButtonOf(const BrowserWindow& win, std::string_view id) noexcept {
    const auto found = std::ranges::find(win.extensionButtons, id, &ExtensionButton::id);
    return found == win.extensionButtons.end() ? nullptr : found->window;
}

[[nodiscard]] const InstalledExtension* ExtensionOf(const BrowserWindow& win, HWND button) noexcept {
    const auto found = std::ranges::find(win.extensionButtons, button, &ExtensionButton::window);
    return found == win.extensionButtons.end() ? nullptr : FindExtension(found->id);
}

void PostClose(bool refocus) {
    if (g_popup.window) ::PostMessageW(g_popup.window.get(), kMsgClosePopup, refocus ? 1 : 0, 0);
}

// ---- the script in the popup's page ----

constexpr std::wstring_view kPopupScriptHead = LR"js((() => {
  if (location.protocol !== "chrome-extension:" || window !== top) return;
  const tabId = )js";
constexpr std::wstring_view kPopupScriptTail = LR"js(;
  // Chrome's way: the callback if one is given, a promise if not.
  const either = (promise, callback) => {
    if (typeof callback !== "function") return promise;
    promise.then(callback, () => callback());
  };
  const { tabs, windows } = chrome;
  tabs.getCurrent = callback => either(Promise.resolve(), callback);
  if (tabId !== null) {
    const query = tabs.query.bind(tabs), get = tabs.get.bind(tabs);
    tabs.query = (what, callback) =>
      either(what?.active && (what.currentWindow || what.lastFocusedWindow) ? get(tabId).then(tab => [tab]) : query(what),
             callback);
    windows.getCurrent = windows.getLastFocused = (what, callback) => {
      if (typeof what === "function") [what, callback] = [{}, what];
      return either(get(tabId).then(tab => windows.get(tab.windowId, what ?? {})), callback);
    };
  }
  chrome.runtime.openOptionsPage = callback => {
    const manifest = chrome.runtime.getManifest();
    const page = manifest.options_ui?.page ?? manifest.options_page;
    return either(page ? tabs.create({ url: chrome.runtime.getURL(page) }).then(() => undefined)
                       : Promise.reject(new Error("Could not create an options page.")), callback);
  };

  // How large the page is, as Chrome works it out: as narrow as what is in it can be, or the
  // width it gives itself, and as tall as it is then, which can be less than the window. A
  // scroll bar only counts if the page is longer than any popup gets.
  const widthWith = (name, value) => {
    const { style } = document.documentElement;
    const old = [style.getPropertyValue(name), style.getPropertyPriority(name)];
    style.setProperty(name, value, "important");
    const { width } = document.documentElement.getBoundingClientRect();
    style.setProperty(name, ...old);
    return width;
  };
  const say = () => {
    const root = document.documentElement;
    // A margin as wide as the window leaves the page only a width of its own, if it has one.
    const width = Math.ceil(Math.max(widthWith("width", "min-content"), widthWith("margin-right", "100vw")));
    const height = root.scrollHeight > innerHeight ? root.scrollHeight : Math.ceil(root.getBoundingClientRect().height);
    const bar = height > MOST_HEIGHT ? innerWidth - root.clientWidth : 0;
    chrome.webview.postMessage({ popupWidth: width + bar, popupHeight: height });
  };
  // From the first time the page is laid out, which is before its own deferred scripts run:
  // some go by how large the window is as they start.
  document.addEventListener("readystatechange", () => {
    const watch = new ResizeObserver(say);
    watch.observe(document.documentElement);
    if (document.body) watch.observe(document.body);
  }, { once: true });
  addEventListener("load", say);
})();)js";

[[nodiscard]] std::wstring PopupScript(std::optional<int> tabId) {
    std::wstring script(kPopupScriptHead);
    script += tabId ? std::to_wstring(*tabId) : L"null";
    script += L", MOST_HEIGHT = " + std::to_wstring(kMostPopup.cy);
    script += kPopupScriptTail;
    return script;
}

// ---- the popup's place and size ----

[[nodiscard]] RECT WorkAreaNear(const RECT& place) noexcept {
    MONITORINFO monitor{.cbSize = sizeof(monitor)};
    ::GetMonitorInfoW(::MonitorFromRect(&place, MONITOR_DEFAULTTONEAREST), &monitor);
    return monitor.rcWork;
}

// Under the button, its right edge with the button's, and on the screen.
[[nodiscard]] RECT PopupPlace(const BrowserWindow& win, std::string_view id, SIZE size) {
    const int dpi = static_cast<int>(::GetDpiForWindow(win.frame));
    const int width = ::MulDiv(size.cx, dpi, USER_DEFAULT_SCREEN_DPI) + 2;
    const int height = ::MulDiv(size.cy, dpi, USER_DEFAULT_SCREEN_DPI) + 2;
    const HWND button = ButtonOf(win, id);
    const RECT under = button && ::IsWindowVisible(button) ? WindowRectOf(button) : WindowRectOf(win.client);
    const RECT work = WorkAreaNear(under);
    const int x = std::max(static_cast<int>(work.left), std::min(static_cast<int>(under.right) - width,
                                                                 static_cast<int>(work.right) - width));
    const int y = std::max(static_cast<int>(work.top),
                           std::min(static_cast<int>(under.bottom) + kPopupGap, static_cast<int>(work.bottom) - height));
    return {x, y, x + width, y + height};
}

void PlacePopup() {
    const BrowserWindow* const win = OwnerWindow();
    if (!win || !g_popup.window) return;
    const HWND window = g_popup.window.get();
    const RECT place = PopupPlace(*win, g_popup.id, g_popup.size);
    ::SetWindowPos(window, nullptr, place.left, place.top, Width(place), Height(place), SWP_NOZORDER | SWP_NOACTIVATE);
    if (!g_popup.controller) return;
    RECT bounds = ClientRectOf(window);
    ::InflateRect(&bounds, -1, -1); // inside its border
    g_popup.controller->put_Bounds(bounds);
}

void ShowPopup() {
    const HWND window = g_popup.window.get();
    ::KillTimer(window, kShowTimer);
    ::ShowWindow(window, SW_SHOW);
    ::SetForegroundWindow(window);
    if (g_popup.controller) g_popup.controller->MoveFocus(COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC);
}

// The page says how large it is: the popup is made to fit it, and shown if it isn't yet.
void FitPopup(SIZE page) {
    if (!g_popup.window) return;
    SIZE size{std::clamp(page.cx, kLeastPopup.cx, kMostPopup.cx), std::clamp(page.cy, kLeastPopup.cy, kMostPopup.cy)};
    if (size.cy < g_popup.size.cy && ++g_popup.shrinks > kMostShrinks) size.cy = g_popup.size.cy;
    if (size.cx != g_popup.size.cx || size.cy != g_popup.size.cy) {
        g_popup.size = size;
        PlacePopup();
    }
    if (!::IsWindowVisible(g_popup.window.get())) {
        ::SetTimer(g_popup.window.get(), kShowTimer, kShowAfterMs, nullptr);
    }
}

// ---- the popup's webview ----

// Goes to the extension's popup, for the tab it knows by `tabId`, if it is for one.
void GoToPopupPage(std::optional<int> tabId) {
    const InstalledExtension* const extension = FindExtension(g_popup.id);
    if (!extension || !g_popup.webview) return;
    const HRESULT started = g_popup.webview->AddScriptToExecuteOnDocumentCreated(
        PopupScript(tabId).c_str(),
        Callback<ICoreWebView2AddScriptToExecuteOnDocumentCreatedCompletedHandler>(
            [generation = g_generation, url = ExtensionUrl(extension->id, extension->popup)](HRESULT, LPCWSTR) -> HRESULT {
                if (generation == g_generation && g_popup.webview) g_popup.webview->Navigate(url.c_str());
                return S_OK;
            })
            .Get());
    if (FAILED(started)) PostClose(false);
}

void OnPopupMessage(ICoreWebView2WebMessageReceivedEventArgs* args) {
    const auto source = ComString(args, &ICoreWebView2WebMessageReceivedEventArgs::get_Source);
    const auto json = ComString(args, &ICoreWebView2WebMessageReceivedEventArgs::get_WebMessageAsJson);
    if (!source || !json) return;
    std::optional<int> tabId, width, height;
    JsonReader reader(*json);
    // Anything else the page may say is let be.
    if (!reader.AtObject() || !reader.Object([&](const std::wstring& key) {
            std::optional<int>* const number = key == L"tabId"         ? &tabId
                                               : key == L"popupWidth"  ? &width
                                               : key == L"popupHeight" ? &height
                                                                       : nullptr;
            // The helper's number is null for a tab it couldn't find.
            if (number) *number = reader.Integer();
            return (number && *number) || reader.Skip();
        })) {
        return;
    }
    if (IsTabHelperPage(*source)) GoToPopupPage(tabId);
    else if (width && height) FitPopup({*width, *height});
}

void OnPopupSourceChanged(ICoreWebView2* webview) {
    const auto source = ComString(webview, &ICoreWebView2::get_Source);
    if (source && g_popup.watcher && g_popup.watcher(*source)) PostClose(true);
}

void OnPopupKey(ICoreWebView2AcceleratorKeyPressedEventArgs* args) {
    UINT key = 0;
    COREWEBVIEW2_KEY_EVENT_KIND kind{};
    args->get_VirtualKey(&key);
    args->get_KeyEventKind(&kind);
    if (kind != COREWEBVIEW2_KEY_EVENT_KIND_KEY_DOWN) return;
    // The shortcut that opens Bitwarden's closes it as well.
    if (key == VK_ESCAPE || (IsBitwardenKey(key, CurrentModifiers()) && g_popup.id == kBitwardenId)) {
        args->put_Handled(TRUE);
        PostClose(true);
    }
}

void WirePopup(ICoreWebView2* webview, ICoreWebView2Controller* controller) {
    webview->add_WebMessageReceived(Callback<ICoreWebView2WebMessageReceivedEventHandler>(
                                        [](ICoreWebView2*, ICoreWebView2WebMessageReceivedEventArgs* args) -> HRESULT {
                                            OnPopupMessage(args);
                                            return S_OK;
                                        })
                                        .Get(),
                                    nullptr);
    webview->add_SourceChanged(
        Callback<ICoreWebView2SourceChangedEventHandler>([](ICoreWebView2* sender,
                                                            ICoreWebView2SourceChangedEventArgs*) -> HRESULT {
            OnPopupSourceChanged(sender);
            return S_OK;
        }).Get(),
        nullptr);
    // A page that isn't there says nothing of its size, and would never be shown.
    webview->add_NavigationCompleted(
        Callback<ICoreWebView2NavigationCompletedEventHandler>([](ICoreWebView2*,
                                                                  ICoreWebView2NavigationCompletedEventArgs* args)
                                                                   -> HRESULT {
            BOOL succeeded = TRUE;
            if (SUCCEEDED(args->get_IsSuccess(&succeeded)) && !succeeded && g_popup.window &&
                !::IsWindowVisible(g_popup.window.get())) {
                LogLine(L"The popup of the extension " + FromUtf8(g_popup.id) + L" couldn't be opened.");
                PostClose(false);
            }
            return S_OK;
        }).Get(),
        nullptr);
    // A pop-out window, or a link to the extension's site, goes where a page's would.
    webview->add_NewWindowRequested(
        Callback<ICoreWebView2NewWindowRequestedEventHandler>([](ICoreWebView2*,
                                                                 ICoreWebView2NewWindowRequestedEventArgs* args)
                                                                  -> HRESULT {
            if (BrowserWindow* const win = OwnerWindow(); win && g_app.environment) OpenRequestedWindow(*win, 0, args);
            else args->put_Handled(TRUE);
            return S_OK;
        }).Get(),
        nullptr);
    webview->add_WindowCloseRequested(
        Callback<ICoreWebView2WindowCloseRequestedEventHandler>([](ICoreWebView2*, IUnknown*) -> HRESULT {
            PostClose(true);
            return S_OK;
        }).Get(),
        nullptr);
    webview->add_ProcessFailed(
        Callback<ICoreWebView2ProcessFailedEventHandler>([](ICoreWebView2*, ICoreWebView2ProcessFailedEventArgs*) -> HRESULT {
            PostClose(false);
            return S_OK;
        }).Get(),
        nullptr);
    controller->add_AcceleratorKeyPressed(
        Callback<ICoreWebView2AcceleratorKeyPressedEventHandler>(
            [](ICoreWebView2Controller*, ICoreWebView2AcceleratorKeyPressedEventArgs* args) -> HRESULT {
                OnPopupKey(args);
                return S_OK;
            })
            .Get(),
        nullptr);
}

void CreatePopupWebView(int generation) {
    if (generation != g_generation || !g_popup.window || !g_app.environment) return;
    const HWND window = g_popup.window.get();
    const HRESULT started = g_app.environment->CreateCoreWebView2Controller(
        window,
        Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>(
            [generation](HRESULT result, ICoreWebView2Controller* controller) -> HRESULT {
                if (generation != g_generation || FAILED(result) || !controller) {
                    if (controller) controller->Close();
                    if (generation == g_generation) PostClose(false);
                    return S_OK;
                }
                g_popup.controller = WebViewController(controller);
                controller->get_CoreWebView2(&g_popup.webview);
                PlacePopup();
                controller->put_IsVisible(TRUE);
                WirePopup(g_popup.webview.Get(), controller);
                if (g_popup.targetId.empty()) GoToPopupPage(std::nullopt);
                else g_popup.webview->Navigate(TabHelperUrl(g_popup.targetId).c_str());
                return S_OK;
            })
            .Get());
    if (FAILED(started)) PostClose(false);
}

void OpenPopup(BrowserWindow& win, const InstalledExtension& extension, PopupWatcher watcher) {
    const int generation = ++g_generation;
    g_popup = {};
    const RECT place = PopupPlace(win, extension.id, g_popup.size);
    // Owned by the browser window, so that it stays in front of it, and with no taskbar
    // button of its own. It is shown once its page says how large it is.
    g_popup.window.reset(::CreateWindowExW(WS_EX_TOOLWINDOW, kExtensionPopupClass, extension.name.c_str(),
                                           WS_POPUP | WS_CLIPCHILDREN, place.left, place.top, Width(place),
                                           Height(place), win.frame, nullptr, g_app.instance, nullptr));
    if (!g_popup.window) return;
    g_popup.owner = win.frame;
    g_popup.id = extension.id;
    g_popup.watcher = std::move(watcher);
    if (const HWND button = ButtonOf(win, extension.id)) ::InvalidateRect(button, nullptr, FALSE);

    // The tab it is for is the one in view, if it is the user's: Claude's are in a profile
    // of their own, which no extension is in, and none is in a private window's either.
    Tab* const tab = ActiveTab(win);
    if (!tab || !tab->webview || tab->forClaude || tab->isPrivate || !TabHelperReady()) {
        CreatePopupWebView(generation);
        return;
    }
    AskTargetId(tab->webview.Get(), [generation](std::optional<std::wstring> id) {
        if (generation != g_generation) return;
        // Only what a target id is made of goes into the helper's address.
        if (id && !id->empty() && id->find_first_not_of(L"0123456789ABCDEFabcdef-") == std::wstring::npos) {
            g_popup.targetId = std::move(*id);
        }
        CreatePopupWebView(generation);
    });
}

// ---- the popup's window ----

void PaintPopup(HWND hwnd) {
    PAINTSTRUCT paint{};
    const HDC dc = ::BeginPaint(hwnd, &paint);
    if (!dc) return;
    const RECT rect = ClientRectOf(hwnd);
    ::FillRect(dc, &rect, g_app.theme.panel.get());
    ::FrameRect(dc, &rect, g_app.theme.border.get());
    ::EndPaint(hwnd, &paint);
}

// Whether `other`, the window being activated in the popup's stead, is one of the popup's
// own, such as a list the page opened.
[[nodiscard]] bool BelongsToPopup(HWND other) noexcept {
    for (HWND owner = other; owner; owner = ::GetWindow(owner, GW_OWNER)) {
        if (owner == g_popup.window.get()) return true;
    }
    return other && ::GetAncestor(other, GA_ROOT) == g_popup.window.get();
}

// ---- the buttons ----

void PaintButton(HWND button, const BrowserWindow* win) {
    PAINTSTRUCT paint{};
    const HDC dc = ::BeginPaint(button, &paint);
    if (!dc) return;
    RECT rect = ClientRectOf(button);
    const Theme& theme = g_app.theme;
    const InstalledExtension* const extension = win ? ExtensionOf(*win, button) : nullptr;
    const bool down = extension && (win->extensionButtonPressed == button || IsOpenFor(win, extension->id));
    ::FillRect(dc, &rect, (down ? theme.activeTab : theme.panel).get());
    ::FrameRect(dc, &rect, theme.border.get());
    if (extension && extension->icon) {
        ::DrawIconEx(dc, (rect.right - kExtensionIconSize) / 2, (rect.bottom - kExtensionIconSize) / 2,
                     extension->icon.get(), kExtensionIconSize, kExtensionIconSize, 0, nullptr, DI_NORMAL);
    } else if (extension) {
        // One whose picture couldn't be read goes by the first letter of its name.
        const SelectedObject font(dc, theme.font);
        ::SetBkMode(dc, TRANSPARENT);
        ::SetTextColor(dc, color::kText);
        ::DrawTextW(dc, extension->name.c_str(), 1, &rect, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    }
    ::EndPaint(button, &paint);
}

[[nodiscard]] bool HasButton(const InstalledExtension& extension) noexcept {
    return !extension.popup.empty() && IsExtensionOn(extension);
}

// Gives a window the buttons it is to have now, in the order of the extensions' names.
void MakeButtons(BrowserWindow& win) {
    std::vector<ExtensionButton> buttons;
    for (const InstalledExtension& extension : g_app.extensions.installed) {
        if (!HasButton(extension)) continue;
        HWND window = ButtonOf(win, extension.id);
        if (!window) {
            window = ::CreateWindowExW(0, kExtensionButtonClass, extension.name.c_str(), WS_CHILD | WS_CLIPSIBLINGS, 0, 0,
                                       0, 0, win.client, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdExtensionButton)),
                                       g_app.instance, nullptr);
            if (!window) continue;
            AddTabTip(win, window);
        }
        buttons.push_back({.id = extension.id, .window = window});
    }
    for (const ExtensionButton& old : win.extensionButtons) {
        if (std::ranges::find(buttons, old.window, &ExtensionButton::window) != buttons.end()) continue;
        RemoveTabTip(old.window);
        if (win.extensionButtonPressed == old.window) win.extensionButtonPressed = nullptr;
        ::DestroyWindow(old.window);
    }
    win.extensionButtons = std::move(buttons);
}

} // namespace

int LayoutExtensionButtons(BrowserWindow& win, int left, int right, int top, int height) {
    // From the end of the toolbar back, so that they read in order.
    for (const ExtensionButton& button : win.extensionButtons | std::views::reverse) {
        const bool shown = !win.isFullscreen && right - kExtensionButtonWidth - kButtonGap - left >= kRestOfToolbarWidth;
        if (shown) {
            ::MoveWindow(button.window, right - kExtensionButtonWidth, top, kExtensionButtonWidth, height, TRUE);
            right -= kExtensionButtonWidth + kButtonGap;
        }
        ::ShowWindow(button.window, shown ? SW_SHOWNA : SW_HIDE);
    }
    return right;
}

void ShowExtensionButtons(BrowserWindow& win, bool visible) {
    if (!visible) CloseExtensionPopupOf(win);
    for (const ExtensionButton& button : win.extensionButtons) ::ShowWindow(button.window, visible ? SW_SHOWNA : SW_HIDE);
}

void RefreshExtensionButtons() {
    if (g_popup.window && !IsExtensionOn(g_popup.id)) CloseExtensionPopup();
    for (const auto& owned : g_app.windows) {
        BrowserWindow& win = *owned;
        if (!win.client || win.closing) continue;
        MakeButtons(win);
        FitAddressBar(win);
        for (const ExtensionButton& button : win.extensionButtons) ::InvalidateRect(button.window, nullptr, FALSE);
    }
}

void CreateExtensionButtons(BrowserWindow& win) {
    MakeButtons(win);
}

std::wstring_view ExtensionButtonTip(const BrowserWindow& win, HWND button) noexcept {
    const InstalledExtension* const extension = ExtensionOf(win, button);
    return extension ? std::wstring_view(extension->name) : std::wstring_view();
}

bool ToggleExtensionPopup(BrowserWindow& win, std::string_view id) {
    const bool wasOpenHere = IsOpenFor(&win, id);
    if (!wasOpenHere) return OpenExtensionPopup(win, id, nullptr);
    CloseExtensionPopup(true);
    return true;
}

bool OpenExtensionPopup(BrowserWindow& win, std::string_view id, PopupWatcher watcher) {
    const InstalledExtension* const extension = FindExtension(id);
    if (!extension || !HasButton(*extension) || win.isFullscreen) return false;
    if (IsOpenFor(&win, id)) {
        g_popup.watcher = std::move(watcher);
        if (::IsWindowVisible(g_popup.window.get())) ::SetForegroundWindow(g_popup.window.get());
        // Where it is already is news to the one that watches it.
        OnPopupSourceChanged(g_popup.webview.Get());
        return true;
    }
    CloseExtensionPopup();
    OpenPopup(win, *extension, std::move(watcher));
    return IsOpenFor(&win, id);
}

void CloseExtensionPopup(bool refocus) {
    if (!g_popup.window && !g_popup.controller) return;
    ++g_generation;
    BrowserWindow* const win = OwnerWindow();
    const HWND button = win ? ButtonOf(*win, g_popup.id) : nullptr;
    // The webview goes before the window it is in, and what closing them brings up finds
    // no popup any more.
    Popup popup = std::exchange(g_popup, {});
    popup.controller.Close();
    popup.webview.Reset();
    popup.window.reset();
    if (button) ::InvalidateRect(button, nullptr, FALSE);
    if (win && refocus && ::GetForegroundWindow() == win->frame) {
        if (Tab* const tab = ActiveTab(*win)) MoveFocusToWebView(*tab);
    }
}

void CloseExtensionPopupOf(const BrowserWindow& win) {
    if (g_popup.window && g_popup.owner == win.frame) CloseExtensionPopup();
}

LRESULT CALLBACK ExtensionButtonProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    BrowserWindow* const win = WindowFromChild(hwnd);
    switch (msg) {
    case WM_MOUSEACTIVATE:
        // A click on it leaves the keyboard where it was and makes no window active; while
        // the popup is open, that leaves it open, for the click to close.
        return MA_NOACTIVATE;
    case WM_SETCURSOR:
        if (LOWORD(lParam) != HTCLIENT) break;
        ::SetCursor(::LoadCursorW(nullptr, IDC_ARROW));
        return TRUE;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
        PaintButton(hwnd, win);
        return 0;
    case WM_LBUTTONDOWN:
    case WM_LBUTTONDBLCLK:
        if (win) {
            win->extensionButtonPressed = hwnd;
            ::SetCapture(hwnd);
            ::InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_LBUTTONUP: {
        const bool pressed = win && std::exchange(win->extensionButtonPressed, nullptr) == hwnd;
        if (::GetCapture() == hwnd) ::ReleaseCapture();
        ::InvalidateRect(hwnd, nullptr, FALSE);
        const RECT rect = ClientRectOf(hwnd);
        const POINT point{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        if (const InstalledExtension* const extension = pressed ? ExtensionOf(*win, hwnd) : nullptr;
            extension && ::PtInRect(&rect, point)) {
            ToggleExtensionPopup(*win, extension->id);
            // It may have been removed on the store's own page, which says nothing of it here.
            LookAtExtensions();
        }
        return 0;
    }
    case WM_CAPTURECHANGED:
        if (win && std::exchange(win->extensionButtonPressed, nullptr)) ::InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    default:
        break;
    }
    return ::DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT CALLBACK ExtensionPopupProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
        PaintPopup(hwnd);
        return 0;
    case WM_TIMER:
        if (wParam == kShowTimer && hwnd == g_popup.window.get()) ShowPopup();
        return 0;
    case WM_ACTIVATE:
        // Another window was clicked: it goes, as Chrome's popup does.
        if (LOWORD(wParam) == WA_INACTIVE && hwnd == g_popup.window.get() &&
            !BelongsToPopup(reinterpret_cast<HWND>(lParam))) {
            PostClose(false);
        }
        break;
    case WM_SETFOCUS:
        if (g_popup.controller) g_popup.controller->MoveFocus(COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC);
        return 0;
    case kMsgClosePopup:
        if (hwnd == g_popup.window.get()) CloseExtensionPopup(wParam != 0);
        return 0;
    default:
        break;
    }
    return ::DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace exodium
