param([int]$Window = 0)

$root = Split-Path $PSScriptRoot
$cal = "$root\output\run"
$dest = "$root\image\data\local\tmp\draw"
[void](New-Item -ItemType Directory -Force -Path $dest)
Add-Type -AssemblyName System.IO.Compression.FileSystem

function Copy-ApkEntry($apk, $entry, $itemName) {
    $file_path = "$dest\$itemName"
    if (Test-Path $file_path) { return }
    $zip = [IO.Compression.ZipFile]::OpenRead($apk)
    try {
        $record = $zip.GetEntry($entry)
        if (-not $record) { throw "not found: $entry" }
        [IO.Compression.ZipFileExtensions]::ExtractToFile($record, $file_path)
    } finally {
        $zip.Dispose()
    }
}

function Find-Apk($itemName) {
    (Get-ChildItem "$root\image\system\app", "$root\image\system\priv-app" -Filter "$itemName.apk" | Select-Object -First 1).FullName
}

Copy-ApkEntry "$root\image\system\framework\framework-res.apk" 'res/drawable-sw720dp-nodpi/default_wallpaper.jpg' 'wallpaper.jpg'
Copy-ApkEntry (Find-Apk 'Settings') 'res/mipmap-xhdpi/ic_launcher_settings.png' 'settings.png'
Copy-ApkEntry (Find-Apk 'Browser') 'res/mipmap-xhdpi/ic_launcher_browser.png' 'browser.png'
Copy-ApkEntry (Find-Apk 'Calculator') 'res/mipmap-xhdpi/ic_launcher_calculator.png' 'calculator.png'

$env:PATH = "$cal;$env:PATH"
$env:COMPAT_ROOT = "$root\image"
$env:ANDROID_ROOT = '/system'
if ($Window -gt 0) {
    & "$cal\skia_test.exe" $Window
} else {
    & "$cal\skia_test.exe"
}
"exit: $LASTEXITCODE"
