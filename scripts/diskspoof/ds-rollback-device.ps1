param([Parameter(Mandatory=$true)][string]$InstanceId)
<#
Rollback completo do DiskSpoof device-target.
Remove UpperFilters da instancia, para/deleta o servico.
#>
$ErrorActionPreference = "Continue"

$devKey = "HKLM:\SYSTEM\CurrentControlSet\Enum\USBSTOR"
$target = Get-ChildItem $devKey -Recurse -ErrorAction SilentlyContinue |
    Where-Object { $_.PSChildName -like "*$InstanceId*" } |
    Select-Object -First 1
if (-not $target) { Write-Host "Instancia $InstanceId nao encontrada"; exit 1 }
$regPath = $target.ToString() -replace '^HKEY_LOCAL_MACHINE', 'HKLM:'

# Remove DiskSpoof da instancia
$existing = (Get-ItemProperty $regPath -Name UpperFilters -ErrorAction SilentlyContinue).UpperFilters
if ($existing) {
    $filters = [string[]]$existing | Where-Object { $_ -ne 'DiskSpoof' }
    if ($filters.Count -eq 0) { Remove-ItemProperty $regPath -Name UpperFilters }
    else { Set-ItemProperty $regPath -Name UpperFilters -Value $filters }
    "UpperFilters atualizado: $($filters -join ',')"
} else { "UpperFilters nao existia" }

# Reenumerar para descarregar o filtro deste stack
$devId = "USBSTOR\" + ($regPath -split '\\')[-2] + "\" + ($regPath -split '\\')[-1]
pnputil /restart-device "$devId" 2>&1 | Select-Object -Last 2 | Write-Host

# Para e remove o servico
sc.exe stop DiskSpoof | Out-Null
Start-Sleep 2
sc.exe delete DiskSpoof | Out-Null
"Servico DiskSpoof removido"

# Opcional: remove binario (deixar comentado por padrao para debug)
# Remove-Item "C:\Windows\system32\drivers\DiskSpoof.sys" -Force
