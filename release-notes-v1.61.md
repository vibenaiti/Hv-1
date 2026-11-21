# HV-1 v1.61 — MCP hv2 Etapa 2: EXECUÇÃO SEGURA (política, locks, dry-run, backup/undo, side effects, quarentena)

> Base `83c8e7d` (v1.60). Esta etapa NÃO adiciona primitiva de injeção, NÃO executa rota de driver, NÃO
> implementa multi-tenant/gateway/billing e NÃO altera o alvo. O que ela faz é tornar as tools mutantes
> existentes **seguras por contrato**: nenhuma delas executa sem decisão de política, lock, pré-condições,
> captura de efeito e caminho de reversão.

## D0 — O que estava medido antes (a dívida que a etapa paga)

| # | defeito | evidência |
|---|---|---|
| 1 | mutação executava com um flag do LLM | `hv_mem_write {confirm:true}` ia direto ao `hv_mem.exe`, sem política nem lock |
| 2 | sem isolamento de concorrência | duas chamadas no mesmo alvo corriam em paralelo; nada segurava build/ledger/listener |
| 3 | sem captura de efeito | escrita bem-sucedida não deixava `side_effect` com hashes/undo_token no ledger |
| 4 | sem caminho de reversão verificável | `hv_mem_undo` existia, mas nada exigia backup antes de escrever |
| 5 | doctor/telemetria sem decisão de política | `ok|degraded|blocked|unknown` era sobre o ambiente, não sobre a permissão da ação |
| 6 | crash não colocava nada em quarentena | bugcheck recente não bloqueava `inject`/driver |

## D1 — `policy.js`: taxonomia + contrato das 68 tools

Níveis fixos: `read | observe | mutate | inject | driver | release`. Cada tool declara
`risk, capabilities, requires, modes, default_dry_run, dry_run_supported, rate_limit, rollback,
reversible/irreversible_reason, lock, side_effect, crash_sensitive, exempt`.

Medido (`hv_policy op=list`): **68 tools declaradas**, `read=37 observe=12 mutate=10 inject=6 release=3 driver=0`
(driver existe na taxonomia e ainda não tem tool — nenhuma rota de driver nesta etapa).

Modos: `lab` (dry-run em mutação), `bench` (mutação/injeção controlada), `production` (leitura).
Resolução **nunca inferida do comportamento**: `arg mode=` > sessão `C:/hv/hv2mcp-session.json` >
env `HV2_MODE` > `roblox/mcp/policy.config.json` (versionado) > default `lab`. Cada decisão carrega
`mode` + `mode_source`.

Códigos de negação implementados: `POLICY_MODE_FORBIDDEN`, `POLICY_MODE_INVALIDO`,
`POLICY_CAPABILITY_MISSING`, `POLICY_TARGET_NOT_BOUND`, `POLICY_TARGET_MISMATCH`, `POLICY_PROOF_STALE`,
`POLICY_BINARY_HASH_MISMATCH`, `POLICY_CRASH_RECENT`, `POLICY_CRASH_EVIDENCE_UNREADABLE`,
`POLICY_SUITE_IN_FLIGHT`, `POLICY_LOCK_HELD`, `POLICY_RATE_LIMITED`, `POLICY_DRY_RUN_REQUIRED`,
`POLICY_APPROVAL_REQUIRED`, `POLICY_BACKUP_MISSING`, `POLICY_LISTENER_MORTO`, `POLICY_CONFIRM_REQUIRED`,
`POLICY_TOOL_DESCONHECIDA`, `POLICY_IRREVERSIBLE_UNDECLARED`.

Exemplo real de decisão (dry-run em lab):

```json
{"policy_version":"1","tool":"hv_mem_write","risk":"mutate","mode":"lab","mode_source":"env:HV2_MODE",
 "decision":"dry_run","reason":"modo lab + default_dry_run=true: valida tudo sem tocar o alvo",
 "target_id":"tgt_b01144a136235055797642c8","required_actions":["backup","undo_token","backup (no execute)","undo_token (no execute)"],
 "denial_code":null,"audit_ref":"evt_9c1f0a2b7d34","lock_planned":"target:tgt_b01144a136235055797642c8","dry_run":true}
```

