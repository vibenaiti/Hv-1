# Coleta evidencias apos BSOD/reboot para analise
$BaseDir = "C:\hvstack_v2\logs"
$Stamp = Get-Date -Format "yyyyMMdd-HHmmss"
$OutDir = "$BaseDir\post-crash-$Stamp"
New-Item -ItemType Directory -Path $OutDir -Force | Out-Null

# Ultimo minidump
$DumpDir = "C:\Windows\Minidump"
$LastDump = Get-ChildItem $DumpDir -Filter *.dmp | Sort-Object LastWriteTime -Descending | Select-Object -First 1
if ($LastDump) {
    Copy-Item $LastDump.FullName "$OutDir\$($LastDump.Name)" -Force
    $LastDump | Select-Object Name,LastWriteTime,Length | Out-File "$OutDir\dump-info.txt"
}

# Evento de bugcheck
Get-WinEvent -FilterHashtable @{LogName='System'; ID=1001} -MaxEvents 5 | Format-List * | Out-File "$OutDir\event-1001.txt"

# Eventos de kernel-power (reboots/freeze)
Get-WinEvent -FilterHashtable @{LogName='System'; ID=41,1074,1076} -MaxEvents 10 | Format-List * | Out-File "$OutDir\power-events.txt"

# Estado atual
 driverquery /V > "$OutDir\driverquery.txt"
sc query HvCorePhaseC > "$OutDir\sc-hvcore.txt"
sc query vgc > "$OutDir\sc-vgc.txt"
sc query vgk > "$OutDir\sc-vgk.txt"
bcdedit /enum all > "$OutDir\bcdedit.txt"

Write-Host "Evidencias de crash salvas em $OutDir"
