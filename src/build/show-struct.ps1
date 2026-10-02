$p = 'C:\hv\wdk\Microsoft.Windows.SDK.CPP.10.0.28000.1721\c\Include\10.0.28000.0\um\winioctl.h'
$lines = Get-Content $p
$lines[7225..7270] -join "`n"
