$ErrorActionPreference = "Continue"

$taskName = "HvStack H5 PostReboot Validation"
$projectRoot = $PSScriptRoot
$driverPath = Join-Path $projectRoot "src\build\out\HvCore_v2.sys"
$clientPath = Join-Path $projectRoot "src\build\out\hvctl_phaseC.exe"
$cpuidProbePath = Join-Path $projectRoot "src\build\out\cpuid_svm_probe.exe"
$auxProbePath = Join-Path $projectRoot "src\build\out\auxctl_probe.exe"
$startedAt = Get-Date
$stamp = $startedAt.ToUniversalTime().ToString("yyyyMMddTHHmmssZ")
$evidenceRoot = Join-Path $projectRoot "evidence\h5-postreboot-$stamp"
$mainLog = Join-Path $evidenceRoot "validation.log"
$failures = 0
$results = [System.Collections.Generic.List[object]]::new()

New-Item -ItemType Directory -Path $evidenceRoot -Force | Out-Null
Unregister-ScheduledTask -TaskName $taskName -Confirm:$false -ErrorAction SilentlyContinue

function Write-Evidence {
    param([string]$Text)
    $Text | Tee-Object -FilePath $mainLog -Append
}

function Invoke-NativeCheck {
    param(
        [string]$Name,
        [string]$FilePath,
        [string[]]$Arguments,
        [int[]]$ExpectedExitCodes = @(0)
    )

    $logPath = Join-Path $evidenceRoot ($Name + ".log")
    Write-Evidence ("=== {0} ===" -f $Name)
    & $FilePath @Arguments 2>&1 | Tee-Object -FilePath $logPath | Tee-Object -FilePath $mainLog -Append
    $exitCode = $LASTEXITCODE
    $passed = $ExpectedExitCodes -contains $exitCode
    if (-not $passed) { $script:failures++ }
    $script:results.Add([pscustomobject]@{
        Name = $Name
        ExitCode = $exitCode
        Passed = $passed
        Log = $logPath
    })
    Write-Evidence ("EXIT={0} PASS={1}" -f $exitCode, $passed)
}

function Wait-DriverState {
    param(
        [string]$ExpectedState,
        [int]$TimeoutSeconds = 20
    )

    $deadline = (Get-Date).AddSeconds($TimeoutSeconds)
    do {
        $driver = Get-CimInstance Win32_SystemDriver -Filter "Name='HvCore_v2'" -ErrorAction SilentlyContinue
        if ($driver.State -eq $ExpectedState) { return $true }
        Start-Sleep -Milliseconds 250
    } while ((Get-Date) -lt $deadline)
    return $false
}

Write-Evidence ("TIMESTAMP={0}" -f $startedAt.ToString("o"))
Write-Evidence ("EVIDENCE_ROOT={0}" -f $evidenceRoot)
Start-Sleep -Seconds 20

if (-not (Test-Path -LiteralPath $driverPath)) {
    Write-Evidence "FATAL=driver artifact missing"
    exit 20
}
if (-not (Test-Path -LiteralPath $clientPath)) {
    Write-Evidence "FATAL=client artifact missing"
    exit 21
}
if (-not (Test-Path -LiteralPath $cpuidProbePath)) {
    Write-Evidence "FATAL=host capability probe missing"
    exit 24
}
if (-not (Test-Path -LiteralPath $auxProbePath)) {
    Write-Evidence "FATAL=HIC diagnostic probe missing"
    exit 25
}

$bcdText = (& bcdedit.exe /enum "{current}" 2>&1 | Out-String)
$bcdText | Tee-Object -FilePath (Join-Path $evidenceRoot "bcd-current.log") | Tee-Object -FilePath $mainLog -Append
$testSigningEnabled = $bcdText -match '(?im)^testsigning\s+Yes\s*$'
$secureBootEnabled = $false
try { $secureBootEnabled = [bool](Confirm-SecureBootUEFI) } catch { }
Write-Evidence ("SECURE_BOOT={0}" -f $secureBootEnabled)
Write-Evidence ("TESTSIGNING={0}" -f $testSigningEnabled)
if ($secureBootEnabled -or -not $testSigningEnabled) {
    Write-Evidence "FATAL=kernel test-signing policy is not loadable"
    exit 22
}

