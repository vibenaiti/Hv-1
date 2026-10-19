#Requires -RunAsAdministrator
param(
    [string]$ServiceName = "HvCoreR15",
    [string]$MoLogPath = "C:\hvstack_v2\logs\mo-auto-neutralize.log",
    [string]$WrapperLogPath = "C:\Windows\Temp\wrapper.log"
)

$ErrorActionPreference = "Stop"

$report = [ordered]@{
    Result = "UNKNOWN"
    HvCoreLoaded = $false
    VanguardRunning = $false
    DseDisabled = $false
    NeutralizationLog = ""
    Errors = @()
}

# 1. Check HvCore service
$svc = Get-Service -Name $ServiceName -ErrorAction SilentlyContinue
if ($svc -and $svc.Status -eq 'Running') {
    $report.HvCoreLoaded = $true
} else {
    # Maybe running as SCM but service stopped? Check driver query
    $dq = sc.exe query $ServiceName 2>&1 | Out-String
    if ($dq -match "RUNNING") {
        $report.HvCoreLoaded = $true
    }
}

# 2. Check Vanguard
$vgk = sc.exe query vgk 2>&1 | Out-String
if ($vgk -match "RUNNING") {
    $report.VanguardRunning = $true
}

# 3. Check DSE state by attempting to load an unsigned test driver via SCM.
# If HvCore (unsigned) loaded as BOOT_START, DSE was off during boot.
$testSys = "C:\hvstack_v2\tools\t_system_module.sys"
$testSvc = "HvTestDseCheck"
if (Test-Path $testSys) {
    try {
        sc.exe delete $testSvc 2>$null | Out-Null
        $null = sc.exe create $testSvc type= kernel start= demand binPath= "\??\$testSys"
        $startOut = sc.exe start $testSvc 2>&1 | Out-String
        sc.exe stop $testSvc 2>$null | Out-Null
        sc.exe delete $testSvc 2>$null | Out-Null
        # 577 = signature verification failed (DSE on); 647 = init failed (DSE off, driver has bug)
        if ($startOut -match "577") {
            $report.DseDisabled = $false
        } else {
            $report.DseDisabled = $true
        }
    } catch {
        $report.Errors += "DSE check failed: $_"
    }
} else {
    $report.Errors += "Test driver not found for DSE check: $testSys"
}

# 4. Read neutralization log
if (Test-Path $MoLogPath) {
    $report.NeutralizationLog = [string](Get-Content $MoLogPath -ErrorAction SilentlyContinue)
} else {
    $report.NeutralizationLog = "(log not found)"
}

# 5. Evaluate
if ($report.HvCoreLoaded -and $report.VanguardRunning -and $report.DseDisabled) {
    $report.Result = "PASS"
} else {
    $report.Result = "FAIL"
}

$report | ConvertTo-Json -Depth 5

if ($report.Result -eq "PASS") { exit 0 } else { exit 1 }
