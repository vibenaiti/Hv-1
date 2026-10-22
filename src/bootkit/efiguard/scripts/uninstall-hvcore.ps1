# Remove HvCore_v2.sys
$ErrorActionPreference = "SilentlyContinue"
$SvcName = "HvCorePhaseC"
$Dst = "C:\Windows\System32\drivers\HvCore_v2.sys"

Stop-Service -Name $SvcName -Force
sc.exe delete $SvcName
Start-Sleep -Seconds 1
Remove-Item -Path $Dst -Force
Write-Host "HvCore_v2 removed"
