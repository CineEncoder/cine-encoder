# SPDX-License-Identifier: GPL-3.0-or-later
[CmdletBinding()]
param()

$ErrorActionPreference = 'Stop'
$repoRoot = Split-Path -Parent $PSScriptRoot
$output = Join-Path $repoRoot 'builddir/installers'
New-Item -ItemType Directory -Force $output | Out-Null
$archive = Join-Path $output 'CineEncoder-Android-app-source.zip'

# Read the working files so local release edits are captured. Limit the archive
# to Android project files known to Git and explicit build scripts.
$files = @(git -C $repoRoot -c core.quotePath=false ls-files --cached -- android LICENSE tools/build-android.ps1 tools/bootstrap-android.ps1)
if ($LASTEXITCODE -ne 0 -or $files.Count -eq 0) { throw 'Cannot enumerate Android sources.' }
if ($files -match '(^|/)(build|\.gradle|local\.properties|key\.properties)(/|$)|\.(jks|keystore|p12|pfx|pem|key)$') {
    throw 'Unexpected generated file or signing material is tracked in the source selection.'
}
& tar.exe -a -cf $archive -C $repoRoot -- @files
if ($LASTEXITCODE -ne 0) { throw 'Could not create the Android source archive.' }
Write-Host "Application source only: $archive"
