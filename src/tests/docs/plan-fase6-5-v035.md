# Plano de Implementacao - Fase 6.5: freeze hunt sob resident (v0.35)

## Contexto / evidencias (todas verificadas em dump/log)
- Dumps 102026-5421-01 e 102026-13359-01 (10/20): ponteiros do kernel do guest
  corrompidos com valores com cara de PA/PTE 30-75s apos o launch.
- Captura kd 1-3 (netbook jairfelipe27, kdnet): corrupcao DETERMINISTICA da
  PML4 do processo System sob resident: byte 7 de PTEs vira 0x0A, valores
  "phys-shaped" (ex.: PML4E @ FFFFD56AB55AA848 = 0x0A00000000227863, mesma
  assinatura em 3 boots). CPU5 InFlight=1 no 1o exit. ba w8 em AD50/C48 nao
  dispararam (escopo 8B insuficiente; atingiu A848, mesma pagina).
- Minidumps 102126-36796-01 (uptime 2h17m) e 102126-37093-01 (uptime 11min):
  0xA IRQL_NOT_LESS_OR_EQUAL em nt!KiTimerWaitTest+0x22b lendo 0x50046 —
  fila de timers do kernel corrompida (entrada com ponteiro para endereco
  baixo). Mesmo RIP-offset nos dois dumps.
- Freezes sem dump (reset fisico necessario): 10/22 00:21 e 01:49 local
  (gap de heartbeat winup-signal: beats a cada 15s param).
- Heartbeat: C:\hvstack_v2\tools\winup-signal.ps1 -> VPS 100.101.235.87:9876
  (winup_server.py; log ~/.hermes/cache/windows_boot_signal.log).

## Hipoteses de escritor (em bissecao)
1. KTIMER re-inicializado enquanto enfileirado (HvArmResidentWatchdog no ciclo
   eject-automatico -> relaunch): corrompe a fila de timers -> 0xA em
   KiTimerWaitTest e/ou freeze total sem dump. CONFERE com as 4 falhas.
2. Tabelas NPT visiveis no guest NPT: guest escreve em cima das tabelas ->
   walk corrompido -> escritas em PA errado (PML4 System).
3. SvmProfilePublish / host descriptor corrompido -> VMRUN com VmcbPa errado
   -> hardware grava state-save no PA errado (hipotese da captura 3).

## Mudancas neste commit (working copy, build verde /W4 /WX)
- 6.5b lifecycle_phaseC.c: HvArmResidentWatchdog cancela s_WdEjectTimer /
  s_WdBugcheckTimer ANTES de re-inicializar (KeCancelTimer idempotente).
  + transicao On->Off quando o ultimo residente ejeta (destrava relaunch,
  antes retornava DEVICE_BUSY).
- 6.5c npt_shadow.c: NptShadowVcpuInit REUSA o state no relaunch (drena
  restore queue restaurando PTEs originais) em vez de alocar por cima
  (vazamento + queue da leg morta descartada sem drenar).
- 6.5e npt.c: HV_NPT_HIDE_VMM default ON — paginas das tabelas NPT ficam
  not-present no NPT do guest (padrao hvpp); acesso do guest vira #NPF
  fail-loud com dump em vez de corrupcao silenciosa. /DHV_NPT_HIDE_VMM=0
  desliga. regCap +512 para os PTs de split do hide.
- hv_svm.h/svm: ShadowHwcr — cache PASSIVE do HWCR nativo; o exit path NAO
  pode rdmsr (SEH nao despacha sobre stack de vmexit; dump 102026-8062-01).
- freeze-hunt 3: PerCpuLastExitInfo1 na telemetria (capturado no entry do
  fast dispatch, antes dos handlers) + hvctl status imprime info1.
- build-phaseC-spoof.bat: gates de bissecao via env (HV_BISECT_NO_CPUID,
  HV_BISECT_NO_TSC_MSR, HV_BISECT_NO_PROBE_INSTR, HV_BISECT_NO_NPT_EXTRAS,
  HV_BISECT_TSC_ZERO) — uso exclusivo de bissecao, proibido em producao.
- tests/kernel/t_mem_canary.c: driver-canario (512 paginas non-paged com
  padrao deterministico, re-verifica a cada 2s; no 1o mismatch loga
  VA/GPA/offset/esperado/lido/TSC e bugchecka com dump — separa corrupcao
  WRITE-side de READ-side). Log: C:\hvstack_v2\logs\t_mem_canary.log.

## Estado do experimento seal (NAO reproduzivel — registro)
- Driver deployado 10/22 01:46 em System32\drivers\HvCore_v2.sys
  (243712 bytes, sha256 218d87d1b4ffcea9655d6ee20c8dfea1c48470d7f2f65eee3422825be8cd3eb4)
  = build desta arvore + experimento do agente anterior (gate NO_PROFILE +
  validacao VmcbPa -> bugcheck HVD1), revertido da arvore antes deste commit.
  Boot 01:52 com esse binario: 45+ min idle sem freeze, MAS resident nunca
  lancado (VmEntryCount=0) — nao exercita o caminho do bug.
- Decisao: validar a ARVORE (build 241664 bytes), nao o seal.

## Checklist desta rodada
- [x] 1. Build /W4 /WX verde da arvore (241664 bytes).
- [ ] 2. Deploy do build da arvore + reboot; confirmar heartbeat + driver ativo.
- [ ] 3. Rodada de estresse: canary armado + ciclos launch resident / eject
       automatico (wd=60s) por >= 40 min. PASS = zero freeze, zero dump,
       canary sem mismatch, VmExitCount crescendo a cada leg.
- [ ] 4. Se freeze/0xA recorrer: perna de bissecao HV_BISECT_NO_NPT_EXTRAS
       (shadow fora) e depois HV_BISECT_TSC_ZERO; coletar dump via canary.
- [ ] 5. Atualizar vault (handoff) + hv1-status.md; push do commit.

## Riscos
- Freeze exige reset FISICO (sem kd vivo no netbook nao ha .reboot remoto).
  winup-signal detecta (gap de beats) mas nao recupera.
- Canary T_CANARY_BUGCHECK=1: mismatch vira bugcheck com dump (auto-reboot
  se configurado) — preferivel a freeze mudo.
