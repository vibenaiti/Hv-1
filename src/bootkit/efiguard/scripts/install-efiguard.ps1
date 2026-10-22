# Instala EfiGuard na ESP e cria entry no BCD para boot automatico
# Executar como Administrador

$ErrorActionPreference = "Stop"

$espLetter = "M"
$efiGuardDir = Join-Path $PSScriptRoot "..\bin\EfiGuard-v1.4"

# Montar ESP em M: (ignora se ja montado)
Write-Host "Montando ESP em ${espLetter}:"
mountvol "${espLetter}:" /S | Out-Null

$dest = "${espLetter}:\EFI\Boot"
if (-not (Test-Path $dest)) {
    New-Item -ItemType Directory -Path $dest -Force | Out-Null
}

Copy-Item "$efiGuardDir\EFI\Boot\Loader.efi" "$dest\Loader.efi" -Force
Copy-Item "$efiGuardDir\EFI\Boot\EfiGuardDxe.efi" "$dest\EfiGuardDxe.efi" -Force

# Criar entry BCD copiando bootmgr
$copyOutput = bcdedit /copy "{bootmgr}" /d "EfiGuard" 2>&1
if ($LASTEXITCODE -ne 0) {
    Write-Error "bcdedit copy falhou: $copyOutput"
}
$guid = ($copyOutput | Select-String -Pattern "\{[0-9a-f\-]+\}").Matches[0].Value
Write-Host "BCD entry criado: $guid"

bcdedit /set $guid path "\EFI\Boot\Loader.efi" | Out-Null
bcdedit /set $guid device partition="${espLetter}:" | Out-Null

# Colocar como primeiro na ordem de boot firmware
bcdedit /set "{fwbootmgr}" displayorder $guid /addfirst | Out-Null

Write-Host "EfiGuard instalado. Próximo reboot carregara via EfiGuard."
