param([int]$Sure = 400)

$root = Split-Path $PSScriptRoot
$logs = "$root\output\logs"
$frame = "$root\output\screen\endPos-frame.bmp"
$env:SURFACE_FRAME = $frame
$env:ANDROID_LOG_TAGS = '*:i'
$env:SURFACE_HIDDEN = '0'
$names = 'Android', 'app_process', 'surfaced', 'binderd', 'zygote', 'installd', 'servicemanager', 'dexopt'

function Get-RemainingProcs {
    @(Get-Process $names -ErrorAction SilentlyContinue)
}

"remaining processes before start: $((Get-RemainingProcs).Count)"
$startMark = Get-Date
$process = Start-Process -FilePath "$root\Android.exe" -PassThru
[void]$process.Handle
$opened = $false
while (((Get-Date) - $startMark).TotalSeconds -lt $Sure -and -not $process.HasExited) {
    Start-Sleep -Seconds 2
    $file_ops = Get-Item "$logs\sysproc.err.txt" -ErrorAction SilentlyContinue
    if ($file_ops -and $file_ops.LastWriteTime -gt $startMark -and (Select-String -Path $file_ops.FullName -Pattern 'Displayed com\.android\.launcher' -Quiet)) {
        $opened = $true
        break
    }
}
"home screen: $opened, duration $([int]((Get-Date) - $startMark).TotalSeconds) s"
Start-Sleep -Seconds 20

Add-Type -Namespace Ap -Name Window -MemberDefinition '
[DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern System.IntPtr FindWindowW(string clsRef, string title);
[DllImport("user32.dll")] public static extern bool IsWindowVisible(System.IntPtr h);
[DllImport("user32.dll")] public static extern bool PostMessageW(System.IntPtr h, uint m, System.IntPtr w, System.IntPtr l);
[DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern int GetWindowTextW(System.IntPtr h, System.Text.StringBuilder m, int n);
'
$h = [Ap.Window]::FindWindowW('CompatSurface', [NullString]::Value)
$title = New-Object System.Text.StringBuilder 200
[void][Ap.Window]::GetWindowTextW($h, $title, 200)
"window: $($h -ne [IntPtr]::Zero), visible: $([Ap.Window]::IsWindowVisible($h)), title: $title"

$second = Start-Process -FilePath "$root\Android.exe" -PassThru
[void]$second.Handle
"second launch exited immediately: $($second.WaitForExit(15000)), exit: $(if ($second.HasExited) { $second.ExitCode })"
"running processes: $((Get-RemainingProcs).Count)"
"FATAL: $(@(Select-String -Path "$logs\sysproc.err.txt", "$logs\zygote.err.txt" -Pattern 'FATAL EXCEPTION').Count)"

[void][Ap.Window]::PostMessageW($h, 0x10, [IntPtr]::Zero, [IntPtr]::Zero)
$exited = $process.WaitForExit(30000)
"Android.exe exited when window closed: $exited, exit: $(if ($exited) { $process.ExitCode })"
Start-Sleep -Seconds 5
$remaining = Get-RemainingProcs
"leftover processes: $($remaining.Count) $(($remaining | ForEach-Object { if ($_.ProcessName) { $_.ProcessName } else { $_.Name } } | Group-Object | ForEach-Object { "$($_.Name)x$($_.Count)" }) -join ' ')"
if (-not $process.HasExited) { $process.Kill() }
