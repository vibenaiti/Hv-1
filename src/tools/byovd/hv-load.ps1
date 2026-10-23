# hv-load.ps1 — loader consolidado BYOVD do HvCore (bancada SB-on)
# Uso: pwsh hv-load.ps1 [-Sys <path>] [-Resident] [-Bitmap 0xffe] [-Wd 600]
param(
    [string]$Sys = "C:\hv\HvCore_v2-pgsafe.sys",
    [string]$KduExe = "C:\hvstack_v2\kdu\bin\kdu.exe",
    [string]$Hvctl = "C:\hv\work-65e\src\build\out\hvctl_phaseC.exe",
    [int]$Provider = 30,
    [switch]$Resident,
    [string]$Bitmap = "0xffe",
    [int]$Wd = 600
)
$ErrorActionPreference = "Continue"  # hvctl escreve status em stderr; nao abortar
$ts = Get-Date -Format "yyyyMMdd-HHmmss"
$log = "C:\hvstack_v2\logs\hv-load-$ts.log"
function Log($m) { $m | Tee-Object -FilePath $log -Append }

Log "[hv-load] $(Get-Date) sys=$Sys provider=$Provider resident=$Resident"

# 0. Preconditions
if (-not (Test-Path $Sys)) { Log "[ERRO] sys ausente: $Sys"; exit 1 }
if (-not (Test-Path $KduExe)) { Log "[ERRO] kdu ausente: $KduExe"; exit 1 }
$sb = try { Confirm-SecureBootUEFI } catch { $false }
Log "[hv-load] SecureBoot=$sb (camada EfiGuard morta se True; kdu map e' o caminho)"

# 1. Canal ja vivo? (map duplo encadeia, mas evitamos ruido)
$st = & $Hvctl status 2>&1 | Out-String
if ($st -match "Version=3") { Log "[hv-load] canal JA ativo (driver mapeado presente)"; }
else {
    # 2. Map via KDU
    Log "[hv-load] mapeando..."
    $out = & $KduExe -prv $Provider -map $Sys 2>&1 | Out-String
    $out | Add-Content $log
    if ($out -notmatch "Return value: 1") { Log "[ERRO] kdu map falhou"; exit 2 }
    Start-Sleep -Seconds 2
}

# 3. Verifica canal stealth
$st = & $Hvctl status 2>&1 | Out-String
if ($st -match "Version=3\s+DriverLoaded=1") { Log "[hv-load] canal stealth OK (\\.\NUL)" }
else { Log "[ERRO] canal stealth nao respondeu"; exit 3 }

# 4. Resident opcional
if ($Resident) {
    Log "[hv-load] launch resident bitmap=$Bitmap wd=$Wd"
    $lr = & $Hvctl launch resident $Bitmap $Wd 2>&1 | Out-String
    $lr | Add-Content $log
    if ($lr -match "status=0x00000000") { Log "[hv-load] resident OK" }
    else { Log "[ERRO] launch falhou"; exit 4 }
}
Log "[hv-load] done"
