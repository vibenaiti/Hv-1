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

## Resultados das rodadas (2026-10-22 UTC, bancada win10 19045, 12 CPUs AMD)
Metodologia: heartbeat winup (beat 15s -> VPS :9876; gap >40s = freeze) +
contadores hvctl. Freeze NUNCA gera dump. wd=600 = residencia sem eject.

| Leg | Build | Flags | Resultado |
|---|---|---|---|
| tree v0.35 | 37e7aab6 | (default) | freeze +16s, +2s (2 boots) |
| NO_NPT_EXTRAS | 4fec97ce | shadow off | freeze ~68s (perto do eject wd=60) |
| HIDE_VMM=0 | 5224b86e | 6.5e off | freeze ~40s residencia pura |
| MINIMAL | 7ec6f4d8 | TUDO off (CPUID/TSC-MSR/probe/NPT-extras/TSC_ZERO/HIDE) | **12min LIMPO**, eject limpo, VmExit=22 |
| TSC_ONLY | b81c01e8 | TSC on, resto off | **12min LIMPO**, VmExit=22 (RDMSR TSC raro — perna quase inerte) |
| CPUID_ON | 573f4c72 | CPUID+TSC on, resto off | **freeze ~40s residencia pura** |

## CONCLUSAO DE BISSECAO (verificada)
O gatilho do freeze e' o **CPUID intercept** (ou a frequencia de exits que ele
cria — CPUID e' o exit mais frequente no Windows; minimal/TSC tiveram ~22
exits/12min, legs com CPUID ~233 exits/60s e freezam). Inocentados: NPT
shadow, HIDE_VMM (6.5e), eject/watchdog timers, TSC MSR path.

## Hipoteses refinadas no caminho CPUID
1. Frequencia: alguma janela de corrupcao no caminho comum de exit/VMRUN so
   e' atingida sob alta taxa de exits (race no descriptor host / VmcbPa em
   [rsp] — hipotese consolidada da captura 3).
2. Handler CPUID: __cpuidex em root (GIF=0) + writes em regs/Vmcb->State.Rax
   + SvmShadowApplyCpuidRules (bounded, estatico — improvavel).
3. NESTED_PROBE: SvmProbeRecord no caminho CPUID faz IoQueueWorkItem a partir
   do contexto de vmexit (root mode) — mesmo mecanismo do VMRUN_SUMMARY.
   Discriminador: leg CPUID_ON + NESTED_PROBE=0.

## Proximas pernas (bancada up)
- [x] A. CPUID_ON + NESTED_PROBE=0 (47b0a0c6) — **12min LIMPO, 160423 exits,
      eject limpo**. => CORRUPTOR = NESTED_PROBE (SvmProbeRecord ->
      IoQueueWorkItem de root mode/GIF=0 ao atingir flush threshold).
      Frequencia de exits inocentada (160k exits sem freeze). Handler CPUID
      inocentado. O probe era a carga ativa nas legs que freezaram (CPUID
      alimenta o ring ate o threshold; MINIMAL/TSC tinham ~22 exits = ring
      nunca enchia).
- [ ] B. Fix estrutural do probe (flush movido p/ PASSIVE: flag + timer ou
      so no stop via SvmProbeFlushSync) — pre-requisito p/ re-ligar a sonda.
      ATE LA: NESTED_PROBE default 0 no build bat (v0.36).
- [ ] C. Validacao final v0.36 (c59e3839 = full features, probe OFF):
      20 ciclos launch/eject wd=60 + 12min residencia pura wd=600.

## Riscos
- Freeze exige reset FISICO (sem kd vivo no netbook nao ha .reboot remoto).
  winup-signal detecta (gap de beats) mas nao recupera.
- Canary T_CANARY_BUGCHECK=1: mismatch vira bugcheck com dump (auto-reboot
  se configurado) — preferivel a freeze mudo.

## ADENDO 5 (2026-10-23) — v0.40 probe-pull validado + reinterpretacao da assinatura

### v0.40 (probe-pull) — VALIDADO em bancada
- Rework: ring NESTED_PROBE drena SO por pull (IOCTL PROBE_DUMP) ou flush
  sincrono no stop; IoQueueWorkItem de vmexit removido de vez. VMCB12 dump
  tardio via IOCTL PROBE_READPHYS (PASSIVE, guards completos) em vez de ler
  no exit (GIF=0). Cliente: `hvctl_phaseC probedump` / `proberead <gpa> <sz>`.
- Aceite (bancada 10/23, driver mapeado kdu -prv 30, SB ON): resident
  0xFFE wd=600 com CPUID intercept + probe ON (config que freezava em ~40s
  pre-v0.36): 10min limpos, 57.834 exits, eject limpo EjectCount=11/11,
  canal stealth (\\.\NUL) vivo antes/durante/depois, probedump drenou ring
  com resident ativo. Build verde /W4 /WX.
- Observacao: morte do canal stealth vista 2x em 10/23 ~5min pos-launch NAO
  reproduziu nas 3 rodadas seguintes (idle 12min ok, resident 10min ok,
  probedump ok). Estacionada; sonda pronta para capturar se voltar.

### REINTERPRETACAO (evidencia): a "assinatura de corrupcao" {0x00B40F40,
0x2FD3FBFF75C237FF} sao os RESULTADOS NORMAIS de CPUID leaf 0x80000001
(EBX=BrandId=0x00B40F40; ECX=0x75C237FF; EDX=0x2FD3FBFF — feature masks AMD).
O anel da sonda mostra esses valores em TODOS os exits CPUID 0x80000001
(CPU1). Ou seja: o escritor selvagem da Fase 6.5 gravava ESTADO DE REGISTROS
DE GUEST (quad de resultado CPUID) em memoria kernel arbitraria — reforca a
hipotese 3 (state-save VMRUN/VMSAVE com VmcbPa/descriptor desviado), NAO um
scribbler com valores "phys-shaped". Os qwords misteriosos do winlogon/
svchost/timers eram EBX/ECX/EDX de CPUID 80000001.
Corolario: qualquer campo kernel com 0x00B40F40 ou 0x2FD3FBFF75C237FF sob
resident = evidencia de write de guest-state fora do lugar, nao de ataque
externo.

### AMBIENTE NOVO (10/23): SECURE BOOT ON real na bancada
- Firmware com SB ON (Confirm-SecureBootUEFI=True; winload regrava
  UEFISecureBootEnabled=1; era 0 antes). BCD perdeu as flags de debug
  (kdnet morto com SB). EfiGuard/bootkit NAO roda com SB => HvCoreR15
  BOOT_START unsigned = winload rejeita => loop de Automatic Repair
  (0xc0000428, sem dump, sem kd, SrtTrail ausente).
- Caminho de carga vigente: **mapeado via KDU provider 30
  (AMDRyzenMasterDriver) — FUNCIONA COM SB ON** (VBS/HVCI off:
  vsmlaunchtype=Off). Ferramenta: C:\hvstack_v2\kdu\bin\kdu.exe,
  tools\kdumap.ps1. wrapper.log confirma "mapped exit status=0".
- Servico HvCoreR15 deixado em start=disabled para nao envenenar boot.
- BYOVD (KDU/mapping) vira O caminho de carga enquanto SB estiver on —
  alinhado com a diretriz do projeto.
