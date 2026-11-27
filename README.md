# Hv-1

Hypervisor bare-metal para AMD SVM (NPT shadowing) com engine de spoofing de identidade de hardware.

## Escopo

O projeto implementa um driver kernel-mode (`HvCore_v2.sys`) e ferramentas de controle (`hvctl_phaseC.exe`) para interceptar e emular:

- **CPUID** — transformação de leaves conforme perfil ativo.
- **SMBIOS** — shadowing de tabela via NPT (full-page intercept).
- **PCI** — emulação por cache do config space de dispositivos alvo (CF8/CFC intercept).
- **EDID** — spoofing de identidade de monitor.
- **TSC/MSR** — intercept de `MSR_IA32_TSC`, `APIC_BASE` e `EFER` com offset programável por vCPU.
- **MAC** — NDIS Lightweight Filter (`MacSpoof`) para spoofing de endereço MAC, com registry callback e persistência via `NetworkAddress`.
- **Disk** — DiskSpoof ( UpperFilters em instância USBSTOR específica) para spoofing de serial de disco removível, sem tocar no boot disk.

## Arquitetura

- `src/hvcore/` — driver hypervisor (SVM, NPT, lifecycle, identity spoofing).
- `src/client/` — `hvctl_phaseC.exe` e utilitários de controle/teste.
- `src/macspoof/` — driver NDIS LWF para MAC spoofing.
- `src/build/` — scripts de build e assinatura.

## Pré-requisitos

- Windows 10/11 x64 (bare metal recomendado; VM não é suportada por requisitos SVM).
- Visual Studio 2022 Build Tools / Windows Driver Kit (WDK) 10.0.28000 ou compatível.
- Certificado de teste de assinatura de código em `LocalMachine\My` (ex.: `CN=HvStackTest`) ou certificado próprio.
- Secure Boot desligado, `bcdedit /set testsigning on`.
- Hyper-V, VBS/HVCI, VSM e isolated context desligados para liberar AMD SVM.

## Build

O build principal é monolítico para o backend Phase C AMD-only:

```bat
cd src\build
build-phaseC-spoof.bat
sign-phaseC-spoof.cmd
```

Para o filtro MAC:

```bat
cd src\macspoof
build-macspoof.bat
```

Assine os binários `.sys`/`.cat` com um certificado de teste antes de carregá-los.

## Testes rápidos

```bat
sc start HvCore_v2
hvctl_phaseC.exe smbios
hvctl_phaseC.exe identitytest
hvctl_phaseC.exe pci-status
```

Para MAC spoofing após instalar o LWF via `netcfg`:

```powershell
msctl.ps1
```

### DiskSpoof (dispositivo USBSTOR específico)

Build: `src\build\build-diskspoof.bat` (quando presente).  
Deploy em um pendrive por instância:

```powershell
scripts\diskspoof\ds-deploy-device.ps1 -InstanceId '<USBSTOR instance id>'
```

O filtro é aplicado via `UpperFilters` **apenas na instância alvo**; a classe `DiskDrive` e o boot disk nunca são tocados.

## Primitivas forenses (v1.46)

`hv2ctl` expoe varredura em lote (`needle`), cadeia declarativa (`chain`), validadores com controle
positivo plantado (`valid --plant`), registro de offsets `live|dead` (`offsets`), threads com
`CONTEXT_FULL` e contraprova, mapa de protecao (`protmap`), bait de tick, `snap`/`diff`/`restore` e
`canon` detached. O MCP (`roblox/mcp/server.js`) publica as mesmas primitivas como tools e acrescenta
`hv_batch`, `hv_canon` e `hv_probes`. Detalhes e numeros medidos em `release-notes-v1.46.md` e
`OPERATIONS.md` secao 11.

## Disclaimer

Este é um projeto de pesquisa e engenharia de sistemas. O uso em produção, contra sistemas que você não controla, ou para burlar mecanismos de segurança de terceiros é **proibido** e pode violar leis. Todo o código é fornecido sem garantias; o operador é responsável por garantir conformidade com as leis locais e termos de serviço aplicáveis.

## Licença

Proprietário / uso restrito — consulte os autores antes de redistribuir.
