param(
    [int]$ResideSeconds = 60,
    [int]$WdSeconds = 0,
    [switch]$Churn
)
$ErrorActionPreference = 'Continue'

$scriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$bisect = "$scriptDir\r1-bisect.ps1"
$summary = "$scriptDir\r1-bisect-suite-summary.log"

$bitmaps = @('0x2','0x6','0xE','0x3E')
$results = @{}

function S($line) {
    $stamped = "{0:HH:mm:ss.fff}  {1}" -f (Get-Date), $line
    [System.IO.File]::AppendAllText($summary, $stamped + "`r`n", [System.Text.Encoding]::ASCII)
}

if (Test-Path $summary) { Remove-Item $summary -Force }
S "=== R1 bisect suite: reside=${ResideSeconds}s churn=$Churn ==="

foreach ($bm in $bitmaps) {
    S "--- starting bitmap=$bm ---"
    $args = @('-NoProfile','-ExecutionPolicy','Bypass','-File', $bisect, '-Bitmap', $bm, '-ResideSeconds', $ResideSeconds)
    if ($WdSeconds -gt 0) { $args += @('-WdSeconds', $WdSeconds) }
    if ($Churn) { $args += '-Churn' }

    $proc = Start-Process -FilePath powershell.exe `
        -ArgumentList $args `
        -Wait -PassThru -NoNewWindow
    $exit = $proc.ExitCode
    $frozen = if ($exit -ne 0) { 'YES' } else { 'NO' }
    $results[$bm] = $frozen
    S "bitmap=$bm exit=$exit frozen=$frozen"

    # Copia ultimas linhas do log individual para o summary
    $log = "$scriptDir\r1-bisect-$bm.log"
    if (Test-Path $log) {
        $tail = Get-Content $log -Tail 5
        $tail | ForEach-Object { S "  $_" }
    }
}

S "=== SUITE SUMMARY ==="
foreach ($bm in $bitmaps) {
    S "$bm : frozen=$($results[$bm])"
}

$any = $results.Values | Where-Object { $_ -eq 'YES' }
if ($any) { exit 1 } else { exit 0 }
