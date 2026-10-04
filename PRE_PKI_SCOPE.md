# Escopo funcional pré-PKI

Este arquivo separa funcionalidades comprovadas de fontes históricas preservadas. A presença de um arquivo não é tratada como evidência de funcionamento.

## Gate canônico

`src/build/build-pre-pki.ps1` compila com warnings tratados como erro os seguintes entregáveis:

| Grupo | Entregável | Nível de validação |
|---|---|---|
| Hypervisor AMD | `HvCore_v2.sys` + `hvctl_phaseC.exe` | Build, assinatura e suíte de runtime aprovados no host AMD |
| Disco | `DiskSpoof.sys` + `fpcheck.exe` | Build, assinatura, ativação PnP e consistência aprovados em USB controlado |
| MAC | `MacSpoof.sys` | Build, assinatura, instalação NDIS e runtime aprovados |
| Rede | `NetSpoof.sys` | Build, assinatura, instalação NDIS e runtime aprovados |
| Comunicação HIC | `hic_comm.sys` 1.1.2 | Build, assinatura, instalação PnP, protocolo e stress aprovados |
| Contratos | HAL, VMX, SVM, EPT e NPT | Compilação estrutural com `/W4 /WX` |
| Diagnóstico | `protocheck.exe`, `HvCoreLab.sys`, `hvlabctl.exe` | Build e assinatura quando aplicável |

## Funcionalidades exercitadas no núcleo

O cliente canônico contém gates para lifecycle SVM, NPT, CPUID/MSR, compensação TSC, concorrência, TPM, Secure Boot, persistência de estado, auditoria, Phase F, Phase G, stress, tactical, SMBIOS, PCI e EDID. Cada resultado de runtime deve ser registrado separadamente; o build sozinho não comprova comportamento.

## HicComm Phase C

O HicComm suportado não executa `VMMCALL`. A comunicação usa o IOCTL kernel-to-kernel `IOCTL_HV_HIC_BRIDGE_STATUS` e negocia somente os seis comandos implementados: status, diagnósticos, estatísticas, sincronização de relógio, calibração TSC e fechamento de sessão. Comandos legados não implementados não são anunciados e são rejeitados explicitamente.

A análise do dump do BSOD `0x7E` identificou duas falhas independentes no pacote legado:

- o transporte chamava `VMMCALL` fora de um guest Phase C persistente;
- o PE entrava diretamente em `DriverEntry`, pulando `FxDriverEntry` e deixando `WdfFunctions` sem inicialização. A falha ocorreu em `hic_comm+0x1079` na primeira chamada KMDF.

O build 1.1.2 entra por `FxDriverEntry`, usa KMDF 1.15 sobre o runtime 1.31 do Windows 10, configura I/O buffered explicitamente e nomeia o objeto antes de criar o link DOS. O pacote legado foi removido do Driver Store e preservado somente em `build/quarantine`.

Evidência validada em 03-04/10/2026:

- build canônica completa: todos os grupos e 16 gates Python aprovados;
- validação pós-reboot: `FINAL_STATUS=PASS`, `FINAL_FAILURES=0` e zero bugchecks;
- HIC 1.1.2: handshake, seis comandos, rejeição negativa e fechamento de sessão aprovados;
- 100/100 ciclos normais e 100/100 ciclos sob Driver Verifier;
- Driver Verifier: zero alocações e zero bytes pendentes para `hic_comm.sys`;
- `MacSpoof.sys` e `NetSpoof.sys`: binários canônicos carregados, ping/status aprovados e binding de rede ativo;
- `DiskSpoof.sys`: binário canônico carregado no SanDisk USB de teste, `AddDevice` 1/1 e 10/10 leituras WMI/QPROP consistentes, sem bugcheck.

No USB testado, ATA, NVMe, SMART e Storage Protocol não são expostos pelo dispositivo; esses canais foram classificados como indisponíveis pelo hardware, não como divergências. WMI e Storage Query Property, os canais suportados pelo dispositivo, retornaram a identidade esperada em todas as iterações.

A evidência pós-reboot está em `evidence/h5-postreboot-20261004T011521Z`.

## Fontes históricas não integrantes do gate

- `src/hvcore/driver.c` e o antigo `build-stageB.bat` representam o grafo monolítico legado. Seus contratos divergem do ABI Phase C atual e não são usados no binário estável.
- Os arquivos marcados como `placeholder_fail_closed` em `src/build/legacy-module-status.csv` são preservados para reconstrução, mas não constituem features funcionais.
- `src/netspooflf` é um esqueleto alternativo incompleto e redundante ao `NetSpoof.sys`; não é um entregável suportado.
- Recursos Intel VMX só podem receber validação estrutural nesta máquina AMD. Runtime Intel exige hardware compatível.

Nenhum desses itens deve ser descrito como funcional sem um build e um teste de runtime próprios.

## Pré-condição de runtime neste host

Os drivers são assinados pelo certificado de teste local `CN=HvStackTest`. O Windows só aceita seu carregamento quando Secure Boot está desativado e `testsigning` está habilitado no BCD. O backend SVM também requer que Hyper-V, VBS/HVCI, VSM e o isolated context não ocupem a virtualização de hardware. Uma assinatura Authenticode válida comprova integridade e origem local, mas não substitui essas políticas. O validador `post_reboot_validate_h5.ps1` falha fechado quando essas pré-condições não estão presentes.
