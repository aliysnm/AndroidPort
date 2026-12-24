$root = Split-Path $PSScriptRoot
$srcRef = "$root\src\frameworks-base\data\sounds"
$targetRoot = "$root\image"
$copiedCount = 0
$curItem = 0
$missing = @()

foreach ($line in Get-Content "$srcRef\AllAudio.mk") {
    if ($line -notmatch '\$\(LOCAL_PATH\)/(?<srcRef>[^:\s]+):(?<dest>system/\S+)') { continue }
    $k = Join-Path $srcRef $Matches.srcRef.Replace('/', '\')
    $h = Join-Path $targetRoot $Matches.dest.Replace('/', '\')
    if (-not (Test-Path -LiteralPath $k)) { $missing += $Matches.srcRef; continue }
    if (Test-Path -LiteralPath $h) { $curItem++; continue }
    [void](New-Item -ItemType Directory -Force (Split-Path $h))
    Copy-Item -LiteralPath $k -Destination $h
    $copiedCount++
}

[pscustomobject]@{
    Copied = $copiedCount
    AlreadyExists = $curItem
    Missing = $missing.Count
    MissingNames = $missing -join ', '
    TotalCount = @(Get-ChildItem "$targetRoot\system\media\audio" -Recurse -File).Count
}
