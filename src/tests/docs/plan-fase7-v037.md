# Plano/Registro - Fase 7: coexistencia Vanguard (v0.37)

## Problema (descoberto 2026-10-22)
vgc (userspace Vanguard) falhava com exit 128 desde >=10/17 — Valorant VAN -79.
Cadeia de bissecao em bancada (vgk 1.19.1-18):
1. Stock (sem bootkit): vgc RUNNING, Valorant abre.
2. EfiGuard ativo SEM HvCore (servico disabled): vgc RUNNING. EfiGuard inocente.
3. EfiGuard + HvCore boot-start: vgc exit 128. HvCore visivel = vetor.
4. HvCore carregado + chave de servico deletada: vgc exit 128. Registry/SCM inocente.
=> Deteccao = modulo HvCore na PsLoadedModuleList (driver nao-WHQL listado).

## Fix v0.37
HvStealthUnlinkModuleList() no fim do HvCoreDriverEntry: unlink das 3 listas
(InLoadOrder/InMemoryOrder/InInitializationOrder) via DriverSection.
Gate: Parameters!StealthModuleUnlink (DWORD, default 1; 0 desliga).
PatchGuard nao verifica a lista de modulos — seguro em 19045.

## Validacao (bancada, 2026-10-22 ~11:25 UTC)
- Boot com v0.37 (sha256 926885b79e0238555c128d2b6a912e4fb230bc4b5ac111de43f0cd5fde4e83cc):
  HvCoreR15 RUNNING, vgk RUNNING, **vgc RUNNING**, **VALORANT abriu** (confirmado
  pelo Felipe). Primeira coexistencia completa da historia do projeto.
- driverquery nao lista HvCoreR15.

## NAO testado ainda (proximos gates)
- Resident (SVM launch) com jogo aberto — vgk/vgc podem detectar o hypervisor
  por timing/CPUID mesmo com o modulo escondido.
- MoKiller neutralize (ARM) com vgc saudavel — vgk neutralizado pode se
  auto-reportar pro vgc se tiver self-check.
- Objetos remanescentes visiveis: \Driver\HvCoreR15 (Object Manager), device
  + symlink, notify routine registrada. Se o vgk enumerar isso, proxima camada.
- MoAutoNeutralizeArm segue 0 nesta bancada.

## ADENDO (2026-10-23) — SB ON real: mapped path + PatchGuard vivo

Ambiente virou SB ON (firmware) — Vanguard exige. Consequencias:
- EfiGuard/bootkit morto com SB; HvCoreR15 BOOT_START unsigned = repair loop
  (winload 0xc0000428). Servico deixado start=disabled. Carga vigente:
  **kdu -prv 30 (AMDRyzenMasterDriver) -map**, funciona com SB ON (VBS off).
- **PatchGuard VIVO** (EfiGuard nao desarma mais): 0x109 Arg4=0x18 (notify
  callout modification) pegou PsSetLoadImageNotifyRoutine de imagem
  nao-listada ~26-40min pos-map (BSOD 15:27, dump 102326-13234-01).
- Fix v0.41: caminho mapeado NAO registra image-notify por default (gate
  StealthImageNotify=1 so p/ diagnostico). Soak validacao: 90min mapped-idle
  limpo, canal stealth vivo, zero dumps. Risco residual: hook MajorFunction
  do \Driver\Null pode dar 0x109/0x1c (driver-object corruption) — se
  ocorrer, canal migra p/ shared-memory polling (zero superficie PG).
- kdnet impossivel com SB (debug flag bloqueada). Diagnostico: dumps +
  probe-pull + canary.

## ADENDO 2 (2026-10-24) — B3: captura P0 vgk sob resident (probe-pull)

- Setup: v0.41 mapeado (kdu prv30) + resident 0xFFE wd=600 + NESTED_PROBE=1,
  vgk RUNNING (SB on). Sistema estavel durante toda a captura.
- CAPTURA: vgk sonda RDMSR 0x4B564D00 (KVM para-virt MSR base, "KVM\0" LE)
  de vgk+0x2E26B7, ~0.6/s continuo. Nosso fallback = #GP(0) = comportamento
  bare metal. Primeiro check de VM-detection do vgk verificado EM VIVO.
- OPEN: como o SVM_EXIT_MSR e' entregue para MSR fora das faixas da MSRPM.
- Detalhe completo no vault: BYOVD-evidence-gaps.md (captura 2026-10-24).

## ADENDO 3 (2026-10-24) — root cause 0x1E: SEH morto em imagem mapeada

