param([Parameter(Mandatory=$true)][string]$InstanceId)
$ErrorActionPreference = "Stop"
$devKey = "HKLM:\SYSTEM\CurrentControlSet\Enum\USBSTOR"
$target = Get-ChildItem $devKey -Recurse -ErrorAction SilentlyContinue |
    Where-Object { $_.PSChildName -like "*$InstanceId*" } |
    Select-Object -First 1
if (-not $target) { throw "Instancia $InstanceId nao encontrada em USBSTOR" }
$regPath = $target.ToString() -replace '^HKEY_LOCAL_MACHINE', 'HKLM:'
"Target: $regPath"

$existing = (Get-ItemProperty $regPath -Name UpperFilters -ErrorAction SilentlyContinue).UpperFilters
$filters = [System.Collections.Generic.List[string]]::new()
if ($existing) {
    foreach ($f in [string[]]$existing) { if ($f -and $f -ne 'DiskSpoof') { $filters.Add($f) } }
}
$filters.Add('DiskSpoof')
[string[]]$filtersArray = $filters.ToArray()
Set-ItemProperty $regPath -Name UpperFilters -Value $filtersArray
"UpperFilters nesta instancia: $($filtersArray -join ',')"

$parentId = ($regPath -split '\\')[-2]
$instId = ($regPath -split '\\')[-1]
$devId = "USBSTOR\$parentId\$instId"
"PNPDeviceID: $devId"
pnputil /restart-device "$devId" 2>&1 | Select-Object -Last 3

Start-Sleep 3
$after = (Get-ItemProperty $regPath -Name UpperFilters).UpperFilters
"UpperFilters apos restart: $($after -join ',')"
Get-Service DiskSpoof | Select-Object Name, Status | Format-Table
