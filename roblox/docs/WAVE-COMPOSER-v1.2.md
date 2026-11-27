# HV-1 v1.2 — Wave Composer, Performance Profiler, Community Hub

Laudo com números medidos. Gate do v1.2: `bash roblox/tool/verify-composer.sh`
Base preservada: `verify-prod.sh` (228) e `verify-wave.sh` (39) — nada foi afrouxado.

---

## 1. Wave Composer — JSON → Luau autocontido

**O que foi feito** (`roblox/src/rbx_composer.cpp`, núcleo puro sem dependência de Lua; linkado no
`hv_dr` **e** no host): parser JSON próprio + emissor que gera um script com o **Core Runtime inlined**
— o arquivo gerado não faz `require` de nada.

Primitivas implementadas, com validação de campo (nome desconhecido = erro, nunca ignorado):

| kind | campos | validação |
|---|---|---|
| `teleport` | `target:[x,y,z]`, `lock` | array de exatamente 3 números; erro nomeado diz qual índice |
| `afk` | `interval`, `action` (jump/move) | `interval` numérico > 0; `action` default `jump` |
| `mirror` | `players`, `hud` | booleanos; a travessia é a mesma do `ghost` do v1.1 |

**Uso pedido no briefing** (`hv_dr <pid> --compose my_wave.json`):

```
$ hv_dr 0 --compose C:/hv/v12_wave.json --out C:/hv/v12_wave.out.luau
COMPOSE_OK: 3 primitives -> 3577B Luau blob
COMPOSE_OUT: C:/hv/v12_wave.out.luau
```

O modo foi resolvido **antes** da resolução de PID: compor não toca no alvo, e `hv_dr 0 --compose`
chegava a morrer em `alvo nao encontrado` antes de compor — medido e corrigido.

**Prova de que o gerado é código de verdade:** compilado pelo encoder do cliente
(`hv_compile … client`):

```
COMPILE=OK fonte=3577 B formato=client blob=3656 B fnv1a=…
```

**Divergência declarada com o briefing:** o texto cita `1200B`. O medido é **3577 B** para 3
primitivas, porque o Core Runtime vai inline (era o requisito: "com o Core Runtime já injetado"). Um
blob de 1200 B só existiria com o runtime importado de fora — o que contradiz o requisito.

**Fail-closed:** primitiva desconhecida (`{"kind":"flying"}`), `target` com 2 elementos e JSON truncado
saem todos em `COMPOSE_FAIL` **sem gravar o script** — verificado no gate (`nao grava script: ausente`).

---

## 2. Performance Profiler — HV_CPU por hook

`roblox/src/rbx_profiler.cpp` mede, com `QueryPerformanceCounter` (`GetTickCount64` tem passo de
15,6 ms e mediria zero), o tempo gasto **dentro** de cada hook:

- `pcall` / `xpcall` — o wrapper do Script Debugger (inclui a chamada original)
- `require` — resolução do Virtual Module System (VM, disco ou rede)
- `heartbeat` — o tick hook (`instance_pump`: sinais + relógio do HUD)

Duas métricas separadas, porque confundi-las é o que faz um profiler mentir:

- `cpu_ms` = soma do tempo dentro dos hooks no frame (custo do executor)
- `frame_ms` = intervalo de relógio entre dois frames (a base do %)

`HV_CPU` = `cpu_ms` por frame. Medido no stress do Ace (100 operações de wave por frame, 20 frames):

```
ACE HV_CPU=0.080ms/frame max=0.152ms frame_ms=0.117 overhead=68.89% frames=20
ACE HOOK pcall calls=6000 total=2.058ms max=51.700us
ACE STRESS n=100 total=0.006ms per_call=0.06us
```

**0,080 ms/frame < 2 ms** → critério atendido com **25× de folga**. O `overhead=68,89%` NÃO é
overhead de jogo: o `frame_ms` aqui é o intervalo entre marcas sintéticas (não há render nesta
bancada), e o laço do teste é quase todo hook. Num frame real de 60 fps (16,7 ms) o mesmo 0,080 ms dá
**0,48 %**. O número honesto é o absoluto; o percentual depende do frame, e está publicado junto.

**Bug pego pela própria medição, no mesmo turno:** a primeira rodada deu `overhead=112,70%` — CPU
gasta dentro dos hooks maior que o frame inteiro, fisicamente impossível. Causa: `pcall` aninhado
(o runtime do composer faz `pcall` dentro de `pcall`) contava o mesmo tempo no slot externo e no
interno. Conserto: guarda de profundidade (`prof_hook_enter/leave`) — só o hook **mais externo**
registra, e o `require` participa do mesmo guarda. Regressão no gate:
`cpu_ms <= frame_ms (sem contagem dupla)` com `bad=0` em 30 frames.

**Segundo bug, também da medição:** `hv1.profiler.stress()` somava o tempo sintético no slot `pcall`,
então o relatório seguinte atribuía ao produto um custo que não houve. Agora o stress devolve
`total_ms`/`per_call_us` sem escrever em slot nenhum.

