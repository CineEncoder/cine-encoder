# SPDX-License-Identifier: GPL-3.0-or-later
[CmdletBinding()]
param([switch]$SkipChecks, [switch]$Clean, [switch]$Release)

$ErrorActionPreference = 'Stop'
$repoRoot = Split-Path -Parent $PSScriptRoot
$toolsRoot = Join-Path $repoRoot 'builddir/android-tools'
$jdkRoot = Join-Path $toolsRoot 'jdk'
if (!$env:JAVA_HOME -and (Test-Path -LiteralPath $jdkRoot)) {
    $env:JAVA_HOME = (Get-ChildItem -LiteralPath $jdkRoot -Directory | Select-Object -First 1).FullName
}
if (!$env:JAVA_HOME) { throw 'Install JDK 17 or run tools/bootstrap-android.ps1 first.' }
$env:PATH = "$env:JAVA_HOME/bin;$env:PATH"
if (!$env:ANDROID_HOME -and (Test-Path -LiteralPath (Join-Path $toolsRoot 'sdk'))) {
    $env:ANDROID_HOME = Join-Path $toolsRoot 'sdk'
}
$env:GRADLE_USER_HOME = Join-Path $toolsRoot 'gradle-user-home'
$env:ANDROID_USER_HOME = Join-Path $toolsRoot 'android-user-home'
New-Item -ItemType Directory -Force $env:ANDROID_USER_HOME | Out-Null
$localGradle = Join-Path $toolsRoot 'gradle-8.11.1/bin/gradle.bat'
$gradle = if (Test-Path -LiteralPath $localGradle) { $localGradle } else { Join-Path $repoRoot 'android/gradlew.bat' }
if ($Release) {
    foreach ($name in 'CINE_ANDROID_KEYSTORE', 'CINE_ANDROID_STORE_PASSWORD', 'CINE_ANDROID_KEY_ALIAS', 'CINE_ANDROID_KEY_PASSWORD') {
        if ([string]::IsNullOrWhiteSpace([Environment]::GetEnvironmentVariable($name))) {
            throw "Set $name before building a signed release."
        }
    }
    $env:CINE_ANDROID_KEYSTORE = (Resolve-Path -LiteralPath $env:CINE_ANDROID_KEYSTORE).ProviderPath
    $tasks = @('bundleRelease')
    if (!$SkipChecks) { $tasks += @('testDebugUnitTest', 'lintRelease') }
} else {
    $tasks = @('assembleDebug')
    if (!$SkipChecks) { $tasks += @('testDebugUnitTest', 'lintDebug') }
}
if ($Clean) {
    $buildOutput = [IO.Path]::GetFullPath((Join-Path $repoRoot 'android/app/build'))
    if (!$buildOutput.StartsWith($repoRoot + [IO.Path]::DirectorySeparatorChar, [StringComparison]::OrdinalIgnoreCase)) {
        throw 'Build output must remain inside the repository.'
    }
    $tasks = @(':app:clean') + $tasks
}
& $gradle --no-daemon --console=plain -p (Join-Path $repoRoot 'android') @tasks
if ($LASTEXITCODE -ne 0) { throw 'Android build failed' }
$installerRoot = Join-Path $repoRoot 'builddir/installers'
New-Item -ItemType Directory -Force $installerRoot | Out-Null
if ($Release) {
    $bundle = Join-Path $repoRoot 'android/app/build/outputs/bundle/release/app-release.aab'
    & (Join-Path $env:JAVA_HOME 'bin/jarsigner.exe') -verify $bundle
    if ($LASTEXITCODE -ne 0) { throw 'Could not verify the AAB signature.' }
    Copy-Item -LiteralPath $bundle -Destination (Join-Path $installerRoot 'CineEncoder-Android-release.aab')
    Write-Host 'AAB: builddir/installers/CineEncoder-Android-release.aab'
    return
}
Copy-Item -LiteralPath (Join-Path $repoRoot 'android/app/build/outputs/apk/debug/app-debug.apk') -Destination (Join-Path $installerRoot 'CineEncoder-Android-debug.apk')
Write-Host 'APK: builddir/installers/CineEncoder-Android-debug.apk'
