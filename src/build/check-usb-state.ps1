# check-usb-state.ps1 — estado atual dos devnodes SanDisk apos remove/scan
$ErrorActionPreference = 'Continue'
Write-Host '=== Instancias SanDisk atuais ==='
pnputil /enum-devices /class DiskDrive | Select-String 'SanDisk' -Context 1,3
Write-Host '=== UpperFilters nas chaves Enum SanDisk ==='
Get-ChildItem 'HKLM:\SYSTEM\CurrentControlSet\Enum\USBSTOR' -Recurse -ErrorAction SilentlyContinue |
    Where-Object { $_.PSChildName -match '4C53' } | ForEach-Object {
        $uf = (Get-ItemProperty $_.PSPath -Name UpperFilters -ErrorAction SilentlyContinue).UpperFilters
        Write-Host ($_.PSPath -replace '.*Enum\\', '') '->' ($uf -join ',')
    }
