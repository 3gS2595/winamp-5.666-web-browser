<#
.SYNOPSIS
    Puts a release's plugins into the Winamp on this PC, over the ones it has.

.DESCRIPTION
    For a PC that already has Winamp and Exodium, as import-setup.ps1 leaves one. Close
    Winamp first, unpack the release's zip anywhere and double-click update.cmd, which
    runs this.

    Every file in the Plugins folder beside this script that differs from Winamp's is
    copied into Winamp's Plugins folder. A file it replaces is kept beside the new one as
    <name>.<date>-before-update.bak. Nothing else is touched: the history, the browser
    profile (Plugins\exodium_data) and the settings stay as they are.

.EXAMPLE
    .\update.ps1

.EXAMPLE
    .\update.ps1 -WinampDir D:\Winamp
#>
param(
    # Where Winamp is. By default Documents\Winamp or %USERPROFILE%\Winamp, where import-setup.ps1 puts it.
    [string]$WinampDir
)

$ErrorActionPreference = "Stop"

$from = Join-Path $PSScriptRoot "Plugins"
if (-not (Test-Path -LiteralPath $from)) { throw "The release's Plugins folder should be beside this script, in $PSScriptRoot. Unpack the whole zip." }

if (-not $WinampDir) {
    $WinampDir = (Join-Path ([Environment]::GetFolderPath("MyDocuments")) "Winamp"), (Join-Path $env:USERPROFILE "Winamp") |
        Where-Object { Test-Path -LiteralPath (Join-Path $_ "winamp.exe") } | Select-Object -First 1
    if (-not $WinampDir) { throw "Winamp isn't in Documents\Winamp or $env:USERPROFILE\Winamp. Give its folder: update.cmd -WinampDir <folder>" }
}
elseif (-not (Test-Path -LiteralPath (Join-Path $WinampDir "winamp.exe"))) { throw "There's no winamp.exe in $WinampDir." }
$to = Join-Path $WinampDir "Plugins"

$files = @(Get-ChildItem -LiteralPath $from -File)
$changed = @($files | Where-Object {
    $old = Join-Path $to $_.Name
    -not (Test-Path -LiteralPath $old) -or (Get-FileHash -LiteralPath $old).Hash -ne (Get-FileHash -LiteralPath $_.FullName).Hash
})
if (-not $changed) {
    Write-Host "The Winamp in $WinampDir already has this release."
    return
}

# Before anything is written: Windows won't open a plugin for writing while a running Winamp
# has it loaded, and an update that stopped halfway would leave plugins of two builds.
foreach ($file in $changed) {
    $old = Join-Path $to $file.Name
    if (-not (Test-Path -LiteralPath $old)) { continue }
    try { [IO.File]::Open($old, "Open", "ReadWrite", "None").Close() }
    catch { throw "$($file.Name) is in use. Close Winamp and run this again." }
}

$stamp = Get-Date -Format "yyyy-MM-dd"
foreach ($file in $changed) {
    $old = Join-Path $to $file.Name
    # Run twice in a day, the first backup stays: it is the one from before the update.
    $backup = "$old.$stamp-before-update.bak"
    if ((Test-Path -LiteralPath $old) -and -not (Test-Path -LiteralPath $backup)) { Copy-Item -LiteralPath $old -Destination $backup }
    Copy-Item -LiteralPath $file.FullName -Destination $old
    # A zip from the web marks what is unpacked from it, and Windows asks before running a
    # marked exodium_open.exe: for every link, once Exodium is the default browser.
    Unblock-File -LiteralPath $old
    Write-Host "  $($file.Name)"
}
Write-Host "Updated $($changed.Count) of $($files.Count) files in $to. Start Winamp."
