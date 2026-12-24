$root = $PSScriptRoot
$env:PATH = "$root\tools\mingw32\bin;$env:PATH"
$buildOut = "$root\output\javacore"
$dalvik = "$root\output\dalvik"
$run = "$root\output\run"
[void](New-Item -ItemType Directory -Force -Path $buildOut, $run, "$root\compat\java\relative\x\y")

$k = $root.Replace('\', '/')
$src = "$k/src"
$compat = "$k/compat/include"

function ConvertTo-Ninja([string]$file_path) {
    $file_path.Replace('\', '/').Replace(':', '$:')
}

$common = '-m32 -w -O2 -mincoming-stack-boundary=2 -DNDEBUG -fno-delete-null-pointer-checks -fno-strict-aliasing -fwrapv'
$compatFlags = "-D_GNU_SOURCE -DHAVE_OFF64_T -DHAVE_PTHREADS -DHAVE_LITTLE_ENDIAN -DHAVE_POSIX_FILEMAP -I$compat"
$icu = "-DU_STATIC_IMPLEMENTATION -DUCHAR_TYPE=uint16_t -D_REENTRANT -DU_HAVE_NL_LANGINFO_CODESET=0 -I$src/icu4c/common -I$src/icu4c/i18n"
$icuDataFlags = '-DICU_DATA_DIR_PREFIX_ENV_VAR=\"ANDROID_ROOT\" -DICU_DATA_DIR=\"/usr/icu\"'

$flagGroups = @{
    icucommon = "$common -std=gnu++98 -fpermissive $icu $icuDataFlags -DU_COMMON_IMPLEMENTATION"
    icucommonc = "$common -std=gnu99 -Wno-error=implicit-function-declaration -Wno-error=incompatible-pointer-types -Wno-error=int-conversion $icu $icuDataFlags -DU_COMMON_IMPLEMENTATION"
    icui18n = "$common -std=gnu++98 -fpermissive $icu -DU_I18N_IMPLEMENTATION"
    icui18nc = "$common -std=gnu99 -Wno-error=implicit-function-declaration -Wno-error=incompatible-pointer-types -Wno-error=int-conversion $icu -DU_I18N_IMPLEMENTATION"
    crypto = "$common -std=gnu99 -Wno-error=implicit-function-declaration -Wno-error=incompatible-pointer-types -Wno-error=int-conversion -DNO_WINDOWS_BRAINDEATH -DL_ENDIAN -I$src/openssl -I$src/openssl/include -I$src/openssl/crypto"
    expat = "$common -std=gnu99 -DHAVE_EXPAT_CONFIG_H -DXML_STATIC -I$src/expat -I$src/expat/lib"
    fdlibm = "$common -std=gnu99 -D_IEEE_LIBM -D__LITTLE_ENDIAN -fno-strict-aliasing -ffloat-store -I$src/fdlibm"
    java = "$common -std=gnu++11 -fpermissive -I$k/compat/java/include -I$k/compat/java/relative/x/y $compatFlags $icu -DXML_STATIC -include $compat/compat.h -include $k/compat/java/include/compat_java.h -I$src/libcore/include -I$src/libcore/luni/src/main/native -I$src/openssl/include -I$src/zlib/src -I$src/expat/lib -I$src/fdlibm -I$src/libnativehelper/include -I$src/libnativehelper/include/nativehelper -I$src/system-core/include"
}

$n = [Collections.Generic.List[string]]::new()
foreach ($t in $flagGroups.Keys) { $n.Add("f_$t = $($flagGroups[$t])") }
$n.Add('rule cxx')
$n.Add('  command = g++ $flagSet -MMD -MF $out.d -c $in -o $out')
$n.Add('  depfile = $out.d')
$n.Add('  deps = gcc')
$n.Add('rule cc')
$n.Add('  command = gcc $flagSet -MMD -MF $out.d -c $in -o $out')
$n.Add('  depfile = $out.d')
$n.Add('  deps = gcc')
$n.Add('rule redirect')
$n.Add("  command = objcopy --redefine-syms=$k/compat/redirect.txt `$in `$out")
$n.Add('rule ar')
$n.Add('  command = cmd /c del /q $out 2>nul & ar rcs $out @$out.rsp')
$n.Add('  rspfile = $out.rsp')
$n.Add('  rspfile_content = $in')
$n.Add('rule dll')
$n.Add('  command = g++ -m32 -shared -o $out @$out.rsp -Wl,--export-all-symbols -Wl,--allow-multiple-definition')
$n.Add('  rspfile = $out.rsp')
$n.Add("  rspfile_content = `$in -L$k/output/dalvik -lnativehelper -lcompat -lpthread")

function Add-Obj($groupKey, $srcRef) {
    $file_ops = Get-Item -LiteralPath $srcRef
    $itemName = "$groupKey/$($file_ops.BaseName)_$($file_ops.Extension.TrimStart('.'))"
    $ruleName = if ($file_ops.Extension -eq '.c') { 'cc' } else { 'cxx' }
    $flagSet = if ($file_ops.Extension -eq '.c' -and $groupKey -like 'icu*') { "${groupKey}c" } else { $groupKey }
    $script:n.Add("build $itemName.raw.o: $ruleName $(ConvertTo-Ninja $file_ops.FullName)")
    $extra = if ($file_ops.Name -eq 'umapfile.c') { " -include $compat/compat_icu_mapping.h" } else { '' }
    $script:n.Add("  flagSet = `$f_$flagSet$extra")
    $script:n.Add("build $itemName.o: redirect $itemName.raw.o | $(ConvertTo-Ninja "$root\compat\redirect.txt")")
    "$itemName.o"
}

$icuObjects = @()
foreach ($f in Get-ChildItem "$root\src\icu4c\common\*" -Include *.c, *.cpp) { $icuObjects += Add-Obj icucommon $f.FullName }
foreach ($f in Get-ChildItem "$root\src\icu4c\i18n\*" -Include *.c, *.cpp) { $icuObjects += Add-Obj icui18n $f.FullName }
foreach ($f in Get-ChildItem "$root\src\icu4c\stubdata\*" -Include *.c, *.cpp) { $icuObjects += Add-Obj icucommon $f.FullName }

$mk = Get-Content "$root\src\openssl\Crypto-config.mk"
$head = 0
while ($mk[$head] -notmatch '^common_src_files') { $head++ }
$cryptoSources = for ($i = $head + 1; $mk[$i].Trim(); $i++) { $mk[$i].Trim().TrimEnd('\').Trim() }
$cryptoObjects = @()
foreach ($f in $cryptoSources | Where-Object { $_ -match '^crypto/(bn|err|lhash|stack|buffer|bio)/|^crypto/(cryptlib|mem|mem_dbg|mem_clr|ex_data|o_str|o_time|o_init|o_dir|o_fips)\.c$' -and $_ -notmatch 'err_all|b_sock|bss_(acpt|conn|dgram|sock|log|bio)' }) {
    $cryptoObjects += Add-Obj crypto "$root\src\openssl\$($f.Replace('/', '\'))"
}

$cryptoObjects += Add-Obj crypto "$root\compat\java\random_bytes.c"

$expatObjects = foreach ($f in 'xmlparse', 'xmlrole', 'xmltok') { Add-Obj expat "$root\src\expat\lib\$f.c" }
$fdlibmObjects = foreach ($f in Get-ChildItem "$root\src\fdlibm" -Filter *.c) { Add-Obj fdlibm $f.FullName }

$nativeDir = "$root\src\libcore\luni\src\main\native"
$javaSources = @()
$readIn = $false
foreach ($line in Get-Content "$nativeDir\sub.mk") {
    if ($line -match '^LOCAL_SRC_FILES') { $readIn = $true; continue }
    if ($readIn) {
        if (-not $line.Trim()) { break }
        $javaSources += "$nativeDir\$($line.Trim().TrimEnd('\').Trim())"
    }
}
$javaSources = @($javaSources | Where-Object { $_ -notmatch 'libcore_net_RawSocket' })
$javaSources += "$root\src\libcore\dalvik\src\main\native\org_apache_harmony_dalvik_NativeTestTarget.cpp"
$javaSources += "$root\compat\java\rawsocket_stub.cpp"
$javaObjects = foreach ($f in $javaSources) { Add-Obj java $f }

$n.Add("build libicu.a: ar $($icuObjects -join ' ')")
$n.Add("build libcrypto.a: ar $($cryptoObjects -join ' ')")
$n.Add("build libexpat.a: ar $($expatObjects -join ' ')")
$n.Add("build libfdlibm.a: ar $($fdlibmObjects -join ' ')")
$n.Add("build libjavacore.dll: dll $($javaObjects -join ' ') libicu.a libcrypto.a libexpat.a libfdlibm.a")

[IO.File]::WriteAllLines("$buildOut\build.ninja", $n.ToArray())

$output = ninja -C $buildOut -k 0 -j 4 | ForEach-Object { "$_" }
if ($LASTEXITCODE -ne 0) { $output -match 'error:|undefined reference|^FAILED' | Select-Object -First 20; throw 'ninja build failed' }
[IO.File]::WriteAllLines("$buildOut\build_log.log", [string[]]$output)

if (Test-Path "$buildOut\libjavacore.dll") { Copy-Item "$buildOut\libjavacore.dll" $run -Force -ErrorAction Stop }

[pscustomobject]@{
    Icu = Test-Path "$buildOut\libicu.a"
    Crypto = Test-Path "$buildOut\libcrypto.a"
    Expat = Test-Path "$buildOut\libexpat.a"
    Fdlibm = Test-Path "$buildOut\libfdlibm.a"
    Javacore = Test-Path "$buildOut\libjavacore.dll"
    ErrorCount = @($output | Where-Object { $_ -match '^FAILED' }).Count
}
