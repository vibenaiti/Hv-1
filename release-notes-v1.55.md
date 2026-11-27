# HV-1 v1.55 — o MCP como MEMÓRIA DE PROVA: ledger de rejeição com enforcement, prova fresca, canal do lugar e selftest por tool

Ordem v1.55: parar de usar o MCP como sacola de tools. Toda tool que DECIDE passa a saber **falhar nomeado**,
e o que já foi refutado por medição não volta a ser tentado como se fosse novo (8 classes custaram caro).
Estado congelado desta entrega: repo `vibenaiti/Hv-1`, main `161d63f` (v1.54), árvore limpa, canônico 14 suítes
**687/0/9** + verify-all **20/0/0**. Medido e imutável: VM do cliente inalcançável por memória (dump sha
`8c6a375d`, AOB em RVA `0x2551BB0`); entrega na VM do cliente = **replicação** (`place_run --client` + relay).

Servidor: `roblox/mcp/server.js` **v2.5.0**, tools **45 → 61** (+16), implantado em `C:\hv\hv2mcp\server.js`
(módulos novos: `ledger.js`, `studio.js`, `doctor.js`, `selftest.js`, `mcpgate.js`; espelho em
`roblox/tool/hv2mcp/` sincronizado — antes ele estava em v2.3.0 e divergia do implantado sem nenhuma checagem).

## D1 — Ledger de rejeição com enforcement

`hv_offsets` ganhou o estado **REFUTED** com `prova{n, how, evidence}` e `build_hash`; `hv_route_ledger` guarda as
rotas. O ledger é `C:\hv\hv-ledger.jsonl` (append-only, uma linha JSON por registro).

Medido (gate `verify-mcp`, 2026-11-20):

```
(a) REFUTED sem prova         -> LEDGER_SEM_PROVA / exit 5 / 0 linhas gravadas no ledger
(b) consumir offset REFUTED   -> ERROR_OFFSET_REFUTADO / exit 3 / prova n=3 anexada / target_touched=false
(c) 4a tentativa da familia   -> ERROR_NAO_HA_9A_CLASSE / exit 3 / n_refutacoes=3 / target_touched=false
```

As **8 classes** refutadas por medição entram como semente de UMA família (`vm_mem_cliente_direta`), com a
evidência e a nota de origem de cada uma (R1 tstring layout medido, R2 âncoras de texto, R3 dump parcial do
`.text`, R4 loader/PAGE_NOACCESS, R5 4º salto do `bc`, R6 cadeia fixa do DataModel `0x0`, R7 dump sha parcial,
R8 página protegida) — com 8 refutações registradas, a 9ª tentativa nasce bloqueada.
Offsets reais refutados gravados por tool (`build_hash='*'`): `OFF_R3_TS_TEXT_18` (n=5287, 0 TStrings com o
layout medido e controle positivo aceito) e `OFF_R5_SC_KEY` (janela do `sc` deu 0 chave).

Check novo no `verify-all` (21º): `roblox/tool/refuted_scan.py` varre o repo atrás dos nomes REFUTED da build
viva — medido **refutados=2, hits=0**. Ele não é vácuo: o gate reprova se houver menos de 2 refutados reais.

Limite declarado: o guard roda **antes** do corpo da tool, então `op=refute` de um nome já REFUTED é recusado;
para regravar uma medição nova o caminho é `op=record`.

## D2 — Prova fresca

Todo retorno carrega `proof{pid, base, build, ts, age_ms, exe_mtime}`. Consumidor de artefato declara
`max_age_ms` (default 2 s quando o snapshot tem prova ao lado, `<arquivo>.proof.json`):

```
prova de 10 s recusada por 3 tools distintas: hv_diff, hv_restore, hv_offsets(op=check) -> ERROR_PROVA_STALE
idade medida publicada no erro: age_ms=10000
prova fresca (max_age_ms=60000): aceita, sem ERROR_PROVA_STALE
pid morto (proof.pid=999999) -> ERROR_PID_MORTO (nunca "0 candidatos")
snapshot ausente -> ERROR_ARTEFATO_AUSENTE (em vez de "snapshot nao lido")
```

`hv_snap` passou a gravar a prova ao lado do mapa (o `hv2ctl` não escreve `ts` dentro do snapshot).

## D3 — hv_doctor em uma chamada

Devolve `{pode_medir, cliente{pid,base,build,place,job}, canal, offsets_ok, listener{port,life,health},
studio{mode,place}, tree_clean, proximo_passo}`. Medido ao vivo: **wall 1.287 ms** (< 3 s), cliente
`pid=20060 base=0x7FF62C4B0000 build=pe-4F25C703-154566656 place=70436455086277`, `place` lido por `aob_live`
(ancorada — a cadeia fixa do DataModel devolve `0x0`, coerente com R6), listener morto → diagnóstico
"LISTENER morreu: `hv_listener op=start`".

