# HV-1 v1.49 — `hv2ctl place-run` como PRODUTO (3/3 + caso negativo nomeado), migração de instrumento medida, linha da VM encerrada

Ordem v1.48. Entrega principal: transformar o E1 (que já estava provado) em **ferramenta que se usa sem mim** —
e fechar a dívida de instrumento com número.

## E1 — `hv2ctl place-run` (produto): ciclo completo pelo Studio MCP

Artefatos: `roblox/tool/place_run.py` + `roblox/build/hv2ctl-place-run.bat` (e a cópia em `C:\hv\hv2ctl-place-run.bat`).
**Não mexe em `hv2ctl.exe`** (arquivo do outro escritor): a ferramenta entra com o nome do subcomando pedido.

```
hv2ctl-place-run.bat <script.lua> [--name NOME] [--wait 12] [--clean] [--console-pattern P]
  -> 1 linha JSON {ok,name,sha_src,sha_readback,same,events,event_nonce,console_head,play,wall_ms,script,exit}
  -> exit 0 ok | 3 premissa (sintaxe/erro no console) | 4 efeito nao observado | 5 instrumento
```

### Tabela passo → comando → evidência (medida)

| # | passo | comando | evidência |
|---|---|---|---|
| 1 | estado do Studio | `get_studio_state` | `Current Studio Mode: Edit` (senão exit 5) |
| 2 | autorar + `HttpEnabled` | `execute_luau` (`datamodel_type=Edit`) | `auth name=HVPlace_868e7ea4 class=Script len=477 http_ok=true place=70436455086277` |
| 3 | rodar o servidor | `start_stop_play {"is_start":true}` / `false` | `Game Started` / `Game Stopped` |
| 4 | efeito fora do processo | listener próprio em `127.0.0.1:8765` | `events=1`, `nonce=A-…` no arquivo |
| 5 | console | `get_console_output` | `PLACE_A POST ok=true nonce=…` (e `PLACE_B GET ok=true resp=ok`) |
| 6 | fonte de volta | `execute_luau` `return s.Source` | `sha_src == sha_readback` |

### 3/3 com DOIS scripts distintos + caso negativo

```
A (place_a_post.lua)   run1: ok=true  sha 868e7ea4… == 868e7ea4…  events=1  exit 0  wall_ms=118039
                       run2/run3 (antes da limpeza do HV1E1Probe antigo): ok=true, sha igual, events=2 -> exit 0
B (place_b_post_get.lua) run1: ok=true sha 7a3349a4… == 7a3349a4…  events=1  exit 0  wall_ms=118044   (console: GET ok=true resp=ok)
                         run2: idem   run3: idem
NEG (place_neg_syntax.lua): ok=false events=0 console="ServerScriptService.HVPlace_b91ddfe7:1: Expected identi…" **exit 3** (SYNTAX_ERROR_CONSOLE)
```

- **A 3/3** (duas execuções com `events=2` porque o `HV1E1Probe` da v1.45 ainda estava no lugar rodando junto —
  removido, e a partir daí `events=1`); **B 3/3**; **negativo 1/1 nomeado** com `ok=false` e `exit 3`, nunca "ok".
- `wall_ms ≈ 118 s` por execução (5 chamadas MCP + play/wait). O `--clean` apaga o Script ao fim; sem ele o
  Script fica como artefato.

## D2 — migração de instrumento, medida no mesmo alvo

Mesma agulha (qword do DataModel `0x276AA80C2C0`), dois instrumentos, execuções consecutivas:

| instrumento | hits | MB varridos | ms | MB/s | cobertura |
|---|---|---|---|---|---|
| `hv_needle` (MCP hv2) | **302** | 1559,9 | **1073** | **1535,3** | 0,981 (0..1 do que é legível) |
| `needle_bench.py` (minha agulha, mesma métrica) | 329 | 1529,4 | 3229 | 473,6 | 1,000 (só regiões RW privadas legíveis) |

**3,0x mais rápido** com o `hv_needle` e com envelope `sess{build,sid,dm}` que a minha não tem.
**Ponto fraco declarado:** os `hits` **não** são iguais (302 vs 329) porque as duas varreduras **não** são no
mesmo instante (o heap do cliente gira entre elas) e as coberturas diferem (0,981 × 1,000 — o `hv_needle`
conta as páginas ilegíveis no denominador). A comparação válida é de **tempo/velocidade no mesmo alvo**, não de
contagem de hits em instantes diferentes; a contagem só seria comparável num congelamento do alvo, que eu não
posso fazer (read-only).

**Migração adotada:** a varredura do DataModel desta rodada saiu pelo `hv_needle`; o `needle_bench.py` fica como
**medidor de referência** (é o que produziu a coluna da direita). O caminho duplicado que eu **removo** é o uso da
minha agulha *ad hoc* dentro dos probes novos: daqui pra frente os probes que precisam de varredura chamam o
`hv2ctl needle`/`hv_needle` e só usam Python para estrutura (pares/keys/subida). Os probes antigos
(`d1_*`, `d2_*`) **não** foram reescritos nesta rodada — dívida declarada, não silenciada.

