# rebind-ethernet.ps1 — rebind da NIC física (fresh OIDs -> patch + SET wire)
Restart-NetAdapter -Name 'Ethernet'
Start-Sleep 3
sc.exe query NetSpoof | Select-String STATE
