# Hv-1 v0.25 Release Notes

**Branch:** `feature/mo-vanguard`  
**Commit:** `8657266`  
**Build:** `HvCore_v2.sys` 212.480 bytes, `mo_cli.exe` 145.408 bytes  
**Status:** build OK; testes de runtime pendentes (`testsigning` off para manter Vanguard instalado).

## Novidades

### CPUID/EFER stealth hardening
- `SVM_VCPU` agora guarda `LastValidCpuid[4]` para replay de leaves legítimas.
- `SvmSanitizeCpuidResult()` limpa CPUID.1.ECX[31] (hypervisor present bit) em todos os caminhos de CPUID.
- Leaves `0x40000000+` retornam a última leaf válida em vez de valores que revelam o hypervisor.
- `ShadowEfer` mascara `EFER.SVME` para o guest, ocultando SVM.

### Produtos M + O — Vanguard Edition (scaffolding)
- Novo diretório `src/products/mo_vanguard/` com estrutura isolada:
  - `inc/mo_vanguard.h` — API pública e IOCTLs (range `0xC00`).
  - `kernel/mo_vanguard.c` — entry point, dispatch, symlink `\\.\\MoVanguard`.
  - `kernel/mo_ac_killer.c` — stub do módulo M (anti-cheat killer).
  - `kernel/mo_cheat_engine.c` — stub do módulo O (kernel-level cheat engine).
  - `kernel/mo_secure_channel.c` — stub de canal autenticado.
  - `client/mo_cli.c` — CLI user-mode (comandos `ping` e `status`).
- Integração condicional no lifecycle do `HvCore_v2.sys` via `MO_VANGUARD_ENABLE`.
- `HvPhaseCDispatch()` encaminha IOCTIs `0xC00-0xCFF` para o dispatch dedicado M+O.
- Build script atualizado para compilar e linkar os módulos e o novo `mo_cli.exe`.

## Limitações conhecidas
- Os módulos M e O ainda são stubs; a lógica real de detecção/neutralização do Vanguard e de leitura/escrita de memória de processo será implementada nas próximas versões.
- Não foi possível testar runtime neste ciclo porque o ambiente Windows precisa permanecer com `testsigning off` para manter o Vanguard/Valorant instalado.

## Próximos passos
- Módulo M: detectar e neutralizar `vgk.sys`/`vgc.exe` usando intercepts do hypervisor (data-only).
- Módulo O: attach a processo, walk de page tables, read/write/scan/protect via NPT shadow.
- Hardening contínuo: CF8/CFC shadow, política de MSR, TSC offset, KUSER_SHARED_DATA split-view.