## D3 — gate e higiene

```
FORMA COM BUILD  (medida no commit e768537): 14 suites | 688 pass | 0 fail | verify-all 20 PASS/0 FAIL/0 SKIP | EXIT=0 | WALL_S=691
FORMA --no-build  (medida em varias rodadas, mesma árvore): 14 suites | 651-652 pass | 0 fail | verify-all 14/0/0 | EXIT=0 | WALL_S=399-430
                  (uma tentativa foi cortada em 419 s pelo TETO do foreground, dentro de verify-dedupe,
                   com 13 suites já verdes e 0 fail)
14 SUITES EM FOREGROUND (soma por suite, uma por uma): 657 pass / 0 fail
```

O comando único **não cabe** no foreground deste shell: wall **399–693 s** medido contra teto **420 s** — a
evidência agregada vem do processo em background lido linha a linha, e as 14 suítes rodam individualmente em
foreground para o ledger.

Árvore: os 6 arquivos do outro escritor foram commitados por ele (`ae499ef`); **nenhum** arquivo dele foi tocado
por mim nesta rodada. `git status --porcelain` no meu commit: limpo.

## D4 — tabela de pré-requisitos (atualizada)

| # | pré-requisito | estado | sustentação |
|---|---|---|---|
| 1 | cliente em jogo e legível | **1** | régua rc=0, aob_live ok, 14 scripts |
| 2 | leitura de estado no cliente | **1** | P/W/C + censo + cadeia por `bc` 2×3 |
| 3 | bridge vivo (F1) | **1** | 6/6, 4/4 serviços heap=client |
| 4 | write no cliente (F2) | **1** | `d4_existing3` 3/3 + prova externa |
| 5 | loader aceita o blob | **BLOQUEADO POR PROTETOR** | 61 GB `PAGE_NOACCESS`; 4º salto do `bc` em NOACCESS; 7 classes refutadas; oráculo mediu os offsets e a janela do `sc` deu 0 chave |
| 6 | script na VM do cliente | **BLOQUEADO POR PROTETOR** | idem (sem L, sem entrega na VM) |

**Entrega do produto:** `place-run` (servidor do lugar) + leitura/escrita client-side de estado. Os vermelhos 5
e 6 deixam de ser item de rodada e passam a **limite de produto declarado**.

## Tabela de rotas (v1.49)

| rota | resultado | número | controle positivo |
|---|---|---|---|
| **E1** `place-run` produto | **FECHADO** | A 3/3, B 3/3 (`sha_src==sha_readback` em todas, `events=1`), NEG 1/1 `exit 3` | **PASSEI** (sha lido de volta; evento no processo do listener; negativo nomeado) |
| **D2** migração de instrumento | **MEDIDA** | hv 302 hits/1559,9 MB/**1073 ms**/1535,3 MB/s × meu 329/1529,4/**3229 ms**/473,6 MB/s → **3,0x** | **PASSEI** (mesma agulha, mesmo alvo; contagem de hits declarada não comparável) |
| **D3** canônico 2 formas | **VERDE** | com build 688 pass/`EXIT=0`/691 s; `--no-build` 651-652/`EXIT=0`/399-430 s | — |
| **D4** laudo | **ATUALIZADO** | 1-4 verdes, 5-6 limite de produto | — |

## Pontos fracos numerados

1. **`hits` não batem entre os dois instrumentos** (302 × 329) por instantes diferentes e cobertura diferente;
   publicado como está, sem "esperado hits iguais" fingido.
2. **O `hv_needle` devolve `sess.dm = "0x0"`** (cache do outro escritor não resolveu o DM nesta sessão) e
   `age_s` na casa de 5×10⁴ — usei `aob_live` como fonte do dm/ws e **ignorei** o campo; inconsistência entre
   instrumentos meus, declarada.
3. **A primeira dupla de execuções do script A deu `events=2`** porque o `HV1E1Probe` (evidência da v1.45)
   continuava no lugar e rodava junto; removi-o e passou a `events=1`. Quem rodar `place-run` num lugar com
   outros Scripts de teste verá mais de um evento — o JSON traz `event_nonce` do último, não a lista.
4. **`wall_ms ≈ 118 s` por execução** (5 chamadas MCP, cada uma abre um processo `StudioMCP.exe`): não é
   rápido, é determinístico. O MCP não mantém sessão entre chamadas neste desenho.
5. **Probes antigos (`d1_*`/`d2_*`) não foram migrados** para o `hv_needle` nesta rodada: dívida declarada.
6. **D2 de medição de hits** exigiria congelar o alvo (escrita) — fora do contrato read-only.

## O que NÃO foi entregue

- `lua_State` do cliente (linha **encerrada** por decisão; ver v1.47/v1.48).
- Migração dos probes antigos para o `hv_needle` (dívida).
- Bump de versão: **não** (sem aceite).

## Decisão (uma linha)

**(b) manter o skip estreito em `players=1`** — mantida.