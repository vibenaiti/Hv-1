param()
"=== Get-Disk ==="
Get-Disk | Select-Object Number, FriendlyName, SerialNumber, Size, PartitionStyle, BootFromDisk, IsBoot, BusType | Format-Table -AutoSize
"=== Win32_DiskDrive ==="
Get-CimInstance Win32_DiskDrive | Select-Object Index, Model, InterfaceType, Size, MediaType, SerialNumber, Status | Format-Table -AutoSize
"=== Volumes ==="
Get-Volume | Where-Object { $_.DriveLetter } | Select-Object DriveLetter, FileSystemLabel, FileSystem, SizeRemaining, Size | Format-Table -AutoSize
