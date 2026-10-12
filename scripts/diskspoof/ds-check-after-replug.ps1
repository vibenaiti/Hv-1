param()
"=== DiskSpoof service ==="
sc.exe query DiskSpoof
""
"=== USBSTOR instances ==="
Get-ChildItem "HKLM:\SYSTEM\CurrentControlSet\Enum\USBSTOR" -Recurse -ErrorAction SilentlyContinue |
    Where-Object { $_.PSChildName -match '^\d|^[0-9A-F]' } |
    Get-ItemProperty -ErrorAction SilentlyContinue |
    Where-Object { $_.FriendlyName } |
    ForEach-Object {
        $key = $_.PSPath -replace '^Microsoft\.PowerShell\.Core\\Registry::', ''
        $inst = Split-Path $key -Leaf
        $parent = Split-Path (Split-Path $key -Parent) -Leaf
        $uf = (Get-ItemProperty "HKLM:$key" -Name UpperFilters -ErrorAction SilentlyContinue).UpperFilters
        $disk = Get-CimInstance Win32_DiskDrive | Where-Object { $_.PNPDeviceID -like "*USBSTOR*$parent*$inst*" } | Select-Object -First 1
        [PSCustomObject]@{
            Instance = $inst
            FriendlyName = $_.FriendlyName
            UpperFilters = $uf -join ','
            DiskIndex = if ($disk) { $disk.Index } else { 'none' }
            SizeGB = if ($disk) { [math]::Round($disk.Size/1GB,2) } else { 'n/a' }
        }
    } | Format-Table -AutoSize
