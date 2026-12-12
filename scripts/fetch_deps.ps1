# Downloads third-party headers into third_party/ (git-ignored):
#   fmt 11.2.0            header-only use (FMT_HEADER_ONLY)
#   nlohmann/json 3.11.3  single header
#   preloader-android     public headers at a pinned commit (Android backend only)
# libpreloader.so is NOT needed at build time: the Android backend binds the
# few pl::memory functions it uses with dlsym at runtime.
param(
    [string]$Proxy = ""
)
$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
$tp = Join-Path $root "third_party"
$dl = Join-Path $tp "_downloads"
New-Item -ItemType Directory -Force $dl | Out-Null

$PreloaderCommit = "cc08b40a31471d3e2dedb267f5f17b28da2b0604"

function Get-File([string]$Url, [string]$Out) {
    if (Test-Path $Out) { return }
    $curlArgs = @("-sSL", "--ssl-no-revoke", "-m", "300", "-o", $Out)
    if ($Proxy) { $curlArgs += @("-x", $Proxy) }
    & curl.exe @curlArgs $Url
    if ($LASTEXITCODE -ne 0) { Remove-Item -ErrorAction SilentlyContinue $Out; throw "download failed: $Url" }
}

# fmt
Get-File "https://codeload.github.com/fmtlib/fmt/zip/refs/tags/11.2.0" (Join-Path $dl "fmt-11.2.0.zip")
if (-not (Test-Path (Join-Path $tp "fmt/include/fmt/format.h"))) {
    $tmp = Join-Path $dl "fmt"
    Expand-Archive -Force (Join-Path $dl "fmt-11.2.0.zip") $tmp
    New-Item -ItemType Directory -Force (Join-Path $tp "fmt") | Out-Null
    Copy-Item -Recurse -Force (Join-Path $tmp "fmt-11.2.0/include") (Join-Path $tp "fmt/")
    Copy-Item -Force (Join-Path $tmp "fmt-11.2.0/LICENSE") (Join-Path $tp "fmt/LICENSE")
}

# nlohmann/json
$jsonDir = Join-Path $tp "nlohmann_json/include/nlohmann"
New-Item -ItemType Directory -Force $jsonDir | Out-Null
Get-File "https://github.com/nlohmann/json/releases/download/v3.11.3/json.hpp" (Join-Path $jsonDir "json.hpp")

# preloader-android headers
Get-File "https://codeload.github.com/LiteLDev/preloader-android/zip/$PreloaderCommit" (Join-Path $dl "preloader.zip")
if (-not (Test-Path (Join-Path $tp "preloader/include/pl/Mod.hpp"))) {
    $tmp = Join-Path $dl "preloader"
    Expand-Archive -Force (Join-Path $dl "preloader.zip") $tmp
    New-Item -ItemType Directory -Force (Join-Path $tp "preloader") | Out-Null
    Copy-Item -Recurse -Force (Join-Path $tmp "preloader-android-$PreloaderCommit/include") (Join-Path $tp "preloader/")
}

Write-Host "third_party ready at $tp"
