<#
.SYNOPSIS
Runs gen_playlist_covers.dll in a scratch copy of Winamp, out of sight, and checks it.

.DESCRIPTION
Copies Winamp and its settings to -ScratchDir (the first time), puts the plug-in in,
replaces the media library's saved playlists in the copy with two of silent songs it
makes (album tags, covers in the files and a folder.jpg), and starts that Winamp with a
window class of its own, beside the real one, on a desktop of its own, the library open
on the first playlist. It checks the covers in the library's playlist view through sent
mouse messages, the library's tree, and the pane's probe message, and saves screenshots
in -ScratchDir\shots.

With -MusicFolder the library's playlist is every song in that folder instead. Nothing is
played then; it says how long the tags and the covers take, the first time and from the
cache.
#>
param(
    [string]$PluginPath = "$PSScriptRoot\..\bin\Win32\Release\gen_playlist_covers.dll",
    [string]$WinampDir = "$env:USERPROFILE\Documents\Winamp",
    [string]$SettingsDir = "$env:APPDATA\Winamp",
    [string]$ScratchDir = "$env:TEMP\playlist-covers-test",
    [string]$MusicFolder = "",
    [string]$Instance = "PlaylistCoversTest",
    # Only screenshots: the covers in a playlist, then the library's own Audio view (from
    # the copy of the user's library), to compare them.
    [switch]$Look,
    [switch]$OnScreen,
    [switch]$OnOwnDesktop
)

$ErrorActionPreference = "Stop"
$wa = Join-Path $ScratchDir "Winamp"
$ini = Join-Path $ScratchDir "settings"
$media = Join-Path $ScratchDir "media"

if (-not $OnScreen -and -not $OnOwnDesktop) {
    & "$PSScriptRoot\own-desktop.ps1" -Script $PSCommandPath -Parameters $PSBoundParameters -Desktop $Instance -Winamp "$wa\winamp.exe"
    exit $LASTEXITCODE
}

. "$PSScriptRoot\test-common.ps1"

# The library's tree: a tree view item's text has to be read in Winamp's own memory.
Add-Type @"
using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using System.Text;
public static class LibraryTree {
    [DllImport("user32.dll", EntryPoint="SendMessageW")] static extern IntPtr SendMessage(IntPtr h, uint m, IntPtr w, IntPtr l);
    [DllImport("kernel32.dll")] static extern IntPtr OpenProcess(uint access, bool inherit, uint pid);
    [DllImport("kernel32.dll")] static extern bool CloseHandle(IntPtr h);
    [DllImport("kernel32.dll")] static extern IntPtr VirtualAllocEx(IntPtr p, IntPtr at, IntPtr size, uint type, uint protect);
    [DllImport("kernel32.dll")] static extern bool VirtualFreeEx(IntPtr p, IntPtr at, IntPtr size, uint type);
    [DllImport("kernel32.dll")] static extern bool WriteProcessMemory(IntPtr p, IntPtr at, byte[] data, IntPtr size, out IntPtr done);
    [DllImport("kernel32.dll")] static extern bool ReadProcessMemory(IntPtr p, IntPtr at, byte[] data, IntPtr size, out IntPtr done);
    // A tree view item's text in another process (Winamp's, 32-bit): the TVITEMW and the
    // text have to be in its memory.
    static string TreeText(IntPtr tree, IntPtr process, IntPtr memory, IntPtr item) {
        uint at = (uint)memory.ToInt64();
        byte[] tv = new byte[40];
        BitConverter.GetBytes(1).CopyTo(tv, 0);                         // mask: TVIF_TEXT
        BitConverter.GetBytes((uint)item.ToInt64()).CopyTo(tv, 4);      // hItem
        BitConverter.GetBytes(at + 64).CopyTo(tv, 16);                  // pszText
        BitConverter.GetBytes(256).CopyTo(tv, 20);                      // cchTextMax
        IntPtr done;
        WriteProcessMemory(process, memory, tv, (IntPtr)40, out done);
        SendMessage(tree, 0x113E, IntPtr.Zero, memory);                // TVM_GETITEMW
        byte[] text = new byte[512];
        ReadProcessMemory(process, (IntPtr)(long)(at + 64), text, (IntPtr)512, out done);
        string s = Encoding.Unicode.GetString(text);
        int end = s.IndexOf('\0');
        return end >= 0 ? s.Substring(0, end) : s;
    }
    public static IntPtr FindTreeItem(IntPtr tree, uint pid, string text) {
        IntPtr process = OpenProcess(0x0438, false, pid);
        if (process == IntPtr.Zero) return IntPtr.Zero;
        IntPtr memory = VirtualAllocEx(process, IntPtr.Zero, (IntPtr)1024, 0x3000, 0x04);
        try {
            var pending = new Stack<IntPtr>();
            pending.Push(SendMessage(tree, 0x110A, IntPtr.Zero, IntPtr.Zero)); // TVGN_ROOT
            while (pending.Count > 0) {
                for (IntPtr item = pending.Pop(); item != IntPtr.Zero; item = SendMessage(tree, 0x110A, (IntPtr)1, item)) {
                    if (TreeText(tree, process, memory, item) == text) return item;
                    SendMessage(tree, 0x1102, (IntPtr)2, item);                    // TVM_EXPAND, TVE_EXPAND
                    IntPtr child = SendMessage(tree, 0x110A, (IntPtr)4, item);    // TVGN_CHILD
                    if (child != IntPtr.Zero) pending.Push(child);
                }
            }
            return IntPtr.Zero;
        } finally {
            VirtualFreeEx(process, memory, IntPtr.Zero, 0x8000);
            CloseHandle(process);
        }
    }
}
"@

