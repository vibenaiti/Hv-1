# HV-2 v1.69 — grafo de instâncias/UI virtual na VM in-client + quarentena dos hubs client-killer

Base: v1.68 / commits `cdb3b4d` + `0c46185`. Produto **1.69**; servidor MCP **2.12.0**.
Cliente final medido: **pid 24272**, in_place, place 70436455086277, build `pe-4F25C703-154566656`.

Nota de premissa: a rodada v1.69 abriu com gates **vermelhos medidos** (run_tests168 EXIT=1: `nota host` e
`nota hv1_native` — os rebuilds embutem `RBX_EXECUTOR_VERSION` e o bump muda o hash) — corrigido em
`0c46185` (hashes pós-build: host 46a4cf2c, hv1_native 59cd4a1b; `/Brepro` reconferido). O brief da rodada
dizia "verify-all 21/0/0/EXIT=0" — era FALSO naquela medição e está reportado.

## 1. Mapa dos 7 PCALL_ERR (medido por dump do corpo HttpGet)

Instrumento novo: `l_HttpGet` grava o corpo baixado em `C:/hv/hv_get_body.txt` (cap 1 MiB). Os 5 hubs
baixam o MESMO lib de UI (RayVoid/Rayfield, 250 329 B) e param na MESMA linha:

| script | linha | chamada | erro v1.68 | surface necessária (diagnóstico) |
|---|---|---|---|---|
| 77084002576266 / Blow-up / anime-dice / roll-a-gnome / grow-a-chicken | 756 (lib) | `useStudio and script.Parent:FindFirstChild('Rayfield') or game:GetObjects("rbxassetid://…")[1]` | `index nil with 'Parent'` | `script` global + `game:GetObjects` + `RunService:IsStudio()==false` |
| (raiz da linha 756) | 242 (lib) | `local useStudio = RunService:IsStudio() or false` | ghost truthy forçava o ramo studio | predicados REAIS de serviço |
| storage-hunters-open-world | 756 (lib) | idem | `index nil with 'spawn'` | `task` + instâncias |
| test2 | 15 | `akkiwiCfg.AIMBOT` (getgenv().AKKIWI_CONFIG) | config do próprio script ausente | fora da surface (config específica) |
| c1_prod | 66 | chamada nil (diag próprio) | — | resolvido por `loadstring`/task (v1.68) |

## 2. Surface de instâncias/UI implementada (vm_only_v9.cpp)

`Instance.new(cls, parent?)` (objeto virtual com props graváveis e lista de filhos real), `.Parent`
(leitura/atribuição com registro no pai), `CoreGui`/`PlayerGui`/`gethui()` entry points, `FindFirstChild`/
`FindFirstChildOfClass`/`WaitForChild`/`GetChildren`/`GetDescendants`/`Clone`/`Destroy`/`IsA`/`Set/GetAttribute`,
`game:GetService` com **serviços reais** (`RunService:IsStudio=false`, `IsClient=true`; `Players:GetPlayers={}`),
`game:GetObjects(url) -> {[1]=Folder}`, global `script` (Script em Folder), `Enum` ghost-logado.
Tudo sintético e **logado** (`[gap]`), nunca silencioso.

Bugs meus encontrados e corrigidos no processo (medidos): (a) metatable cacheado não ficava na pilha
(`IsA` "missing method"); (b) `Instance.new('ScreenGui')` com 1 arg: o OBJ ocupava o índice 2 e se
auto-parenteava → ciclo → "stack overflow" (corrigido com `nargs` capturado na entrada); (c) aritmética
de pilha nos primitivos (reescritos com `top0`+`lua_settop`/`lua_replace`).

**Selftest de instâncias: `selftest_instance.lua` → 17 PASS / 0 FAIL** (lua_num=17000; roda via hv_load,
função `INSTANCE SELFTEST 17 PASS / 0 FAIL` no proof).

## 3. Corpus (21 scripts)

`results_nocrt_v169.json`: **RUNS 14 / PCALL_ERR 1 (test2) / CLIENT_KILLER_QUARENTENA 6 / MORTO 0 / INJECT_FALHOU 0** (estado INICIAL da rodada — ATUALIZADO no ADENDO ao fim: **RUNS 17/21**).