## D2 — `locks.js`: locks por recurso, cross-process, TTL + owner + pid

Arquivo com `O_EXCL` (atômico no NTFS): quem cria ganha; não existe check-then-set. Recursos e TTL:
`target:<id>` 20 min, `build` 30 min, `listener` 3 min, `manifest` 5 min, `ledger` 10 s, `driver` 5 min,
`undo:<token>` 2 min, `fs` 5 min, `ratelimit` 5 s. Lock **expirado** ou de **pid morto** é roubado por
`rename` atômico (dois ladrões: um ganha o rename, o outro cai no create). `release` exige owner;
`hv_locks` só libera o próprio, salvo `admin=true` + justificativa (auditada).

Exemplo medido (cross-process: gate adquire, servidor recusa liberar):

```
lock gate: acquire ok owner=gate_owner ttl=5000
hv_locks release owner=outro_owner -> LOCK_OWNER_MISMATCH (lock continua)
hv_locks release owner=gate_owner  -> ok (lock removido)
```

## D3 — fluxo de mutação: plano → backup → escrita → verificação → side effect → undo

`hv_mem_write` em `lab` devolve **plano** (nada é escrito): o binário lê `before/after/protect` sem
`--confirm`, e a resposta prova `backup_created=false`:

```
dry_run=true applied=false target_touched=false backup_created=false plan_valid=true
would={va, hex:"90", bytes:1, aligned}  readback={before:"4D", after:"90", protect:2}
requires=[target_bound, proof_fresh, binary_hash, backup, undo_token, confirm:true, mode:bench]
rollback="hv_mem_undo (token devolvido pela escrita)"
```

Execução real (`mode=bench`, `dry_run=false`, `confirm=true`) exige, nesta ordem: política allow,
target_id igual, binário re-hasheado (≤60 s), leitura ANTES, `hv_mem write --confirm` com backup,
leitura DEPOIS, `side_effect` no ledger e `undo_token`. Sem `id/backup` verificável →
`POLICY_BACKUP_MISSING` **e** o efeito é registrado como irreversível (nunca silêncio).

Exemplo de side effect gravado (pipeline real num processo descartável):

```json
{"kind":"side_effect","tool":"hv_mem_write","effect":"memory.write","target_id":"tgt_...","request_id":"req_...",
 "attempt_id":"att_...","address":"0x1FCFD94BDB8","bytes":8,
 "before_sha256":"...","after_sha256":"...","undo_token":"21592-1FCFD94BDB8-13172500",
 "reversible":true,"route_id":null,"experiment_id":null,"backup":"C:/hv/backups/<id>.bin"}
```

`hv_mem_undo <token>` restaura pelo backup do binário, verifica (`restored/verified`) e grava
`side_effect` de `memory.undo`. Medido no processo descartável: `before=0000000000000000` →
`after=A1A2A3A4A5A6A7A8` → `restored=0000000000000000`.

## D4 — quarentena 1-strike

`hv_crash_analyze` associa o crash à última `attempt`/`side_effect` registrada até 60 min antes
(tempo do dump), grava `{kind:"quarantine", attempt_id, tool, target_id, association:"temporal", delta_ms,
bugcheck, evidence}` e NÃO atribui causa. Quarentena vale 24 h; a primitiva associada passa a receber
`POLICY_CRASH_RECENT` com `quarantined:true` e o `attempt_id`. Liberação só explícita:
`hv_policy op=quarantine_release {attempt_id, justification>=10}` em `mode=bench`.

Regra independente de associação: bugcheck < 15 min bloqueia `mutate/inject/driver` com `POLICY_CRASH_RECENT`
(esta máquina tem 2× `0x50` de hoje; o bloqueio não disparou porque estão a ~3 h).

## D5 — rate limit