Dumps 102226-9109-01 e 102226-12984-01 (10/22 noite, ctx VALORANT): 0x1E
KMODE_EXCEPTION_NOT_HANDLED em nt!ProbeForWrite/AV com retorno em imagem
NAO-listada (nossa, mapeada). Mecanismo: imagem mapeada via kdu nao entra na
PsLoadedModuleList/inverted function table -> RtlLookupFunctionTable falha
-> SEH nao despacha NEM sob __try/__except -> qualquer fault vira BSOD.
Fix v0.42: caminhos de memoria do CE e proberead migrados p/ MmCopyVirtual
Memory / MmCopyMemory(PHYSICAL) (NTSTATUS, sem excecao). Regra dura
documentada na skill hv-stack: SEH proibido no caminho mapeado.
IFT registration REJEITADA (tradeoff stealth: IFT enumeravel por AC).
Validacao runtime: src/tests/scripts/validate-v042.ps1 (bench sem jogo).

### d1 (102226-9109-01): call indireto para pagina nao-mapeada (escopo parcial)
Cadeia ffffc60f`9dcbd5dc -> ffffc60f`9dcbeb8f (mesma imagem nao-listada, ~5KB
de distancia, alvo unmapped) — nao e' vgk (listado, outro range). Regime de
ontem (pre-v0.41): multiplos maps encadeados + image-notify ativo. Hipotese:
elo de cadeia de hook stale entre instancias de map. Mitigacao vigente:
hv-load.ps1 impede map duplo (checa canal antes), image-notify fora do
mapeado (v0.41). Se recurrir sob v0.42+: reabrir com dump full.

## ADENDO 4 (2026-10-24) — bisseccao resident-freeze (ambiente novo SB-on)

Contexto: apos o dia de mudancas (SB on, Vanguard ativo, varios freezes),
resident full-config voltou a freezar em <25s (3x, v0.42/v0.43 probe on).
A/B com binario v0.40-probe (estavel de manha, leg D 10min limpos) TAMBEM
freezou a tarde => NAO e' regressao de codigo v0.42/43; o ambiente mudou.

Pernas (v0.43 base, resident 0xFFE wd=300, bench 19045 SB-on, vgk degraded):

| Perna | Flags | Resultado |
|---|---|---|
| MINIMAL | tudo off | estavel |
| +CPUID | so CPUID | estavel |
| +TSC | CPUID+TSC | estavel (105k exits, eject limpo) |
| +NPT_EXTRAS | +shadow per-vCPU | estavel (102k exits, eject limpo) |
| +HIDE_VMM | full features, probe off | estavel (101k exits, eject limpo) |
| +PROBE | NESTED_PROBE=1, probe-instr off | **FREEZE <25s** |

Conclusao: no ambiente atual NESTED_PROBE=1 e' letal mesmo sem work item e
sem probe-instr (o ring record em si, em root mode, sob carga — mesma
familia da fase 6.5; o probe-pull moveu o flush p/ PASSIVE mas o PRODUTOR
segue no vmexit). Regra: NESTED_PROBE so em diagnostico controlado com
expectativa de freeze. Producao = probe OFF (default desde v0.36).

Adicional: canal stealth morreu 3x sem resident/vgk — v0.43 adiciona
watchdog self-healing (detecta, classifica RESTORE vs SOBRESCRITA, re-arma,
loga C:\hvstack_v2\logs\channel-watchdog.log; slot VA/PA logados no install
para NPT write-watch futuro).

## ADENDO 5 (2026-10-24) — protocolo vgc<->vgk mapeado (sniffer em jogo ao vivo)

Captura com jogo ativo (v0.44, sniffer pass-through em \Driver\vgk):
- DOIS canais: JOGO fala direto com vgk: 0x22C038 in8/out8 ~80/s (heartbeat
  liveness — o critico); vgc: 0x22C00C (8/12), 0x22C098 (38/9), 0x22C014
  (16/16) + ~16 codigos raros de init/config.
- Sem jogo: vgc so manda 2 IOCTLs no start e para.
- exit 59 = heartbeat quebrado (ScanThread/liveness); LUNE confirma:
  vgc valida CONTEUDO (resposta errada = exit 0x94); publico: device nome
  antigo "gobbledygook" (1.19.1 = vgk_PLZNOHACK), 55 IOCTLs RC4.
