<#
.SYNOPSIS
Runs gen_screen_layouts.dll in a scratch copy of Winamp, out of sight, and checks it.

.DESCRIPTION
Copies Winamp to -ScratchDir (the first time) and its settings (afresh each run), puts the
plugin in, and starts that Winamp with a window class of its own, beside the real one, on a
desktop of its own. The real screen can't be changed for a test, so the plugin is told to
take the screen for a smaller one, and for the real one again (its test commands,
WM_COPYDATA to its message-only window): windows are arranged on each, and the script
checks that they are back where they were left on each, double size too, when the screen
changes, when a window was closed meanwhile, and when Winamp is closed on one screen and
started on the other. Where the windows are is asked of the plugin, which sees them as
Winamp does.

With gen_browser.dll and WebView2Loader.dll beside the plugin, a second round has Exodium in
the same Winamp, for a browser window: a frame without a lasting name. Its home page is
about:blank, so nothing is fetched.

The exit code is the number of checks that failed.
#>
param(
    [string]$PluginPath = "$PSScriptRoot\..\bin\Win32\Release\gen_screen_layouts.dll",
    [string]$WinampDir = "$env:USERPROFILE\Documents\Winamp",
    [string]$SettingsDir = "$env:APPDATA\Winamp",
    [string]$ScratchDir = "$env:TEMP\screen-layouts-test",
    [string]$Instance = "ScreenLayoutsTest",
    [switch]$OnScreen,
    [switch]$OnOwnDesktop
)

$ErrorActionPreference = "Stop"
$wa = Join-Path $ScratchDir "Winamp"
$ini = Join-Path $ScratchDir "settings"

if (-not $OnScreen -and -not $OnOwnDesktop) {
    & "$PSScriptRoot\own-desktop.ps1" -Script $PSCommandPath -Parameters $PSBoundParameters -Desktop $Instance -Winamp "$wa\winamp.exe"
    exit $LASTEXITCODE
}

