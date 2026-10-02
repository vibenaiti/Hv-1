#requires -RunAsAdministrator
[CmdletBinding()]
param(
    [string]$DriverPath,
    [string]$ControlPath,
    [string]$ServiceName = "HvCoreLab"
)

$ErrorActionPreference = "Stop"

if ([string]::IsNullOrWhiteSpace($DriverPath)) {
    $DriverPath = Join-Path $PSScriptRoot "out\HvCoreLab.sys"
}
if ([string]::IsNullOrWhiteSpace($ControlPath)) {
    $ControlPath = Join-Path $PSScriptRoot "out\hvlabctl.exe"
}

function Invoke-Sc {
    param([string[]]$Arguments)
    & sc.exe @Arguments
    if ($LASTEXITCODE -ne 0) {
        throw "sc.exe $($Arguments -join ' ') failed with exit code $LASTEXITCODE"
    }
}

if (-not (Test-Path -LiteralPath $DriverPath)) {
    throw "Driver not found: $DriverPath"
}
if (-not (Test-Path -LiteralPath $ControlPath)) {
    throw "Control client not found: $ControlPath"
}

$boot = & bcdedit /enum '{current}' 2>&1 | Out-String
if ($LASTEXITCODE -ne 0 -or $boot -notmatch '(?im)^\s*testsigning\s+Yes\s*$') {
    throw "testsigning is not enabled on the current boot entry"
}

$created = $false
try {
    & sc.exe stop $ServiceName *> $null
    & sc.exe delete $ServiceName *> $null

    Invoke-Sc @("create", $ServiceName, "type=", "kernel", "start=", "demand", "binPath=", $DriverPath)
    $created = $true
    Invoke-Sc @("start", $ServiceName)

    $status = & $ControlPath status 2>&1
    if ($LASTEXITCODE -ne 0) {
        throw "hvlabctl status failed: $status"
    }
    $status | Write-Output
    $statusText = $status -join "`n"
    if ($statusText -notmatch 'loaded=1') {
        throw "driver status did not report loaded=1"
    }
    if ($statusText -notmatch 'backend=(VMX|SVM)') {
        throw "driver status did not report a selected backend"
    }

    $cpuid0 = & $ControlPath cpuid 0 0 2>&1
    if ($LASTEXITCODE -ne 0) {
        throw "hvlabctl cpuid 0 0 failed: $cpuid0"
    }
    $cpuid0 | Write-Output

    $cpuid1 = & $ControlPath cpuid 1 0 2>&1
    if ($LASTEXITCODE -ne 0) {
        throw "hvlabctl cpuid 1 0 failed: $cpuid1"
    }
    $cpuid1 | Write-Output

    Write-Output "[PASS] HvCoreLab runtime validation"
}
finally {
    if ($created) {
        & sc.exe stop $ServiceName *> $null
        & sc.exe delete $ServiceName *> $null
    }
}
