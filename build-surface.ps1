$root = $PSScriptRoot
$env:PATH = "$root\tools\mingw32\bin;$env:PATH"
$buildOut = "$root\output\surface"
$run = "$root\output\run"
[void](New-Item -ItemType Directory -Force -Path $buildOut, $run)

$k = $root.Replace('\', '/')
$src = "$k/src"

$flagSet = @('-m32', '-w', '-O2', '-std=gnu++98', '-fpermissive', '-fno-delete-null-pointer-checks', '-fno-strict-aliasing', '-fwrapv', '-mincoming-stack-boundary=2', '-D_GNU_SOURCE', '-DHAVE_OFF64_T', '-DHAVE_PTHREADS', '-DHAVE_LITTLE_ENDIAN', '-DHAVE_ANDROID_OS', '-DNDEBUG', '-DANDROID_SMP=1', '-D__STDC_LIMIT_MACROS',
    "-I$k/compat/include", "-I$k/compat/extra", "-I$k/surface", "-I$src/system-core/include", "-I$src/frameworks-native/include", "-I$src/libhardware/include", "-I$src/frameworks-native/opengl/include", '-include', "$k/compat/extra/android.h")

gcc -m32 -w -O2 -std=gnu99 -c "$k/surface/window_thread.c" -o "$buildOut\window_thread.o"
if ($LASTEXITCODE -ne 0) { throw 'failed to compile window_thread.c' }
gcc -m32 -w -O2 -std=gnu99 -c "$k/surface/gpu.c" -o "$buildOut\gpu.o"
if ($LASTEXITCODE -ne 0) { throw 'gpu.c could not be compiled' }
gcc -m32 -w -O2 -std=gnu99 -c "$k/surface/boot_logo.c" -o "$buildOut\boot_logo.o"
if ($LASTEXITCODE -ne 0) { throw 'failed to compile boot_logo.c' }
gcc -m32 -w -O2 -std=gnu99 "-I$src/zlib/src" -c "$k/surface/boot_animation.c" -o "$buildOut\boot_animation.o"
if ($LASTEXITCODE -ne 0) { throw 'failed to compile boot_animation.c' }
$zlib = foreach ($unit in 'adler32', 'crc32', 'inflate', 'inftrees', 'inffast', 'zutil') {
    gcc -m32 -w -O2 -std=gnu99 -c "$src/zlib/src/$unit.c" -o "$buildOut\z_$unit.o"
    if ($LASTEXITCODE -ne 0) { throw "failed to compile $unit.c" }
    "$buildOut\z_$unit.o"
}
python -I "$root\scripts\extract_boot_logo.py"
if ($LASTEXITCODE -ne 0) { throw 'failed to extract the boot logo' }
gcc -m32 -w -O2 -std=gnu99 -c "$k/surface/setup.c" -o "$buildOut\setup.o"
if ($LASTEXITCODE -ne 0) { throw 'failed to compile setup.c' }
g++ @flagSet -c "$k/surface/surfaced.cpp" -o "$buildOut\surfaced.raw.o"
if ($LASTEXITCODE -ne 0) { throw 'failed to compile surfaced.cpp' }
objcopy "--redefine-syms=$k/compat/redirect.txt" "$buildOut\surfaced.raw.o" "$buildOut\surfaced.o"
python -I "$root\scripts\make_icon.py" "$root\image\system\framework\framework-res.apk" "$buildOut\android.ico"
if ($LASTEXITCODE -ne 0) { throw 'failed to generate icon' }
windres -F pe-i386 -I "$buildOut" "$root\surface\surfaced.rc" -O coff -o "$buildOut\surfaced.res.o"
if ($LASTEXITCODE -ne 0) { throw 'failed to compile resource' }
g++ -m32 -o "$buildOut\surfaced.exe" "$buildOut\surfaced.o" "$buildOut\window_thread.o" "$buildOut\setup.o" "$buildOut\gpu.o" "$buildOut\boot_logo.o" "$buildOut\boot_animation.o" "$buildOut\surfaced.res.o" $zlib "-L$root\output\gui" "-L$root\output\binder" "-L$root\output\dalvik" -lgui -lbinder -lcompat -lpthread -lgdi32 -luser32 -ld3d9 -lshell32 -lwindowscodecs -lole32 -luuid -static-libgcc -static-libstdc++
$retVal = ($LASTEXITCODE -eq 0) -and (Test-Path "$buildOut\surfaced.exe")
if ($retVal) { Copy-Item "$buildOut\surfaced.exe" $run -Force -ErrorAction Stop }
[pscustomobject]@{ Surfaced = $retVal }
