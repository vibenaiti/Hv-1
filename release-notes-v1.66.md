# HV-2 v1.66 — FECHAMENTO DOS 6 RISCOS RESIDUAIS DO v1.65

Base: v1.65 / commit e9c781a. Produto 1.66; servidor MCP **2.12.0** (manifesto 32 módulos).

## Ganho medido (mcpbench166 antes/depois, mesma máquina/cliente pid 11256)

Nota de ambiente: a sessão pid 11256 caiu com 0xC0000005 (exit code do próprio cliente, alive 8,8 h) durante
um gate; o cliente foi religado no MESMO place 70436455086277 (pid 14588) para os gates finais. As medidas
antes/depois acima são da sessão 11256; o selftest final rodou na 14588.

Artefatos: `C:/hv/hv2out/v166/mcpbench-before.json` (servidor v1.65 + hv2ctl v1.65),
`mcpbench-after.json` (v1.66), `mcpbench-compare.json`. Harness: `roblox/mcp/mcpbench166.js`
(JSON-RPC real por stdio; tokens = chars/4, declarado).

| risco | antes (v1.65) | depois (v1.66) | ganho |
|---|---|---|---|
| R1 primeira chamada de processo MCP novo | 434/433/420 ms (p50 **433 ms**) | 31/28/30 ms (p50 **30 ms**) | **−93,1%** (selftest: 29 ms) |
| R2 chars por `hv_dm` | **2 085** chars (tokens~521) | **1 483** chars (tokens~371) | **−28,9%** (−150 tokens) |
| R3 âncora vencida | sem idade máxima; teleport silencioso não detectado | revalida log+hash em **27 ms** (vs 213 ms de varredura); dhash errado = `content_hash_mismatch` | fail-closed |
| R4 oráculo truncado | `truncated_checks=true` sem aviso | `warning=ORACLE_TRUNCATED` + `destrava` (--oracle-max/--start/--end); default 4096→**8192** | explícito |
| R5 lote com mutação real | política só durante; sem `dry_run_all` | política **simulada por item antes** do lote; `dry_run_all=true` default; real exige 3 opt-ins | pré-exec |
| R6 page-in | erro nomeado, pouco documentado | schema de `hv_read` documenta CR3/RPM/`ERROR_READ_FISICA`+`fallback_tried` | doc |

## O que mudou, por risco

### R1 — primeira chamada <100 ms (medido 30 ms)
O custo frio era **smap (~270 ms) + targetFor (~115 ms)** (boot_id via wevtutil + sha256 de um exe de
143,8 MB) + `tasklist` (~100 ms) no envelope, não o `dm`. Duas correções:
1. **Cache persistente da identidade da sessão** (`C:/hv/hv2mcp-session-proof.json`): guarda
   `{pid, sid, build, exe(path,size,mtime), target_id/hash/components}`. Revalida pid vivo, sid, build
   (contra a âncora do dm) e o fingerprint do exe. TTL 120 s; build_hash novo/sessão nova invalidam.
2. `ledger.proofOf` usa o `target` já resolvido na sessão (não rechama `targetFor`), e `tasklist` só é
   consultado para risco mutate/inject/release/driver (leitura não paga 100 ms por nada).
Limite declarado: a **primeira sessão** (sem cache) ainda paga ~433 ms uma vez; o alvo de 100 ms vale para
todo processo MCP novo depois que a sessão foi medida. `refresh`/cliente reiniciado invalidam o cache.

### R2 — resposta do dm 28,9% menor
Compacto por default: saíram `dm_cache` (cópia de `cache`), `age_kind` (constante), `dm_source`
(redundante com `cache.hit`), `cache.source/stale_reason/captured_at/anchor` (diagnóstico), `sess.ts`,
`sess.age_s` (fica `session_age_s`), `sess.dm` (duplica `datamodel`) e o caminho completo do exe (basename).
Ficaram: `datamodel, place_id, game_id, workspace, job_id, server, cache.hit, cache_age_ms,
session_age_s, sess{pid,base,build,sid,exe basename}`. `verbose=true` devolve o formato v1.65 completo
(2 023 chars medidos no harness). `hv_where` continua com `age_kind`/`dm_cache`.

