# HV-2 v1.63 — Etapa 4: BANCADA DE EXECUCAO REAL (alvo descartavel, cenarios, paridade)

Base: v1.62 / commit `aee24e0` (E3: experimento reproduzivel, gate pre/pos, surface).
Regra central da etapa, cumprida por desenho: **NENHUMA ESCRITA REAL NO CLIENTE ROBLOX** — toda mutacao
real roda em um processo-alvo DESCARTÁVEL criado e controlado pelo proprio MCP (`hv-bench-target.exe`).

Numeros desta release: **30 modulos .js** (+5: `modules`, `bench_target`, `bench_scenario`, `bench_run`,
`bench_parity`), **75 tools** (+4: `hv_bench_target`, `hv_bench_scenario`, `hv_bench_run`,
`hv_bench_report`), **78 casos negativos**, stage1 **15**, stage2 **17**, stage3 **19**, stage4 **16**.

## 1. O QUE FOI FEITO (por requisito da ordem)

**1. BENCH TARGET (`bench_target.js` + `roblox/tool/bench/hv-bench-target.c`)**
Binario proprio com marcador `hv-bench-target`, TTL, token e diretorio de estado por rodada; aloca um
buffer de PADRAO (4 KiB deterministico) e um gatilho de crash; janela oculta de topo + pump de
`PeekMessageW` (mesmo requisito do cliente para o injetor); reescreve `state.json` a cada 500 ms
(pid/base/build/token/fase/ticks/enderecos) — protocolo de verificacao lido de FORA. Operacoes:
`create` (copia fresca do exe por rodada), `start` (health check com deadline de 10 s, NUNCA sleep
cego), `inspect`, `stop` (taskkill /f + verificacao de morte), `cleanup` (exige processo morto),
`list`. O `target_id` segue as MESMAS regras do alvo real (`tgt_<sha256[0:24]>` sobre machine+boot+
pid+base+build+sha256(exe)+session_id=`bench_<id>`). Guarda dura: `assertNotClient` — o cliente/
Studio Roblox NUNCA pode ser alvo de bancada (`BENCH_TARGET_E_CLIENTE`).

**2. BENCH SCENARIO (`bench_scenario.js`)** — 8 cenarios deterministicos, cada um com objetivo,
pre-condicoes, passos, mutacao esperada, rollback, criterio de sucesso, criterio de falha, risco e
artefatos: `memory_write_roundtrip`, `memory_write_misaligned`, `memory_write_out_of_range`,
`memory_write_proof_mismatch`, `inject_payload_roundtrip`, `inject_bad_payload`, `crash_simulation`,
`surface_snapshot`.

**3. BENCH RUN (`bench_run.js`)** — o fluxo obrigatorio de 13 passos como EXPERIMENTO: alvo ->
target_id -> experimento -> attempt -> gate pre -> execucao -> side effects -> gate pos -> undo ->
verificacao de restauracao -> encerra/limpa -> relatorio. Nenhum cenario mutante roda sem
experimento/attempt/gate/lock/politica (a decisao REAL e' `hv_bench_exec`, mutate, com o lock do alvo
de bancada — a mesma maquinaria da E3).

**4. BENCH REPORT (`hv_bench_report`)** — relatorio por EVIDENCIA, nunca texto solto: separa
expected/observed/delta/side_effects/undo/crash/veredito e so' da' `passed` com pre-run, execucao,
pos-run e **undo verificado** quando reversivel. `crash_suspected` NUNCA vira sucesso, e o crash
simulado gera quarentena (escopo do alvo de bancada) com evidencia medida.

**5. PARIDADE (`bench_parity.js`)** — mesmo contrato de argumentos (validateWriteArgs unico), mesma
declaracao de politica, mesmo fluxo de dry-run (planMemoryWrite unico), mesmo formato de side effect
(writer unico + lista canonica de campos), mesmo formato de undo (exempt=rollback), mesmo formato de
prova (proofOf unico). Diferencas DECLARADAS como `parity_gap` (nunca silenciosas):
`PROD_MUTATION_FORBIDDEN`, `BENCH_CRASH_EVIDENCE_USERMODE`, `BENCH_NO_ROBLOX_STRUCTS`. `runAsync` mede
decide() REAL nos dois kinds (bench=allow; producao=deny por kind).