function Probe($view, [int]$what) { [int64][W]::SendMessageP($view, 0x8009, [IntPtr]$what, [IntPtr]::Zero) }
function PointOf($view, [int]$what) {
    $packed = Probe $view $what
    if ($packed -lt 0) { return $null }
    @([int]($packed -band 0xFFFF), [int](($packed -shr 16) -band 0xFFFF))
}
# Sent rather than posted, so that each is handled before the next check: Windows hands a
# thread the messages sent to it ahead of the ones posted.
function Click($view, $point, [switch]$Double) {
    $l = LParam $point[0] $point[1]
    [void][W]::SendMessageP($view, 0x201, [IntPtr]1, $l)
    [void][W]::SendMessageP($view, 0x202, [IntPtr]0, $l)
    if ($Double) {
        [void][W]::SendMessageP($view, 0x203, [IntPtr]1, $l)
        [void][W]::SendMessageP($view, 0x202, [IntPtr]0, $l)
    }
}

# ---- The scratch Winamp

if (-not (Test-Path "$wa\winamp.exe")) { CopyWinamp; CopySettings }
Copy-Item $PluginPath "$wa\Plugins\gen_playlist_covers.dll" -Force

# ---- Songs

function MakeCover([string]$source, [string]$path) {
    & $ffmpeg -hide_banner -loglevel error -y -f lavfi -i $source -frames:v 1 $path
}

$songs = @()
if (-not $MusicFolder) {
    if (-not (Test-Path "$media\done.txt")) {
        "Making silent test songs in $media ..."
        Remove-Item $media -Recurse -Force -ErrorAction SilentlyContinue
        New-Item -ItemType Directory -Force "$media\covers" | Out-Null
        MakeCover "testsrc=size=500x500" "$media\covers\red.jpg"
        MakeCover "smptebars=size=640x360" "$media\covers\wide.jpg"
        MakeCover "testsrc2=size=300x300" "$media\covers\single1.jpg"
        MakeCover "rgbtestsrc=size=400x400" "$media\covers\single2.jpg"
        New-Item -ItemType Directory -Force "$media\Folder Band - Folder Art" | Out-Null
        MakeCover "mandelbrot=size=600x600" "$media\Folder Band - Folder Art\folder.jpg"
        foreach ($n in 1..3) {
            MakeSong "$media\Band A - Red Album\0$n Red $n.mp3" @{title = "Red Song $n"; artist = "Band A"; album = "Red Album"; album_artist = "Band A"} "$media\covers\red.jpg"
        }
        $artists = @("Xenia", "Yusuf", "Zora")
        foreach ($n in 1..3) {
            MakeSong "$media\Compilation\0$n Wide $n.mp3" @{title = "Wide Song $n"; artist = $artists[$n - 1]; album = "Wide Compilation"} "$media\covers\wide.jpg"
        }
        foreach ($n in 1..2) {
            MakeSong "$media\Folder Band - Folder Art\0$n Folder $n.mp3" @{title = "Folder Song $n"; artist = "Folder Band"; album = "Folder Art"} ""
        }
        MakeSong "$media\singles\Solo - Single One.mp3" @{title = "Single One"; artist = "Solo"} "$media\covers\single1.jpg"
        MakeSong "$media\singles\Duo - Single Two.mp3" @{title = "Single Two"; artist = "Duo"} "$media\covers\single2.jpg"
        MakeSong "$media\singles\Some Artist - No Tags.mp3" @{} ""
        MakeSong "$media\singles\Title Only.mp3" @{title = "Title Only"} ""
        MakeSong "$media\Band A bonus\Red Bonus.mp3" @{title = "Red Bonus"; artist = "Band A"; album = "Red Album"; album_artist = "Band A"} "$media\covers\red.jpg"
        Set-Content "$media\done.txt" "made"
    }
    $songs = @(
        "$media\Band A - Red Album\01 Red 1.mp3", "$media\Band A - Red Album\02 Red 2.mp3", "$media\Band A - Red Album\03 Red 3.mp3",
        "$media\Compilation\01 Wide 1.mp3", "$media\Compilation\02 Wide 2.mp3", "$media\Compilation\03 Wide 3.mp3",
        "$media\Folder Band - Folder Art\01 Folder 1.mp3", "$media\Folder Band - Folder Art\02 Folder 2.mp3",
        "$media\singles\Solo - Single One.mp3", "$media\singles\Duo - Single Two.mp3",
        "$media\singles\Some Artist - No Tags.mp3", "$media\singles\Title Only.mp3",
        "$media\Band A bonus\Red Bonus.mp3")
} else {
    # (-Include does nothing with -LiteralPath in Windows PowerShell.)
    $songs = @(Get-ChildItem -LiteralPath $MusicFolder -Recurse -File |
               Where-Object { $_.Extension -in ".mp3", ".m4a", ".flac", ".ogg" } | Sort-Object FullName | ForEach-Object FullName)
    "Playlist: $($songs.Count) songs from $MusicFolder"
}

