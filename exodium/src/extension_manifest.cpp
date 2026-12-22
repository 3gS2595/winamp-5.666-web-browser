#include "extension_manifest.h"

#include "json_reader.h"
#include "text_util.h"

#include <map>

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