### R3 — âncora com idade máxima + hash de conteúdo
`DmAnchor` ganhou `dhash` (FNV-1a de vftable + job_id + server + workspace + place/game) e `max_age_ms`
(default **5 000**; `--max-age-ms`/`hv_dm max_age_ms`). Vencida, revalida **log place_id + hash** e renova
`ts` sem varredura (27 ms); se o log mudou (teleport) ou está indisponível, rejeita nomeado
(`place_changed`/`anchor_expired_log_unavailable`) e reancora por varredura (213 ms). Conteúdo silenciosamente
diferente → `content_hash_mismatch` (nunca serve ponteiro velho). Selftest `teleport_silent_change` cobre os
dois caminhos.

### R4 — truncamento do oráculo explícito
Default `--oracle-max` 4096 → **8192**; quando trunca, a resposta traz `warning:"ORACLE_TRUNCATED"` e
`destrava:"aumentar --oracle-max ou restringir o universo com --start/--end"` (além de
`truncated_checks=true`). Selftest força `oracle_max=1` com 10 hits e confere `checked=1` + warning.

### R5 — política antes do lote + `dry_run_all`
Nova fase `policyPreflight`: para cada item, `POL.decide({simulate:true})` **antes de executar qualquer
item**; negação vira item `preflight=true` com `code` (ex.: `POLICY_DRY_RUN_REQUIRED`) e nada roda.
`dry_run_all` é `true` por default e explícito no schema: mesmo `allow_confirm=true + confirm=true` só faz
plano; execução real exige `dry_run_all=false + allow_confirm=true + confirm=true` (e a política real
redecide no item). Selftest `batch_policy_preflight` cobre os dois caminhos.

### R6 — page-in documentado
`hv_read` no schema: CR3-walk (físico) e RPM (page-in); fallback automático com `method=rpm_fallback`/
`page_in=true`; `--rwm` força RPM; se ambos falharem, `ERROR_READ_FISICA` + `fallback_tried=true` (nunca
zero silencioso). Nenhum código novo (já coberto por `page_in_fallback`).

## Ciclo de vida do cliente Roblox (`hv_client`) — bloqueio operacional crítico resolvido

Ferramenta nova no MCP: `hv_client` com `op=status|start|stop|restart|wait_ready|join`.
O processo é a fonte da verdade; `hv2ctl dm` decide se há DataModel.

- `status`: `tasklist` + `hv2ctl dm` + logs. Devolve `pid/pids`, `alive`,
  `state=closed|gamelib_or_loading|in_place`, `place_id/datamodel` quando em jogo, `build/session_age_s`,
  `anchor`, `auth_403` (lê o log do player) e `last_crash_log`.
- `start`: sobe o binário instalado com `RobloxPlayerBeta.exe --fast` (cai no gamelib) e espera o processo.
- `stop`: WM_CLOSE (`taskkill /PID`) e, se o cliente ignorar, `taskkill /F`; confirma `pids_after=0`.
- `restart`: stop + start.
- `wait_ready`: faz polling de `hv2ctl dm` até `in_place` ou `timeout_ms` (o join manual no gamelib conta).
- `join`: tenta o deep link `roblox-player:` do Fishstrap e, sem ticket (`gameinfo` vazio), devolve
  `MANUAL_JOIN_REQUIRED`; o clique no tile do gamelib continua manual (o handler do Windows é
  `Fishstrap.exe -player "%1"`, e sem ticket ele responde 403).

Medido agora (`C:/hv/hv2out/client_lifecycle_v166.json`, servidor 2.12.0, cliente 23684):
`status` 311 ms (gamelib) · `stop` 1 834 ms → `pids_after=[]` · `status` fechado 78 ms ·
`start` 278 ms → pid 7796 · `restart` 3 133 ms → pid 9300 · `wait_ready` 3 557 ms → `WAIT_READY_TIMEOUT`
(gamelib) · `join` 3 562 ms → `MANUAL_JOIN_REQUIRED` · `status` final 108 ms, `auth_403=false`.
O teste marca `ok=true` em 9/9 checks (`status_before_gamelib`, `stop_zero`, `status_closed`,
`start_pid`, `status_started_gamelib`, `restart_pid`, `wait_timeout`, `join_manual`, `final_state`).

Ponto fraco declarado: `hv_client` NÃO clica no gamelib; o join continua manual e o gate de selftest
completo ainda exige um cliente em jogo. `wait_ready` é o contrato para o operador clicar e o MCP seguir.

