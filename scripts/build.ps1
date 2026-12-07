# Build helper: imports the MSVC environment, then configures and builds with
# CMake + Ninja.
#
#   pwsh -File scripts/build.ps1                 # Release, build all
#   pwsh -File scripts/build.ps1 -BuildType Debug
#   pwsh -File scripts/build.ps1 -Target tauri_tests
#   pwsh -File scripts/build.ps1 -ConfigureOnly
#   pwsh -File scripts/build.ps1 -RunTests
param(
  [ValidateSet('Debug', 'Release', 'RelWithDebInfo', 'MinSizeRel')]
  [string]$BuildType = 'Release',
  [string]$Target = '',
  [string]$BuildDir = '',
  [switch]$ConfigureOnly,
  [switch]$RunTests,
  [switch]$Clean,
  [Parameter(ValueFromRemainingArguments = $true)]
  [string[]]$ExtraArgs
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
if (-not $BuildDir) { $BuildDir = Join-Path $root "build" }

function Import-MsvcEnvironment {
  $vswhere = "C:\Program Files (x86)\Microsoft Visual Studio\Installer\vswhere.exe"
  if (-not (Test-Path $vswhere)) { throw "vswhere.exe not found; install Visual Studio Build Tools" }
  $instance = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
  if (-not $instance) { throw "MSVC toolset not found" }
  $vcvars = Join-Path $instance "VC\Auxiliary\Build\vcvars64.bat"
  if (-not (Test-Path $vcvars)) { throw "vcvars64.bat not found at $vcvars" }

  $envLines = & cmd.exe /c "`"$vcvars`" >nul 2>&1 && set"
  foreach ($line in $envLines) {
    $idx = $line.IndexOf('=')
    if ($idx -gt 0) {
      $name = $line.Substring(0, $idx)
      $value = $line.Substring($idx + 1)
      [System.Environment]::SetEnvironmentVariable($name, $value, 'Process')
    }
  }
  Write-Host "MSVC environment: $instance" -ForegroundColor DarkGray
}

function Find-CMake {
  $candidates = @(
    "C:\Program Files\CMake\bin\cmake.exe",
    "C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
  )
  $vsCmake = Get-ChildItem "C:\Program Files (x86)\Microsoft Visual Studio\*\*\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe" -ErrorAction SilentlyContinue | Select-Object -First 1
  if ($vsCmake) { $candidates += $vsCmake.FullName }
  foreach ($candidate in $candidates) {
    if ($candidate -and (Test-Path $candidate)) { return $candidate }
  }
  $command = Get-Command cmake -ErrorAction SilentlyContinue
  if ($command) { return $command.Source }
  throw "cmake not found"
}

$cmake = Find-CMake
$ninja = (Get-Command ninja -ErrorAction SilentlyContinue).Source
if (-not $ninja) {
  $ninjaPath = "D:\SoftTools\ninja\ninja.exe"
  if (Test-Path $ninjaPath) { $ninja = $ninjaPath }
}
if ($ninja) { $env:PATH = "$(Split-Path $ninja);$env:PATH" }

Import-MsvcEnvironment

if ($Clean -and (Test-Path $BuildDir)) {
  Write-Host "Removing $BuildDir" -ForegroundColor DarkGray
  Remove-Item -Recurse -Force $BuildDir
}

$configureArgs = @(
  "-S", $root,
  "-B", $BuildDir,
  "-G", "Ninja",
  "-DCMAKE_BUILD_TYPE=$BuildType"
) + $ExtraArgs
& $cmake @configureArgs
if ($LASTEXITCODE -ne 0) { throw "cmake configure failed" }

if ($ConfigureOnly) { return }

$buildArgs = @("--build", $BuildDir, "--config", $BuildType)
if ($Target) { $buildArgs += @("--target", $Target) }
& $cmake @buildArgs
if ($LASTEXITCODE -ne 0) { throw "build failed" }

if ($RunTests) {
  & ctest --test-dir $BuildDir --output-on-failure -C $BuildType
  if ($LASTEXITCODE -ne 0) { throw "tests failed" }
}
