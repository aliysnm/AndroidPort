param(
    [string]$ClassDef = 'Bridge',
    [string]$ClassPath = '/data/local/tmp/bridge.jar',
    [string]$LogTag = '*:w',
    [int]$Sure = 90,
    [switch]$Watch,
    [string]$Breakpoint,
    [int]$LineCount = 40
)

$root = Split-Path $PSScriptRoot
$cal = "$root\output\run"
$logs = "$root\output\logs"
[void](New-Item -ItemType Directory -Force -Path $logs, "$root\image\data\dalvik-cache")
$env:PATH = "$cal;$env:PATH"
$env:COMPAT_ROOT = "$root\image"
$env:ANDROID_LOG_TAGS = $LogTag
$env:ANDROID_ROOT = '/system'
$env:ANDROID_DATA = '/data'
$env:LD_LIBRARY_PATH = '/system/lib'
$env:CLASSPATH = $ClassPath
$env:BOOTCLASSPATH = (('core', 'conscrypt', 'okhttp', 'core-junit', 'bouncycastle', 'ext', 'framework', 'framework2', 'telephony-common', 'voip-common', 'mms-common', 'android.policy', 'services', 'apache-xml', 'webviewchromium') |
    ForEach-Object { "/system/framework/$_.jar" }) -join ':'

$processes = [Collections.Generic.List[object]]::new()

function Start-Component($itemName, $file_ops, $argStr) {
    $p = @{
        FilePath = $file_ops
        PassThru = $true
        NoNewWindow = $true
        RedirectStandardOutput = "$logs\$itemName.waveOut.txt"
        RedirectStandardError = "$logs\$itemName.err.txt"
    }
    if ($argStr) { $p.ArgumentList = $argStr }
    $process = Start-Process @p
    [void]$process.Handle
    $processes.Add($process)
    $process
}

try {
    [void](Start-Component 'binderd' "$cal\binderd.exe")
    for ($i = 0; $i -lt 100 -and -not ([IO.Directory]::GetFiles('\\.\pipe\') -match 'compat-binder'); $i++) { Start-Sleep -Milliseconds 50 }
    [void](Start-Component 'servicemanager' "$cal\servicemanager.exe")
    [void](Start-Component 'server' "$cal\binder_test.exe" 'server')
    Start-Sleep -Milliseconds 1500
    $argStr = '-Xrs', '-Xint:fast', '/system/bin', $ClassDef
    if ($Watch) {
        & "$root\tools\mingw32\bin\gdb.exe" -q -batch -ex 'set print thread-events off' -ex 'set breakpoint pending on' -ex "break $(if ($Breakpoint) { $Breakpoint } else { 'abort' })" -ex run -ex bt -ex 'info symbol $pc' --args "$cal\app_process.exe" @argStr 2>&1 | ForEach-Object { "$_" } | Select-Object -Last $LineCount
    } else {
        $app = Start-Component 'app' "$cal\app_process.exe" $argStr
        if (-not $app.WaitForExit($Sure * 1000)) { 'app: timeout' } else { "app exit: $($app.ExitCode)" }
        '--- output stream'
        Get-Content "$logs\app.waveOut.txt" | Select-Object -Last 30
        '--- error stream'
        Get-Content "$logs\app.err.txt" | Select-Object -Last $LineCount
    }
} finally {
    foreach ($s in $processes) {
        if (-not $s.HasExited) { $s.Kill() }
    }
}