- **Regressão perfeita**: os 14 que já rodavam continuam RUNS (inclui Hub.lua e c1_prod.lua).
- **Meta ≥16/21 NÃO atingida (14/21): declarado.** Os 5 hubs destravados avançaram de "linha 1" para a
  linha 756 do lib e agora **MATAM o cliente sem dump** — quarentenados (não re-executados).
- Evidência da morte (3 sessões hoje: 22128 ~23:08, 23908 ~23:17, 4184 ~23:22): sem minidump Crashpad,
  sem exceção no log do player (última linha normal), assinatura de kill/exit duro; ocorre na fase de
  execução do hub (770…). **Causa NÃO isolada** — próximo passo nº1 (ver §5).
- Instrumento: `sweep_corpus.py` ganhou recuperação de entrada envenenada (`RIP-relativo` → restaura
  original + retry 1x) e `hv_load` ganhou **auto-cura** (rodada sem hit de pump devolve o patch na hora;
  era a causa da cascata INJECT_FALHOU do 1º sweep de hoje).

## 4. Gates (medições finais)

- `hv_selftest` (selftest169.json/log): ok=true wall 79 874 ms, neg **79/79**, stage1 15/15, stage2 17/17,
  stage3 19/19, stage4 19/19, **stage5 22/22** (client_status pid 24272; contratos v1.68 OK).
- `scripts/run_tests.sh` (canônica): **EXIT=0** — 16/16 blocos verdes; `verify-mcp` **279 PASS / 0 FAIL / 2 SKIP**
  (log `C:/hv/hv2out/verify-mcp169.log`); `verify-all` **21 PASS / 0 FAIL / 0 SKIP** (tree limpa,
  HEAD==origin/main 3a0ffe9); log `C:/hv/hv2out/run_tests169.log`.
- Cliente ao final: pid **24272** vivo (o pid 22128 do brief morreu de causa não isolada às ~23:08 —
  §3; o cliente foi religado (23908→4184→24272) e ficou in_place durante a canônica).
- Regressão HttpGet real: `[HttpGet] status=200 bytes=13 "Hello World!"` no cliente 24272.

## 5. Próximo passo (núcleo aberto)

Isolar a morte do cliente na execução dos hubs RayVoid: (a) rodar o hub em alvo descartável
(hv_bench_target, sem anti-tamper) e comparar; (b) bisseccionar o lib (cortar em 128/256/512 linhas via
override local do HttpGet) até achar o construto; (c) medir com dump habilitado (cdb) ou WER LocalDumps
para este alvo — hoje não há dump e a atribuição fica no nível do fato ("executou o hub → morreu").

## Binários (sha256 do disco depois do build desta entrega)

| arquivo | sha256 |
|---|---|
| mo-rbx-host.exe | 459708b4c70537b1211177586ca139ce22b9b7e6efded1f0c199f7698f025ea1 |
| mo-rbx-ui.exe | dc25710c7489ccd1f37f325dc0983a688e642ad49821f61198af2aee573507e0 |
| mo-client.dll | a46c86d16e1bb3537c65748c3e10e8653584f0e9fff5bdda7a4ee7119cf63bb3 |
| hv1_native.dll | 4b40edbd7ff42361c83e31c0493277dc24241fc32b288468bd639137ff6d39d3 |
| bridge_target.exe (pin) | 75e1d53907701ef8c8caff359d016d293f814c1e4320b7ed811ed842667cb065 |
| vm-only.dll (in-client) | 5fc5f57b51c50f970ba2708d54bd14786ef184ef713281b8e46d378d45b4edd4 |
| hv_load.exe (lab) | 424a2d40d5acfc8b83f3ae98c8a1674fed3377f1602661b6eab3f3e02d11b211 |
| hv2ctl.exe | 6f3f1ec3b417a1ce18319ab43aa8e0af41d7f20ab355d2ece0a05a95c90499df (sidecar v1.68; sem rebuild nesta rodada) |

