[CmdletBinding()]
param(
    [switch]$SkipSigning
)

$ErrorActionPreference = "Stop"
$buildRoot = $PSScriptRoot
$outRoot = Join-Path $buildRoot "out"
$logRoot = Join-Path $outRoot "pre-pki-logs"
New-Item -ItemType Directory -Path $outRoot, $logRoot -Force | Out-Null

function Invoke-BatchBuild {
    param([string]$Name, [string]$Script)

    $path = Join-Path $buildRoot $Script
    if (-not (Test-Path -LiteralPath $path)) {
        throw "Missing build script: $path"
    }

    $log = Join-Path $logRoot ($Name + ".log")
    Write-Host "==> $Name"
    & cmd.exe /d /c "call `"$path`"" 2>&1 | Tee-Object -FilePath $log
    if ($LASTEXITCODE -ne 0) {
        throw "$Name failed with exit code $LASTEXITCODE (log: $log)"
    }
}

$builds = @(
    @{ Name = "core-contracts"; Script = "build-core-contracts.bat" },
    @{ Name = "core-sources"; Script = "build-core-sources.bat" },
    @{ Name = "phasec-core"; Script = "build-phaseC-lab.bat" },
    @{ Name = "diskspoof"; Script = "build-stageA.bat" },
    @{ Name = "macspoof"; Script = "build-macspoof.bat" },
    @{ Name = "netspoof"; Script = "build-netspoof.bat" },
    @{ Name = "hiccomm"; Script = "build-hiccomm.bat" },
    @{ Name = "protocol"; Script = "build-protocheck.bat" },
    @{ Name = "diagnostic-probes"; Script = "build-diagnostic-probes.bat" },
    @{ Name = "lab-capability"; Script = "build-stageB-lab.bat" }
)

foreach ($build in $builds) {
    Invoke-BatchBuild -Name $build.Name -Script $build.Script
}

$python = "C:\analise\python\python.exe"
if (-not (Test-Path -LiteralPath $python)) {
    $pythonCommand = Get-Command python.exe -ErrorAction SilentlyContinue
    if (-not $pythonCommand) { throw "Python 3 was not found for structural tests" }
    $python = $pythonCommand.Source
}
$pythonLog = Join-Path $logRoot "python-contracts.log"
$pythonChecks = @(
    Get-ChildItem (Join-Path $buildRoot "..\emulation-harness") -Filter "*.py" -File
    Get-ChildItem (Join-Path $buildRoot "..\tests") -Filter "test_*.py" -File
) | Sort-Object FullName
foreach ($check in $pythonChecks) {
    Write-Host ("==> python-contract {0}" -f $check.Name)
    & $python $check.FullName 2>&1 | Tee-Object -FilePath $pythonLog -Append
    if ($LASTEXITCODE -ne 0) {
        throw "Python contract failed: $($check.FullName)"
    }
}

$requiredArtifacts = @(
    "HvCore_v2.sys",
    "hvctl_phaseC.exe",
    "DiskSpoof.sys",
    "fpcheck.exe",
    "MacSpoof.sys",
    "NetSpoof.sys",
    "hic_comm.sys",
    "hic_comm.inf",
    "protocheck.exe",
    "cpuid_svm_probe.exe",
    "auxctl_probe.exe",
    "HvCoreLab.sys",
    "hvlabctl.exe"
)

foreach ($name in $requiredArtifacts) {
    $path = Join-Path $outRoot $name
    if (-not (Test-Path -LiteralPath $path)) {
        throw "Required pre-PKI artifact missing: $path"
    }
}

$drivers = @("HvCore_v2.sys", "DiskSpoof.sys", "MacSpoof.sys", "NetSpoof.sys", "hic_comm.sys", "HvCoreLab.sys")
if (-not $SkipSigning) {
    $certificate = Get-ChildItem Cert:\LocalMachine\My |
        Where-Object { $_.Subject -eq "CN=HvStackTest" -and $_.HasPrivateKey } |
        Select-Object -First 1
    if (-not $certificate) {
        throw "HvStackTest certificate with private key was not found"
    }

    $signtool = Get-ChildItem "C:\hv\wdk" -Recurse -Filter signtool.exe -File |
        Where-Object { $_.FullName -match "\\x64\\" } |
        Select-Object -First 1
    if (-not $signtool) {
        throw "x64 signtool.exe was not found under C:\hv\wdk"
    }

    foreach ($name in $drivers) {
        $path = Join-Path $outRoot $name
        & $signtool.FullName sign /fd sha256 /sm /sha1 $certificate.Thumbprint $path | Out-Host
        if ($LASTEXITCODE -ne 0) { throw "Signing failed: $name" }
        & $signtool.FullName verify /pa $path | Out-Host
        if ($LASTEXITCODE -ne 0) { throw "Signature verification failed: $name" }
    }
}

$artifacts = foreach ($name in $requiredArtifacts) {
    $path = Join-Path $outRoot $name
    $item = Get-Item -LiteralPath $path
    $signature = if ($item.Extension -eq ".sys") { Get-AuthenticodeSignature -LiteralPath $path } else { $null }
    [pscustomobject]@{
        Name = $name
        Size = $item.Length
        SHA256 = (Get-FileHash -Algorithm SHA256 -LiteralPath $path).Hash
        Signature = if ($signature) { $signature.Status.ToString() } else { "NotApplicable" }
    }
}

$bcdText = (& bcdedit.exe /enum "{current}" 2>&1 | Out-String)
$testSigningEnabled = $bcdText -match '(?im)^testsigning\s+Yes\s*$'
$secureBootEnabled = $false
try { $secureBootEnabled = [bool](Confirm-SecureBootUEFI) } catch { }
$runtimeLoadReady = -not $secureBootEnabled -and $testSigningEnabled
if (-not $runtimeLoadReady) {
    Write-Warning "Build/signature passed, but kernel runtime load is blocked until Secure Boot is off and testsigning is on"
}

$manifest = [pscustomobject]@{
    GeneratedUtc = (Get-Date).ToUniversalTime().ToString("o")
    RuntimePrerequisites = [pscustomobject]@{
        SecureBootEnabled = $secureBootEnabled
        TestSigningEnabled = $testSigningEnabled
        RuntimeLoadReady = $runtimeLoadReady
    }
    Artifacts = $artifacts
}

$manifestPath = Join-Path $outRoot "pre-pki-manifest.json"
$manifest | ConvertTo-Json -Depth 4 | Set-Content -LiteralPath $manifestPath -Encoding UTF8
Write-Host "[PASS] Canonical pre-PKI build completed"
Write-Host "[PASS] Manifest: $manifestPath"
