// What Exodium shows and opens of an extension, read out of its manifest: its name, its
// picture, the pages its toolbar button and its settings are, and what it asks to be allowed.
// No window and no files here; extensions.cpp hands it what it read.
#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace exodium {

struct ExtensionManifest {
    std::wstring name;          // as written: ManifestMessage says whether it stands for another text
    std::wstring version;
    std::wstring defaultLocale; // the folder in _locales its texts are in, if it has them there
    // Pages and files of the extension's, as they come after its address and a '/'. Empty
    // for one it doesn't have.
    std::wstring popup;       // what its toolbar button opens
    std::wstring optionsPage; // its settings
    std::wstring icon;        // its toolbar picture
    bool isTheme = false;     // colours and pictures for Chrome's own windows, and no extension
};
// Nothing for a manifest that isn't a JSON object, or has no name or no version. Of the
// pictures the extension has, `icon` is the smallest of at least `iconSize` pixels, or else
// the largest.
[[nodiscard]] std::optional<ExtensionManifest> ReadExtensionManifest(std::string_view json, int iconSize);

// What the next version of an extension asks to be allowed that the one in use isn't, each as
// Chrome says it when it asks. What Chrome says nothing of isn't among them, nor what the one
// in use can do by another of its permissions.
[[nodiscard]] std::vector<std::wstring> NewlyAsked(std::string_view current, std::string_view next);

// The message a text of a manifest's stands for, if it does: "extName" for "__MSG_extName__".
[[nodiscard]] std::optional<std::wstring_view> ManifestMessage(std::wstring_view text) noexcept;
// A message out of an extension's _locales\<locale>\messages.json. Chrome doesn't mind the
// case of its name.
[[nodiscard]] std::optional<std::wstring> LocaleMessage(std::string_view json, std::wstring_view name);

} // namespace exodium
