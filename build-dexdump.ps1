$root = $PSScriptRoot
$env:PATH = "$root\tools\mingw32\bin;$env:PATH"
$src = "$root\src"
$output = "$root\output"
$obj = "$output\obj-dexdump"
[void](New-Item -ItemType Directory -Force -Path $obj)

$append_buf = @(
    "-DHAVE_OFF64_T",
    "-I$src\dalvik",
    "-I$src\system-core\include",
    "-I$src\libnativehelper\include\nativehelper",
    "-I$src\safe-iop\include",
    "-I$src\zlib\src"
)

function Invoke-BuildStep($compiler, $flagSet, $file_ops) {
    $dest = Join-Path $obj (([IO.Path]::GetFileNameWithoutExtension($file_ops)) + '.o')
    & $compiler @flagSet -m32 -O2 -w -c $file_ops -o $dest @append_buf
    if ($LASTEXITCODE -ne 0) { throw "Failed to compile: $file_ops" }
    $dest
}

$objs = @()
foreach ($f in Get-ChildItem "$src\zlib\src" -Filter *.c) {
    $objs += Invoke-BuildStep gcc @('-std=gnu99', '-Wno-error=implicit-function-declaration') $f.FullName
}
foreach ($f in 'logd_write.c', 'fake_log_device.c') {
    $objs += Invoke-BuildStep gcc @('-std=gnu99', '-Wno-error=implicit-function-declaration', '-DFAKE_LOG_DEVICE=1') "$src\system-core\liblog\$f"
}
foreach ($f in Get-ChildItem "$src\dalvik\libdex" -Filter *.cpp) {
    $objs += Invoke-BuildStep g++ @('-std=gnu++98') $f.FullName
}
$objs += Invoke-BuildStep g++ @('-std=gnu++98', '-DNDEBUG') "$src\dalvik\dexdump\DexDump.cpp"

g++ -m32 -static -o "$output\dexdump.exe" @objs -lpthread
if ($LASTEXITCODE -ne 0) { throw "Failed to link: dexdump.exe" }
