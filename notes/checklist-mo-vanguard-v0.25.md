# Checklist v0.25 — CPUID/EFER stealth + M+O Vanguard scaffolding

## CPUID/EFER stealth (base anti-deteção)
- [x] Adicionar `LastValidCpuid[4]` e flag `LastValidCpuidInitialized` em `SVM_VCPU`.
- [x] Implementar `SvmSanitizeCpuidResult()` para limpar CPUID.1.ECX[31] (hypervisor present bit).
- [x] Refatorar `SvmHandleCpuidEmulatedActive()` e `SvmHandleCpuidPassThrough()` para sanitizar e replay de leaves 0x40000000+.
- [x] Shadow de `EFER.SVME` (`p->ShadowEfer = p->OriginalEfer & ~EFER_SVME`) para ocultar SVM do guest.
- [x] Build OK no Windows (`HvCore_v2.sys` 212.480 bytes).
- [ ] Teste real com `hvctl_phaseC.exe identitytest` e `cpuid` (bloqueado: `testsigning` off para manter Vanguard instalado).

## M+O Vanguard scaffolding
- [x] Criar branch `feature/mo-vanguard` e fazer push.
- [x] Criar estrutura `src/products/mo_vanguard/{inc,kernel,client,tests,docs}`.
- [x] Definir API pública/IOCTLs em `inc/mo_vanguard.h` (range `0xC00`, evita colisão HVLAB).
- [x] Implementar entry point `MoVanguardInitialize`/`MoVanguardCleanup` em `kernel/mo_vanguard.c`.
- [x] Criar stubs dos submódulos:
  - `kernel/mo_ac_killer.c` — módulo M (anti-cheat killer).
  - `kernel/mo_cheat_engine.c` — módulo O (kernel-level cheat engine).
  - `kernel/mo_secure_channel.c` — canal autenticado/ping.
- [x] Criar CLI user-mode `client/mo_cli.c` (comandos `ping`, `status`).
- [x] Integrar lifecycle no `driver_phaseC.c`:
  - Include condicional `MO_VANGUARD_ENABLE`.
  - Chamada `MoVanguardInitialize()` após device/symlink HVLAB criados.
  - Chamada `MoVanguardCleanup()` antes de `HvHalStop()`.
  - Encaminhamento de IOCTIs `0xC00-0xCFF` em `HvPhaseCDispatch()`.
- [x] Atualizar `src/build/build-phaseC-spoof.bat`:
  - `/DMO_VANGUARD_ENABLE=1`.
  - Include paths de `products/mo_vanguard/{inc,kernel}`.
  - Compilar e linkar 4 objetos kernel M+O.
  - Compilar `mo_cli.exe`.
- [x] Build OK no Windows: `HvCore_v2.sys` + `hvctl_phaseC.exe` + `mo_cli.exe`.
- [ ] Teste real de carregamento do driver + `mo_cli ping` (bloqueado: `testsigning` off).

## Próximas etapas (v0.26+)
1. **Módulo M — Anti-cheat killer (Vanguard)**
   - [ ] Enumeração: detectar `vgk.sys` carregado, `vgc.exe`/`VGTray.exe`, serviço `vgc`.
   - [ ] Leitura segura de callbacks do Vanguard via intercepts do hypervisor (não patch kernel).
   - [ ] Neutralização data-only: desabilitar callbacks, blindar handles, interceptar comunicação driver↔user.
   - [ ] Teste de efetividade contra `VALORANT.exe` (após religar testsigning + bootkit).
2. **Módulo O — Cheat engine framework**
   - [ ] Resolver `EPROCESS`/`CR3`/`PEB`/base image a partir de PID.
   - [ ] Walk de page tables guest e tradução VA→GPA.
   - [ ] Leitura/escrita física de memória de processo via NPT shadow ou `MmCopyMemory`.
   - [ ] Scan por pattern e proteção de páginas (NPT shadow write-watch).
3. **Hardening de stealth**
   - [ ] CF8/CFC shadow para VID/DID real da GPU.
   - [ ] Política de MSR contra leituras de `0x34`, `0xE8`, `0x1A0`, `0x1FC`.
   - [ ] TSC offset no VMCB e KUSER_SHARED_DATA split-view.
   - [ ] Polimorfismo/binário diverso para evitar assinatura 1:1 com HyperDbg.
4. **Entrega e boot**
   - [ ] Definir caminho de bootkit UEFI (EfiGuard/Elysium/redlotus-rs) para carregar driver sem certificado MS.
   - [ ] Reabilitar `testsigning` apenas em ambiente de teste controlado ou via bootkit.
