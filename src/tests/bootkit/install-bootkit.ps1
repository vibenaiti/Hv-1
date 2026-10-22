#Requires -RunAsAdministrator
param(
    [string]$HvCoreSysPath = "C:\Users\Administrator\Documents\kimi\tasks\2026-10-08\20-32-48-09dee133\Hv-1\src\build\out\HvCore_v2.sys",
    [string]$EfiGuardBcdId = "{076b8b15-4907-11f1-91d7-e8f3b7677998}",
    [string]$ServiceName = "HvCoreR15",
    [string]$DriverFileName = "HvCore_v2.sys"
)

$ErrorActionPreference = "Stop"

function Test-Admin {
    return ([Security.Principal.WindowsPrincipal] [Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole([Security.Principal.WindowsBuiltInRole] "Administrator")
}

if (!(Test-Admin)) {
    throw "Run as Administrator"
}

if (!(Test-Path $HvCoreSysPath)) {
    throw "HvCore .sys not found: $HvCoreSysPath"
}

$destSys = "C:\Windows\System32\drivers\$DriverFileName"

Write-Host "[*] Copying HvCore to system drivers directory..."
Copy-Item -Path $HvCoreSysPath -Destination $destSys -Force
$hash = (Get-FileHash $destSys -Algorithm SHA256).Hash
Write-Host "[+] HvCore copied. SHA256: $hash"

Write-Host "[*] Configuring EfiGuard boot sequence..."
$existing = bcdedit /enum "{fwbootmgr}" | Select-String -Pattern "bootsequence"
if ($existing -and $existing -match [regex]::Escape($EfiGuardBcdId)) {
    Write-Host "[+] Bootsequence already points to EfiGuard"
} else {
    bcdedit /set "{fwbootmgr}" bootsequence $EfiGuardBcdId | Out-Null
    Write-Host "[+] Bootsequence set to $EfiGuardBcdId"
}

Write-Host "[*] Creating boot-start service $ServiceName..."
$null = sc.exe delete $ServiceName 2>$null
$binPath = "\??\$destSys"
$null = sc.exe create $ServiceName type= kernel start= boot error= normal binPath= "$binPath" DisplayName= "HvCore Phase C Boot Driver" group= "System Bus Extender"
if ($LASTEXITCODE -ne 0) {
    throw "sc create failed"
}

# Configure service to not depend on others and ensure it starts early
$null = reg add "HKLM\SYSTEM\CurrentControlSet\Services\$ServiceName" /v Tag /t REG_DWORD /d 1 /f 2>$null

Write-Host "[+] Bootkit installation complete. Reboot to load HvCore before Vanguard."
Write-Host "[*] SHA256 of deployed driver: $hash"