## Causa raiz do crash do cliente (resolvida)

O `mcpgate` sobe o servidor com **`HV2_MODE=bench`**. O caso novo `batch_policy_preflight` mandava uma
mutação **real** (`dry_run:false, confirm:true, allow_confirm:true, dry_run_all:false`) em `va: dm`.
Em `lab` a política nega (`POLICY_DRY_RUN_REQUIRED`); em `bench` ela **permite**, e o `0x00` no DataModel
derrubava o cliente no mesmo ponto (`RobloxPlayerBeta_exe+0x1c436bb`, `cmp [r8+10h],64h` com r8=0).
Era o stage5 1 falha + o crash de todas as sessões. Correção: o caso usa `target_id` divergente
(`POLICY_TARGET_MISMATCH`), negado em lab E bench, sem executar nada no alvo.

Além disso, `hv_dm` ganhou `validate_only`: valida a âncora (build/pid/sid/dhash/idade) **sem** o rescan
ancorado de ~1,8 GB. Os casos de invalidação do selftest usam isso (rejeição em **24 ms** vs **213 ms** de
varredura), eliminando as três varreduras que o selftest disparava. O cliente pid 20900 sobreviveu ao
`verify-mcp` 278/0 com o servidor em bench.

## Skill hv2mcp-basics acoplada ao fluxo hv-1

Arquivo: `roblox/mcp/skills/hv2mcp-basics.md` (QUANDO ATIVAR, ORDEM CANÔNICA, SEGURANÇA, DIAGNÓSTICO,
CACHE, PADRÕES, ARMADILHAS, EXEMPLO, CRITÉRIO DE SUCESSO). Cobre `hv_client`, âncora do DM, dry-run,
`va:dm`, bench do gate, idades, oráculo, page-in, crash e gates.

Acoplamento real: hook `pre_llm_call` `roblox/mcp/skills/hv1_skill_hook.py` (instalado em
`$HERMES_HOME/agent-hooks/hv1_skill.py`). Detecta `hv-1|hv2mcp|hv_*|roblox|datamodel|place_id|
verify-mcp|hv_selftest` (forte) ou 2+ contextuais (`dm|crash|memória|mcp|cliente|place|bench|needle|
oracle|offset|selftest`). Injeta o texto completo na 1ª mensagem hv-1 da sessão e um lembrete de 500
chars depois; `#HV1_NOSKILL` desliga (A/B); log em `C:/hv/hv2out/hv1_skill_hook.jsonl`.
Instalador idempotente: `bash roblox/mcp/skills/install-hv1-skill-hook.sh` (copia o hook, allowlist,
`hermes config set hooks.pre_llm_call` com NOSTOP + skill). `hermes hooks list` mostra os dois.

Medido (`C:/hv/hv2out/hv1_skill_bench.json`): 6/6 prompts hv-1 injetados, 6/6 não-hv pulados,
precision 1.0, recall 1.0; full 8 493 chars, média **30,84 ms**; repetição na mesma sessão = 500 chars;
marcador `#HV1_NOSKILL` = 0 chars. Selftest `skill_hv2mcp_basics`: 5/5 seções, hook instalado,
match 8 493 chars em 49 ms, não-match 0 chars.

A/B em sessões Hermes one-shot (`hermes --cli -z`, mesma pergunta, rubrica de 12 itens):
baseline `HV1_SKILL_DISABLE=1` **9/12 em 20,0 s**; com skill **11/12 em 29,1 s**. Ganho de **+2 itens**
(`hv_client status` como primeira leitura, `va:dm` e idades separadas), **sem ganho de tempo** (o contexto
de 8,5 KB custa ~9 s neste n=1; ruído). Subagentes NÃO executam o `pre_llm_call` (log sem injeção), então
o A/B válido é o de sessão one-shot.

## Gates (verdes, cliente pid 22128, place 70436455086277 — mmo2)

- `hv_selftest`: **ok=true**, negativos **79/79**; stage1 15/15, stage2 17/17, stage3 19/19, stage4 19/19,
  **stage5 19/19** (18 antigos + `client_status` + `skill_hv2mcp_basics`). Wall ~62 s. JSON `C:/hv/hv2out/selftest166.json`,
  log `C:/hv/hv2out/selftest166.log`.