**HUD:** `HV_CPU: 0.08ms/frame` (formato verificado por regex no gate). `Instance.new` não existe
neste VM (ABSENT desde a v1.0), então o Ace tenta criar o `TextLabel` e, quando não consegue, emite as
mesmas linhas no console com `ACE HUD_MODE=console` — HUD que finge existir seria pior que a ausência.

---

## 3. Community Hub — `hv1://community/<autor>/<wave>`

Mesmo contrato do v1.1 (cache-first verificado por sha256, fail-closed), com dois namespaces:

| URI | cache local | URL |
|---|---|---|
| `hv1://marketplace/top_waves` | `C:\hv\marketplace\top_waves.luau` | `<origin>top_waves.luau` |
| `hv1://community/top_developer/ultimate_afk` | `C:\hv\marketplace\community\top_developer\ultimate_afk.luau` | `<community-origin>top_developer/ultimate_afk.luau` |

`HV1_MARKETPLACE_URL` continua sendo o endpoint do marketplace; o hub da comunidade é derivado
trocando o último segmento por `community/`, e `HV1_COMMUNITY_URL` sobrescreve. Sem esse detalhe, um
override de teste apontaria a comunidade para o diretório do marketplace.

Log pedido pelo briefing:

```
[log] MARKET_RESOLVED: community/top_developer/ultimate_afk -> 2.5KB blob
COMMUNITY_WAVE name=ultimate_afk author=top_developer blocked=COMMUNITY_NO_DATAMODEL
net=true bytes=2512 path=C:\hv\marketplace\community\top_developer\ultimate_afk.luau
vm_cache=true same=true
```

**Divergência declarada:** o briefing cita "2.1KB"; o medido é **2512 B (2,5 KB)** — a wave publicada é
a do repositório, e o número sai do arquivo.

`blocked=COMMUNITY_NO_DATAMODEL` é o cliente no menu (sem DataModel): a wave carrega, resolve e
responde com motivo nomeado em vez de estourar.

---

## 4. Ace v1.2 — `roblox/tool/baits/test_wave_composer.luau`

16 checks, `ACE DONE pass=16 fail=0`, compila pelo encoder do cliente (blob 5410 B):

```
ACE PASS composer.load_file (nil)
ACE PASS composer.nome (ace_v12)
ACE PASS composer.3_primitivas (3)
ACE PASS composer.primitivas_corretas (teleport,afk,mirror)
ACE PASS composer.core_runtime_inlined (3574 B)
HUD HV_CPU: 0.08ms/frame | teleports=0 afk=0 mirrors=0 err=0
ACE PASS profiler.hv_cpu_abaixo_de_2ms (0.080 ms)
ACE HOOK pcall calls=6000 total=2.058ms max=51.700us
ACE PASS community.require (table: …)
ACE PASS community.caminho_por_autor (C:\hv\marketplace\community\top_developer\ultimate_afk.luau)
ACE DONE pass=16 fail=0
```

---

## 5. Evidência

| Artefato | Caminho |
|---|---|
| Gate v1.2 (30 PASS / 0 FAIL / 0 SKIP) | `C:/hv/v12-composer-gate.log` |
| Suíte canônica (3 gates + v1.2) | `C:/hv/run_tests_*.txt` |
| Wave composto pelo gate | `C:/hv/v12_wave.out.luau` (+ `v12_wave.luac`) |
| Log do hub | `C:/hv/v12-hub-server.log` |

**Sobre "MCP":** continua sem MCP nesta rodada, medido: `mcp__hv2__hv_status` → `hv2ctl falhou`
(executado direto: `pipe hv2-ctl indisponivel (executor nao esta rodando)`); MCP de Studio exige
Studio aberto, e não há `RobloxStudioBeta.exe` nem `.rbxl` na máquina. O instrumento é o CLI do
produto (`mo-rbx-host.exe` / `hv_dr.exe`), o mesmo dos gates anteriores.

---

## 6. Pontos fracos auto-declarados

1. **`HV_CPU` é cpu dos hooks, não cpu do jogo.** Mede o que o executor gasta; não inclui script do
   usuário fora dos hooks nem o render. O percentual só é honesto com `frame_ms` real.
2. **O "frame" da bancada é sintético** (sem DataModel não há `RunService.Heartbeat`). Num cliente em
   jogo, `core:start()` conecta o Heartbeat e o `core:hud()` mostra o mesmo número com frame real.
3. **`afk`/`teleport` não foram exercitados com personagem real** nesta rodada (cliente no menu): as
   primitivas rodam, contam falha e não escrevem nada — o caminho de escrita (`hrp.CFrame`) fica
   provado só por código + `pcall`.
4. **Sem assinatura de autor no Community Hub**: a URI identifica o autor, mas não há autenticidade —
   qualquer blob com sha publicado é aceito, e o sha vem do mesmo host que o blob. Isso é integridade
   de transporte, **não** autoria.
5. **Composer não emite `require`**: waves compostas são autocontidas por desenho (runtime inline);
   reuso entre waves compostas só via hub.
6. **`mo-client.dll` continua sem rebuild** (fonte não mudou nesta versão; header do MinHook ausente
   no include path da bancada).