param(
    [int]$Sure = 300,
    [string]$LogTag = '*:i',
    [switch]$Window,
    [switch]$Verbose
)

$root = Split-Path $PSScriptRoot
[void](New-Item -ItemType Directory -Force -Path "$root\output\screen")
$env:ANDROID_LOG_TAGS = $LogTag
if ($Verbose) { $env:COMPAT_CRASH_ALL = '1'; $env:COMPAT_VM_WATCH = '1' }
$env:SURFACE_HIDDEN = if ($Window) { '0' } else { '1' }
$env:SURFACE_FRAME = "$root\output\screen\endPos-frame.bmp"
$process = Start-Process -FilePath "$root\Android.exe" -PassThru
[void]$process.Handle
if ($process.WaitForExit($Sure * 1000)) {
    "Android.exe exited on its own: $($process.ExitCode)"
} else {
    Stop-Process -Id $process.Id -Force
    "Android.exe was still running after $Sure s, terminated"
}
