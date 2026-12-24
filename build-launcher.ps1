$root = $PSScriptRoot
$env:PATH = "$root\tools\mingw32\bin;$env:PATH"
$buildOut = "$root\output\launcher"
[void](New-Item -ItemType Directory -Force -Path $buildOut)

python -I "$root\scripts\make_icon.py" "$root\image\system\framework\framework-res.apk" "$buildOut\android.ico"
if ($LASTEXITCODE -ne 0) { throw 'failed to generate icon' }
windres -F pe-i386 -I "$buildOut" "$root\launcher\android.rc" -O coff -o "$buildOut\android.res.o"
if ($LASTEXITCODE -ne 0) { throw 'failed to compile resource' }
gcc -m32 -O2 -Wall -Wno-format-truncation -mwindows -static "$root\launcher\android_exe.c" "$buildOut\android.res.o" -o "$root\Android.exe" -ladvapi32 -luser32 -lshell32
if ($LASTEXITCODE -ne 0) { throw 'failed to build Android.exe' }
[pscustomobject]@{ AndroidExe = Test-Path "$root\Android.exe" }
