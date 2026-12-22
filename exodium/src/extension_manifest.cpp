#include "extension_manifest.h"

#include "json_reader.h"
#include "text_util.h"

#include <algorithm>
#include <map>
#include <set>

namespace exodium {

namespace {

[[nodiscard]] std::wstring JsonText(std::string_view json) {
    if (json.starts_with("\xEF\xBB\xBF")) json.remove_prefix(3);
    return FromUtf8(json);
}

// Reads the value that comes next into `text` if it is a string, and past it if it isn't.
[[nodiscard]] bool ReadText(JsonReader& reader, std::wstring& text) {
    if (!reader.AtString()) return reader.Skip();
    auto value = reader.String();
    if (value) text = std::move(*value);
    return value.has_value();
}

// The same for a page or a file of the extension's: written "popup.html", "/popup.html" or
// "./popup.html", which are one.
[[nodiscard]] bool ReadPath(JsonReader& reader, std::wstring& path) {
    std::wstring text;
    if (!ReadText(reader, text)) return false;
    std::wstring_view rest = text;
    if (rest.starts_with(L"./")) rest.remove_prefix(2);
    while (rest.starts_with(L'/')) rest.remove_prefix(1);
    path = rest;
    return true;
}

using Pictures = std::map<int, std::wstring>; // by their size

// "default_icon" may be the one picture there is, of a size it doesn't say, or like "icons"
// a picture for each of several sizes.
[[nodiscard]] bool ReadPictures(JsonReader& reader, Pictures& pictures) {
    if (!reader.AtObject()) {
        std::wstring only;
        if (!ReadPath(reader, only)) return false;
        if (!only.empty()) pictures.emplace(0, std::move(only));
        return true;
    }
    return reader.Object([&](const std::wstring& size) {
        std::wstring path;
        if (!ReadPath(reader, path)) return false;
        if (const auto pixels = ParseNumber<int>(size); pixels && !path.empty()) pictures[*pixels] = std::move(path);
        return true;
    });
}

[[nodiscard]] std::wstring PictureFor(const Pictures& pictures, int size) {
    if (pictures.empty()) return {};
    const auto enough = pictures.lower_bound(size);
    return enough == pictures.end() ? pictures.rbegin()->second : enough->second;
}

// ---- what an extension is allowed ----

constexpr std::wstring_view kAllSites = L"Read and change all your data on all websites";
constexpr std::wstring_view kVisits = L"Read your browsing history";
constexpr std::wstring_view kBlocks = L"Block content on any page";
constexpr std::wstring_view kSiteIcons = L"Read the icons of the websites you visit";
constexpr std::wstring_view kTopSites = L"Read a list of your most frequently visited websites";
// What one that reads every site can do as it is, which Chrome doesn't say besides.
constexpr std::wstring_view kPartOfAllSites[] = {kVisits, kBlocks, kSiteIcons, kTopSites};

// What Chrome says each permission lets an extension do, which is nothing for the last ones
// (developer.chrome.com/docs/extensions/reference/permissions-list).
struct Permission {
    std::wstring_view name;
    std::wstring_view allows;
};
constexpr Permission kPermissions[] = {
    {L"accessibilityFeatures.modify", L"Change your accessibility settings"},
    {L"accessibilityFeatures.read", L"Read your accessibility settings"},
    {L"bookmarks", L"Read and change your bookmarks"},
    {L"clipboardRead", L"Read data you copy and paste"},
    {L"clipboardWrite", L"Modify data you copy and paste"},
    {L"contentSettings", L"Change your settings that control websites' access to features such as cookies, JavaScript, "
                         L"plugins, geolocation, microphone, camera etc."},
    {L"debugger", L"Access the page debugger backend"},
    {L"debugger", kAllSites},
    {L"declarativeNetRequest", kBlocks},
    {L"declarativeNetRequestFeedback", kVisits},
    {L"desktopCapture", L"Capture content of your screen"},
    {L"downloads", L"Manage your downloads"},
    {L"downloads.open", L"Manage your downloads"},
    {L"downloads.ui", L"Manage your downloads"},
    {L"favicon", kSiteIcons},
    {L"geolocation", L"Detect your physical location"},
    {L"history", L"Read and change your browsing history on all signed-in devices"},
    {L"identity.email", L"Know your email address"},
    {L"management", L"Manage your apps, extensions, and themes"},
    {L"nativeMessaging", L"Communicate with cooperating native applications"},
    {L"notifications", L"Display notifications"},
    {L"pageCapture", kAllSites},
    {L"privacy", L"Change your privacy-related settings"},
    {L"proxy", kAllSites},
    {L"readingList", L"Read and change entries in the reading list"},
    {L"sessions", kVisits}, // which Chrome says only beside "tabs" or "history"
    {L"system.storage", L"Identify and eject storage devices"},
    {L"tabCapture", kAllSites},
    {L"tabGroups", L"View and manage your tab groups"},
    {L"tabs", kVisits},
    {L"topSites", kTopSites},
    {L"ttsEngine", L"Read all text spoken using synthesized speech"},
    {L"webAuthenticationProxy", kAllSites},
    {L"webNavigation", kVisits},
    {L"activeTab", {}},
    {L"alarms", {}},
    {L"audio", {}},
    {L"background", {}},
    {L"browsingData", {}},
    {L"contextMenus", {}},
    {L"cookies", {}},
    {L"declarativeContent", {}},
    {L"declarativeNetRequestWithHostAccess", {}},
    {L"dns", {}},
    {L"fontSettings", {}},
    {L"gcm", {}},
    {L"identity", {}},
    {L"idle", {}},
    {L"offscreen", {}},
    {L"power", {}},
    {L"runtime", {}},
    {L"scripting", {}},
    {L"search", {}},
    {L"sidePanel", {}},
    {L"storage", {}},
    {L"system.cpu", {}},
    {L"system.display", {}},
    {L"system.memory", {}},
    {L"tts", {}},
    {L"unlimitedStorage", {}},
    {L"userScripts", {}},
    {L"webRequest", {}},
    {L"webRequestAuthProvider", {}},
    {L"webRequestBlocking", {}},
};

// What an extension may do as Chrome would say it, but for the sites it may read if that isn't
// all of them: "example.com", or "*.example.com" with all those under it.
struct Allowed {
    std::set<std::wstring> things;
    std::set<std::wstring> sites;
};

// Adds what a permission, or a pattern of sites ("https://*.example.com/*"), allows.
void Allow(Allowed& allowed, const std::wstring& asked) {
    const std::size_t schemeEnd = asked.find(L"://");
    if (asked != L"<all_urls>" && schemeEnd == std::wstring::npos) {
        bool known = false;
        for (const Permission& permission : kPermissions) {
            if (permission.name != asked) continue;
            known = true;
            if (!permission.allows.empty()) allowed.things.emplace(permission.allows);
        }
        if (!known) allowed.things.insert(L"Use \"" + asked + L"\", which Exodium doesn't know");
        return;
    }
    if (asked.starts_with(L"file:")) {
        allowed.things.insert(L"Read the files on this computer");
        return;
    }
    const std::wstring site = asked == L"<all_urls>"
                                  ? L"*"
                                  : asked.substr(schemeEnd + 3, asked.find(L'/', schemeEnd + 3) - (schemeEnd + 3));
    if (site == L"*") allowed.things.emplace(kAllSites);
    else allowed.sites.insert(ToLower(site));
}

// What a manifest asks for of its own accord. What it may ask for later the browser asks the
// user about then ("optional_permissions").
[[nodiscard]] std::optional<Allowed> AskedFor(std::string_view json) {
    const std::wstring text = JsonText(json);
    JsonReader reader(text);
    Allowed allowed;
    const auto readList = [&] {
        return reader.Array([&] {
            std::wstring asked;
            if (!ReadText(reader, asked)) return false;
            if (!asked.empty()) Allow(allowed, asked);
            return true;
        });
    };
    const bool read = reader.Object([&](const std::wstring& key) {
        if (key == L"permissions" || key == L"host_permissions") return readList();
        if (key != L"content_scripts") return reader.Skip();
        return reader.Array([&] {
            return reader.Object([&](const std::wstring& name) { return name == L"matches" ? readList() : reader.Skip(); });
        });
    });
    if (!read || !reader.AtEnd()) return std::nullopt;
    return allowed;
}

// Whether one that may read `have` may read `site`, both as Allowed has them.
[[nodiscard]] bool Covers(std::wstring_view have, std::wstring_view site) {
    if (have == site) return true;
    if (!have.starts_with(L"*.")) return false;
    const std::wstring_view under = have.substr(1); // ".example.com"
    if (site.starts_with(L"*.")) site.remove_prefix(1);
    return site.ends_with(under) || site == under.substr(1);
}

[[nodiscard]] std::wstring SiteText(std::wstring_view site) {
    std::wstring text = L"Read and change your data on ";
    if (site.starts_with(L"*.")) return text.append(L"all ").append(site.substr(2)).append(L" sites");
    return text.append(site);
}

} // namespace

std::optional<ExtensionManifest> ReadExtensionManifest(std::string_view json, int iconSize) {
    const std::wstring text = JsonText(json);
    JsonReader reader(text);
    ExtensionManifest manifest;
    std::wstring optionsPage;    // "options_page", the older way to say it
    std::wstring optionsUiPage;  // "options_ui"."page", which Chrome goes by if both are there
    Pictures buttonPictures, pictures;
    const bool read = reader.Object([&](const std::wstring& key) {
        if (key == L"name") return ReadText(reader, manifest.name);
        if (key == L"version") return ReadText(reader, manifest.version);
        if (key == L"default_locale") return ReadText(reader, manifest.defaultLocale);
        if (key == L"options_page") return ReadPath(reader, optionsPage);
        if (key == L"icons") return ReadPictures(reader, pictures);
        if (key == L"theme") manifest.isTheme = true;
        if (key == L"options_ui" && reader.AtObject()) {
            return reader.Object([&](const std::wstring& name) {
                return name == L"page" ? ReadPath(reader, optionsUiPage) : reader.Skip();
            });
        }
        if (key == L"action" && reader.AtObject()) {
            return reader.Object([&](const std::wstring& name) {
                if (name == L"default_popup") return ReadPath(reader, manifest.popup);
                if (name == L"default_icon") return ReadPictures(reader, buttonPictures);
                return reader.Skip();
            });
        }
        return reader.Skip();
    });
    if (!read || !reader.AtEnd() || manifest.name.empty() || manifest.version.empty()) return std::nullopt;
    manifest.optionsPage = optionsUiPage.empty() ? std::move(optionsPage) : std::move(optionsUiPage);
    manifest.icon = PictureFor(buttonPictures.empty() ? pictures : buttonPictures, iconSize);
    return manifest;
}

std::vector<std::wstring> NewlyAsked(std::string_view current, std::string_view next) {
    const std::optional<Allowed> asked = AskedFor(next);
    if (!asked) return {L"Something Exodium couldn't read"};
    const Allowed allowed = AskedFor(current).value_or(Allowed{});
    const std::wstring allSites(kAllSites);
    const bool all = allowed.things.contains(allSites) || asked->things.contains(allSites);
    std::vector<std::wstring> newly;
    for (const std::wstring& thing : asked->things) {
        if (allowed.things.contains(thing) || (all && std::ranges::contains(kPartOfAllSites, thing))) continue;
        newly.push_back(thing);
    }
    for (const std::wstring& site : asked->sites) {
        if (all || std::ranges::any_of(allowed.sites, [&](const std::wstring& have) { return Covers(have, site); })) continue;
        newly.push_back(SiteText(site));
    }
    return newly;
}

std::optional<std::wstring_view> ManifestMessage(std::wstring_view text) noexcept {
    constexpr std::wstring_view kBefore = L"__MSG_", kAfter = L"__";
    if (text.size() <= kBefore.size() + kAfter.size() || !text.starts_with(kBefore) || !text.ends_with(kAfter)) {
        return std::nullopt;
    }
    return text.substr(kBefore.size(), text.size() - kBefore.size() - kAfter.size());
}

std::optional<std::wstring> LocaleMessage(std::string_view json, std::wstring_view name) {
    const std::wstring text = JsonText(json);
    JsonReader reader(text);
    std::optional<std::wstring> message;
    const bool read = reader.Object([&](const std::wstring& key) {
        if (!EqualsIgnoreCase(key, name) || !reader.AtObject()) return reader.Skip();
        return reader.Object([&](const std::wstring& part) {
            if (part != L"message") return reader.Skip();
            message = reader.String();
            return message.has_value();
        });
    });
    return read ? message : std::nullopt;
}

} // namespace exodium
