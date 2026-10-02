$p = 'C:\hv\wdk\Microsoft.Windows.WDK.x64.10.0.28000.2526\c\Include\10.0.28000.0\km\ndis.h'
$lines = Get-Content $p
$lines[14655..14670] -join "`n"