Add-Type @"
using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using System.Text;
public static class W {
    public delegate bool EnumProc(IntPtr h, IntPtr l);
    [DllImport("user32.dll")] public static extern bool EnumWindows(EnumProc p, IntPtr l);
    [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern int GetClassName(IntPtr h, StringBuilder s, int n);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern int GetWindowText(IntPtr h, StringBuilder s, int n);
    [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr h);
    [DllImport("user32.dll")] public static extern bool IsZoomed(IntPtr h);
    [DllImport("user32.dll")] public static extern IntPtr GetWindow(IntPtr h, uint cmd);
    [DllImport("user32.dll")] public static extern IntPtr SendMessageW(IntPtr h, uint m, IntPtr w, IntPtr l);
    [DllImport("user32.dll")] public static extern bool PostMessageW(IntPtr h, uint m, IntPtr w, IntPtr l);
    [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr h, int cmd);
    [DllImport("user32.dll")] public static extern bool ShowWindowAsync(IntPtr h, int cmd);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    public static extern IntPtr FindWindowExW(IntPtr parent, IntPtr after, string className, string title);
    [DllImport("kernel32.dll", CharSet = CharSet.Unicode)]
    public static extern bool WritePrivateProfileString(string section, string key, string value, string file);
    [DllImport("kernel32.dll", CharSet = CharSet.Unicode)]
    static extern uint GetPrivateProfileString(string section, string key, string fallback, StringBuilder value, uint size, string file);
    public static string Setting(string section, string key, string file) { var s = new StringBuilder(256); GetPrivateProfileString(section, key, "", s, 256, file); return s.ToString(); }
    [StructLayout(LayoutKind.Sequential)]
    struct COPYDATASTRUCT { public IntPtr dwData; public int cbData; public IntPtr lpData; }
    public static string ClassOf(IntPtr h) { var s = new StringBuilder(256); GetClassName(h, s, 256); return s.ToString(); }
    public static string TextOf(IntPtr h) { var s = new StringBuilder(512); GetWindowText(h, s, 512); return s.ToString(); }
    public static List<IntPtr> TopWindows(uint pid) {
        var found = new List<IntPtr>();
        EnumWindows((h, l) => { uint p; GetWindowThreadProcessId(h, out p); if (p == pid) found.Add(h); return true; }, IntPtr.Zero);
        return found;
    }
    // The plugin's message-only window in that process.
    public static IntPtr MessageWindow(string className, uint pid) {
        IntPtr after = IntPtr.Zero;
        while (true) {
            after = FindWindowExW((IntPtr)(-3), after, className, null);
            if (after == IntPtr.Zero) return IntPtr.Zero;
            uint p; GetWindowThreadProcessId(after, out p);
            if (p == pid) return after;
        }
    }
    public static long Command(IntPtr window, string text) {
        byte[] bytes = Encoding.Unicode.GetBytes(text);
        IntPtr data = Marshal.AllocHGlobal(Math.Max(2, bytes.Length));
        Marshal.Copy(bytes, 0, data, bytes.Length);
        var copy = new COPYDATASTRUCT { dwData = (IntPtr)0x534C5431, cbData = bytes.Length, lpData = data };
        IntPtr block = Marshal.AllocHGlobal(Marshal.SizeOf(copy));
        Marshal.StructureToPtr(copy, block, false);
        try { return SendMessageW(window, 0x4A, IntPtr.Zero, block).ToInt64(); }
        finally { Marshal.FreeHGlobal(block); Marshal.FreeHGlobal(data); }
    }
}
"@

$failures = 0
function Check([bool]$ok, [string]$what) {
    if ($ok) { "  PASS  $what" } else { "  FAIL  $what"; $script:failures++ }
}
function WaitFor([scriptblock]$cond, [int]$seconds = 20) {
    $until = (Get-Date).AddSeconds($seconds)
    while ((Get-Date) -lt $until) { if (& $cond) { return $true }; Start-Sleep -Milliseconds 100 }
    return [bool](& $cond)
}
function Menu([int]$id) { [void][W]::SendMessageW($script:main, 0x111, [IntPtr]$id, [IntPtr]::Zero); Start-Sleep -Milliseconds 200 }
$DoubleSize = 40165; $AlwaysOnTop = 40019; $Equalizer = 40036; $Stop = 40047 # Winamp's menu commands

# ---- The scratch Winamp

if (-not (Test-Path "$wa\winamp.exe")) {
    "Copying $WinampDir to $wa ..."
    # Left out: Exodium (its browser and its data), and the plug-ins that play a sound at
    # start-up, take global keys, or report crashes by mail.
    $skipDirs = @("$WinampDir\Plugins\exodium_data", "$WinampDir\wv2_userdata")
    robocopy $WinampDir $wa /E /XD $skipDirs /XF gen_llama.dll gen_tray.dll gen_hotkeys.dll gen_crasher.dll "gen_browser.dll*" "in_exodium.dll*" "exodium_*" "*.bak" /NFL /NDL /NJH /NJS /NP /R:1 /W:1 | Out-Null
}
Set-Content -Path "$wa\paths.ini" -Value "[Winamp]`r`ninidir=$ini" -Encoding ascii
Copy-Item $PluginPath "$wa\Plugins\gen_screen_layouts.dll" -Force
$bin = Split-Path -Parent (Resolve-Path $PluginPath).Path
$withBrowser = (Test-Path "$bin\gen_browser.dll") -and (Test-Path "$bin\WebView2Loader.dll")
function RemoveBrowser {
    Remove-Item "$wa\Plugins\gen_browser.dll", "$wa\Plugins\WebView2Loader.dll" -Force -ErrorAction SilentlyContinue
    Remove-Item "$wa\Plugins\exodium_data" -Recurse -Force -ErrorAction SilentlyContinue
}
RemoveBrowser
$layoutsFile = Join-Path $ini "Plugins\screen_layouts.txt"
$winampIni = Join-Path $ini "winamp.ini"

# The settings, a copy of the user's afresh, with nothing to play, no layouts kept yet, and
# Winamp's windows open where `places` says.
function FreshSettings([hashtable]$places) {
    Remove-Item $ini -Recurse -Force -ErrorAction SilentlyContinue
    robocopy $SettingsDir $ini /E /XF "*.bak" "*.dmp" "report.zip" /XD wavecache /NFL /NDL /NJH /NJS /NP /R:1 /W:1 | Out-Null
    [IO.File]::WriteAllLines((Join-Path $ini "winamp.m3u8"), @("#EXTM3U"), (New-Object Text.UTF8Encoding($true)))
    Remove-Item (Join-Path $ini "Winamp.m3u") -ErrorAction SilentlyContinue
    Remove-Item $layoutsFile -ErrorAction SilentlyContinue
    # The library doesn't go looking through the user's music folders.
    [void][W]::WritePrivateProfileString("gen_ml_config", "bgrescan_do", "0", (Join-Path $ini "Plugins\gen_ml.ini"))
    foreach ($key in $places.Keys) { [void][W]::WritePrivateProfileString("Winamp", $key, "$($places[$key])", $winampIni) }
    foreach ($key in "eq_open", "pe_open", "mw_open", "snap") { [void][W]::WritePrivateProfileString("Winamp", $key, "1", $winampIni) }
    [void][W]::WritePrivateProfileString("Winamp", "minimized", "0", $winampIni)
}

$script:proc = $null
function StartWinamp {
    $script:proc = Start-Process "$wa\winamp.exe" -ArgumentList "/CLASS=$Instance" -PassThru
    if (-not (WaitFor { [W]::TopWindows([uint32]$script:proc.Id) | Where-Object { [W]::ClassOf($_) -eq $Instance } } 30)) { throw "Winamp didn't start" }
    $script:main = [W]::TopWindows([uint32]$script:proc.Id) | Where-Object { [W]::ClassOf($_) -eq $Instance } | Select-Object -First 1
    [void](WaitFor { $script:plugin = [W]::MessageWindow("ScreenLayoutsHost", [uint32]$script:proc.Id); $script:plugin -ne [IntPtr]::Zero } 20)
    if ([int64][W]::SendMessageW($script:main, 0x400, [IntPtr]::Zero, [IntPtr]104) -ne 0) { Menu $Stop } # IPC_ISPLAYING
    # The plugin's first look that does anything is its second, a second after it starts.
    Start-Sleep -Milliseconds 2000
}
function StopWinamp {
    [void][W]::PostMessageW($script:main, 0x10, [IntPtr]::Zero, [IntPtr]::Zero)
    $exited = $script:proc.WaitForExit(30000)
    if (-not $exited) { $script:proc.Kill(); return $null }
    return $script:proc.ExitCode
}

# ---- The plugin's commands, and what it sees

function Cmd([string[]]$parts) { [W]::Command($script:plugin, ($parts -join "`t")) }
# A screen change is acted on at the second look that sees it.
function Looks { [void](Cmd "look"); [void](Cmd "look"); [void](Cmd "look") }
# Winamp's windows as the plugin sees them: handle, name, whether it has a place, the place.
function Windows {
    $file = Join-Path $ScratchDir "dump.txt"
    Remove-Item $file -ErrorAction SilentlyContinue
    [void](Cmd "dump", $file)
    foreach ($line in [IO.File]::ReadAllLines($file, [Text.Encoding]::Unicode)) {
        $c = $line -split "`t"
        if ($c[0] -eq "screens") { $script:screens = $c[1]; $script:size = $c[2] }
        if ($c[0] -eq "window") {
            [pscustomobject]@{ handle = [IntPtr][int]$c[1]; name = $c[2]; hasPlace = $c[3] -eq "1"
                               left = [int]$c[4]; top = [int]$c[5]; right = [int]$c[6]; bottom = [int]$c[7] }
        }
    }
}
function Window([string]$name) { @(Windows) | Where-Object { $_.name -eq $name } | Select-Object -First 1 }
function WindowOf($handle) { @(Windows) | Where-Object { $_.handle -eq $handle } | Select-Object -First 1 }
function PlaceText($window) { "$($window.left),$($window.top) $($window.right - $window.left)x$($window.bottom - $window.top)" }
function Put($window, [int]$left, [int]$top, [int]$width, [int]$height) {
    (Cmd "put", "$([int]$window.handle)", "$left", "$top", "$($left + $width)", "$($top + $height)") -eq 1
}
# The windows with a lasting name that have a place, and Winamp's size, as one text.
function Arrangement {
    $named = @(Windows | Where-Object { $_.name -and $_.hasPlace } | Sort-Object name)
    (@($script:size) + ($named | ForEach-Object { "$($_.name): $(PlaceText $_)" })) -join "`n"
}
function Same([string]$got, [string]$wanted, [string]$what) {
    Check ($got -eq $wanted) $what
    if ($got -ne $wanted) {
        "      got:"; $got -split "`n" | ForEach-Object { "        $_" }
        "      wanted:"; $wanted -split "`n" | ForEach-Object { "        $_" }
    }
}
function HangingOff([int]$width, [int]$height) {
    @(Windows | Where-Object { $_.hasPlace -and ($_.left -lt 0 -or $_.top -lt 0 -or $_.right -gt $width -or $_.bottom -gt $height) })
}
$SmallScreen = 1280, 720

# ---- Winamp's own windows

FreshSettings @{ wx = 100; wy = 100; eq_wx = 100; eq_wy = 332; pe_wx = 30000; pe_wy = 100; dsize = 1 }
"Starting Winamp ..."
StartWinamp
Check ($script:plugin -ne [IntPtr]::Zero) "the plugin is loaded (its window is there)"
if ($script:plugin -eq [IntPtr]::Zero) { [void](StopWinamp); "stopping"; exit 1 }
[void](Windows)
if ($script:screens -notmatch '^(\d+)x(\d+)@0,0$') { [void](StopWinamp); "The test needs one screen; Winamp sees '$script:screens'."; exit 1 }
$real = [int]$Matches[1], [int]$Matches[2]
$realName = $script:screens
if ($real[0] -lt 1600 -or $real[1] -lt 1000) { [void](StopWinamp); "The test needs a screen of 1600x1000 or more; this one is $($real -join 'x')."; exit 1 }
$library = [W]::TopWindows([uint32]$script:proc.Id) | Where-Object { [W]::ClassOf($_) -eq "Winamp Gen" -and [W]::TextOf($_) -eq "Winamp Library" } | Select-Object -First 1
$libraryName = if ($library) { (WindowOf $library).name } else { "" }
"  the screen is $realName; the library is '$libraryName'"

"A first start, with the playlist editor kept somewhere off the screen"
[void](WaitFor { (Window "pe").right -le $real[0] } 10)
$pe = Window "pe"
Check ($pe.right -le $real[0] -and $pe.left -ge 0) "the playlist editor is brought onto the screen ($(PlaceText $pe))"
$off = HangingOff $real[0] $real[1]
Check ($off.Count -eq 0) "and so is every other window, hidden ones too ($($off.Count) hang off)"
Check ((PlaceText (Window "main")) -eq "100,100 550x232") "a window that was on the screen stays where it was ($(PlaceText (Window 'main')))"

"Putting windows somewhere, as a layout does"
$x = $real[0] - 720
Check (Put (Window "main") $x 100 550 232) "the main window, at double size ($(PlaceText (Window 'main')))"
Check (Put (Window "eq") $x 332 550 232) "the equalizer ($(PlaceText (Window 'eq')))"
Check (Put (Window "pe") $x 564 350 290) "the playlist editor, and its size ($(PlaceText (Window 'pe')))"
if ($libraryName) { Check (Put (Window $libraryName) 100 100 832 638) "a frame, the library, and its size ($(PlaceText (Window $libraryName)))" }
Looks
$onReal = Arrangement
Menu $AlwaysOnTop; Menu $AlwaysOnTop
Same (Arrangement) $onReal "Winamp laying its windows out again (always on top, on and off) leaves them there: it knows of the moves"

"To a smaller screen for the first time ($($SmallScreen -join 'x'))"
[void](Cmd "screens", "$($SmallScreen[0])", "$($SmallScreen[1])")
Looks
$off = HangingOff $SmallScreen[0] $SmallScreen[1]
Check ($off.Count -eq 0) "every window is brought onto it ($($off.Count) hang off)"
Check ((PlaceText (Window "main")) -eq "$($SmallScreen[0] - 550),100 550x232") "the main window by the least that does it ($(PlaceText (Window 'main')))"
Menu $DoubleSize
Check (Put (Window "main") 50 50 275 116) "arranged otherwise there, at single size: the main window ($(PlaceText (Window 'main')))"
Check (Put (Window "eq") 50 166 275 116) "the equalizer ($(PlaceText (Window 'eq')))"
Check (Put (Window "pe") 325 50 275 232) "the playlist editor ($(PlaceText (Window 'pe')))"
if ($libraryName) { Check (Put (Window $libraryName) 400 300 832 400) "the library ($(PlaceText (Window $libraryName)))" }
Looks
$onSmall = Arrangement

"Back and forth"
[void](Cmd "screens"); Looks
Same (Arrangement) $onReal "on the real screen, everything is where it was left on it, at double size"
[void](Cmd "screens", "$($SmallScreen[0])", "$($SmallScreen[1])"); Looks
Same (Arrangement) $onSmall "on the smaller one, where it was left on that, at single size"

"A window closed while the screen changes"
Menu $Equalizer
[void](Cmd "screens"); Looks
Menu $Equalizer
Check ([W]::IsWindowVisible((Window "eq").handle)) "the equalizer is open again"
Same (Arrangement) $onReal "it opens where it was left on the real screen"

"Winamp's own laying out when Windows says the screen changed"
[void][W]::SendMessageW($script:main, 0x7E, [IntPtr]32, [IntPtr](($real[1] -shl 16) -bor $real[0])) # WM_DISPLAYCHANGE
Start-Sleep -Milliseconds 800
Looks
Same (Arrangement) $onReal "leaves everything where it is"

"Winamp closed on the smaller screen, and started on the real one"
[void](Cmd "screens", "$($SmallScreen[0])", "$($SmallScreen[1])"); Looks
Same (Arrangement) $onSmall "(on the smaller screen, as it was left there)"
$code = StopWinamp
Check ($code -eq 0) "Winamp closes cleanly (exit code $code)"
Check ([W]::Setting("Winamp", "wx", $winampIni) -eq "50" -and [W]::Setting("Winamp", "dsize", $winampIni) -eq "0") "winamp.ini has the smaller screen's places and single size (wx=$([W]::Setting('Winamp', 'wx', $winampIni)), dsize=$([W]::Setting('Winamp', 'dsize', $winampIni)))"
$kept = [IO.File]::ReadAllText($layoutsFile, [Text.Encoding]::Unicode)
Check ($kept -match "arranged-for\t$($SmallScreen -join 'x')@0,0" -and $kept -match "layout\t$($SmallScreen -join 'x')@0,0\tsingle" -and $kept -match "layout\t$([regex]::Escape($realName))\tdouble") "the plugin's file has a layout for each screen, and which the windows are arranged for"
StartWinamp
[void](WaitFor { (Arrangement) -eq $onReal } 10)
Same (Arrangement) $onReal "everything is where it was left on the real screen, at double size"

"Started again on the same screen"
$code = StopWinamp
Check ($code -eq 0) "Winamp closes cleanly (exit code $code)"
StartWinamp
Same (Arrangement) $onReal "everything is where it was"
$code = StopWinamp
Check ($code -eq 0) "Winamp closes cleanly (exit code $code)"

# ---- With Exodium: a browser window

if (-not $withBrowser) {
    "  SKIP  a browser window: gen_browser.dll and WebView2Loader.dll aren't beside the plugin"
} else {
    FreshSettings @{ wx = 100; wy = 100; eq_wx = 100; eq_wy = 332; pe_wx = 100; pe_wy = 564; dsize = 1 }
    Copy-Item "$bin\gen_browser.dll", "$bin\WebView2Loader.dll" "$wa\Plugins" -Force
    foreach ($setting in @{ home_page = "about:blank"; bitwarden = "0"; restore_windows = "0" }.GetEnumerator()) {
        [void][W]::WritePrivateProfileString("Exodium", $setting.Key, $setting.Value, $winampIni)
    }
    try {
        "Starting Winamp with Exodium ..."
        StartWinamp
        # A browser window is a frame nothing owns.
        function BrowserFrames { @([W]::TopWindows([uint32]$script:proc.Id) | Where-Object { [W]::ClassOf($_) -eq "Winamp Gen" -and [W]::GetWindow($_, 4) -eq [IntPtr]::Zero }) }
        Check (WaitFor { (BrowserFrames).Count -ge 1 } 30) "Exodium made its first window"
        $frame = (BrowserFrames)[0]
        [void][W]::ShowWindowAsync($frame, 8) # SW_SHOWNA
        Check (WaitFor { [W]::IsWindowVisible($frame) } 10) "and it shows"
        Start-Sleep -Milliseconds 3000
        function Browser { WindowOf $frame }
        Check ((Browser).name -eq "" -and (Browser).hasPlace) "the plugin sees it as a frame without a name, with a place ($(PlaceText (Browser)))"
        Check (Put (Browser) 300 200 1200 700) "it can be put somewhere, at a size ($(PlaceText (Browser)))"
        Looks

        [void](Cmd "screens", "$($SmallScreen[0])", "$($SmallScreen[1])"); Looks
        Check ((PlaceText (Browser)) -eq "80,20 1200x700") "on a smaller screen it is brought onto it ($(PlaceText (Browser)))"
        Check (Put (Browser) 100 100 800 500) "and put somewhere else there ($(PlaceText (Browser)))"
        Looks
        [void](Cmd "screens"); Looks
        Check ((PlaceText (Browser)) -eq "300,200 1200x700") "back on the real screen it is where it was left there ($(PlaceText (Browser)))"
        [void](Cmd "screens", "$($SmallScreen[0])", "$($SmallScreen[1])"); Looks
        Check ((PlaceText (Browser)) -eq "100,100 800x500") "and on the smaller one where it was left on that ($(PlaceText (Browser)))"

        [void][W]::ShowWindow($frame, 3) # SW_MAXIMIZE
        Check (WaitFor { [W]::IsZoomed($frame) } 5) "maximized,"
        $maximized = PlaceText (Browser)
        [void](Cmd "screens"); Looks
        Check ([W]::IsZoomed($frame) -and (PlaceText (Browser)) -eq $maximized) "it is left alone when the screen changes ($(PlaceText (Browser)))"
        [void][W]::ShowWindow($frame, 9) # SW_RESTORE
        [void](WaitFor { -not [W]::IsZoomed($frame) } 5)
        Looks
        Check ((PlaceText (Browser)) -eq "300,200 1200x700") "and put back, it goes where it was left on the real screen ($(PlaceText (Browser)))"
    } finally {
        $code = StopWinamp
        Check ($code -eq 0) "Winamp closes cleanly (exit code $code)"
        RemoveBrowser
    }
}

""
if ($failures) { "$failures FAILED" } else { "all passed" }
exit $failures