Os **5 diagnósticos** são distintos por construção (`diagnose()` é função pura dos números medidos):
cliente fechado + Studio fechado / cliente fechado + Studio aberto / cliente no menu (`dm=0`) / listener morto /
árvore suja. Medido ao vivo nesta rodada: 2 desses estados (cliente em jogo e listener morto); os outros 3 foram
verificados na função de decisão com entradas medidas, **sem fechar o cliente do dono**.

## D4 — place_run / relay / listener como tools

`hv_place_run` (server|client, also_server, console_grep, clean), `hv_listener` (start|stop|health),
`hv_place_clean` (prefixos). Medido:

```
hv_listener start   -> health TCP 200 em 119 ms; start idempotente (ja_rodando=true); stop fecha a porta
hv_place_run sem listener -> ERROR_LISTENER_MORTO / target_touched=false  (antes seria events=0)
hv_place_clean      -> Studio em Edit, found_n=0, 30.136 ms (3 chamadas StudioMCP)
```

Defeito de instrumento encontrado e corrigido (v1.54 herdava): a propriedade `Source` do Roblox **normaliza
CRLF→LF**, então `sha_src != sha_readback` reprovava um script correto. Números do caso medido: bundle com
**737 CRLF**, `len_src=57199`, `len_readback=56462` (diferença = 737), primeiro byte divergente em 980 (`\r`).
A comparação passou a ser sobre o conteúdo normalizado, e o JSON publica `len_src`, `len_readback`,
`crlf_no_fonte`, `sha_src` (cru), `sha_src_lf` e `sha_readback`. Diagnóstico reprodutível:
`roblox/tool/probes/place_readback_diff.py`.

## D5 — hv_ui_delta (settle + snapshot + delta por classe + new_guis + ret_type, com control no mesmo comando)

Place `70436455086277`, uma chamada por modo, árvore do harness igual à da v1.54:

```
projeto : exit 0  delta nodes=21  gone=0  558 -> 579  5033 ms  ret=table
          classes Frame=7,ScreenGui=1,ScrollingFrame=2,TextButton=2,TextLabel=1,UICorner=3,UIListLayout=2,UIPadding=1,UIStroke=2
          new_guis Glorybound_Refined_UI|enabled=true   settle=1500 ms   wall=148.110 ms
controle: exit 0  delta nodes=0   gone=0  558 -> 558   100 ms   ret=nil   wall=148.094 ms
origem  : is_client=true  user_id=4960247074  nas DUAS  ·  same=true (len 56462 == 56462)
```

## D6 — hv_verify / hv_release

- `hv_verify` deriva as notas do disco (regra 1: `release-notes-v<version.json>.md`; regra 2: a última nota da
  linha `v1.x` — ordenar por número pegava `v3.5.55`, que é outra linha de produto; defeito medido antes de
  publicar). `hv_verify` sem `NOTES=` à mão devolve `notes=release-notes-v1.55.md`, `versao_bate_com_notas=true`.
- `hv_release` monta a seção de binários com `sha256` real do disco (5 binários) e **recusa** com
  `RELEASE_TREE_SUJA` + a lista de arquivos quando a árvore está suja; `HEAD != origin/main` →
  `RELEASE_HEAD_NAO_PUBLICADO`.
- `verify-all` roda as 21 checagens sem `NOTES=` (derivação do `version.json`).

## D7 — Aliases + batch

`hv_where` (estado para começar em **1** chamada — sessão + cadeia do DataModel + offsets vivos/refutados +
`proximo_passo`; antes eram 3 chamadas), `hv_see`, `hv_look`, `hv_poke`, `hv_run`, `hv_grab`, `hv_ps`.
`hv_batch` devolve `results[]` **e** `failed[]` + `resumo`; medido: 3 itens, falha parcial na tool proibida
(`hv_exec`) não aborta o lote, `verdict=sem_premissa`.

## D8 — hv_selftest do servidor

Positivo: declarada + descrição + schema + **handler roteável** (resolve por execução). Negativo: um caso por
tool, executado de verdade — curado para as tools que decidem, derivado do schema para as demais (uma tool nova
nasce com negativo). Medido: **61 tools, 64 casos negativos, 64 verdes, 0 tools sem caso, 0 falhas positivas**.
O gate reprova o canônico se faltar caso ou se a expectativa não for um erro nomeado.

## Canônico

`scripts/run_tests.sh` passou de 14 para **15 suítes** (nova: `roblox/tool/verify-mcp.sh` → `roblox/mcp/mcpgate.js`).
Medido nesta rodada (`bash scripts/run_tests.sh`, com build, `EXIT=0`):