- v0.46: sniffer agora captura CONTEUDO (out-buffer hex, 32B) dos 4 codigos
  quentes, filtro por mudanca (FNV) + amostra 1/256. Proxima sessao de jogo
  responde: heartbeat estatico (replay puro) ou nonceado (spoof assistido).

## ADENDO 6 (2026-10-24) — v0.46c sniffer com conteudo + write fisico invisivel em lobby

- Sniffer completion corrigido (v0.46c): completion no slot CORRENTE com
  save/chain da original (o "next" nunca dispara em hook de dispatch).
  Conteudo das respostas do vgk capturado ao vivo.
- Estrutura das respostas (RC4 keystream reutilizado): heartbeat 0x22C038 =
  [5B variantes][FF039F constante]; constante = plaintext fixo sob keystream
  reutilizado (campo "saudavel"). Variante = provavel contador/timestamp.
- WRITE FISICO (v0.45, CR3-walk+PHYSICAL) no processo do jogo em lobby:
  mesmos bytes no header E bytes diferentes no .text (acidente, restaurado):
  sessao viva 13+ min (janela de morte anterior era <90s via API hooked).
  => o kill de ontem era o IAT hook em MmCopyVirtualMemory (LUNE confirmou
  a existencia do hook). Lobby != partida: validacao em match pendente.

## ADENDO 7 (2026-10-24) — CONFIRMADO: freeze com jogo = taxa de exits CPUID

Game-mode build (HV_BISECT_NO_CPUID=1) + resident 0xffe + jogo no The Range:
- Taxa: ~1,3 exits/s (vs ~500.000/s com CPUID interceptado = flood do vgk).
- 5+ min estavel, jogo vivo, zero freeze, eject limpo.
- CAUSA RAIZ CONFIRMADA: o freeze de resident+jogo era o flood de CPUID
  exits (vgk chama CPUID ~70k/s), nao incompatibilidade SVM.
- DECISAO: sessoes com jogo = game-mode (CPUID nativo) como default.
  TODO: preset "game" no build bat + soaks longos game-mode+jogo.

## ADENDO 7b (2026-10-24) — CORRECAO: hipotese da taxa FALSIFICADA

O adendo 7 concluiu cedo demais. Com game-mode (CPUID nativo, ~1,3 exits/s)
o resident+jogo no The Range CONGELOU em ~7-8 min (tela preta, sem dump,
hard reset manual). Com CPUID interceptado era ~3 min. Logo: a taxa de
exits atrasou mas NAO e' a causa. Fato: lobby+resident 13 min OK; Range+
resident congela (ambas as builds). Suspeita seguinte: carga 3D/GPU
(dxgmms2) ou rampa de scan do vgk em 3D. Resident+jogo segue PROIBIDO.
A taxa de exits segue valendo como overhead, mas nao como causa do freeze.

## ADENDO 8 (2026-10-24) — plano de estabilizacao (planner+reviewer) — portao sintetico

Origem: /home/hermes/hv1-plano-estabilizacao-2026-10-24.md + review
(hv1-plano-review-2026-10-24.md, APROVADO-COM-RESSALVAS).

Hipoteses do freeze resident+Range (sem dump, tela preta):
- H1: NPF livelock em regiao NPT-shadow sob carga 3D (dxgmms2 varre fisica).
- H4 (nova, reviewer): wedge de timer/DPC/watchdog — explica freeze mudo
  mesmo a 1,3 exits/s (watchdog thread self-heal / regras r7/r12 da casa).
- H3: scan profundo do vgk em 3D tropeca na nossa imagem/shadows.

Testes discriminadores (pernas >=15 min — 2x o freeze observado; 3 min NAO
discrimina):
- T1: resident game-mode + carga 3D sintetica SEM Vanguard (boot stock, NAO
  abrir Riot Client; vgk/vgc STOPPED). Congelou -> bug nosso (H1/H4). Limpo
  -> ingrediente e' o vgk (H3).
- T2: mesmo T1 com build HV_GAME_NOSHADOW=1 (NPT 1:1 puro, sem shadows).
- H4: mesmo T1 com HV_BISECT_NO_WATCHDOG=1 (sem watchdog thread; efeito
  colateral: desliga o drain do sniffer de conteudo).
- Instrumentacao de toda perna: heartbeat winup-signal (gap>40s=freeze) +
  stall por VmExitCount+LastGuestRip (rip= em hvctl status; RIP em root =
  wedge nosso; em guest = IRQ nao entregue).
- Simulacro de scan (sem jogo): CR3-walk fisico massivo multithread (12
  threads pinnadas) lendo shadow GPAs + RDMSR 0x4B564D00 a 1kHz.

