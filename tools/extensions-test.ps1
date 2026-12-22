<#
.SYNOPSIS
    Tests the browser's extensions: installing them from the Chrome Web Store, their buttons
    and popups, their updates, and the page they are managed on.

.DESCRIPTION
    Runs gen_browser.dll in a scratch copy of Winamp, as tools\smoke-test.ps1 does, on a
    desktop of its own that Windows never shows, so that nothing comes up in front of
    whoever is at the machine. It has a scratch folder, a window class and a debugging port
    of its own, so it can run beside the other tests and beside the Winamp in use.

    It has three parts, each from a browser with nothing in it:

    Own        extensions the test writes itself, put in their folders as if they had come
               from the store: buttons, popups, updates, the extensions page, a new profile,
               and one the browser process dies of. Needs no internet.
    Store      uBlock Origin Lite, a theme and Dark Reader from the Chrome Web Store itself,
               through its own button and the browser's own questions.
    Bitwarden  Bitwarden from the store, and what Exodium does for it alone. Nothing is
               signed in to.

    What pages and popups show is asked of them over the debugging port, as any tool would.
    Pictures of them go in -ScratchDir\shots.

    The exit code is the number of checks that failed.

.EXAMPLE
    tools\extensions-test.ps1

.EXAMPLE
    tools\extensions-test.ps1 -Part Store
