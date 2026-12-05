param(
    [Parameter(Mandatory = $true)][string]$X265Source,
    [string]$Nasm,
    [ValidateSet('Visual Studio 16 2019', 'Visual Studio 17 2022')]
    [string]$Generator = 'Visual Studio 16 2019',
    [ValidateSet('v142', 'v143')][string]$Toolset = 'v142',
    [ValidatePattern('^[A-Za-z0-9][A-Za-z0-9.-]*$')][string]$BuildName = 'x265-multilib',
    [ValidateRange(1, 32)][int]$Jobs = 4
)

$ErrorActionPreference = 'Stop'
$source = Join-Path (Resolve-Path -LiteralPath $X265Source).Path 'source'
if (!(Test-Path -LiteralPath (Join-Path $source 'x265.h'))) {
    throw 'X265Source must point to the root of an x265 source tree.'
}
$workspace = Split-Path -Parent $PSScriptRoot
$build = Join-Path $workspace "builddir/$BuildName-$Toolset"
$prefix = Join-Path $build 'install'
$common = @(
    '-G', $Generator, '-A', 'x64', '-T', $Toolset,
    '-DENABLE_CLI=OFF', '-DENABLE_LIBNUMA=OFF', '-DSTATIC_LINK_CRT=OFF'
)
if ($Nasm) {
    $common += "-DNASM_EXECUTABLE=$((Resolve-Path -LiteralPath $Nasm).Path)"
}

function Invoke-X265CMake {
    param([Parameter(Mandatory = $true)][string[]]$Arguments)
    & cmake @Arguments
    if ($LASTEXITCODE -ne 0) { throw "CMake failed with exit code $LASTEXITCODE." }
}

foreach ($depth in 10, 12) {
    $variant = Join-Path $build "${depth}bit"
    $main12 = if ($depth -eq 12) { 'ON' } else { 'OFF' }
    Invoke-X265CMake (@('-S', $source, '-B', $variant) + $common + @(
        '-DENABLE_SHARED=OFF', '-DEXPORT_C_API=OFF', '-DHIGH_BIT_DEPTH=ON', "-DMAIN12=$main12"
    ))
    Invoke-X265CMake @('--build', $variant, '--config', 'Release', '--target', 'x265-static', '--parallel', "$Jobs")
}

$main = Join-Path $build '8bit'
$main10 = (Join-Path $build '10bit/Release/x265-static.lib').Replace('\', '/')
$main12 = (Join-Path $build '12bit/Release/x265-static.lib').Replace('\', '/')
Invoke-X265CMake (@('-S', $source, '-B', $main) + $common + @(
    '-DENABLE_SHARED=ON', '-DEXPORT_C_API=ON', '-DHIGH_BIT_DEPTH=OFF',
    '-DLINKED_10BIT=ON', '-DLINKED_12BIT=ON', "-DEXTRA_LIB=$main10;$main12",
    "-DCMAKE_INSTALL_PREFIX=$prefix"
))
Invoke-X265CMake @('--build', $main, '--config', 'Release', '--parallel', "$Jobs")
Invoke-X265CMake @('--install', $main, '--config', 'Release')
Write-Host "x265 multilib installation: $prefix"