Janela deslizante por `tool|alvo`: `hv_mem_write` 10/min/alvo, `hv_inject` 3/min/alvo, `hv_place_run`
5/min/listener, `release` 6/min, leitura 600/min. Mutação usa store em arquivo protegido por lock curto
(cross-process); leitura usa memória. Negação devolve `POLICY_RATE_LIMITED` com
`retry_after_ms/limit/window_ms/used`.

## D6 — hash de binário antes de mutação

`target.exeSha256Fresh(exe, {max_age_ms:60000})`: se o hash em cache tem mais de 60 s, **re-hasheia**
144 MB (~90 ms) e compara com `proof.exe_sha256`. Divergência → `POLICY_BINARY_HASH_MISMATCH` com
`got/want/hash_source`. O cache `(path,size,mtime)` continua valendo só para leitura.

## D7 — `hv_policy` e `hv_locks`

`hv_policy op=list|explain|quarantine_list|quarantine_release`: `explain` roda `decide(simulate:true)` e
devolve `executed:false, simulated:true` sem pegar lock nem consumir cota. `hv_locks op=list|release|renew`:
lista `owner/pid/ttl_ms/remaining_ms/owner_alive/state`.

## D8 — telemetria (kinds novos)

`policy_decision, lock_acquire, lock_release, rate_limit, dry_run, backup, undo, side_effect, binary_hash,
crash_quarantine` — todos com `request_id` herdado (AsyncLocalStorage) e `audit_ref`. O arquivo de auditoria
de política é separado: `C:/hv/hv2mcp-policy.jsonl` (todo `decide`, inclusive `allow`).

## D9 — selftest: stage2 com 17 casos

`ok` agora exige `stage1 AND stage2`. Stage2 (todos comparam código/efeito, não "não crashou"):
`policy_proof_stale, policy_target_mismatch, policy_modo_proibido, policy_capability_missing,
policy_dry_run_nao_toca, policy_real_sem_backup_negado, undo_restaura_e_side_effect,
lock_segunda_escrita, lock_expira_e_libera, rate_limit, policy_binary_hash_mismatch,
crash_recente_bloqueia_inject, quarentena_bloqueia_primitiva, politica_auditada, hv_policy_nao_executa,
hv_locks_nao_libera_de_outro, rollback_sempre_permitido`.

Medido: `tools=68`, negativos **71/71**, `stage1 15/15`, `stage2 17/17`, `pos_fail=0`.

## D10 — QUEBRAS DELIBERADAS (todas com código nomeado)

| tool | antes | agora (lab) | como executar |
|---|---|---|---|
| `hv_mem_write` | escrevia com `confirm:true` | plano | `mode=bench, dry_run=false, confirm=true` |
| `hv_place_run` / `hv_ui_delta` / `hv_restore` | executava direto | plano | `mode=bench, dry_run=false` |
| `hv_inject` / `hv_exec*` / `hv_run` / `hv_test_run` | executava | `POLICY_MODE_FORBIDDEN` | `mode=bench` + `irreversible_ack=true` |
| `hv_write` / `hv_poke` | escrevia | `POLICY_MODE_FORBIDDEN` | `mode=bench` + `irreversible_ack=true` |
| `hv_tick` / `hv_valid(plant)` / `hv_ts(plant)` / `hv_ui` | executava | `POLICY_DRY_RUN_REQUIRED` | `mode=bench` |
| `hv_offsets op=record/refute`, `hv_route_ledger refute` | gravava | **permitido** (isento `ledger_metadata`) | — |
| `hv_listener start/stop/restart`, `hv_place_clean` | executava | **permitido** (isento operacional/cleanup) | — |
| `hv_mem_undo` | executava | **sempre permitido** (rollback) | — |

## D11 — resultado do canônico (medido nesta entrega)

