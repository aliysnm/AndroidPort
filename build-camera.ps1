$root = $PSScriptRoot
$env:PATH = "$root\tools\mingw32\bin;$env:PATH"
$buildOut = "$root\output\camera"
$run = "$root\output\run"
[void](New-Item -ItemType Directory -Force -Path $buildOut, $run)

g++ -m32 -O2 -msse2 -O3 -std=gnu++11 -mincoming-stack-boundary=2 -D_WIN32_WINNT=0x0601 -shared -o "$buildOut\libwebcam.dll" "$root\camera\webcam.cpp" "$root\camera\recorder.cpp" "$root\camera\video.cpp" -lmfplat -lmf -lmfreadwrite -lmfuuid -lwinmm -lpropsys -lole32 -luuid "-Wl,--out-implib,$buildOut\libwebcam.dll.a"
if ($LASTEXITCODE -ne 0) { throw 'failed to link libwebcam.dll' }

g++ -m32 -O2 -mincoming-stack-boundary=2 -shared -o "$buildOut\libexif_jni.dll" "$root\camera\exif_jni.cpp" "-I$root\src\libnativehelper\include\nativehelper"
if ($LASTEXITCODE -ne 0) { throw 'failed to link libexif_jni.dll' }

Copy-Item "$buildOut\libexif_jni.dll" $run -Force -ErrorAction Stop
Copy-Item "$buildOut\libexif_jni.dll" "$root\image\system\lib" -Force -ErrorAction Stop
Copy-Item "$buildOut\libwebcam.dll" $run -Force -ErrorAction Stop
Copy-Item "$buildOut\libwebcam.dll" "$root\image\system\lib" -Force -ErrorAction Stop
python -I "$root\scripts\adapt_camera.py" "$root\image\system" "$root\downloads\stock-apps"
if ($LASTEXITCODE -ne 0) { throw 'camera app could not be adapted' }
[pscustomobject]@{ Camera = $true }
