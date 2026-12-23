<#
.SYNOPSIS
    Tests that the page has the keyboard when it should: as a video goes full screen and
    comes back, after a click on a tab or a toolbar button, and after another window was in
    front. And that Ctrl+F searches the page wherever in the window it is pressed.

.DESCRIPTION
    Runs gen_browser.dll in a scratch copy of Winamp, as tools\smoke-test.ps1 does, on a
    desktop of its own that Windows never shows, so that nothing comes up in front of
    whoever is at the machine. It has a scratch folder, a window class and a debugging
    port of its own, so it can run beside the other tests and the Winamp in use.

    Keys go to whichever window has the keyboard, as real ones would, and nowhere if none
    has it. The page says in its title which keys reach it.

    The exit code is the number of checks that failed.

.EXAMPLE
    tools\keyboard-test.ps1
#>
param(
    [string]$PluginPath = (Join-Path $PSScriptRoot "..\bin\Win32\Release\gen_browser.dll"),
    [string]$WinampDir = (Join-Path ([Environment]::GetFolderPath("MyDocuments")) "Winamp"),
    [string]$SettingsDir = (Join-Path $env:APPDATA "Winamp"),
    [string]$Instance = "ExodiumKeyboardTest",
    [string]$ScratchDir = (Join-Path $env:TEMP "exodium-keyboard-test"),
    # Not the port in real use, nor another test's.
    [int]$DebugPort = 9338,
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

. "$PSScriptRoot\test-common.ps1"

if (-not (Test-Path "$wa\winamp.exe")) { CopyWinamp; CopySettings }
PutBrowserIn
Remove-Item "$wa\Plugins\exodium_data" -Recurse -Force -ErrorAction SilentlyContinue

# A page with a box to show full screen, by its button or the F key, as a video has. Its title
# counts the keys that reach it and says the last, and when the box fills the screen and when
# it is back.
$pages = Join-Path $ScratchDir "pages"
New-Item -ItemType Directory -Force $pages | Out-Null
Set-Content "$pages\video.html" @'
<!doctype html><title>Video</title>
<style>body { margin: 0; background: #223; color: #fff } #box { background: #060; width: 100%; height: 400px } #full { position: absolute; left: 0; top: 0; width: 100px; height: 100px }</style>
<div id="box"><button id="full">full screen</button><p style="margin: 0; padding-top: 220px">needle in a page, and another needle</p></div>
<script>
let count = 0;
const say = what => document.title = ++count + ' ' + what;
const flip = () => document.fullscreenElement ? document.exitFullscreen() : box.requestFullscreen();
full.onclick = flip;
addEventListener('keydown', e => { say(e.key); if (e.key == 'f' && !e.ctrlKey) flip(); });
document.addEventListener('fullscreenchange', () => say(document.fullscreenElement ? 'full screen' : 'in its window'));
</script>
'@ -Encoding ascii
$videoUrl = ([Uri]"$pages\video.html").AbsoluteUri
ResetBrowserSettings @{ restore_windows = 0; remote_debugging_port = $DebugPort; home_page = $videoUrl }

$VK_ESCAPE = 0x1B; $VK_RIGHT = 0x27

# ---- the keyboard ----

# Where it is, for what a check says.
function Keyboard {
    $focus = [W]::Focus($client)
    if ($focus -eq [IntPtr]::Zero) { return "nowhere" }
    $active = [W]::Active($client)
    "a $([W]::Class($focus)) in $([W]::Class($active)) '$([W]::Title($active))'"
}
function PressWhereItIs([int]$key) {
    $focus = [W]::Focus($client)
    if ($focus -ne [IntPtr]::Zero) { PressKey $focus $key }
}
# With Ctrl held: in the page, or in one of the browser's own controls.
function PressCtrl([int]$key) {
    $focus = [W]::Focus($client)
    if ([W]::Class($focus) -like "Chrome_*") { PressInView $client $focus $key @($VK_CONTROL) }
    elseif ($focus -ne [IntPtr]::Zero) { PressKeys $focus @($VK_CONTROL) $key }
}
# Whether the page hears the right arrow pressed, with nothing clicked for it to.
function PageHears {
    $before = [W]::Title($frame)
    PressWhereItIs $VK_RIGHT
    WaitFor { $now = [W]::Title($frame); $now -ne $before -and $now -like "* ArrowRight" } 3
}
# The window that holds the page while it is full screen.
function FullWindow { @([W]::TopLevel($procId) | Where-Object { [W]::Class($_) -eq "ExodiumFullscreen" -and [W]::IsWindowVisible($_) })[0] }
function GoesFull { WaitFor { (FullWindow) -and [W]::Title($frame) -like "* full screen" } 5 }
function ComesBack { WaitFor { -not (FullWindow) -and [W]::Title($frame) -like "* in its window" } 5 }
function ClickPage([int]$x, [int]$y) { PostClick (PageWidget $client) $x $y; Start-Sleep -Milliseconds 400 }
# On the box, clear of its button; and on the button.
function ClickBox { ClickPage 300 200 }
function ClickFull { $full = FullWindow; PostClick (PageWidget $(if ($full) { $full } else { $client })) 40 40 }

# The webview's bar for searching a page is a window of its own, with the keyboard in it.
function SearchBarHasKeyboard { [W]::Class([W]::Active($client)) -eq "Chrome_WidgetWin_1" }
# Whether the page has a match marked, in the orange that Chromium marks the one it is at.
function MatchMarked {
    $file = Join-Path $ScratchDir "found.png"
    [W]::Capture($frame, $file)
    $picture = [Drawing.Bitmap]::FromFile($file)
    try {
        for ($y = 80; $y -lt $picture.Height; $y += 4) {
            for ($x = 10; $x -lt [math]::Min(200, $picture.Width); $x += 3) {
                $at = $picture.GetPixel($x, $y)
                if ($at.R -gt 240 -and $at.G -gt 130 -and $at.G -lt 170 -and $at.B -lt 80) { return $true }
            }
        }
        $false
    } finally { $picture.Dispose() }
}

"=== the keyboard: $PluginPath ==="
$p = StartWinamp
$procId = [uint32]$p.Id
try {
    Check (WaitFor { (Frames $procId).Count -ge 1 } 30) "Winamp starts with the plugin"
    $frame = (Frames $procId)[0]
    $client = ClientOf $frame
    $main = MainWindow $p
    $addressBar = Control $client 1003
    [void][W]::ShowWindowAsync($frame, 5)  # SW_SHOW
    Check (WaitFor { [W]::Title($frame) -eq "Video" } 60) "the page loads: '$([W]::Title($frame))'"
    [W]::Activate($frame, $frame)
    ClickBox
    Check (PageHears) "clicked, the page has the keyboard: $(Keyboard)"

    # ---- full screen ----

    ClickFull
    Check (GoesFull) "the page's button shows it full screen: '$([W]::Title($frame))'"
    Check (PageHears) "and its keys work at once, with no click on it: $(Keyboard)"
    [W]::Activate($frame, $main)
    Check (WaitFor { [W]::Active($client) -eq $main } 3) "another window is brought to the front: $(Keyboard)"
    [W]::Activate($frame, $frame)  # the browser's own entry in Alt+Tab; the full screen window has none
    Check (WaitFor { [W]::Active($client) -eq (FullWindow) } 3) "switching back to the browser brings the full screen page up: $(Keyboard)"
    Check (PageHears) "with the keyboard: $(Keyboard)"
    PressWhereItIs $VK_ESCAPE
    Check (ComesBack) "Escape ends full screen: '$([W]::Title($frame))'"
    Check ([W]::Active($client) -eq $frame) "the browser's window is in front again: $(Keyboard)"
    Check (PageHears) "and the page still has the keyboard: $(Keyboard)"

    PressWhereItIs 0x46  # F
    Check (GoesFull) "a key of the page's shows it full screen: '$([W]::Title($frame))'"
    Check (PageHears) "and its keys work at once: $(Keyboard)"
    ClickFull
    Check (ComesBack) "the page's button ends it: '$([W]::Title($frame))'"
    Check (PageHears) "and the page still has the keyboard: $(Keyboard)"

    ClickFull
    [void](GoesFull)
    [W]::Activate($frame, $main)
    [void](Evaluate @(Pages)[0].id "document.exitFullscreen()")
    Check (ComesBack) "it ends by itself while another window is in front: '$([W]::Title($frame))'"
    Check ([W]::Active($client) -eq $main) "which stays in front: $(Keyboard)"
    [W]::Activate($frame, $frame)
    Check (PageHears) "switched back to, the browser's window gives the page the keyboard: $(Keyboard)"

    ClickFull
    [void](GoesFull)
    PressCtrl 0x4C  # L
    Check (ComesBack) "Ctrl+L ends full screen too"
    Start-Sleep -Seconds 1
    Check ([W]::Focus($client) -eq $addressBar) "and the address bar has the keyboard, and keeps it: $(Keyboard)"

    # ---- clicks on the browser's own controls ----

    [W]::Activate($frame, $main)
    [W]::Activate($frame, $frame)
    Check (PageHears) "switched away from with the keyboard in the address bar, the window comes back with it in the page: $(Keyboard)"
    PostClick $addressBar 5 5
    Check (WaitFor { [W]::Focus($client) -eq $addressBar } 3) "a click on the address bar gives it the keyboard: $(Keyboard)"
    ClickTab (TabButtons $client)[0]
    Check (PageHears) "a click on the tab in view gives it to the page: $(Keyboard)"
    PostClick (Control $client 1002) 5 5  # Forward, which has nowhere to go
    Start-Sleep -Milliseconds 400
    Check (PageHears) "a click on Forward leaves it with the page: $(Keyboard)"
    PostClick (Control $client 1005) 5 5  # Reload
    [void](WaitFor { [W]::Title($frame) -eq "Video" } 10)
    Check (PageHears) "and so does one on Reload: $(Keyboard)"
    [void][W]::PostMessage($client, 0x0111, [IntPtr]1101, [IntPtr]::Zero)  # WM_COMMAND kIdNewTab
    [void](WaitFor { (TabButtons $client).Count -eq 2 -and [W]::Title($frame) -eq "Video" } 20)
    Start-Sleep -Seconds 1
    Check ([W]::Focus($client) -eq $addressBar) "a new tab has it in the address bar, and its page doesn't take it as it loads: $(Keyboard)"
    ClickTab (TabButtons $client)[0]
    Check (PageHears) "a click on another tab gives it to that one's page: $(Keyboard)"

    # ---- Ctrl+F ----

    foreach ($from in "the page", "a tab just clicked", "the address bar") {
        PostClick $addressBar 5 5
        [void](WaitFor { [W]::Focus($client) -eq $addressBar } 3)
        if ($from -eq "the page") { ClickBox }
        if ($from -eq "a tab just clicked") { ClickTab (TabButtons $client)[0] }
        PressCtrl 0x46  # F
        Check (WaitFor { SearchBarHasKeyboard } 5) "Ctrl+F from $from opens the bar that searches the page: $(Keyboard)"
        if (SearchBarHasKeyboard) {
            foreach ($letter in "needle".ToCharArray()) { [void][W]::PostMessage([W]::Focus($client), 0x0102, [IntPtr][int]$letter, [IntPtr]1) }  # WM_CHAR
        }
        Check (WaitFor { MatchMarked } 5) "and what is typed next is found on the page"
        # Loaded again, the page has no bar and nothing marked.
        [W]::Activate($frame, $frame)
        PostClick (Control $client 1005) 5 5
        Check (WaitFor { [W]::Title($frame) -eq "Video" -and -not (SearchBarHasKeyboard) -and -not (MatchMarked) } 10) "until it is loaded again"
    }
}
finally {
    QuitWinamp $p
}

"=== $script:failures failure(s) ==="
exit $script:failures
