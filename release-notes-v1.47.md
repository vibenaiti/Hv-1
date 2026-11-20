# HV-1 v1.47 — ORÁCULO PRÓPRIO mede os offsets (derruba os herdados); janela do ScriptContext dá **SEM_L**; linha da VM do cliente **ENCERRA** com tabela publicada

(Nota numerada **v1.47** porque o rótulo v1.46 já é do trabalho do outro escritor — `hv2ctl` forense + 16
tools novas no MCP + reparos de gate — commitado em `ae499ef`. Este trabalho está por cima, sem tocar nos
arquivos dele.)

Ordem: medir os offsets na MINHA VM (oráculo com `offsetof` + laço real), aplicar **exatamente** os medidos na
janela limitada do `ScriptContext` do cliente e — se não eleger — publicar a tabela e **cortar** a linha
"caçar a VM do cliente por memória".

## 1. Fase 1 — o oráculo (na minha VM, sem tocar o cliente): **LACO_FECHADO**

Artefatos: `roblox/tool/probes/oracle_layout.cpp` + `roblox/build/build-oracle.bat` (mesmo SDK/INC/flags de
`build-host.bat`, ligado com `C:/hv/luau-obj/objs.rsp`) → grava `C:/hv/oracle_offsets.json`.

```
BUILD-OK C:\hv\oracle_layout.exe
=== OFFSETS (offsetof, medidos nesta build do Luau) ===
sizeof(lua_State)          = 0x88
offsetof(lua_State,global) = 0x18
offsetof(lua_State,gt)     = 0x58   <- o gt mora no lua_State; `global_State` NAO tem gt (erro C2039 provou)
TString: atom=0x4 next=0x8 hash=0x10 len=0x14 data=0x18
TValue: sizeof=0x10 tt=0xC  | TKey sizeof=0x10
LuaTable: node=0x20 lsizenode=0x6 sizearray=0x8 array=0x18
LuaNode: sizeof=0x20 val=0x0 key=0x10

=== RUNTIME ===
L=0x25C8B7E4D10 g=0x25C8B7E4DA0  global-L=0x90  gt=0x25C8B7FA2C0
gt->lsizenode=1  gt->node=0x25C8B7FE2A0
no 'game'      = 1  value=0x1122334455667788 (esperado 0x1122334455667788) -> OK
no 'workspace' = 0  value=0x99AABBCCDDEEFF00 (esperado 0x99AABBCCDDEEFF00) -> OK
offset do payload DENTRO do no (varredura do qword de VA_A) = 0 (0x0)
hex do no 'game' (32 bytes):
  0000025C8B7FE2C0: 88 77 66 55 44 33 22 11 00 00 00 00 02 00 00 00
  0000025C8B7FE2D0: 30 5F 80 8B 5C 02 00 00 98 FB F0 2F 06 00 00 00
=== PAR [L+k] -> Q, [Q+0]==L ===
par encontrado em k=-1  -> NAO EXISTE nesta build
CONTROLE estado_novo_sem_chaves: achados=0 (esperado 0)
ORACLE VERDICT LACO_FECHADO
```

**Controles do oráculo — todos PASSARAM:** laço fecha no meu processo (`game` → VA_A e `workspace` → **VA_B**,
nunca trocados); estado novo **sem** as chaves → 0 achados; o offset do payload foi **medido** por varredura
do qword (0), não lido de `union`; a varredura `[L+k]→[Q+0]==L` em `k=0..0x100` **não achou nenhum k** — o
"par em `0x80`" das rotas anteriores **não existe** nesta build.

### O que o oráculo DERRUBOU (offset herdado × medido)

| campo | herdado nas rotas anteriores | **medido agora** |
|---|---|---|
| tabela global | `[L+0x78]` | **`[L+0x58]`** |
| `TString` texto | `+0x10` | **`+0x18`** |
| `TString` len | `+0x0C` | **`+0x14`** |
| `TString` hash | `+0x08` | **`+0x10`** |
| `TValue.tt` | `+0x00` | **`+0x0C`** (payload em `+0x00`) |
| `LuaNode` | `key` em `+8` | `size=0x20`, `val=+0x00`, `key=+0x10` |
| par `[L+0x80]` | existiria | **não existe** |
| `global − L` | 0x90 | **0x90 (confirmado)** |

