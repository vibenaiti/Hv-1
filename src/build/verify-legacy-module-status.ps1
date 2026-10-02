[CmdletBinding()]
param()

$ErrorActionPreference = "Stop"
$repo = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
$inventoryPath = Join-Path $PSScriptRoot "module-inventory.txt"
$statusPath = Join-Path $PSScriptRoot "legacy-module-status.csv"
$inventory = @(
    Get-Content -LiteralPath $inventoryPath |
        ForEach-Object { $_.Trim() } |
        Where-Object { $_ -and -not $_.StartsWith("#") }
)
$rows = @(Import-Csv -LiteralPath $statusPath)
$allowed = @("validated_compile_only", "placeholder_fail_closed")

if ($rows.Count -ne $inventory.Count) {
    throw "status rows $($rows.Count) != inventory rows $($inventory.Count)"
}
$paths = @($rows | ForEach-Object { $_.path })
if (($paths | Sort-Object -Unique).Count -ne $paths.Count) {
    throw "duplicate paths in legacy module status"
}
$missing = @($inventory | Where-Object { $_ -notin $paths })
$extra = @($paths | Where-Object { $_ -notin $inventory })
if ($missing.Count -gt 0) { throw "missing status rows: $($missing -join ', ')" }
if ($extra.Count -gt 0) { throw "extra status rows: $($extra -join ', ')" }
foreach ($row in $rows) {
    if ($row.status -notin $allowed) {
        throw "invalid status '$($row.status)' for $($row.path)"
    }
    if (-not (Test-Path -LiteralPath (Join-Path $repo $row.path))) {
        throw "status path missing on disk: $($row.path)"
    }
}
Write-Output "[PASS] legacy module status: $($rows.Count) rows; $(@($rows | Where-Object status -eq 'placeholder_fail_closed').Count) fail-closed placeholders"