Arquitetura decidida: SVM-EFEMERO por janela (NPT split) e' o alvo;
resident-continuo-com-jogo REBAIXADO a ferramenta de dev. O2 (write sob
SVM-efemero) BLOQUEADO ate a causa raiz do freeze estar morta (janela curta
nao contorna livelock); janela armada alvo <2s (ScanThread 30s).

Ordem de marcos: M1 (spoof heartbeat 0x22C038, mapped sem SVM; aceite: lobby
10 min, ~80/s atendidos pelo hook, zero chegando ao vgk, sem kick) ->
O1 (CE write fisico em partida; CONTA BURNER obrigatoria + cooldown 48-72h
pos qualquer kick/VAN por delayed ban waves) -> M2 (neutralize callbacks +
spoof ativo; aceite verde-lobby + 1 partida curta) -> O2.

Portao: binario novo so gasta sessao de jogo depois de T1+simulacro limpos.
Soak mapped com hook do vgk armado SEM jogo >=40 min antes de M1 (PG 0x1c).

Flags novas no build: HV_GAME_NOSHADOW=1, HV_BISECT_NO_WATCHDOG=1.
Binarios do portao: C:\hv\HvCore_v2-gamemode.sys / -gm-noshadow.sys /
-gm-nowd.sys.

## ADENDO 9 (2026-10-25) — CAUSA RAIZ DO FREEZE: NptHideVmmPages (CONFIRMADO A/B)

Evidencia: BSOD HVR1 102426-9171-01.dmp = CPU2, exit 0x400 (NPF),
err=0x100000004 (user, not-present), GPA 0x1A2508F98 (RAM ~6,6GB).
Mecanismo (npt.c NptHideVmmPages): tabelas NPT sao SPAs alocados pelo guest
(launch); esconde-las no NPT limpa NPT_PRESENT em GPAs que o guest ainda
considera RAM usavel. Sob pressao de memoria (churn 3D / The Range) o
Windows toca a pagina minada -> #NPF -> freeze/HVR1. Idle nunca toca ->
estavel por horas. Explica TODO o historico (lobby OK, Range morre,
'taxa de exits' era coincidente).

A/B no churn sintetico (d3d12-churn 512MB/ciclo):
- hide=1: morte em ~2min (freeze) e ~5-8min (BSOD HVR1)
- hide=0: 16 MIN limpos, 44567 ciclos, 22,8 TB churneados, resident vivo

FIX PRODUCAO (v0.48): HV_NPT_HIDE_VMM default OFF no build bat (ligar =1 so
p/ diagnostico). DIVIDA DE STEALTH: tabelas NPT ficam legiveis no fisico do
guest — vgk pode reconhecer estrutura NPT AMD em varredura fisica. Mitigacao
futura: alocar tabelas em faixa fisica fora do mapa do guest (ex.: topo de
RAM reservado via boot) ou ofuscar layout. Track: fila de stealth.

Pendente: validacao resident+The Range com hide=0 (sessao de jogo — portao
sintetico PASSOU, autorizada a proxima sessao).

## ADENDO 10 (2026-10-25) — resident+The Range VALIDADO com v0.48

Resident 0xffe (wd=1800) + Valorant no The Range: 29 min continuos, jogo
vivo, ~1,3 exits/s, zero anomalia. Cenario que morria em 3-8min passa
dobrado. Resident+jogo LIBERADO (build v0.48 = game-mode + hide OFF).
Fecha a saga do freeze: causa raiz (Adendo 9) -> fix -> portao sintetico
-> validacao real. Proximo: M1 (spoof heartbeat) na proxima sessao; O1
(write em partida) so em conta burner.

## ADENDO 11 (2026-10-25) — plano modulo M fundido (planner+reviewer), rota RELAY-FIRST

Artefatos: /home/hermes/hv1-plano-moduloM-2026-10-25.md + review
(hv1-plano-moduloM-review-2026-10-25.md, APROVADO-COM-RESSALVAS) +
analise do heartbeat (hv1-analise-heartbeat-2026-10-25.md).

- U1 RESOLVIDA offline: variante do 0x22C038 = contador/timestamp monotonico
  (bytes0-3 fast, byte4 step ~0,13s, bytes6-7=039F const), keystream RC4
  fixo por sessao. NAO e nonce. 8.812 amostras.
- ROTA PRIMARIA = relay/passthrough seletivo: vgk intacto responde heartbeat
  (conteudo+timing nativos, assinatura zero). Spoof v0.50+ = CONDICIONAL
  (so se M2-shadow mostrar heartbeat morto).
