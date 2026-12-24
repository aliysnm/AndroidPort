param(
    [Parameter(Mandatory = $true)][string]$Jar,
    [Parameter(Mandatory = $true)][string]$ClassDef,
    [string]$Arguments = '',
    [int]$Sure = 60
)

$root = Split-Path $PSScriptRoot
$cal = "$root\output\run"
$env:PATH = "$cal;$env:PATH"
$env:COMPAT_ROOT = "$root\image"
$env:ANDROID_ROOT = '/system'
$env:ANDROID_DATA = '/data'
$env:LD_LIBRARY_PATH = '/system/lib'
$env:CLASSPATH = "/system/framework/$Jar.jar"
$env:BOOTCLASSPATH = (('core', 'conscrypt', 'okhttp', 'core-junit', 'bouncycastle', 'ext', 'framework', 'framework2', 'telephony-common', 'voip-common', 'mms-common', 'android.policy', 'services', 'apache-xml', 'webviewchromium') |
    ForEach-Object { "/system/framework/$_.jar" }) -join ':'

$waveOut = "$root\output\logs\run_command.waveOut.txt"
$err = "$root\output\logs\run_command.err.txt"
$process = Start-Process -FilePath "$cal\app_process.exe" -ArgumentList "-Xrs /system/bin $ClassDef $Arguments" -PassThru -NoNewWindow -RedirectStandardOutput $waveOut -RedirectStandardError $err
[void]$process.Handle
if (-not $process.WaitForExit($Sure * 1000)) {
    $process.Kill()
    'command: timed out, terminated'
}
Get-Content $waveOut, $err | Select-Object -Last 12
