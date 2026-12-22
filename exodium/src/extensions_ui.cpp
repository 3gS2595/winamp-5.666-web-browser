// What the extensions page shows of the browser's extensions, and what a click on it does.
// What the page looks like is extensions_page.h's to say, and what an extension is
// extensions.cpp's.
#include "browser.h"

#include "extensions_page.h"

#include <algorithm>

namespace exodium {

namespace {

[[nodiscard]] std::vector<ExtensionRow> Rows() {
    std::vector<ExtensionRow> rows;
    for (const InstalledExtension& extension : g_app.extensions.installed) {
        rows.push_back({.id = extension.id,
                        .name = extension.name,
                        .version = extension.version,
                        .picture = extension.picture,
                        .on = IsExtensionOn(extension),
                        .hasSettings = !extension.optionsPage.empty(),
                        .next = extension.next,
                        .asks = extension.asks});
    }
    return rows;
}

} // namespace

std::wstring ExtensionsPageHtml() {
    return BuildExtensionsPageHtml(Rows(), std::exchange(g_app.extensionsNotice, {}));
}

void OnExtensionsPageMessage(BrowserWindow& win, std::wstring_view message) {
    const std::size_t lineEnd = message.find(L'\n');
    if (lineEnd == std::wstring_view::npos) return;
    const std::wstring_view what = message.substr(0, lineEnd);
    if (what == kExtensionsPageUp) {
        LookAtExtensions(); // one may have been removed on the store's page
        return;
    }
    const InstalledExtension* const extension = FindExtension(ToUtf8(message.substr(lineEnd + 1)));
    if (!extension) return;
    if (what == kExtensionsPageOn || what == kExtensionsPageOff) {
        TurnExtension(*extension, what == kExtensionsPageOn);
    } else if (what == kExtensionsPageSettings) {
        if (!extension->optionsPage.empty()) NewTab(win, ExtensionUrl(extension->id, extension->optionsPage));
    } else if (what == kExtensionsPageRemove) {
        RemoveExtension(*extension);
    } else if (what == kExtensionsPageAllow) {
        AllowNextVersion(*extension);
    }
}

// Left unloaded until it is looked at, with what it is for as its title until then.
bool PutExtensionsPageBehind() {
    BrowserWindow* const win = FrontUserWindow();
    if (!win) return false;
    AddTab(*win, L"An extension's update waits").pendingUrl = kExtensionsUrl;
    LayoutToolbarAndTabs(*win);
    return true;
}

void RefreshExtensionsPages() {
    std::wstring update; // made for the first page there is to tell
    for (const auto& win : g_app.windows) {
        for (const Tab& tab : win->tabs) {
            if (!tab.webview || ComString(tab.webview.Get(), &ICoreWebView2::get_Source) != kExtensionsUrl) continue;
            if (update.empty()) update = ExtensionsPageUpdate(Rows());
            tab.webview->ExecuteScript(update.c_str(), nullptr);
        }
    }
}

} // namespace exodium
