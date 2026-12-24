param([string]$Tag = 'android-4.4.4_r2.0.1')

$target = Join-Path (Split-Path $PSScriptRoot) 'src'
[void](New-Item -ItemType Directory -Force -Path $target)

$repositories = @(
    @('dalvik', 'platform/dalvik', ''),
    @('libnativehelper', 'platform/libnativehelper', ''),
    @('system-core', 'platform/system/core', ''),
    @('libcore', 'platform/libcore', ''),
    @('bionic', 'platform/bionic', 'libc/kernel,libc/tzcode,libc/upstream-dlmalloc'),
    @('frameworks-base', 'platform/frameworks/base', 'cmds/app_process,cmds/system_server,core/java/android/os,core/jni,data/sounds,include,libs/androidfw,native/include,services'),
    @('frameworks-native', 'platform/frameworks/native', 'cmds/dumpsys,cmds/installd,cmds/service,cmds/servicemanager,include,libs/binder,libs/gui,libs/input,libs/ui,opengl/include,services/sensorservice,services/surfaceflinger'),
    @('libhardware', 'platform/hardware/libhardware', ''),
    @('LatinIME', 'platform/packages/inputmethods/LatinIME', ''),
    @('expat', 'platform/external/expat', ''),
    @('fdlibm', 'platform/external/fdlibm', ''),
    @('freetype', 'platform/external/freetype', ''),
    @('giflib', 'platform/external/giflib', ''),
    @('harfbuzz', 'platform/external/harfbuzz', ''),
    @('harfbuzz_ng', 'platform/external/harfbuzz_ng', ''),
    @('icu4c', 'platform/external/icu4c', ''),
    @('jpeg', 'platform/external/jpeg', ''),
    @('libpng', 'platform/external/libpng', ''),
    @('openssl', 'platform/external/openssl', ''),
    @('safe-iop', 'platform/external/safe-iop', ''),
    @('sdk', 'platform/sdk', 'emulator/opengl'),
    @('skia', 'platform/external/skia', ''),
    @('sqlite', 'platform/external/sqlite', ''),
    @('tremolo', 'platform/external/tremolo', ''),
    @('webp', 'platform/external/webp', ''),
    @('zlib', 'platform/external/zlib', '')
)

foreach ($repository in $repositories) {
    $name, $project, $paths = $repository
    $folder = Join-Path $target $name
    if (Test-Path $folder) { continue }
    $options = @('-c', 'core.autocrlf=false', 'clone', '--depth', '1', '--branch', $Tag)
    if ($paths) { $options += '--filter=blob:none', '--sparse' }
    git @options "https://android.googlesource.com/$project" $folder
    if ($LASTEXITCODE -ne 0) { throw "clone failed: $project" }
    if ($paths) {
        git -C $folder sparse-checkout set $paths.Split(',')
        if ($LASTEXITCODE -ne 0) { throw "sparse checkout failed: $project" }
    }
}
