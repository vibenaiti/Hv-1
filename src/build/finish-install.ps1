# finish-install.ps1 — copia driver assinado, cria servico, arma UpperFilters
$ErrorActionPreference = 'Stop'
Copy-Item 'C:\hv\src\build\out\DiskSpoof.sys' 'C:\Windows\System32\drivers\DiskSpoof.sys' -Force

$svc = 'HKLM:\SYSTEM\CurrentControlSet\Services\DiskSpoof'
New-Item -Path $svc -Force | Out-Null
Set-ItemProperty $svc -Name Type -Value 1
Set-ItemProperty $svc -Name Start -Value 3
Set-ItemProperty $svc -Name ErrorControl -Value 1
Set-ItemProperty $svc -Name Group -Value 'PnP Filter'

$class = 'HKLM:\SYSTEM\CurrentControlSet\Control\Class\{4d36e967-e325-11ce-bfc1-08002be10318}'
$cur = (Get-ItemProperty $class -Name UpperFilters -ErrorAction SilentlyContinue).UpperFilters
if (!$cur) { $cur = @('PartMgr') }
if ($cur -notcontains 'DiskSpoof') {
    Set-ItemProperty $class -Name UpperFilters -Value ($cur + 'DiskSpoof')
}
$final = (Get-ItemProperty $class -Name UpperFilters).UpperFilters
Write-Host ('UpperFilters: ' + ($final -join ', '))
Write-Host ('Driver em disco: ' + (Test-Path 'C:\Windows\System32\drivers\DiskSpoof.sys'))
