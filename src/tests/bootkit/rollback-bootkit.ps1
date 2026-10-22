#Requires -RunAsAdministrator
param(
    [string]$EfiGuardBcdId = "{076b8b15-4907-11f1-91d7-e8f3b7677998}",
    [string]$ServiceName = "HvCoreR15",
    [string]$DriverFileName = "HvCore_v2.sys"
)

$ErrorActionPreference = "Stop"

Write-Host "[*] Removing bootkit service..."
$null = sc.exe stop $ServiceName 2>$null
$null = sc.exe delete $ServiceName 2>$null

$destSys = "C:\Windows\System32\drivers\$DriverFileName"
if (Test-Path $destSys) {
    Remove-Item $destSys -Force
    Write-Host "[+] Removed $destSys"
}

Write-Host "[*] Clearing EfiGuard bootsequence..."
$null = bcdedit /deletevalue "{fwbootmgr}" bootsequence 2>$null

Write-Host "[+] Rollback complete. Reboot to return to normal boot."