```
verify-prod     224 pass  0 fail  2 skip      verify-bridge    38 pass  0 fail  0 skip
verify-wave      41 pass  0 fail  1 skip      verify-master    26 pass  0 fail  1 skip
verify-composer  30 pass  0 fail  0 skip      verify-platform  38 pass  0 fail  2 skip
verify-secure    35 pass  0 fail  0 skip      verify-native   32 pass  0 fail  2 skip
verify-dist      38 pass  0 fail  0 skip      verify-smoke    20 pass  0 fail  0 skip
verify-integ     49 pass  0 fail  0 skip      verify-dedupe   18 pass  0 fail  1 skip
verify-harden    43 pass  0 fail  0 skip      verify-mcp      49 pass  0 fail  0 skip
verify-compat    55 pass  0 fail  0 skip
------------------------------------------------------------------------------
15 suites: 736 pass / 0 fail / 9 skip      verify-all: 21 PASS / 0 FAIL / 0 SKIP
```

Os 9 SKIP são os mesmos por precondição de ambiente das rodadas anteriores (canal UM/heap, sessão de UI,
binário travado por outra execução) — nenhum por falha nova. Antes desta ordem: 14 suítes 687/0/9 e
verify-all 20/0/0.

Mesma árvore, `bash roblox/tool/verify-all.sh --no-build` (sem os 6 checks de build, que só existem no modo
com build): **15 PASS / 0 FAIL / 0 SKIP**. O pin do `bridge_target.exe` na nota é o hash do ÚLTIMO build
(`04a9a514…`); esse binário não é determinístico, então a regra é: **nota gravada depois do build → `--no-build`
compara e passa; um build novo muda o binário e o pin precisa ser regravado (`hv_release write=true`)**. No
modo com build a asserção é presença + pin documentado (o hash muda por desenho).

## Pontos fracos declarados

1. **D3 só mediu 2 dos 4 estados ao vivo** (cliente em jogo, listener morto). "Cliente no menu" e "Studio
   fechado" exigem derrubar a sessão do dono — não faço isso sem ordem; o que destrava é fechar o jogo/Studio.
   A decisão dos 5 estados é verificada na função pura, com entradas medidas.
2. **`studio.mode` vem de cache** do último `hv_place_run` (o handshake do StudioMCP custa ~6 s e estouraria o
   orçamento de 3 s do doctor). O campo é honesto sobre a fonte (`fonte: cache de hv_place_run (...)`) mas não é
   medição do instante.
3. **`hv_ui_delta` custa ~148 s** por modo (5 chamadas StudioMCP, cada uma abre um `StudioMCP.exe` com bind de
   ~6 s): 296 s para projeto + controle. É o preço da via de replicação, não do delta.
4. **`hv_verify` default roda o canônico inteiro** (o gate usa `notes_only`); rodar de dentro do canônico seria
   aninhamento.
5. **`bridge_target.exe` não é determinístico** (medido em rodadas anteriores): o pin só se compara em
   `--no-build`.
6. **`hv_offsets op=refute` de nome já REFUTED é bloqueado pelo guard** (para regravar, `op=record`).
7. O `verify-all` compara hash de nota com disco: qualquer rebuild muda `mo-rbx-host.exe`/`mo-rbx-ui.exe` e a
   nota tem de ser regravada com `hv_release write=true` — o processo é manual por desenho (1 comando).
8. **A identidade da versão mora em DOIS lugares** (`version.json` e `roblox/include/rbx_version.h`, que estava
   em `1.46` desde a v1.46). A checagem do `verify-harden` ("produto se identifica com a versao do
   version.json") pegou a divergência nesta rodada e reprovou 2 checks até eu subir as duas macros para `1.55`.
   Não unifiquei as fontes: ficou a checagem como gate (barato) em vez de mexer no build.
9. **O canonico e' sensivel a build concorrente**: na rodada #2 o `verify-dist` reprovou `selftest 89/0` porque
   EU rodei `build-host.bat` a mao enquanto a suite executava o host (o linker reescreve o `.exe` em uso).
   Sem concorrência (rodada #3) ficou verde com o mesmo binário (`96241be6`) — declarado como artefato de
   operação, nao como produto.
10. **`hv_ui_delta` nao foi executado DENTRO do canonico** (custa 296 s e exige Studio em Edit + play): o gate
    cobre só o caso negativo (`PROJECT_NAO_ENCONTRADO`) e o schema; a medicao 21/0 foi feita a mao, com os
    números publicados acima.

## Binarios (hashes medidos nesta entrega)

| arquivo | sha256 |
|---|---|
| mo-rbx-host.exe | 96241be6f56a74e02e3666db1ff267759676bcb063bb745b91fa743143aa03bf |
| mo-rbx-ui.exe | a6397efadcd731bf7588d308ce2374e6e52b0f6ce9c3891c094eb32732d4a6c0 |
| mo-client.dll | a46c86d16e1bb3537c65748c3e10e8653584f0e9fff5bdda7a4ee7119cf63bb3 |
| hv1_native.dll | f581568367e691343aab1673e5da99eaa63d43e819f3be47bae203c54235105a |
| bridge_target.exe | 04a9a51430bf6fbc3bab132d348f73b55737597c5cc8ff8ef139d320a3264662 |

medido em 2026-11-20T23:18:14.976Z · HEAD ebf9641 · tree limpa · versao 1.55