- Ordem: G0 (soak PG 40min hook armado sem jogo; inclui validar ARM do
  neutralize sozinho) -> M2-shadow (neutralize callbacks + observar se vgk
  segue respondendo 0x22C038 — gate G-M2S, 1 sessao burner) -> heartbeat
  vivo: M2-armado (vgk killer pronto); morto: rota spoof (T-M1.x).
- Orcamento: 2-3 sessoes burner (era 4-5). Conta burner + cooldown 48-72h.
- ARM do neutralize auditado: existe (v0.32 manual/v0.34 auto), fail-closed
  (bounds-check, dry-run sem escrita, registry gate default 0).
- v0.49 (este commit): ring 256 + drops visiveis no log; [WIN] por ciclo
  (hb + 0x22C00C/098/014/034) p/ detectar mudanca de padrao pos-neutralize
  (risco R3); T-M4 watchdog no slot do vgk (RESTORE/SOBRESCRITA + re-arm,
  log em mo-vgk-sniff.log); VA/PA do slot logados no install.
- O2 (SVM-efemero) segue BLOQUEADO ate M2 verde-lobby + 1 partida curta.

### Adendo 11.1 — G0 VERDE (2026-10-25)
Soak 45min v0.49 mapeado + hook MajorFunction[14] \Driver\vgk armado, SEM
jogo: zero 0x109/0x1c, zero eventos [SNIFF-WD] (vgk nao auto-verifica a
propria dispatch table), canal vivo. Hook do vgk liberado p/ sessoes com
jogo. Proximo: M2-shadow (1 sessao burner).

## ADENDO 12 (2026-10-25) — modulo M FECHADO como intel; neutralizacao ativa CONGELADA

M2-shadow executado (lobby, 2026-10-25 ~00:00 local):
- neutralize 0 0x9 (callbacks+ARM): taken=0x1, 4 callbacks removidos.
- Heartbeat 0x22C038 NUNCA parou (2-5/ciclo continuo pos-ARM) — liveness OK.
- Burst 0x22C098 x37 ~1min pos-ARM = telemetria de tamper do vgk -> VAN 128.
- CONCLUSAO: deteccao e' por CONTEUDO/telemetria, nao por heartbeat. Remover
  callbacks nao quebra o protocolo; o vgk REPORTA a violacao.
- DECISAO (Felipe, 2026-10-25): M = modulo de inteligencia (sniffer +
  watchdog do slot — ja entregue e validado). Neutralizacao ativa CONGELADA
  (custo de conta nao se paga; O ja entrega o produto sem tocar no vgk).
  Spike futuro se necessario: relay+filtro suprimindo telemetria 0x22C098.
- Foco total: modulo O. Proximo marco = O1 (write fisico em partida real,
  conta burner, cooldown 48-72h se kick/VAN).

## ADENDO 13 (2026-10-25) — O1 VALIDADO: CE write fisico invisivel em partida real

Swiftplay completa com v0.49 mapeado (sem resident — CE e' mapped-only):
- 00:13 UTC: write same-bytes .text (base+0x1000) -> partida segue.
- 00:18 UTC: write REAL CC CC CC CC no .text + restore imediato -> ok.
- Partida inteira sem kick/VAN; vgc Running. Baseline antigo (API hooked)
  morria <90s. CR3-walk fisico + MmCopyMemory PHYSICAL/MmMapIoSpace =
  invisivel ao Vanguard em jogo real.
- OBS: teste foi na conta principal (decisao do dono); cooldown de
  observacao 48-72h por delayed ban wave segue recomendado antes de
  repetir testes de escrita.
- MODULO O FUNCIONALMENTE PRONTO: attach/read/write invisiveis em campo.
  Restam (nao-bloqueantes): scan de valores, pointer-map, O2 (janela SVM).

## ADENDO 14 (2026-10-25) — cooldown ignorado (decisao do dono); modulo O avanca: WALL

Decisao do Felipe: ignorar a janela de cooldown 48-72h; risco aceito.
Proxima frente: attach do modulo CE em features — comecando por WALL
(ESP/radar: posicoes de jogadores lidas via CE read fisico).
Roteiro: (1) validar mo_cli scan em processo do jogo; (2) localizar a
cadeia de entidades (UE4: GObjects/GNames/actors) no binario atual;
(3) extrair posicoes; (4) world-to-screen + overlay (radar primeiro).
