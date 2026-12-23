<#
.SYNOPSIS
    Runs a test script on a desktop of its own, which Windows never shows.

.DESCRIPTION
    The test scripts run Winamp in a scratch copy and work its windows. On the desktop in
    use those windows would come up in front of whatever is being done there and take the
    keyboard, and what is done there would get in the way of the test. So each of them,
    unless it is told -OnScreen, starts itself again through this script: on a desktop made
    for the run, with -OnOwnDesktop and whatever else it was started with.

    What that run prints is passed on here as it prints it, and its exit code is this
    script's. A run stopped half way is ended, and so is the scratch Winamp it left.
#>
param(
    # The test script, and what it was started with: its $PSCommandPath and $PSBoundParameters.
    [Parameter(Mandatory)][string]$Script,
    [Parameter(Mandatory)][AllowEmptyCollection()][Collections.IDictionary]$Parameters,
    # The desktop's name. Runs going on at the same time each need their own.
    [Parameter(Mandatory)][string]$Desktop,
    # The scratch copy's winamp.exe. One still running when the run ends is ended.
    [Parameter(Mandatory)][string]$Winamp
)

$ErrorActionPreference = "Stop"

Add-Type @"
using System;
using System.Diagnostics;
using System.Runtime.InteropServices;
using System.Text;
public static class OwnDesktop {
    [DllImport("user32.dll", SetLastError = true, CharSet = CharSet.Unicode)]
    public static extern IntPtr CreateDesktopW(string name, IntPtr device, IntPtr mode, uint flags, uint access, IntPtr security);
    [DllImport("user32.dll")] public static extern bool CloseDesktop(IntPtr desktop);
    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    struct STARTUPINFO {
        public int cb; public string lpReserved; public string lpDesktop; public string lpTitle;
        public int dwX, dwY, dwXSize, dwYSize, dwXCountChars, dwYCountChars, dwFillAttribute, dwFlags;
        public short wShowWindow, cbReserved2; public IntPtr lpReserved2, hStdInput, hStdOutput, hStdError;
    }
    [StructLayout(LayoutKind.Sequential)]
    struct PROCESS_INFORMATION { public IntPtr hProcess, hThread; public int dwProcessId, dwThreadId; }
    [DllImport("kernel32.dll", SetLastError = true, CharSet = CharSet.Unicode)]
    static extern bool CreateProcessW(string application, StringBuilder commandLine, IntPtr processAttributes, IntPtr threadAttributes,
                                      bool inheritHandles, uint flags, IntPtr environment, string directory, ref STARTUPINFO startup,
                                      out PROCESS_INFORMATION info);
    [DllImport("kernel32.dll")] static extern bool CloseHandle(IntPtr handle);
    // Starts a program with no console window on the named desktop, which whatever it starts goes on as well.
    public static Process Start(string desktop, string commandLine, string directory) {
        var startup = new STARTUPINFO();
        startup.cb = Marshal.SizeOf(startup);
        startup.lpDesktop = desktop;
        PROCESS_INFORMATION info;
        const uint CREATE_NO_WINDOW = 0x08000000;
        if (!CreateProcessW(null, new StringBuilder(commandLine), IntPtr.Zero, IntPtr.Zero, false, CREATE_NO_WINDOW, IntPtr.Zero,
                            directory, ref startup, out info)) {
            throw new System.ComponentModel.Win32Exception();
        }
        try {
            Process process = Process.GetProcessById(info.dwProcessId);
            IntPtr kept = process.Handle; // the exit code can't be read later without it
            return process;
        } finally {
            CloseHandle(info.hThread);
            CloseHandle(info.hProcess);
        }
    }
}
"@

$made = [OwnDesktop]::CreateDesktopW($Desktop, [IntPtr]::Zero, [IntPtr]::Zero, 0, 0x10000000, [IntPtr]::Zero)  # GENERIC_ALL
if ($made -eq [IntPtr]::Zero) { throw "Couldn't make a desktop to run on ($([ComponentModel.Win32Exception]::new().Message)). -OnScreen runs without one." }

# The script again, as it was started: a switch by its name, anything else with its value.
$quote = { param($text) "'" + ("$text" -replace "'", "''") + "'" }
$arguments = "-OnOwnDesktop"
foreach ($name in $Parameters.Keys) {
    $value = $Parameters[$name]
    if ($value -is [switch]) { if ($value) { $arguments += " -$name" } }
    else { $arguments += " -$name $(& $quote $value)" }
}

# What it prints goes to a file, which is passed on here as it grows. An error that ends the
# script goes past the redirection, so that is written to the file as well: without it a run
# that fell over at once said nothing at all.
$log = Join-Path ([IO.Path]::GetTempPath()) "$([IO.Path]::GetFileNameWithoutExtension($Script))-$Desktop.log"
Remove-Item $log -ErrorAction SilentlyContinue
$command = "`$code = 1; try { & $(& $quote $Script) $arguments *> $(& $quote $log); `$code = `$LASTEXITCODE } " +
           "catch { (`$_ | Out-String), `$_.ScriptStackTrace >> $(& $quote $log) }; exit `$code"
$commandLine = "`"$PSHOME\powershell.exe`" -NoProfile -ExecutionPolicy Bypass -Command `"$command`""

"(running on a desktop of its own, out of sight; -OnScreen to watch it)"
$child = $null
$reader = $null
$exitCode = 1
try {
    $child = [OwnDesktop]::Start($Desktop, $commandLine, (Get-Location).Path)
    $pending = ""
    while ($true) {
        $finished = $child.HasExited
        if (-not $reader -and (Test-Path $log)) {
            $reader = New-Object IO.StreamReader((New-Object IO.FileStream($log, "Open", "Read", "ReadWrite")), $true)
        }
        if ($reader) {
            $lines = ($pending + $reader.ReadToEnd()) -split "`r?`n"
            $pending = $lines[-1]
            $lines | Select-Object -SkipLast 1
        }
        if ($finished) { break }
        Start-Sleep -Milliseconds 300
    }
    if ($pending) { $pending }
    $exitCode = $child.ExitCode
} finally {
    if ($reader) { $reader.Dispose() }
    # Stopped half way, it would leave a Winamp running where no one can see it.
    if ($child -and -not $child.HasExited) { & taskkill /pid $child.Id /t /f | Out-Null }
    foreach ($left in @(Get-Process winamp -ErrorAction SilentlyContinue | Where-Object { $_.Path -eq $Winamp })) {
        "  (stopping the test Winamp, left running on the test desktop)"
        $left.Kill()
    }
    [void][OwnDesktop]::CloseDesktop($made)
}
exit $exitCode
