// What Bitwarden needs of Exodium beyond what any extension gets (extensions.cpp,
// extension_popup.cpp): the browser process kept up while it is on, its window for unlocking
// the vault, and its shortcut.
#include "browser.h"

#include "text_util.h"

namespace exodium {

namespace {

using Microsoft::WRL::Callback;

// ---- keeping the browser process up ----
//
// Bitwarden keeps an unlocked vault's key in the browser process's memory, and nowhere
// else unless told to: its lock is "on browser restart" to begin with. So the vault locks
// whenever that process ends, and WebView2 ends it as soon as the last webview goes, which
// is when every window of Exodium's has been closed, while Winamp goes on. Then the next
// login asked for brings Bitwarden's "Unlock your account" up instead of the logins.
//
// So while Bitwarden is on, a webview of the user's profile that is never shown keeps the
// process up until Winamp exits, as Chrome stays up while a window of its is open. It shows
// nothing (it stays on about:blank), is asked to use as little memory as it can, and is no
// tab: only the debugging port's tools see it, and they are shown their own tabs alone
// (exodium_mcp.mjs).

struct Keeper {
    UniqueWindow window; // hidden, its parent
    WebViewController controller;
    bool pending = false;
    int generation = 0; // goes up whenever it is let go, so that a late answer is let be
};
Keeper g_keeper;

void LetBrowserProcessGo() {
    ++g_keeper.generation;
    g_keeper.pending = false;
    g_keeper.controller.Close(); // before its parent, which would take it along
    g_keeper.window.reset();
}

void KeepBrowserProcessUp() {
    if (!g_app.environment || g_app.shutDown || g_keeper.controller || g_keeper.pending) return;
    if (!g_keeper.window) {
        g_keeper.window.reset(::CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"STATIC", L"Exodium", WS_POPUP, 0,
                                                0, 1, 1, nullptr, nullptr, g_app.instance, nullptr));
        if (!g_keeper.window) return;
    }
    const int generation = ++g_keeper.generation;
    g_keeper.pending = true;
    const HRESULT started = g_app.environment->CreateCoreWebView2Controller(
        g_keeper.window.get(),
        Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>(
            [generation](HRESULT result, ICoreWebView2Controller* controller) -> HRESULT {
                if (generation != g_keeper.generation) {
                    if (controller) controller->Close();
                    return S_OK;
                }
                g_keeper.pending = false;
                if (FAILED(result) || !controller) {
                    LogFailure(L"Keeping the browser process up for Bitwarden", FAILED(result) ? result : E_FAIL);
                    return S_OK;
                }
                controller->put_IsVisible(FALSE);
                ComPtr<ICoreWebView2> webview;
                ComPtr<ICoreWebView2_19> webview19;
                if (SUCCEEDED(controller->get_CoreWebView2(&webview)) && webview && SUCCEEDED(webview.As(&webview19))) {
                    webview19->put_MemoryUsageTargetLevel(COREWEBVIEW2_MEMORY_USAGE_TARGET_LEVEL_LOW);
                }
                g_keeper.controller = WebViewController(controller);
                return S_OK;
            })
            .Get());
    if (FAILED(started)) {
        g_keeper.pending = false;
        LogFailure(L"Keeping the browser process up for Bitwarden", started);
    }
}

} // namespace

void FollowBitwarden() {
    if (IsExtensionOn(kBitwardenId)) KeepBrowserProcessUp();
    else LetBrowserProcessGo();
}

bool IsBitwardenKey(WPARAM key, Modifiers mods) noexcept {
    return mods == kCtrlShift && key == 'Y';
}

// ---- unlocking the vault ----

bool IsBitwardenUnlockPopout(std::wstring_view url) {
    // As Bitwarden's own code names it: popup/index.html?uilocation=popout&singleActionPopout=auth_unlockExtension
    const std::wstring page = ExtensionUrl(kBitwardenId, L"popup/index.html?");
    const std::wstring_view query = url.substr(0, url.find(L'#'));
    return query.starts_with(page) && query.contains(L"uilocation=popout") &&
           query.contains(L"singleActionPopout=auth_unlockExtension");
}

// The popup goes once Bitwarden goes on from its lock page to its tabs, as its own window for
// that would: the page in view has the keyboard back, for the login asked for. Bitwarden
// can't close it itself: it closes that window of its, and brings the page back to the front,
// through calls WebView2 doesn't pass on.
bool OpenBitwardenPopupToUnlock(BrowserWindow& win) {
    if (win.isPrivate) return false;
    return OpenExtensionPopup(win, kBitwardenId, [sawLockPage = false](std::wstring_view url) mutable {
        // The route in Bitwarden's page, after the '#': "/lock", "/tabs/vault".
        const std::size_t hash = url.find(L'#');
        const std::wstring_view route = hash == std::wstring_view::npos ? std::wstring_view() : url.substr(hash + 1);
        if (route.starts_with(L"/lock")) sawLockPage = true;
        return sawLockPage && route.starts_with(L"/tabs/");
    });
}

} // namespace exodium
