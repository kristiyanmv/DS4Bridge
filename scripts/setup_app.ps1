param(
    [switch]$SkipAutostart,
    [switch]$SkipLaunch
)

$ErrorActionPreference = "Stop"

$isAdmin = ([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
if (-not $isAdmin) {
    throw "Please run setup_app.ps1 from an Administrator PowerShell prompt."
}

$RootDir = Split-Path -Parent $PSScriptRoot
$AppExe = Join-Path $RootDir "dist\DS4BridgeApp.exe"
if (-not (Test-Path $AppExe)) {
    throw "DS4BridgeApp.exe not found at $AppExe. Run scripts\build_app.ps1 first."
}

# 1. Install ViGEmBus and HidHide via winget if not present
$vigemDev = Get-PnpDevice -FriendlyName "*ViGEm*" -ErrorAction SilentlyContinue
if (-not $vigemDev) {
    Write-Host "Installing ViGEmBus driver..." -ForegroundColor Cyan
    winget install --id ViGEm.ViGEmBus -e --accept-source-agreements --accept-package-agreements
} else {
    Write-Host "ViGEmBus is already installed." -ForegroundColor Green
}

$hidHideCli = Get-ChildItem "C:\Program Files\Nefarius Software Solutions\HidHide" -Recurse -Filter "HidHideCLI.exe" -ErrorAction SilentlyContinue | Select-Object -First 1
if (-not $hidHideCli) {
    Write-Host "Installing HidHide..." -ForegroundColor Cyan
    winget install --id Nefarius.HidHide -e --accept-source-agreements --accept-package-agreements
    $hidHideCli = Get-ChildItem "C:\Program Files\Nefarius Software Solutions\HidHide" -Recurse -Filter "HidHideCLI.exe" -ErrorAction SilentlyContinue | Select-Object -First 1
} else {
    Write-Host "HidHide is already installed." -ForegroundColor Green
}

# 2. Configure HidHide so games don't double-read the raw Bluetooth DS4
if ($hidHideCli) {
    Write-Host "Configuring HidHide via $($hidHideCli.FullName)..." -ForegroundColor Cyan
    & $hidHideCli.FullName --app-reg "$AppExe"

    $btDs4Devs = Get-PnpDevice | Where-Object {
        $_.InstanceId -match "^HID\\\{00001124-0000-1000-8000-00805F9B34FB\}_VID&0002054C_PID&(09CC|05C4)"
    }
    foreach ($d in $btDs4Devs) {
        Write-Host "Hiding raw Bluetooth DS4 instance: $($d.InstanceId)" -ForegroundColor Cyan
        & $hidHideCli.FullName --dev-hide "$($d.InstanceId)"
    }

    & $hidHideCli.FullName --cloak-on
    Write-Host "HidHide cloaking enabled (only DS4BridgeApp.exe sees the raw BT DS4)." -ForegroundColor Green
} else {
    Write-Warning "HidHideCLI.exe not found. If HidHide was just installed, a reboot may be required before configuring cloaking."
}

# 3. Register login autostart task
if (-not $SkipAutostart) {
    $taskName = "DS4BridgeApp"
    $action = New-ScheduledTaskAction -Execute $AppExe
    $trigger = New-ScheduledTaskTrigger -AtLogOn -User "$env:USERDOMAIN\$env:USERNAME"
    $principal = New-ScheduledTaskPrincipal -UserId "$env:USERDOMAIN\$env:USERNAME" -LogonType Interactive -RunLevel Highest
    $settings = New-ScheduledTaskSettingsSet -AllowStartIfOnBatteries -DontStopIfGoingOnBatteries -ExecutionTimeLimit (New-TimeSpan -Seconds 0)
    Register-ScheduledTask -TaskName $taskName -Action $action -Trigger $trigger -Principal $principal -Settings $settings -Force | Out-Null
    Write-Host "Registered login autostart task '$taskName'." -ForegroundColor Green
}

if (-not $SkipLaunch) {
    Start-Process -FilePath $AppExe
    Write-Host "Started DS4BridgeApp.exe in the system tray." -ForegroundColor Green
}
