# Hv-1 Funcionalidades — TODO

- [x] **SMBIOS spoofing (NPT shadow)** — validado; cobre `GetSystemFirmwareTable`/`ExGetSystemFirmwareTable` e leituras físicas via NPT.
- [x] **SMBIOS kernel hook decision** — `ExGetSystemFirmwareTable` inline hook aposentado. Ver nota abaixo.
- [x] **PCI spoofing** — implementado e validado.
- [x] **MSR/TSC spoofing (era-aware)** — implementado e validado.
- [x] **R1 multi-CPU bisect harness** — implementado e validado. Falso positivo do critério de stall corrigido em v0.20.
- [x] **MAC spoofing** — implementado, mas isolado em v0.19 porque persistia `NetworkAddress` no registry de classe Ethernet e quebrava DHCP. Ver backlog.
- [x] **DiskSpoof device-target + HIC integration** — filtro de storage spoofa apenas o USBSTOR de teste, serial vem do perfil HIC via registro. Funcional em v0.19.
- [x] **Soak bisect / H1 stability fix** — causa identificada: TLB flush parcial (0x03) deixava entradas stale no NPT em Zen5/Genoa/Turin. Fix: `TlbControl = SVM_TLB_FLUSH_ENTIRE` (0x01) em todo re-entry após modificação de NPT. Validado com 30 min de carga pura + 45 min de carga mista, sem BSOD/freeze/eject. Release v0.13.

## Backlog aberto (próximos itens)

- [x] **MAC spoofing hardening** — resolvido em v0.21. LWF intercepta apenas `OID_802_3_CURRENT_ADDRESS`; `NetworkAddress` é persistido/restaurado no user-mode apenas no adapter físico (via `NetCfgInstanceId`); reboot não quebra DHCP/conectividade.
- [x] **SMBIOS SystemFirmwareTableInformation (NtQuerySystemInformation 76)** — resolvido em v0.22. O provider handler hook é bloqueado por CFG; redirecionar `WmipSMBiosTablePhysicalAddress` não alterou o resultado do `identitytest`. A solução foi patch in-place da página física original (`PA=0x79862000`): mapear com `MmNonCachedUnordered`, salvar bytes originais, copiar shadow table e restaurar no remove. `identitytest` agora PASS em `SystemFirmwareTableInformation`.
- [x] **TSC spoofing hardening** — resolvido em v0.23. Reuse path relê política global `g_MsrTscPolicies`; write de `IA32_TSC` é clampado a `max(value, LastGuestTsc)` para monotonicidade; offset clampa a `[-2^47, +2^47]`; comando `hvctl_phaseC.exe tsc-spoof apply/disable` desabilita/restaura `w32time`.
- [x] **PCI spoofing hardening** — resolvido em v0.24. ECAM base descoberta via ACPI MCFG; GPA da página ECAM do target GPU registrada com NPT shadow `NPT_SHADOW_TYPE_PCI`; leituras ECAM retornam VID/DID spoofed. SMBIOS passou a usar `NptShadowUnregisterRegion(g_SmbiosShadowGpa)` para coexistir com a sombra PCI. Comando `hvctl_phaseC.exe pci-ecam-read <offset>` adicionado.
- [x] **CPUID/EFER stealth hardening** — resolvido em v0.25. CPUID.1.ECX[31] sempre limpo; leaves 0x40000000+ replay última leaf válida; EFER.SVME shadow para 0. Build OK; testes pendentes por causa de `testsigning` off.
- [x] **M+O Vanguard scaffolding** — resolvido em v0.25. Criada branch `feature/mo-vanguard`; estrutura `src/products/mo_vanguard/{inc,kernel,client,docs}`; IOCTls na range 0xC00; integração no lifecycle do `HvCore_v2.sys` via `MO_VANGUARD_ENABLE`; build produz `mo_cli.exe`.

## Notas

- SMBIOS spoofing via NPT shadow é estável e cobre os caminhos que leem a tabela SMBIOS física.
- O inline-hook de `ntoskrnl!ExGetSystemFirmwareTable` foi **removido do repositório** (arquivos movidos para `src/archive/smbios_hook/`). A macro `SMBIOS_KERNEL_HOOK_ENABLE` foi eliminada do build.
  - Razão 1: `NtQuerySystemInformation(SystemFirmwareTableInformation)` — o caminho usado por EAC/anti-cheats — lê de uma seção compartilhada do kernel (`\System\SmBiosInformation`) populada no boot e **não** passa por `ExGetSystemFirmwareTable`, então o hook não cobriria o vetor principal.
  - Razão 2: qualquer inline patch em `.text` do ntoskrnl é verificado pelo PatchGuard e tende a causar `0x109 CRITICAL_STRUCTURE_CORRUPTION` em momento imprevisível.
  - Decisão arquitetural: não manter código morto/parcial. Se no futuro for necessário spoofar `SystemFirmwareTableInformation`, o caminho correto é outro mecanismo (ex.: seção shadow ou syscall hook), não reabilitar este hook.
- `identitytest` agora também reporta `SystemFirmwareTableInformation` explicitamente para documentar a cobertura do NPT shadow.
- Release v0.9 publicada com a remoção do hook e o teste estendido.
- Hardening futuro: TSC spoofing pode causar ajustes de relógio para trás quando o Windows sincroniza com NTP/time server. O offset TSC deve preservar a taxa de passagem do tempo real ou o time sync deve ser desabilitado em máquinas spoofadas.
