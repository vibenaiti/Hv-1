# Hv-1

Snapshot privado do HV Stack em seu estado estável pré-PKI. A árvore canônica do projeto está em `src/`; backups, evidências locais, certificados e artefatos compilados não são versionados.

## Build validado

Pré-requisitos usados na validação:

- Windows x64 com Visual Studio 2022 Build Tools;
- WDK/SDK 10.0.28000 instalados em `C:\hv\wdk`;
- certificado de teste `CN=HvStackTest` no repositório `LocalMachine\My` para a etapa opcional de assinatura.

Para carregar os drivers de teste, Secure Boot precisa estar desativado no firmware
e `testsigning` habilitado no BCD. O build pode passar com Secure Boot ativo, mas o
Windows recusará o load com erro 577; isso não é contado como validação de runtime.
No backend AMD SVM, Hyper-V, VBS/HVCI, VSM e isolated context também precisam estar
desativados para não reservar a virtualização de hardware.

O `hic_comm.sys` legado é produzido somente em modo fail-closed e não deve ser
instalado nesta revisão. O núcleo Phase C não mantém o dispatcher HIC persistente;
o transporte antigo por `VMMCALL` permanece em quarentena por ter causado uma
reinicialização inesperada. Consulte `PRE_PKI_SCOPE.md`.

Execute em um terminal com as permissões apropriadas:

```powershell
pwsh -File src\build\build-pre-pki.ps1
```

O comando acima executa o gate agregado do conjunto pré-PKI. Para compilar somente o núcleo Phase C:

```bat
cd src\build
build-phaseC-lab.bat
sign-phaseC-lab.cmd
```

Os artefatos são gerados em `src\build\out` e permanecem fora do Git.

Consulte `PRE_PKI_SCOPE.md` para a separação entre funcionalidades comprovadas, validações dependentes de hardware e fontes históricos preservados.

## Validação pós-reboot

O script `post_reboot_validate_h5.ps1` executa a suíte operacional do driver `HvCore_v2`, grava evidências locais em `evidence/` e deixa o serviço em execução quando todos os testes passam.
