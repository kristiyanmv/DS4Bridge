$ErrorActionPreference = "Stop"

$isAdmin = ([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
if (-not $isAdmin) {
    throw "Please run uninstall_app.ps1 from an Administrator PowerShell prompt."
}

Get-Process -Name "DS4BridgeApp" -ErrorAction SilentlyContinue | Stop-Process -Force

if (Get-ScheduledTask -TaskName "DS4BridgeApp" -ErrorAction SilentlyContinue) {
    Unregister-ScheduledTask -TaskName "DS4BridgeApp" -Confirm:$false
    Write-Host "Removed scheduled task 'DS4BridgeApp'." -ForegroundColor Green
}

$runKey = "HKCU:\Software\Microsoft\Windows\CurrentVersion\Run"
if (Get-ItemProperty -Path $runKey -Name "DS4BridgeApp" -ErrorAction SilentlyContinue) {
    Remove-ItemProperty -Path $runKey -Name "DS4BridgeApp"
    Write-Host "Removed HKCU Run startup entry 'DS4BridgeApp'." -ForegroundColor Green
}

$hidHideCli = Get-ChildItem "C:\Program Files\Nefarius Software Solutions\HidHide" -Recurse -Filter "HidHideCLI.exe" -ErrorAction SilentlyContinue | Select-Object -First 1
if ($hidHideCli) {
    & $hidHideCli.FullName --cloak-off
    Write-Host "Disabled HidHide cloaking." -ForegroundColor Green
}
