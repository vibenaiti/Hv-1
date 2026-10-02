[CmdletBinding()]
param()

$ErrorActionPreference = "Stop"
$repo = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
$files = @(
    (Join-Path $repo "src\hvcore\lab_driver.c"),
    (Join-Path $repo "src\client\hvlabctl.cpp"),
    (Join-Path $repo "src\hvcore\inc\abi\hvlab_ioctl.h"),
    (Join-Path $repo "src\hvcore\inc\svm\svm_probe.h"),
    (Join-Path $repo "src\hvcore\svm\probe.c"),
    (Join-Path $repo "src\hvcore\core\hal_descriptor.c"),
    (Join-Path $repo "src\hvcore\core\ept_descriptor.c"),
    (Join-Path $repo "src\hvcore\core\npt_descriptor.c"),
    (Join-Path $repo "src\hvcore\core\vmcs_descriptor.c"),
    (Join-Path $repo "src\hvcore\core\svm_descriptor.c"),
    (Join-Path $repo "src\hvcore\core\lifecycle_descriptor.c")
)

$forbidden = @(
    "hvcore\.h",
    "hv_vmx\.h",
    "hv_svm\.h",
    "ept_shadow",
    "spoof",
    "stealth",
    "evasion",
    "ghost_mode",
    "chaos_engine",
    "network_spoof",
    "peripheral_spoof",
    "hardware_identity",
    "etw"
)

foreach ($file in $files) {
    if (-not (Test-Path -LiteralPath $file)) {
        throw "lab-safe source missing: $file"
    }

    $text = Get-Content -LiteralPath $file -Raw
    $code = [regex]::Replace($text, '(?s)/\*.*?\*/|//[^\r\n]*', '')
    foreach ($pattern in $forbidden) {
        if ($code -match $pattern) {
            throw "forbidden lab-safe dependency '$pattern' in $file"
        }
    }
}

Write-Output "[PASS] lab-safe dependency gate"
