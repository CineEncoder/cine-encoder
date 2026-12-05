param(
    [Parameter(Mandatory = $true)][string]$FFmpegRoot,
    [ValidateSet('Debug', 'Release')][string]$Configuration = 'Release',
    [ValidateSet('x64', 'ARM64')][string]$Architecture = 'x64',
    [ValidateSet('Visual Studio 16 2019', 'Visual Studio 17 2022')]
    [string]$Generator = 'Visual Studio 16 2019',
    [ValidateSet('v142', 'v143')][string]$Toolset = 'v142',
    [ValidatePattern('^[A-Za-z0-9][A-Za-z0-9.-]*$')][string]$BuildName = 'winui',
    [string]$X265MultilibRoot,
    [switch]$SkipTests
)
$ErrorActionPreference = 'Stop'
if ($Generator -eq 'Visual Studio 16 2019' -and $Toolset -ne 'v142') {
    throw 'Visual Studio 2019 requires the v142 toolset. Use Visual Studio 2022 for v143.'
}
$source = Split-Path -Parent $PSScriptRoot
$ffmpeg = (Resolve-Path -LiteralPath $FFmpegRoot).Path
$visualStudio = if ($Generator -eq 'Visual Studio 16 2019') { '2019' } else { '2022' }
# Keep different toolchains and optional FFmpeg variants in separate build trees.
$build = Join-Path $source "builddir/$BuildName-vs$visualStudio-$Toolset-$Architecture"
if (!(Test-Path -LiteralPath (Join-Path $ffmpeg 'include/libavcodec/avcodec.h'))) { throw 'FFmpegRoot is missing development headers.' }
if (!(Test-Path -LiteralPath (Join-Path $ffmpeg 'lib/avcodec.lib'))) { throw 'FFmpegRoot is missing MSVC import libraries.' }
$x265Dll = $null
if ($X265MultilibRoot) {
    if ($Architecture -ne 'x64') { throw 'The x265 multilib build is for Windows x64.' }
    $x265 = (Resolve-Path -LiteralPath $X265MultilibRoot).Path
    $x265Dll = (Resolve-Path -LiteralPath (Join-Path $x265 'bin/libx265.dll')).Path
    if (!(Test-Path -LiteralPath (Join-Path $ffmpeg 'bin/libx265.dll') -PathType Leaf)) {
        throw 'FFmpegRoot must already use a shared libx265.dll.'
    }
    function Get-X265Api([string]$Root) {
        $header = Join-Path $Root 'include/x265_config.h'
        if (!(Test-Path -LiteralPath $header -PathType Leaf)) {
            throw "Missing $header from the matching x265 development package."
        }
        $match = Select-String -LiteralPath $header -Pattern '^\s*#define\s+X265_BUILD\s+(\d+)'
        if (!$match) { throw "Cannot determine the x265 API from $header." }
        return $match.Matches[0].Groups[1].Value
    }
    $expectedApi = Get-X265Api $ffmpeg
    $multilibApi = Get-X265Api $x265
    if ($multilibApi -ne $expectedApi) {
        throw "x265 API mismatch: FFmpeg expects $expectedApi and multilib provides $multilibApi."
    }
}
$testing = if ($SkipTests) { 'OFF' } else { 'ON' }
# Resolve FFmpeg again when reusing a build tree with a different development prefix.
& cmake -S $source -B $build -G $Generator -A $Architecture -T $Toolset -U FFMPEG_INCLUDE_DIR -U 'FFMPEG_*_LIBRARY' "-DFFMPEG_ROOT=$ffmpeg" "-DBUILD_TESTING=$testing"
if ($LASTEXITCODE -ne 0) { throw 'CMake configuration failed.' }
& cmake --build $build --config $Configuration --parallel
if ($LASTEXITCODE -ne 0) { throw 'WinUI build failed.' }
$appBin = Join-Path $build "bin/$Configuration"
if ($x265Dll) {
    Copy-Item -LiteralPath $x265Dll -Destination (Join-Path $appBin 'libx265.dll') -Force
}
if (!$SkipTests) {
    $previousPath = $env:PATH
    $previousMultilibTest = $env:CINE_TEST_X265_MULTILIB
    try {
        $env:PATH = "$(Join-Path $ffmpeg 'bin');$previousPath"
        if ($x265Dll) {
            $env:PATH = "$appBin;$env:PATH"
            $env:CINE_TEST_X265_MULTILIB = '1'
        }
        & ctest --test-dir $build -C $Configuration --output-on-failure
        if ($LASTEXITCODE -ne 0) { throw 'Tests failed.' }
    } finally {
        $env:PATH = $previousPath
        $env:CINE_TEST_X265_MULTILIB = $previousMultilibTest
    }
}
Write-Host "Application: $(Join-Path $appBin 'CineEncoder.exe')"
