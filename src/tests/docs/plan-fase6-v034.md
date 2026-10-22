# Plano de Implementacao - Fase 6: Auto-neutralize armado no boot (v0.34)

## Objetivo
Tornar a neutralizacao dos callbacks do vgk PERSISTENTE por boot, sem acao manual:
quando o vgk carregar (SYSTEM_START, apos o HvCore BOOT_START), o modulo M arma
sozinho — com acao retardada, porque o image-load notify dispara no MAPPING do
vgk.sys, ANTES do DriverEntry registrar os callbacks (no notify, detected=0).

## Design (decidido pelo orquestrador)
1. **MoKillerScheduleDelayedNeutralize()** chamado pelo notify (vgk mapeado) e
   pelo caminho "ja carregado" (MoKillerAutoNeutralize(NULL)): agenda KTIMER
   periodico de 500ms (single-shot busy flag; re-arm idempotente).
2. **DPC -> work item (PASSIVE)**: a cada poll:
   - vgk nao carregado: ate 40 polls (20s) senao desiste (log).
   - vgk carregado: dry-run count; arma SOMENTE quando detected>0 E detected ==
     lastDetected (estavel por 2 polls = registro completo do DriverEntry).
   - ARM: MoKillerDisableCallbacks(arm=TRUE) + MoKillerShieldHandles(arm=TRUE),
     log de removidos; 1 poll extra de verificacao (post detected) e fim.
3. **Gate de registry**: HKLM\SYSTEM\CurrentControlSet\Services\HvCoreR15\
   Parameters!MoAutoNeutralizeArm (DWORD, default 0). 0 = dry-run (comportamento
   v0.32/v0.33); 1 = arm automatico. Lido no init (PASSIVE, DriverEntry).
4. **Unload-safe**: MoKillerCleanup cancela o timer, KeFlushQueuedDpcs, libera
   o work item (ordem antes de MoVanguardCleanup terminar).
5. Sem alloc fora de PASSIVE; worker roda no mesmo nivel de IRQL do caminho
   IOCTL ja validado (PASSIVE).

## Checklist
- [x] 1. Implementar timer/DPC/work item + polling-estavel + gate registry.
- [x] 2. Build /W4 /WX verde.
- [x] 3. Dry-run default inalterado (registry ausente = so loga). [boot A: dry-run final detected=6, zero escrita]
- [x] 4. Com MoAutoNeutralizeArm=1: reboot -> vgk carrega -> callbacks zerados
        automaticamente (mo_cli neutralize 0 0x3 pos-boot: detected=0), vgk
        RUNNING, zero 0x109. [boot B: removed=4+2, post detected=0 notify]
- [x] 5. Unload/reload limpo (sc stop/start HvCoreR15) com timer ativo.
        [stop limpo; start exige DSE off (gate de ambiente); OBS: restart manual
        derruba resident (hvActive=0) ate o proximo boot — caminho de boot nao
        e afetado]
- [x] 6. Commit, tag v0.34, release. [9263ed7]
- [ ] 7. (Soak) PatchGuard janela longa pos-ARM: 24h observando minidumps.

## Fixes do orquestrador sobre o diff do SOL (registro)
- SOL fez IoGetDeviceObjectPointer(L"\\Device\\HvCoreR15") no init para obter o
  device p/ IoAllocateWorkItem — falhou em runtime (workitem NULL -> "infra
  indisponivel"). Fix: MoVanguardInitialize JA recebe HvDeviceObject do
  HvCoreDriverEntry (estava UNREFERENCED) — assinatura de MoKillerInitialize
  passou a receber o device direto; stealth path (driver_phaseC.c:4530) passa
  NULL. Licao: preferir objetos ja em mao a lookup por nome em init paths.

## Riscos
- ARM no meio do DriverEntry do vgk (registro parcial): mitigado pelo
  requisito de contagem estavel por 2 polls.
- vgk re-registra callbacks depois (self-heal): fora de escopo; loga e segue
  (re-arm continuo seria detectavel como loop — nao fazer).
- Worker rodando durante unload: cancel+flush no cleanup.

## Notas
- Nao reabrir: 0x139 (unlink OB), 647 (estado Vanguard), resolver dinamico.
- NESTED_PROBE permanece no build para a pergunta "vgk virtualiza em jogo?".
