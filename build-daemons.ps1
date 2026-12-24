$root = $PSScriptRoot
$env:PATH = "$root\tools\mingw32\bin;$env:PATH"
$buildOut = "$root\output\daemons"
$run = "$root\output\run"
[void](New-Item -ItemType Directory -Force -Path $buildOut, $run)

$k = $root.Replace('\', '/')
$flagSet = @('-m32', '-w', '-O2', '-std=gnu99', '-mincoming-stack-boundary=2', '-D_GNU_SOURCE', '-DHAVE_OFF64_T', '-DHAVE_PTHREADS')
$compatFlags = @("-I$k/compat/include", "-I$k/src/system-core/include", '-include', "$k/compat/include/compat.h")

function Build-CompatTarget($itemName) {
    gcc @flagSet @compatFlags -c "$k/daemons/$itemName.c" -o "$buildOut\$itemName.raw.o"
    if ($LASTEXITCODE -ne 0) { throw "failed to compile $itemName.c" }
    objcopy "--redefine-syms=$k/compat/redirect.txt" "$buildOut\$itemName.raw.o" "$buildOut\$itemName.o"
    "$buildOut\$itemName.o"
}

function Build-Program($itemName, $objs) {
    g++ -m32 -o "$buildOut\$itemName.exe" @objs "-L$root\output\dalvik" -lcompat -lpthread
    $retVal = ($LASTEXITCODE -eq 0) -and (Test-Path "$buildOut\$itemName.exe")
    if ($retVal) { Copy-Item "$buildOut\$itemName.exe" $run -Force -ErrorAction Stop }
    $retVal
}

$daemons = Build-Program 'installd' @(Build-CompatTarget 'installd')

gcc @flagSet -c "$k/daemons/spawn_process.c" -o "$buildOut\spawn_process.o"
if ($LASTEXITCODE -ne 0) { throw 'failed to compile spawn_process.c' }
$zygote = Build-Program 'zygote' @((Build-CompatTarget 'zygote'), "$buildOut\spawn_process.o")

$modem = Build-Program 'modemd' @(Build-CompatTarget 'modemd')

[pscustomobject]@{ Installd = $daemons; Zygote = $zygote; Modemd = $modem }
