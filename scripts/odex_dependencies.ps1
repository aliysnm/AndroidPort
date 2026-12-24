param([string]$Folder = "$(Split-Path $PSScriptRoot)\image\system\framework")

foreach ($file_ops in Get-ChildItem $Folder -Filter *.odex) {
    $rawBytes = [IO.File]::ReadAllBytes($file_ops.FullName)
    if ($rawBytes.Length -lt 40) { continue }
    $loc = [BitConverter]::ToInt32($rawBytes, 16)
    $itemCount = [BitConverter]::ToInt32($rawBytes, $loc + 12)
    $p = $loc + 16
    $names = for ($i = 0; $i -lt $itemCount; $i++) {
        $span = [BitConverter]::ToInt32($rawBytes, $p)
        $itemName = [Text.Encoding]::ASCII.GetString($rawBytes, $p + 4, $span - 1)
        $p += 4 + $span + 20
        ($itemName -split '/')[-1] -replace '@classes\.dex$', '' -replace '^.*@', '' -replace '\.odex$', ''
    }
    [pscustomobject]@{ SourceFile = $file_ops.BaseName; ItemCount = $itemCount; Dependencies = $names -join ':' }
}
