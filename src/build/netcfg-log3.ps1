# netcfg-log3.ps1 — linhas cruas apos o ultimo 'Create Device'
$log = "$env:windir\inf\setupapi.dev.log"
$lines = Get-Content $log
$idx = ($lines.Count - 1)
$start = -1
for ($i = $lines.Count - 1; $i -ge 0; $i--) {
    if ($lines[$i] -match 'Create Device - ms_netspoof') { $start = $i; break }
}
if ($start -ge 0) { $lines[$start..([Math]::Min($start + 90, $lines.Count - 1))] }
else { Write-Output 'Create Device nao achado'; $lines[-40..-1] }
