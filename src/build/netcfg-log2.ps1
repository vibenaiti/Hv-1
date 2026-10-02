# netcfg-log2.ps1 — erro detalhado da fase 'Install network driver'
$log = "$env:windir\inf\setupapi.dev.log"
$lines = Get-Content $log -Tail 200
$lines | Select-String -Pattern '!!!|0x800f0102|DIF|service|NetSpoof' | Select-Object -Last 40 | ForEach-Object { $_.Line }