- `verify-mcp`: **279 PASS / 0 FAIL / 2 SKIP** (EXIT=0), com stage5 18/18 e os checks de cliente.
- `verify-all` (com build): **21 PASS / 0 FAIL / 0 SKIP** (EXIT=0) após o commit da árvore.
- `scripts/run_tests.sh` (canônica, 15 gates): **EXIT=0** — verify-prod 224/0/2, verify-wave 41/0/1,
  verify-mcp 279/0/2, **verify-all 21/0/0**. Cliente pid 22128 (mmo2) sobreviveu a suíte inteira (~18 min).

## Arquivos alterados
- `roblox/src/hv2ctl_ops.cpp` — dhash/idade máxima da âncora, `--max-age-ms/--verbose` no dm, cache compacto,
  `ORACLE_TRUNCATED` e default 8192.
- `roblox/src/rbx_core.cpp/.h` — `log_ids` (place/universe do log).
- `roblox/mcp/skills/` — `hv2mcp-basics.md`, `hv1_skill_hook.py`, `install-hv1-skill-hook.sh` (novo).
- `roblox/mcp/server.js` — `hv_client` (ciclo de vida), cache de sessão, `proofOf` com target da sessão, tasklist por risco, dm compacto,
  `dry_run_all` + policy preflight, schema `hv_read`/`hv_dm`/`hv_batch`. Versão 2.11.0.
- `roblox/mcp/ledger.js` — usa `s.target` quando presente.
- `roblox/mcp/selftest.js` — stage5 17 casos.
- `roblox/mcp/mcpbench166.js` — harness R1/R2/R4/R5 (novo).
- `roblox/mcp/mcp.manifest.json` + `roblox/tool/hv2mcp/` — 32 módulos.
- `version.json`, `roblox/include/rbx_version.h` — 1.66.

## Binários (sha256 do disco depois do build desta entrega)

| arquivo | sha256 |
|---|---|
| mo-rbx-host.exe | 888395dc11314ee103d0cc0266310fc8a01735a0bd0e6aea95c8595c248da383 |
| mo-rbx-ui.exe | dc25710c7489ccd1f37f325dc0983a688e642ad49821f61198af2aee573507e0 |
| mo-client.dll | a46c86d16e1bb3537c65748c3e10e8653584f0e9fff5bdda7a4ee7119cf63bb3 |
| hv1_native.dll | 6f2d155a3c59b149151045fae1c070c717567745c9ef3cef0bff4250282e214b |
| bridge_target.exe | 0b1c8ce43a6cb4b5373c8a4ff80122a8d83d26797ce686571335a40b79929539 |

`hv2ctl.exe` desta entrega: `C:/hv/hv2out/hv2ctl-v1.66.sha256`.

## Riscos residuais (atualizados)
1. R1: sessão sem cache (primeira vez após abrir o cliente) ainda paga ~433 ms; depois, 30 ms. Cache TTL 120 s.
2. R2: `policy` (~306) + `proof` (~600) dominam o payload; um modo "minimal" não foi aberto (fora do escopo).
3. R3: a revalidação por idade depende do log do cliente; sem log, fail-closed com varredura (213 ms). A
   âncora continua sendo arquivo compartilhado (último escritor vence); a validação por conteúdo impede
   servir ponteiro inconsistente, não arbitra escritores concorrentes.
4. R4: padrões muito comuns ainda podem truncar; agora é explícito e com instrução de recorte.
5. R5: a política é aplicada duas vezes (preflight simulado + decisão real); o preflight não reserva
   lock/rate — uma negação por lock/rate só aparece na execução do item.
6. R6: se o SO negar `ReadProcessMemory` e o canal físico falhar, a leitura falha nomeada; não há terceiro canal.
7. `hv_client`: `start/stop/restart/status/wait_ready` são automatizados; o **join** continua manual — o handler
   `Fishstrap.exe -player "%1"` sem `gameinfo` (ticket) responde 403. `wait_ready` detecta o clique no gamelib.
8. `hv_dm validate_only` é teste/diagnóstico; a produção ainda reancora por varredura (~213 ms) quando a
   âncora é rejeitada.
9. `hv_client stop` pode precisar de `taskkill /F` quando o cliente ignora WM_CLOSE (medido: restart com
   `forced=true` em 1 de 2 stops).