param(
    [ValidateSet("Debug", "Release")]
    [string]$Configuration = "Release",
    [string]$Version = ""
)

$ErrorActionPreference = "Stop"
$RootDir = Split-Path -Parent $PSScriptRoot
$AppDir = Join-Path $RootDir "app"
$SrcDir = Join-Path $RootDir "src"
$TestDir = Join-Path $RootDir "tests"
$DistDir = Join-Path $RootDir "dist"
$ObjDir = Join-Path $AppDir "obj\$Configuration"
$ViGEmDir = Join-Path $RootDir "reference\ViGEmClient"

New-Item -ItemType Directory -Force -Path $DistDir | Out-Null
New-Item -ItemType Directory -Force -Path $ObjDir | Out-Null

$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
if (-not (Test-Path $vswhere)) {
    throw "Visual Studio / Build Tools 2022 not found."
}

$vsPath = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
$vcvars = Join-Path $vsPath "VC\Auxiliary\Build\vcvars64.bat"
if (-not (Test-Path $vcvars)) {
    throw "vcvars64.bat not found at $vcvars"
}

# Locate Windows SDK headers/libs (prefer NuGet SDK if global SDK isn't installed)
$sdkPkg = Get-ChildItem "$env:USERPROFILE\.nuget\packages\microsoft.windows.sdk.cpp" -ErrorAction SilentlyContinue | Select-Object -Last 1
$sdkX64Pkg = Get-ChildItem "$env:USERPROFILE\.nuget\packages\microsoft.windows.sdk.cpp.x64" -ErrorAction SilentlyContinue | Select-Object -Last 1

