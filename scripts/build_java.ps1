param(
    [string]$Source = 'test\Hello.java',
    [string]$Output = 'image\data\local\tmp\hello.jar'
)

$root = Split-Path $PSScriptRoot
$dx = "$root\output\dx"

if (-not (Test-Path "$dx\com\android\dx\command\Main.class")) {
    [void](New-Item -ItemType Directory -Force $dx)
    $itemList = "$dx\sources_list.txt"
    $files = Get-ChildItem "$root\src\dalvik\dx\src", "$root\src\libcore\dex\src\main\java" -Recurse -Filter *.java | ForEach-Object { '"' + $_.FullName.Replace('\', '/') + '"' }
    [IO.File]::WriteAllLines($itemList, [string[]]$files)
    & javac -nowarn --release 8 -encoding utf-8 -d $dx "@$itemList"
}

$stubs = "$root\output\stubs"
[void](New-Item -ItemType Directory -Force $stubs)
$stubsSources = Get-ChildItem "$root\test\stubs" -Recurse -Filter *.java | ForEach-Object FullName
& javac -nowarn --release 8 -encoding utf-8 -d $stubs $stubsSources

$clsRef = "$root\output\java-test"
[void](New-Item -ItemType Directory -Force $clsRef)
Get-ChildItem $clsRef -Recurse -Filter *.class | Remove-Item
& javac -nowarn --release 8 -encoding utf-8 -classpath $stubs -d $clsRef "$root\$Source"

foreach ($f in Get-ChildItem $clsRef -Recurse -Filter *.class) {
    $rawBytes = [IO.File]::ReadAllBytes($f.FullName)
    if ($rawBytes[7] -gt 50) {
        $rawBytes[6] = 0
        $rawBytes[7] = 50
        [IO.File]::WriteAllBytes($f.FullName, $rawBytes)
    }
}

$dest = "$root\$Output"
[void](New-Item -ItemType Directory -Force (Split-Path $dest))
& java -cp $dx com.android.dx.command.Main --dex "--output=$dest" $clsRef

[pscustomobject]@{
    Jar = Test-Path $dest
    FileSize = (Get-Item $dest -ErrorAction SilentlyContinue).Length
}
