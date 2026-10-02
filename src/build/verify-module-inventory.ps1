[CmdletBinding()]
param()

$ErrorActionPreference = "Stop"
$repo = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
$manifestPath = Join-Path $PSScriptRoot "module-inventory.txt"
if (-not (Test-Path -LiteralPath $manifestPath)) {
    throw "module inventory missing: $manifestPath"
}

$extensions = @(".c", ".h", ".asm", ".inc")
$expected = @(
    Get-Content -LiteralPath $manifestPath |
        ForEach-Object { $_.Trim() } |
        Where-Object { $_ -and -not $_.StartsWith("#") }
)
$actual = @(
    Get-ChildItem -LiteralPath (Join-Path $repo "src\hvcore") -Recurse -File |
        Where-Object { $extensions -contains $_.Extension.ToLowerInvariant() } |
        ForEach-Object { $_.FullName.Substring($repo.Length + 1).Replace('\', '/') }
)

$missing = @($expected | Where-Object { $_ -notin $actual })
$unexpected = @($actual | Where-Object { $_ -notin $expected })
if ($missing.Count -gt 0) {
    throw "missing module files: $($missing -join ', ')"
}
if ($unexpected.Count -gt 0) {
    throw "untracked module files: $($unexpected -join ', ')"
}

Write-Output "[PASS] original module inventory: $($actual.Count) files present"
