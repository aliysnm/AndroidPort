param(
    [string[]]$Components = @('dexdump', 'dalvik', 'javacore', 'binder', 'skia','crypto', 'gui', 'camera', 'audio', 'gles', 'android', 'services', 'latinime', 'surface', 'daemons', 'adbd', 'settings', 'launcher')
)

$root = Split-Path $PSScriptRoot
$logs = "$root\output\logs"
[void](New-Item -ItemType Directory -Force -Path $logs)
$failed = @()

foreach ($p in $Components) {
    $startMark = Get-Date
    powershell.exe -NoProfile -ExecutionPolicy Bypass -File "$root\build-$p.ps1" *> "$logs\build-$p.log"
    $retVal = $LASTEXITCODE
    "$p result=$retVal duration=$([int]((Get-Date) - $startMark).TotalSeconds)s"
    if ($retVal -ne 0) {
        $failed += $p
        Select-String -Path "$logs\build-$p.log" -Pattern 'error:|undefined reference|^FAILED' | Select-Object -First 8 | ForEach-Object { $_.Line }
    }
}

if ($failed) {
    "failed: $($failed -join ', ')"
    exit 1
}
"all components built"
