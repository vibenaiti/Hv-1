#Requires -RunAsAdministrator
param(
    [Parameter(Mandatory)] [string]$HvCoreSysPath,
    [Parameter(Mandatory)] [string]$KdmapperPath,
    [Parameter(Mandatory)] [string]$KduPath,
    [int]$WaitSeconds = 60,
    [string]$LogDir = "C:\hvstack_v2\logs",
    [string]$ReportPath = ""
)

$ErrorActionPreference = "Stop"
$startTime = Get-Date
$report = [ordered]@{
    StartTime = $startTime.ToString("o")
    HvCorePath = $HvCoreSysPath
    KdmapperPath = $KdmapperPath
    KduPath = $KduPath
    Steps = @()
    Result = "UNKNOWN"
    Errors = @()
}

function Add-Step($Name, $Status, $Output = "") {
    $report.Steps += [ordered]@{ Name = $Name; Status = $Status; Output = $Output; Time = (Get-Date).ToString("o") }
}

function Invoke-Step($Name, [scriptblock]$Action) {
    try {
        $out = & $Action 2>&1 | Out-String
        Add-Step $Name "OK" $out
        return $true
    } catch {
        $msg = "$_"
        Add-Step $Name "FAIL" $msg
        $report.Errors += $msg
        return $false
    }
}

if (!(Test-Path $HvCoreSysPath)) { throw "HvCore .sys not found: $HvCoreSysPath" }
if (!(Test-Path $KdmapperPath)) { throw "kdmapper not found: $KdmapperPath" }
if (!(Test-Path $KduPath)) { throw "kdu not found: $KduPath" }
if (!(Test-Path $LogDir)) { New-Item -ItemType Directory -Path $LogDir -Force | Out-Null }

$wrapperLog = "C:\Windows\Temp\wrapper.log"
$moLog = Join-Path $LogDir "mo-auto-neutralize.log"
$kdmapperOutLog = Join-Path $LogDir "kdmapper-last.log"

# 1. Disable DSE runtime
Invoke-Step "DSE disable" { & $KduPath -prv 30 -dse 0 }

# 2. Clean old logs
Invoke-Step "Clean logs" {
    Remove-Item $wrapperLog -Force -ErrorAction SilentlyContinue
    Remove-Item $moLog -Force -ErrorAction SilentlyContinue
    Remove-Item $kdmapperOutLog -Force -ErrorAction SilentlyContinue
}

# 3. Map HvCore
$mapped = Invoke-Step "kdmapper HvCore" {
    $stdoutLog = $kdmapperOutLog + ".out"
    $stderrLog = $kdmapperOutLog + ".err"
    $proc = Start-Process -FilePath $KdmapperPath -ArgumentList $HvCoreSysPath -NoNewWindow -Wait -PassThru -RedirectStandardOutput $stdoutLog -RedirectStandardError $stderrLog
    $out = (Get-Content $stdoutLog -Raw -ErrorAction SilentlyContinue) + "`n" + (Get-Content $stderrLog -Raw -ErrorAction SilentlyContinue)
    if ($proc.ExitCode -ne 0) { throw "kdmapper exit code $($proc.ExitCode)`n$out" }
    $out
}

# 4. Start Vanguard services
$vgcStarted = Invoke-Step "sc start vgc" { sc start vgc 2>&1 | Out-String; if ($LASTEXITCODE -ne 0 -and $LASTEXITCODE -ne 1056) { throw "sc start vgc failed: $LASTEXITCODE" } }
$vgkStarted = Invoke-Step "sc start vgk" { sc start vgk 2>&1 | Out-String; if ($LASTEXITCODE -ne 0 -and $LASTEXITCODE -ne 1056) { throw "sc start vgk failed: $LASTEXITCODE" } }

# 5. Wait
Invoke-Step "Wait $WaitSeconds s" { Start-Sleep -Seconds $WaitSeconds }

# 6. Read logs
Invoke-Step "Read wrapper.log" { Get-Content $wrapperLog -Raw -ErrorAction SilentlyContinue }
Invoke-Step "Read mo-auto-neutralize.log" { Get-Content $moLog -Raw -ErrorAction SilentlyContinue }

# 7. Check services
Invoke-Step "sc query vgk" { sc query vgk 2>&1 | Out-String }
Invoke-Step "sc query vgc" { sc query vgc 2>&1 | Out-String }

# 8. Check minidumps
Invoke-Step "Check minidumps" {
    $dumps = Get-ChildItem "C:\Windows\Minidump" -Filter *.dmp -ErrorAction SilentlyContinue | Sort-Object LastWriteTime -Descending | Select-Object -First 5 Name, LastWriteTime
    $dumps | Out-String
    $cutoff = $startTime.AddMinutes(-2)
    $newDumps = $dumps | Where-Object { $_.LastWriteTime -gt $cutoff }
    if ($newDumps) { throw "New minidumps detected: $($newDumps.Name -join ', ')" }
}

# 9. Evaluate result
$report.Result = if ($mapped -and $vgkStarted -and ($report.Errors.Count -eq 0)) { "PASS" } else { "FAIL" }

$endTime = Get-Date
$report.EndTime = $endTime.ToString("o")
$report.DurationSeconds = [int]($endTime - $startTime).TotalSeconds

if (!$ReportPath) {
    $ReportPath = Join-Path $LogDir ("harness-phaseC-{0:yyyyMMdd-HHmmss}.json" -f $startTime)
}
$report | ConvertTo-Json -Depth 10 | Out-File -Encoding utf8 $ReportPath

Write-Host "`n--- HARNESS RESULT: $($report.Result) ---"
Write-Host "Report: $ReportPath"

if ($report.Result -eq "PASS") { exit 0 } else { exit 1 }
