# Hv-1

Snapshot privado do HV Stack em seu estado estável pré-PKI. A árvore canônica do projeto está em `src/`; backups, evidências locais, certificados e artefatos compilados não são versionados.

## Build validado

Pré-requisitos usados na validação:

- Windows x64 com Visual Studio 2022 Build Tools;
- WDK/SDK 10.0.28000 instalados em `C:\hv\wdk`;
- certificado de teste `CN=HvStackTest` no repositório `LocalMachine\My` para a etapa opcional de assinatura.

Execute em um terminal com as permissões apropriadas:

```bat
cd src\build
build-phaseC-lab.bat
sign-phaseC-lab.cmd
```

Os artefatos são gerados em `src\build\out` e permanecem fora do Git.

## Validação pós-reboot

O script `post_reboot_validate_h5.ps1` executa a suíte operacional do driver `HvCore_v2`, grava evidências locais em `evidence/` e deixa o serviço em execução quando todos os testes passam.

