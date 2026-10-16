param(
    [Parameter(Mandatory=$true)][string]$Bitmap,
    [int]$ResideSeconds = 120,
    [int]$WdSeconds = 0,
    [int]$PollerCadenceMs = 200,
    [int]$StallThresholdSeconds = 60,
    [switch]$NoMark,
    [switch]$Churn
)
$ErrorActionPreference = 'Continue'

# Poller nunca executa em CPU residente; confina ao CPU0 nativo.
try { (Get-Process -Id $PID).ProcessorAffinity = 1 } catch {}

$scriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$repoRoot = Resolve-Path "$scriptDir\..\.."
$phase1 = "$repoRoot\..\..\phase1"
$out = "$scriptDir\r1-bisect-$Bitmap.log"
$pollerLog = "$scriptDir\r1-bisect-$Bitmap-poller.log"
$hv = "$repoRoot\src\build\out\hvctl_phaseC.exe"
$mark = "$phase1\config_rule_test.exe"

function L($line) {
    $stamped = "{0:HH:mm:ss.fff}  {1}" -f (Get-Date), $line
    [System.IO.File]::AppendAllText($out, $stamped + "`r`n", [System.Text.Encoding]::ASCII)
}

if (Test-Path $out) { Remove-Item $out -Force }
if (Test-Path $pollerLog) { Remove-Item $pollerLog -Force }

$wd = $WdSeconds
if ($wd -eq 0) { $wd = [Math]::Max(30, $ResideSeconds + 30) }

L "=== R1 multi-CPU bisect bitmap=$Bitmap reside=${ResideSeconds}s wd=${wd}s cadence=${PollerCadenceMs}ms stall=${StallThresholdSeconds}s mark=$(-not $NoMark) churn=$Churn ==="

$svc = & sc.exe query HvCore_v2 | Out-String
if ($svc -notmatch 'RUNNING') {
    L "sc start HvCore_v2"
    & sc.exe start HvCore_v2 | Out-String | ForEach-Object { if ($_) { L $_.Trim() } }
    Start-Sleep -Seconds 2
}

if (-not $NoMark -and (Test-Path $mark)) {
    L "config_rule_test.exe mark"
    & $mark mark 2>&1 | Out-String | ForEach-Object { if ($_) { L $_.Trim() } }
}

L "phasef teardown (pre)"
& $hv phasef teardown 2>&1 | Out-String | ForEach-Object { if ($_) { L $_.Trim() } }
Start-Sleep -Seconds 1

$pollerScript = {
    param($log, $hv, $cadenceMs)
    $deadline = (Get-Date).AddSeconds(7200)
    $lastVm = $null
    $lastNpf = @{ read=0; write=0; execute=0; intercepts=0 }
    $lastTime = Get-Date
    function W($line) {
        [System.IO.File]::AppendAllText($log, $line + "`r`n", [System.Text.Encoding]::ASCII)
    }
    W ("{0:HH:mm:ss.fff} poller start (cadence=${cadenceMs}ms)" -f (Get-Date))
    while ((Get-Date) -lt $deadline) {
        $now = Get-Date
        $dt = ($now - $lastTime).TotalSeconds
        $status = & $hv status 2>&1 | Out-String
        $npt = & $hv npt query 2>&1 | Out-String
        $vm = 0
        if ($status -match 'VmExitCount=(\d+)') { $vm = [UInt64]$Matches[1] }
        $npfRead=0; $npfWrite=0; $npfExec=0; $npfInt=0
        if ($npt -match 'NPF:\s+intercepts=(\d+)') { $npfInt = [UInt64]$Matches[1] }
        if ($npt -match 'read=(\d+)') { $npfRead = [UInt64]$Matches[1] }
        if ($npt -match 'write=(\d+)') { $npfWrite = [UInt64]$Matches[1] }
        if ($npt -match 'execute=(\d+)') { $npfExec = [UInt64]$Matches[1] }
        $rate = if ($dt -gt 0 -and $lastVm -ne $null) { [math]::Round(($vm - $lastVm) / $dt, 1) } else { 0 }
        $rRead = if ($dt -gt 0) { [math]::Round(($npfRead - $lastNpf.read) / $dt, 1) } else { 0 }
        $rWrite = if ($dt -gt 0) { [math]::Round(($npfWrite - $lastNpf.write) / $dt, 1) } else { 0 }
        $rExec = if ($dt -gt 0) { [math]::Round(($npfExec - $lastNpf.execute) / $dt, 1) } else { 0 }
        $rInt = if ($dt -gt 0) { [math]::Round(($npfInt - $lastNpf.intercepts) / $dt, 1) } else { 0 }
        $perCpu = ([regex]::Matches($status, 'CPU(\d+) entries=(\d+) exits=(\d+)') |
                   ForEach-Object { "C$($_.Groups[1].Value):e$($_.Groups[2].Value)x$($_.Groups[3].Value)" }) -join ' '
        $lastGuest = ''
        if ($status -match 'rip=([0-9A-Fa-f]+) rflags=([0-9A-Fa-f]+)') {
            $lastGuest = "R$($Matches[1])F$($Matches[2])"
        }
        W ("{0:HH:mm:ss.fff} vmexit/s={1} npf/s=int:{2} r:{3} w:{4} x:{5} total_vmexit={6} [{7}] {8}" -f
            $now, $rate, $rInt, $rRead, $rWrite, $rExec, $vm, $perCpu, $lastGuest)
        $lastVm = $vm
        $lastNpf = @{ read=$npfRead; write=$npfWrite; execute=$npfExec; intercepts=$npfInt }
        $lastTime = $now
        Start-Sleep -Milliseconds $cadenceMs
    }
}

