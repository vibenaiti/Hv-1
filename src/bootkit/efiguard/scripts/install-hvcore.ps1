# Instala/carrega HvCore_v2.sys
$ErrorActionPreference = "Stop"
$Src = Join-Path $PSScriptRoot "..\..\..\..\src\build\out\HvCore_v2.sys"
$Dst = "C:\Windows\System32\drivers\HvCore_v2.sys"
$SvcName = "HvCorePhaseC"

Stop-Service -Name $SvcName -Force -ErrorAction SilentlyContinue
sc.exe delete $SvcName | Out-Null
Start-Sleep -Seconds 1

Copy-Item -Path $Src -Destination $Dst -Force
sc.exe create $SvcName type= kernel binPath= $Dst start= demand DisplayName= "HvCore Phase C" | Out-Null
sc.exe start $SvcName | Out-Null
Write-Host "HvCore_v2 installed and started"
