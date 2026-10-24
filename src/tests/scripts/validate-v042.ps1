# validate-v042.ps1 — suite de estabilidade pós-v0.42 (rodar com o jogo FECHADO)
# Cobre: map, canal, CE read/scan em processo inocuo, probedump/proberead,
# ciclos launch/eject. NAO roda write em processo de jogo (lei #2 do vault).
param([string]$Hvctl = "C:\hv\work-65e\src\build\out\hvctl_phaseC.exe",
      [string]$MoCli = "C:\hv\work-65e\src\build\out\mo_cli.exe")
$ErrorActionPreference = "Continue"
$log = "C:\hvstack_v2\logs\validate-v042-$(Get-Date -Format 'HHmmss').log"
function Log($m) { $m | Tee-Object -FilePath $log -Append }
$fail = 0

Log "=== v0.42 validation suite $(Get-Date)"

# 1. map (idempotente)
powershell -NoProfile -ExecutionPolicy Bypass -File C:\hvstack_v2\tools\hv-load.ps1 | Out-Null
$st = & $Hvctl status 2>&1 | Out-String
if ($st -match "DriverLoaded=1") { Log "[OK] map+canal" } else { Log "[FAIL] canal"; exit 1 }

# 2. CE read/scan em notepad (inocuo)
$np = Start-Process notepad -PassThru
Start-Sleep 2
$a = & $MoCli attach $np.Id 2>&1 | Out-String
Log ("attach: " + ($a -replace "`r?`n"," | "))
$r = & $MoCli read $np.Id 0x7ff700000000 16 2>&1 | Out-String   # VA invalido de proposito
Log ("read badva (deve falhar limpo, SEM bsod): " + ($r -replace "`r?`n"," | "))
$r2 = & $MoCli read $np.Id 0x0 4 2>&1 | Out-String
Log ("read null (deve falhar limpo): " + ($r2 -replace "`r?`n"," | "))
Stop-Process -Id $np.Id -Force

# 3. probe drain + readphys (PA 0x1000, cross-check vs byovd-phys)
$p = & $Hvctl probedump 2>&1 | Out-String
Log ("probedump: " + ($p -replace "`r?`n"," | "))
$pr = & $Hvctl proberead 0x1000 16 2>&1 | Out-String
Log ("proberead: " + ($pr -replace "`r?`n"," | "))

# 4. 5 ciclos launch/eject (wd=60 cada ~70s)
for ($i = 1; $i -le 5; $i++) {
    $l = & $Hvctl launch resident 0xffe 60 2>&1 | Out-String
    if ($l -match "status=0x00000000") { Log "[OK] launch ciclo $i" } else { Log "[FAIL] launch ciclo $i"; $fail++ }
    Log "aguardando eject (75s)..."
    Start-Sleep 75
    $st2 = & $Hvctl status 2>&1 | Out-String
    if ($st2 -match "EjectCount=(\d+)") { Log ("ciclo $i EjectCount=" + $Matches[1]) }
}
Log "=== fim (falhas=$fail)"
exit $fail