**6. OBSERVACAO** — (6.1) modulos com fonte CANONICA unica `EnumProcessModulesEx` (probe vqex.py),
com CAMINHO por modulo, hash quando viavel (orcamento declarado) e `signed` distinguindo
`unverified | verified | invalid | unavailable` (nunca `null` sem explicacao); (6.2) CIM com CUSTO
MEDIDO + cache de TTL configuravel (`HV2_CIM_TTL_MS`, default 5 s) e impacto EXPLICITO no doctor
(se cair, inject/driver negam — nada de degradar em silencio para ok); (6.3) heap renomeado
`heap_proxy` com `method: "virtual_query_proxy"` e `private_commit_rw_bytes` (NAO e' HeapWalk);
(6.4) `hv_mem modules`/`hv_surface` unificados na mesma fonte com total x retornado x motivo de
truncamento (lista parcial nunca apresentada como completa).

**7. POLITICA** — capability `bench_target`; regra de kind: **mutacao REAL do processo-alvo so' em
`target.kind = "bench"`**; alvo de producao e' NEGADO (`POLICY_TARGET_KIND_FORBIDDEN`), com escopo
explicito (tools com `target_bound`; lifecycle de bancada e `place_*` — que mutam o LUGAR — ficam
fora). O gate registra `target_kind` nos snapshots.

**8. TELEMETRIA/LEDGER** — eventos novos: `bench_target_create/start/stop/cleanup/exit`,
`bench_scenario_start/complete`, `bench_run_start/complete`, `bench_report_generated`,
`parity_gap_detected` (todos herdam `request_id`). Side effects de bancada ficam no ledger marcados
`target_kind: "bench"`; nada de payload sensivel (redacao na origem mantida).

**9. SELFTEST** — stage4 com os 16 casos obrigatorios (criacao/encerramento, expiracao por TTL,
cliente jamais alvo, target_id valido, roundtrip+undo, cenario invalido, crash->quarentena,
gate pre bloqueia, gate pos detecta crash, relatorio sem undo nao passa, paridade, modulo sem hash,
heap proxy, lista parcial marcada, lock do segundo experimento, mutacao real em producao negada).

## 2. DECISOES DE DESIGN (medidas, nao supostas)

- **Payload SEM CRT, de proposito**: a primeira versao do payload usava CRT estatico e o alvo
  morreu no primeiro disparo do detour (`0xC0000005`, medido). Manual-map nao roda o init do CRT;
  a versao final usa `/ENTRY:DllMain /NODEFAULTLIB` + so' kernel32.
- **O hv_load NAO chama o entry point** (por design: "CRT de imagem mapeada travou o thread, medido");
  a prova de execucao da bancada e' o export `HvBoot` (ticks crescendo, arquivo reescrito de dentro
  do processo) — evidencia material, nao afirmacao.
- **Alvo de bancada e' vinculo do alvo vivo**: `resolvePid` do state.js passa a preferir o alvo
  EFETIVO (bancada selecionada OU producao) quando nao ha pid explicito — a producao continua usando
  a MESMA sessao de sempre (sem mudanca de comportamento).
- **Selecao de bancada por CHAMADA** (`bench_id`/pid do alvo ativo), nunca por semelhanca; limpa no
  finally; o envelope devolve a PROVA da bancada quando a chamada foi roteada para ela.
- **Regra de kind escopada** a tools com `target_bound` (a mutacao do PROCESSO); place_run/place_clean
  mutam o LUGAR via Studio e ficam fora, declarado.
- **Dentro do experimento, aprovacao e' a decisao umbrela** (`hv_bench_exec` allow + lock); os passos
  do cenario executam pelo MESMO dispatcher, e o ack de irreversibilidade e' do experimento — chamadas
  DIRETAS de `hv_inject` continuam exigindo `irreversible_ack`.

## 3. EXEMPLOS MEDIDOS (capturados nas rodadas reais)

Bench target (create/start):
```
bench: bench_37d5b222156d pid 7860 | exe_sha256 747b2e9019aa...
state: {"marker":"hv-bench-target","pid":7860,"base":"0x7FF77BB70000","build":"hv-bench-target-v1",
        "phase":"running","ticks":416,"pattern_addr":"0x2E67F260000","crash_trigger_addr":"0x2E67F270000"}
```

Roundtrip (memory_write_roundtrip) — relatorio `passed`:
```
before 5f663832363861... after b0b1b2b3b4b5b6b7b8b9babbbcbdbebf post_read_ok=true
undo {executed:true, restored:true, verified:true}  |  lifecycle stopped/cleaned true/true
verdict passed  (evidence: pre_run/post_run/attempt/exec_ok/gates_pass/undo_restored = true)
```

Injecao (inject_payload_roundtrip) — mesmo caminho do alvo real (hv_load):
```
hv_load: PATCH instalado em 0x7FFEBE90A150 -> 0x2E67F7C0040 | TICKS delta=806 | dllmain_rodou=1
payload-7860.json: ticks=1024 -> 1152 (crescendo), base=0x2E67F2B0000, why=hvboot
target vivo apos a injecao; encerrado/limpo no fluxo
```

