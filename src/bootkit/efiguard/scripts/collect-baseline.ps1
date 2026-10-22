# Coleta baseline antes de testes de risco
$BaseDir = "C:\hvstack_v2\logs"
$Stamp = Get-Date -Format "yyyyMMdd-HHmmss"
$OutDir = "$BaseDir\baseline-$Stamp"
New-Item -ItemType Directory -Path $OutDir -Force | Out-Null

 driverquery /V > "$OutDir\driverquery.txt"
sc query HvCorePhaseC > "$OutDir\sc-hvcore.txt"
sc query vgc > "$OutDir\sc-vgc.txt"
sc query vgk > "$OutDir\sc-vgk.txt"
bcdedit /enum all > "$OutDir\bcdedit.txt"
Get-WindowsOptionalFeature -Online | Select-Object FeatureName,State > "$OutDir\optional-features.txt"
reg query "HKLM\SYSTEM\CurrentControlSet\Control\SecureBoot\State" /v UEFISecureBootEnabled > "$OutDir\secureboot.txt" 2>$null

Write-Host "Baseline salvo em $OutDir"
