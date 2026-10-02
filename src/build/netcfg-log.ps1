# netcfg-log.ps1 — extrai os últimos erros do setupapi.dev.log (netcfg/INF)
$log = "$env:windir\inf\setupapi.dev.log"
if (Test-Path $log) {
    $lines = Get-Content $log -Tail 400
    $err = $lines | Select-String -Pattern 'ms_netspoof|netspoof|!!!|error 0x' | Select-Object -Last 40
    $err | ForEach-Object { $_.Line }
} else { Write-Output "sem setupapi.dev.log" }
