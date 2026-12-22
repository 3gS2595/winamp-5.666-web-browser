#include "test_framework.h"

#include "extension_manifest.h"

using namespace exodium;

TEST_CASE(ReadsWhatExodiumShowsOfAnExtension) {
    const auto manifest = ReadExtensionManifest(R"({
   "manifest_version": 3,
   "action": {
      "default_icon": { "16": "img/icon_16.png", "32": "img/icon_32.png", "64": "img/icon_64.png" },
      "default_popup": "popup.html"
   },
   "background": { "service_worker": "/js/background.js", "type": "module" },
   "default_locale": "en",
   "icons": { "128": "img/icon_128.png" },
   "name": "__MSG_extName__",
   "options_page": "dashboard.html",
   "version": "2026.1218.1630"
})",
                                                32);
    EXPECT(manifest.has_value());
    if (!manifest) return;
    EXPECT_EQ(manifest->name, L"__MSG_extName__");
    EXPECT_EQ(manifest->version, L"2026.1218.1630");
    EXPECT_EQ(manifest->defaultLocale, L"en");
    EXPECT_EQ(manifest->popup, L"popup.html");
    EXPECT_EQ(manifest->optionsPage, L"dashboard.html");
    EXPECT_EQ(manifest->icon, L"img/icon_32.png");
    EXPECT(!manifest->isTheme);
}

TEST_CASE(KnowsAThemeFromAnExtension) {
    const auto theme = ReadExtensionManifest(
        R"({"manifest_version": 2, "version": "3", "name": "Just Black", "theme": {"colors": {"frame": [0, 0, 0]}}})", 32);
    EXPECT(theme && theme->isTheme);
}

TEST_CASE(TakesTheExtensionPictureNearestTheSizeWanted) {
    const auto icon = [](std::string_view more, int size) {
        const auto manifest = ReadExtensionManifest(R"({"name": "x", "version": "1", )" + std::string(more) + "}", size);
        return manifest ? manifest->icon : L"(unread)";
    };
    constexpr std::string_view several = R"("icons": {"48": "48.png", "16": "16.png", "128": "128.png"})";
    EXPECT_EQ(icon(several, 16), L"16.png");
    EXPECT_EQ(icon(several, 32), L"48.png");
    EXPECT_EQ(icon(several, 500), L"128.png"); // the largest there is
    // The toolbar button's own comes before the extension's, even as one of no said size.
    EXPECT_EQ(icon(R"("icons": {"32": "a.png"}, "action": {"default_icon": "/b.png"})", 32), L"b.png");
    EXPECT_EQ(icon(R"("icons": {"32": "a.png"}, "action": {})", 32), L"a.png");
    EXPECT_EQ(icon(R"("description": "none")", 32), L"");
    EXPECT_EQ(icon(R"("icons": {"big": "a.png", "32": 5})", 32), L"");
}

TEST_CASE(TakesAnExtensionsPagesHoweverTheyAreWritten) {
    const auto pages = [](std::string_view more) {
        const auto manifest = ReadExtensionManifest(R"({"name": "x", "version": "1", )" + std::string(more) + "}", 32);
        return manifest ? manifest->popup + L"|" + manifest->optionsPage : L"(unread)";
    };
    EXPECT_EQ(pages(R"("action": {"default_popup": "/ui/popup.html?a=1"})"), L"ui/popup.html?a=1|");
    EXPECT_EQ(pages(R"("action": {"default_popup": "./popup.html"}, "options_ui": {"page": "o.html", "open_in_tab": true})"),
              L"popup.html|o.html");
    // Chrome goes by options_ui if both are there, wherever they are.
    EXPECT_EQ(pages(R"("options_ui": {"page": "new.html"}, "options_page": "old.html")"), L"|new.html");
    EXPECT_EQ(pages(R"("options_page": "old.html")"), L"|old.html");
    // One without a popup, and one whose manifest has something else there.
    EXPECT_EQ(pages(R"("action": {})"), L"|");
    EXPECT_EQ(pages(R"("action": null, "options_ui": false, "options_page": 7)"), L"|");
}

TEST_CASE(RefusesWhatIsNoExtensionManifest) {
    EXPECT(ReadExtensionManifest("\xEF\xBB\xBF{\"name\": \"x\", \"version\": \"1\"}", 32).has_value());
    EXPECT(!ReadExtensionManifest("", 32));
    EXPECT(!ReadExtensionManifest("[]", 32));
    EXPECT(!ReadExtensionManifest(R"({"name": "x"})", 32));
    EXPECT(!ReadExtensionManifest(R"({"version": "1"})", 32));
    EXPECT(!ReadExtensionManifest(R"({"name": "x", "version": "1")", 32));
    EXPECT(!ReadExtensionManifest(R"({"name": "x", "version": "1"} more)", 32));
}

TEST_CASE(LooksUpAManifestsTexts) {
    EXPECT(ManifestMessage(L"__MSG_extName__") == L"extName");
    EXPECT(!ManifestMessage(L"uBlock"));
    EXPECT(!ManifestMessage(L"__MSG___"));
    EXPECT(!ManifestMessage(L"__MSG_x"));

    constexpr std::string_view messages = R"({
   "other": { "message": "no" },
   "extName": { "description": "its name", "message": "uBlock Origin Lite", "placeholders": { "a": { "content": "b" } } }
})";
    EXPECT(LocaleMessage(messages, L"extName") == L"uBlock Origin Lite");
    EXPECT(LocaleMessage(messages, L"EXTNAME") == L"uBlock Origin Lite");
    EXPECT(!LocaleMessage(messages, L"missing"));
    EXPECT(!LocaleMessage("", L"extName"));
    EXPECT(!LocaleMessage(R"({"extName": {"message": 3}})", L"extName"));
}
