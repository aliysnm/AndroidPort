$root = $PSScriptRoot
$env:PATH = "$root\tools\mingw32\bin;$env:PATH"
$buildOut = "$root\output\services"
$run = "$root\output\run"
[void](New-Item -ItemType Directory -Force -Path $buildOut, $run)

$k = $root.Replace('\', '/')
$src = "$k/src"

python -I "$root\scripts\service_table.py" "$root\output\dexdump.exe" "$root\image\system\framework\services.odex" "$buildOut\table.h"
if ($LASTEXITCODE -ne 0) { throw 'failed to generate service table' }

$flagSet = @('-m32', '-w', '-O2', '-std=gnu++98', '-fpermissive', '-fno-delete-null-pointer-checks', '-fno-strict-aliasing', '-fwrapv', '-mincoming-stack-boundary=2', '-D_GNU_SOURCE', '-DHAVE_OFF64_T', '-DHAVE_PTHREADS', '-DHAVE_LITTLE_ENDIAN', '-DHAVE_ANDROID_OS', '-DNDEBUG', '-DANDROID_SMP=1', '-D__STDC_LIMIT_MACROS',
    "-I$k/compat/include", "-I$k/compat/extra", "-I$k/output/services", "-I$src/system-core/include", "-I$src/frameworks-native/include", "-I$src/libhardware/include", "-I$src/frameworks-native/opengl/include",
    "-I$src/libnativehelper/include", "-I$src/libnativehelper/include/nativehelper", '-include', "$k/compat/extra/android.h")

function Add-EmptyLibrary($itemName, $dex, $classes) {
    $d = "$buildOut\$itemName"
    [void](New-Item -ItemType Directory -Force -Path $d)
    python -I "$root\scripts\service_table.py" "$root\output\dexdump.exe" "$root\image\system\$dex" "$d\table.h" @classes
    if ($LASTEXITCODE -ne 0) { throw "failed to generate $itemName table" }
    g++ "-I$d" @flagSet -c "$k/android/stub_library.cpp" -o "$d\empty.o"
    if ($LASTEXITCODE -ne 0) { throw "failed to compile $itemName" }
    g++ -m32 -shared -o "$d\lib$itemName.dll" "$d\empty.o" "-L$root\output\dalvik" -lnativehelper -lcompat -lpthread
    if ($LASTEXITCODE -ne 0) { throw "failed to link lib$itemName.dll" }
    Copy-Item "$d\lib$itemName.dll" $run -Force -ErrorAction Stop
    Copy-Item "$d\lib$itemName.dll" "$root\image\system\lib" -Force -ErrorAction Stop
}

Add-EmptyLibrary 'drmframework_jni' 'framework\framework.odex' @('android/drm/DrmManagerClient')
Add-EmptyLibrary 'rs_jni' 'framework\framework.odex' @('android/renderscript/RenderScript')

$fb = "$src/frameworks-base"
$inputFlags = $flagSet + @('-msse2', '-mfpmath=sse', '-DANDROID', '-DSK_BUILD_FOR_ANDROID', '-DSK_BUILD_FOR_ANDROID_FRAMEWORK', '-DSK_RELEASE', '-D__BYTE_ORDER=1234', '-D__BIG_ENDIAN=4321', '-DU_STATIC_IMPLEMENTATION', '-DUCHAR_TYPE=uint16_t', '-D_POSIX_THREAD_SAFE_FUNCTIONS', '-include', "$k/output/skia/SkUserConfig.h",
    "-I$fb/include", "-I$fb/native/include", "-I$fb/services", "-I$fb/services/input", "-I$fb/services/jni", "-I$fb/core/jni", "-I$fb/core/jni/android/graphics", "-I$src/skia/include", "-I$src/icu4c/common")
foreach ($d in 'include/core', 'include/config', 'include/effects', 'include/images', 'include/lazy', 'include/utils') { $inputFlags += "-I$src/skia/$d" }

$units = @("$k/android/services.cpp", "$k/android/input.cpp", "$k/android/no_power.cpp")
$units += 'InputApplication', 'InputDispatcher', 'InputListener', 'InputManager', 'InputReader', 'InputWindow', 'PointerController', 'SpriteController' | ForEach-Object { "$fb/services/input/$_.cpp" }
$units += 'com_android_server_power_PowerManagerService', 'com_android_server_input_InputManagerService', 'com_android_server_input_InputApplicationHandle', 'com_android_server_input_InputWindowHandle' | ForEach-Object { "$fb/services/jni/$_.cpp" }

$objs = @()
foreach ($srcRef in $units) {
    $itemName = [IO.Path]::GetFileNameWithoutExtension($srcRef)
    $obj = "$buildOut\$itemName.o"
    if (-not (Test-Path $obj) -or (Get-Item $obj).LastWriteTime -lt (Get-Item $srcRef).LastWriteTime -or $srcRef -like "*/android/*") {
        g++ @inputFlags -c $srcRef -o "$buildOut\$itemName.raw.o"
        if ($LASTEXITCODE -ne 0) { throw "failed to compile $itemName" }
        objcopy "--redefine-syms=$k/compat/redirect.txt" "$buildOut\$itemName.raw.o" $obj
    }
    $objs += $obj
}
gcc -m32 -w -O2 -std=gnu99 -c "$k/android/windows_bridge.c" -o "$buildOut\windows_bridge.o"
if ($LASTEXITCODE -ne 0) { throw 'failed to compile windows_bridge.c' }
$objs += "$buildOut\windows_bridge.o"
g++ @inputFlags -c "$k/android/defcontainer_jni.cpp" -o "$buildOut\defcontainer_jni.raw.o"
if ($LASTEXITCODE -ne 0) { throw 'failed to compile defcontainer_jni.cpp' }
objcopy "--redefine-syms=$k/compat/redirect.txt" "$buildOut\defcontainer_jni.raw.o" "$buildOut\defcontainer_jni.o"
g++ -m32 -shared -o "$buildOut\libdefcontainer_jni.dll" "$buildOut\defcontainer_jni.o" "-L$root\output\dalvik" -lnativehelper -lcompat -lpthread
if ($LASTEXITCODE -ne 0) { throw 'failed to link libdefcontainer_jni.dll' }
Copy-Item "$buildOut\libdefcontainer_jni.dll" $run -Force -ErrorAction Stop
Copy-Item "$buildOut\libdefcontainer_jni.dll" "$root\image\system\lib" -Force -ErrorAction Stop
g++ -m32 -shared -o "$buildOut\libandroid_servers.dll" $objs "-L$root\output\android" "-L$root\output\gui" "-L$root\output\skia" "-L$root\output\binder" "-L$root\output\dalvik" -landroid_runtime -lskia -lgui -lbinder -lnativehelper -lcompat -lpthread -lole32 -luuid
$retVal = Test-Path "$buildOut\libandroid_servers.dll"
if ($retVal -and $LASTEXITCODE -eq 0) { Copy-Item "$buildOut\libandroid_servers.dll" $run -Force -ErrorAction Stop
    Copy-Item "$buildOut\libandroid_servers.dll" "$root\image\system\lib" -Force -ErrorAction Stop }
python -I "$root\scripts\adapt_system.py" "$root\image\system"
if ($LASTEXITCODE -ne 0) { throw 'failed to adapt the system image' }
[pscustomobject]@{ Services = $retVal -and $LASTEXITCODE -eq 0 }
