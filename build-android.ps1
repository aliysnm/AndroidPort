$root = $PSScriptRoot
$env:PATH = "$root\tools\mingw32\bin;$env:PATH"
$buildOut = "$root\output\android"
$run = "$root\output\run"
[void](New-Item -ItemType Directory -Force -Path $buildOut, $run)

$k = $root.Replace('\', '/')
$src = "$k/src"
$compat = "$k/compat/include"
$jni = "$root\src\frameworks-base\core\jni"

function ConvertTo-Ninja([string]$file_path) {
    $file_path.Replace('\', '/').Replace(':', '$:')
}

$common = @('-m32', '-w', '-fno-delete-null-pointer-checks', '-fno-strict-aliasing', '-fwrapv', '-mincoming-stack-boundary=2', '-D_GNU_SOURCE', '-DHAVE_OFF64_T', '-DHAVE_PTHREADS', '-DHAVE_POSIX_FILEMAP', '-DHAVE_LITTLE_ENDIAN', '-DNDEBUG', '-DANDROID_SMP=1', '-D__STDC_LIMIT_MACROS', "-I$compat", "-I$k/compat/extra",
    "-I$src/system-core/include", "-I$src/frameworks-native/include", "-I$src/frameworks-base/include", "-I$src/frameworks-base/core/jni", "-I$src/frameworks-base/native/include",
    "-I$src/libnativehelper/include", "-I$src/libnativehelper/include/nativehelper", "-I$src/safe-iop/include", "-I$src/zlib/src", "-I$src/sqlite/dist", "-I$src/sqlite/android", "-I$src/frameworks-native/opengl/include", "-I$src/libhardware/include", '-include', "$k/compat/extra/android.h")
$cxxFlags = $common + @('-O2', '-std=gnu++98', '-fpermissive')
$cFlags = $common + @('-O2', '-std=gnu99', '-Wno-error=implicit-function-declaration')

$graphics = @('-msse2', '-mfpmath=sse', '-DANDROID', '-DSK_BUILD_FOR_ANDROID', '-DSK_BUILD_FOR_ANDROID_FRAMEWORK', '-DSK_RELEASE', '-D__BYTE_ORDER=1234', '-D__BIG_ENDIAN=4321',
    '-DU_STATIC_IMPLEMENTATION', '-DUCHAR_TYPE=uint16_t', '-D_REENTRANT', '-include', "$k/output/skia/SkUserConfig.h", "-I$k/compat/extra/graphics")
foreach ($d in 'include/core', 'include/config', 'include/effects', 'include/images', 'include/lazy', 'include/pathops', 'include/pipe', 'include/ports', 'include/utils', 'include/xml', 'src/core', 'src/image', 'src/images') {
    $graphics += "-I$src/skia/$d"
}
$graphics += "-I$src/skia", "-I$src/skia/include", "-I$src/frameworks-base/core/jni/android/graphics", "-I$src/harfbuzz_ng/src", "-I$src/icu4c/common", "-I$src/icu4c/i18n",
    "-I$src/jpeg", "-I$src/giflib", "-I$src/libhardware/include", "-I$src/freetype/include"
$hb = @('-DHB_NO_MT', '-DHAVE_OT', '-DHAVE_ICU', '-DU_STATIC_IMPLEMENTATION', '-DUCHAR_TYPE=uint16_t', "-I$src/harfbuzz_ng/src", "-I$src/icu4c/common")

$n = [Collections.Generic.List[string]]::new()
$n.Add("cxxflags = $($cxxFlags -join ' ')")
$n.Add("cflags = $($cFlags -join ' ')")
$n.Add("graphics = $($graphics -join ' ')")
$n.Add("hb = $($hb -join ' ')")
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
$n.Add('  command = g++ -m32 -shared -o $out @$out.rsp -L. -L../dalvik -L../binder -L../skia -L../gui $libs -Wl,--export-all-symbols -Wl,--out-implib,$implib')
$n.Add('  rspfile = $out.rsp')
$n.Add('  rspfile_content = $in')
$n.Add('rule exe')
$n.Add('  command = g++ -m32 -o $out $in -L. -L../dalvik -L../binder -L../gui $libs')

function Add-Obj($itemName, $srcRef, $extra) {
    $ruleName = if ($srcRef -like '*.c') { 'cc' } else { 'cxx' }
    $script:n.Add("build $itemName.raw.o: $ruleName $(ConvertTo-Ninja $srcRef)")
    if ($extra) { $script:n.Add("  extra = $extra") }
    $script:n.Add("build $itemName.o: redirect $itemName.raw.o | $(ConvertTo-Ninja "$root\compat\redirect.txt")")
    "$itemName.o"
}

$records = @(
    'com_google_android_gles_jni_EGLImpl', 'com_google_android_gles_jni_GLImpl', 'android_opengl_jni_EGL14', 'android_opengl_jni_EGLExt',
    'android_opengl_jni_GLES10', 'android_opengl_jni_GLES10Ext', 'android_opengl_jni_GLES11', 'android_opengl_jni_GLES11Ext', 'android_opengl_jni_GLES20',
    'android_opengl_classes',
    'com_android_internal_os_RuntimeInit', 'android_os_SystemClock', 'android_util_Log', 'android_os_Process',
    'android_os_SystemProperties', 'android_os_Binder', 'android_os_Parcel', 'android_nio_utils',
    'android_os_MessageQueue', 'android_os_Trace',
    'android_content_AssetManager', 'android_content_StringBlock', 'android_content_XmlBlock', 'android_content_res_Configuration',
    'android_text_AndroidCharacter', 'android_text_AndroidBidi',
    'android_graphics_Graphics', 'android_graphics_Bitmap', 'android_graphics_BitmapFactory', 'android_graphics_BitmapRegionDecoder',
    'android_graphics_Camera', 'android_graphics_CreateJavaOutputStreamAdaptor', 'android_graphics_Canvas', 'android_graphics_ColorFilter',
    'android_graphics_DrawFilter', 'android_graphics_Interpolator', 'android_graphics_LayerRasterizer', 'android_graphics_MaskFilter',
    'android_graphics_Matrix', 'android_graphics_Movie', 'android_graphics_NinePatch', 'android_graphics_Paint', 'android_graphics_Path',
    'android_graphics_PathMeasure', 'android_graphics_PathEffect', 'android_graphics_Picture', 'android_graphics_PorterDuff',
    'android_graphics_Rasterizer', 'android_graphics_Region', 'android_graphics_Shader', 'android_graphics_Typeface',
    'android_graphics_Xfermode', 'android_graphics_YuvImage', 'android_net_LocalSocketImpl', 'android_os_Debug',
    'android_debug_JNITest',
    'android_util_EventLog',
    'android_util_FloatMath',
    'android_view_InputDevice',
    'android_view_KeyCharacterMap',
    'android_view_DisplayEventReceiver',
    'android_view_Surface',
    'android_view_SurfaceControl',
    'android_view_SurfaceSession',
    'android_database_CursorWindow',
    'android_database_SQLiteConnection',
    'android_database_SQLiteGlobal',
    'android_database_SQLiteDebug',
    'android_os_FileObserver',
    'android_net_TrafficStats',
    'android_os_MemoryFile',
    'android_hardware_SensorManager',
    'android_server_NetworkManagementSocketTagger',
    'android_server_Watchdog',
    'android_ddm_DdmHandleNativeHeap',
    'android_view_TextureView',
    'android_view_GraphicBuffer',
    'android_view_InputChannel',
    'android_view_InputEventReceiver',
    'android_view_InputEventSender',
    'android_view_InputQueue',
    'android_view_KeyEvent',
    'android_view_MotionEvent',
    'android_view_PointerIcon',
    'android_view_VelocityTracker',
    'android_content_res_ObbScanner',
    'android_animation_PropertyValuesHolder',
    'com_android_internal_net_NetworkStatsFactory',
    'com_android_internal_content_NativeLibraryHelper',
    'android_text_format_Time')

$textStr = [IO.File]::ReadAllText("$jni\AndroidRuntime.cpp").Replace("`r`n", "`n")
$pattern = [regex]'static const RegJNIRec gRegJNI\[\] = \{[\s\S]*?\n\};'
$matchObj = $pattern.Match($textStr)
if (-not $matchObj.Success) { throw 'gRegJNI not found in AndroidRuntime.cpp' }
$selected = [regex]::Matches($matchObj.Value, 'REG_JNI\(register_(\w+)\)') | ForEach-Object { $_.Groups[1].Value } | Where-Object { $records -contains $_ } | Select-Object -Unique
$missing = $records | Where-Object { $selected -notcontains $_ }
if ($missing) { throw "not in registration list: $($missing -join ', ')" }
$itemList = "extern int register_compat_empty(JNIEnv* env);`n`nstatic const RegJNIRec gRegJNI[] = {`n    REG_JNI(register_compat_empty),`n" + (($selected | ForEach-Object { "    REG_JNI(register_$_)," }) -join "`n") + "`n};"
$textStr = $textStr.Substring(0, $matchObj.Index) + $itemList + $textStr.Substring($matchObj.Index + $matchObj.Length)
$dest = "$buildOut\AndroidRuntime.cpp"
if (-not (Test-Path $dest) -or [IO.File]::ReadAllText($dest) -ne $textStr) {
    [IO.File]::WriteAllText($dest, $textStr)
}

function Copy-PatchedFile($srcRef, $replacements) {
    $t = [IO.File]::ReadAllText($srcRef).Replace("`r`n", "`n")
    foreach ($d in $replacements) {
        if (-not $t.Contains($d[0])) { throw "not found in ${srcRef}: $($d[0])" }
        $t = $t.Replace($d[0], $d[1])
    }
    $targetPath = "$buildOut\$(Split-Path $srcRef -Leaf)"
    if (-not (Test-Path $targetPath) -or [IO.File]::ReadAllText($targetPath) -ne $t) {
        [IO.File]::WriteAllText($targetPath, $t)
    }
    $targetPath
}

$bitmap = Copy-PatchedFile "$jni\android\graphics\Bitmap.cpp" @(
    , @("SkBitmap::Config config, jboolean isMutable) {`n    if (NULL != jColors) {", "SkBitmap::Config config, jboolean isMutable) {`n    config = static_cast<SkBitmap::Config>(static_cast<int>(config) <= 1 ? 0 : static_cast<int>(config) - 1);`n    if (NULL != jColors) {")
    , @("SkBitmap::Config dstConfig, jboolean isMutable) {`n    SkBitmap            result;", "SkBitmap::Config dstConfig, jboolean isMutable) {`n    dstConfig = static_cast<SkBitmap::Config>(static_cast<int>(dstConfig) <= 1 ? 0 : static_cast<int>(dstConfig) - 1);`n    SkBitmap            result;")
    , @('return bitmap->config();', 'return bitmap->config() == SkBitmap::kNo_Config ? 0 : static_cast<int>(bitmap->config()) + 1;')
    , @('static jboolean Bitmap_hasAlpha(', "static void Bitmap_setHasAlpha(JNIEnv* env, jobject, SkBitmap* bitmap, jboolean hasAlpha) {`n    bitmap->setAlphaType(hasAlpha ? kPremul_SkAlphaType : kOpaque_SkAlphaType);`n}`n`nstatic jboolean Bitmap_hasAlpha(")
    , @('{   "nativeSetAlphaAndPremultiplied", "(IZZ)V", (void*)Bitmap_setAlphaAndPremultiplied},', '{   "nativeSetHasAlpha", "(IZ)V", (void*)Bitmap_setHasAlpha},'))
$graphics = Copy-PatchedFile "$jni\android\graphics\Graphics.cpp" @(
    , @('if (c < 0 || c >= SkBitmap::kConfigCount) {', "c = c <= 1 ? 0 : c - 1;`n    if (c < 0 || c >= SkBitmap::kConfigCount) {"))
$binder = Copy-PatchedFile "$jni\android_util_Binder.cpp" @(
    , @('static const JNINativeMethod gBinderMethods[] = {', "static void android_os_Binder_joinThreadPool(JNIEnv* env, jobject clazz)`n{`n    IPCThreadState::self()->joinThreadPool();`n}`n`nstatic const JNINativeMethod gBinderMethods[] = {`n    { `"joinThreadPool`", `"()V`", (void*)android_os_Binder_joinThreadPool },"))

$obj = @(Add-Obj 'rt_AndroidRuntime' $dest '$graphics')
$obj += Add-Obj 'rt_android_util_Binder' $binder '$graphics'
$obj += Add-Obj 'gr_Bitmap' $bitmap '$graphics'
$obj += Add-Obj 'gr_Graphics' $graphics '$graphics'

foreach ($f in 'android_util_Log', 'android_os_Parcel', 'android_os_MessageQueue', 'android_nio_utils', 'android_os_SystemProperties',
    'android_util_AssetManager', 'android_util_XmlBlock', 'android_content_res_Configuration', 'android_text_AndroidCharacter', 'android_text_AndroidBidi') {
    $obj += Add-Obj "rt_$f" "$jni\$f.cpp" '$graphics'
}
$strings = Copy-PatchedFile "$jni\android_util_StringBlock.cpp" @(
    @('#include <stdio.h>', "#include <stdio.h>`n#include <string.h>`n#include <cutils/properties.h>"),
    @('static jstring android_content_StringBlock_nativeGetString(', @'
static jstring stamped_string(JNIEnv* env, const char* text)
{
    char stock[PROPERTY_VALUE_MAX], number[PROPERTY_VALUE_MAX], stamped[128];
    size_t length = strlen(text);
    int stockLength = property_get("ro.androidport.stock", stock, "");
    if (!stockLength || length <= (size_t) stockLength || length >= 32 || text[length - stockLength - 1] != '-'
            || strcmp(text + length - stockLength, stock) || !property_get("ro.build.display.id", number, ""))
        return NULL;
    snprintf(stamped, sizeof(stamped), "%.*s%s", (int) (length - stockLength), text, number);
    return env->NewStringUTF(stamped);
}

static jstring android_content_StringBlock_nativeGetString(
'@.Replace("`r`n", "`n").TrimEnd()),
    @(@'
    if (str8 != NULL) {
        return env->NewStringUTF(str8);
'@.Replace("`r`n", "`n"), @'
    if (str8 != NULL) {
        jstring stamped8 = stamped_string(env, str8);
        return stamped8 != NULL ? stamped8 : env->NewStringUTF(str8);
'@.Replace("`r`n", "`n")),
    @('    return env->NewString((const jchar*)str, len);', @'
    if (len > 0 && len < 32) {
        char narrow[32];
        size_t i = 0;
        for (; i < len && str[i] < 128; i++)
            narrow[i] = (char) str[i];
        if (i == len) {
            narrow[len] = 0;
            jstring stamped16 = stamped_string(env, narrow);
            if (stamped16 != NULL)
                return stamped16;
        }
    }
    return env->NewString((const jchar*)str, len);
'@.Replace("`r`n", "`n").TrimEnd())
)
$obj += Add-Obj 'rt_android_util_StringBlock' $strings '$graphics'
$obj += Add-Obj 'rt_android_os_SystemClock' "$jni\android_os_SystemClock.cpp" '-DHAVE_ANDROID_OS -DHAVE_POSIX_CLOCKS'
$obj += Add-Obj 'rt_android_os_Trace' "$jni\android_os_Trace.cpp" '-DHAVE_ANDROID_OS'
$obj += Add-Obj 'rt_android_util_Process' "$jni\android_util_Process.cpp" '-DHAVE_ANDROID_OS -DHAVE_OOM_ADJ'
$obj += Add-Obj 'rt_extras' "$root\android\extras.cpp" '-DHAVE_ANDROID_OS'
$obj += Add-Obj 'rt_JniInvocation' "$root\src\libnativehelper\JniInvocation.cpp"

foreach ($f in Get-ChildItem "$jni\android\graphics" -Filter *.cpp | Where-Object { @('SurfaceTexture', 'Bitmap', 'Graphics') -notcontains $_.BaseName }) {
    $obj += Add-Obj "gr_$($f.BaseName)" $f.FullName '$graphics'
}
foreach ($f in 'Asset', 'AssetDir', 'AssetManager', 'misc', 'ObbFile', 'ResourceTypes', 'StreamingZipInflater', 'ZipFileRO', 'ZipUtils') {
    $obj += Add-Obj "fw_$f" "$root\src\frameworks-base\libs\androidfw\$f.cpp"
}
foreach ($f in Get-Content "$root\src\harfbuzz_ng\Android.mk" | ForEach-Object { if ($_ -match '^\s*(src/[\w-]+\.cc)\b') { $Matches[1] } }) {
    $obj += Add-Obj "hb_$([IO.Path]::GetFileNameWithoutExtension($f))" "$root\src\harfbuzz_ng\$($f.Replace('/', '\'))" '$hb'
}

foreach ($f in 'android_debug_JNITest', 'android_view_TextureView', 'android_view_GraphicBuffer', 'android_util_EventLog', 'android_util_FloatMath', 'android_view_InputDevice', 'android_view_KeyCharacterMap', 'android_view_DisplayEventReceiver', 'android_view_Surface', 'android_view_SurfaceControl', 'android_view_SurfaceSession', 'android_database_CursorWindow', 'android_database_SQLiteConnection', 'android_database_SQLiteGlobal', 'android_database_SQLiteDebug', 'android_util_FileObserver', 'android_net_TrafficStats', 'android_os_MemoryFile', 'android_hardware_SensorManager', 'android_server_NetworkManagementSocketTagger', 'android_server_Watchdog', 'android_ddm_DdmHandleNativeHeap', 'android_view_InputChannel', 'android_view_InputEventReceiver', 'android_view_InputEventSender', 'android_view_InputQueue', 'android_view_KeyEvent', 'android_view_MotionEvent', 'android_view_PointerIcon', 'android_view_VelocityTracker', 'android_content_res_ObbScanner', 'android_animation_PropertyValuesHolder', 'com_android_internal_net_NetworkStatsFactory') {
    $obj += Add-Obj "sv_$f" "$jni\$f.cpp" '$graphics -DHAVE_ANDROID_OS'
}
$library = Copy-PatchedFile "$jni\com_android_internal_content_NativeLibraryHelper.cpp" @(
    @('struct stat64* st)', 'struct stat* st)'),
    @('lstat64(filePath, st)', 'stat(filePath, st)'),
    @('if (utimes(localTmpFileName, times) < 0) {', 'if (false) {'))
$obj += Add-Obj 'sv_com_android_internal_content_NativeLibraryHelper' $library '$graphics -DHAVE_ANDROID_OS'
foreach ($f in , 'CursorWindow') {
    $obj += Add-Obj "fw_$f" "$root\src\frameworks-base\libs\androidfw\$f.cpp"
}

$obj += Add-Obj 'sv_android_database_SQLiteCommon' "$jni\android_database_SQLiteCommon.cpp" '$graphics -DHAVE_ANDROID_OS'

python -I "$root\scripts\service_table.py" "$root\output\dexdump.exe" "$root\image\system\framework\framework.odex" "$buildOut\empty_table.h" android/os/SELinux android/os/UEventObserver android/view/GLES20Canvas android/view/GLES20DisplayList android/view/HardwareRenderer android/emoji/EmojiFactory android/media/ToneGenerator android/media/AudioSystem
if ($LASTEXITCODE -ne 0) { throw 'failed to generate empty table' }
$obj += Add-Obj 'rt_empty_jni' "$root\android\stub_jni.cpp" "-I$k/output/android"
$obj += Add-Obj 'rt_camera_jni' "$root\camera\camera_jni.cpp" '$graphics -DHAVE_ANDROID_OS'
$obj += Add-Obj 'rt_video_renderer' "$root\camera\video_renderer.cpp" '$graphics -DHAVE_ANDROID_OS'
$obj += Add-Obj 'sv_android_net_LocalSocketImpl' "$jni\android_net_LocalSocketImpl.cpp" '$graphics -DHAVE_ANDROID_OS'
$obj += Add-Obj 'sv_android_os_Debug' "$jni\android_os_Debug.cpp" '$graphics -DHAVE_ANDROID_OS'

$clockC = "-DALL_STATE -DSTD_INSPIRED -DTM_GMTOFF=tm_gmtoff -DTM_ZONE=tm_zone -DNOID -I$k/compat/extra/clock -include $k/compat/extra/clock/clock_names.h"
$clockCxx = "-DHAVE_TM_GMTOFF -I$k/compat/extra/clock"
foreach ($f in 'localtime', 'strftime', 'asctime') {
    $obj += Add-Obj "tz_$f" "$root\src\bionic\libc\tzcode\$f.c" $clockC
}
$obj += Add-Obj 'sv_Time' "$jni\Time.cpp" "$clockCxx"
$obj += Add-Obj 'sv_android_text_format_Time' "$jni\android_text_format_Time.cpp" "`$graphics $clockCxx"

$eglImpl = Copy-PatchedFile "$jni\com_google_android_gles_jni_EGLImpl.cpp" @(
    , @("#include <EGL/egl_display.h>`n", '')
    , @("egl_display_t* eglDisplay = get_display_nowake(dpy);`n    return eglDisplay ? eglDisplay->getRefsCount() : 0;", 'return 0;')
    , @('sp<IGraphicBufferProducer> producer(SurfaceTexture_getProducer(_env, native_window));', "sp<IGraphicBufferProducer> producer;`n    if (producer == NULL)`n        goto not_valid_surface;"))
$egl14 = Copy-PatchedFile "$jni\android_opengl_EGL14.cpp" @(
    , @('producer = android::SurfaceTexture_getProducer(_env, win);', ''))

$gles10 = Copy-PatchedFile "$jni\android_opengl_GLES10.cpp" @(
    , @('void GET(GLenum, CTYPE*)>', 'void (GL_APIENTRY *GET)(GLenum, CTYPE*)>'))
$gles11 = Copy-PatchedFile "$jni\android_opengl_GLES11.cpp" @(
    , @('void GET(GLenum, CTYPE*)>', 'void (GL_APIENTRY *GET)(GLenum, CTYPE*)>'))
$gles20 = Copy-PatchedFile "$jni\android_opengl_GLES20.cpp" @(
    , @('void GET(GLenum, CTYPE*)>', 'void (GL_APIENTRY *GET)(GLenum, CTYPE*)>'))

$glSources = [ordered]@{
    'es1' = @("$jni\com_google_android_gles_jni_GLImpl.cpp", $gles10, "$jni\android_opengl_GLES10Ext.cpp", $gles11, "$jni\android_opengl_GLES11Ext.cpp")
    'es2' = @($gles20)
    'esx' = @($eglImpl, $egl14, "$jni\android_opengl_EGLExt.cpp", "$jni\android\opengl\util.cpp")
}
$n.Add('rule glthunks')
$n.Add("  command = python -I $k/scripts/gles_thunks.py --out . --redirect $k/compat/redirect.txt --es1 `$es1 --es2 `$es2 --esx `$esx")
$n.Add('rule glnames')
$n.Add('  command = objcopy --redefine-syms=$names $in $out')
$n.Add('rule plain')
$n.Add('  command = gcc -m32 -w -O2 -c $in -o $out')
$glRaw = [ordered]@{}
foreach ($group in $glSources.Keys) {
    $glRaw[$group] = foreach ($source in $glSources[$group]) {
        $unit = "gl_$([IO.Path]::GetFileNameWithoutExtension($source))"
        $n.Add("build $unit.raw.o: cxx $(ConvertTo-Ninja $source)")
        $n.Add("  extra = `$graphics -DHAVE_ANDROID_OS -DGL_GLEXT_PROTOTYPES -DEGL_EGLEXT_PROTOTYPES -include $k/gles/egl_native.h")
        "$unit.raw.o"
    }
}
$allRaw = @($glRaw['es1']) + @($glRaw['es2']) + @($glRaw['esx'])
$n.Add("build gles_thunks.S names_es1.txt names_es2.txt names_esx.txt: glthunks $($allRaw -join ' ') | $(ConvertTo-Ninja "$root\scripts\gles_thunks.py") $(ConvertTo-Ninja "$root\compat\redirect.txt")")
foreach ($group in $glRaw.Keys) {
    $n.Add("  $group = $($glRaw[$group] -join ' ')")
}
foreach ($group in $glRaw.Keys) {
    foreach ($item in $glRaw[$group]) {
        $unit = $item.Substring(0, $item.Length - 6)
        $n.Add("build $unit.o: glnames $item | names_$group.txt")
        $n.Add("  names = names_$group.txt")
        $obj += "$unit.o"
    }
}
$n.Add('build gles_thunks.o: plain gles_thunks.S')
$n.Add("build gles_bind.o: plain $(ConvertTo-Ninja "$root\gles\gles_bind.c")")
$obj += 'gles_thunks.o', 'gles_bind.o'
$obj += Add-Obj 'gl_support' "$root\gles\gles_support.cpp" '$graphics'
$obj += Add-Obj 'gl_poly_clip' "$jni\android\opengl\poly_clip.cpp" '$graphics'
$obj += Add-Obj 'gl_etc1' "$src\sdk\emulator\opengl\host\libs\Translator\GLcommon\etc1.cpp" '$graphics'

$app = Add-Obj 'exe_app_main' "$root\src\frameworks-base\cmds\app_process\app_main.cpp" '-DHAVE_ANDROID_OS'

$icu = ConvertTo-Ninja "$root\output\javacore\libicu.a"
$n.Add("build libandroid_runtime.dll | libandroid_runtime.dll.a: dll $($obj -join ' ') $icu")
$n.Add('  libs = -L../audio -lcompataudio -L../camera -lwebcam -lskia -lgui -lsqlite -lEGL -lbinder -lnativehelper -lcompat -lpthread')
$n.Add('  implib = libandroid_runtime.dll.a')
$appBlock = Add-Obj 'exe_arg_block' "$root\android\argument_block.c"
$n.Add("build app_process.exe: exe $app $appBlock | libandroid_runtime.dll.a")
$n.Add('  libs = -Wl,--wrap=main -landroid_runtime -lbinder -lcompat -lpthread')

[IO.File]::WriteAllLines("$buildOut\build.ninja", $n.ToArray())

$output = ninja -C $buildOut -k 0 -j 4 | ForEach-Object { "$_" }
if ($LASTEXITCODE -ne 0) { $output -match 'error:|undefined reference|^FAILED' | Select-Object -First 20; throw 'ninja build failed' }
[IO.File]::WriteAllLines("$buildOut\build_log.log", [string[]]$output)

$artifacts = 'libandroid_runtime.dll', 'app_process.exe'
$succeeded = -not ($output -match '^FAILED')
foreach ($f in $artifacts) {
    if ($succeeded -and (Test-Path "$buildOut\$f")) { Copy-Item "$buildOut\$f" $run -Force -ErrorAction Stop }
}

[pscustomobject]@{
    Succeeded = $succeeded
    ErrorCount = @($output -match 'error:').Count
    UndefinedCount = @($output -match 'undefined reference').Count
}
