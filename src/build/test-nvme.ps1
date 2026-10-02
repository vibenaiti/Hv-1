# test-nvme.ps1 — filtro per-device no Kingston NVMe (disco de dados, nao-boot)
$ErrorActionPreference = 'Continue'
$i = 'SCSI\Disk&Ven_NVMe&Prod_KINGSTON_SNV2S50\7&12f291c9&0&000000'
$enumKey = "HKLM:\SYSTEM\CurrentControlSet\Enum\$i"
Set-ItemProperty $enumKey -Name UpperFilters -Value ([string[]]@('DiskSpoof'))
Write-Host ('UpperFilters: ' + ((Get-ItemProperty $enumKey -Name UpperFilters).UpperFilters -join ', '))
pnputil /restart-device "$i"
Start-Sleep -Seconds 3
pnputil /enum-devices /instanceid "$i" | Select-String 'Status'