Crash simulado (crash_simulation):
```
write do magic no gatilho via pipeline real (com backup) -> morte medida em <1 s
exit_code=3221225477 (0xC0000005) | state phase=crash-begin | stdout com a fase
verdict crash_suspected + quarentena ativa (mecanismo bench-crash-simulation, confidence high)
```

Paridade (bloco do relatorio): gaps declarados PROD_MUTATION_FORBIDDEN / BENCH_CRASH_EVIDENCE_USERMODE /
BENCH_NO_ROBLOX_STRUCTS; decisao real: bench=allow, producao=POLICY_TARGET_KIND_FORBIDDEN.

## 4. RESULTADOS DOS GATES

```
hv_selftest .......... 75 tools, 78/78 negativos, stage1 15/15, stage2 17/17, stage3 19/19, stage4 16/16
verify-mcp ........... 280 PASS / 0 FAIL / 0 SKIP (foreground, arvore limpa)
verify-all ........... 21 PASS / 0 FAIL / 0 SKIP (com build) | 15 PASS / 0 FAIL / 0 SKIP (--no-build, pin estrito)
run_tests (canonico).. EXIT=0 — 15 suites: 224+41+30+35+38+49+43+55+38+26+38+32+20+18 pass, 0 fail
                      (verify-mcp 280/0/0 e verify-all 21/0/0 dentro do canonico; deploy 30/30 no manifesto)

Nota de execucao: uma rodada anterior do gate rodou com DOIS mcpgate sobrepostos (twin em background)
e produziu 6 falsos FAIL (locks build/listener colididos) — o rerun limpo, sem concorrencia, e' o que
esta' publicado acima (0 FAIL). Licao registrada na skill do MCP.
```

## 5. PONTOS FRACOS (auto-declarados)

1. **Escrita real no cliente segue NAO medida** — por desenho da etapa; a mutacao real em alvo de
   producao e' NEGADA (`POLICY_TARGET_KIND_FORBIDDEN`). O que a bancada mede e' o MESMO pipeline
   (mesmos modulos), nao o cliente.
2. **Crash de bancada e' user-mode deliberado** (AV nao tratado): prova correlacao/efeito do
   experimento, nao causalidade de rota do cliente.
3. **Injecao de bancada usa payload PROPRIO** (manual-map + detour no pump); nao cobre rotas
   especificas do mo-client (place/job/scripts) — declarado em `BENCH_NO_ROBLOX_STRUCTS`.
4. **Paridade medida por decisao/plano/formatos** — nao ha execucao real em producao para comparar
   efeitos (seria a escrita proibida); o gap e' DECLARADO, nao escondido.
5. **Hash de modulo tem orcamento** (2,5 s): acima disso o modulo sai `unverified` com o motivo
   (`budget_hit`); instalacoes muito grandes ficam parcialmente sem hash por rodada.
6. **Assinatura por modulo NAO e' verificada** (custo de Authenticode por arquivo): `signed` fica
   `unverified` com basis; so' o exe principal tem verificacao dedicada.
7. **CIM continua elo externo** (~700 ms frio, cache 5 s): se cair, a deteccao de suite em voo vira
   `partial` e inject/driver NEGAM — o doctor diz exatamente qual evidencia falta.
8. **Quarentena de crash simulado fica ativa ate release manual** (TTL 24 h): e' o desenho
   (revisao humana); o gate/selftest liberam com justificativa ao fim dos casos.
9. **Binario de bancada e' reconstruido sem /Brepro** (TimeDateStamp do PE muda por build): o hash
   usado e' sempre o do disco POR RODADA (copia fresca por bench_id), entao isso nao afeta prova —
   mas builds do exe nao sao reproduziveis byte a byte (declarado).
10. **`hv_bench_exec` e' declaracao de politica INTERNA** (nao aparece em tools/list): o gate confere
    o contrato dela via `hv_policy op=list`.

## Binarios (hashes medidos nesta entrega)

| arquivo | sha256 |
|---|---|
| mo-rbx-host.exe | b6efdd83d892a515433186d2259aa165ac557c8aa54c0813320e3f2c45c5ca95 |
| mo-rbx-ui.exe | dc25710c7489ccd1f37f325dc0983a688e642ad49821f61198af2aee573507e0 |
| mo-client.dll | a46c86d16e1bb3537c65748c3e10e8653584f0e9fff5bdda7a4ee7119cf63bb3 |
| hv1_native.dll | abc84aca003aa8bb14e0e8c853ab320d848e855dc5439511348b4ee280284d30 |
| bridge_target.exe | 10b103c6b92f1e2435f2cb0f537fb6088a569cd52651a8a3480957725e60e092 |

