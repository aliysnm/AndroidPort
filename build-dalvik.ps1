$root = $PSScriptRoot
$env:PATH = "$root\tools\mingw32\bin;$env:PATH"
$buildOut = "$root\output\dalvik"
$run = "$root\output\run"
[void](New-Item -ItemType Directory -Force -Path $buildOut, $run)

$k = $root.Replace('\', '/')
$src = "$k/src"
$compat = "$k/compat/include"
$vm = "$root\src\dalvik\vm"

function ConvertTo-Ninja([string]$file_path) {
    $file_path.Replace('\', '/').Replace(':', '$:')
}

$common = @('-m32', '-w', '-fno-delete-null-pointer-checks', '-fno-strict-aliasing', '-fwrapv', '-mincoming-stack-boundary=2', '-D_GNU_SOURCE', '-DHAVE_OFF64_T', '-DHAVE_PTHREADS', '-DHAVE_LITTLE_ENDIAN', '-DHAVE_POSIX_FILEMAP', '-DNDEBUG', "-I$compat")
$aosp = @(
    "-I$src/dalvik", "-I$src/dalvik/vm",
    "-I$src/system-core/include",
    "-I$src/libnativehelper/include",
    "-I$src/libnativehelper/include/nativehelper",
    "-I$src/safe-iop/include",
    "-I$src/zlib/src"
)
$vmFlags = $common + @(
    '-O1', '-std=gnu++98', '-fpermissive', '-DANDROID_SMP=1', '-DDVM_SHOW_EXCEPTION=1', '-DARCH_VARIANT=\"x86\"',
    '-DDVM_JMP_TABLE_MTERP=1', '-DMTERP_STUB', '-DMTERP_NO_UNALIGN_64', '-include', "$compat/compat.h"
) + $aosp
$cFlags = $common + @('-O2', '-std=gnu99', '-Wno-error=implicit-function-declaration', '-DFAKE_LOG_DEVICE=1') + $aosp

$n = [Collections.Generic.List[string]]::new()
$n.Add("vmflags = $($vmFlags -join ' ')")
$n.Add("cflags = $($cFlags -join ' ')")
$n.Add('rule cxx')
$n.Add('  command = g++ $vmflags $extra -MMD -MF $out.d -c $in -o $out')
$n.Add('  depfile = $out.d')
$n.Add('  deps = gcc')
$n.Add('rule cc')
$n.Add('  command = gcc $cflags $extra -MMD -MF $out.d -c $in -o $out')
$n.Add('  depfile = $out.d')
$n.Add('  deps = gcc')
$n.Add('rule asm')
$n.Add('  command = gcc -m32 -c $in -o $out')
$n.Add('rule redirect')
$n.Add("  command = objcopy --redefine-syms=$k/compat/redirect.txt `$in `$out")
$n.Add('rule dll')
$n.Add('  command = g++ -m32 -shared -o $out @$out.rsp -L. $libs -Wl,--export-all-symbols -Wl,--allow-multiple-definition -Wl,--out-implib,$implib')
$n.Add('  rspfile = $out.rsp')
$n.Add('  rspfile_content = $in')
$n.Add('rule exe')
$n.Add('  command = g++ -m32 -o $out $in -L. $libs')

function Add-Obj($itemName, $ruleName, $srcRef, [switch]$Redirect, $extra) {
    $raw = if ($Redirect) { "$itemName.raw.o" } else { "$itemName.o" }
    $script:n.Add("build ${raw}: $ruleName $(ConvertTo-Ninja $srcRef)")
    if ($extra) { $script:n.Add("  extra = $extra") }
    if ($Redirect) { $script:n.Add("build $itemName.o: redirect $raw | $(ConvertTo-Ninja "$root\compat\redirect.txt")") }
    "$itemName.o"
}

$compatObjects = @()
foreach ($f in Get-ChildItem "$root\compat\src" -Filter *.c) {
    $extra = switch ($f.BaseName) {
        'cutils_extra' { "-include $compat/compat.h" }
        'binder_client' { "-include $compat/compat.h" }
        'event' { "-I$k/compat/extra" }
        'properties' { "-I$src/system-core/include -include $compat/compat.h" }
        'posix' { "-I$k/compat/java/include" }
        'file_path' { "-I$k/compat/java/include" }
    }
    $compatObjects += Add-Obj "compat_$($f.BaseName)" cc $f.FullName -extra $extra
}
foreach ($f in 'logd_write', 'fake_log_device') {
    $compatObjects += Add-Obj "log_$f" cc "$root\src\system-core\liblog\$f.c" -Redirect
}
foreach ($f in Get-ChildItem "$root\src\zlib\src" -Filter *.c) {
    $compatObjects += Add-Obj "zlib_$($f.BaseName)" cc $f.FullName -Redirect
}

$helperObjects = @()
foreach ($f in 'JniConstants', 'JNIHelp', 'toStringArray') {
    $helperObjects += Add-Obj "helper_$f" cxx "$root\src\libnativehelper\$f.cpp" -Redirect
}

$skipPattern = '\\(compiler|arch)\\|\\test\\(?!TestHash\.cpp)|\\mterp\\(?!Mterp\.cpp|out\\InterpC-portable\.cpp)|\\os\\android\.cpp|\\alloc\\(Copying|DlMalloc)\.cpp|\\interp\\Jit\.cpp|\\analysis\\DexPrepare\.cpp|\\vm\\Thread\.cpp'
$vmFiles = @(Get-ChildItem $vm -Recurse -Filter *.cpp | Where-Object { $_.FullName -notmatch $skipPattern })
$dvmObjects = @()
foreach ($f in $vmFiles) {
    $itemName = 'vm_' + ($f.FullName.Substring($vm.Length + 1).Replace('\', '_') -replace '\.cpp$', '')
    $clock = if ($itemName -eq 'vm_Misc') { '-DHAVE_POSIX_CLOCKS' }
    $dvmObjects += Add-Obj $itemName cxx $f.FullName -Redirect -extra $clock
}
foreach ($f in Get-ChildItem "$root\src\dalvik\libdex" -Filter *.cpp) {
    $dvmObjects += Add-Obj "dex_$($f.BaseName)" cxx $f.FullName -Redirect
}
function Add-PatchedFile($srcRef, $extra, $replacements) {
    $textStr = [IO.File]::ReadAllText("$vm\$srcRef")
    foreach ($d in $replacements) {
        if (-not $textStr.Contains($d[0])) { throw "expected line not found in ${srcRef}: $($d[0])" }
        $textStr = $textStr.Replace($d[0], $d[1])
    }
    $textStr = $extra + $textStr
    $itemName = 'vm_' + ($srcRef.Replace('\', '_') -replace '\.cpp$', '')
    $dest = "$buildOut\$itemName.cpp"
    if (-not (Test-Path $dest) -or [IO.File]::ReadAllText($dest) -ne $textStr) {
        [IO.File]::WriteAllText($dest, $textStr)
    }
    Add-Obj $itemName cxx $dest -Redirect
}

$dvmObjects += Add-PatchedFile 'analysis\DexPrepare.cpp' "extern `"C`" int compat_run_dexopt(const char* const* argv);`n" @(
    @('pid = fork();', 'pid = 0;'),
    @('execv(execFile, const_cast<char**>(argv));', 'return compat_run_dexopt(argv) == 0;'))
$dvmObjects += Add-PatchedFile 'Thread.cpp' '' @(
    , @("Thread* self = (Thread*) arg;`n    assert(self != NULL);", "Thread* self = (Thread*) arg;`n    if (self == NULL) return;"))

$callPattern = Get-Content "$vm\arch\x86\Call386ABI.S" |
    Where-Object { $_ -notmatch '^\s*\.(type|size|section)\b' } |
    ForEach-Object { $_ -replace '\b(dvmPlatformInvoke|dvmAbort)\b', '_$1' }
[IO.File]::WriteAllLines("$buildOut\Call386ABI.S", [string[]]$callPattern)
$n.Add("build vm_call.o: asm Call386ABI.S")
$dvmObjects += 'vm_call.o'
$dvmObjects += Add-Obj 'vm_hints' cxx "$vm\arch\x86\Hints386ABI.cpp" -Redirect
$dvmObjects += Add-Obj 'vm_dlmalloc_ext' cc "$root\compat\dvm\dlmalloc_extra.c"
$dvmObjects += Add-Obj 'vm_mterp_stubs' cxx "$vm\mterp\out\InterpC-x86.cpp" -Redirect

$fastSource = Get-Content "$vm\mterp\out\InterpAsm-x86.S" |
    Where-Object { $_ -notmatch '^\s*\.(type|size)\b' } |
    ForEach-Object { $_.Replace('#include "../common/', "#include `"$k/src/dalvik/vm/mterp/common/") -replace '^\s*\.section\s+\.rodata\b', '.text' }
[IO.File]::WriteAllLines("$buildOut\InterpAsm-x86.S", [string[]]$fastSource)
gcc -m32 -DANDROID_SMP=1 -DDVM_JMP_TABLE_MTERP=1 -DMTERP_STUB -DMTERP_NO_UNALIGN_64 "-I$k/src/dalvik/vm" -c "$buildOut\InterpAsm-x86.S" -o "$buildOut\InterpAsm-x86.raw.o"
if ($LASTEXITCODE -ne 0) { throw 'InterpAsm-x86.S could not be assembled' }
$symbolMap = nm -g -P "$buildOut\InterpAsm-x86.raw.o" | ForEach-Object { ($_ -split ' ')[0] } | Where-Object { $_ -notmatch '^\.' } | ForEach-Object { "$_ _$_" }
[IO.File]::WriteAllLines("$buildOut\InterpAsm-x86.map", [string[]]$symbolMap)
objcopy "--redefine-syms=$buildOut\InterpAsm-x86.map" "$buildOut\InterpAsm-x86.raw.o" "$buildOut\InterpAsm-x86.o"
if ($LASTEXITCODE -ne 0) { throw 'InterpAsm-x86.o symbols could not be renamed' }
$dvmObjects += 'InterpAsm-x86.o'
$dvmObjects += Add-Obj 'vm_dlmalloc' cxx "$root\compat\dvm\dlmalloc_wrap.cpp" -Redirect

$launcherObj = Add-Obj 'exe_dalvikvm' cxx "$root\launcher\dalvikvm.cpp" -Redirect
$dexoptObj = Add-Obj 'exe_dexopt' cxx "$root\src\dalvik\dexopt\OptMain.cpp" -Redirect

$n.Add("build libcompat.dll | libcompat.dll.a: dll $($compatObjects -join ' ')")
$n.Add('  libs = -lpsapi -lpthread -lws2_32')
$n.Add('  implib = libcompat.dll.a')
$n.Add("build libnativehelper.dll | libnativehelper.dll.a: dll $($helperObjects -join ' ') | libcompat.dll.a")
$n.Add('  libs = -lcompat -lpthread')
$n.Add('  implib = libnativehelper.dll.a')
$n.Add("build libdvm.dll | libdvm.dll.a: dll $($dvmObjects -join ' ') | libcompat.dll.a libnativehelper.dll.a")
$n.Add('  libs = -lnativehelper -lcompat -lpthread')
$n.Add('  implib = libdvm.dll.a')
$n.Add("build dalvikvm.exe: exe $launcherObj | libdvm.dll.a")
$n.Add('  libs = -ldvm')
$n.Add("build dexopt.exe: exe $dexoptObj | libdvm.dll.a")
$n.Add('  libs = -ldvm -lnativehelper -lcompat')

[IO.File]::WriteAllLines("$buildOut\build.ninja", $n.ToArray())

$output = ninja -C $buildOut -k 0 -j 4 | ForEach-Object { "$_" }
if ($LASTEXITCODE -ne 0) { $output -match 'error:|undefined reference|^FAILED' | Select-Object -First 20; throw 'ninja build failed' }
[IO.File]::WriteAllLines("$buildOut\build_log.log", [string[]]$output)

foreach ($f in 'libcompat.dll', 'libnativehelper.dll', 'libdvm.dll', 'dalvikvm.exe', 'dexopt.exe') {
    if (Test-Path "$buildOut\$f") { Copy-Item "$buildOut\$f" $run -Force -ErrorAction Stop }
}
foreach ($f in 'libstdc++-6.dll', 'libgcc_s_dw2-1.dll', 'libwinpthread-1.dll') {
    Copy-Item "$root\tools\mingw32\bin\$f" $run -Force -ErrorAction Stop
}

[pscustomobject]@{
    VmFileCount = $vmFiles.Count
    Compat = Test-Path "$buildOut\libcompat.dll"
    NativeHelper = Test-Path "$buildOut\libnativehelper.dll"
    Dvm = Test-Path "$buildOut\libdvm.dll"
    Dalvikvm = Test-Path "$buildOut\dalvikvm.exe"
    Dexopt = Test-Path "$buildOut\dexopt.exe"
}
