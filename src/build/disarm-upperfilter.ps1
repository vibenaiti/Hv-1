$class = 'HKLM:\SYSTEM\CurrentControlSet\Control\Class\{4d36e967-e325-11ce-bfc1-08002be10318}'
$cur = (Get-ItemProperty $class -Name UpperFilters -ErrorAction SilentlyContinue).UpperFilters
if ($cur) {
    $new = $cur | Where-Object { $_ -ne 'DiskSpoof' }
    Set-ItemProperty $class -Name UpperFilters -Value ([string[]]$new)
    Write-Host ('UpperFilters: ' + ((Get-ItemProperty $class -Name UpperFilters).UpperFilters -join ', '))
} else {
    Write-Host 'UpperFilters vazio'
}
