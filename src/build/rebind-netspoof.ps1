Disable-NetAdapterBinding -Name '*' -ComponentID ms_netspoof -ErrorAction SilentlyContinue
Start-Sleep 1
Enable-NetAdapterBinding -Name '*' -ComponentID ms_netspoof
Start-Sleep 2
sc.exe query NetSpoof | Select-String STATE