# ---- Running it

$script:proc = $null
function StartWithLibrary {
    $script:proc = StartWinamp
    $script:main = MainWindow $script:proc
    [void](WaitFor { $script:library = LibraryWindow $script:proc; $script:library } 20)
    FindPane
    KeepQuiet $script:main
}
function FindPane {
    $script:pane = if ($script:library) { [W]::ChildOfClass($script:library, "PlaylistCoversPane") } else { [IntPtr]::Zero }
    [void](WaitFor { $script:pane = [W]::ChildOfClass($script:library, "PlaylistCoversPane"); $script:pane -ne [IntPtr]::Zero } 15)
    # The covers themselves, which scroll, inside the pane.
    $script:grid = if ($script:pane -ne [IntPtr]::Zero) { [W]::ChildOfClass($script:pane, "PlaylistCoversGrid") } else { [IntPtr]::Zero }
}
function SelectTreeItem([string]$text) {
    $tree = [W]::ChildOfClass($script:library, "SysTreeView32")
    $item = [LibraryTree]::FindTreeItem($tree, [uint32]$script:proc.Id, $text)
    if ($item -eq [IntPtr]::Zero) { return $false }
    [void][W]::SendMessageP($tree, 0x110B, [IntPtr]9, $item) # TVM_SELECTITEM, TVGN_CARET
    return $true
}

# Each run starts as the first time: no settings of the plug-in's, no tag cache.
DropIniSection "$ini\winamp.ini" "PlaylistCovers"
Remove-Item (Join-Path $ini "Plugins\playlist_covers_tags.txt") -ErrorAction SilentlyContinue

if ($MusicFolder) {
    WriteLibrary @(@{file = "plfMUSIC.m3u8"; title = "Covers Music"; songs = $songs})
    OpenLibraryOn "Playlists/Covers Music"
    WriteWinampPlaylist
    foreach ($round in @("first time", "from the cache")) {
        "Starting Winamp ($round) ..."
        $started = Get-Date
        StartWithLibrary
        Check ($script:pane -ne [IntPtr]::Zero) "the covers are in the library's view of the playlist"
        if ($script:pane -eq [IntPtr]::Zero) { [void](QuitWinamp $script:proc); break }
        [void](WaitFor { (Probe $script:pane 0) -eq $songs.Count } 60)
        "        playlist read $([int]((Get-Date) - $started).TotalMilliseconds) ms after start: $(Probe $script:pane 0) songs, $(Probe $script:pane 10) rows in the list"
        $read = Get-Date
        [void](WaitFor { (Probe $script:pane 4) -eq 0 } 600)
        $tagged = Get-Date
        KeepQuiet $script:main
        "        tags all in $([int]($tagged - $read).TotalMilliseconds) ms later: $(Probe $script:pane 1) covers"
        [void](WaitFor { (Probe $script:pane 9) -eq 0 } 120)
        "        covers in sight and near loaded $([int]((Get-Date) - $tagged).TotalMilliseconds) ms later: $(Probe $script:pane 6) with pictures, $(Probe $script:pane 7) without"
        "        Winamp's private memory: $([int]((Get-Process -Id $script:proc.Id).PrivateMemorySize64 / 1MB)) MB"
        Shot $script:library "library-music-$($round -replace ' ', '-').png"
        # A page down, through the library's scroll bar's own message.
        [void][W]::SendMessageP($script:grid, 0x115, [IntPtr]3, [IntPtr]::Zero) # WM_VSCROLL, SB_PAGEDOWN
        Check ((Probe $script:pane 20) -gt 0) "the covers scroll a page down ($(Probe $script:pane 20) pixels)"
        [void](WaitFor { (Probe $script:pane 9) -eq 0 } 30)
        Start-Sleep -Milliseconds 300
        Shot $script:library "library-music-$($round -replace ' ', '-')-scrolled.png"
        QuitWinamp $script:proc
    }
    ""
    if ($failures) { "$failures FAILED" } else { "all passed" }
    exit $failures
}

