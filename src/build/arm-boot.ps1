$ErrorActionPreference = 'Stop'
$src = 'C:\hv\src\build\out\DiskSpoof.sys'
$dst = 'C:\Windows\System32\drivers\DiskSpoof.sys'

# 1. PendingFileRenameOperations: src -> dst (overwrite, processado pelo smss no boot)
$smKey = 'HKLM:\SYSTEM\CurrentControlSet\Control\Session Manager'
$existing = (Get-ItemProperty $smKey -Name PendingFileRenameOperations -ErrorAction SilentlyContinue).PendingFileRenameOperations
$ops = @()
if ($existing) { $ops += $existing }
$ops += "\??\$src"
$ops += "!\??\$dst"
Set-ItemProperty $smKey -Name PendingFileRenameOperations -Value ([string[]]$ops)
Write-Host ('PendingRenames: ' + $ops.Count + ' entradas')

$class = 'HKLM:\SYSTEM\CurrentControlSet\Control\Class\{4d36e967-e325-11ce-bfc1-08002be10318}'
Set-ItemProperty $class -Name UpperFilters -Value ([string[]]@('partmgr','DiskSpoof'))
Write-Host ('UpperFilters: ' + ((Get-ItemProperty $class -Name UpperFilters).UpperFilters -join ', '))

# 3. Sanity: assinatura do binario novo
$sig = Get-AuthenticodeSignature $src
Write-Host ('Assinatura novo sys: ' + $sig.Status)