$extraIncludes = ""
$extraLibs = ""
$rcExe = "rc.exe"
$rcIncludes = ""
if ($sdkPkg -and $sdkX64Pkg) {
    $incRoot = Join-Path $sdkPkg.FullName "c\Include\10.0.26100.0"
    $libRoot = Join-Path $sdkX64Pkg.FullName "c\Lib\10.0.26100.0"
    $binX64 = Join-Path $sdkPkg.FullName "c\bin\10.0.26100.0\x64\rc.exe"
    if (Test-Path $incRoot) {
        $extraIncludes = "/I`"$incRoot\um`" /I`"$incRoot\shared`" /I`"$incRoot\ucrt`""
        $extraLibs = "/LIBPATH:`"$libRoot\um\x64`" /LIBPATH:`"$libRoot\ucrt\x64`""
        $rcIncludes = "/I`"$incRoot\um`" /I`"$incRoot\shared`""
    }
    if (Test-Path $binX64) {
        $rcExe = "`"$binX64`""
    }
}

$optFlags = if ($Configuration -eq "Debug") { "/Od /Zi /MTd" } else { "/O2 /MT" }

$appVersion = $Version.Trim()
if ([string]::IsNullOrWhiteSpace($appVersion)) {
    $verFile = Join-Path $RootDir "VERSION"
    if (Test-Path $verFile) {
        $appVersion = (Get-Content $verFile -Raw).Trim()
    }
}
if ([string]::IsNullOrWhiteSpace($appVersion)) {
    $appVersion = "1.0.0"
}

$vigemInc = Join-Path $ViGEmDir "include"
$vigemSrc = Join-Path $ViGEmDir "src"
$outExe = Join-Path $DistDir "DS4BridgeApp.exe"
$testExe = Join-Path $TestDir "test_protocol.exe"

Write-Host "Building DS4BridgeApp ($Configuration|x64)..." -ForegroundColor Cyan

$cmds = @(
    "`"$vcvars`"",
    "$rcExe /nologo $rcIncludes /fo`"$ObjDir\app.res`" `"$AppDir\app.rc`"",
    "cl /nologo /c /W3 $optFlags /EHsc /DUNICODE /D_UNICODE /DWIN32_LEAN_AND_MEAN $extraIncludes /I`"$vigemInc`" /I`"$vigemSrc`" /Fo`"$ObjDir\ViGEmClient.obj`" `"$vigemSrc\ViGEmClient.cpp`"",
    "cl /nologo /c /W4 /WX $optFlags /DUNICODE /D_UNICODE $extraIncludes /I`"$SrcDir`" /Fo`"$ObjDir\Crc32.obj`" `"$SrcDir\Crc32.c`"",
    "cl /nologo /c /W4 /WX $optFlags /DUNICODE /D_UNICODE $extraIncludes /I`"$SrcDir`" /Fo`"$ObjDir\Ds4Protocol.obj`" `"$SrcDir\Ds4Protocol.c`"",
    "cl /nologo /c /W4 /WX $optFlags /DUNICODE /D_UNICODE $extraIncludes /I`"$SrcDir`" /Fo`"$ObjDir\SbcMini.obj`" `"$SrcDir\SbcMini.c`"",
    "cl /nologo /c /W4 /WX $optFlags /DUNICODE /D_UNICODE $extraIncludes /I`"$SrcDir`" /Fo`"$ObjDir\AudioDsp.obj`" `"$SrcDir\AudioDsp.c`"",
    "cl /nologo /c /W4 /WX $optFlags /DUNICODE /D_UNICODE $extraIncludes /I`"$SrcDir`" /Fo`"$ObjDir\Uac1Device.obj`" `"$SrcDir\Uac1Device.c`"",
    "cl /nologo /c /W4 /WX $optFlags /EHsc /DUNICODE /D_UNICODE /DWIN32_LEAN_AND_MEAN $extraIncludes /I`"$SrcDir`" /Fo`"$ObjDir\UsbipAudioServer.obj`" `"$SrcDir\UsbipAudioServer.cpp`"",
    "cl /nologo /c /W4 /WX $optFlags /EHsc /DUNICODE /D_UNICODE /DWIN32_LEAN_AND_MEAN $extraIncludes /I`"$SrcDir`" /Fo`"$ObjDir\InputDebugger.obj`" `"$SrcDir\InputDebugger.cpp`"",
    "cl /nologo /c /W4 /WX $optFlags /EHsc /DUNICODE /D_UNICODE /DWIN32_LEAN_AND_MEAN /DDS4BRIDGE_VERSION=$appVersion $extraIncludes /I`"$vigemInc`" /I`"$SrcDir`" /Fo`"$ObjDir\main.obj`" `"$AppDir\main.cpp`"",
    "link /nologo /SUBSYSTEM:WINDOWS /OUT:`"$outExe`" $extraLibs `"$ObjDir\app.res`" `"$ObjDir\ViGEmClient.obj`" `"$ObjDir\Crc32.obj`" `"$ObjDir\Ds4Protocol.obj`" `"$ObjDir\SbcMini.obj`" `"$ObjDir\AudioDsp.obj`" `"$ObjDir\Uac1Device.obj`" `"$ObjDir\UsbipAudioServer.obj`" `"$ObjDir\InputDebugger.obj`" `"$ObjDir\main.obj`" hid.lib setupapi.lib user32.lib gdi32.lib shell32.lib ole32.lib advapi32.lib urlmon.lib winmm.lib bthprops.lib ws2_32.lib",
    "cl /nologo /W4 /WX /MT $extraIncludes /Fo`"$ObjDir\\`" /Fe:`"$testExe`" `"$TestDir\test_protocol.c`" `"$SrcDir\Crc32.c`" `"$SrcDir\Ds4Protocol.c`" `"$SrcDir\SbcMini.c`" `"$SrcDir\AudioDsp.c`" `"$SrcDir\Uac1Device.c`"",
    "`"$testExe`""
)

$cmdLine = $cmds -join " && "
cmd /c $cmdLine
if ($LASTEXITCODE -ne 0) {
    throw "Build or tests failed with exit code $LASTEXITCODE"
}

Write-Host "Built standalone app: $outExe" -ForegroundColor Green
