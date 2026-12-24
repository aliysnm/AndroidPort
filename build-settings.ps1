$root = $PSScriptRoot
$env:PATH = "$root\tools\mingw32\bin;$env:PATH"
$buildOut = "$root\output\settings"
$run = "$root\output\run"
[void](New-Item -ItemType Directory -Force -Path $buildOut, $run)

python -I "$root\scripts\make_icon.py" "$root\image\system\framework\framework-res.apk" "$buildOut\android.ico"
if ($LASTEXITCODE -ne 0) { throw 'failed to generate icon' }
windres -F pe-i386 -I "$buildOut" -I "$root\settings" "$root\settings\settings.rc" -O coff -o "$buildOut\settings.res.o"
if ($LASTEXITCODE -ne 0) { throw 'failed to compile resource' }
gcc -m32 -O2 -Wall -Wno-format-truncation -Wno-unused-function -municode -mwindows -static "$root\settings\settings.c" "$buildOut\settings.res.o" -o "$buildOut\settings.exe" -lbcrypt -lcrypt32 -lgdi32 -luser32
if ($LASTEXITCODE -ne 0) { throw 'failed to build settings.exe' }
Copy-Item "$buildOut\settings.exe" $run -Force -ErrorAction Stop
[pscustomobject]@{ Settings = Test-Path "$run\settings.exe" }