$job = Start-Job -ScriptBlock $pollerScript -ArgumentList $pollerLog, $hv, $PollerCadenceMs

L "--- launch resident $Bitmap wd=${wd}s ---"
$launch = & $hv launch resident $Bitmap $wd 2>&1 | Out-String
$launch.Trim().Split("`n") | ForEach-Object { if ($_) { L $_ } }

$churnJob = $null
if ($Churn) {
    $churnScript = {
        while ($true) {
            for ($i = 0; $i -lt 12; $i++) {
                Start-Process -FilePath cmd.exe -ArgumentList '/c exit' -WindowStyle Hidden -ErrorAction SilentlyContinue
            }
            Start-Sleep -Milliseconds 500
        }
    }
    $churnJob = Start-Job -ScriptBlock $churnScript
    L "churn started"
}

$start = Get-Date
$frozen = $false
$stallDetected = $false
$lastVmTotal = $null
$lastGuestRip = $null
$lastVmTime = Get-Date
while (((Get-Date) - $start).TotalSeconds -lt $ResideSeconds) {
    Start-Sleep -Milliseconds 500

    $svcNow = & sc.exe query HvCore_v2 | Out-String
    if ($svcNow -notmatch 'RUNNING') {
        $frozen = $true
        L "SERVICE STOPPED before deadline (watchdog eject or crash)"
        break
    }

    $st = & $hv status 2>&1 | Out-String
    $vmNow = 0
    $ripNow = $null
    if ($st -match 'VmExitCount=(\d+)') { $vmNow = [UInt64]$Matches[1] }
    if ($st -match 'rip=([0-9A-Fa-f]+)') { $ripNow = $Matches[1] }

    # Liveness: only declare stall if BOTH VmExitCount AND LastGuestRip are
    # unchanged for the threshold window. A running OS guest can go seconds
    # without CPUID/MSR/VMMCALL exits; RIP movement proves the vCPU is alive.
    $changed = $false
    if ($lastVmTotal -ne $vmNow) {
        $lastVmTotal = $vmNow
        $changed = $true
    }
    if ($ripNow -and $lastGuestRip -ne $ripNow) {
        $lastGuestRip = $ripNow
        $changed = $true
    }
    if ($changed) {
        $lastVmTime = Get-Date
    } elseif (((Get-Date) - $lastVmTime).TotalSeconds -ge $StallThresholdSeconds) {
        $stallDetected = $true
        $frozen = $true
        L "STALL DETECTED: VmExitCount=$vmNow rip=$ripNow unchanged for ${StallThresholdSeconds}s"
        break
    }
}

$elapsed = [math]::Round(((Get-Date) - $start).TotalSeconds, 1)
L "--- reside window ended elapsed=${elapsed}s frozen=$frozen stall=$stallDetected ---"

if ($churnJob) { Stop-Job $churnJob -ErrorAction SilentlyContinue; Remove-Job $churnJob -ErrorAction SilentlyContinue }
Stop-Job $job -ErrorAction SilentlyContinue
Remove-Job $job -ErrorAction SilentlyContinue

$statusFinal = & $hv status 2>&1 | Out-String
$nptFinal = & $hv npt query 2>&1 | Out-String
L "--- status final ---"
$statusFinal.Trim().Split("`n") | ForEach-Object { if ($_) { L $_ } }
L "--- npt final ---"
$nptFinal.Trim().Split("`n") | ForEach-Object { if ($_) { L $_ } }

$svcFinal = & sc.exe query HvCore_v2 | Out-String
if ($svcFinal -match 'RUNNING') {
    if (-not $NoMark -and (Test-Path $mark)) {
        L "config_rule_test.exe native"
        & $mark native 2>&1 | Out-String | ForEach-Object { if ($_) { L $_.Trim() } }
    }
    L "--- phasef teardown ---"
    & $hv phasef teardown 2>&1 | Out-String | ForEach-Object { if ($_) { L $_.Trim() } }
    Start-Sleep -Seconds 2
    & sc.exe stop HvCore_v2 | Out-String | ForEach-Object { if ($_) { L $_.Trim() } }
} else {
    L "--- service already stopped (no teardown needed) ---"
}

L "=== R1 BISECT DONE bitmap=$Bitmap frozen=$frozen stall=$stallDetected elapsed=${elapsed}s ==="

if ($frozen) { exit 1 } else { exit 0 }
