# reenum-nvme.ps1 — disable+enable forca rebuild completo do devnode (re-le filtros)
$ErrorActionPreference = 'Continue'
$i = 'SCSI\Disk&Ven_NVMe&Prod_KINGSTON_SNV2S50\7&12f291c9&0&000000'
Write-Host '=== reg value ==='
Get-ItemProperty "HKLM:\SYSTEM\CurrentControlSet\Enum\$i" -Name UpperFilters -ErrorAction SilentlyContinue |
    Select-Object -ExpandProperty UpperFilters
Write-Host '=== disable ==='
pnputil /disable-device "$i" | Select-String -SimpleMatch 'successfully'
Start-Sleep -Seconds 2
Write-Host '=== enable ==='
pnputil /enable-device "$i" | Select-String -SimpleMatch 'successfully'
Start-Sleep -Seconds 4
pnputil /enum-devices /instanceid "$i" | Select-String 'Status'
