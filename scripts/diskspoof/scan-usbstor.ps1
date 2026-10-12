param()
"=== USBSTOR devices ==="
$usbstor = Get-ChildItem "HKLM:\SYSTEM\CurrentControlSet\Enum\USBSTOR" -Recurse -ErrorAction SilentlyContinue |
    Where-Object { $_.PSChildName -notmatch '^VID_|^ROOT' } |
    Get-ItemProperty -ErrorAction SilentlyContinue |
    Where-Object { $_.FriendlyName -or $_.DeviceDesc }

$usbstor | Select-Object PSChildName, FriendlyName, DeviceDesc, Driver, Mfg, Service | Format-List

"=== Detalhes com PDO/Port ==="
foreach ($d in $usbstor) {
    $key = $d.PSPath -replace 'Microsoft\\PowerShell\\Core\\Registry::', ''
    $instanceKey = Split-Path $key -Leaf
    $parentKey = Split-Path (Split-Path $key -Parent) -Leaf
    ""
    "Device: $($d.FriendlyName)"
    "  Reg path: $key"
    "  Parent ID: $parentKey"
    "  Instance:  $instanceKey"
    $disk = Get-CimInstance Win32_DiskDrive | Where-Object { $_.PNPDeviceID -like "*USBSTOR*$parentKey*$instanceKey*" } | Select-Object -First 1
    if ($disk) {
        "  DiskIndex: $($disk.Index)"
        "  Size:      $([math]::Round($disk.Size/1GB,2)) GB"
        "  PNPDevID:  $($disk.PNPDeviceID)"
    } else {
        "  DiskIndex: NOT MAPPED AS DISKDRIVE"
    }
}