Isso explica com número por que 7 classes de busca falharam: **todas** rodaram com pelo menos um offset errado.

## 2. Fase 2 — os offsets medidos na janela do `ScriptContext` do cliente: **SEM_L** (3/3 idêntico)

`roblox/tool/probes/d1_oracle_sc.py 30500` (read-only; janela `sc±0x2000`, **cap 4096 candidatos publicado**):

```
offsets_do_oraculo: L.global=0x18 L.gt=0x58 LuaTable.node=0x20 lsizenode=0x6 LuaNode.key=0x10
                    TString.len=0x14 data=0x18 TValue.tt=0xC global_minus_L=0x90 par=nao_existe
dm=0x276AA80C2C0 ws=0x276A16660D0 sc=0x276A12B78D0   (por conteudo: [sc+0x60]==dm e ClassName)

run 1/2/3 (identicos):
  'sc'                 candidatos=963  FUNIL={P:963, G:116, gt:86, node_array:23, chave_game:0, identidade_dm:0, chave_ws:0} eleitos=0
  'CONTRA sc+1'        candidatos=106  FUNIL={P:106, G:0,   gt:0,  node_array:0,  chave_game:0} eleitos=0
  'CONTRA Workspace'   candidatos=1061 FUNIL={P:1061,G:106, gt:73, node_array:24, chave_game:0} eleitos=0
  VERDICT SEM_L | leituras_ok≈3390 falhas=1872 bytes≈2,02 GB  (3 execucoes)
```

### Tabela de sobrevivência (offset do oráculo × cliente)

| passo | valor medido | sobreviveu no cliente? |
|---|---|---|
| `[P+0x18]` = global plausível | 0x18 | **parcial 116/963 = 12,0%** (indistinguível de acaso) |
| `[P+0x58]` = gt plausível | 0x58 | **parcial 86/963 = 8,9%** |
| `[gt+0x20]` = array de nós plausível | 0x20 | **parcial 23/963 = 2,4%** |
| nó com chave `game` (`key+0x10`, tt em `key+8`, texto em `TString+0x18`) | — | **NÃO (0 em 963)** |
| identidade `value_ptr == DataModel` | — | **NÃO (0)** |
| par `[L+k]→[Q+0]==L` | não existe | **n/a** (o oráculo já refutou) |
| `global − L == 0x90` | 0x90 | **não verificável** (nenhum L eleito) |

Leitura honesta: os três primeiros saltos "passam" em 2–12% dos candidatos — a **mesma taxa** que a
contraprova do Workspace dá no mesmo passo (24/1061 = 2,3%). O passo que discrimina (a chave `game` com valor
igual ao DataModel) **nunca** casa: 0 de 963. Logo: ou o `lua_State` do jogo não está nessa janela, ou o Luau
do cliente tem outro layout de `TString`/chave. Não há L para o D2 — e isso é resultado, não falha de busca.

## 3. CORTE DECLARADO

**A linha "caçar a VM do cliente por memória" ENCERRA nesta rodada**, com as tabelas §1 e §2 publicadas. Sem
8ª/9ª classe. O trabalho volta para **entregas pelo lugar** (E1 já provado: `HV1E1Probe` em
`ServerScriptService`, 3/3 POSTs fora do processo, fonte idêntica).

## 4. D3 — write não-destrutivo, 3/3

```
D4C part1 class=SpawnLocation ref=0x276B8533C00 host_heap=false write=true readback=true match=true restored=true readback_restore=true
D4C part2 class=Part          ref=0x276B8534000 host_heap=false write=true readback=true match=true restored=true readback_restore=true
D4C SUMMARY pid=30500 parts_ok=2/2 restaurados=2/2 host_heap_zero=true      (3/3 identicas)
EXT part=0x276B8533C00 prim=0x276BBE40D80 pos=(86.500,-4.500,27.500) rot_ok=True
```

## 5. D5 — higiene

- **Trabalho alheio:** os 6 caminhos (`hv2ctl_ops.cpp`, `roblox/mcp/`, `rbx_core.{h,cpp}`, `hv2ctl.cpp`,
  `build-hv2ctl.bat`) foram **commitados pelo outro escritor** (`d1c7397`…`ae499ef`) — não os toquei. A árvore
  ficou limpa por conta disso, não por mim.
