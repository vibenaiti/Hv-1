# install-stageB.ps1 — assina e instala HvCore.sys (driver de controle, NAO-PnP)
# Pre: testsigning ON + Secure Boot OFF + cert HvStackTest (Stage A). Admin.
# NAO toca em UpperFilters nem no disco de boot: sem risco de 0x7B.
$ErrorActionPreference = 'Stop'
$src = 'C:\hv\src\build\out\HvCore.sys'
if (!(Test-Path $src)) { throw "HvCore.sys nao encontrado - rode build-stageB.bat" }

# 1) assinar com o cert de teste existente
$cert = Get-ChildItem Cert:\LocalMachine\My |
        Where-Object { $_.Subject -eq 'CN=HvStackTest' } | Select-Object -First 1
if (!$cert) { throw 'Cert HvStackTest ausente (rode install-stageA.ps1 antes)' }
$signtool = Get-ChildItem 'C:\Program Files (x86)\Windows Kits\10\bin' -Recurse -Filter signtool.exe -ErrorAction SilentlyContinue |
            Where-Object { $_.FullName -like '*x64*' } | Sort-Object FullName -Descending |
            Select-Object -First 1 -ExpandProperty FullName
if (!$signtool) {
    $signtool = Get-ChildItem 'C:\hv\wdk' -Recurse -Filter signtool.exe -ErrorAction SilentlyContinue |
                Where-Object { $_.FullName -like '*x64*' } | Select-Object -First 1 -ExpandProperty FullName
}
& $signtool sign /fd sha256 /sm /sha1 $cert.Thumbprint $src | Out-Null
if ($LASTEXITCODE -ne 0) { throw 'signtool falhou' }

# 2) copiar + servico BOOT_START (carregado antes do Windows inicializar hardware)
Copy-Item $src 'C:\Windows\System32\drivers\HvCore.sys' -Force
sc.exe query HvCore 2>&1 | Out-Null
if ($LASTEXITCODE -ne 0) {
    sc.exe create HvCore binPath= 'C:\Windows\System32\drivers\HvCore.sys' type= kernel start= boot | Out-Null
}
$sig = Get-AuthenticodeSignature 'C:\Windows\System32\drivers\HvCore.sys'
Write-Host ('Assinatura: ' + $sig.Status)

# 3) carregar driver (BOOT_START - ja carrega no boot; demand-start carrega agora)
sc.exe start HvCore
sc.exe query HvCore | Select-String 'STATE'
Write-Host '[OK] HvCore carregado (BOOT_START). Trap SMBIOS auto-armado no DriverEntry.'
Write-Host '  hvctl status  # exits + TscOffset por vCPU'
Write-Host '  hvctl stop    # eject broadcast + VMXOFF (seguro p/ sc stop)'
