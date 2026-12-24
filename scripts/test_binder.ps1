param([int]$Sure = 40, [string]$LogTag = '*:w')

$root = Split-Path $PSScriptRoot
$cal = "$root\output\run"
$logs = "$root\output\logs"
[void](New-Item -ItemType Directory -Force -Path $logs)
$env:PATH = "$cal;$env:PATH"
$env:COMPAT_ROOT = "$root\image"
$env:ANDROID_LOG_TAGS = $LogTag

$processes = [Collections.Generic.List[object]]::new()

function Start-Component($itemName, $file_ops, $argStr) {
    $p = @{
        FilePath = "$cal\$file_ops"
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

function Show-Component($itemName) {
    "--- $itemName"
    Get-Content "$logs\$itemName.waveOut.txt", "$logs\$itemName.err.txt" -ErrorAction SilentlyContinue | Select-Object -Last 15
}

try {
    [void](Start-Component 'binderd' 'binderd.exe')
    for ($i = 0; $i -lt 100 -and -not ([IO.Directory]::GetFiles('\\.\pipe\') -match 'compat-binder'); $i++) { Start-Sleep -Milliseconds 50 }
    $manager = Start-Component 'servicemanager' 'servicemanager.exe'
    Start-Sleep -Milliseconds 500
    $server = Start-Component 'server' 'binder_test.exe' 'server'
    for ($i = 0; $i -lt 50; $i++) {
        $checkProc = Start-Component 'checkProc' 'service.exe' 'check','compat.test'
        [void]$checkProc.WaitForExit($Sure * 1000)
        if ((Get-Content "$logs\checkProc.waveOut.txt" -Raw) -notmatch 'not found') { break }
        Start-Sleep -Milliseconds 200
    }
    $itemList = Start-Component 'service' 'service.exe' 'list'
    if (-not $itemList.WaitForExit($Sure * 1000)) { 'service list: timeout' } else { "service list exit: $($itemList.ExitCode)" }
    Show-Component 'service'
    $client = Start-Component 'client' 'binder_test.exe' 'client'
    if (-not $client.WaitForExit($Sure * 1000)) { 'client: timeout' } else { "client exit: $($client.ExitCode)" }
    Show-Component 'client'
    Show-Component 'server'
    Show-Component 'servicemanager'
    "servicemanager running: $(-not $manager.HasExited)"
    Show-Component 'binderd'
} finally {
    foreach ($s in $processes) {
        if (-not $s.HasExited) { $s.Kill() }
    }
}