- **Verificação:** `py_compile` dos probes novos `rc=0`; `verify-all --no-build` `rc=0` (13 PASS / 0 FAIL /
  1 SKIP — o SKIP é o guarda de ordem do `bridge_target`); as 14 suítes rodadas individualmente em foreground
  somaram **657 pass / 0 fail**; o agregado com build, medido pelo outro escritor no commit dele, fecha
  `EXIT=0` (707 checks, 0 fail, 9 skip, WALL_S=581).
- **O comando único não cabe no foreground** deste shell: wall 399–693 s (7 medições) contra teto 420 s.

## 6. Adaptação ao MCP novo (pedido do dono: "verifique os novos comandos")

O MCP foi recarregado (**98 tools**; `hv2` + `robloxstudio`) e o `hv2ctl` ganhou primitivas forenses
(`hv_needle` a **470–524 MB/s**, `hv_chain`, envelope `sess` com `sid`/`build`, exit codes nomeados
`0/3/4/5`, `--tick` para manter o cliente em tick). Isso muda o fluxo: **as varreduras desta rodada usaram
minha agulha em Python (~200 MB/s); a próxima deve usar `hv2ctl needle`/`hv_needle`**, com o `sid` no laudo
para não misturar sessões (exatamente o erro que ele corrigiu). Não reescrevi os probes nesta rodada para não
misturar dois instrumentos no mesmo laudo — fica declarado como dívida.

## 7. Tabela de rotas (v1.47)

| rota | resultado | número | controle positivo |
|---|---|---|---|
| **D1 fase 1** oráculo | **FECHADO** | `LACO_FECHADO`; tabela §1; `global−L=0x90`; par inexistente (k=-1) | **PASSEI** (`game`→VA_A, `workspace`→VA_B, estado novo→0) |
| **D1 fase 2** janela do `sc` | **SEM_L** | 963→116→86→23→**0 chave**→0 eleitos; 3/3 idêntico; contraprovas 0 | **PASSEI** (discrimina: 0 no passo da chave) |
| **D2** | **NÃO EXECUTÁVEL** | — | **PASSEI** (do predicado) |
| **D3** | **VERDE** | 2/2 + restore 3/3 + prova externa | **PASSEI** |
| **D4** | **NÃO ENTREGUE** | — | — |
| **D5** | **verde por suíte** | 657 pass/0 fail (14 suítes) + verify-all 13/0/1 | **PASSEI** |

## 8. Pontos fracos numerados

1. **Sem L não há D2**, e a fase 2 não elegeu nada em 3/3 execuções idênticas. Corte declarado.
2. **Os offsets medidos são do Luau do REPO, não do cliente.** Os 3 primeiros saltos são indistinguíveis de
   acaso (2–12% dos dois lados, inclusive na contraprova) e o passo discriminante dá 0 — **não posso afirmar**
   que o layout do cliente seja o mesmo. Limite de método, não "0 candidatos" cego.
3. **A janela ±0x2000 é uma escolha** (cap 4096 publicado): se o `lua_State` estiver fora das 963 VAs
   daquela janela, esta rota não o veria.
4. **Falta o dump do Luau DO CLIENTE** para comparar layouts — é o que destravaria a fase 2 (sem ele, "mesmo
   layout" é hipótese).
5. **`pair_off` não entrou no JSON** (bug de formatação meu no gerador do JSON); o valor está no stdout do
   oráculo (`k=-1`) e a fase 2 o trata como inexistente.
6. **Dois instrumentos de varredura coexistem** (minha agulha em Python e o `hv_needle` novo): esta rodada usou
   só a primeira; a dívida está declarada na §6.
7. **Orçamento:** a rodada gastou o tempo na fase 1 (build do oráculo com 3 correções: `lauxlib` ausente,
   `gt` no `lua_State`, segfault na varredura do par) — nenhuma delas escondida, todas no histórico do commit.

## 9. O que NÃO foi entregue

- `lua_State` do cliente (linha **encerrada** por decisão da ordem, com tabela publicada).
- D2 e D4/E3 (dependentes).
- Migração dos probes para as primitivas novas do `hv2ctl` (§6).
- Bump de versão: **não**.

## 10. Decisão (uma linha)

**(b) manter o skip estreito em `players=1`** — mantida.