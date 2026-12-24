$root = $PSScriptRoot
$env:PATH = "$root\tools\mingw32\bin;$env:PATH"
$buildOut = "$root\output\gui"
$run = "$root\output\run"
[void](New-Item -ItemType Directory -Force -Path $buildOut, $run)

$k = $root.Replace('\', '/')
$src = "$k/src"
$compat = "$k/compat/include"

function ConvertTo-Ninja([string]$file_path) {
    $file_path.Replace('\', '/').Replace(':', '$:')
}

$common = @('-m32', '-w', '-fno-delete-null-pointer-checks', '-fno-strict-aliasing', '-fwrapv', '-mincoming-stack-boundary=2', '-D_GNU_SOURCE', '-DHAVE_OFF64_T', '-DHAVE_PTHREADS', '-DHAVE_LITTLE_ENDIAN', '-DNDEBUG', '-DANDROID_SMP=1', '-DHAVE_ANDROID_OS', '-D__STDC_LIMIT_MACROS', "-I$compat", "-I$k/compat/extra",
    "-I$src/system-core/include", "-I$src/frameworks-native/include", "-I$src/frameworks-native/opengl/include", "-I$src/libhardware/include", "-I$src/safe-iop/include", '-include', "$k/compat/extra/android.h")
$cxxFlags = $common + @('-O2', '-std=gnu++98', '-fpermissive')
$cFlags = $common + @('-O2', '-std=gnu99', '-Wno-error=implicit-function-declaration')
$sqlite = @('-D_FILE_OFFSET_BITS=64', '-DSQLITE_DISABLE_DIRSYNC', '-DSQLITE_OS_UNIX=1', '-DSQLITE_OS_WIN=0', '-DSQLITE_THREADSAFE=2', '-DSQLITE_TEMP_STORE=3', '-DSQLITE_OMIT_LOAD_EXTENSION', '-DSQLITE_HAVE_ISNAN', '-DHAVE_USLEEP=1', '-DHAVE_UTIME', '-DHAVE_POSIX_FALLOCATE=1',
    '-DSQLITE_DEFAULT_JOURNAL_SIZE_LIMIT=1048576', '-DSQLITE_POWERSAFE_OVERWRITE=1', '-DSQLITE_DEFAULT_FILE_FORMAT=4', '-DSQLITE_DEFAULT_AUTOVACUUM=1', '-DSQLITE_ENABLE_MEMORY_MANAGEMENT=1', '-DSQLITE_ENABLE_FTS3', '-DSQLITE_ENABLE_FTS3_BACKWARDS', '-DSQLITE_ENABLE_FTS4', '-DSQLITE_OMIT_BUILTIN_TEST', '-DSQLITE_OMIT_COMPILEOPTION_DIAGS', '-DSQLITE_DEFAULT_FILE_PERMISSIONS=0600',
    "-I$src/sqlite/dist", "-I$src/sqlite/android", "-I$src/icu4c/common", "-I$src/icu4c/i18n", '-DU_STATIC_IMPLEMENTATION', '-DUCHAR_TYPE=uint16_t')

$n = [Collections.Generic.List[string]]::new()
$n.Add("cxxflags = $($cxxFlags -join ' ')")
$n.Add("cflags = $($cFlags -join ' ')")
$n.Add('rule cxx')
$n.Add('  command = g++ $cxxflags $extra -MMD -MF $out.d -c $in -o $out')
$n.Add('  depfile = $out.d')
$n.Add('  deps = gcc')
$n.Add('rule cc')
$n.Add('  command = gcc $cflags $extra -MMD -MF $out.d -c $in -o $out')
$n.Add('  depfile = $out.d')
$n.Add('  deps = gcc')
$n.Add('rule redirect')
$n.Add("  command = objcopy --redefine-syms=$k/compat/redirect.txt `$in `$out")
$n.Add('rule dll')
$n.Add('  command = g++ -m32 -shared -o $out @$out.rsp -L. -L../dalvik -L../binder $libs -Wl,--export-all-symbols -Wl,--out-implib,$implib')
$n.Add('  rspfile = $out.rsp')
$n.Add('  rspfile_content = $in')

function Add-Obj($itemName, $srcRef, $extra) {
    $ruleName = if ($srcRef -like '*.c') { 'cc' } else { 'cxx' }
    $script:n.Add("build $itemName.raw.o: $ruleName $(ConvertTo-Ninja $srcRef)")
    if ($extra) { $script:n.Add("  extra = $extra") }
    $script:n.Add("build $itemName.o: redirect $itemName.raw.o | $(ConvertTo-Ninja "$root\compat\redirect.txt")")
    "$itemName.o"
}

$gui = @()
foreach ($f in 'Fence', 'GraphicBuffer', 'GraphicBufferAllocator', 'GraphicBufferMapper', 'PixelFormat', 'Rect', 'Region', 'UiConfig') {
    $gui += Add-Obj "ui_$f" "$root\src\frameworks-native\libs\ui\$f.cpp"
}
foreach ($f in 'BitTube', 'BufferItemConsumer', 'BufferQueue', 'ConsumerBase', 'CpuConsumer', 'DisplayEventReceiver', 'GraphicBufferAlloc', 'GuiConfig', 'IConsumerListener', 'IDisplayEventConnection', 'IGraphicBufferAlloc', 'IGraphicBufferConsumer', 'IGraphicBufferProducer', 'ISensorEventConnection', 'ISensorServer', 'ISurfaceComposer', 'ISurfaceComposerClient', 'LayerState', 'Sensor', 'SensorEventQueue', 'SensorManager', 'Surface', 'SurfaceComposerClient', 'SurfaceControl') {
    $gui += Add-Obj "gui_$f" "$root\src\frameworks-native\libs\gui\$f.cpp"
}
foreach ($f in 'Input', 'InputDevice', 'InputTransport', 'Keyboard', 'KeyCharacterMap', 'KeyLayoutMap', 'VelocityControl', 'VelocityTracker', 'VirtualKeyMap') {
    $gui += Add-Obj "in_$f" "$root\src\frameworks-native\libs\input\$f.cpp"
}
foreach ($f in 'PropertyMap', 'Tokenizer') {
    $gui += Add-Obj "u_$f" "$root\src\system-core\libutils\$f.cpp"
}
$gui += Add-Obj 'gui_gralloc' "$root\compat\gralloc\gralloc.c"
$gui += Add-Obj 'gui_sync' "$root\compat\gralloc\sync_stub.c"
$gui += Add-Obj 'gui_stack' "$root\compat\gralloc\stack_stub.cpp"
$egl = Add-Obj 'egl_stub' "$root\compat\gralloc\egl_stub.c"

$payload = @(
    (Add-Obj 'sq_sqlite3' "$root\src\sqlite\dist\sqlite3.c" ($sqlite -join ' ')),
    (Add-Obj 'sq_android' "$root\src\sqlite\android\sqlite3_android.cpp" ($sqlite -join ' ')),
    (Add-Obj 'sq_phone' "$root\src\sqlite\android\PhoneNumberUtils.cpp" ($sqlite -join ' ')),
    (Add-Obj 'sq_oldphone' "$root\src\sqlite\android\OldPhoneNumberUtils.cpp" ($sqlite -join ' ')))

$icu = ConvertTo-Ninja "$root\output\javacore\libicu.a"
$n.Add("build libEGL.dll | libEGL.dll.a: dll $egl")
$n.Add('  libs =')
$n.Add('  implib = libEGL.dll.a')
$n.Add("build libgui.dll | libgui.dll.a: dll $($gui -join ' ') | libEGL.dll.a")
$n.Add('  libs = -lEGL -lbinder -lcompat -lpthread')
$n.Add('  implib = libgui.dll.a')
$n.Add("build libsqlite.dll | libsqlite.dll.a: dll $($payload -join ' ') $icu")
$n.Add('  libs = -lbinder -lcompat -lpthread')
$n.Add('  implib = libsqlite.dll.a')

[IO.File]::WriteAllLines("$buildOut\build.ninja", $n.ToArray())

$output = ninja -C $buildOut -k 0 -j 3 | ForEach-Object { "$_" }
if ($LASTEXITCODE -ne 0) { $output -match 'error:|undefined reference|^FAILED' | Select-Object -First 20; throw 'ninja build failed' }
[IO.File]::WriteAllLines("$buildOut\build_log.log", [string[]]$output)

$artifacts = 'libEGL.dll', 'libgui.dll', 'libsqlite.dll'
$retVal = [ordered]@{}
foreach ($f in $artifacts) {
    $var = Test-Path "$buildOut\$f"
    if ($var) { Copy-Item "$buildOut\$f" $run -Force -ErrorAction Stop }
    $retVal[$f] = $var
}
$retVal['ErrorCount'] = @($output -match 'error:').Count
$retVal['UndefinedCount'] = @($output -match 'undefined reference').Count
[pscustomobject]$retVal
