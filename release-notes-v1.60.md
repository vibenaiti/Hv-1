# HV-1 v1.60 — MCP hv2 Etapa 1: FUNDAÇÃO DE CONFIANÇA (target_id, prova vinculada, doctor de segurança, crash estruturado)

> Base `c123ea3` (v1.59). Esta etapa mexe **só** no servidor MCP (`roblox/mcp/**`, 18 módulos) e no gate
> (`roblox/tool/verify-mcp.sh`). Nenhuma primitiva de injeção nova, nenhuma rota de driver executada,
> nenhuma escrita de memória: os defeitos medidos na v1.59 eram de **instrumento**, e é isso que fecha aqui.

## D0 — O que estava medido antes (a dívida que a etapa paga)

| # | defeito medido | evidência |
|---|---|---|
| 1 | prova não vinculada ao alvo | `hv_mem_write` pid 8360 devolveu `proof.pid=3976` |
| 2 | doctor cego | `verdict:"ok"` com **2** bugchecks `0x50` no log do dia e cliente fechado |
| 3 | `hv_crash` só lista arquivos | operador teve de rodar `wevtutil` + `kd -z` na mão para ver P2=0/P3 fora de módulo/PROCESS=System |
| 4 | sem modelo de frescor | `studio.mode` das 06:28 lido às 14h como estado atual; `offsets_ok.build="desconhecida"` sem distinguir não medido de inválido |
| 5 | listener frágil | vida de 1800 s; morto, o doctor não dizia há quanto tempo |
| 6 | deploy parcial | `verify-mcp.sh` comparava **6 de 12** módulos |

## D1 — `target.js`: identidade imutável do alvo

`target_id = tgt_ + sha256(canonical)[0:24]`, canonical = `machine_id | boot_id | pid | base | build | sha256(exe) | session_id`.

Medido nesta máquina (pid 20624):

```
target_id   tgt_b01144a136235055797642c8
canonical   hv2-target-v1|machine=5737s573-p744-v537-o120-i8171m54|boot=boot_20261121T152925014Z|pid=20624|
            base=0x7ff73f9d0000|build=pe-4F25C703-154566656|exe=dfdae08055af...f418de|sid=1DD79DE4A86B377
boot_id     boot_20261121T152925014Z   (wevtutil System/EventID12 TimeCreated, UTC, 1 ms)
exe_sha256  dfdae08055af124973b6605f756ef394520164fd381b7287af8612d350f418de  (143.850.960 B)
```

Custos medidos: machine_id **17 ms** (reg), boot_id **23 ms** (wevtutil XML), sha256 do exe **92 ms** frio /
**0 ms** cacheado por `(path,size,mtime)`; `targetFor` completo **1 ms** depois do primeiro hash.

Decisões:
- `boot_id` sai do `TimeCreated` do EventID 12 em **XML**. O campo `Date:` do `/f:text` é hora LOCAL rotulada
  `Z` (armadilha medida: bugcheck de 12:29 local aparecia como `12:29Z` com boot real às `15:29Z`). Fallbacks:
  CIM `LastBootUpTime` (precisão 1 s) e `os.uptime` (minuto) — o último nasce `verified:false`.
- `machine_id` ausente cai para hostname com `stable:false` (nunca finge ser o MachineGuid).
- `identity_complete=false` quando falta componente — e nesse caso **não existe `target_id`** (identidade
  parcial não nomeia alvo); prova incompleta é **recusada** (`ERROR_PROVA_INCOMPLETA`), porque sem dado não é
  dado seguro.

## D2 — prova BINDADA, com assinatura

`proof` agora é:

```json
{"target_id":"tgt_b01144a136235055797642c8","target_hash":"b01144a1...46ea","boot_id":"boot_20261121T152925014Z",
 "exe_sha256":"dfdae080...f418de","session_id":"1DD79DE4A86B377","pid":20624,"base":"0x7FF73F9D0000",
 "build":"pe-4F25C703-154566656","ts":1795284179582,"age_ms":1,"exe_mtime":"2026-11-18T18:45:32.621Z",
 "target_present":true,"identity_complete":true,"target_bound":true,"boot_bound":true,"exe_bound":true,
 "missing":[],"fresh":true,"signature":"5861556b50336a66...fe010b4"}
```

`signature = HMAC-SHA256(chave_local, target|pid|base|build|exe|boot|sid|ts)`. Chave em
`C:\hv\hv2mcp.proof-key` (32 bytes, criada uma vez). Ordem de recusa em `staleCheck`:
`SEM_TS → SEM_TARGET → ASSINATURA_INVALIDA → INCOMPLETA → TARGET_MISMATCH → PID_MORTO → PROVA_STALE`.
Compatibilidade: `pid/base/build/ts/age_ms/exe_mtime` mantidos com o mesmo nome e tipo.

