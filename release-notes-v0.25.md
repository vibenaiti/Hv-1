# Hv-1 v0.25 Release Notes

**Branch:** `feature/mo-vanguard`  
**Commit:** `6730e4b`  
**Build:** `HvCore_v2.sys` 218.624 bytes, `mo_cli.exe` 150.016 bytes  
**Release:** https://github.com/vibenaiti/Hv-1/releases/tag/v0.25  
**Status:** build OK; testes de runtime pendentes (`testsigning` off para manter Vanguard instalado).

## Novidades

### CPUID/EFER stealth hardening
- `SVM_VCPU` agora guarda `LastValidCpuid[4]` para replay de leaves legítimas.
- `SvmSanitizeCpuidResult()` limpa CPUID.1.ECX[31] (hypervisor present bit) em todos os caminhos de CPUID.
- Leaves `0x40000000+` retornam a última leaf válida em vez de valores que revelam o hypervisor.
- `ShadowEfer` mascara `EFER.SVME` para o guest, ocultando SVM.

### Produtos M + O — Vanguard Edition (scaffolding funcional)
- Novo diretório `src/products/mo_vanguard/` com estrutura isolada:
  - `inc/mo_vanguard.h` — API pública e IOCTLs (range `0xC00`).
  - `kernel/mo_vanguard.c` — entry point, dispatch, symlink `\\.\\MoVanguard`.
  - `kernel/mo_ac_killer.c` — **módulo M**: detecção de `vgk.sys`, `vgc.exe`, `VGTray.exe` e `VALORANT-Win64-Shipping.exe` via APIs kernel.
  - `kernel/mo_cheat_engine.c` — **módulo O**: attach a processo por PID, read/write de memória via `KeStackAttachProcess`, scan por pattern.
  - `kernel/mo_secure_channel.c` — canal autenticado/ping.
  - `client/mo_cli.c` — CLI user-mode com `ping`, `status`, `attach`, `read`, `write`, `scan`.
- Integração condicional no lifecycle do `HvCore_v2.sys` via `MO_VANGUARD_ENABLE`.
- `HvPhaseCDispatch()` encaminha IOCTIs `0xC00-0xCFF` para o dispatch dedicado M+O.
- Build script atualizado para compilar e linkar os módulos e o novo `mo_cli.exe`.

### Hardening de MSR (preparatório)
- Regras full-replace para `0x34` (SMI_COUNT), `0xE8` (APERF), `0x1A0` (IA32_MISC_ENABLE) e `0x1FC` adicionadas em `hardware_identity.c`.
- Ativas apenas sob `MO_MSR_STEALTH_ENABLE` (não definido por padrão) até validação em bancada.

### CF8/CFC shadow
- Já coberto pelo PCI spoof existente (`src/hvcore/svm/pci_spoof.c`): IOPM intercepta portas `0xCF8/0xCFC` e emula leituras de configuração PCI.

## Limitações conhecidas
- A neutralização real do Vanguard (desabilitar callbacks, blindar handles) ainda é stub; requer intercepts do hypervisor e só pode ser testada com o driver carregado.
- O módulo O usa attach por `KeStackAttachProcess` + `ProbeForRead/Write`. A versão final usará walk de page tables guest + NPT shadow para acessar páginas protegidas sem ser detectada.
- Não foi possível testar runtime neste ciclo porque o ambiente Windows precisa permanecer com `testsigning off` para manter o Vanguard/Valorant instalado.

## Próximos passos (requerem restart/bootkit)
1. Bootkit UEFI (EfiGuard/Elysium/redlotus-rs) para carregar `HvCore_v2.sys` sem certificado MS.
2. Teste de runtime do driver com Vanguard instalado.
3. Neutralização de callbacks do `vgk.sys` via intercepts do hypervisor (data-only).
4. Módulo O avançado com NPT shadow e proteção de páginas.
