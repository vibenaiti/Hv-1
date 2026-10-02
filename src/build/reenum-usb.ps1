# reenum-usb.ps1 — remove e reenumera o pendrive p/ AddDevice do filtro disparar
$ErrorActionPreference = 'Continue'
$i = 'USBSTOR\Disk&Ven_SanDisk&Prod_Cruzer_Blade&Rev_1.27\4C530001240322108455&0'
Write-Host '=== remove-device ==='
pnputil /remove-device "$i"
Write-Host ('exit: ' + $LASTEXITCODE)
Start-Sleep -Seconds 2
Write-Host '=== scan-devices ==='
pnputil /scan-devices | Select-String -SimpleMatch 'scan'
Start-Sleep -Seconds 4
Write-Host '=== device voltou? ==='
pnputil /enum-devices /instanceid "$i" | Select-String 'Status'
Write-Host '=== driver state ==='
sc.exe query DiskSpoof | Select-String 'STATE'
