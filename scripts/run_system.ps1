param(
    [string]$LogTag = '*:i',
    [int]$Sure = 40,
    [switch]$Watch,
    [switch]$Window,
    [string]$Breakpoint,
    [int]$LineCount = 60
)

$root = Split-Path $PSScriptRoot
$cal = "$root\output\run"
$logs = "$root\output\logs"
[void](New-Item -ItemType Directory -Force -Path $logs, "$root\image\data\dalvik-cache", "$root\image\data\system", "$root\image\data\data", "$root\image\data\app", "$root\image\data\misc", "$root\image\data\local\tmp")
$env:PATH = "$cal;$env:PATH"
$env:COMPAT_ROOT = "$root\image"
$env:ANDROID_LOG_TAGS = $LogTag
$env:ANDROID_ROOT = '/system'
$env:ANDROID_DATA = '/data'
$env:CLASSPATH = ''
$env:LD_LIBRARY_PATH = '/system/lib'
[void](New-Item -ItemType Directory -Force -Path "$root\image\dev")
if (-not (Test-Path "$root\image\dev\urandom")) { $b = New-Object byte[] 4096; (New-Object Security.Cryptography.RNGCryptoServiceProvider).GetBytes($b); [IO.File]::WriteAllBytes("$root\image\dev\urandom", $b) }
$env:SURFACE_HIDDEN = if ($Window) { '0' } else { '1' }
[void](New-Item -ItemType Directory -Force -Path "$root\output\screen")
$env:SURFACE_FRAME = "$root\output\screen\endPos-frame.bmp"
$env:EXTERNAL_STORAGE = '/storage/sdcard'
$env:ANDROID_STORAGE = '/storage'
$env:ANDROID_ASSETS = '/system/app'
$env:ASEC_MOUNTPOINT = '/mnt/asec'
$env:LOOP_MOUNTPOINT = '/mnt/obb'
[void](New-Item -ItemType Directory -Force -Path "$root\image\storage\sdcard", "$root\image\cache", "$root\image\proc", "$root\image\mnt\asec", "$root\image\mnt\obb")
$env:BOOTCLASSPATH = (('core', 'conscrypt', 'okhttp', 'core-junit', 'bouncycastle', 'ext', 'framework', 'framework2', 'telephony-common', 'voip-common', 'mms-common', 'android.policy', 'services', 'apache-xml', 'webviewchromium') |
    ForEach-Object { "/system/framework/$_.jar" }) -join ':'

python -I "$root\scripts\write_setting.py" "$root\image\data\data\com.android.providers.settings\databases\settings.db"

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
    if (Test-Path "$cal\installd.exe") { [void](Start-Component 'installd' "$cal\installd.exe") }
    if (Test-Path "$cal\zygote.exe") { [void](Start-Component 'zygote' "$cal\zygote.exe") }
    $surface = if (Test-Path "$cal\surfaced.exe") { Start-Component 'surfaced' "$cal\surfaced.exe" }
    Start-Sleep -Milliseconds 700
    $argStr = '-Xrs', '-Xint:fast', '/system/bin', 'com.android.server.SystemServer'
    if ($Watch) {
        & "$root\tools\mingw32\bin\gdb.exe" -q -batch -ex 'set print thread-events off' -ex 'set breakpoint pending on' -ex "break $(if ($Breakpoint) { $Breakpoint } else { 'abort' })" -ex run -ex bt -ex 'info symbol $pc' --args "$cal\app_process.exe" @argStr 2>&1 | ForEach-Object { "$_" } | Select-Object -Last $LineCount
    } else {
        $sysproc = Start-Component 'sysproc' "$cal\app_process.exe" $argStr
        $deadline = (Get-Date).AddSeconds($Sure)
        while (-not $sysproc.WaitForExit(500) -and (Get-Date) -lt $deadline -and -not ($Window -and $surface.HasExited)) { }
        if ($sysproc.HasExited) { "system exit: $($sysproc.ExitCode)" } else { "system: was running when stopped" }
        '--- output'
        Get-Content "$logs\sysproc.waveOut.txt" | Select-Object -Last 10
        '--- error'
        Get-Content "$logs\sysproc.err.txt" | Select-Object -Last $LineCount
    }
} finally {
    foreach ($s in $processes) {
        if (-not $s.HasExited) { $s.Kill() }
    }
}
