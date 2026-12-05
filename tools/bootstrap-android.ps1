# SPDX-License-Identifier: GPL-3.0-or-later
# Installs a local Android build environment; does not change system settings.
[CmdletBinding()]
param()

$ErrorActionPreference = 'Stop'
$repoRoot = Split-Path -Parent $PSScriptRoot
$toolsRoot = Join-Path $repoRoot 'builddir/android-tools'
New-Item -ItemType Directory -Force $toolsRoot | Out-Null

function Get-Archive([string]$Url, [string]$Name) {
    $archive = Join-Path $toolsRoot $Name
    if (!(Test-Path -LiteralPath $archive)) {
        & curl.exe --fail --location --retry 2 --connect-timeout 30 --output $archive $Url
        if ($LASTEXITCODE -ne 0) { throw "Download failed: $Url" }
    }
    return $archive
}

$jdkRoot = Join-Path $toolsRoot 'jdk'
if (!(Test-Path -LiteralPath $jdkRoot)) {
    $archive = Get-Archive 'https://api.adoptium.net/v3/binary/latest/17/ga/windows/x64/jdk/hotspot/normal/eclipse' 'jdk.zip'
    Expand-Archive -LiteralPath $archive -DestinationPath $jdkRoot
}
$jdk = Get-ChildItem -LiteralPath $jdkRoot -Directory | Select-Object -First 1
if (!$jdk -or !(Test-Path -LiteralPath (Join-Path $jdk.FullName 'bin/java.exe'))) {
    throw 'The JDK archive did not contain java.exe'
}
$env:JAVA_HOME = $jdk.FullName
$env:PATH = "$env:JAVA_HOME/bin;$env:PATH"

$gradleRoot = Join-Path $toolsRoot 'gradle-8.11.1'
if (!(Test-Path -LiteralPath $gradleRoot)) {
    $archive = Get-Archive 'https://services.gradle.org/distributions/gradle-8.11.1-bin.zip' 'gradle.zip'
    $checksumFile = Join-Path $toolsRoot 'gradle.sha256'
    & curl.exe --fail --location --output $checksumFile 'https://services.gradle.org/distributions/gradle-8.11.1-bin.zip.sha256'
    if ($LASTEXITCODE -ne 0) { throw 'Could not download the Gradle checksum' }
    $expected = (Get-Content -LiteralPath $checksumFile -Raw).Trim()
    if ((Get-FileHash -LiteralPath $archive -Algorithm SHA256).Hash -ine $expected) {
        throw 'Gradle archive checksum mismatch'
    }
    Expand-Archive -LiteralPath $archive -DestinationPath $toolsRoot
}

$commandLineRoot = Join-Path $toolsRoot 'commandline'
if (!(Test-Path -LiteralPath $commandLineRoot)) {
    $archive = Get-Archive 'https://dl.google.com/android/repository/commandlinetools-win-13114758_latest.zip' 'commandlinetools.zip'
    Expand-Archive -LiteralPath $archive -DestinationPath $commandLineRoot
}
$env:ANDROID_HOME = Join-Path $toolsRoot 'sdk'
$env:GRADLE_USER_HOME = Join-Path $toolsRoot 'gradle-user-home'
$env:ANDROID_USER_HOME = Join-Path $toolsRoot 'android-user-home'
New-Item -ItemType Directory -Force $env:ANDROID_HOME, $env:ANDROID_USER_HOME | Out-Null
$sdkManager = Join-Path $commandLineRoot 'cmdline-tools/bin/sdkmanager.bat'
& $sdkManager "--sdk_root=$env:ANDROID_HOME" 'platforms;android-36' 'build-tools;35.0.0' 'platform-tools'
if ($LASTEXITCODE -ne 0) { throw 'Android SDK installation failed' }
if (!(Test-Path -LiteralPath (Join-Path $env:ANDROID_HOME 'platforms/android-36/android.jar'))) {
    throw 'Android SDK platform was not installed. Run sdkmanager interactively to review its license.'
}

$sdkPath = $env:ANDROID_HOME.Replace('\', '/').Replace(':', '\:')
[IO.File]::WriteAllText((Join-Path $repoRoot 'android/local.properties'), "sdk.dir=$sdkPath`n")
Write-Host "Android environment ready. JAVA_HOME=$env:JAVA_HOME"
Write-Host 'Run tools/build-android.ps1 to build and test the application.'
