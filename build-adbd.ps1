$root = $PSScriptRoot
$env:PATH = "$root\tools\mingw32\bin;$env:PATH"
$buildOut = "$root\output\adb"
$run = "$root\output\run"
[void](New-Item -ItemType Directory -Force -Path $buildOut, $run)

gcc -m32 -O2 -Wall -Wno-format-truncation -static "$root\adb\adbd.c" -o "$buildOut\adbd.exe" -lws2_32 -lbcrypt -lcrypt32 -luser32
if ($LASTEXITCODE -ne 0) { throw 'failed to build adbd.exe' }
gcc -m32 -O2 -Wall -Wno-format-truncation -static "$root\adb\shell.c" -o "$buildOut\adbsh.exe" -ladvapi32
if ($LASTEXITCODE -ne 0) { throw 'failed to build adbsh.exe' }
Copy-Item "$buildOut\adbd.exe", "$buildOut\adbsh.exe" $run -Force -ErrorAction Stop
[pscustomobject]@{ Adbd = Test-Path "$run\adbd.exe"; Shell = Test-Path "$run\adbsh.exe" }
