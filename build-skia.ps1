$root = $PSScriptRoot
$env:PATH = "$root\tools\mingw32\bin;$env:PATH"
$buildOut = "$root\output\skia"
$run = "$root\output\run"
[void](New-Item -ItemType Directory -Force -Path $buildOut, $run)

$k = $root.Replace('\', '/')
$src = "$k/src"
$skia = "$src/skia"

$vmArgs = [IO.File]::ReadAllText("$root\src\skia\include\core\SkUserConfig.h")
if ($vmArgs -notmatch '#define SK_SUPPORT_GPU 1') { throw 'SK_SUPPORT_GPU not found in SkUserConfig.h' }
$vmArgs = $vmArgs.Replace('#define SK_SUPPORT_GPU 1', '#define SK_SUPPORT_GPU 0')
$dest = "$buildOut\SkUserConfig.h"
if (-not (Test-Path $dest) -or [IO.File]::ReadAllText($dest) -ne $vmArgs) {
    [IO.File]::WriteAllText($dest, $vmArgs)
}

function ConvertTo-Ninja([string]$file_path) {
    $file_path.Replace('\', '/').Replace(':', '$:')
}

$baseFlags = @('-m32', '-w', '-fno-delete-null-pointer-checks', '-fno-strict-aliasing', '-fwrapv', '-O2', '-msse2', '-mfpmath=sse', '-mincoming-stack-boundary=2', '-D_GNU_SOURCE', '-DHAVE_OFF64_T', '-DHAVE_PTHREADS', '-DHAVE_LITTLE_ENDIAN', '-DNDEBUG', '-Wno-error=implicit-function-declaration', '-Wno-error=int-conversion',
    "-I$k/compat/include", "-I$k/compat/extra", "-I$src/system-core/include", "-I$src/zlib/src")

$skiaFlags = @('-DANDROID', '-DSK_BUILD_FOR_ANDROID', '-DSK_BUILD_FOR_ANDROID_FRAMEWORK', '-DSK_RELEASE', '-D__BYTE_ORDER=1234', '-D__BIG_ENDIAN=4321',
    '-DANDROID_LARGE_MEMORY_DEVICE', '-DDCT_IFAST_SUPPORTED', '-DSK_USE_FREETYPE_EMBOLDEN', '-DSK_FONTHOST_FREETYPE_RUNTIME_VERSION=0x020400', '-DSK_CAN_USE_DLOPEN=0',
    '-include', "$k/compat/extra/android.h", '-include', "$k/output/skia/SkUserConfig.h")
foreach ($d in 'include/core', 'include/config', 'include/effects', 'include/gpu', 'include/images', 'include/lazy', 'include/pathops', 'include/pdf', 'include/pipe', 'include/ports', 'include/utils', 'include/xml', 'src/core', 'src/image', 'src/images', 'src/lazy', 'src/opts', 'src/sfnt', 'src/utils') {
    $skiaFlags += "-I$skia/$d"
}
$skiaFlags += '-include', 'sys/system_properties.h', "-I$skia", "-I$src/freetype/include", "-I$src/libpng", "-I$src/giflib", "-I$src/jpeg", "-I$src/webp/include", "-I$src/expat/lib", '-DXML_STATIC'

$groups = @{
    skia     = ($baseFlags + $skiaFlags)
    freetype = ($baseFlags + @('-std=gnu99', '-DFT2_BUILD_LIBRARY', '-DDARWIN_NO_CARBON', "-I$src/freetype/builds", "-I$src/freetype/include", "-I$src/libpng"))
    png      = ($baseFlags + @('-std=gnu89', "-I$src/libpng"))
    jpeg     = ($baseFlags + @('-std=gnu99', '-DUSE_ANDROID_ASHMEM', '-DAVOID_TABLES', '-DANDROID_TILE_BASED_DECODE', '-include', "$k/compat/extra/android.h", "-I$src/jpeg"))
    gif      = ($baseFlags + @('-std=gnu99', '-DHAVE_CONFIG_H', "-I$src/giflib"))
    webp     = ($baseFlags + @('-std=gnu99', "-I$src/webp", "-I$src/webp/include"))
    zlib     = ($baseFlags + @('-std=gnu99', '-include', 'unistd.h'))
}

$n = [Collections.Generic.List[string]]::new()
foreach ($g in $groups.Keys) { $n.Add("flags_$g = $($groups[$g] -join ' ')") }
foreach ($g in $groups.Keys) {
    $n.Add("rule c_$g")
    $n.Add("  command = gcc `$flags_$g -MMD -MF `$out.d -c `$in -o `$out")
    $n.Add('  depfile = $out.d')
    $n.Add('  deps = gcc')
}
$n.Add('rule cxx_skia')
$n.Add('  command = g++ $flags_skia -std=gnu++98 -fpermissive -MMD -MF $out.d -c $in -o $out')
$n.Add('  depfile = $out.d')
$n.Add('  deps = gcc')
$n.Add('rule cxx_skia_ssse3')
$n.Add('  command = g++ $flags_skia -mssse3 -std=gnu++98 -fpermissive -MMD -MF $out.d -c $in -o $out')
$n.Add('  depfile = $out.d')
$n.Add('  deps = gcc')
$n.Add('rule redirect')
$n.Add("  command = objcopy --redefine-syms=$k/compat/redirect.txt `$in `$out")
$n.Add('rule dll')
$n.Add('  command = g++ -m32 -shared -o $out @$out.rsp -L. -L../dalvik -L../binder $libs -Wl,--export-all-symbols -Wl,--out-implib,$implib')
$n.Add('  rspfile = $out.rsp')
$n.Add('  rspfile_content = $in')

$objs = [Collections.Generic.List[string]]::new()
function Add-Obj($groupName, $relative, $specialRule) {
    $itemName = "$groupName-" + ($relative -replace '[\\/]', '_' -replace '\.(cpp|c)$', '')
    $ruleName = if ($specialRule) { $specialRule } elseif ($relative -like '*.cpp') { 'cxx_skia' } else { "c_$groupName" }
    $script:n.Add("build $itemName.raw.o: $ruleName $(ConvertTo-Ninja "$root\src\$relative")")
    $script:n.Add("build $itemName.o: redirect $itemName.raw.o | $(ConvertTo-Ninja "$root\compat\redirect.txt")")
    $script:objs.Add("$itemName.o")
}

$skiaSources = Get-Content "$root\src\skia\Android.mk" |
    ForEach-Object { if ($_ -match '^\s*(src/[\w/]+\.(cpp|c))\b') { $Matches[1] } } |
    Where-Object { $_ -notmatch '(?i)(_arm|neon|SkUtilsArm|^src/gpu/|^src/pdf/|_PDF\.cpp|_Gpu\.cpp|utils/android/ashmem|Sk(BitmapProcState|BlitMask|BlitRow|BlurImage|Morphology|Utils)_opts_none)' } |
    Sort-Object -Unique
foreach ($f in $skiaSources) { Add-Obj 'skia' "skia/$f" }
foreach ($f in 'opts_check_SSE2', 'SkBitmapFilter_opts_SSE2', 'SkBitmapProcState_opts_SSE2', 'SkBlitRect_opts_SSE2', 'SkBlitRow_opts_SSE2',
    'SkBlurImage_opts_SSE2', 'SkMorphology_opts_SSE2', 'SkUtils_opts_SSE2') {
    Add-Obj 'skia' "skia/src/opts/$f.cpp"
}
Add-Obj 'skia' 'skia/src/opts/SkBitmapProcState_opts_SSSE3.cpp' 'cxx_skia_ssse3'

$ftSources = Get-Content "$root\src\freetype\Android.mk" |
    ForEach-Object { if ($_ -match '^\s*(src/[\w/]+\.c)\b') { $Matches[1] } } | Sort-Object -Unique
foreach ($f in $ftSources) { Add-Obj 'freetype' "freetype/$f" }

foreach ($f in 'png', 'pngerror', 'pngget', 'pngmem', 'pngpread', 'pngread', 'pngrio', 'pngrtran', 'pngrutil', 'pngset', 'pngtrans', 'pngwio', 'pngwrite', 'pngwtran', 'pngwutil') {
    Add-Obj 'png' "libpng/$f.c"
}
foreach ($f in 'jcapimin', 'jcapistd', 'jccoefct', 'jccolor', 'jcdctmgr', 'jchuff', 'jcinit', 'jcmainct', 'jcmarker', 'jcmaster', 'jcomapi', 'jcparam',
    'jcphuff', 'jcprepct', 'jcsample', 'jctrans', 'jdapimin', 'jdapistd', 'jdatadst', 'jdatasrc', 'jdcoefct', 'jdcolor', 'jddctmgr', 'jdhuff',
    'jdinput', 'jdmainct', 'jdmarker', 'jdmaster', 'jdmerge', 'jdphuff', 'jdpostct', 'jdsample', 'jdtrans', 'jerror', 'jfdctflt', 'jfdctfst',
    'jfdctint', 'jidctflt', 'jidctfst', 'jidctint', 'jidctred', 'jquant1', 'jquant2', 'jutils', 'jmemmgr', 'jmem-ashmem') {
    Add-Obj 'jpeg' "jpeg/$f.c"
}
foreach ($f in 'dgif_lib', 'gifalloc', 'gif_err') { Add-Obj 'gif' "giflib/$f.c" }
foreach ($d in 'dec', 'dsp', 'enc', 'utils') {
    foreach ($f in Get-ChildItem "$root\src\webp\src\$d" -Filter *.c | Where-Object { $_.Name -notmatch 'neon|cpu-features' }) {
        Add-Obj 'webp' "webp/src/$d/$($f.Name)"
    }
}
foreach ($f in 'adler32', 'compress', 'crc32', 'deflate', 'infback', 'inffast', 'inflate', 'inftrees', 'trees', 'uncompr', 'zutil') {
    Add-Obj 'zlib' "zlib/src/$f.c"
}

$expat = "$root\output\javacore\libexpat.a"
$n.Add("build libskia.dll | libskia.dll.a: dll $($objs -join ' ') $(ConvertTo-Ninja $expat)")
$n.Add('  libs = -lbinder -lcompat -lpthread')
$n.Add('  implib = libskia.dll.a')

$n.Add('rule c_plain')
$n.Add('  command = gcc -m32 -O2 -Wall -mincoming-stack-boundary=2 -MMD -MF $out.d -c $in -o $out')
$n.Add('  depfile = $out.d')
$n.Add('  deps = gcc')
$n.Add('rule exe')
$n.Add('  command = g++ -m32 -o $out $in -L. $libs')
$n.Add("build test.raw.o: cxx_skia $(ConvertTo-Ninja "$root\test\skia_test.cpp")")
$n.Add("build test.o: redirect test.raw.o | $(ConvertTo-Ninja "$root\compat\redirect.txt")")
$n.Add("build window.o: c_plain $(ConvertTo-Ninja "$root\screen\window.c")")
$n.Add("build skia_test.exe: exe test.o window.o | libskia.dll.a")
$n.Add("  libs = -lskia -L$(ConvertTo-Ninja "$root\output\dalvik") -lcompat -lpthread -lgdi32 -luser32")

[IO.File]::WriteAllLines("$buildOut\build.ninja", $n.ToArray())

$output = ninja -C $buildOut -k 0 -j 4 | ForEach-Object { "$_" }
if ($LASTEXITCODE -ne 0) { $output -match 'error:|undefined reference|^FAILED' | Select-Object -First 20; throw 'ninja build failed' }
[IO.File]::WriteAllLines("$buildOut\build_log.log", [string[]]$output)

foreach ($f in 'libskia.dll', 'skia_test.exe') {
    if (Test-Path "$buildOut\$f") { Copy-Item "$buildOut\$f" $run -Force -ErrorAction Stop }
}

[pscustomobject]@{
    Obj = $objs.Count
    libskia = Test-Path "$buildOut\libskia.dll"
    Test = Test-Path "$buildOut\skia_test.exe"
}
