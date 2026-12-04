# Builds build\winmm.dll (the loader) and build\TTQoL.dll (the core with all feature modules), both 32-bit,
# with LLVM-MinGW (https://github.com/mstorsjo/llvm-mingw).
# Usage: .\build.ps1 -Toolchain <path to llvm-mingw folder> [-Test] [-Deploy] [-GameDir C:\Ubisoft\Ed]
#   -Test   also builds and runs the offline tests (tests\).
#   -Deploy copies TTQoL.dll into the game folder. A running game picks it up within a second
#           (hot reload); the previous core there is backed up to build\TTQoL.prev.dll.
#           The loader (winmm.dll) is never deployed by this script: changing it needs a game restart.
param(
    [Parameter(Mandatory = $true)][string]$Toolchain,
    [switch]$Test,
    [switch]$Deploy,
    [string]$GameDir = 'C:\Ubisoft\Ed'
)

$ErrorActionPreference = 'Stop'
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$cc = Join-Path $Toolchain 'bin\i686-w64-mingw32-clang.exe'
if (-not (Test-Path $cc)) { throw "compiler not found: $cc" }

$out = Join-Path $here 'build'
New-Item -ItemType Directory -Force $out | Out-Null
$inc = Join-Path $here 'include'
$loader = Join-Path $out 'winmm.dll'
$core = Join-Path $out 'TTQoL.dll'
$flags = @('-O2', '-Wall', '-Wextra', '-shared', '-s', '-static-libgcc', '-I', $inc)

& $cc @flags -I (Join-Path $here 'loader') -o $loader `
    (Join-Path $here 'loader\loader.c') `
    (Join-Path $here 'loader\winmm_stubs.S') `
    (Join-Path $here 'loader\winmm.def') `
    -luser32 -lkernel32
if ($LASTEXITCODE -ne 0) { throw "loader build failed ($LASTEXITCODE)" }

$coreSrc = @(Join-Path $here 'core\core.c') + @(Get-ChildItem (Join-Path $here 'modules') -Recurse -Filter *.c | ForEach-Object FullName)
& $cc @flags -I (Join-Path $here 'core') -o $core @coreSrc -luser32 -lkernel32
if ($LASTEXITCODE -ne 0) { throw "core build failed ($LASTEXITCODE)" }

Get-Item $loader, $core | Select-Object Name, Length

if ($Test) {
    foreach ($t in 'core_test', 'proxy_test') {
        & $cc -O2 -Wall -Wextra -I $inc -o (Join-Path $out "$t.exe") (Join-Path $here "tests\$t.c")
        if ($LASTEXITCODE -ne 0) { throw "$t build failed ($LASTEXITCODE)" }
    }
    & (Join-Path $out 'core_test.exe') $core
    if ($LASTEXITCODE -ne 0) { throw "core_test failed" }
    & (Join-Path $out 'proxy_test.exe') $loader
    if ($LASTEXITCODE -ne 0) { throw "proxy_test failed" }
}

if ($Deploy) {
    $dest = Join-Path $GameDir 'TTQoL.dll'
    if (Test-Path $dest) { Copy-Item $dest (Join-Path $out 'TTQoL.prev.dll') -Force }
    Copy-Item $core $dest -Force
    "deployed core to $dest"
}