Quebra deliberada e nomeada: `.proof.json` gerado pela v1.55 (sem `target_id`/assinatura) passa a devolver
`ERROR_PROVA_SEM_TARGET` com `destrava: refazer o snapshot`. Snapshots antigos não são aceitos por acidente.

O defeito do `hv_mem_write` pid 8360 → proof pid 3976 fecha em `state.js`: `resolvePid()` compara o pid pedido
com `target.components.pid` e recusa com `ERROR_TARGET_MISMATCH` **antes** de rodar o `hv_mem.exe`.

## D3 — `security.js` + doctor: veredito de 4 estados, nunca "ok por omissão"

`buildSecuritySnapshot()` coleta, cada campo com `{value, source, captured_at, age_ms, ttl_ms, freshness, evidence_ref}`:
HVCI/VBS (registro), KDNET/hypervisor (bcdedit), mitigações efetivas do processo (`Get-ProcessMitigation -Id`),
boot id/uptime, drivers **Running** (`driverquery /v`), bugchecks 1001 (XML), minidumps, suites em voo
(`hv2ctl canon --status` + `cl.exe/link.exe`), listener, cliente e locks.

`verdictOf()` é função PURA dos fatos (testável sem ambiente). Estados: `ok | degraded | blocked | unknown`.

Medido agora (cliente aberto, Studio aberto, listener vivo):

```
verdict=degraded  wall_ms=1757
warnings=[BUGCHECK_24H, TREE_SUJA, CACHE_EXPIRED]
bugchecks n_recent=2  latest_age_ms=9204752   (2h33m; 0x50)
studio    mode=nao_edit  mode_is_current=false  freshness=expired  age_ms=41681049  (11h34m)
offsets   build=pe-4F25C703-154566656  build_state=measured
actions   memory_read=ok  memory_write=ok  inject=ok  place_run=degraded
security  hvci.enabled=false (VBS=0, chave Enabled ausente)  kdnet.enabled=false
          mitigations dep=true cfg=false aslr_high_entropy=true
          drivers n_running=157 n_third_party=78
```

Regras duras implementadas: bugcheck < 15 min → `blocked`; bugcheck < 24 h → nunca `ok`; cliente ausente →
`memory_*` bloqueado e veredito ≠ ok; listener morto → `place_run` bloqueado + `dead_for_ms`; log de bugcheck
ilegível → `unknown` (nunca `ok`); `ok` exige todos os fatos medidos e zero aviso de risco.

## D4 — `hv_crash_analyze`: bugcheck + `!analyze` estruturados

Saída medida no dump `112126-15546-01.dmp` (`crash_40670ec5c425`, kd 4,6 s com símbolos em cache):

```
bugcheck   0x50 PAGE_FAULT_IN_NONPAGED_AREA  P1=fffffa05bf32f5f0 P2=0 P3=ffff9984dd9d1a6e P4=2
process    System
module     nt  (nt!MiSystemFault+169c51) — confidence=low: o basis diz que o offset e' IMPLAUSÍVEL (1,48 MB
           além da função, símbolo impresso sem o prefixo 0x)
stack      6 frames (KeBugCheckEx → MiSystemFault → MmAccessFault → KiPageFault → 0xffff9984`dd9d1a6e → 0x69)
evidence   dump_path, kd_output_path=C:\hv\hv2out\kd-crash_40670ec5c425.txt, event:System/1001#158327
classification  likely_cause=memory  confidence=low  action=investigate  applied=false  route_touched=false
signals    acesso=execute (P4=2); p2_zero; ip_fora_de_modulo; offset_de_simbolo_implausivel;
           modulo_nt_por_simbolo_frouxo; casamento_dump_evento (delta 2 s)
