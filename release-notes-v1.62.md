# HV-2 v1.62 — Etapa 3: EXPERIMENTO REPRODUZÍVEL (pré/pós, gate, associação determinística, superfície)

Base: v1.61 / commit `81c4e73` (E2: 21 módulos, 6.974 linhas, 68 tools, 71 negativos, verify-mcp 185, verify-all 15/21 PASS).
Esta etapa **não** adiciona primitiva de injeção, **não** executa rota de driver e **não** altera o alvo fora de
bancada: tudo foi medido em processo descartável (`device.dll` de fixture) e no cliente vivo só em **leitura**.

Números desta release: **25 módulos .js, 8.611 linhas, 71 tools, 74 casos negativos, stage1 15, stage2 17,
stage3 19, verify-mcp 238 PASS / 0 FAIL / 0 SKIP, verify-all 21 PASS, suítes 925 pass / 0 fail / 9 skip
(15 suítes, com build) — ver D12.**

## D0 — Riscos da E2 que esta etapa fecha (com a medida)

| risco (E2) | o que foi feito | prova medida |
|---|---|---|
| wrapper de background sempre saía 0 | `roblox/tool/bg-run.sh`: roda, grava `EXIT=$rc` no log e **sai com rc** | `bg-run.sh … exit 7` → status 7 + `EXIT=7` no log (stage3 #18 e gate) |
| associação crashattempt só temporal, pega o último | ordem determinística: attempt ativo → experimento ativo → lock do alvo → `request_id` → temporal | contexto = `association:"context"/confidence:"high"`; temporal = `"temporal"/"low"` + `requires_review` |
| `POLICY_SUITE_IN_FLIGHT` best-effort | registro `active_run` (PID, parent, command, lock) + tasklist de compiladores + CIM dos filhos | 3 fontes; `detection:"partial"` **nega** inject/driver (`POLICY_SUITE_DETECTION_UNCERTAIN`) |
| `explain` não reserva nada | `decision_token` HMAC de 30 s com hash de (tool, target_id, modo, args normalizados, policy_version) | token de outro contexto → `POLICY_DECISION_STALE`; token adulterado → `POLICY_DECISION_TOKEN_INVALIDO` |
| colisão de `mode` | `run_mode` em `hv_place_run`/`hv_selftest`; `mode` antigo aceito com deprecation | `deprecation.use="run_mode"`, evento `deprecation`, modo de política nunca vira `server`/`schema` |
| `hv_fs write`/`hv_library fetch` sem dry-run | dry-run nativo (plano: path/bytes/allowed) + allowlist de caminho e de host | lab = plano sem escrever; `../../x` → `POLICY_FS_FORA_DA_ALLOWLIST`; metadata → `POLICY_HOST_FORA_DA_ALLOWLIST` |
| voz do cliente sob escrita não medida | segue não medida nesta etapa (fora do escopo: E3 proíbe mutar o alvo) | ver D12 (ponto fraco declarado) |

## D1 — Experimento como entidade (`experiment.js`, `hv_experiment`)

Append-only em `C:/hv/hv2mcp-experiments.jsonl`; o estado é o **fold** dos eventos (nada de arquivo de estado mutável).

Estados: `planned → running → completed | aborted | quarantined`. Veredito: `supported | refuted | inconclusive | blocked`.
Ordem obrigatória: `create` (exige `target_id`, `mode`, `risk`, `hypothesis`) → `plan` (**plano aprovado pela política**,
TTL 10 min) → `run` (attempt + gate + execução + side effect) → `status|abort|reap`.

Regras duras medidas no stage3:
- sem `target_id` → `EXP_ARG_OBRIGATORIO` (missing inclui `target_id`);
- sem plano → `EXP_SEM_PLANO`; plano `dry_run` → `EXP_PLANO_NAO_APROVADO`; plano velho → `EXP_PLANO_EXPIRADO`;
- `risk=inject|driver` → gate pre **e** post obrigatórios; `mutate` → opcional (`gate=auto|on|off`);
- `max_attempts` (default 3) → `EXP_MAX_ATTEMPTS`;
- `abort` exige motivo (≥5 chars), libera os locks dos attempts e registra `released[]`.

Exemplo real do stream (D12 tem a linha crua):

```json
{"experiment_id":"exp_a0ca1acdbbd5","name":"e3-gate-e2e","risk":"inject","mode":"bench",
 "target_id":"tgt_b01144a136235055797642c8","primitive":"hv_build","status":"completed","verdict":"supported",
 "plan":{"decision":"allow","mode":"bench","risk":"release","tool":"hv_build","policy_version":"1"}}
```

## D2 — Attempt persistente (`attempt_id` antes da execução)

`att_<12hex>` é criado **antes** do lock; o dono do lock passa a ser o `attempt_id` (`dec.lock.owner`), então o lock
*é* a prova de que a tentativa está viva. Cada attempt carrega `policy_decision_ref`, `lock`, `pre_run_ref`,
`post_run_ref`, `side_effect_refs`, `crash_refs`, `exit_code`, `started_at/finished_at`.

- **running só com lock**: `attempt` sem lock → `ATTEMPT_SEM_LOCK` e **nenhum** registro running (stage3 #3);
- **órfão**: running cujo lock sumiu → `orphaned:true` em `fold()`, `hv_experiment op=status` mostra e `op=reap`
  fecha (`op:'orphan'`), sem deixar running eterno (stage3 #4 + gate);
- **auditável**: toda transição é uma linha com `op`, `at`, `status`.

## D3 — Bench gate pré/pós (`bench_gate.js`, `hv_bench_gate`)

Captura (uma passada, ~1,2 s): `target_id`, prova, cliente (pid/alive/ready/place), uptime, `boot_id`,
`exe_sha256` (re-hash ≤5 s), minidumps (ids), bugchecks (refs + idade), drivers (running/third-party),
listener, locks, suites em voo (3 fontes), hashes de artefatos e disco livre. Cada bloco declara `basis`.

Veredito por **DELTA** (puro e testável com fixture):

| mudança no pós | veredito | código |
|---|---|---|
| minidump novo | `fail` | `GATE_NEW_MINIDUMP` |
| bugcheck novo | `fail` | `GATE_NEW_BUGCHECK` |
| cliente morreu | `blocked` | `GATE_CLIENT_DIED` |
| boot id mudou | `blocked` | `GATE_BOOT_CHANGED` |
| hash do binário mudou | `blocked` | `GATE_BINARY_CHANGED` |
| cliente morto/bugcheck recente/suite em voo **no pré** | `blocked` | `GATE_CLIENT_DEAD`, `GATE_BUGCHECK_RECENTE`, `GATE_SUITE_IN_FLIGHT` |

O gate **não conta a própria execução** como suite em voo (`ignore_run_ids`), senão todo experimento se auto-bloqueava.

## D4 — Associação de crash determinística (`policy.associate`)

Ordem: 1) attempt ativo no instante do crash; 2) experimento ativo; 3) lock `target:<id>`; 4) `request_id`;
5) temporal (últimos 60 min), **só** como fallback.

