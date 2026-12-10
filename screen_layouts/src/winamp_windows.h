// Winamp's windows as the layouts know them: which there are, where they are, and how one
// is put somewhere else.
//
// Winamp keeps the places of its windows to itself (the main window's, the equalizer's and
// the playlist editor's in variables of its own, a frame's in its embedWindowState), and
// puts every window back where those say whenever it lays its windows out again: when double
// size or always on top is switched, when the screen changes. Only the code that follows the
// mouse changes them. So a window is moved here the way the mouse moves it: it is sent the
// messages of a drag by its title bar, and Winamp does the moving, and knows of it.
#pragma once

#include <windows.h>

#include <string>
#include <vector>

namespace layouts {

enum class Kind { Main, Equalizer, Playlist, Video, Frame };

struct Window {
    HWND handle = nullptr;
    Kind kind = Kind::Frame;
    // What it is called from one run of Winamp to the next: "main", "eq", "pe", "video", or
    // "frame" and a frame's GUID or title. Empty for a frame Winamp's main window doesn't
    // own, as a browser window of Exodium's, which comes and goes: its places are kept for
    // as long as it is there.
    std::wstring name;
    RECT place{};
    // Whether that is a place to keep: not while it is minimized or maximized, or the main
    // window closed. A hidden window has the place it will be shown at.
    bool hasPlace = false;
};

// The windows of Winamp's that layouts are kept of, the main window first. None with a
// modern skin, which keeps Winamp's windows inside its own.
[[nodiscard]] std::vector<Window> FindWindows(HWND winamp);

[[nodiscard]] bool IsDoubleSize(HWND winamp);
void SetDoubleSize(HWND winamp, bool on);

// Puts a window at `place`, at its size too where the window has a size to change. Says
// whether it got there.
bool PutWindow(HWND winamp, const Window& window, const RECT& place);

// The monitors, as Winamp sees them, and the part of the one nearest `place` that windows
// have (its work area).
[[nodiscard]] std::vector<RECT> Monitors();
[[nodiscard]] RECT ScreenFor(const RECT& place);

// For the test script: the monitors are taken to be these from now on, each all work area.
// None: the real ones again.
void PretendMonitors(std::vector<RECT> monitors);

} // namespace layouts
