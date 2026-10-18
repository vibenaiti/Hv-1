# Cria tarefa agendada para rodar EfiDSEFix -d a cada logon (com privilegio maximo)
$Action = New-ScheduledTaskAction -Execute "C:\hvstack_v2\tools\EfiGuard-v1.4\EfiDSEFix.exe" -Argument "-d"
$Trigger = New-ScheduledTaskTrigger -AtLogon
$Principal = New-ScheduledTaskPrincipal -UserId "SYSTEM" -LogonType ServiceAccount -RunLevel Highest
$Settings = New-ScheduledTaskSettingsSet -AllowStartIfOnBatteries -DontStopIfGoingOnBatteries -StartWhenAvailable
$Task = New-ScheduledTask -Action $Action -Trigger $Trigger -Principal $Principal -Settings $Settings
Register-ScheduledTask -TaskName "EfiGuardDSEFix" -InputObject $Task -Force | Out-Null
Write-Host "Tarefa EfiGuardDSEFix criada. DSE sera desabilitado automaticamente a cada logon."
