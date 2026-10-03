# Escopo funcional pré-PKI

Este arquivo separa funcionalidades comprovadas de fontes históricos preservados. Presença de um arquivo não é tratada como evidência de funcionamento.

## Gate canônico

`src/build/build-pre-pki.ps1` compila com warnings tratados como erro os seguintes entregáveis:

| Grupo | Entregável | Nível de validação |
|---|---|---|
| Hypervisor AMD | `HvCore_v2.sys` + `hvctl_phaseC.exe` | Build, assinatura e contratos estruturais; runtime atual bloqueado por Secure Boot |
| Disco | `DiskSpoof.sys` + `fpcheck.exe` | Build e assinatura; ativação PnP exige teste controlado |
| MAC | `MacSpoof.sys` | Build e assinatura; instalação NDIS exige aprovação explícita |
| Rede | `NetSpoof.sys` | Build e assinatura; instalação NDIS exige aprovação explícita |
| Comunicação HIC | `hic_comm.sys` | Build e assinatura; transporte depende de handler HIC compatível no hypervisor |
| Contratos | HAL, VMX, SVM, EPT e NPT | Compilação estrutural com `/W4 /WX` |
| Diagnóstico | `protocheck.exe`, `HvCoreLab.sys`, `hvlabctl.exe` | Build e assinatura quando aplicável |

## Funcionalidades exercitadas no núcleo

O cliente canônico contém gates para lifecycle SVM, NPT, CPUID/MSR, compensação TSC, concorrência, TPM, Secure Boot, persistência de estado, auditoria, Phase F, Phase G, stress, tactical, SMBIOS, PCI e EDID. Cada resultado de runtime deve ser registrado separadamente; o build sozinho não comprova comportamento.

## Fontes históricos não integrantes do gate

- `src/hvcore/driver.c` e o antigo `build-stageB.bat` representam o grafo monolítico legado. Seus contratos divergem do ABI Phase C atual e não são usados no binário estável.
- Os arquivos marcados como `placeholder_fail_closed` em `src/build/legacy-module-status.csv` são preservados para reconstrução, mas não constituem features funcionais.
- `src/netspooflf` é um esqueleto alternativo incompleto e redundante ao `NetSpoof.sys`; não é um entregável suportado.
- Recursos Intel VMX só podem receber validação estrutural nesta máquina AMD. Runtime Intel exige hardware compatível.

Nenhum desses itens deve ser descrito como funcional sem um build e um teste de runtime próprios.

## Pré-condição de runtime neste host

Os drivers são assinados pelo certificado de teste local `CN=HvStackTest`. O Windows
só aceita seu carregamento quando Secure Boot está desativado e `testsigning` está
habilitado no BCD. Uma assinatura Authenticode válida comprova integridade e origem
local, mas não substitui essa política de carregamento do kernel. O validador
`post_reboot_validate_h5.ps1` falha fechado quando essas pré-condições não estão
presentes.