```

A leitura honesta: o IP de falha **não pertence a módulo nenhum** e P4=2 é execução — fluxo de controle
corrompido. A análise **não nomeia driver** (não há evidência para isso) e registra `crash_analysis` no ledger
sem refutar rota. `kd` ausente → `analysis_status:"unavailable"` com o evento 1001 preservado.

## D5 — frescor explícito

`freshness.js` devolve `{value, source, captured_at, age_ms, ttl_ms, freshness, state, staleness, invalid_reason}`.
Janela: `age<=ttl` fresh; `ttl<age<=4x ttl` stale; acima expired; sem `captured_at` unmeasured/unknown;
medido e refutado invalid. `offsets_ok.build` ganhou `build_state: measured|unmeasured|invalid|unknown` + `build_why`.

## D6 — listener lifecycle + `hv_listener_restart`

Doctor expõe `state | started_at | last_heartbeat_at | ttl_ms | dead_for_ms | dead_for_source | restart_allowed | restart_command`.
Stop grava **túmulo** (`stopped:true, stopped_ts`) em vez de apagar `listener.json` (apagar matava a evidência
de quando morreu). `hv_place_run` continua recusando com `ERROR_LISTENER_MORTO` e agora anexa
`dead_for_ms/restart_command`. Restart só por chamada explícita (`hv_listener_restart` / `op=restart`).
O health check do start passou de 4 s para **15 s** (medido: o python pode levar >4 s para bindar depois de um
stop) e, se não subir, o filho é morto (órfão sem registro era o que deixava o restart "morto" com processo vivo).

## D7 — deploy completo por manifesto

`roblox/mcp/mcp.manifest.json` (18 módulos): path, sha256 **normalizado LF**, bytes, versão (2.6.0), deps
internas e externas. Regeneração: `node roblox/mcp/manifest.js --write`; deploy:
`node roblox/mcp/manifest.js --deploy --to C:/hv/hv2mcp`. `verify-mcp.sh` roda `--check --deployed` antes do
gate e reprova com `MODULO_FORA_DO_MANIFESTO`, `MANIFESTO_HASH_DIVERGE`, `DEPLOY_MODULO_EXTRA/AUSENTE`.

> Nota de desenho: o pedido citava `hv2ctl mcp manifest` como exemplo. O `hv2ctl.exe` não tem subcomando
> `mcp` e adicioná-lo exigiria rebuild do binário C++ (fora do escopo do MCP). O comando dedicado ficou no
> Node (`manifest.js --write`), que é quem conhece os módulos; o wrapper fino continua valendo para domínio.

## D8 — telemetria mínima

`C:\hv\hv2mcp-telemetry.jsonl`, JSONL append-only, 8 MB + rotação `.1`, eventos:
`tool_invocation, policy_decision, proof_validation, target_mismatch, crash_analysis, cache_staleness,
listener_lifecycle, manifest_verify`. Todo evento tem `request_id` (`req_...`) e `server_pid`.
**Correlação por id, não por tempo**: eventos aninhados (prova, listener, crash, cache, política) herdam o
`request_id` da `tool_invocation` que os causou via `AsyncLocalStorage` e saem marcados `nested:true`.
Redação na origem: `hex/code/data/raw/payload/bytes/mem/buffer/...` viram `{redacted:true,len}`; caminhos viram
basename; strings cortadas em 200 chars; `proof` completo (com hash/signature) não entra.
`hv_telemetry` devolve visão compacta com teto de 40 KB (o arquivo tem o evento inteiro).

## D9 — selftest: 13 casos da fundação, contrato semântico

`stage1` (todos comparam campo/erro específico, não "não crashou"): `proof_sem_target_id`,
`proof_pid_divergente` (com controle positivo no mesmo alvo), `proof_expirado`, `proof_adulterada`,
`target_identidade_incompleta_sem_id` (identidade parcial → `target_id=null`, nunca alvo inventado),
`doctor_bugcheck_recente` (5 min→blocked, 2 h→degraded, 0→ok como controle), `doctor_cliente_fechado`,
`doctor_listener_morto` (dead_for_ms=420000), `doctor_sem_evidencia_unknown`, `cache_stale`
(2x=stale, 30x=expired, sem ts=unmeasured, refutado=invalid, build invalid/unmeasured),
`crash_analyze` (contrato: code presente se analisou; route_touched=false),
`crash_classify_offset_implausivel` (símbolo `+169c51` sem `0x` → sinal de implausibilidade + confiança `low`),
`manifest_modulo_novo`, `manifest_hash_divergente`, `manifest_cobertura_total`.

Medido: `n_tools=66`, negativos **69/69**, `pos_fail=0`, `stage1 15/15`.

## D10 — gate

`node roblox/mcp/mcpgate.js --server C:/hv/hv2mcp/server.js` → **121 PASS / 0 FAIL / 0 SKIP** em árvore limpa
(120 com a árvore suja: o release positivo vira SKIP, como antes). `verify-mcp.sh` roda o mesmo gate + o
manifesto e publica `TOTAL: 121 pass, 0 fail, 0 skip`.

## D11 — resultado do canônico (medido nesta entrega)

```
bash scripts/run_tests.sh            (com build)  15 suites: 807 pass / 0 fail / 9 skip   verify-all 21/0/0  EXIT=0
bash scripts/run_tests.sh --no-build             15 suites: 772 pass / 0 fail / 9 skip   verify-all 15/0/0  EXIT=0
bash roblox/tool/verify-all.sh       (com build) 21 PASS / 0 FAIL / 0 SKIP  rc=0   <- no commit final
bash roblox/tool/verify-mcp.sh                   121 PASS / 0 FAIL / 0 SKIP            <- verify-mcp 121/0/0
hv_selftest mode=schema                          66 tools | negativos 69/69 | stage1 14/14 | pos_fail 0
```

A rodada com build foi medida no commit imediatamente anterior (`74bb632`) e a rodada `--no-build` + `verify-all`
com build no commit final: as três últimas mudanças (target_id só com identidade completa, correlação por
`request_id` via AsyncLocalStorage, janela de 15 s do listener) são JS e estão cobertas pelo `verify-mcp`
(121 checks), que roda dentro das duas rodadas.

## PONTOS FRACOS DECLARADOS

1. **Assinatura local não é atestação remota.** Quem tiver a chave (`C:\hv\hv2mcp.proof-key`) forja prova. Ela
   prova adulteração acidental/entre processos, não resiste a um adversário com o mesmo usuário.
2. **`machine_id` é o MachineGuid**, que neste host já vem embaralhado (`5737s573-...`); é componente de
   identidade, não raiz de confiança.
3. **`exe_sha256` depende de leitura do binário** (144 MB). Cache por `(path,size,mtime)`: troca de mesmo
   tamanho e mesmo mtime passaria — teórico, mas é o buraco do cache.
4. **`boot_id` depende do log System.** Log limpo/rotacionado cai para CIM (1 s) e depois uptime (minuto,
   `verified:false`); nesse último caso a prova é recusada por `ERROR_PROVA_INCOMPLETA` (fail-closed).
5. **doctor em 1,7–1,8 s** (orçamento 3 s). Numa máquina carregada pode estourar o gate — o custo é
   `driverquery` (0,5 s) + `Get-ProcessMitigation` (0,2 s) + `wevtutil` (0,1 s) + hash frio do exe (0,1 s).
6. **A classificação de crash é conservadora e baseada em regras.** Para este dump ela diz `memory/low` e
   **não** nomeia driver: o IP de falha está fora de módulo. O `MODULE_NAME` do `!analyze` (`nt`) é mantido com
   `confidence=low` porque o offset do símbolo é implausível; o parser lê esse offset como **hex** com ou sem
   `0x` (convenção do kd) — um offset em decimal seria lido errado.
7. **`n_third_party=78`** é lista de suspeitos por heurística (nome/caminho + "não-Microsoft"), não atribuição.
8. **Minidumps/bugchecks limitados** (12 dumps, 20 eventos) — janela suficiente para o operador, não é índice completo.
9. **`hv_manifest op=deploy` copia, não apaga.** Um `.js` órfão no destino faz o check falhar (por desenho) até
   ser removido à mão; não há `--prune` nesta etapa.
10. **`hv_crash_analyze {dump}` inexistente agora é erro** (`ERROR_ARTEFATO_AUSENTE`) em vez de cair no dump mais
    recente. Era falso positivo real (o gate pegou): analisava outro crash e devolvia `ok`.

## BINÁRIOS: por que o host mudou nesta etapa (medido)

Esta etapa é JS/gate, mas `rbx_version.h` (1.59→1.60) é **embutido** no executável: o rebuild do host mudou o
hash de `fa5a6d6a…` para `31226ff4…`. Determinismo medido em duas execuções consecutivas de
`build-host.bat` com as mesmas entradas: **31226ff4… = 31226ff4…** (byte-idêntico). Ou seja, o pin da nota é
comparável em modo com build **desde que a versão não mude entre o build e a nota**.

## Binarios (hashes medidos nesta entrega)

| arquivo | sha256 |
|---|---|
| mo-rbx-host.exe | 31226ff42ff1f4e9699b6c53e42a32342159beae3c739b0aea6a072bb11f99f6 |
| mo-rbx-ui.exe | dc25710c7489ccd1f37f325dc0983a688e642ad49821f61198af2aee573507e0 |
| mo-client.dll | a46c86d16e1bb3537c65748c3e10e8653584f0e9fff5bdda7a4ee7119cf63bb3 |
| hv1_native.dll | 7529188e053a4b3571a75189e459fa74fc281de3b10106f5439b3c2d02202754 |
| bridge_target.exe | bfa17a52e9554f7fe35ab2bece46430331fc0efac23e1f50e6304c7361b52258 |

medido em 2026-11-21T18:49:05.958Z · HEAD 4b1d015 · tree limpa · versao 1.60
