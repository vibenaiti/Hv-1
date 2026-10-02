# Diagnostica falha de load vs falha de attach. Roda como admin.
$ErrorActionPreference = 'Continue'
$drv = 'C:\Windows\System32\drivers\DiskSpoof.sys'

Write-Host '=== 0. Pre-checks ==='
Copy-Item 'C:\hv\src\build\out\DiskSpoof.sys' $drv -Force
Write-Host ('Arquivo: ' + (Test-Path $drv))
$sig = Get-AuthenticodeSignature $drv
Write-Host ('Assinatura: ' + $sig.Status + ' / ' + $sig.SignerCertificate.Subject)
bcdedit /enum '{current}' | Select-String 'testsigning'

Write-Host '=== 1. Servico demand-start (sem UpperFilters) ==='
sc.exe query DiskSpoof 2>&1 | Out-Null
if ($LASTEXITCODE -ne 0) {
    sc.exe create DiskSpoof binPath= "$drv" type= kernel start= demand group= "PnP Filter" | Out-Null
}
sc.exe qc DiskSpoof | Select-String 'START_TYPE|BINARY'

Write-Host '=== 2. Tentativa de load ==='
$out = sc.exe start DiskSpoof 2>&1
Write-Host $out

Write-Host '=== 3. Estado final ==='
sc.exe query DiskSpoof | Select-String 'STATE'
Write-Host '=== 4. Ultimos eventos de sistema relevantes ==='
Get-WinEvent -FilterHashtable @{LogName='System'; Level=1,2,3} -MaxEvents 15 2>$null |
    Where-Object { $_.Message -match 'DiskSpoof|driver|Driver' } |
    Select-Object TimeCreated, Id, @{n='Msg';e={$_.Message.Substring(0,[Math]::Min(160,$_.Message.Length))}} |
    Format-List