- contexto → `association:"context"`, `confidence:"high"`, `mechanism:"attempt|experiment|lock|request_id"`;
- temporal → `association:"temporal"`, `confidence:"low"`, `requires_review:true`;
- **>1 candidato no mesmo nível** → `ambiguous:true` e **quarentena NÃO aplicada** (fica `kind:"crash_association"`
  no arquivo, com os candidatos) — nada de escolher no chute;
- match de alvo é **exato**: com `target_id` conhecido, tentativa de outro alvo não entra.

## D5 — Suíte em voo robusta (`active_runs.js`)

`C:/hv/hv2mcp-active-runs.jsonl`: `{run_id, pid, parent_pid, command, started_at, resource, lock_ref}` + transição
terminal `active_run_end` com `exit_code`. Detecção cruza: registro (PID vivo + lock), compiladores no tasklist
(`cl/link/lib/rc/msbuild/clang/gcc/ninja/make/cmake`) e filhos via CIM (`ParentProcessId`).

Negação: `POLICY_SUITE_IN_FLIGHT` devolve `run_id`, `pid`, `command` e `remaining_ms` (do TTL do lock).
`detection:"partial"` (CIM indisponível) **não** vira permissão: inject/driver recebem
`POLICY_SUITE_DETECTION_UNCERTAIN`; mutate leva warning. `hv_build`, `hv_canon`, `hv_verify` e experimentos
registram início/fim.

