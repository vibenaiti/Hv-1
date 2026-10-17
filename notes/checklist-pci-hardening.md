# Checklist — PCI spoofing hardening (v0.24)

## Objetivo
Expandir a cobertura do PCI spoofing além do legado I/O `0xCF8/0xCFC` para interceptar leituras ECAM (Enhanced Configuration Access Mechanism / PCIe MMIO config space) e validar emissores além de `pci-cfg`.

## Estado inicial pós-v0.23
- PCI spoofing cobre apenas portas I/O `0xCF8..0xCFF` via IOPM + `SVM_EXIT_IOIO`.
- ECAM/MMIO reads da config space PCIe não são interceptados.
- `identitytest` valida PCI via `pci-cfg` (CF8/CFC) apenas.

## Implementação v0.24
1. **Descoberta ECAM** — parsear ACPI `MCFG` via `AuxKlibGetSystemFirmwareTable` para obter a base física do ECAM para bus 0.
2. **Região NPT shadow para ECAM** — em `HicPciSpoofSyncProfile`, calcular o GPA da página 4KB do target BDF no espaço ECAM e registrar com `NPT_SHADOW_TYPE_PCI` contendo a config space spoofed (256 bytes).
3. **Preservar coexistência SMBIOS/PCI** — trocar `NptShadowUnregisterAll()` do SMBIOS por `NptShadowUnregisterRegion(SmbiosTableGpa)` para não remover a região PCI.
4. **Teste ECAM** — adicionar leitura ECAM no `identitytest` (ou comando novo) e comparar VID/DID contra o perfil; garantir coerência com `pci-cfg`.
5. **Testes de regressão** — `identitytest`, `stress smbios`, `smbios edge`, `msrtsctest`, R1 suite PASS.

## Passos
- [x] Mapear código atual (pci_spoof.c, NPT shadow, SMBIOS integration)
- [x] Implementar parse de ACPI MCFG
- [x] Registrar região NPT shadow ECAM no sync profile
- [x] Modificar SMBIOS para unregister granular
- [x] Adicionar teste ECAM no hvctl
- [x] Build + sign + deploy
- [x] `identitytest` + stress + edge + msrtsctest PASS
- [x] R1 suite PASS
- [ ] Commit + release v0.24

## Critério de aceitação
- Leitura ECAM do target GPU retorna VID/DID spoofed.
- Leitura CF8/CFC continua retornando spoofed (sem regressão).
- Sem BSOD / instabilidade / queda de internet.

## Notas / lições
- ECAM base é obtida via ACPI MCFG; o target BDF mapeia para `base + (bus << 20) + (dev << 15) + (func << 12)`.
- NPT shadow full-page shadow é adequado: a página ECAM 4KB contém a config space de 256 bytes spoofed.
- `NptShadowUnregisterAll()` no SMBIOS remove regiões de outros módulos; usar unregister granular.
