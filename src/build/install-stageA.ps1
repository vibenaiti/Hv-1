# Pre: testsigning ON + Secure Boot OFF. Rodar como Administrator.
[Console]::OutputEncoding = [Text.Encoding]::ASCII
$ErrorActionPreference = 'Stop'
$src = Join-Path $PSScriptRoot 'out\DiskSpoof.sys'
if (!(Test-Path $src)) { throw "DiskSpoof.sys nao encontrado - rode build-stageA.bat" }

# 1) cert de teste
$cert = Get-ChildItem Cert:\LocalMachine\My |
        Where-Object { $_.Subject -eq 'CN=HvStackTest' } | Select-Object -First 1
if (!$cert) {
    $cert = New-SelfSignedCertificate -Type CodeSigningCert -Subject 'CN=HvStackTest' `
            -CertStoreLocation Cert:\LocalMachine\My -NotAfter (Get-Date).AddYears(3)
    Write-Host "[i] cert criado: $($cert.Thumbprint)"
}
$cer = Join-Path $env:TEMP 'hvstacktest.cer'
Export-Certificate -Cert $cert -FilePath $cer -Force | Out-Null
Import-Certificate -FilePath $cer -CertStoreLocation Cert:\LocalMachine\Root | Out-Null
Import-Certificate -FilePath $cer -CertStoreLocation Cert:\LocalMachine\TrustedPublisher | Out-Null

# 2) assinar
$signtool = Get-ChildItem 'C:\Program Files (x86)\Windows Kits\10\bin' -Recurse -Filter signtool.exe -ErrorAction SilentlyContinue |
            Where-Object { $_.FullName -like '*x64*' } | Sort-Object FullName -Descending |
            Select-Object -First 1 -ExpandProperty FullName
if (!$signtool) {
    $signtool = Get-ChildItem 'C:\hv\wdk' -Recurse -Filter signtool.exe -ErrorAction SilentlyContinue |
                Where-Object { $_.FullName -like '*x64*' } | Select-Object -First 1 -ExpandProperty FullName
}
if (!$signtool) { throw 'signtool.exe nao encontrado' }
& $signtool sign /fd sha256 /sm /sha1 $cert.Thumbprint /v $src 2>&1 | Select-Object -Last 3
if ($LASTEXITCODE -ne 0) { throw 'signtool falhou' }
& $signtool verify /pa $src 2>&1 | Select-Object -Last 2

# 3) servico boot-start: obrigatório quando o filtro participa da stack
# do disco de boot; demand-start no meio da enumeração derruba o devnode.
Copy-Item $src 'C:\Windows\System32\drivers\DiskSpoof.sys' -Force
$svc = 'HKLM:\SYSTEM\CurrentControlSet\Services\DiskSpoof'
New-Item -Path $svc -Force | Out-Null
Set-ItemProperty $svc -Name Type -Value 1
Set-ItemProperty $svc -Name Start -Value 0   # boot-start: filtro de disco de boot
Set-ItemProperty $svc -Name ErrorControl -Value 1
# CRITICO (0x7B 2026-09-15, confirmado por beacon): o Group DEVE existir na
# ServiceGroupOrder e o driver DEVE inicializar antes do storage enumerar.
# 'PnP Filter' NAO consta na ServiceGroupOrder do Win10 -> driver ia para a
# cauda de init, PnP nao o achava ao montar o stack do disco de boot -> 0x7B
# sem AddDevice jamais rodar. Usar o mesmo grupo do partmgr:
Set-ItemProperty $svc -Name Group -Value 'Boot Bus Extender'
# StartOverride (ex.: "0"=3) rebaixa boot-start para demand-start no winload
# -> mesma falha. Remover se existir (foi criado por experimentos antigos):
Remove-Item -Path "$svc\StartOverride" -Recurse -Force -ErrorAction SilentlyContinue
# CRITICO: SEM prefixo \??\C: — winload/pre-MountMgr nao resolvem drive letter.
# sc create escreve "\??\C:\..." (causa do 0x7B 2026-09-15); gravar explicitamente:
Set-ItemProperty $svc -Name ImagePath -Value 'System32\drivers\DiskSpoof.sys'

# 4) UpperFilters da classe DiskDrive (append)
$class = 'HKLM:\SYSTEM\CurrentControlSet\Control\Class\{4d36e967-e325-11ce-bfc1-08002be10318}'
$cur = (Get-ItemProperty $class -Name UpperFilters -ErrorAction SilentlyContinue).UpperFilters
if (!$cur) { $cur = @('PartMgr') }
if ($cur -notcontains 'DiskSpoof') {
    Set-ItemProperty $class -Name UpperFilters -Value ($cur + 'DiskSpoof')
    Write-Host '[i] UpperFilters agora:' (($cur + 'DiskSpoof') -join ', ')
} else {
    Write-Host '[i] DiskSpoof ja esta em UpperFilters'
}

Write-Host '[OK] Instalado. REINICIE a maquina. Depois: fpcheck.exe 0 --iters 100 --report fp_run1.txt'
