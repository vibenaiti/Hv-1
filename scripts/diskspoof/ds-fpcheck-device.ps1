param([Parameter(Mandatory=$true)][int]$DiskIndex)
<#
Roda fpcheck no disco especificado (pendrive de teste).
#>
$fp = "C:\Users\Administrator\Documents\kimi\tasks\2026-10-08\20-32-48-09dee133\Hv-1\src\build\out\fpcheck.exe"
if (-not (Test-Path $fp)) { throw "fpcheck.exe nao encontrado" }
& $fp $DiskIndex --iters 5
