// Where Winamp's windows were last left on each arrangement of screens, and where a window
// goes that finds itself on screens it has no place on. Nothing here has a window in it:
// winamp_windows.cpp finds Winamp's windows and moves them, and plugin.cpp decides when.
//
// The file the layouts are kept in is text, a line to a record and tabs between its columns,
// as Exodium's files are:
//
//   screen-layouts  1
//   arranged-for    3072x1728@0,0                         the screens the windows are arranged for
//   layout          3072x1728@0,0  double                 a layout, and Winamp's size in it
//   window          main  2234  196  2784  428            a window: its name and its place
//   window          frame Winamp Library  1400  196  2232  834
//   layout          1920x1080@0,0  single
//
// A `window` belongs to the layout before it. A line the reader doesn't know is passed over.
#pragma once

#include <windows.h>

#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace layouts {

// The screens as Winamp sees them, as a name: each monitor's size and where its corner is,
// from the left: "3072x1728@0,0", or "1920x1080@0,0 2560x1440@1920,0" for two. Winamp isn't
// DPI aware, so these are its own pixels: a 3840x2160 screen at 125% is 3072x1728 to it.
[[nodiscard]] std::wstring ScreensName(std::vector<RECT> monitors);

// How Winamp's windows were last left on one arrangement of screens.
struct Layout {
    bool doubleSize = false;
    std::map<std::wstring, RECT, std::less<>> places; // on the screen, by the window's name
};

struct Store {
    std::wstring arrangedFor;                            // the ScreensName the windows are arranged for
    std::map<std::wstring, Layout, std::less<>> layouts; // by ScreensName
};

[[nodiscard]] std::wstring SerializeLayouts(const Store& store);
// Whatever of `text` can be read.
[[nodiscard]] Store ParseLayouts(std::wstring_view text);

// A window's name as it is kept: on one line, with no spaces round it.
[[nodiscard]] std::wstring CleanName(std::wstring_view name);

// Where a window goes that has no place of its own on the screens it finds itself on: onto
// `screen` (the part of one that windows have, its work area), by the least that brings all
// of it there. One too large for the screen keeps its top left corner on it, and is made
// small enough to fit first if it is `sizable`: a row short of the screen's height, where it
// would cover all of the screen.
[[nodiscard]] RECT FitOntoScreen(RECT place, bool sizable, const RECT& screen);

} // namespace layouts
