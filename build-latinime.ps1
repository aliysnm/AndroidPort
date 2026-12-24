$root = $PSScriptRoot
$env:PATH = "$root\tools\mingw32\bin;$env:PATH"
$buildOut = "$root\output\latinime"
$run = "$root\output\run"
[void](New-Item -ItemType Directory -Force -Path $buildOut)

$k = $root.Replace('\', '/')
$src = "$k/src"
$jni = "$root\src\LatinIME\native\jni"

$flagSet = @('-m32', '-w', '-O2', '-std=gnu++98', '-fpermissive', '-fno-delete-null-pointer-checks', '-fno-strict-aliasing', '-fwrapv', '-msse2', '-mfpmath=sse', '-mincoming-stack-boundary=2', '-D_GNU_SOURCE', '-DHAVE_OFF64_T', '-DHAVE_PTHREADS', '-DHAVE_LITTLE_ENDIAN', '-DHAVE_ANDROID_OS', '-DNDEBUG', '-D__STDC_LIMIT_MACROS',
    "-I$k/compat/include", "-I$k/compat/extra", "-I$src/LatinIME/native/jni", "-I$src/LatinIME/native/jni/src", "-I$src/system-core/include",
    "-I$src/libnativehelper/include", "-I$src/libnativehelper/include/nativehelper", '-include', "$k/compat/extra/android.h")

$sources_list = @(Get-ChildItem $jni -Filter *.cpp -File) + @(Get-ChildItem "$jni\src" -Filter *.cpp -File -Recurse)
$objs = @()
foreach ($srcRef in $sources_list) {
    $itemName = $srcRef.FullName.Substring($jni.Length + 1).Replace('\', '_').Replace('.cpp', '')
    $obj = "$buildOut\$itemName.o"
    if (-not (Test-Path $obj) -or (Get-Item $obj).LastWriteTime -lt $srcRef.LastWriteTime) {
        g++ @flagSet -c $srcRef.FullName -o "$buildOut\$itemName.raw.o"
        if ($LASTEXITCODE -ne 0) { throw "failed to compile $itemName" }
        objcopy "--redefine-syms=$k/compat/redirect.txt" "$buildOut\$itemName.raw.o" $obj
    }
    $objs += $obj
}
g++ -m32 -shared -o "$buildOut\libjni_latinime.dll" $objs "-L$root\output\dalvik" -lnativehelper -lcompat -lpthread
if ($LASTEXITCODE -ne 0) { throw 'failed to link libjni_latinime.dll' }
Copy-Item "$buildOut\libjni_latinime.dll" $run -Force -ErrorAction Stop
Copy-Item "$buildOut\libjni_latinime.dll" "$root\image\system\lib" -Force -ErrorAction Stop
[pscustomobject]@{ Latinime = $true; SourceFile = $objs.Count }
