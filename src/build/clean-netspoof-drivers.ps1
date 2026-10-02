$out = pnputil /enum-drivers
$oem = $null
foreach ($l in $out) {
    if ($l -match 'Published Name:\s*(oem\d+\.inf)') { $oem = $Matches[1] }
    if ($l -match 'Original Name:\s*netspoof\.inf' -and $oem) {
        Write-Output "removendo $oem"
        pnputil /delete-driver $oem /uninstall /force | Out-Null
        $oem = $null
    }
}
Write-Output 'CLEAN_DONE'