WriteLibrary @(
    @{file = "plfCOVERS.m3u8"; title = "Covers Test"; songs = $songs},
    @{file = "plfCOVER2.m3u8"; title = "Covers Two"; songs = @($songs[8], $songs[9])})
OpenLibraryOn "Playlists/Covers Test"
WriteWinampPlaylist $songs[11]

if ($Look) {
    StartWithLibrary
    [void](WaitFor { $script:pane -ne [IntPtr]::Zero -and (Probe $script:pane 9) -eq 0 -and (Probe $script:pane 4) -eq 0 -and (Probe $script:pane 1) -eq 7 } 20)
    Start-Sleep -Milliseconds 500
    "  the covers' parents:"
    for ($w = [W]::GetParent($script:pane); $w -ne [IntPtr]::Zero; $w = [W]::GetParent($w)) { "    $w $([W]::Class($w)) '$([W]::Title($w))'" }
    Shot $script:library "look-playlist.png"
    [void](SelectTreeItem "Audio")
    Start-Sleep -Seconds 4
    Shot $script:library "look-audio.png"
    QuitWinamp $script:proc
    exit $failures
}

"Starting Winamp ..."
StartWithLibrary
Check ($null -ne $script:library) "the library is open"
Check ($script:pane -ne [IntPtr]::Zero) "the covers are in its view of the playlist"
if ($script:pane -eq [IntPtr]::Zero) { [void](QuitWinamp $script:proc); "1 FAILED, stopping"; exit 1 }
Check (WaitFor { (Probe $script:pane 0) -eq 13 }) "they come from the playlist's 13 songs (it has $(Probe $script:pane 0))"
Check ((Probe $script:pane 10) -eq 13 -and (Probe $script:pane 3) -eq 13) "each of the list's 13 rows is matched to its song ($(Probe $script:pane 3) of $(Probe $script:pane 10))"
Check (WaitFor { (Probe $script:pane 4) -eq 0 -and (Probe $script:pane 1) -eq 7 }) "the tags make 7 covers: 3 albums, 4 songs of their own (it has $(Probe $script:pane 1))"
Check (WaitFor { (Probe $script:pane 6) -eq 5 -and (Probe $script:pane 7) -eq 2 }) "5 covers have pictures (one from folder.jpg), 2 have none (it has $(Probe $script:pane 6) and $(Probe $script:pane 7))"
$paneBottom = Probe $script:pane 12; $listTop = Probe $script:pane 13
Check ($listTop -eq $paneBottom + 1) "the list starts right under the covers (covers end at $paneBottom, list starts at $listTop)"
# The user's Audio view (in the copy) shows medium album icons, which are 90 pixels.
Check ((Probe $script:pane 15) -eq 90) "the covers are the size the Audio view shows its albums at ($(Probe $script:pane 15))"
Check ((Probe $script:pane 18) -eq 94 -and (Probe $script:pane 19) -eq 111) "laid out as the Audio view lays them out: 94 by 111 pixels a cover ($(Probe $script:pane 18) by $(Probe $script:pane 19))"
Check ((Probe $script:pane 16) -eq 1) "with the library's own scroll bar"
Check ($script:grid -ne [IntPtr]::Zero) "(the covers are in a window of their own, which scrolls)"
Shot $script:library "library-1-loaded.png"

