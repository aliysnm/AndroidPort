$root = $PSScriptRoot
$env:PATH = "$root\tools\mingw32\bin;$env:PATH"
$buildOut = "$root\output\audio"
$run = "$root\output\run"
[void](New-Item -ItemType Directory -Force -Path $buildOut)

$k = $root.Replace('\', '/')
$src = "$k/src"
$tremolo = "$root\src\tremolo\Tremolo"

$plainFlags = @('-m32', '-w', '-O2', '-msse2', '-mfpmath=sse', '-mincoming-stack-boundary=2', '-D_WIN32_WINNT=0x0601', "-I$k/audio", "-I$k/audio/extra", "-I$src/tremolo/Tremolo")
$android = @('-m32', '-w', '-O2', '-std=gnu++98', '-fpermissive', '-fno-delete-null-pointer-checks', '-fno-strict-aliasing', '-fwrapv', '-msse2', '-mfpmath=sse', '-mincoming-stack-boundary=2', '-D_GNU_SOURCE', '-D_USE_MATH_DEFINES', '-DHAVE_OFF64_T', '-DHAVE_PTHREADS', '-DHAVE_LITTLE_ENDIAN', '-DHAVE_ANDROID_OS', '-DNDEBUG',
    "-I$k/compat/include", "-I$k/compat/extra", "-I$k/audio", "-I$src/system-core/include", "-I$src/libnativehelper/include", "-I$src/libnativehelper/include/nativehelper", '-include', "$k/compat/extra/android.h")

$objs = @()
foreach ($f in 'bitwise', 'codebook', 'dsp', 'floor0', 'floor1', 'floor_lookup', 'framing', 'mapping0', 'mdct', 'misc', 'res012', 'treminfo', 'vorbisfile') {
    gcc @plainFlags -std=gnu99 -DONLY_C -c "$tremolo\$f.c" -o "$buildOut\tremolo_$f.o"
    if ($LASTEXITCODE -ne 0) { throw "failed to compile tremolo $f" }
    $objs += "$buildOut\tremolo_$f.o"
}
gcc @plainFlags -std=gnu99 -c "$k/audio/tags.c" -o "$buildOut\tags.o"
if ($LASTEXITCODE -ne 0) { throw 'tags.c could not be compiled' }
gcc @plainFlags -std=gnu99 -c "$k/audio/engine.c" -o "$buildOut\engine.o"
if ($LASTEXITCODE -ne 0) { throw 'failed to compile engine.c' }
g++ @plainFlags -std=gnu++11 -DONLY_C -c "$k/audio/decode.cpp" -o "$buildOut\decode.o"
if ($LASTEXITCODE -ne 0) { throw 'failed to compile decode.cpp' }
g++ @android -c "$k/audio/audio_jni.cpp" -o "$buildOut\audio_jni.raw.o"
if ($LASTEXITCODE -ne 0) { throw 'failed to compile audio_jni.cpp' }
objcopy "--redefine-syms=$k/compat/redirect.txt" "$buildOut\audio_jni.raw.o" "$buildOut\audio_jni.o"
$objs += "$buildOut\engine.o", "$buildOut\decode.o", "$buildOut\tags.o", "$buildOut\audio_jni.o"

$library = "-L$root\output\dalvik"
g++ -m32 -shared -o "$buildOut\libcompataudio.dll" $objs $library "-L$root\output\camera" -lwebcam -lnativehelper -lcompat -lpthread -lwinmm -lmfplat -lmfreadwrite -lmfuuid -lshlwapi -lole32 -luuid '-Wl,--export-all-symbols' "-Wl,--out-implib,$buildOut\libcompataudio.dll.a"
if ($LASTEXITCODE -ne 0) { throw 'failed to link libcompataudio.dll' }

function Add-AudioLib($itemName, $record, $extra) {
    g++ @android "-DREGISTER_FN=$record" @extra -c "$k/audio/library.cpp" -o "$buildOut\$itemName.raw.o"
    if ($LASTEXITCODE -ne 0) { throw "failed to compile $itemName" }
    objcopy "--redefine-syms=$k/compat/redirect.txt" "$buildOut\$itemName.raw.o" "$buildOut\$itemName.o"
    g++ -m32 -shared -o "$buildOut\lib$itemName.dll" "$buildOut\$itemName.o" "-L$buildOut" $library -lcompataudio -lnativehelper -lcompat -lpthread
    if ($LASTEXITCODE -ne 0) { throw "failed to link lib$itemName.dll" }
    Copy-Item "$buildOut\lib$itemName.dll" $run -Force -ErrorAction Stop
    Copy-Item "$buildOut\lib$itemName.dll" "$root\image\system\lib" -Force -ErrorAction Stop
}

Add-AudioLib 'media_jni' 'compat_media_register' @()
Add-AudioLib 'soundpool' 'compat_pool_register' @()
Copy-Item "$buildOut\libcompataudio.dll" $run -Force -ErrorAction Stop
Copy-Item "$buildOut\libcompataudio.dll" "$root\image\system\lib" -Force -ErrorAction Stop
[pscustomobject]@{ AudioTest = $true }
