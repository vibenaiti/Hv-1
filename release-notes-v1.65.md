# HV-2 v1.65 — EFICÁCIA DO hv2mcp: dm ancorado, lote com escrita, resolvedor por oráculo, códigos distintos

Base: v1.64 / commit c5675fd. Servidor MCP 2.10.0 (manifesto 31 módulos).

## Números medidos (bench antes/depois, mesma conexão, mesmo cliente pid 11256, place 70436455086277)

Ferramenta: `roblox/mcp/mcpbench.js --phase before|after` (JSON-RPC real por stdio; tokens = chars/4, declarado).
Artefatos: `C:/hv/hv2out/mcpbench-before.json`, `-after.json`, `-compare.json`.

| item | antes | depois | ganho |
|---|---|---|---|
| #1 `hv_dm` 5 chamadas (ms) | `[843, 218, 218, 229, 215]` p50=218 | `[418, 2, 1, 2, 2]` p50=2 | **p50 −99,1%**; total 1723→425 ms (−75,3%) |
| #2 lote com 3 mutações | 4 chamadas (1 lote recusado + 3 individuais), 7 890 chars | **1 chamada**, 1 848 chars, 3 itens `dry_run=true`/`applied=false` | chamadas −75%; chars −76,6% |
| #4 resolver por oráculo | 3 chamadas (needle + 2 leituras), 4 131 chars | **1 chamada**, 1 980 chars, `oracle.va=0x23B91F40EC0` | chamadas −66,7%; chars −52,1% |
| #6 códigos distintos | sem `error`; 1 leitura de fonte para separar causa | `ERROR_DM_CACHE` / `ERROR_CHAIN_DEAD` + `destrava` | turnos de diagnóstico 1→**0** |
| global (3 cenários) | 12 chamadas · 4 961 tokens · 6 199 ms | 7 chamadas · 3 568 tokens · 4 483 ms | chamadas −41,7% · tokens −28,1% · ms −27,7% · **média dos 3 eixos = +32,5%** |

Leitura honesta: o `dm` ficou 99% mais rápido em regime (o alvo <50 ms é cumprido em toda chamada depois da
primeira da conexão: 1–2 ms). A primeira chamada de um processo novo ainda paga ~418 ms porque o envelope de
prova mede a sessão (`hv2ctl smap`) — esse custo é anterior a esta rodada e não foi alterado.

## O que mudou

### #1 DataModel ancorado em arquivo (não daemon)
`hv2ctl` agora mantém `C:/hv/hv2mcp-dm-anchor.txt` (`hv2dm=1`, pid, sid, build, dm, place, game, ws, job,
srv, ts). Toda leitura revalida **pid + sid + build_hash + conteúdo** (place_id e Workspace lidos do DM) e,
se qualquer um divergir, rejeita com motivo nomeado (`build_changed`, `session_changed`, `pid_changed`,
`content_mismatch`, `workspace_invalid`, `corrupt`) e refaz a cadeia/varredura, regravando a âncora.
Save atômico (tmp + `MoveFileEx(REPLACE_EXISTING)`). Escolha por arquivo em vez de daemon: o MCP já é um
processo persistente; um daemon extra cria órfãos/pipes sem ganho de latência para o caminho do MCP, e o
arquivo serve também CLI e bancada. Medido no binário: `hv2ctl dm` 215 ms → **21 ms**; no MCP, cache de
processo de 1 s → **1–2 ms**. Invalidação por build_hash provada no selftest (tamper + `refresh=true`).

### #2 `hv_batch` com `hv_mem_write` e dry-run por item
O lote aceita mutação: cap **64** itens (antes 32), preflight de ferramenta + schema + confirmação ANTES de
executar, `dry_run=true` forçado por item (default), e `allow_confirm=true` + `confirm=true` para execução
real (que continua passando por política, prova, lock, backup e undo). Item inválido volta com `code`
(`BATCH_TOOL_NAO_PERMITIDA`, `BATCH_ARGS_INVALIDOS`, `BATCH_CONFIRM_BLOCKED`) e nada roda. Cada resultado
traz `dry_run/applied/target_touched`.

