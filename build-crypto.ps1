$root = $PSScriptRoot
$env:PATH = "$root\tools\mingw32\bin;$env:PATH"
$buildOut = "$root\output\crypto"
$run = "$root\output\run"
[void](New-Item -ItemType Directory -Force -Path "$buildOut\include\openssl", $run)

$k = $root.Replace('\', '/')
$src = "$k/src"
$compat = "$k/compat/include"

function ConvertTo-Ninja([string]$file_path) {
    $file_path.Replace('\', '/').Replace(':', '$:')
}

$e = [IO.File]::ReadAllText("$root\src\openssl\include\openssl\e_os2.h").Replace("`r`n", "`n")
$prevVal = '#  if defined(_WIN32) || defined(OPENSSL_SYSNAME_WIN32)'
if (-not $e.Contains($prevVal)) { throw 'expected line not found in e_os2.h' }
$e = $e.Replace($prevVal, '#  if defined(OPENSSL_SYSNAME_WIN32)')
$dest = "$buildOut\include\openssl\e_os2.h"
if (-not (Test-Path $dest) -or [IO.File]::ReadAllText($dest) -ne $e) { [IO.File]::WriteAllText($dest, $e) }

$common = '-m32 -w -O2 -mincoming-stack-boundary=2 -DNDEBUG -fno-delete-null-pointer-checks -fno-strict-aliasing -fwrapv'
$compatFlags = "-D_GNU_SOURCE -DHAVE_OFF64_T -DHAVE_PTHREADS -DHAVE_LITTLE_ENDIAN -DHAVE_POSIX_FILEMAP -I$compat"
$crypto = "$common -std=gnu99 -Wno-error=implicit-function-declaration -Wno-error=incompatible-pointer-types -Wno-error=int-conversion $compatFlags -include $compat/compat.h -include signal.h -DNO_WINDOWS_BRAINDEATH -DL_ENDIAN -I$k/output/crypto/include -I$src/openssl -I$src/openssl/include -I$src/openssl/crypto -I$src/openssl/crypto/asn1 -I$src/openssl/crypto/evp -I$src/openssl/crypto/modes -I$src/zlib/src -I$src/system-core/include"
$java = "$common -std=gnu++11 -fpermissive -I$k/compat/java/include -I$k/compat/java/relative/x/y $compatFlags -include $compat/compat.h -include $k/compat/java/include/compat_java.h -I$k/output/crypto/include -I$src/libcore/include -I$src/libcore/luni/src/main/native -I$src/openssl/include -I$src/libnativehelper/include -I$src/libnativehelper/include/nativehelper -I$src/system-core/include -DJNI_JARJAR_PREFIX=com/android/"

$n = [Collections.Generic.List[string]]::new()
$n.Add("f_crypto = $crypto")
$n.Add("f_java = $java")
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
$n.Add("  command = g++ -m32 -shared -o `$out @`$out.rsp -L$k/output/dalvik -lnativehelper -lcompat -lpthread -ladvapi32 -Wl,--export-all-symbols -Wl,--allow-multiple-definition")
$n.Add('  rspfile = $out.rsp')
$n.Add('  rspfile_content = $in')

function Add-Obj($groupKey, $srcRef) {
    $file_ops = Get-Item -LiteralPath $srcRef
    $itemName = "$groupKey/$($file_ops.Directory.Name)_$($file_ops.BaseName)"
    $ruleName = if ($file_ops.Extension -eq '.c') { 'cc' } else { 'cxx' }
    $script:n.Add("build $itemName.raw.o: $ruleName $(ConvertTo-Ninja $file_ops.FullName)")
    $script:n.Add("  flagSet = `$f_$groupKey")
    $script:n.Add("build $itemName.o: redirect $itemName.raw.o | $(ConvertTo-Ninja "$root\compat\redirect.txt")")
    "$itemName.o"
}

function Get-Source($file_ops) {
    $mk = Get-Content $file_ops
    $head = 0
    while ($mk[$head] -notmatch '^common_src_files') { $head++ }
    for ($i = $head + 1; $mk[$i].Trim(); $i++) { $mk[$i].Trim().TrimEnd('\').Trim() }
}

$c = [IO.File]::ReadAllText("$root\src\openssl\crypto\cryptlib.c").Replace("`r`n", "`n")
$c = $c.Replace('#if defined(_WIN32) && !defined(__CYGWIN__)', '#if defined(OPENSSL_SYS_WINDOWS)')
$destC = "$buildOut\cryptlib.c"
if (-not (Test-Path $destC) -or [IO.File]::ReadAllText($destC) -ne $c) { [IO.File]::WriteAllText($destC, $c) }

$obj = @()
foreach ($f in @(Get-Source "$root\src\openssl\Crypto-config.mk") + @(Get-Source "$root\src\openssl\Ssl-config.mk")) {
    if ($f -match 'bss_log|ui_openssl|rand_unix') { continue }
    $file_path = if ($f -eq 'crypto/cryptlib.c') { $destC } else { "$root\src\openssl\$($f.Replace('/', '\'))" }
    $obj += Add-Obj crypto $file_path
}
$n.Add("build libopenssl.a: ar $($obj -join ' ')")

$javaObjects = @(
    (Add-Obj java "$root\src\libcore\crypto\src\main\native\org_conscrypt_NativeCrypto.cpp"),
    (Add-Obj crypto "$root\compat\java\random_seed.c"))
$n.Add("build libjavacrypto.dll: dll $($javaObjects -join ' ') libopenssl.a $(ConvertTo-Ninja "$root\output\javacore\libjavacore.dll")")

[IO.File]::WriteAllLines("$buildOut\build.ninja", $n.ToArray())

$output = ninja -C $buildOut -k 0 -j 4 | ForEach-Object { "$_" }
if ($LASTEXITCODE -ne 0) { $output -match 'error:|undefined reference|^FAILED' | Select-Object -First 20; throw 'ninja build failed' }
[IO.File]::WriteAllLines("$buildOut\build_log.log", [string[]]$output)

$retVal = Test-Path "$buildOut\libjavacrypto.dll"
if ($retVal) {
    Copy-Item "$buildOut\libjavacrypto.dll" $run -Force -ErrorAction Stop
    Copy-Item "$buildOut\libjavacrypto.dll" "$root\image\system\lib" -Force -ErrorAction Stop
}

[pscustomobject]@{
    Javacrypto = $retVal
    ErrorCount = @($output | Where-Object { $_ -match '^FAILED' }).Count
}
