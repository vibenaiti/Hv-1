# ATENCAO: o attach rebinda as NICs (queda breve de rede). SSH volta sozinho.
$ErrorActionPreference = 'Stop'
$src = 'C:\hv\src\build\out\NetSpoof.sys'
if (!(Test-Path $src)) { throw "NetSpoof.sys nao encontrado - rode build-netspoof.bat" }

# assina com o mesmo cert HvStackTest do Stage A/B
$cert = Get-ChildItem Cert:\LocalMachine\My |
        Where-Object { $_.Subject -eq 'CN=HvStackTest' } | Select-Object -First 1
if (!$cert) { throw 'cert HvStackTest nao encontrado' }
$signtool = Get-ChildItem 'C:\hv\wdk' -Recurse -Filter signtool.exe -ErrorAction SilentlyContinue |
    Where-Object { $_.FullName -like '*x64*' } | Select-Object -First 1 -ExpandProperty FullName
if (!$signtool) { throw 'signtool.exe nao encontrado' }
& $signtool sign /fd sha256 /sm /sha1 $cert.Thumbprint $src | Out-Null
if ($LASTEXITCODE -ne 0) { throw 'signtool falhou' }
& $signtool verify /pa $src | Out-Null

# catalogo assinado (netcfg/driver store exige .cat mesmo em test-signing)
$pkg = 'C:\hv\src\netspoof'
Copy-Item $src (Join-Path $pkg 'netspoof.sys') -Force
$inf2cat = 'C:\hv\wdk\Microsoft.Windows.WDK.x64.10.0.28000.2526\c\bin\10.0.28000.0\x86\Inf2Cat.exe'
& $inf2cat /driver:$pkg /os:10_X64 | Select-Object -Last 2
if ($LASTEXITCODE -ne 0) { throw 'inf2cat falhou' }
$cat = Join-Path $pkg 'netspoof.cat'
& $signtool sign /fd sha256 /sm /sha1 $cert.Thumbprint $cat | Out-Null
if ($LASTEXITCODE -ne 0) { throw 'signtool cat falhou' }
Write-Output '[i] catalogo assinado'

Copy-Item $src 'C:\Windows\System32\drivers\NetSpoof.sys' -Force
Write-Output '[i] instalando filtro (REBIND de rede iminente)...'
netcfg -v -l C:\hv\src\netspoof\netspoof.inf -c s -i ms_netspoof
Write-Output '[OK] NetSpoof instalado. Verifique: Get-NetAdapterBinding | ? {$_.ComponentID -eq "ms_netspoof"}'