Click $script:grid (PointOf $script:pane 100)
Check ((Probe $script:pane 11) -eq 4) "a click on the Red Album picks its 4 songs in the list, the one from another folder too (it picked $(Probe $script:pane 11))"
Check ((Probe $script:pane 5) -eq 1) "and the cover shows as picked"
[void][W]::SendMessageP($script:grid, 0x201, [IntPtr]9, (LParam (PointOf $script:pane 102)[0] (PointOf $script:pane 102)[1])) # Ctrl+click
[void][W]::SendMessageP($script:grid, 0x202, [IntPtr]0, (LParam (PointOf $script:pane 102)[0] (PointOf $script:pane 102)[1]))
Check ((Probe $script:pane 11) -eq 6 -and (Probe $script:pane 5) -eq 2) "Ctrl+click adds the Folder Art's 2 ($(Probe $script:pane 11) songs, $(Probe $script:pane 5) covers)"
Shot $script:library "library-2-picked.png"

Click $script:grid (PointOf $script:pane 101) -Double
Check (WaitFor { (WinampPlaying $script:main) -eq 1 } 5) "a double click plays the cover's songs (status $(WinampPlaying $script:main))"
Check ((PlaylistLength $script:main) -eq 3) "through the library's Play, which puts its 3 songs in Winamp's playlist (it has $(PlaylistLength $script:main))"
Check (WaitFor { (Probe $script:pane 14) -eq 1 } 3) "and that cover shows it is playing"
Start-Sleep -Milliseconds 600
Shot $script:library "library-3-playing.png"
WinampCommand $script:main 40047 # Stop

# The bar under the covers, dragged 80 pixels down.
[W+RECT]$box = New-Object W+RECT
[void][W]::GetClientRect($script:pane, [ref]$box)
$x = [int]($box.R / 2); $y = $box.B - 3
[void][W]::SendMessageP($script:pane, 0x201, [IntPtr]1, (LParam $x $y))
[void][W]::SendMessageP($script:pane, 0x200, [IntPtr]1, (LParam $x ($y + 80)))
[void][W]::SendMessageP($script:pane, 0x202, [IntPtr]0, (LParam $x ($y + 80)))
$moved = (Probe $script:pane 12) - $paneBottom
Check ($moved -ge 75 -and $moved -le 85) "dragging the bar under the covers gives them more room ($moved pixels)"
Check ((Probe $script:pane 13) -eq (Probe $script:pane 12) + 1) "and the list starts right under them still"

[W+RECT]$frame = New-Object W+RECT
[void][W]::GetWindowRect($script:library, [ref]$frame)
[void][W]::SetWindowPos($script:library, [IntPtr]::Zero, 30, 30, 900, 900, 0x14)
Start-Sleep -Milliseconds 400
$dialog = [W]::GetParent($script:pane)
[W+RECT]$view = New-Object W+RECT
[void][W]::GetClientRect($dialog, [ref]$view)
Check ((Probe $script:pane 13) -eq (Probe $script:pane 12) + 1) "after the library is resized, the list is still right under the covers"
[W+RECT]$paneBox = New-Object W+RECT
[void][W]::GetWindowRect($script:pane, [ref]$paneBox)
Check ($paneBox.R - $paneBox.L -ge $view.R - 12) "and the covers are as wide as the view ($($paneBox.R - $paneBox.L) of $($view.R))"
Shot $script:library "library-4-resized.png"

Check (SelectTreeItem "Covers Two") "the other playlist can be picked in the library's tree"
FindPane
Check (WaitFor { (Probe $script:pane 0) -eq 2 -and (Probe $script:pane 1) -eq 2 } 10) "its view gets covers too: 2 songs, 2 covers (it has $(Probe $script:pane 0) and $(Probe $script:pane 1))"
Check (WaitFor { (Probe $script:pane 6) -eq 2 } 10) "with their pictures, already read ($(Probe $script:pane 6))"
Shot $script:library "library-5-other-playlist.png"
Check (SelectTreeItem "Audio") "the library's own views are left alone"
Start-Sleep -Milliseconds 500
Check ([W]::ChildOfClass($script:library, "PlaylistCoversPane") -eq [IntPtr]::Zero) "(no covers outside the playlists)"
[void](SelectTreeItem "Covers Test")
FindPane
Check (WaitFor { (Probe $script:pane 1) -eq 7 } 10) "back on the first playlist, its covers are back"

"Closing Winamp ..."
QuitWinamp $script:proc
$saved = Get-Content (Join-Path $ini "winamp.ini") -Raw
Check ($saved -match "\[PlaylistCovers\][^\[]*covers_share=(\d+)" -and [int]$Matches[1] -gt 450) "the room given to the covers is remembered (covers_share=$($Matches[1]))"
$cache = Join-Path $ini "Plugins\playlist_covers_tags.txt"
Check ((Test-Path $cache) -and ((Get-Content $cache).Count -ge 13)) "the tags are kept for next time"

""
if ($failures) { "$failures FAILED" } else { "all passed" }
exit $failures
