param(
    [ValidateSet("Debug", "Release")]
    [string]$Configuration = "Release",
    [switch]$SkipAppBuild
)

$ErrorActionPreference = "Stop"
$RootDir = Split-Path -Parent $PSScriptRoot
$ToolsWix = Join-Path $RootDir "tools\wix"
$InstallerDir = Join-Path $RootDir "installer"
$AssetsDir = Join-Path $RootDir "assets"
$RedistDir = Join-Path $InstallerDir "redist"
$DistDir = Join-Path $RootDir "dist"
$ObjDir = Join-Path $InstallerDir "obj\$Configuration"

New-Item -ItemType Directory -Force -Path $ToolsWix | Out-Null
New-Item -ItemType Directory -Force -Path $RedistDir | Out-Null
New-Item -ItemType Directory -Force -Path $DistDir | Out-Null
New-Item -ItemType Directory -Force -Path $ObjDir | Out-Null

if (-not $SkipAppBuild) {
    & (Join-Path $PSScriptRoot "build_app.ps1") -Configuration $Configuration
}

$appExe = Join-Path $DistDir "DS4BridgeApp.exe"
if (-not (Test-Path $appExe)) {
    throw "DS4BridgeApp.exe not found at $appExe."
}

# 1. Download portable WiX 3.14.1 binaries if not cached
$candle = Join-Path $ToolsWix "candle.exe"
$light = Join-Path $ToolsWix "light.exe"
if (-not (Test-Path $candle) -or -not (Test-Path $light)) {
    $wixZip = Join-Path $env:TEMP "wix314-binaries.zip"
    $wixUrl = "https://github.com/wixtoolset/wix3/releases/download/wix3141rtm/wix314-binaries.zip"
    Write-Host "Downloading portable WiX 3.14.1 binaries..." -ForegroundColor Cyan
    Invoke-WebRequest -UseBasicParsing -Uri $wixUrl -OutFile $wixZip
    Expand-Archive -Path $wixZip -DestinationPath $ToolsWix -Force
    Remove-Item $wixZip -ErrorAction SilentlyContinue
}

# 2. Download official signed ViGEmBus and HidHide installers if not cached
$vigemExe = Join-Path $RedistDir "ViGEmBus_1.22.0_x64_x86_arm64.exe"
if (-not (Test-Path $vigemExe)) {
    $vigemUrl = "https://github.com/nefarius/ViGEmBus/releases/download/v1.22.0/ViGEmBus_1.22.0_x64_x86_arm64.exe"
    Write-Host "Downloading ViGEmBus 1.22.0 installer..." -ForegroundColor Cyan
    Invoke-WebRequest -UseBasicParsing -Uri $vigemUrl -OutFile $vigemExe
}

$hidhideExe = Join-Path $RedistDir "HidHide_1.5.230_x64.exe"
if (-not (Test-Path $hidhideExe)) {
    $hidhideUrl = "https://github.com/nefarius/HidHide/releases/download/v1.5.230.0/HidHide_1.5.230_x64.exe"
    Write-Host "Downloading HidHide 1.5.230 installer..." -ForegroundColor Cyan
    Invoke-WebRequest -UseBasicParsing -Uri $hidhideUrl -OutFile $hidhideExe
}

# 3. Compile and link DS4Bridge.msi
$wxsPath = Join-Path $InstallerDir "DS4Bridge.wxs"
$wixobjPath = Join-Path $ObjDir "DS4Bridge.wixobj"
$msiOut = Join-Path $DistDir "DS4Bridge.msi"

Write-Host "Compiling WiX source..." -ForegroundColor Cyan
& $candle -nologo -arch x64 `
    -dDistDir="$DistDir" `
    -dRedistDir="$RedistDir" `
    -dInstallerDir="$InstallerDir" `
    -dAssetsDir="$AssetsDir" `
    -ext (Join-Path $ToolsWix "WixUtilExtension.dll") `
    -out $wixobjPath `
    $wxsPath
if ($LASTEXITCODE -ne 0) {
    throw "candle.exe failed with exit code $LASTEXITCODE"
}

Write-Host "Linking DS4Bridge.msi..." -ForegroundColor Cyan
& $light -nologo `
    -ext (Join-Path $ToolsWix "WixUIExtension.dll") `
    -ext (Join-Path $ToolsWix "WixUtilExtension.dll") `
    -cultures:en-us `
    -out $msiOut `
    $wixobjPath
if ($LASTEXITCODE -ne 0) {
    throw "light.exe failed with exit code $LASTEXITCODE"
}

Write-Host "Created MSI installer: $msiOut" -ForegroundColor Green
