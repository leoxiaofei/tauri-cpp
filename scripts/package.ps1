#!/usr/bin/env pwsh
# Build installable packages for the HelloTauri example (NSIS/ZIP on Windows,
# .app on macOS, .deb on Linux). Run scripts/build.ps1 first.
param(
  [string]$BuildDir = "build",
  [string]$BuildType = "Release"
)

$ErrorActionPreference = "Stop"

$cache = Join-Path $BuildDir "CMakeCache.txt"
if (-not (Test-Path $cache)) {
  throw "No CMake cache in '$BuildDir'. Configure and build first."
}

$cpack = (Select-String -Path $cache -Pattern '^CMAKE_CPACK_COMMAND' |
  ForEach-Object { $_.Line.Split('=', 2)[1] } | Select-Object -First 1)
if (-not $cpack) { throw "cpack not found in $cache" }

Push-Location $BuildDir
try {
  & $cpack -C $BuildType
  if ($LASTEXITCODE -ne 0) { throw "cpack failed with exit code $LASTEXITCODE" }
} finally {
  Pop-Location
}

$packages = Join-Path $BuildDir "packages"
if (Test-Path $packages) {
  Get-ChildItem $packages | Select-Object Name, Length | Format-Table -AutoSize
} else {
  Write-Warning "No packages directory was produced."
}