medido em 2026-11-22T02:25:15.000Z · HEAD d363c68 · tree limpa · versao 1.63

## Reparo v1.63 — politica por risco (sem bloqueio generico por target_kind)

Contexto: a E4 introduziu `POLICY_TARGET_KIND_FORBIDDEN` como suposicao conservadora (bloqueio generico de
mutate/inject/driver quando `target.kind != bench`). O reparo REMOVE esse bloqueio: a decisao volta a ser
TECNICA, por chamada — risk + capability + target binding + prova fresca + hash de binario + crash + suite
em voo + dry-run/approval + rate + lock + backup/undo + gate + auditoria. `target_kind`, `dry_run` e
`target_touched` passam a ser REGISTRADOS na decisao (base, audit, policySummary, policyFailure); nenhum
deles bloqueia por si.

Matriz implementada (medida no stage4 com alvos sinteticos, simulate=true):
```
production | read/observe          -> allow
production | mutate/inject/driver  | dry_run=true  -> dry_run (plano permitido; target_touched=false)
production | mutate/inject/driver  | dry_run=false -> allow se politica, prova, lock, backup/undo e gate ok
bench      | mutate/inject/driver  | dry_run=false -> allow se politica, prova, lock, backup/undo e gate ok
production | release               -> deny POLICY_MODE_FORBIDDEN (contrato de MODO: production concede
                                      somente memory_read/observe/policy_read)
```

`POLICY_TARGET_KIND_FORBIDDEN` deixa de existir como decisao de politica. O gate verifica por
`hv_policy op=explain` que a decisao de producao NAO carrega mais esse codigo; o gate NAO executa escrita
real no cliente — a execucao real e' coberta pela bancada (MESMO pipeline, alvo descartavel) e pelos
casos de decisao do stage4.

Selftest stage4 (16 -> 19 casos): `policy_matrix_risk_kind` (matriz por risco: reads/dry-run/mutate/
inject reais nos dois kinds + campos auditaveis), `policy_risk_driver_sintetico` (risco driver sem tool
declarada, declaracao temporaria), `policy_continuity_patch` (patch no projeto base: fs/manifesto; patch
no alvo: mem_write com backup+undo exigidos; rollback sempre permitido), `policy_linguagem_tecnica`
(0 termos morais/subjetivos em policy/server/mutate/policy.config.json). `bench_paridade_gaps` passa a
exigir o gap declarado `PROD_MUTATION_GATED` (substitui `PROD_MUTATION_FORBIDDEN`).

Reparo-2 (medido, nao suposto): `hv_policy op=quarantine_list` estourava o teto de 48 KB — arquivo com
123 folds / 48018 B de registros -> resposta 49212 B -> spill (preview sem `quarantines`) e o check
"quarentena ativa na lista" falhava por INSTRUMENTO, nao por politica. Visao COMPACTA: ativos SEMPRE
presentes (55 medidos) + inativos capados (max=60); resposta medida: 40711 B < 49152.

Numeros medidos nesta rodada (reparo):
- probe da matriz (repo + implantado, simulate): 16/16 casos, 0 FAIL; nenhuma decisao carrega
  POLICY_TARGET_KIND_FORBIDDEN (14 decisoes, kinds production+bench).
- hv_selftest (implantado): 75 tools, 78/78 negativos, stage1 15/15, stage2 17/17, stage3 19/19,
  stage4 19/19.
- verify-mcp (mcpgate, arvore em edicao): 282 PASS / 0 FAIL / 1 SKIP (SKIP = release positivo, que
  exige arvore limpa; rodada 1 do gate: 280/1/1, FAIL diagnosticado e corrigido no reparo-2).
- rodada canonica (run_tests.sh, arvore limpa, HEAD d363c68): EXIT=0 — 15 suites:
  224+41+30+35+38+49+43+55+38+26+38+32+20+18 pass, 0 fail; verify-mcp DENTRO do canonico:
  283 PASS / 0 FAIL / 0 SKIP (arvore limpa; o release positivo rodou); verify-all:
  21 PASS / 0 FAIL / 0 SKIP (com build) | 15 PASS / 0 FAIL / 0 SKIP (--no-build, pin estrito). bridge_target.exe reconstruido pelo build e RE-PINADO
  nesta secao (binario nao reproduzivel byte a byte; host/ui/dll/hv1_native inalterados).
