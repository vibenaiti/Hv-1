# Deploy only an already-registered, STOPPED test driver. No netcfg/rebind/boot changes.
$ErrorActionPreference='Stop'
$ProgressPreference='SilentlyContinue'
$source='C:\hv\src\build\out\NetSpoof.sys'
$destination='C:\Windows\System32\drivers\NetSpoof.sys'
$driver=Get-CimInstance Win32_SystemDriver -Filter "Name='NetSpoof'"
if(!$driver -or $driver.State -ne 'Stopped') { throw 'NetSpoof must exist and be STOPPED before deployment' }
if($driver.PathName -notmatch '(?i)\\system32\\drivers\\netspoof\.sys$') { throw "Unexpected ImagePath: $($driver.PathName)" }
$backup='C:\hv\control-backup-'+(Get-Date -Format 'yyyyMMdd-HHmmss')
New-Item -ItemType Directory -Path $backup -ErrorAction Stop | Out-Null
if(Test-Path $destination) { Copy-Item $destination (Join-Path $backup 'NetSpoof.sys') -ErrorAction Stop }
$certificate=Get-ChildItem Cert:\LocalMachine\My | Where-Object {$_.Subject -eq 'CN=HvStackTest' -and $_.HasPrivateKey -and $_.NotAfter -gt (Get-Date)} | Select-Object -First 1
if(!$certificate) { throw 'Valid HvStackTest certificate not found' }
$signer=Get-ChildItem C:\hv\wdk -Recurse -Filter signtool.exe | Where-Object {$_.FullName -like '*x64*'} | Select-Object -First 1 -ExpandProperty FullName
if(!$signer) { throw 'signtool not found' }
& $signer sign /fd sha256 /sm /sha1 $certificate.Thumbprint $source
if($LASTEXITCODE -ne 0) { throw 'Signing failed' }
& $signer verify /pa $source
if($LASTEXITCODE -ne 0) { throw 'Signature verification failed' }
$expected=(Get-FileHash -Algorithm SHA256 $source).Hash
Copy-Item $source $destination -Force -ErrorAction Stop
$actual=(Get-FileHash -Algorithm SHA256 $destination).Hash
if($actual -ne $expected) { throw 'Deployed hash differs from signed build' }
[pscustomobject]@{Backup=$backup;Build=$source;Installed=$destination;SHA256=$actual} | ConvertTo-Json -Compress
# Starting/testing is a separate explicit step. Do not claim success here.
