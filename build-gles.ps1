$root = $PSScriptRoot
$env:PATH = "$root\tools\mingw32\bin;$env:PATH"
$buildOut = "$root\output\gles"
$run = "$root\output\run"
[void](New-Item -ItemType Directory -Force -Path $buildOut, "$buildOut\EGL", $run)

$k = $root.Replace('\', '/')
$src = "$k/src"
$emulator = "$src/sdk/emulator/opengl"
$translator = "$emulator/host/libs/Translator"

function Write-Changed($path, $text) {
    if (-not (Test-Path $path) -or [IO.File]::ReadAllText($path) -ne $text) {
        [IO.File]::WriteAllText($path, $text)
    }
}

$patches = @{
    'EglOsApi.h' = @(
        , @('EGLNativeSurfaceType createWindowSurface(EGLNativeWindowType wnd);', 'EGLNativeSurfaceType createWindowSurface(EGLNativeInternalDisplayType dpy,EglConfig* cfg,EGLNativeWindowType wnd,unsigned int width,unsigned int height);'))
    'EglWindowSurface.cpp' = @(
        , @('m_native = EglOS::createWindowSurface(win);', 'm_native = EglOS::createWindowSurface(dpy->nativeType(),config,win,width,height);'))
    'EglDisplay.cpp' = @(
        , @("m_configs.sort(compareEglConfigsPtrs);`n`n    EGLConfig match;", @'
int opaqueId = 0;
    ConfigsList opaque;
    for(ConfigsList::iterator it = m_configs.begin(); it != m_configs.end(); it++) {
        EGLint id = 0;
        (*it)->getConfAttrib(EGL_CONFIG_ID, &id);
        if(id > opaqueId) opaqueId = id;
    }
    for(ConfigsList::iterator it = m_configs.begin(); it != m_configs.end(); it++) {
        EGLint red = 0, alpha = 0;
        (*it)->getConfAttrib(EGL_RED_SIZE, &red);
        (*it)->getConfAttrib(EGL_ALPHA_SIZE, &alpha);
        if(red == 8 && alpha == 8)
            opaque.push_back(new EglConfig(**it, ++opaqueId, 8, 8, 8, 0));
    }
    m_configs.insert(m_configs.end(), opaque.begin(), opaque.end());
    m_configs.sort(compareEglConfigsPtrs);

    EGLConfig match;
'@))
    'EglImp.cpp' = @(
        @("EGLAPI EGLBoolean EGLAPIENTRY eglInitialize(", "static int s_displayRefs = 0;`n`nEGLAPI EGLBoolean EGLAPIENTRY eglInitialize("),
        @("dpy->initialize(renderableType);`n", "dpy->initialize(renderableType);`n    __sync_add_and_fetch(&s_displayRefs, 1);`n"),
        @("    dpy->terminate();`n", "    if(__sync_sub_and_fetch(&s_displayRefs, 1) <= 0) {`n        s_displayRefs = 0;`n        dpy->terminate();`n    }`n"),
        @('EMUGL_LIBNAME("GLES_CM_translator")', '"libGLES_CM_translator"'),
        @('EMUGL_LIBNAME("GLES_V2_translator")', '"libGLES_V2_translator"'),
        @("SurfacePtr wSurface(new EglWindowSurface(dpy, win,cfg,width,height));`n    if(!wSurface.Ptr()) {", "SurfacePtr wSurface(new EglWindowSurface(dpy, win,cfg,width,height));`n    if(!wSurface.Ptr() || !wSurface.Ptr()->native()) {"))
    'EglWindowsApi.cpp' = @(
        @("EGLNativeContextType createContext(EGLNativeInternalDisplayType display,EglConfig* cfg,EGLNativeContextType sharedContext) {`n", "EGLNativeContextType createContext(EGLNativeInternalDisplayType display,EglConfig* cfg,EGLNativeContextType sharedContext) {`n    DriverGuard guard;`n"),
        @("bool destroyContext(EGLNativeInternalDisplayType dpy,EGLNativeContextType ctx) {`n", "bool destroyContext(EGLNativeInternalDisplayType dpy,EGLNativeContextType ctx) {`n    DriverGuard guard;`n"),
        @("bool makeCurrent(EGLNativeInternalDisplayType display,EglSurface* read,EglSurface* draw,EGLNativeContextType ctx) {`n", "bool makeCurrent(EGLNativeInternalDisplayType display,EglSurface* read,EglSurface* draw,EGLNativeContextType ctx) {`n    DriverGuard guard;`n"),
        @("EGLNativeSurfaceType createPbufferSurface(EGLNativeInternalDisplayType display,EglConfig* cfg,EglPbufferSurface* pbSurface) {`n", "EGLNativeSurfaceType createPbufferSurface(EGLNativeInternalDisplayType display,EglConfig* cfg,EglPbufferSurface* pbSurface) {`n    DriverGuard guard;`n"),
        @("bool releasePbuffer(EGLNativeInternalDisplayType display,EGLNativeSurfaceType pb) {`n", "bool releasePbuffer(EGLNativeInternalDisplayType display,EGLNativeSurfaceType pb) {`n    DriverGuard guard;`n"),
        @("void queryConfigs(EGLNativeInternalDisplayType display,int renderableType,ConfigsList& listOut) {`n", "void queryConfigs(EGLNativeInternalDisplayType display,int renderableType,ConfigsList& listOut) {`n    DriverGuard guard;`n"),
        @("#include <stdio.h>`n", @'
#include <stdio.h>
#include "egl_present.h"

static struct DriverMutex {
    CRITICAL_SECTION section;
    DriverMutex() { InitializeCriticalSection(&section); }
} s_driver;

struct DriverGuard {
    DriverGuard() { EnterCriticalSection(&s_driver.section); }
    ~DriverGuard() { LeaveCriticalSection(&s_driver.section); }
};

'@),
        @("    explicit SrfcInfo(HBITMAP bmap);`n", "    explicit SrfcInfo(HBITMAP bmap);`n    SrfcInfo(HPBUFFERARB pb,HWND window,HDC device,int format,int width,int height);`n    void present();`n"),
        @("    SurfaceType m_type;`n};", "    SurfaceType m_type;`n    bool        m_android = false;`n    HDC         m_device = NULL;`n    int         m_format = 0;`n    int         m_width = 0;`n    int         m_height = 0;`n    EglPresent  m_present = {};`n};"),
        @("SrfcInfo::~SrfcInfo(){`n    if(m_type == WINDOW){", @'
SrfcInfo::SrfcInfo(HPBUFFERARB pb,HWND window,HDC device,int format,int width,int height):m_hwnd(window),
                                   m_pb(pb),
                                   m_bmap(NULL),
                                   m_type(WINDOW){
    m_android = true;
    m_device = device;
    m_format = format;
    m_width = width;
    m_height = height;
    m_hdc = s_wglExtProcs->wglGetPbufferDCARB(pb);
    android_window_acquire(window);
}

void SrfcInfo::present(){
    int width = 0, height = 0;
    egl_present(&m_present,m_hwnd,m_width,m_height);
    if(android_window_size(m_hwnd,&width,&height) && (width != m_width || height != m_height)){
        DriverGuard guard;
        int attribs[] = {0};
        HPBUFFERARB pb = s_wglExtProcs->wglCreatePbufferARB(m_device,m_format,width,height,attribs);
        HDC dc = pb ? s_wglExtProcs->wglGetPbufferDCARB(pb) : NULL;
        if(dc && wglMakeCurrent(dc,wglGetCurrentContext())){
            s_wglExtProcs->wglReleasePbufferDCARB(m_pb,m_hdc);
            s_wglExtProcs->wglDestroyPbufferARB(m_pb);
            m_pb = pb;
            m_hdc = dc;
            m_width = width;
            m_height = height;
        }
    }
}

SrfcInfo::~SrfcInfo(){
    if(m_android){
        DriverGuard guard;
        s_wglExtProcs->wglReleasePbufferDCARB(m_pb,m_hdc);
        s_wglExtProcs->wglDestroyPbufferARB(m_pb);
        android_window_release(m_hwnd);
        egl_present_free(&m_present);
    } else if(m_type == WINDOW){
'@),
        @('if(a != true) return false;', 'if(a != true) return 0;'),
        @('return IsWindow(win);', 'return android_window_valid(win) != 0;'),
        @("   RECT r;`n   if(!GetClientRect(win,&r)) return false;`n   *width  = r.right  - r.left;`n   *height = r.bottom - r.top;`n   HDC dc = GetDC(win);`n   EGLNativePixelFormatType nativeConfig = cfg->nativeConfig();`n   bool ret = SetPixelFormat(dc,cfg->nativeId(),&nativeConfig);`n   DeleteDC(dc);`n   return ret;", "   int w = 0, h = 0;`n   if(!android_window_size(win,&w,&h)) return false;`n   *width = w;`n   *height = h;`n   return true;"),
        @("EGLNativeSurfaceType createWindowSurface(EGLNativeWindowType wnd){`n    return new SrfcInfo(wnd);", "EGLNativeSurfaceType createWindowSurface(EGLNativeInternalDisplayType display,EglConfig* cfg,EGLNativeWindowType wnd,unsigned int width,unsigned int height){`n    DriverGuard guard;`n    HDC device = getDummyDC(display,cfg->nativeId());`n    int attribs[] = {0};`n    HPBUFFERARB pb = s_wglExtProcs->wglCreatePbufferARB ? s_wglExtProcs->wglCreatePbufferARB(device,cfg->nativeId(),width,height,attribs) : NULL;`n    return pb ? new SrfcInfo(pb,wnd,device,cfg->nativeId(),width,height) : NULL;"),
        @('if(srfc && !SwapBuffers(srfc->getDC())) {', "if(srfc) {`n        srfc->present();`n        return;`n    }`n    if(!srfc) {"),
        @('if(window)  supportedSurfaces |= EGL_WINDOW_BIT;', 'if(window && pbuffer)  supportedSurfaces |= EGL_WINDOW_BIT;'))
}

foreach ($file in Get-ChildItem "$translator/EGL" -File | Where-Object { $_.Extension -in '.cpp', '.h', '.in' -and $_.Name -notmatch 'X11|Mac' }) {
    $text = [IO.File]::ReadAllText($file.FullName).Replace("`r`n", "`n")
    foreach ($pair in $patches[$file.Name]) {
        if (-not $pair) { continue }
        $from = $pair[0].Replace("`r`n", "`n")
        if (-not $text.Contains($from)) { throw "not found in $($file.Name): $from" }
        $text = $text.Replace($from, $pair[1].Replace("`r`n", "`n"))
    }
    Write-Changed "$buildOut\EGL\$($file.Name)" $text
}

$include = "-I$translator/include -I$emulator/shared -I$src/system-core/include -I$src/frameworks-native/opengl/include -I$k/gles"
$exports = '-DEGLAPI=__declspec(dllexport) -DGL_API=__declspec(dllexport) -DGL_APICALL=__declspec(dllexport)'
$n = [Collections.Generic.List[string]]::new()
$n.Add("cxxflags = -m32 -w -O2 -msse2 -std=gnu++11 -fpermissive -DHAVE_PTHREADS -DANDROID_SMP=1 -DWITH_GLES2 $exports $include")
$n.Add("cflags = -m32 -w -O2 -std=gnu99 -DHAVE_PTHREADS -DANDROID_SMP=1")
$n.Add('rule cxx')
$n.Add('  command = g++ $cxxflags $extra -MMD -MF $out.d -c $in -o $out')
$n.Add('  depfile = $out.d')
$n.Add('  deps = gcc')
$n.Add('rule cc')
$n.Add('  command = gcc $cflags $extra -MMD -MF $out.d -c $in -o $out')
$n.Add('  depfile = $out.d')
$n.Add('  deps = gcc')
$n.Add('rule dll')
$n.Add('  command = g++ -m32 -shared -static-libgcc -static-libstdc++ -o $out $in -Wl,--kill-at -lopengl32 -lgdi32 -luser32 -lpthread')

function Add-Unit($name, $source, $extra) {
    $rule = if ($source -like '*.c') { 'cc' } else { 'cxx' }
    $script:n.Add("build $name.o: $rule $($source.Replace(':', '$:'))")
    if ($extra) { $script:n.Add("  extra = $extra") }
    "$name.o"
}

$common = @()
foreach ($f in 'GLDispatch', 'DummyGLfuncs', 'GLutils', 'GLEScontext', 'GLESvalidate', 'GLESpointer', 'GLESbuffer', 'RangeManip', 'TextureUtils', 'PaletteTexture', 'etc1', 'objectNameManager', 'FramebufferData') {
    $common += Add-Unit "common_$f" "$translator/GLcommon/$f.cpp" "-I$translator/GLcommon"
}
$common += Add-Unit 'os_library' "$emulator/shared/OpenglOsUtils/osDynLibrary.cpp"
$common += Add-Unit 'cutils_threads' "$src/system-core/libcutils/threads.c" "-I$src/system-core/include"
$common += Add-Unit 'cutils_atomic' "$src/system-core/libcutils/atomic.c" "-I$src/system-core/include"

$egl = @()
foreach ($f in Get-ChildItem "$buildOut\EGL" -Filter *.cpp) {
    $egl += Add-Unit "egl_$($f.BaseName)" "$k/output/gles/EGL/$($f.Name)" "-I$k/output/gles/EGL"
}
$egl += Add-Unit 'egl_present' "$k/gles/egl_present.cpp"
$egl += Add-Unit 'egl_window' "$k/gles/android_window.c" "-I$src/system-core/include -I$src/frameworks-native/include -I$k/gles"

$sources = @{
    'CM' = 'GLEScmImp', 'GLEScmUtils', 'GLEScmContext', 'GLEScmValidate'
    'V2' = 'GLESv2Imp', 'GLESv2Context', 'GLESv2Validate', 'ShaderParser', 'ProgramData'
}
$versions = @{}
foreach ($set in 'CM', 'V2') {
    $units = @()
    foreach ($f in $sources[$set]) {
        $units += Add-Unit "gles_$($set)_$f" "$translator/GLES_$set/$f.cpp" "-I$translator/GLES_$set"
    }
    $versions[$set] = $units
}

$n.Add("build libEGL_translator.dll: dll $(($egl + $common) -join ' ')")
$n.Add("build libGLES_CM_translator.dll: dll $(($versions['CM'] + $common) -join ' ')")
$n.Add("build libGLES_V2_translator.dll: dll $(($versions['V2'] + $common) -join ' ')")
[IO.File]::WriteAllLines("$buildOut\build.ninja", $n.ToArray())

$output = ninja -C $buildOut -k 0 -j 4 | ForEach-Object { "$_" }
$failed = $LASTEXITCODE
$output | Select-String -Pattern 'error:|FAILED|undefined reference' | Select-Object -First 30 | ForEach-Object Line
if ($failed) { exit 1 }
foreach ($f in 'libEGL_translator.dll', 'libGLES_CM_translator.dll', 'libGLES_V2_translator.dll') {
    Copy-Item "$buildOut\$f" $run -Force -ErrorAction Stop
}