$cpuidOutput = (& $cpuidProbePath 2>&1 | Out-String)
$cpuidOutput | Tee-Object -FilePath (Join-Path $evidenceRoot "host-capability.log") | Tee-Object -FilePath $mainLog -Append
$hostCapabilityReady = $cpuidOutput -match '(?m)hypervisor=0\s*$' -and
                       $cpuidOutput -match '(?m)svm=1\s*$' -and
                       $cpuidOutput -match '(?m)npt=1\s*$'
$results.Add([pscustomobject]@{
    Name = "host-svm-capability"
    ExitCode = if ($hostCapabilityReady) { 0 } else { 1 }
    Passed = $hostCapabilityReady
    Log = Join-Path $evidenceRoot "host-capability.log"
})
Write-Evidence ("HOST_SVM_CAPABILITY={0}" -f $(if ($hostCapabilityReady) { "PASS" } else { "FAIL" }))
if (-not $hostCapabilityReady) {
    Write-Evidence "FATAL=Hyper-V/VBS owns virtualization or AMD SVM/NPT is unavailable"
    exit 24
}

$signature = Get-AuthenticodeSignature -LiteralPath $driverPath
$driverItem = Get-Item -LiteralPath $driverPath
$driverHash = Get-FileHash -Algorithm SHA256 -LiteralPath $driverPath
Write-Evidence ("DRIVER_PATH={0}" -f $driverItem.FullName)
Write-Evidence ("DRIVER_SIZE={0}" -f $driverItem.Length)
Write-Evidence ("DRIVER_SHA256={0}" -f $driverHash.Hash)
Write-Evidence ("AUTHENTICODE={0}" -f $signature.Status)
Write-Evidence ("SIGNER={0}" -f $(if ($signature.SignerCertificate) { $signature.SignerCertificate.Subject } else { "" }))
if ($signature.Status -ne "Valid") { $failures++ }

& sc.exe config HvCore_v2 binPath= $driverPath start= demand 2>&1 |
    Tee-Object -FilePath (Join-Path $evidenceRoot "driver-config.log") |
    Tee-Object -FilePath $mainLog -Append
if ($LASTEXITCODE -ne 0) {
    Write-Evidence "FATAL=unable to configure canonical driver path"
    exit 23
}

