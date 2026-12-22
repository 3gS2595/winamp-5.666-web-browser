// The extensions page, exodium://extensions: what is installed, each turned on or off, its
// settings opened, and removed.
#pragma once

#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace exodium {

// An extension as the page shows it.
struct ExtensionRow {
    std::string id;
    std::wstring name;
    std::wstring version;
    std::wstring picture; // the address of its picture; empty if it has none that can be shown
    bool on = false;
    bool hasSettings = false;
    std::wstring next;              // the version that goes in when Winamp next starts; empty if none does
    std::vector<std::wstring> asks; // what that asks to be allowed besides, which it waits for
};

// What the page sends: one of these, a line end, and the id of the extension it is about.
inline constexpr std::wstring_view kExtensionsPageUp = L"up"; // of none: the page is there, and to be told what is now
inline constexpr std::wstring_view kExtensionsPageOn = L"on";
inline constexpr std::wstring_view kExtensionsPageOff = L"off";
inline constexpr std::wstring_view kExtensionsPageSettings = L"settings";
inline constexpr std::wstring_view kExtensionsPageRemove = L"remove";
inline constexpr std::wstring_view kExtensionsPageAllow = L"allow"; // its next version, what it asks

// The page, made afresh for every visit. `notice` is said at the top, as after an extension
// couldn't be added.
[[nodiscard]] std::wstring BuildExtensionsPageHtml(std::span<const ExtensionRow> extensions, std::wstring_view notice);
// The script that has a page that is open show what is installed now.
[[nodiscard]] std::wstring ExtensionsPageUpdate(std::span<const ExtensionRow> extensions);

} // namespace exodium