## D6 — Superfície do alvo (`surface.js`, `hv_surface`, probe `vqex.py`)

O `hv2ctl protmap` é **agregado** (state/type/protect → MB e contagem), não dá `base/size` por região; por isso a
medição crua fica num probe ctypes (`VirtualQueryEx` + `EnumProcessModulesEx` + `GetModuleInformation`), e o módulo
só normaliza. **Read-only**: nenhum `WriteProcessMemory`, nenhum `VirtualProtectEx`.

Saída: `mitigations {cfg, acg, cig, dep, aslr_high_entropy, strict_handle, prefer_system32, win32k_system_calls_off, basis}`,
`regions[{base,size,state,protect,type}]` (default 400 maiores, `regions_total` explícito), `writable_executable[]`,
`modules[]` (completo, ~113 no cliente), `signature` do exe (`Valid` medido), `heap {regions, committed_bytes, method}`.

Medido no cliente vivo: **4.755 regiões commit, 2,84 GB, 1 região RWX (mapped 4 KB), heap 951 regiões / 1,85 GB
(proxy private+commit+rw), CFG/ACG/CIG = false/false/false**.

## D7 — `run_mode` (fim da colisão de `mode`)

`hv_place_run` e `hv_selftest` aceitam `run_mode` (`server|client`, `schema|live`); `mode` antigo continua aceito e
emite `deprecation {arg:"mode", use:"run_mode"}` no retorno **e** evento `deprecation` na telemetria. O modo de
**política** (`lab|bench|production`) nunca é inferido desses argumentos — vem de arg `mode` (nos tools que não
colidem), sessão, `HV2_MODE` ou `policy.config.json`.

## D8 — FS e rede com allowlist e dry-run

- `hv_fs write`: dry-run **nativo** (plano com `path` resolvido, `bytes`, `allowed`), allowlist
  `HV2_FS_ALLOWLIST` (default `C:/hv/rbx-fs;C:/hv/hv2out`) e teto `HV2_FS_MAX_BYTES` (4 MiB). `..` fora da
  allowlist → `POLICY_FS_FORA_DA_ALLOWLIST` (o plano já mostra o path resolvido).
- `hv_library fetch` / `hv_exec_url`: allowlist de host (`net_allowlist` no `policy.config.json`), host
  interno/metadata **sempre** negado, timeout 15 s, teto 2 MiB, rejeição de conteúdo binário, sha256 do baixado.

## D9 — Decision token (`hv_policy op=explain`)

`explain` simula (não reserva lock nem cota) e, quando a decisão é `allow`, devolve `decision_token` (HMAC-SHA256
com a chave local, TTL 30 s) carregando o hash do contexto. A execução revalida **antes** da decisão final:
token expirado **ou** contexto diferente → `POLICY_DECISION_STALE`; assinatura inválida → `POLICY_DECISION_TOKEN_INVALIDO`.
O token **não** substitui decisão, lock, prova, backup nem confirmação.

Códigos de política nomeados: 19 → **24** (novos: `POLICY_DECISION_TOKEN_INVALIDO`, `POLICY_DECISION_STALE`,
`POLICY_HOST_FORA_DA_ALLOWLIST`, `POLICY_HOST_INVALIDO`, `POLICY_SUITE_DETECTION_UNCERTAIN`).

## D10 — Selftest stage3 (19 casos, contrato semântico)

`experiment_sem_target`, `experiment_sem_plano`, `attempt_running_so_com_lock`, `attempt_orfao_detectado`,
`bench_gate_pre_bugcheck`, `bench_gate_post_novo_minidump`, `bench_gate_post_cliente_morto`, `crash_assoc_contexto`,
`crash_assoc_temporal_low`, `crash_assoc_ambiguo`, `suite_em_voo_bloqueia`, `surface_nao_altera`,
`run_mode_nao_colide`, `fs_write_lab_dry_run`, `library_fetch_allowlist`, `decision_token_expira`,
`decision_token_invalido`, `background_wrapper_exit`, `experiment_run_com_gates` (experimento **real**:
decisão de política real → lock `build` real → gate pre → `hv_build --check` → gate post → `completed/supported`).

