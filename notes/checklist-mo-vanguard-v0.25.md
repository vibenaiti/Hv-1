# Checklist v0.25 — CPUID/EFER stealth + M+O Vanguard scaffolding

## CPUID/EFER stealth (base anti-deteção)
- [x] Adicionar `LastValidCpuid[4]` e flag `LastValidCpuidInitialized` em `SVM_VCPU`.
- [x] Implementar `SvmSanitizeCpuidResult()` para limpar CPUID.1.ECX[31] (hypervisor present bit).
- [x] Refatorar `SvmHandleCpuidEmulatedActive()` e `SvmHandleCpuidPassThrough()` para sanitizar e replay de leaves 0x40000000+.
- [x] Shadow de `EFER.SVME` (`p->ShadowEfer = p->OriginalEfer & ~EFER_SVME`) para ocultar SVM do guest.
- [x] Build OK no Windows (`HvCore_v2.sys` 216.576 bytes).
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
- [x] Criar CLI user-mode `client/mo_cli.c` (comandos `ping`, `status`, `attach`, `read`, `write`, `scan`).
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

## Módulo M — Anti-cheat killer (sem restart)
- [x] Enumerar módulos kernel via `ZwQuerySystemInformation(SystemModuleInformation)` e detectar `vgk.sys`.
- [x] Enumerar processos via `ZwQuerySystemInformation(SystemProcessInformation)` e detectar `vgc.exe`/`VGTray.exe`/`VALORANT-Win64-Shipping.exe`.
- [x] Preencher `MO_KILLER_STATUS_RESPONSE` com base/size do driver e flags de detecção.
- [x] Adicionar `MoErrorNotImplemented` no enum de status.
- [ ] Neutralização real (bloqueado: requer hypervisor ativo + intercepts de callbacks).

## Módulo O — Cheat engine framework (sem restart)
- [x] Tabela de processos attachados (`MO_MAX_ATTACHED_PROCESSES = 16`).
- [x] `MoHandleCheatAttach` usando `PsLookupProcessByProcessId` + referência `EPROCESS`.
- [x] `MoHandleCheatRead`/`Write` via `KeStackAttachProcess` + `ProbeForRead`/`Write` + `RtlCopyMemory`.
- [x] `MoHandleCheatScan` por pattern em buffers de 4KB com até 16 matches.
- [x] CLI expõe `attach`, `read`, `write`, `scan`.
- [ ] Walk de page tables guest e NPT shadow (futuro; requer hypervisor ativo).

## Hardening de stealth (sem restart)
- [x] CF8/CFC shadow já implementado em `src/hvcore/svm/pci_spoof.c` (IOPM + handler `SVM_EXIT_IOIO`).
- [x] Regras de MSR `0x34`, `0xE8`, `0x1A0`, `0x1FC` adicionadas em `HicGetMsrRulesForEra` sob `MO_MSR_STEALTH_ENABLE` (desativadas por padrão até teste).
- [ ] TSC offset/KUSER_SHARED_DATA split-view (futuro).
- [ ] Polimorfismo/binário diverso (futuro).

## v0.26 — Módulo O runtime funcional
- [x] Diagnosticar `STATUS_INVALID_CID` no attach: raiz era `RtlZeroMemory` da response apagando input em buffer compartilhado `METHOD_BUFFERED`.
- [x] Salvar campos do request antes de zerar response em `attach`, `read`, `write`, `scan`.
- [x] Popular `Cr3`/`Peb`/`BaseAddress`/`BaseSize` no attach via EPROCESS/PEB/PE headers.
- [x] Corrigir validação de tamanho para requests de tamanho variável (`Data[1]`, `Pattern[1]`).
- [x] Teste real: attach/read/write/scan em processos user-mode (PowerShell, alloc_test.exe).
- [x] Commit + push na branch `feature/mo-vanguard`.
- [x] Tag `v0.26` + release GitHub com binários.

## v0.27 — Módulo M neutralização data-only
- [x] Contar callbacks do `vgk.sys` nos arrays `PspLoadImageNotifyRoutine`, `PspCreateThreadNotifyRoutine`, `PspCreateProcessNotifyRoutine` (decodificação `EX_FAST_REF`).
- [x] Remover data-only entradas do Vanguard dos arrays de notify routines (offsets hardcoded Win10 19041).
- [x] Remover data-only entradas do Vanguard das `CallbackList` de `PsProcessType`/`PsThreadType` (offset `0xC8` em `OBJECT_TYPE`).
- [x] `mo_cli.exe neutralize 0 0x7` não crasha com Vanguard inativo.
- [x] Documentar que teste real contra Vanguard ativo está bloqueado até o bootkit UEFI.
- [x] Commit + push; tag `v0.27` + release GitHub.

## v0.28 — Bootkit UEFI (EfiGuard)
- [x] Baixar/validar EfiGuard v1.4 release (`Loader.efi`, `EfiGuardDxe.efi`, `EfiDSEFix.exe`).
- [x] Criar estrutura `src/bootkit/efiguard/{bin,scripts,README.md}`.
- [x] Script `install-efiguard.ps1`: monta ESP, copia binários, cria BCD entry e coloca em primeiro.
- [x] Script `setup-autostart.ps1`: agenda `EfiDSEFix.exe -d` no logon (SYSTEM/Highest).
- [x] Scripts `install-hvcore.ps1` / `uninstall-hvcore.ps1` usando caminhos relativos ao repo.
- [x] Teste real no target:
  - Windows boota via EfiGuard com `testsigning No`.
  - `EfiDSEFix.exe -d` desabilita DSE.
  - `sc start HvCorePhaseC` carrega driver unsigned com sucesso.
  - `hvctl_phaseC.exe launch resident` + `mo_cli.exe ping` reportam `hvActive=1`.
- [x] `release-notes-v0.28.md` + tag `v0.28` + release GitHub.

## Próximas etapas
1. **Módulo M contra Vanguard ativo** — corrigir contagem/neutralização de callbacks (offsets 19045, HVR1).
2. **Módulo O avançado** com NPT shadow e proteção de páginas.
3. **Stealth de boot** — evitar detecção do EfiGuard/DSE-off por anti-cheats.
