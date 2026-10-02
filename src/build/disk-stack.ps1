# disk-stack.ps1 — mostra o driver de cada PhysicalDrive e o stack PnP
Get-PnpDevice -Class DiskDrive | ForEach-Object {
    $svc = (Get-PnpDeviceProperty -InstanceId $_.InstanceId -KeyName 'DEVPKEY_Device_Service').Data
    Write-Output ("{0} | {1} | service={2}" -f $_.InstanceId, $_.FriendlyName, $svc)
}