### #4 `hv_needle --oracle` (resolvedor)
`hv_needle` ganhou `oracle` (`datamodel|dm|workspace|place_id|game_id|job_id|server`), `oracle_hop`
(`+0x1a0`, `*+0x18`, `*+0x18+0x10`; `*` dereferencia o hit), `oracle_type` (`qword|u32|str`), `oracle_eq`
(valor explícito para teste/replay) e `oracle_max`. O esperado é lido do `dm_cheap` no MESMO processo; cada
candidato é checado ali e a resposta devolve `oracle.va`, `checked`, `matched`, `read_fail`. Zero match é
`sem_premissa` + `ORACLE_SEM_MATCH` (nunca um zero silencioso). Ganhou também `--start/--end` para restringir
o universo. Medido: 3 chamadas → 1; o VA resolvido é o próprio DataModel.

### #6 Códigos distintos
O caminho do dm separa `ERROR_DM_CACHE` (havia âncora e ela foi rejeitada; o refresh também falhou) de
`ERROR_CHAIN_DEAD` (sem âncora e cadeia fixa morta). Cada um traz `why`, `cache.stale_reason` e `destrava`.
O hook `HV2_DM_FORCE=chain_dead|cache_error` (off por default) exercita os dois no selftest sem matar o
cliente. Antes o retorno era `sem_premissa` + texto: para separar causa de cache de causa de cadeia era
preciso ler o fonte (1 turno); agora é 0.

### Média prioridade (implementada nesta rodada)
- **#3 page-in**: `hv_read` ganhou fallback automático para `ReadProcessMemory` quando o caminho CR3 falha e
  `--rwm` para forçar o canal; a resposta diz `method` (`cr3_walk|rpm|rpm_fallback`) e `page_in`; falha dos
  dois = `ERROR_READ_FISICA` + `fallback_tried=true`. Teste positivo: mesmo hex pelos dois canais.
- **#5 payload paginado**: `hv_needle --cursor/--page` pagina no BINÁRIO, antes do spill de 48 KB. O spill
  agora emite envelope JSON VÁLIDO (`truncated,bytes,log,verdict,preview`) e o servidor lê o arquivo de
  volta quando `truncated:true`. Medido: 2 000 slots = 190 568 B (spill) → 32 slots = 3,7 KB; resposta MCP
  de 32 slots = 6,1 KB com `next_cursor`.
- **#8 idades separadas**: `session_age_s` (uptime do processo, `age_kind=process_uptime_s`) e
  `cache_age_ms`/`dm_cache.age_ms` (idade da âncora, `anchor_measurement_ms`), além de `cache.mem_age_ms`
  (cópia do processo). A tabela de idades do `hv_dm` e do `hv_where` não mistura mais as duas.
- **telemetria x rotação (defeito de instrumento medido no gate)**: uma rodada longa do `verify-mcp`
  atravessa a rotação de 8 MB do JSONL; `hv_telemetry {kind}` lia só o arquivo corrente e os eventos do
  INÍCIO da mesma rodada (`bench_run_complete`, `bench_report_generated`, `parity_gap_detected`)
  "desapareciam" (3 FAIL falsos). `tail()` agora lê `.1` + corrente para consultas por kind e devolve
  `rotated:true`; medido: 5 eventos recuperados do `.1`.

### #7 releasebuild
Backlog (workaround existente: `hv_release write=true` depois do build). Nada alterado.

## Selftest e gates

- `hv_selftest`: **ok=true**, negativos **78/78**; stage1 15/15, stage2 17/17, stage3 19/19, stage4 19/19,
  **stage5 12/12** (dm persistente, invalidação por build_hash, content mismatch, códigos distintos, batch
  com mem_write, cap 64, confirm bloqueado, oráculo positivo, oráculo sem match, paginação, page-in,
  idades separadas). Wall 32,8 s.
