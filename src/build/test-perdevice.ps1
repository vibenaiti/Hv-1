$ErrorActionPreference = 'Continue'
$instance = 'USBSTOR\Disk&Ven_SanDisk&Prod_Cruzer_Blade&Rev_1.27\4C530001240322108455&0'
$enumKey = "HKLM:\SYSTEM\CurrentControlSet\Enum\$instance"

Write-Host '=== 1. Arma UpperFilters per-device ==='
Set-ItemProperty $enumKey -Name UpperFilters -Value ([string[]]@('DiskSpoof'))
Write-Host ('UpperFilters: ' + ((Get-ItemProperty $enumKey -Name UpperFilters).UpperFilters -join ', '))

Write-Host '=== 2. Restart do device (AddDevice roda AO VIVO) ==='
pnputil /restart-device "$instance"
Write-Host ('pnputil exit: ' + $LASTEXITCODE)
Start-Sleep -Seconds 3

Write-Host '=== 3. Estado do device ==='
pnputil /enum-devices /instanceid "$instance" | Select-String 'Status|Problem'

Write-Host '=== 4. Driver carregado? ==='
sc.exe query DiskSpoof | Select-String 'STATE'

Write-Host '=== 5. Eventos de erro recentes (PlugPlayManager/Kernel-PnP) ==='
Get-WinEvent -FilterHashtable @{LogName='System'; Level=1,2,3; StartTime=(Get-Date).AddMinutes(-3)} -MaxEvents 10 2>$null |
    Select-Object TimeCreated, ProviderName, Id, @{n='Msg';e={$_.Message.Substring(0,[Math]::Min(140,$_.Message.Length))}} |
    Format-List