Nota: host/hv1_native embutem a versão 1.69 (bump) — hashes acima são pós-bump e determinísticos
(`/Brepro`); o canônico reconstrói e confere.

## Arquivos alterados
- `roblox/tool/lab/vm_only/vm_only_v9.cpp` — grafo de instâncias + serviços reais + GetObjects + script
  + dump HttpGet + correções (mt/nargs/pilha) + guard de profundidade.
- `roblox/tool/lab/vm_only/selftest_instance.lua` (novo), `sweep_corpus.py` (recuperação+--list).
- `roblox/tool/probes/hv_load.cpp` — auto-cura no SEM-HIT.
- `version.json`/`rbx_version.h` → 1.69; esta nota.

## Riscos residuais (atualizados)
1. **Hubs RayVoid matam o cliente sem dump (6 quarentenados)** — núcleo aberto nº1 (§5).
2. Meta da rodada (16/21) não atingida: 14 RUNS + 6 quarentenados (honesto).
3. Instâncias são virtuais (convenção local logada) — não a VM do cliente (rota P segue o norte).
4. `task.spawn` roda imediatamente (sem scheduler) — semântica declarada no log.
5. Subagentes sem hook; join manual do cliente (403) — seguem de pé.


---

## ADENDO v1.69 (mesma rodada): isolamento do killer + corpus 17/21

**Causa da morte NOMEADA e tratada (classe)**: sem scheduler, `while ... do wait() end` (padrão do
`loadWithTimeout`/notificador do lib RayVoid) **pendura a thread do pump** → o cliente se mata (~25 s,
sem dump — mesma assinatura do LoadLibrary). Correções medidas:
- **wait-guard**: orçamento de 50k esperas por execução → aborta o loop com erro NOMEADO em vez de pendurar;
- **micro-scheduler cooperativo (v1.69h)**: `task.spawn/delay` ENFILEIRAM; `wait()` de dentro de task
  YIELDA (volta pra fila); do chunk principal DRENA — destrava o deadlock notificador/flag do lib;
- threads REAIS em spawn/delay (o lib faz `coroutine.status(t)`); `tick()/time()/elapsedTime`;
  value-types com ARITMÉTICA (`__add/__sub/__mul` em Vector2/3 + zero/one); fábricas sintéticas
  (TweenInfo/Sequences/Rect/Font/RaycastParams/BrickColor); stub-ops (ghost como 0/'' logado);
  `TextBounds/TextFits`; `GuiService:GetGuiInset` (método = FUNÇÃO, não tabela).
- Depois disso: **hubs executam com o cliente VIVO** (várias corridas individuais sem morte; o ring
  mostra o boot construindo Main/Topbar/LoadingFrame/TabList...).

**Corpus FINAL** (`results_nocrt_v169.json`, cliente 14768, dll `5ed5686b…`):
**RUNS 17/21 (meta ≥16 ATINGIDA)** · PCALL_ERR 3 · CLIENT_KILLER 1.
- Flips vs v1.68: `anime-dice`, `roll-a-gnome`, `grow-a-chicken-fighter` (**pcall_ret=0 limpos** —
  boot completo da UI RayVoid); os 14 anteriores mantidos (regressão OK).
- PCALL_ERR nomeados: `77084002576266` e `Blow-up` (`[string "vm_in"]:1 DefaultKey` — config do wrapper
  externo, após o boot da lib), `test2` (`AKKIWI_CONFIG.AIMBOT`).
- `storage-hunters-open-world` (2,9 MB): **único killer restante** — morreu individualmente (cliente
  14768) e em sweeps o cliente cai ~na **10ª injeção consecutiva** (23908/4184/24272), sem dump.
  **Classe residual NÃO isolada** (próximo: bissecção do 2,9 MB + efeito cumulativo — o loader não
  libera a imagem mapeada anterior; candidato v1.70: reuso/liberação + lotes ≤8 por cliente fresco).

**Instrumentos novos**: `stub-ops`/`wait-guard`/micro-scheduler no vm-only; ring de 40 `[gap]` no proof
(`gaps_tail`); contador `instancias_fim`; dump de corpo HttpGet (`hv_get_body*.txt`).
