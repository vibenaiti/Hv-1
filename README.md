# Hv-1

Snapshot privado do HV Stack em seu estado estável pré-PKI. A árvore canônica do projeto está em `src/`; backups, evidências locais, certificados e artefatos compilados não são versionados.

## Build validado

Pré-requisitos usados na validação:

- Windows x64 com Visual Studio 2022 Build Tools;
- WDK/SDK 10.0.28000 em `C:\hv\wdk`;
- certificado de teste `CN=HvStackTest` em `LocalMachine\My` para assinatura.

Para carregar os drivers de teste, Secure Boot precisa estar desativado e `testsigning` habilitado. No backend AMD SVM, Hyper-V, VBS/HVCI, VSM e isolated context também precisam estar desativados para não reservar a virtualização de hardware.

Execute em um terminal com as permissões apropriadas:

```powershell
pwsh -File src\build\build-pre-pki.ps1
```

O gate agregado compila os módulos com warnings tratados como erro, executa os contratos estruturais, assina os drivers e gera `src\build\out\pre-pki-manifest.json`.

## HicComm Phase C

O `hic_comm.sys` 1.1.2 usa um bridge IOCTL nativo para o core Phase C; o transporte legado por `VMMCALL` não é vinculado. O pacote usa KMDF 1.15, entra por `FxDriverEntry` e anuncia somente os seis comandos pre-PKI realmente implementados.

O teste funcional está em:

```powershell
src\build\out\auxctl_probe.exe --core-hic
src\build\out\auxctl_probe.exe --hic
```

## Validação pós-reboot

`post_reboot_validate_h5.ps1` executa a suíte operacional do `HvCore_v2`, inclui o bridge e o protocolo HIC, grava evidências locais em `evidence/` e deixa o core em execução quando todos os testes passam.

Consulte `PRE_PKI_SCOPE.md` para a separação entre funcionalidades comprovadas, validações dependentes de hardware e fontes históricas preservadas.
