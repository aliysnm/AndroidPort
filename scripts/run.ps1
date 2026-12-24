param(
    [string]$ClassDef = 'NoClass',
    [string]$ClassPath = '/data/absent.jar',
    [string]$Logs = '*:i',
    [switch]$Watch,
    [int]$Sure = 60,
    [string[]]$ExtraOpts = @()
)

$root = Split-Path $PSScriptRoot
$env:PATH = "$root\tools\mingw32\bin;$root\output\run;$env:PATH"
$env:COMPAT_ROOT = "$root\image"
$env:ANDROID_ROOT = '/system'
$env:ANDROID_DATA = '/data'
$env:ANDROID_LOG_TAGS = $Logs
if (-not $env:BOOTCLASSPATH) {
    $env:BOOTCLASSPATH = '/system/framework/core.jar'
}
[void](New-Item -ItemType Directory -Force "$root\image\data\dalvik-cache", "$root\image\data\local\tmp", "$root\output\logs")

$exe = "$root\output\run\dalvikvm.exe"
$arg = @('-Xrs', '-Xint:fast') + $ExtraOpts + @('-cp', $ClassPath, $ClassDef)
if ($Watch) {
    & gdb -q -batch -ex 'set print thread-events off' -ex run -ex 'bt 25' --args $exe @arg 2>&1 | ForEach-Object { "$_" }
    "exit: $LASTEXITCODE"
    return
}

$waveOut = "$root\output\logs\waveOut.txt"
$err = "$root\output\logs\err.txt"
$process = Start-Process -FilePath $exe -ArgumentList $arg -PassThru -NoNewWindow -RedirectStandardOutput $waveOut -RedirectStandardError $err
$winHandle = $process.Handle
$done = $process.WaitForExit($Sure * 1000)
if (-not $done) {
    Get-Process dexopt -ErrorAction SilentlyContinue | Where-Object { $_.Path -like "$root\*" } | Stop-Process -Force -Confirm:$false
    Stop-Process -Id $process.Id -Force -Confirm:$false
}
'--- error stream'
Get-Content $err
'--- output stream'
Get-Content $waveOut
if ($done) { "exit: $($process.ExitCode)" } else { "timeout: $Sure s" }