Invoke-NativeCheck -Name "driver-start-initial" -FilePath "sc.exe" -Arguments @("start", "HvCore_v2") -ExpectedExitCodes @(0, 1056)
if (-not (Wait-DriverState -ExpectedState "Running")) {
    $failures++
    Write-Evidence "FATAL=driver did not reach Running"
} else {
    Invoke-NativeCheck -Name "boot-status" -FilePath $clientPath -Arguments @("boot-status")
    Invoke-NativeCheck -Name "hic-core-bridge" -FilePath $auxProbePath -Arguments @("--core-hic")
    Invoke-NativeCheck -Name "hic-runtime" -FilePath $auxProbePath -Arguments @("--hic")
    Invoke-NativeCheck -Name "npt-validation" -FilePath $clientPath -Arguments @("npt", "validate")
    Invoke-NativeCheck -Name "cpuid-benchmark" -FilePath $clientPath -Arguments @("cpuidbench", "10000")
    Invoke-NativeCheck -Name "msr-benchmark" -FilePath $clientPath -Arguments @("msrbench", "10000")
    Invoke-NativeCheck -Name "msr-tsc-validation" -FilePath $clientPath -Arguments @("msrtsctest", "64")
    Invoke-NativeCheck -Name "concurrency-8" -FilePath $clientPath -Arguments @("concurrency", "8")
    Invoke-NativeCheck -Name "tpm-validation" -FilePath $clientPath -Arguments @("tpm", "validate")
    Invoke-NativeCheck -Name "firmware-pcr-query" -FilePath $clientPath -Arguments @("firmware-pcr", "query")
    Invoke-NativeCheck -Name "state-verify" -FilePath $clientPath -Arguments @("state", "verify")
    Invoke-NativeCheck -Name "audit-report" -FilePath $clientPath -Arguments @("audit", "report")
    Invoke-NativeCheck -Name "audit-memory-map" -FilePath $clientPath -Arguments @("audit", "memory-map")
    Invoke-NativeCheck -Name "audit-latency-histogram" -FilePath $clientPath -Arguments @("audit", "latency-histogram")
    Invoke-NativeCheck -Name "phasef-query" -FilePath $clientPath -Arguments @("phasef", "query")
    Invoke-NativeCheck -Name "phasef-validate" -FilePath $clientPath -Arguments @("phasef", "validate")
    Invoke-NativeCheck -Name "phasef-events" -FilePath $clientPath -Arguments @("phasef", "events")
    Invoke-NativeCheck -Name "phaseg-query" -FilePath $clientPath -Arguments @("phaseg", "query")
    Invoke-NativeCheck -Name "phaseg-bench" -FilePath $clientPath -Arguments @("phaseg", "bench", "10", "10000")
    Invoke-NativeCheck -Name "tactical-reset" -FilePath $clientPath -Arguments @("tactical", "reset")
    Invoke-NativeCheck -Name "shadow-check" -FilePath $clientPath -Arguments @("shadowcheck")
    Invoke-NativeCheck -Name "smbios-check" -FilePath $clientPath -Arguments @("smbios")
    Invoke-NativeCheck -Name "pci-check" -FilePath $clientPath -Arguments @("pci")
    Invoke-NativeCheck -Name "edid-check" -FilePath $clientPath -Arguments @("edid")
    Invoke-NativeCheck -Name "preflight-100" -FilePath $clientPath -Arguments @("preflight", "100")
    Invoke-NativeCheck -Name "smoke-100" -FilePath $clientPath -Arguments @("smoke", "100")

    Invoke-NativeCheck -Name "driver-stop-unload-check" -FilePath "sc.exe" -Arguments @("stop", "HvCore_v2")
    if (-not (Wait-DriverState -ExpectedState "Stopped")) {
        $failures++
        Write-Evidence "UNLOAD_STATE=FAIL"
    } else {
        Write-Evidence "UNLOAD_STATE=PASS"
    }

    & verifier.exe /query 2>&1 | Tee-Object -FilePath (Join-Path $evidenceRoot "verifier-after-unload.log") | Tee-Object -FilePath $mainLog -Append
    if ($LASTEXITCODE -ne 0) { $failures++ }

    Invoke-NativeCheck -Name "driver-start-final" -FilePath "sc.exe" -Arguments @("start", "HvCore_v2") -ExpectedExitCodes @(0, 1056)
    if (-not (Wait-DriverState -ExpectedState "Running")) {
        $failures++
        Write-Evidence "FINAL_DRIVER_STATE=FAIL"
    } else {
        Write-Evidence "FINAL_DRIVER_STATE=Running"
    }
}

$bugchecks = @(Get-WinEvent -FilterHashtable @{ LogName = "System"; Id = 1001; StartTime = $startedAt } -ErrorAction SilentlyContinue |
    Where-Object { $_.ProviderName -eq "Microsoft-Windows-WER-SystemErrorReporting" })
Write-Evidence ("BUGCHECKS_DURING_VALIDATION={0}" -f $bugchecks.Count)
if ($bugchecks.Count -ne 0) { $failures++ }

$finalDriver = Get-CimInstance Win32_SystemDriver -Filter "Name='HvCore_v2'" -ErrorAction SilentlyContinue
$summary = [pscustomobject]@{
    Timestamp = (Get-Date).ToString("o")
    Status = if ($failures -eq 0 -and $finalDriver.State -eq "Running") { "PASS" } else { "FAIL" }
    Failures = $failures
    DriverState = $finalDriver.State
    DriverPath = $driverPath
    DriverSHA256 = $driverHash.Hash
    Authenticode = $signature.Status.ToString()
    Bugchecks = $bugchecks.Count
    Results = $results
}
$summary | ConvertTo-Json -Depth 5 | Set-Content -LiteralPath (Join-Path $evidenceRoot "FINAL_SUMMARY.json") -Encoding UTF8
Write-Evidence ("FINAL_STATUS={0}" -f $summary.Status)
Write-Evidence ("FINAL_FAILURES={0}" -f $failures)
exit $failures