- `verify-mcp`: **279 PASS / 0 FAIL / 2 SKIP** (EXIT=0), incluindo os 3 checks novos do stage5.
- `verify-all` (com build): **21 PASS / 0 FAIL / 0 SKIP** (EXIT=0); `--no-build`: 15/0/0.
- `bash scripts/run_tests.sh` (suíte canônica, 15 gates + verify-all): **EXIT=0** — verify-prod 224/0/2,
  verify-mcp 279/0/2, verify-all 21/0/0.

## Arquivos alterados
- `roblox/src/hv2ctl_ops.cpp` — âncora do dm, códigos distintos, oráculo, range e paginação do needle, spill JSON válido.
- `roblox/src/hv2ctl.cpp` — `hv_read --rwm` + fallback page-in.
- `roblox/src/rbx_core.cpp` / `roblox/include/rbx_core.h` — `set_datamodel_cached`, `rpm_read`.
- `roblox/mcp/server.js` — dmNow (cache de processo + idades + códigos), hv_needle (oráculo/range/página), hv_batch (cap 64, dry-run por item, preflight), hv_read `rwm`, hv_where idades, versão 2.10.0.
- `roblox/mcp/selftest.js` — stage5 (12 casos).
- `roblox/mcp/mcpgate.js` — checks do stage5.
- `roblox/mcp/mcpbench.js` — harness de eficácia antes/depois (novo).
- `roblox/mcp/mcp.manifest.json`, `roblox/tool/hv2mcp/` — manifesto/deploy (31 módulos).
- `version.json`, `roblox/include/rbx_version.h` — 1.65.

## Binários (sha256 do disco nesta entrega)

O host e o hv1_native foram RECONSTRUÍDOS porque `rbx_core.cpp/.h` ganharam `set_datamodel_cached` e
`rpm_read`; os hashes abaixo são os do disco depois do build do `verify-all` (host/ui determinísticos; o
bridge_target não é, e o gate com build só exige presença + pin).

| arquivo | sha256 |
|---|---|
| mo-rbx-host.exe | b8f9be67372dc8c6edfd518ba6f992d25611d4d018e7436ba89adf9c4dfed4ba |
| mo-rbx-ui.exe | dc25710c7489ccd1f37f325dc0983a688e642ad49821f61198af2aee573507e0 |
| mo-client.dll | a46c86d16e1bb3537c65748c3e10e8653584f0e9fff5bdda7a4ee7119cf63bb3 |
| hv1_native.dll | 6f84f93e92d6d1d432365d2c14c179cf22efdf0465ef4da4b0b034308508308f |
| bridge_target.exe | 7c4c8608d2e79dff18e09b406248b32788e65dbed5c7c2e0f646c7aec31b7dc0 |

`hv2ctl.exe` não entra na seção de binários do `hv_release`; o hash medido nesta entrega é
`sha256sum C:/hv/hv2ctl.exe` = ver `C:/hv/hv2out/hv2ctl-v1.65.sha256`.

## Riscos residuais (auto-declarados)
1. A primeira chamada de um processo MCP novo ainda paga ~418 ms (prova/smap no envelope), fora do alvo de 50 ms.
2. O `hv_dm` devolve mais campos (cache/idades): +33% de chars por chamada; o ganho global de tokens vem do
   lote e do oráculo, não do dm.
3. A âncora é um arquivo compartilhado: dois servidores MCP concorrentes podem regravá-la; a validação por
   conteúdo impede servir ponteiro errado, mas o último escritor vence.
4. O oráculo com `--oracle-max` trunca a checagem em padrões muito comuns; `truncated_checks=true` é explícito.
5. `hv_batch` com `allow_confirm=true` executa mutação real: a segurança continua sendo a política por item,
   não o lote. O default é dry-run.
6. `hv_read` em canal CR3 paged-out depende do SO permitir `ReadProcessMemory`; se ambos falharem, o erro é
   nomeado, não um zero.