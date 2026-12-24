$root = $PSScriptRoot
$env:PATH = "$root\tools\mingw32\bin;$env:PATH"
$buildOut = "$root\output\binder"
$run = "$root\output\run"
[void](New-Item -ItemType Directory -Force -Path $buildOut, $run)

$k = $root.Replace('\', '/')
$src = "$k/src"
$compat = "$k/compat/include"

function ConvertTo-Ninja([string]$file_path) {
    $file_path.Replace('\', '/').Replace(':', '$:')
}

$common = @('-m32', '-w', '-fno-delete-null-pointer-checks', '-fno-strict-aliasing', '-fwrapv', '-mincoming-stack-boundary=2', '-D_GNU_SOURCE', '-DHAVE_OFF64_T', '-DHAVE_PTHREADS', '-DHAVE_LITTLE_ENDIAN', '-DHAVE_POSIX_FILEMAP', '-DNDEBUG', '-DANDROID_SMP=1', "-I$compat", "-I$k/compat/extra",
    "-I$src/system-core/include", "-I$src/frameworks-native/include", "-I$src/safe-iop/include", '-include', "$k/compat/extra/android.h")
$cxxFlags = $common + @('-O2', '-std=gnu++98', '-fpermissive')
$cFlags = $common + @('-O2', '-std=gnu99', '-Wno-error=implicit-function-declaration')

$n = [Collections.Generic.List[string]]::new()
$n.Add("cxxflags = $($cxxFlags -join ' ')")
$n.Add("cflags = $($cFlags -join ' ')")
$n.Add('rule cxx')
$n.Add('  command = g++ $cxxflags $extra -MMD -MF $out.d -c $in -o $out')
$n.Add('  depfile = $out.d')
$n.Add('  deps = gcc')
$n.Add('rule cc')
$n.Add('  command = gcc $cflags -MMD -MF $out.d -c $in -o $out')
$n.Add('  depfile = $out.d')
$n.Add('  deps = gcc')
$n.Add('rule redirect')
$n.Add("  command = objcopy --redefine-syms=$k/compat/redirect.txt `$in `$out")
$n.Add('rule dll')
$n.Add('  command = g++ -m32 -shared -o $out @$out.rsp -L. -L../dalvik $libs -Wl,--export-all-symbols -Wl,--out-implib,$implib')
$n.Add('  rspfile = $out.rsp')
$n.Add('  rspfile_content = $in')
$n.Add('rule exe')
$n.Add('  command = g++ -m32 -o $out $in -L. -L../dalvik $libs')

function Add-Obj($itemName, $srcRef) {
    $ruleName = if ($srcRef -like '*.c') { 'cc' } else { 'cxx' }
    $script:n.Add("build $itemName.raw.o: $ruleName $(ConvertTo-Ninja $srcRef)")
    if ($itemName -eq 'binder_IPCThreadState' -or $itemName -eq 'cutils_trace') { $script:n.Add('  extra = -DHAVE_ANDROID_OS') }
    if ($itemName -eq 'utils_Timers' -or $itemName -eq 'utils_SystemClock' -or $itemName -eq 'utils_Looper') { $script:n.Add('  extra = -DHAVE_POSIX_CLOCKS -DCLOCK_BOOTTIME=1') }
    $script:n.Add("build $itemName.o: redirect $itemName.raw.o | $(ConvertTo-Ninja "$root\compat\redirect.txt")")
    "$itemName.o"
}

$obj = @()
foreach ($f in 'RefBase', 'SharedBuffer', 'Static', 'String8', 'String16', 'Unicode', 'VectorImpl', 'Threads', 'Timers', 'misc', 'SystemClock', 'Looper', 'BasicHashtable', 'JenkinsHash', 'FileMap', 'Log') {
    $obj += Add-Obj "utils_$f" "$root\src\system-core\libutils\$f.cpp"
}
foreach ($f in 'atomic', 'strdup16to8', 'strdup8to16', 'native_handle', 'threads', 'trace', 'socket_local_client', 'socket_local_server') {
    $obj += Add-Obj "cutils_$f" "$root\src\system-core\libcutils\$f.c"
}
foreach ($f in 'AppOpsManager', 'Binder', 'BpBinder', 'BufferedTextOutput', 'Debug', 'IAppOpsCallback', 'IAppOpsService', 'IInterface', 'IMemory', 'IPCThreadState', 'IPermissionController', 'IServiceManager', 'MemoryDealer', 'MemoryBase', 'MemoryHeapBase', 'Parcel', 'PermissionCache', 'ProcessState', 'Static', 'TextOutput') {
    $obj += Add-Obj "binder_$f" "$root\src\frameworks-native\libs\binder\$f.cpp"
}

$manager = @(
    (Add-Obj 'sm_service_manager' "$root\src\frameworks-native\cmds\servicemanager\service_manager.c"),
    (Add-Obj 'sm_binder' "$root\src\frameworks-native\cmds\servicemanager\binder.c"))
$svc = Add-Obj 'exe_service' "$root\src\frameworks-native\cmds\service\service.cpp"
$test = Add-Obj 'exe_binder_test' "$root\test\binder_test.cpp"
$dumpsysObj = Add-Obj 'exe_dumpsys' "$root\src\frameworks-native\cmds\dumpsys\dumpsys.cpp"

$n.Add("build libbinder.dll | libbinder.dll.a: dll $($obj -join ' ')")
$n.Add('  libs = -lcompat -lpthread -Wl,--allow-multiple-definition')
$n.Add('  implib = libbinder.dll.a')
$n.Add("build servicemanager.exe: exe $($manager -join ' ') | libbinder.dll.a")
$n.Add('  libs = -lbinder -lcompat -lpthread')
$n.Add("build service.exe: exe $svc | libbinder.dll.a")
$n.Add('  libs = -lbinder -lcompat -lpthread')
$n.Add("build binder_test.exe: exe $test | libbinder.dll.a")
$n.Add('  libs = -lbinder -lcompat -lpthread')
$n.Add("build dumpsys.exe: exe $dumpsysObj | libbinder.dll.a")
$n.Add('  libs = -lbinder -lcompat -lpthread')
$n.Add('rule daemon')
$n.Add("  command = gcc -m32 -O2 -Wall -idirafter $compat -c `$in -o `$out")
$n.Add('build binderd.o: daemon ' + (ConvertTo-Ninja "$root\binder\binderd.c") + ' | ' + (ConvertTo-Ninja "$root\binder\protocol.h"))
$n.Add('build binderd.exe: exe binderd.o')
$n.Add('  libs =')

[IO.File]::WriteAllLines("$buildOut\build.ninja", $n.ToArray())

$output = ninja -C $buildOut -k 0 -j 4 | ForEach-Object { "$_" }
if ($LASTEXITCODE -ne 0) { $output -match 'error:|undefined reference|^FAILED' | Select-Object -First 20; throw 'ninja build failed' }
[IO.File]::WriteAllLines("$buildOut\build_log.log", [string[]]$output)

$artifacts = 'libbinder.dll', 'servicemanager.exe', 'service.exe', 'binder_test.exe', 'binderd.exe', 'dumpsys.exe'
foreach ($f in $artifacts) {
    if (Test-Path "$buildOut\$f") { Copy-Item "$buildOut\$f" $run -Force -ErrorAction Stop }
}

$retVal = [ordered]@{}
foreach ($f in $artifacts) { $retVal[$f] = Test-Path "$buildOut\$f" }
[pscustomobject]$retVal
