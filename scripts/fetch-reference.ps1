# Downloads the Rust Tauri sources that were used as the API reference.
#
# The checkout is not part of the repository (see .gitignore): it is large and
# only useful while porting or reviewing behavior differences.
#
#   pwsh -File scripts/fetch-reference.ps1 [-Ref dev]
param(
  [string]$Ref = 'dev',
  [string]$Destination = ''
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
if (-not $Destination) { $Destination = Join-Path $root 'reference/tauri-src' }
New-Item -ItemType Directory -Force -Path $Destination | Out-Null

$base = "https://raw.githubusercontent.com/tauri-apps/tauri/$Ref/"
$files = @(
  'crates/tauri/src/lib.rs',
  'crates/tauri/src/app.rs',
  'crates/tauri/src/manager/mod.rs',
  'crates/tauri/src/manager/webview.rs',
  'crates/tauri/src/webview/mod.rs',
  'crates/tauri/src/webview/webview_window.rs',
  'crates/tauri/src/ipc/mod.rs',
  'crates/tauri/src/ipc/command.rs',
  'crates/tauri/src/ipc/protocol.rs',
  'crates/tauri/src/ipc/format_callback.rs',
  'crates/tauri/src/ipc/channel.rs',
  'crates/tauri/src/event/mod.rs',
  'crates/tauri/src/plugin.rs',
  'crates/tauri/src/state.rs',
  'crates/tauri/src/window/mod.rs',
  'crates/tauri-utils/src/config.rs',
  'crates/tauri/scripts/core.js',
  'crates/tauri/scripts/ipc-protocol.js'
)

foreach ($file in $files) {
  $name = $file -replace '^crates/', '' -replace '/', '__'
  $target = Join-Path $Destination $name
  try {
    Invoke-WebRequest -Uri ($base + $file) -OutFile $target -TimeoutSec 60 -UseBasicParsing
    Write-Host "fetched $file"
  } catch {
    Write-Warning "failed to fetch $file : $($_.Exception.Message)"
  }
}

Write-Host "Reference sources written to $Destination"
