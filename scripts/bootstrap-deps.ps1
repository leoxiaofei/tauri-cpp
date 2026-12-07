param(
  [string]$Root = "E:\Github\tauri-cpp"
)
$ErrorActionPreference = 'Stop'
Set-Location $Root
$repo = @{
  "third_party/yyjson"   = @("ibireme/yyjson",      "138b4a7e757426bbbaa11ca37f257ce8d8489007")
  "third_party/doctest"  = @("doctest/doctest",     "2d0a9359a60c51affe2a9bebb1be1dca47868151")
  "third_party/expected" = @("TartanLlama/expected","1770e3559f2f6ea4a5fb4f577ad22aeb30fbd8e4")
  "third_party/spdlog"   = @("gabime/spdlog",       "79524ddd08a4ec981b7fea76afd08ee05f83755d")
  "third_party/asio"     = @("chriskohlhoff/asio",  "d71c2ba8c14cc01f172439baea8caaf46492e4db")
}
$cache = Join-Path $Root ".cache\deps"
New-Item -ItemType Directory -Force -Path $cache | Out-Null
New-Item -ItemType Directory -Force -Path "third_party" | Out-Null

foreach ($dst in $repo.Keys) {
  $ownerAndName, $sha = $repo[$dst]
  $name = ($ownerAndName -split "/")[1]
  $tgz = Join-Path $cache "$name-$sha.tar.gz"
  if (-not (Test-Path $tgz) -or (Get-Item $tgz).Length -lt 1000) {
    $url = "https://codeload.github.com/$ownerAndName/tar.gz/$sha"
    Write-Host "Downloading $url"
    & curl.exe -sSL --retry 3 --max-time 600 -o $tgz $url
    if ($LASTEXITCODE -ne 0) { throw "curl failed for $url" }
  }
  Write-Host "Extracting $name -> $dst"
  if (Test-Path $dst) { Remove-Item -Recurse -Force $dst }
  New-Item -ItemType Directory -Force -Path $dst | Out-Null
  & tar.exe -xzf $tgz -C $dst --strip-components 1
  if ($LASTEXITCODE -ne 0) { throw "tar failed for $name" }
  $count = (Get-ChildItem $dst -Recurse -File | Measure-Object).Count
  Write-Host "  ok: $count files"
}
Write-Host "ALL DONE"
