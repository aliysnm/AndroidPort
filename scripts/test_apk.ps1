param([string]$Apk = 'output\apk\test.apk')

$root = Split-Path $PSScriptRoot
$logs = "$root\output\logs"
$env:SURFACE_FRAME = "$root\output\screen\endPos-frame.bmp"
$env:ANDROID_LOG_TAGS = '*:i'
$env:SURFACE_HIDDEN = '1'
$startMark = Get-Date
$process = Start-Process -FilePath "$root\Android.exe" -PassThru
[void]$process.Handle
while (((Get-Date) - $startMark).TotalSeconds -lt 300 -and -not $process.HasExited) {
    Start-Sleep -Seconds 2
    $file_ops = Get-Item "$logs\sysproc.err.txt" -ErrorAction SilentlyContinue
    if ($file_ops -and $file_ops.LastWriteTime -gt $startMark -and (Select-String -Path $file_ops.FullName -Pattern 'Displayed com\.android\.launcher' -Quiet)) { break }
}
Start-Sleep -Seconds 15
$once = @(Get-ChildItem "$root\image\data\app" -Filter *.apk | ForEach-Object Name)
"before: $($once -join ', ')"
$ctor = Start-Process -FilePath "$root\Android.exe" -ArgumentList ('"' + "$root\$Apk" + '"') -PassThru
[void]$ctor.WaitForExit(15000)
$limitInfo = (Get-Date).AddSeconds(150)
while ((Get-Date) -lt $limitInfo -and -not (Select-String -Path "$logs\sysproc.err.txt" -Pattern 'PACKAGE_(ADDED|REPLACED)|Force stopping (pkg=)?org\.androidport' -Quiet)) { Start-Sleep -Seconds 3 }
Start-Sleep -Seconds 20
"after: $(@(Get-ChildItem "$root\image\data\app" -Filter *.apk | ForEach-Object Name) -join ', ')"
Select-String -Path "$logs\sysproc.err.txt" -Pattern 'org\.androidport' | Select-Object -Last 4 | ForEach-Object { $_.Line.Substring(0, [Math]::Min(170, $_.Line.Length)) }
"FATAL: $(@(Select-String -Path "$logs\sysproc.err.txt", "$logs\zygote.err.txt" -Pattern 'FATAL EXCEPTION').Count)"
if (-not $process.HasExited) { $process.Kill() }
