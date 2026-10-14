# Hv-1 Funcionalidades — TODO

- [x] **SMBIOS spoofing (NPT shadow)** — validado; cobre `GetSystemFirmwareTable`/`ExGetSystemFirmwareTable` e leituras físicas via NPT.
- [x] **SMBIOS kernel hook decision** — `ExGetSystemFirmwareTable` inline hook aposentado. Ver nota abaixo.
- [x] **PCI spoofing** — implementado e validado.
- [x] **MSR/TSC spoofing (era-aware)** — implementado e validado.
- [x] **R1 multi-CPU bisect harness** — implementado e validado.
- [x] **MAC spoofing**
- [x] **DiskSpoof device-target + HIC integration** — filtro de storage spoofa apenas o USBSTOR de teste, serial vem do perfil HIC via registro.
- [ ] **Soak bisect com janelas maiores/carga agressiva (H1 freeze reproduction)** — infraestrutura implementada, release v0.11 **suspensa** até investigação do BSOD H1 (PAGE_FAULT_IN_NONPAGED_AREA execute em win32kbase/win32kfull).

## Notas

- SMBIOS spoofing via NPT shadow é estável e cobre os caminhos que leem a tabela SMBIOS física.
- O inline-hook de `ntoskrnl!ExGetSystemFirmwareTable` foi **removido do repositório** (arquivos movidos para `src/archive/smbios_hook/`). A macro `SMBIOS_KERNEL_HOOK_ENABLE` foi eliminada do build.
  - Razão 1: `NtQuerySystemInformation(SystemFirmwareTableInformation)` — o caminho usado por EAC/anti-cheats — lê de uma seção compartilhada do kernel (`\System\SmBiosInformation`) populada no boot e **não** passa por `ExGetSystemFirmwareTable`, então o hook não cobriria o vetor principal.
  - Razão 2: qualquer inline patch em `.text` do ntoskrnl é verificado pelo PatchGuard e tende a causar `0x109 CRITICAL_STRUCTURE_CORRUPTION` em momento imprevisível.
  - Decisão arquitetural: não manter código morto/parcial. Se no futuro for necessário spoofar `SystemFirmwareTableInformation`, o caminho correto é outro mecanismo (ex.: seção shadow ou syscall hook), não reabilitar este hook.
- `identitytest` agora também reporta `SystemFirmwareTableInformation` explicitamente para documentar a cobertura do NPT shadow.
- Release v0.9 publicada com a remoção do hook e o teste estendido.
