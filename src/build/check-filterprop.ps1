$i = 'USBSTOR\Disk&Ven_SanDisk&Prod_Cruzer_Blade&Rev_1.27\4C530001240322108455&0'
Get-PnpDeviceProperty -InstanceId $i -KeyName DEVPKEY_Device_UpperFilters, DEVPKEY_Device_Service |
    Select-Object KeyName, Data | Format-List
Write-Host '--- Enum key ---'
Get-ItemProperty "HKLM:\SYSTEM\CurrentControlSet\Enum\$i" -Name UpperFilters -ErrorAction SilentlyContinue |
    Select-Object -ExpandProperty UpperFilters