Nenhum caso passa só porque a tool não crashou: cada um compara código, campo e efeito observável
(ex.: `surface_nao_altera` compara os 16 bytes em `base+0x1000` antes/depois e a contagem de `side_effect`).

## D11 — Telemetria

Novos `kind`: `experiment` (create/plan/attempt_start/denial/abort/reap), `bench_gate` (gate_id, phase, verdict,
blockers, novos dumps/bugchecks), `deprecation`. `crash_quarantine` agora carrega `mechanism/association/confidence`
(e `action:"ambiguous"` quando não houve quarentena). Todo evento continua com `request_id` herdado por ALS,
redação na origem e teto de 40 KB; nada de dump/payload/memória bruta no log.

## D12 — Medições finais

- **build**: `verify-prod` compila e aprova — `TOTAL: 224 pass, 0 fail, 2 skip`.
- **suítes (canônico `bash scripts/run_tests.sh`, com build)**: **15 suítes, 925 pass / 0 fail / 9 skip**, `EXIT=0`.
- **verify-mcp**: **238 PASS / 0 FAIL / 0 SKIP** (árvore limpa, `238 pass, 0 fail, 0 skip`).
- **verify-all**: **21 PASS / 0 FAIL / 0 SKIP** (build, notas com pin, canário, repo).
- **selftest**: 71 tools · 74/74 negativos · stage1 15/15 · stage2 17/17 · stage3 19/19.
- **stream**: 60 experimentos no arquivo; 8 completados com pre+pos; 31 gates; 0 órfãos após `reap`.

## Pontos fracos declarados (o que NÃO está provado)

1. **Escrita real no cliente continua não medida** — E3 proíbe mutar o alvo; o experimento e2e usa `hv_build`
   (release, harmônico) e `hv_surface` (leitura). O caminho `inject → cliente` segue sem teste de campo.
2. **Confiança do crash é heurística**: `context/high` prova *correlação forte*, não causalidade. `ambiguous`
   evita quarentena arbitrária, mas também deixa crash real sem quarentena — por desenho (revisão humana).
3. **Heap é proxy** (`private+commit+rw`), não `HeapWalk` (exigiria suspender threads do alvo).
4. **Módulos assinados**: só o exe principal é verificado (`Get-AuthenticodeSignature`); os 113 módulos saem
   `signed:null` (`signed_basis:"unavailable"`) — não invento "assinado".
5. **CIM** (~700 ms) é o elo caro da detecção de suíte; se falhar, inject/driver são negados (correto, mas
   indisponível) até o CIM voltar.
6. **`ignore_run_ids`** é necessário porque o experimento também é um run; um operador que rode dois experimentos
   no mesmo alvo verá `POLICY_SUITE_IN_FLIGHT` no segundo (correto: não há isolamento multi-tenant).
7. **Plano tem TTL 10 min**: experimento planejado e executado depois disso exige `op=plan` de novo (por desenho).

## Binarios (hashes medidos nesta entrega)

| arquivo | sha256 |
|---|---|
| mo-rbx-host.exe | 90c5676368e0f803c160c4f90b23f28b7648e4205ce644ae0dc8d9b7ef7afca8 |
| mo-rbx-ui.exe | dc25710c7489ccd1f37f325dc0983a688e642ad49821f61198af2aee573507e0 |
| mo-client.dll | a46c86d16e1bb3537c65748c3e10e8653584f0e9fff5bdda7a4ee7119cf63bb3 |
| hv1_native.dll | 30808eda88b74cddcd3971c4b5466f75d4badf1d3a74519943aed63133274317 |
| bridge_target.exe | 94afa32d87c50013736020dfa005594768616433cc92183db37c2cd7e1e994e6 |

medido em 2026-11-21T22:04:26.477Z · HEAD 92c4191 · tree limpa · versao 1.62