```
commit final b4fc145 (HEAD):
  bash roblox/tool/verify-all.sh      (com build)  21 PASS / 0 FAIL / 0 SKIP   rc=0
  bash roblox/tool/verify-all.sh      (--no-build) 15 PASS / 0 FAIL / 0 SKIP
  bash scripts/run_tests.sh           (--no-build) 15 suites: 836 pass / 0 fail / 9 skip
                                                   verify-mcp 185/0/0 · verify-all 15/0/0 · EXIT=0
  bash roblox/tool/verify-mcp.sh                    185 PASS / 0 FAIL / 0 SKIP
  hv_selftest mode=schema                           68 tools | negativos 71/71 | stage1 15/15 | stage2 17/17
commit dbfbbf6 (rodada COM build, antes dos 3 ultimos fixes de JS):
  bash scripts/run_tests.sh           (com build)   15 suites: 864 pass / 0 fail / 9 skip
                                                   verify-mcp 177/0/0 · verify-all 16/5 (pins ausentes)
```

Na rodada com build os 5 FAIL de `verify-all` eram SÓ os pins de binário da nota (a nota nasceu sem a seção
"Binarios"): re-pinada com `hv_release write=true` e re-medida em `--no-build`/`verify-all` no commit final.
Os dois commits após `dbfbbf6` mudam só JS (`mutate.recordSideEffect` e o gate) e estão cobertos pelos
184 checks do `verify-mcp` que roda dentro das duas rodadas.

## D12 — pin de binarios

`hv_release write=true` (tree limpa, HEAD=origin): host `fdde969a`, ui `dc25710c`, mo-client `a46c86d1`,
hv1_native `22c3ed96` (reconstruido pela suite com a versao 1.61 embutida), bridge_target `5058cc10`
(nao-deterministico por desenho).

## PONTOS FRACOS DECLARADOS

1. **Não houve escrita real no cliente Roblox nesta etapa** (por desenho). O caminho real de
   `hv_mem_write` foi exercitado num processo descartável (python) com o MESMO pipeline; o que não foi
   medido é o comportamento do cliente sob escrita. O dry-run no cliente foi medido (lê before/after, não escreve).
2. **`owner` de lock é uma string** (request_id). Sem autenticação nesta etapa, quem souber o owner libera o
   lock; `admin=true` exige justificativa e fica auditado, mas não há prova criptográfica de identidade.
3. **A associação crash→tentativa é temporal** (janela de 60 min, último `attempt`/`side_effect`). Não é
   atribuição de causa e pode associar o crash errado se duas tentativas distintas estiverem na janela.
4. **Quarentena por 24 h** é política fixa; não há comando de "quarentena preventiva" nem escopo por rota
   (route_id sai null nesta etapa, como pedido).
5. **Rate limit é por processo+arquivo**: dois servidores MCP simultâneos compartilham o store (bom), mas a
   contagem é por `tool|alvo`, não por sessão de operador.
6. **`POLICY_SUITE_IN_FLIGHT` é best-effort**: o lock `build` cobre tudo que passa pelo MCP; um build manual
   fora do MCP só é visto se `tasklist/driverquery` mostrar `cl.exe/link.exe` no instante da decisão.
7. **`hv_policy op=explain` não pega lock** — a decisão simulada pode ficar obsoleta se outra execução mudar
   o estado entre o explain e o execute (por desenho: explain não reserva nada).
8. **Modo `production` só libera leitura**: nenhuma tool mutante/inject/release roda nele — inclusive
   `hv_mem_undo` roda (rollback), o que é deliberado.

## Binarios (hashes medidos nesta entrega)

| arquivo | sha256 |
|---|---|
| mo-rbx-host.exe | fdde969a71412bb29054044c256b380b50ac45a862c47eb82b5f774bebdf27cf |
| mo-rbx-ui.exe | dc25710c7489ccd1f37f325dc0983a688e642ad49821f61198af2aee573507e0 |
| mo-client.dll | a46c86d16e1bb3537c65748c3e10e8653584f0e9fff5bdda7a4ee7119cf63bb3 |
| hv1_native.dll | 22c3ed9625d5ebd547cd6989ca3380cf7b76c4c6ddd3bdef93dbf59223a3cca5 |
| bridge_target.exe | 5058cc10d561516aa5c806d954d5879f118bfaa8e5b07d9a23681418b1faf502 |

medido em 2026-11-21T19:43:30.547Z · HEAD dbfbbf6 · tree limpa · versao 1.61
