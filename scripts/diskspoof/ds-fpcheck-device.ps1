param([Parameter(Mandatory=$true)][int]$DiskIndex)
<#
Roda fpcheck no disco especificado (pendrive de teste).
#>
$fp = ""$PSScriptRoot\..\..\src\build\out\fpcheck.exe"
if (-not (Test-Path $fp)) { throw "fpcheck.exe nao encontrado" }
& $fp $DiskIndex --iters 5
