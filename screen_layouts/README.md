# Screen Layouts

`gen_screen_layouts.dll`, a Winamp general purpose plugin of its own, unrelated to the
browser. It keeps an arrangement of Winamp's windows for each screen Winamp is used on, and
puts the windows back into it whenever the screen changes: a 4K desktop used at its desk,
and from a laptop over Parsec at 1080p, each has its own.

## What Winamp does without it

Winamp keeps one place for each of its windows. When the screen gets smaller, it moves every
window that is wholly off the new screen to within ten pixels of its right or bottom edge
(measured on 5.666 at 1920x1080, 2026-12-10: the main window and the playlist editor at
x=1910, the equalizer and the Waveform Seeker at 1910,1070). Those are then its places:
it keeps them when it exits, so the arrangement made on the large screen is gone as well,
and the one made on the small screen goes the same way the next time.

## What the plugin does

- **An arrangement for each screen.** Where each window is, how large, and whether Winamp
  is in double size. While the screen stays as it is, whatever is done to the windows is
  that screen's arrangement: nothing has to be saved by hand.
- **When the screen changes**, each window is put where it was last left on the screen
  there is now, and double size is switched to what it was there. A change is acted on once
  the screen has stayed the same for half a second, after Winamp's own moving of windows.
- **When Winamp starts** on another screen than it was closed on, the same is done, whatever
  places `winamp.ini` has. Started on the same screen, nothing is moved.
- **The first time on a screen**, there is nothing to go back to: each window that hangs off
  the screen is brought onto it by the least that does it, a browser window or another frame
  made smaller if it is larger than the screen, and the rest stay where they are. Arranged
  once, that is the screen's arrangement from then on. A frame brought onto a screen this
  way never covers all of it: it is left a row short at the bottom, as Exodium's maximized
  windows are, since AltSnap and a taskbar that hides itself take a window that does for a
  full screen one.
- **Hidden windows** are put where they belong too, for when they are next shown: the
  equalizer closed while the screen changes opens where it was left on that screen. A
  window that is minimized or maximized at the time is put there once it is neither.

A screen is known by what Winamp sees of it: every monitor's size and where its corner is,
as `1920x1080@0,0`. Winamp isn't DPI aware, so those are its own pixels: a 3840x2160 screen
at 125% is `3072x1728@0,0`, and another scale is another screen, as its places would be
other places. Two monitors are one arrangement of screens, `1920x1080@0,0 2560x1440@1920,0`.

## Which windows

- Winamp's main window, the equalizer, the playlist editor and the video window.
- The frames Winamp's main window owns: the Media Library, the visualizers, other plugins'
  windows such as the Waveform Seeker. A frame is known from one run of Winamp to the next
  by the GUID its plugin gave it, or else by its title.
- Frames nothing owns, which are Exodium's browser windows: they come and go, so their
  places are kept for as long as the window is there, and not from one run of Winamp to the
  next. Where they open is Exodium's doing.

With a modern skin, which keeps Winamp's windows inside windows of its own, the plugin does
nothing.

The arrangements are kept in `Plugins\screen_layouts.txt` in Winamp's settings folder
(`layouts.h` describes its lines), written two seconds after the last change and once more
as Winamp exits. Deleting it starts over.

## How a window is moved

Winamp keeps the places of its windows to itself: the main window's, the equalizer's and
the playlist editor's in variables of its own, a frame's in the `embedWindowState` its plugin
gave it. Whenever it lays its windows out again (double size or always on top switched, the
screen changed) every window goes back to where those say, and they are what it writes to
`winamp.ini`. No message sets them. Only the code that follows the mouse changes them, and
that code takes everything from the mouse messages it is sent, never from where the mouse
really is.

So a window is moved the way the mouse moves it: it is sent a press on its title bar, a move
to where that point is to be, and the release (`winamp_windows.cpp`). Winamp does the moving
and knows of it. What was found doing that, on 5.666:

- Shift is held (unless snapping is turned off in Winamp's preferences, when it is the other
  way round): otherwise the window snaps to the others and to the screen's edges, and the
  main window takes the windows docked to it along.
- The main window and the equalizer halve the mouse's coordinates while they are drawn at
  double size.
- The playlist editor and the video window are sized from the grip in their corner the same
  way. A frame's size Winamp takes from the frame, so that is set as any window's is.
- A hidden window can be dragged like any other.
- The playlist editor lets the first drag after Winamp starts go by. A window that isn't
  where it was put is put there again, up to three times, which also gets past Jump to File
  Extra taking one change of a frame's width for itself.

## Building and testing

```
msbuild screen_layouts\screen_layouts.vcxproj /p:Configuration=Release /p:Platform=Win32
msbuild screen_layouts\tests\screen_layouts_tests.vcxproj /p:Configuration=Release /p:Platform=Win32
bin\Win32\Release\screen_layouts_tests.exe
powershell -ExecutionPolicy Bypass -File tools\screen-layouts-test.ps1
```

The unit tests cover the screens' names, the file, and bringing a window onto a screen.

The script runs the plugin in a scratch copy of Winamp (copied once to
`%TEMP%\screen-layouts-test`, its settings afresh each run), on a desktop of its own. The
real screen can't be changed for a test, so the plugin is told to take it for a smaller one
(1280x720) and for the real one again: a first start with the playlist editor kept off the
screen, every kind of window put somewhere and sized, Winamp laying its windows out again,
an arrangement made on each screen and found again on each, double size with it, the
equalizer closed while the screen changes, Winamp closed on one screen and started on the
other, and started again on the same. With `gen_browser.dll` and `WebView2Loader.dll`
beside the plugin, it then has Exodium in the same Winamp, for a browser window: put
somewhere, brought onto the smaller screen, back and forth, and maximized while the screen
changes. It needs one screen of 1600x1000 or more.

The plugin takes the script's commands as `WM_COPYDATA` (`dwData` `'SLT1'`) to its
message-only window (class `ScreenLayoutsHost`): `look` (what its timer does), `screens`
with a width and a height (the screen is taken to be that from now on; without them, the
real one again), `put` with a window's handle and a place, `dump` with a file to write what
it sees to, and `save`.

To install, copy `bin\Win32\Release\gen_screen_layouts.dll` into Winamp's `Plugins` folder
and restart Winamp.

## Where things are

```
src\plugin.cpp           the plugin: the look twice a second, and what it does about what it sees
src\winamp_windows.cpp   Winamp's windows: finding them, their names, moving and sizing one
src\layouts.cpp          the arrangements and their file; bringing a window onto a screen
tests\                   unit tests for layouts.cpp
```

The file is read and written with Exodium's text helpers (`exodium\src\text_util.cpp`),
which the project builds in.

## Not tested

- A screen that really changes. The script has the plugin take the screen for another size;
  Windows changing it, and the scale with it, wasn't tried, as it would have changed the
  screen in use.
- Sizing the video window (it is sized as the playlist editor is, by the same code; moving
  it was tried, hidden).
- More than one monitor, and a modern skin.
