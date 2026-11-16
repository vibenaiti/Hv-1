# v3.5.35 — Reconstrução do `gt` por âncora de conteúdo: cadeia medida; cliente vivo sem DataModel falha fechado

Data: 2026-11-15. Verificação: `roblox/tool/verify-prod.sh` → **27 pass, 0 fail**.

## Escopo

- **Novo `content_anchor_scanner.{h,cpp}`**: acha um `TString` pelos BYTES da string e **mede** o
  layout do cabeçalho (8 combinações: dados em 4 posições × len `u32`/`u64`), em vez de assumir o
  layout da build anterior.
- **Novo `gt_reconstructor.{h,cpp}`**: cadeia `TString("typeof")` → `TValue` de chave → vetor de nós →
  tabela global → campo do `lua_State`. Cada elo validado por leitura; offsets saem medidos.
- **`state_scanner`**: modos `--gt`, `--resolve-state` (gt primeiro, varredura estrutural depois,
  `ERROR_NO_VALID_GT` no fim), `--dump-str`, `--count-str`.
- **`production_runner`**: estágio `gt_reconstruction` antes de `lua_state`; `ERROR_NO_VALID_GT`;
  JSON com `gt_reconstruction` (`anchor_found`, `gt_addr`, `state_gt_off`, `keys_found`, …) e
  `state_scanner` (`lua_state`, `status`, `source`). Escapes de JSON corrigidos nos campos de texto.

## Medido — alvo de controle (a cadeia funciona, ponta a ponta)

```
TString "typeof" em 0x1BDBD040800 (layout data+0x18 len+0x14, MEDIDO)
1 referência -> vetor de nós 0x1BDBD040400
TABELA GLOBAL 0x1BDBD040000 (tt+0x0=6, lsizenode+0x5=2, node+0x28)  chaves=3
lua_State 0x1BDBD041800 (tt=9 em +0x0, gt em +0x78, top legível)
16 ms | 25.706.496 B varridos
```

`--prod-drive <pid> 0 <gt> <rva_f_call>` (entrada com `state=0`, a reconstrução decide o estado):

```
PROD status=SUCCESS abi=DERIVED offsets=1 exec="SUCCESS" out="chunk retornou numero 1" alive=1 total=172 ms
gt_reconstruction RECONSTRUCTED | state_scanner VALID / fonte=gt_reconstructor
```

## Medido — cliente vivo 0.746 (sem DataModel): falha fechada, com números

| medida | valor |
|---|---|
| ocorrências dos bytes `"typeof"` | 994 |
| layouts de `TString` testados / checagens | 8 / 7.952 |
| `TString` válidos | **0** |
| varredura | 3.881.310.976 B |
| resultado | `gt_reconstruction FAILED`, `error=ERROR_NO_VALID_GT`, `run FAILED/ERROR_NO_VALID_GT` |

O dump mostra que as 994 ocorrências são literais C++ do parser do Luau e source JavaScript do
WebView2 — nenhum objeto Lua. E o log do próprio cliente diz por quê:
`SurfaceController::RenderJob::stepDataModelJob: No DM yet. Continue...` (mais timeouts de rede em
`10.110.101.222:5052` e `silver.roblox.com`). **Sem DataModel não há ambiente global, logo não há
`TString "typeof"`** — a falha é ambiente, não do reconstrutor.

## Premissa refutada

A diretiva propõe varredura estrutural do `gt` (`tt=6`, `lsizenode@0x05`, `node@0x28`) como método
principal. Medido: no cliente vivo dá 0 confirmações em 2.901.045 candidatos (P1.10); no alvo de
controle a mesma varredura dá 19 candidatos e o reconstrutor acha a tabela em **16 ms**. O problema
nunca foi a forma da tabela — é a ausência da âncora de conteúdo. Além disso, nos dois alvos o campo
`+0x78` do `lua_State` aponta para a **tabela global** (`tt=6`), não para um `lua_GlobalState`.

## Ordem invertida (com motivo medido)

`--resolve-state` tenta o reconstrutor **primeiro** (16 ms com âncora, na região dela) e só depois a
varredura estrutural (dezenas de segundos em 3,3 GB). Mesmo desfecho final da diretiva, sem pagar a
varredura caro antes.

## Pontos fracos

Ver §6 do doc `roblox/docs/P1.11-gt-reconstruction-2026-11-15.md`: a âncora exige ambiente global
existente; `ERROR_NO_VALID_GT` não separa "sem VM" de "cabeçalho diferente" (o laudo traz
`needle_hits` e as 8 contagens de layout para separar à mão); `node_slots` é um piso; a impressão
digital do estado aceita um ponteiro plausível único; o escopo restrito à região da âncora é o que
entrega os 16 ms e cai para global automaticamente quando necessário; o snippet não rodou no cliente
vivo (sem DataModel), só no alvo de controle.

## Hashes dos binários

| binário | sha256 |
|---|---|
| `C:/hv/mo-rbx-host.exe` | `6c1f33e849078adfe06a0f57778a0a2ede71829f012422c8d932bdfac443486f` |
| `C:/hv/mo-rbx-ui.exe` | `07295a7e39d32ba16d9c0c33f33cfb04aeb34caf9f1325dfa33851c660cf18af` |
| `C:/hv/mo-client.dll` | `a46c86d16e1bb3537c65748c3e10e8653584f0e9fff5bdda7a4ee7119cf63bb3` |

Os hashes de `hv_dr.exe`, `rcm_selftest.exe` e `state_scanner.exe` desta rodada em
`release-notes-v3.5.35.sha256`.

## Artefatos

`roblox/tool/probes/content_anchor_scanner.{h,cpp}`, `gt_reconstructor.{h,cpp}`,
`state_scanner.cpp`, `production_runner.{h,cpp}`, `roblox/tool/verify-prod.sh`,
`roblox/docs/P1.11-gt-reconstruction-2026-11-15.md`.