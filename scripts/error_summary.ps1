param([string]$Record, [int]$PerFile = 3)

$file_ops = $null
$counter = @{}
foreach ($line in Get-Content -LiteralPath $Record) {
    if ($line -match '^FAILED: (?:\[code=\d+\] )?(\S+)') {
        $file_ops = $matches[1]
        continue
    }
    if ($file_ops -and $line -match '([^\\/]+):(\d+):\d+: (?:fatal error|error): (.*)') {
        $counter[$file_ops] = 1 + $counter[$file_ops]
        if ($counter[$file_ops] -le $PerFile) {
            "$file_ops <- $($matches[1]):$($matches[2]): $($matches[3])"
        }
    }
}