#>
param(
    [string]$PluginPath = (Join-Path $PSScriptRoot "..\bin\Win32\Release\gen_browser.dll"),
    [string]$WinampDir = (Join-Path ([Environment]::GetFolderPath("MyDocuments")) "Winamp"),
    [string]$SettingsDir = (Join-Path $env:APPDATA "Winamp"),
    [string]$Instance = "ExodiumExtensionsTest",
    [string]$ScratchDir = (Join-Path $env:TEMP "exodium-extensions-test"),
    # Not the port in real use, nor the other tests'.
    [int]$DebugPort = 9337,
    # The one part to run, rather than all three.
    [ValidateSet("Own", "Store", "Bitwarden")][string]$Part,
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
Add-Type -AssemblyName UIAutomationClient, UIAutomationTypes

if (-not (Test-Path "$wa\winamp.exe")) { CopyWinamp; CopySettings }
PutBrowserIn
$extensions = "$wa\Plugins\exodium_data\extensions"
$logFile = "$wa\Plugins\exodium_data\exodium.log"

$pages = Join-Path $ScratchDir "pages"
New-Item -ItemType Directory -Force $pages | Out-Null
Set-Content "$pages\home.html" "<!doctype html><title>Home Page</title><p>home</p>" -Encoding ascii
Set-Content "$pages\first.html" "<!doctype html><title>First Page</title><p>first</p>" -Encoding ascii
$firstUrl = ([Uri]"$pages\first.html").AbsoluteUri
ResetBrowserSettings @{ restore_windows = 0; remote_debugging_port = $DebugPort; home_page = ([Uri]"$pages\home.html").AbsoluteUri }

# ---- the browser, and Winamp started again ----

# Its window is there, and not on show yet: Winamp's menu or the last session brings it up.
function StartBrowser {
    $script:p = StartWinamp
    $script:procId = [uint32]$p.Id
    [void](WaitFor { (Frames $procId).Count -ge 1 })
    $script:frame = (Frames $procId)[0]
    $script:client = ClientOf $frame
}
# The first page waits for the extensions, and is there for good once it has come.
function HomePageLoads { WaitFor { [W]::Title($frame) -eq "Home Page" } 60 }
function ShowBrowser {
    [void][W]::ShowWindowAsync($frame, 8)  # SW_SHOWNA
    Check (HomePageLoads) "Winamp starts, and the home page loads: '$([W]::Title($frame))'"
}
# Closes Winamp, does something with the files while no browser has them, and starts it again.
function Restart([scriptblock]$meanwhile = {}) {
    QuitWinamp $p
    [void](WaitFor { -not (PortOpen) } 20)
    & $meanwhile
    StartBrowser
}
function Log { if (Test-Path $logFile) { [IO.File]::ReadAllText($logFile, [Text.Encoding]::Unicode) } else { "" } }

# ---- the buttons and the popup ----

function Buttons($client) {
    @([W]::Children($client) | Where-Object { [W]::Class($_) -eq "ExodiumExtensionButton" -and [W]::IsWindowVisible($_) } | Sort-Object { (PlaceOf $_).L })
}
function ButtonNames($client) { @(Buttons $client | ForEach-Object { [W]::Text($_) }) -join "|" }
function ClickButton([string]$name) { PostClick @(Buttons $client | Where-Object { [W]::Text($_) -eq $name })[0] 6 6 }
# The popup's window: on show, or there at all.
function AnyPopup { @([W]::TopLevel($procId) | Where-Object { [W]::Class($_) -eq "ExodiumExtensionPopup" })[0] }
function Popup { @(AnyPopup | Where-Object { $_ -and [W]::IsWindowVisible($_) })[0] }
# Opens an extension's popup, and says what the debugging port has for its page.
function OpenPopup([string]$name, [string]$address) {
    ClickButton $name
    [void](WaitFor { Popup } 20)
    Start-Sleep -Milliseconds 700  # it takes its page's size as it comes up
    Target $address
}

# ---- what the debugging port has: pages, popups and service workers ----

# The first by its address; nothing while the browser process is starting, or starting again.
function Target([string]$like) { try { @(Targets | Where-Object { $_.url -like $like })[0] } catch { $null } }
# A real click on what a selector finds in a page: some things take no other.
function ClickIn($target, [string]$selector) {
    $at = Evaluate $target.id "(() => { const r = document.querySelector('$selector')?.getBoundingClientRect(); return r ? [r.x + r.width / 2, r.y + r.height / 2] : [] })()"
    if (@($at).Count -ne 2) { return }
    foreach ($type in "mousePressed", "mouseReleased") {
        [void](Cdp $target.webSocketDebuggerUrl "Input.dispatchMouseEvent" @{ type = $type; x = $at[0]; y = $at[1]; button = "left"; clickCount = 1 })
    }
}
function PageShot($target, [string]$name) {
    $picture = Cdp $target.webSocketDebuggerUrl "Page.captureScreenshot" @{ format = "png" }
    New-Item -ItemType Directory -Force "$ScratchDir\shots" | Out-Null
    if ($picture.data) { [IO.File]::WriteAllBytes("$ScratchDir\shots\$name", [Convert]::FromBase64String($picture.data)); "        screenshot: $ScratchDir\shots\$name" }
}

# ---- the extensions page ----

function OwnPage { Target "https://exodium.invalid/extensions" }
function AskOwnPage([string]$script) { Evaluate (OwnPage).id $script }
function OpenOwnPage {
    Navigate $client "exodium://extensions"
    [void](WaitFor { [W]::Title($frame) -eq "Extensions" -and (AskOwnPage "document.querySelector('#list')?.innerText ?? ''") } 20)
}
# Its rows, as "name on" or "name off", with "settings" for one that has a button for them.
function Rows {
    AskOwnPage "[...document.querySelectorAll('.row')].map(r => r.querySelector('.name').textContent + (r.querySelector('input')?.checked ? ' on' : ' off') + ([...r.querySelectorAll('button')].some(b => b.textContent === 'Settings') ? ' settings' : '')).join('|')"
}
# Presses something in an extension's row: a button by what it says, or its switch ("input").
function PressInRow([string]$name, [string]$what) {
    [void](AskOwnPage "(() => { document.querySelector('#pressed')?.removeAttribute('id'); const r = [...document.querySelectorAll('.row')].find(r => r.querySelector('.name').textContent === '$name'); const e = '$what' === 'input' ? r.querySelector('input') : [...r.querySelectorAll('button')].find(b => b.textContent === '$what'); e.id = 'pressed'; })()")
    ClickIn (OwnPage) "#pressed"
}
function Notice { (AskOwnPage "document.querySelector('#bar').innerText") -replace '\s+', ' ' }

# ---- extensions of the test's own ----

# Puts one in, as one from the store is once it has been fetched: in a folder named by its
# id, which comes from its key, which is in its manifest. Says its id.
function PutExtension([string]$name, [hashtable]$manifest, [hashtable]$files = @{}) {
    $sha = [Security.Cryptography.SHA256]::Create()
    $key = $sha.ComputeHash([Text.Encoding]::UTF8.GetBytes($name))
    $id = -join ($sha.ComputeHash($key)[0..15] | ForEach-Object { [char](97 + ($_ -shr 4)); [char](97 + ($_ -band 15)) })
    $all = @{ manifest_version = 3; name = $name; version = "1.0"; key = [Convert]::ToBase64String($key) }
    foreach ($entry in $manifest.Keys) { $all[$entry] = $manifest[$entry] }
    $files["manifest.json"] = $all | ConvertTo-Json -Depth 6
    foreach ($file in $files.Keys) {
        New-Item -ItemType Directory -Force (Split-Path "$extensions\$id\$file") | Out-Null
        Set-Content "$extensions\$id\$file" $files[$file] -Encoding ascii
    }
    $id
}
# A newer version of one, fetched and waiting beside it for Winamp to start.
function StageUpdate([string]$id, [hashtable]$changes) {
    robocopy "$extensions\$id" "$extensions\$id.new" /E /XF exodium-given.txt /NFL /NDL /NJH /NJS /NP | Out-Null
    $manifest = Get-Content "$extensions\$id\manifest.json" -Raw | ConvertFrom-Json
    foreach ($entry in $changes.Keys) { $manifest | Add-Member -Force $entry $changes[$entry] }
    Set-Content "$extensions\$id.new\manifest.json" ($manifest | ConvertTo-Json -Depth 6) -Encoding ascii
}
function VersionIn([string]$folder) {
    $manifest = "$extensions\$folder\manifest.json"
    if (Test-Path $manifest) { (Get-Content $manifest -Raw | ConvertFrom-Json).version } else { "none" }
}

function TestOwn {
    # A popup that asks for the tab in view, with settings, its name in a text of its own.
    $aardvark = PutExtension "Aardvark" @{ name = "__MSG_title__"; default_locale = "en"; permissions = @("tabs"); action = @{ default_popup = "pop.html" }
                                           options_ui = @{ page = "opt.html"; open_in_tab = $true } } @{
        "_locales\en\messages.json" = '{"title": {"message": "Aardvark"}}'
        "pop.html" = '<!doctype html><meta charset="utf-8"><style>body{margin:0;width:200px} #box{height:100px}</style><div id="box"><b id="where"></b></div><script src="pop.js"></script>'
        "pop.js" = 'chrome.tabs.query({active: true, currentWindow: true}, tabs => { document.querySelector("#where").textContent = tabs[0]?.url; });'
        "opt.html" = '<!doctype html><title>Aardvark settings</title><p>options</p>' }
    # One with nothing to open, which is to have no button, and one with a picture.
    $quiet = PutExtension "Quiet" @{}
    $zebra = PutExtension "Zebra" @{ action = @{ default_popup = "pop.html" }; icons = @{ "48" = "zebra.png" } } @{ "pop.html" = "<!doctype html><p>zebra</p>" }
    $picture = New-Object Drawing.Bitmap 48, 48
    $picture.Save("$extensions\$zebra\zebra.png"); $picture.Dispose()
    # What a removal cut short leaves: a folder with no manifest. And a version waiting for one that isn't installed.
    $left = "a" * 32; $orphan = "$("b" * 32).new"
    foreach ($folder in $left, $orphan) { New-Item -ItemType Directory -Force "$extensions\$folder" | Out-Null }
    Set-Content "$extensions\$left\left.txt" "x" -Encoding ascii
    Set-Content "$extensions\$orphan\manifest.json" '{"name": "gone", "version": "2"}' -Encoding ascii

    StartBrowser
    ShowBrowser
    Check (-not (Test-Path "$extensions\$left") -and -not (Test-Path "$extensions\$orphan")) "what removed extensions left behind is cleared away"
    Check (WaitFor { (ButtonNames $client) -eq "Aardvark|Zebra" }) "a button for each extension with a popup, by its name in its own texts: '$(ButtonNames $client)'"
    Check (@($aardvark, $quiet, $zebra | Where-Object { Test-Path "$extensions\$_\exodium-given.txt" }).Count -eq 3) "all three are marked as given to the profile"
    Navigate $client $firstUrl
    Check (WaitFor { [W]::Title($frame) -eq "First Page" } 30) "a page loads: '$([W]::Title($frame))'"
    Shot $frame "toolbar.png"

    "The popup"
    $popupUrl = "chrome-extension://$aardvark/pop.html*"
    $pop = OpenPopup "Aardvark" $popupUrl
    Check ([bool](Popup)) "a click on its button opens an extension's popup"
    $button = PlaceOf @(Buttons $client)[0]; $place = PlaceOf (Popup)
    Check ($place.R -eq $button.R -and $place.T -ge $button.B -and $place.T -le $button.B + 4) "right under the button"
    $where = Evaluate $pop.id "document.querySelector('#where').textContent"
    Check ($where -eq $firstUrl) "chrome.tabs.query with a callback gives it the tab in view: '$where'"
    Check ((Evaluate $pop.id "chrome.tabs.getCurrent().then(t => String(t))") -eq "undefined") "it is told it is in no tab, as in Chrome"
    Check ((Evaluate $pop.id "chrome.windows.getCurrent().then(w => chrome.tabs.query({active: true, windowId: w.id})).then(t => t[0]?.url)") -eq $firstUrl) "the window it is told of is the page's"
    Check ((Evaluate $pop.id "new Promise(done => chrome.windows.getLastFocused({populate: true}, w => done(w.tabs?.[0]?.url)))") -eq $firstUrl) "and so with a callback and what to leave in"
    # Its size is its page's, within a pixel for the screen's scale.
    $size = { Evaluate $pop.id "innerWidth + 'x' + innerHeight" }
    $sized = { param([int]$w, [int]$h) $now = (& $size) -split "x"; [Math]::Abs([int]$now[0] - $w) -le 1 -and [Math]::Abs([int]$now[1] - $h) -le 1 }
    $resize = { param([int]$w, [int]$h) [void](Evaluate $pop.id "document.body.style.width = '${w}px'; document.querySelector('#box').style.height = '${h}px'; 1") }
    Check (& $sized 200 100) "it is at its page's size: $(& $size)"
    foreach ($to in @(320, 240), @(320, 90), @(200, 200), @(95, 95), @(210, 210), @(110, 110)) {
        & $resize $to[0] $to[1]
        Check (WaitFor { & $sized $to[0] $to[1] } 5) "and goes with it, larger and smaller, to $($to -join 'x'): $(& $size)"
    }
    & $resize 320 3000
    Check (WaitFor { (& $size) -match "^3\d\dx600$" } 5) "but no taller than Chrome's: $(& $size)"
    Shot (Popup) "popup.png"
    [void](CdpBrowser "Browser.crashGpuProcess")
    Check ((WaitFor { (Log) -like "*The graphics process ended*" } 10) -and -not (WaitFor { -not (Popup) } 2)) "the graphics process ending, which the page outlives, leaves it open"
    [void](Evaluate $pop.id "setTimeout(() => window.close(), 50); 1")
    Check (WaitFor { -not (AnyPopup) } 5) "it goes when its page closes itself"
    $pop = OpenPopup "Aardvark" $popupUrl
    [void](Cdp $pop.webSocketDebuggerUrl "Page.crash")
    Check (WaitFor { -not (AnyPopup) } 10) "and when its page's own process ends"
    [void](OpenPopup "Aardvark" $popupUrl)
    ClickButton "Aardvark"
    Check (WaitFor { -not (AnyPopup) } 5) "and with a second click on the button"
    $pop = OpenPopup "Aardvark" $popupUrl
    [void](Evaluate $pop.id "chrome.runtime.openOptionsPage(); 1")
    Check (WaitFor { (TabTexts $client)[1] -eq "Aardvark settings" } 10) "chrome.runtime.openOptionsPage opens its settings in a tab: '$((TabTexts $client) -join "' | '")'"
    if (AnyPopup) { ClickButton "Aardvark"; [void](WaitFor { -not (AnyPopup) } 5) }

    "The buttons in other windows"
    $was = PlaceOf $frame
    [void][W]::SetWindowPos($frame, [IntPtr]::Zero, 0, 0, 420, 500, 0x0016)  # SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE
    Start-Sleep -Milliseconds 700
    $bar = PlaceOf (Control $client 1003)
    Check ($bar.R - $bar.L -ge 100) "a narrow window keeps an address bar, $($bar.R - $bar.L) wide, with buttons '$(ButtonNames $client)'"
    [void][W]::SetWindowPos($frame, [IntPtr]::Zero, 0, 0, ($was.R - $was.L), ($was.B - $was.T), 0x0016)
    Check (WaitFor { (ButtonNames $client) -eq "Aardvark|Zebra" } 5) "back at its old width, both buttons are there"
    PressKeys $client @($VK_CONTROL) 0x4E  # Ctrl+N
    [void](WaitFor { (Frames $procId).Count -eq 2 } 10)
    $second = @(Frames $procId | Where-Object { $_ -ne $frame })[0]
    Check (WaitFor { (ButtonNames (ClientOf $second)) -eq "Aardvark|Zebra" } 10) "a new window has them as well: '$(ButtonNames (ClientOf $second))'"
    [void][W]::PostMessage($second, 0x0010, [IntPtr]::Zero, [IntPtr]::Zero)  # WM_CLOSE
    [void](WaitFor { (Frames $procId).Count -eq 1 } 10)

    "The extensions page"
    OpenOwnPage
    Check ([W]::Title($frame) -eq "Extensions" -and (UrlOf $client) -eq "exodium://extensions") "exodium://extensions opens it, under that name: '$(UrlOf $client)'"
    Check (WaitFor { (Rows) -eq "Aardvark on settings|Quiet on|Zebra on" } 10) "every extension is on it, one with no popup as well: '$(Rows)'"
    Check ((AskOwnPage "[...document.querySelectorAll('.row img')].map(i => i.naturalWidth).join()") -eq "48") "with its picture, if it has one"
    PageShot (OwnPage) "page.png"
    PressInRow "Zebra" "input"
    Check (WaitFor { (ButtonNames $client) -eq "Aardvark" -and (Rows) -like "*|Zebra off" } 10) "turned off, one's button goes at once: '$(ButtonNames $client)', '$(Rows)'"

    "Updates"
    # One that asks for nothing Chrome says a word about, and one that does.
    Restart {
        StageUpdate $quiet @{ version = "1.1"; permissions = @("alarms", "storage") }
        StageUpdate $aardvark @{ version = "2.0"; permissions = @("tabs", "storage", "downloads"); host_permissions = @("https://*.example.com/*") }
    }
    # On show only once the extensions have been seen to, with nobody to tell of an update by then.
    [void](HomePageLoads)
    ShowBrowser
    Check ((VersionIn $quiet) -eq "1.1" -and -not (Test-Path "$extensions\$quiet.new")) "an update that asks for nothing more goes in as Winamp starts: $(VersionIn $quiet)"
    Check ((VersionIn $aardvark) -eq "1.0" -and (VersionIn "$aardvark.new") -eq "2.0") "one that asks for more waits: $(VersionIn $aardvark), $(VersionIn "$aardvark.new")"
    Check ((WaitFor { (ButtonNames $client) -eq "Aardvark" }) -and -not (WaitFor { (ButtonNames $client) -ne "Aardvark" } 2)) "the version in use works on, and what was turned off is off still: '$(ButtonNames $client)'"
    Check ((WaitFor { (TabButtons $client).Count -eq 2 } 10) -and (TabTexts $client)[1] -eq "An extension's update waits" -and [W]::Title($frame) -eq "Home Page") "a tab says so, behind the one in view: '$((TabTexts $client) -join "' | '")'"
    ClickTab (TabButtons $client)[1]
    $asks = { AskOwnPage "document.querySelector('.asks span')?.textContent ?? ''" }
    Check (WaitFor { (& $asks) -eq "Version 2.0 asks to be allowed more: Manage your downloads. Read and change your data on all example.com sites." } 20) "looked at, it is the extensions page, which says what is asked: '$(& $asks)'"
    PageShot (OwnPage) "page-asks.png"
    PressInRow "Zebra" "input"
    Check (WaitFor { (ButtonNames $client) -eq "Aardvark|Zebra" } 10) "the one that was off is turned on again there: '$(ButtonNames $client)'"

    Restart
    ShowBrowser
    [void](WaitFor { (ButtonNames $client) -eq "Aardvark|Zebra" })
    Start-Sleep -Seconds 2
    Check ((VersionIn $aardvark) -eq "1.0" -and (TabButtons $client).Count -eq 1) "not allowed, it waits still, and nobody is told again: $(VersionIn $aardvark), $((TabButtons $client).Count) tab"
    OpenOwnPage
    ClickIn (OwnPage) ".asks button"
    $about = { AskOwnPage "document.querySelector('.about').textContent" }
    Check ((WaitFor { (& $about) -eq "1.0, and 2.0 once Winamp starts again" } 5) -and -not (& $asks)) "allowed, it is to go in next time: '$(& $about)'"

    # With a new profile as well, as on another PC: what is in the folders is given to it.
    Restart { Start-Sleep -Seconds 1; Remove-Item "$wa\Plugins\exodium_data\webview_profile" -Recurse -Force }
    ShowBrowser
    Check ((VersionIn $aardvark) -eq "2.0" -and -not (Test-Path "$extensions\$aardvark.new")) "and does: $(VersionIn $aardvark)"
    Check (WaitFor { (ButtonNames $client) -eq "Aardvark|Zebra" }) "a new profile is given them all again: '$(ButtonNames $client)'"
    OpenOwnPage
    Check (WaitFor { (& $about) -eq "2.0" } 5) "the page says the new version: '$(& $about)'"

    "Settings and removing"
    PressInRow "Aardvark" "Settings"
    Check (WaitFor { [W]::Title($frame) -eq "Aardvark settings" -and (TabButtons $client).Count -eq 2 } 10) "Settings opens an extension's settings in a tab, in view: '$((TabTexts $client) -join "' | '")'"
    ClickTab (TabButtons $client)[0]
    PressInRow "Aardvark" "Remove"
    Check ((AskOwnPage "document.querySelector('.row').innerText") -like "*Remove it*") "Remove asks first: '$((AskOwnPage "document.querySelector('.row').innerText") -replace '\s+', ' ')'"
    PressInRow "Aardvark" "Keep"
    Check ((Rows) -like "Aardvark on settings|*" -and (Test-Path "$extensions\$aardvark")) "Keep keeps it: '$(Rows)'"
    PressInRow "Aardvark" "Remove"; PressInRow "Aardvark" "Remove"
    Check (WaitFor { (Rows) -eq "Quiet on|Zebra on" } 10) "Remove, and Remove again, removes it: '$(Rows)'"
    Check ((ButtonNames $client) -eq "Zebra" -and (WaitFor { -not (Test-Path "$extensions\$aardvark") } 5)) "its button and its folder with it: '$(ButtonNames $client)'"

    # A tab of Claude's is given no such page, and has no say.
    Check (OpenedOk (StartOpen (([Uri]"$PSScriptRoot\exodium_start.html").AbsoluteUri + "#pid=$PID&test"))) "a tab of Claude's opens"
    [void](WaitFor { Target "*exodium_start.html*" } 20)
    $claudes = Target "*exodium_start.html*"
    [void](Cdp $claudes.webSocketDebuggerUrl "Page.navigate" @{ url = "https://exodium.invalid/extensions" })
    # There is no such site, so it comes to the browser's own page for that.
    $seen = { Evaluate $claudes.id "document.readyState + ', ' + document.querySelectorAll('.row').length + ' rows, at ' + location.href" }
    Check (WaitFor { (& $seen) -like "complete, 0 rows, at chrome-error:*" } 20) "and doesn't get the extensions page: '$(& $seen)'"

    "One the browser process dies of"
    # A theme there without having come by the store's page, which would have turned it away.
    Restart {
        New-Item -ItemType Directory -Force "$extensions\$("c" * 32)" | Out-Null
        Set-Content "$extensions\$("c" * 32)\manifest.json" '{"manifest_version": 2, "version": "3", "name": "Deadly", "theme": {"colors": {"frame": [0, 0, 0]}}}' -Encoding ascii
    }
    ShowBrowser
    Check (WaitFor { (Log) -like "*died twice*" }) "is given up on"
    Start-Sleep -Seconds 6
    $deaths = [regex]::Matches((Log), "The browser process ended").Count
    Check ($deaths -eq 2) "after the second time: it died $deaths times"
    OpenOwnPage
    Check ([W]::Title($frame) -eq "Extensions" -and (ButtonNames $client) -eq "Zebra") "and the browser and the others work: '$([W]::Title($frame))', '$(ButtonNames $client)', '$(Rows)'"
    foreach ($name in @((Rows) -split "\|" | ForEach-Object { $_ -replace " (on|off)( settings)?$" })) { PressInRow $name "Remove"; PressInRow $name "Remove"; Start-Sleep -Milliseconds 500 }
    Check (WaitFor { (ButtonNames $client) -eq "" -and (AskOwnPage "document.querySelector('#list').innerText") -like "No extensions yet*" } 10) "with the last one removed, the page says how to add one: '$(AskOwnPage "document.querySelector('#list').innerText")'"
}

# ---- the Chrome Web Store ----

$storeUrl = "https://chromewebstore.google.com/detail"
function StorePage { Target "$storeUrl/*" }
function StoreButton { Evaluate (StorePage).id "[...document.querySelectorAll('button')].map(b => b.textContent.trim()).find(t => /(Add to|Remove from) Chrome/.test(t)) ?? ''" }
function OpenInStore([string]$path) {
    Navigate $client "$storeUrl/$path"
    [void](WaitFor { Target "$storeUrl/$path*" } 20)
    WaitFor { (StoreButton) -eq "Add to Chrome" }
}
function PressStoreButton {
    [void](Evaluate (StorePage).id "(() => { document.querySelector('#pressed')?.removeAttribute('id'); const b = [...document.querySelectorAll('button')].find(b => /(Add to|Remove from) Chrome/.test(b.textContent)); if (b) b.id = 'pressed'; })()")
    ClickIn (StorePage) "#pressed"
}
# The store's page has its button before its own script listens to it: pressed again, if nothing comes of it.
function StoreAsks {
    foreach ($try in 1..5) {
        PressStoreButton
        if (WaitFor { (BrowserDialogs).Count -ge 1 } 3) { Start-Sleep -Milliseconds 700; return $true }
    }
    return $false
}
# The browser's own questions: windows of its process, read and answered by the names in them.
function BrowserDialogs {
    @(WebViewPopups $procId | Where-Object { [W]::Class($_) -eq "Chrome_WidgetWin_1" } | ForEach-Object { [Windows.Automation.AutomationElement]::FromHandle($_) })
}
function DialogText {
    @(BrowserDialogs | ForEach-Object { $_.FindAll("Descendants", [Windows.Automation.Condition]::TrueCondition) } | ForEach-Object { $_.Current.Name } | Where-Object { $_ } | Select-Object -Unique) -join " | "
}
function Answer([string]$name) {
    $named = New-Object Windows.Automation.PropertyCondition ([Windows.Automation.AutomationElement]::NameProperty), $name
    foreach ($button in @(BrowserDialogs | ForEach-Object { $_.FindAll("Descendants", $named) })) {
        $pattern = $null
        if ($button.TryGetCurrentPattern([Windows.Automation.InvokePattern]::Pattern, [ref]$pattern)) { $pattern.Invoke(); return $true }
    }
    return $false
}
function Folders { @(Get-ChildItem $extensions -Directory | Where-Object { $_.Name -ne "exodium_tab_helper" } | ForEach-Object Name) -join ", " }

function TestStore {
    $ubol = "ddkjiahejlhfcafbddmgiahcphecmpfh"
    $dark = "eimadpbcbfnmbkopoojfekhnkhdbieeh"

    StartBrowser
    ShowBrowser
    Check ((ButtonNames $client) -eq "" -and -not (Folders)) "a new user has no extension, and no button for one"
    Check (OpenInStore "ublock-origin-lite/$ubol") "an extension's page in the store has its button: '$(StoreButton)'"
    Check (StoreAsks) "pressed, the browser asks first: '$(DialogText)'"
    Check (-not (Test-Path "$extensions\$ubol")) "and nothing is installed before the answer"
    Check (Answer "Add extension") "'Add extension' is pressed"
    Check (WaitFor { (ButtonNames $client) -eq "uBlock Origin Lite" } 60) "it is installed, with its button on the toolbar: '$(ButtonNames $client)'"
    Check (WaitFor { (StoreButton) -eq "Remove from Chrome" } 10) "the store's page says so, too: '$(StoreButton)'"
    Check ((Folders) -eq $ubol -and (Test-Path "$extensions\$ubol\exodium-given.txt")) "its folder is in place: '$(Folders)'"
    Check (-not [W]::IsWindowVisible((Control $client 1007))) "and there is no download to show for it"
    Shot $frame "store.png"

    # Its popup, for the page in view, and its settings, from the popup's cog: in a tab here, not in a window of the browser's own.
    $pop = OpenPopup "uBlock Origin Lite" "chrome-extension://$ubol/popup.html*"
    $for = Evaluate $pop.id "document.querySelector('#hostname')?.textContent"
    Check ($for -like "*chromewebstore.google.com*") "its popup opens at once, for the page in view: '$for'"
    $page = Evaluate $pop.id "[document.documentElement.scrollWidth, document.documentElement.scrollHeight, innerWidth, innerHeight]"
    Check ([Math]::Abs($page[0] - $page[2]) -le 1 -and [Math]::Abs($page[1] - $page[3]) -le 1) "as large as its page: $($page -join ' ')"
    Shot (Popup) "ublock-popup.png"
    ClickIn $pop "#gotoDashboard"
    Check (WaitFor { (TabButtons $client).Count -eq 2 -and (Target "chrome-extension://$ubol/dashboard.html*") } 10) "its cog opens its settings in a tab: '$((TabTexts $client) -join "' | '")'"
    Check ((WaitFor { -not (AnyPopup) } 5) -and @(WebViewPopups $procId).Count -eq 0) "the popup goes, and no window of the browser's own comes up"

    "Removed in the store, and added again"
    ClickTab (TabButtons $client)[0]
    Check (StoreAsks) "'Remove from Chrome' asks as well: '$(DialogText)'"
    Check (Answer "Remove") "'Remove' is pressed"
    Check (WaitFor { (ButtonNames $client) -eq "" -and -not (Folders) } 10) "it goes from the toolbar, and its folder with it: '$(ButtonNames $client)', '$(Folders)'"
    Check (WaitFor { (StoreButton) -eq "Add to Chrome" } 10) "the store's page offers it again"
    [void](StoreAsks); [void](Answer "Add extension")
    Check (WaitFor { (ButtonNames $client) -eq "uBlock Origin Lite" } 60) "and it can be added again"

    "What isn't added"
    Check (OpenInStore "dark-reader/$dark") "another's page"
    Check ((StoreAsks) -and (Answer "Cancel")) "'Cancel' is the answer"
    Start-Sleep -Seconds 4
    Check ((ButtonNames $client) -eq "uBlock Origin Lite" -and (Folders) -eq $ubol) "and nothing is installed: '$(Folders)'"
    # One that can't be put in place: a file in the way is in use.
    New-Item -ItemType Directory -Force "$extensions\$dark" | Out-Null
    $held = [IO.File]::Open("$extensions\$dark\held.txt", "Create", "ReadWrite", "None")
    try {
        [void](StoreAsks); [void](Answer "Add extension")
        Check ((WaitFor { [W]::Title($frame) -eq "Extensions" } 60) -and (WaitFor { (Notice) -like "*wasn't added*" } 10)) "one that can't be put in place brings the extensions page up, which says so: '$(Notice)'"
        PageShot (OwnPage) "page-notice.png"
    } finally { $held.Close() }
    # A theme has the same button, and the browser asks nothing for one. Pressed again if the page wasn't listening yet.
    foreach ($tab in @(TabButtons $client | Select-Object -Skip 1)) { [void][W]::PostMessage($tab, 0x0208, [IntPtr]::Zero, (LParam 5 5)) }  # WM_MBUTTONUP closes it
    [void](WaitFor { (TabButtons $client).Count -eq 1 } 10)
    [void](OpenInStore "just-black/aghfnjkcakhmadgdomlmlhhaocbkloab")
    foreach ($again in 1..3) {
        Start-Sleep -Seconds 2
        PressStoreButton
        if (WaitFor { [W]::Title($frame) -eq "Extensions" } 12) { break }
    }
    Check ((WaitFor { (Notice) -like "*theme*wasn't added*" } 10)) "a theme isn't added, and the user is told: '$(Notice)'"
    Check (-not (Test-Path "$extensions\aghfnjkcakhmadgdomlmlhhaocbkloab")) "and nothing of it is left: '$(Folders)'"

    Restart
    ShowBrowser
    Check (WaitFor { (ButtonNames $client) -eq "uBlock Origin Lite" }) "after a restart the one that was added is there still: '$(ButtonNames $client)'"
}

function TestBitwarden {
    $id = "nngceckbapebfimnlniiiahkandclblb"
    StartBrowser
    ShowBrowser
    Check ((ButtonNames $client) -eq "") "nobody has Bitwarden unasked"
    Check ((OpenInStore "bitwarden-password-manage/$id") -and (StoreAsks) -and (Answer "Add extension")) "it is added from the store"
    Check (WaitFor { (ButtonNames $client) -eq "Bitwarden Password Manager" } 90) "and has its button: '$(ButtonNames $client)'"
    Check (Test-Path "$extensions\$id\exodium_windows.js") "with Exodium's fix for its windows"
    # It opens its welcome page in a tab of its own once it is installed.
    [void](WaitFor { (TabButtons $client).Count -eq 2 } 15)
    ClickTab (TabButtons $client)[0]
    Navigate $client $firstUrl
    Check (WaitFor { [W]::Title($frame) -eq "First Page" } 30) "a page loads: '$((TabTexts $client) -join "' | '")'"

    $popupUrl = "chrome-extension://$id/popup/index.html*"
    $pop = OpenPopup "Bitwarden Password Manager" $popupUrl
    Check (WaitFor { (Evaluate $pop.id "innerWidth + 'x' + innerHeight") -eq "480x600" } 10) "its popup opens, at the size Bitwarden asks for: $(Evaluate $pop.id "innerWidth + 'x' + innerHeight")"
    Shot (Popup) "bitwarden-popup.png"
    Check ((Evaluate $pop.id "new Promise(done => chrome.tabs.query({active: true, currentWindow: true}, t => done(t[0]?.url)))") -eq $firstUrl) "asked for the tab in view, the browser gives it the page"
    Check ((Evaluate $pop.id "chrome.tabs.query({title: 'First Page'}).then(t => t.length)") -eq 1) "other questions are answered as ever"
    PressKeys $client @($VK_CONTROL, $VK_SHIFT) 0x59  # Y
    Check (WaitFor { -not (AnyPopup) } 5) "Ctrl+Shift+Y closes it"
    PressKeys $client @($VK_CONTROL, $VK_SHIFT) 0x59
    Check (WaitFor { Popup } 20) "and opens it"
    PressKeys $client @($VK_CONTROL, $VK_SHIFT) 0x59
    [void](WaitFor { -not (AnyPopup) } 5)

    # The window it asks for to unlock the vault opens this popup instead, which goes once
    # Bitwarden goes on from its lock page to its tabs.
    $worker = @(Targets | Where-Object { $_.type -eq "service_worker" -and $_.url -like "chrome-extension://$id/*" })[0]
    $tabs = (TabButtons $client).Count
    [void](Evaluate $worker.id "chrome.windows.create({url: chrome.runtime.getURL('popup/index.html?uilocation=popout&singleActionPopout=auth_unlockExtension'), type: 'popup', width: 380, height: 630}); 1")
    Check (WaitFor { Popup } 20) "the window Bitwarden asks for to unlock the vault opens the popup"
    Start-Sleep -Seconds 1
    Check ((Frames $procId).Count -eq 1 -and (TabButtons $client).Count -eq $tabs) "and no window or tab"
    $pop = Target $popupUrl
    $goTo = { param([string]$page) [void](Evaluate $pop.id "history.replaceState(null, '', '#/$page'); 1"); Start-Sleep -Milliseconds 700 }
    & $goTo "tabs/vault"
    Check ([bool](Popup)) "its tabs with no lock page before them leave it open"
    & $goTo "lock"; & $goTo "tabs/vault"
    Check (WaitFor { -not (AnyPopup) } 5) "on from the lock page to its tabs, it closes"

    [void][W]::PostMessage($frame, 0x0010, [IntPtr]::Zero, [IntPtr]::Zero)  # WM_CLOSE
    Start-Sleep -Seconds 6
    Check (PortOpen) "with every window closed, the browser process is kept up, for the vault's key"
}

$plugin = Get-Item "$wa\Plugins\gen_browser.dll"
"plugin: $($plugin.Length) bytes, $($plugin.LastWriteTime)"
foreach ($each in $(if ($Part) { $Part } else { "Own", "Store", "Bitwarden" })) {
    "=== extensions: $each ==="
    Remove-Item "$wa\Plugins\exodium_data" -Recurse -Force -ErrorAction SilentlyContinue
    try { & "Test$each" }
    catch { Check $false "the part went to its end: $_ at line $($_.InvocationInfo.ScriptLineNumber)" }
    finally { QuitWinamp $p }
    Check (WaitFor { -not (PortOpen) } 20) "and leaves no browser behind"
}
"=== extensions: $($script:failures) failure(s) ==="
exit $script:failures
