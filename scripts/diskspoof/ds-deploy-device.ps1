param([Parameter(Mandatory=$true)][string]$InstanceId)
<#
Deploy seguro do DiskSpoof em UM pendrive especifico (por instancia USBSTOR).
NUNCA toca na classe DiskDrive nem no boot disk.
#>
$ErrorActionPreference = "Stop"
$repoSys = "C:\Users\Administrator\Documents\kimi\tasks\2026-10-08\20-32-48-09dee133\Hv-1\src\build\out\DiskSpoof.sys"
$dst = "C:\Windows\system32\drivers\DiskSpoof.sys"

# 1. Encontra a chave do dispositivo
$devKey = "HKLM:\SYSTEM\CurrentControlSet\Enum\USBSTOR"
$target = Get-ChildItem $devKey -Recurse -ErrorAction SilentlyContinue |
    Where-Object { $_.PSChildName -eq $InstanceId } |
    Select-Object -First 1
if (-not $target) { throw "Instancia $InstanceId nao encontrada em USBSTOR" }
$regPath = $target.ToString() -replace '^HKEY_LOCAL_MACHINE', 'HKLM:'
"Target: $regPath"

# 2. Instala binario (se diff)
if (-not (Test-Path $dst) -or
    (Get-FileHash $repoSys -Algorithm SHA256).Hash -ne (Get-FileHash $dst -Algorithm SHA256).Hash) {
    Copy-Item $repoSys $dst -Force
    "Binario atualizado: $dst"
} else { "Binario ja correto" }

# 3. Cria servico como MANUAL (class-wide nao existe, nao precisa boot-start)
$svc = Get-Service DiskSpoof -ErrorAction SilentlyContinue
if (-not $svc) {
    sc.exe create DiskSpoof type= kernel binPath= "\??\$dst" start= demand | Out-Null
    sc.exe description DiskSpoof "Hv-1 DiskSpoof device-target filter (R1q)" | Out-Null
    "Servico DiskSpoof criado (Manual)"
}

# 4. Aplica UpperFilters APENAS na instancia do pendrive
$existing = (Get-ItemProperty $regPath -Name UpperFilters -ErrorAction SilentlyContinue).UpperFilters
$filters = [System.Collections.Generic.List[string]]::new()
if ($existing) {
    foreach ($f in [string[]]$existing) { if ($f -and $f -ne 'DiskSpoof') { $filters.Add($f) } }
}
$filters.Add('DiskSpoof')
[string[]]$filtersArray = $filters.ToArray()
Set-ItemProperty $regPath -Name UpperFilters -Value $filtersArray
"UpperFilters nesta instancia: $($filtersArray -join ',')"

# 5. Reenumerar o dispositivo para attachar o filtro
$devId = (Get-ItemProperty $regPath -Name DeviceInstanceID -ErrorAction SilentlyContinue).DeviceInstanceID
if (-not $devId) {
    # Reconstruir PNPDeviceID a partir do caminho: USBSTOR\<parent>\<instance>
    $parentId = ($regPath -split '\\')[-2]
    $instId = ($regPath -split '\\')[-1]
    $devId = "USBSTOR\$parentId\$instId"
}
"PNPDeviceID: $devId"
pnputil /restart-device "$devId" 2>&1 | Select-Object -Last 3

# 6. Aguarda e verifica attach
Start-Sleep 3
$after = (Get-ItemProperty $regPath -Name UpperFilters).UpperFilters
"UpperFilters apos restart: $($after -join ',')"
Get-Service DiskSpoof | Select-Object Name, Status | Format-Table
