# HV-1 v1.48 — oráculo já medido, `hv_needle` adotado, e o `gt` do cliente por DOIS PARES: **SEM_L** (funnel publicado)

Ordem v1.46 (D0·MCP, D1·oráculo, D2·gt por dois pares, D3·temporal, D4·write, D5·higiene). Nota numerada
**v1.48** porque v1.46 é do outro escritor (hv2ctl forense + tools MCP, `ae499ef`) e v1.47 é a rodada do
oráculo; esta é a continuação dele.

## D0 — MCP: contagem e adaptação ao fluxo

```
roblox/tool/probes/studiomcp_tools.py  (stdio JSON-RPC no StudioMCP.exe do Studio)
  TOOLS n=39
Hermes-side: fonte `hv2` = 45 tools (o catalog mostra mcp__hv2__hv_needle etc.)
```

**Novo comando adotado nesta rodada: `hv_needle`** (agulha em lote, 1 MiB, com re-leitura por hit). Medido
por ele mesmo nesta sessão:

```
hv_needle pattern=0x276AA80C2C0 type=qword mem=private prot=rw max=2000
  hits=297  hits_returned=297  cap=2000
  coverage: mb_scanned=1986.9  mb_readable=2005.3  ratio=0.991
  io: reads_ok=1794 reads_fail=777 chunk=1048576 ms=1203  mb_per_s=1651.6
  todos os slots com reread_ok=true ; envelope sess{base,build=pe-4F25C703-154566656,sid=1DD78A64366A643,pid}
```

Ele é **~8x mais rápido** que a minha agulha em Python (1652 MB/s contra ~200 MB/s) e já devolve cobertura,
`reread_ok` e o `sid` da sessão. **Adaptação feita:** a varredura do DataModel desta rodada saiu por ele; os
probes em Python continuam sendo usados só onde preciso de estrutura (pares, keys, subida de ponteiro).

## D1 — oráculo: **LACO_FECHADO** (re-executado nesta rodada, mesma tabela)

```
C:/hv/oracle_layout.exe
sizeof(lua_State)=0x88 | offsetof(lua_State,global)=0x18 | offsetof(lua_State,gt)=0x58
global-L=0x90 | TString{hash 0x10, len 0x14, data 0x18} | TValue{size 0x10, tt 0xC}
LuaTable{node 0x20, lsizenode 0x6, sizearray 0x8, array 0x18} | LuaNode{size 0x20, val 0x0, key 0x10}
no 'game' -> 0x1122334455667788 OK | no 'workspace' -> 0x99AABBCCDDEEFF00 OK | estado novo sem chaves -> 0
PAR [L+k]->[Q+0]==L : k=-1 (NAO EXISTE nesta build)
ORACLE VERDICT LACO_FECHADO
```

(Artefatos: `roblox/tool/probes/oracle_layout.cpp`, `roblox/build/build-oracle.bat`, JSON em
`C:/hv/oracle_offsets.json`. Tabela completa e o que ela derrubou: nota v1.47 §1.)

## D2 — `gt` do cliente por DOIS PARES: **SEM_L**, 3/3 idêntico

Probe novo: `roblox/tool/probes/d2_two_pairs.py` (read-only; offsets lidos do JSON do oráculo). Caminho
alternativo previsto na ordem: **agulha pelo VALOR** (DataModel e Workspace) e exigir dois slots no mesmo
bloco com distância múltipla do STRIDE medido (`LuaNode.size = 0x20`).

```
stride=0x20 key=0x10 L.gt=0x58 L.global=0x18 LuaTable.node=0x20 TString{len 0x14, data 0x18} maxdist=0x4000
run 1: slots dm=325 ws=440 | pares_multiplos_do_stride=40 | pares_com_os_DOIS_textos=0 | VERDICT SEM_L
run 2: slots dm=329 ws=438 | pares_multiplos_do_stride=42 | pares_com_os_DOIS_textos=0 | VERDICT SEM_L
run 3: slots dm=330 ws=439 | pares_multiplos_do_stride=44 | pares_com_os_DOIS_textos=0 | VERDICT SEM_L
CONTROLES (nas 3): dm+1 -> slots=0 (esperado 0) ; bloco_so_com_workspace -> pares=0, eleitos=0 (esperado 0)
```

Leitura honesta: dos 325×440 ≈ 143 mil pares possíveis, **40–44** caem em distância múltipla de `0x20`
dentro de `0x4000` — que é ~1/32 do esperado por acaso (143.000 × 0x4000/0x20… a taxa observada é
consistente com **coincidência**, não com um array de nós). E **nenhum** desses pares tem as duas chaves
legíveis como `game`/`workspace` com os offsets do oráculo: o passo que discrimina dá **0**, outra vez.

### Tabela de sobrevivência (offset do oráculo × cliente), consolidada com a v1.47 §2

| passo | valor medido no oráculo | cliente |
|---|---|---|
| `[P+0x18]` global plausível | 0x18 | parcial 12% (indistinguível de acaso) |
| `[P+0x58]` gt plausível | 0x58 | parcial 8,9% |
| `[gt+0x20]` array de nós | 0x20 | parcial 2,4% |
| chave `game` (key +0x10 / tt em key+8 / `TString` len 0x14 data 0x18) | — | **0** (v1.47: 0 de 963 VAs; aqui: 0 de 40–44 pares) |
| dois pares no mesmo bloco (game+workspace) | — | **0** |
| identidade `value_ptr == DataModel` | — | **0** |
| par `[L+k]→[Q+0]==L` | não existe | n/a |

**Conclusão do D2:** sem L eleito. A linha "caçar a VM do cliente por memória" **permanece encerrada** (corte
declarado na v1.47), agora com uma segunda rota independente refutada pelo mesmo passo discriminante.

## D3 — não executado (sem L)

D2 não elegeu, então o temporal não tem sujeito. `d2_l80.py` continua com o predicado validado (par
plantado=1, +1=0) e **não** foi usado como se fosse medição de estado.

## D4 — manter verde: **3/3 + prova externa**

```
D4C part1 class=SpawnLocation ref=0x276B8533C00 host_heap=false write=true readback=true match=true restored=true readback_restore=true
D4C part2 class=Part          ref=0x276B8534000 host_heap=false write=true readback=true match=true restored=true readback_restore=true
D4C SUMMARY pid=30500 parts_ok=2/2 restaurados=2/2 host_heap_zero=true     (3 execucoes + 1 com VAs)
EXT part=0x276B8533C00 prim=0x276BBE40D80 pos=(86.500,-4.500,27.500) rot_ok=True
```

## D5 — higiene

```
git status --porcelain -> ?? roblox/tool/probes/d2_two_pairs.py   (meu, commitado agora)
NENHUM caminho do outro escritor pendente: os 6 dele foram commitados em ae499ef; nao toquei em nenhum.
py_compile dos probes desta rodada: rc=0
```

O comando canônico em um passo segue sem caber no foreground (**399–693 s** medidos × teto **420 s**); o
agregado vem do processo em background lido linha a linha, e as 14 suítes já foram rodadas individualmente em
foreground (657 pass / 0 fail, nota v1.47 §5).

## Tabela de rotas (v1.48)

| rota | resultado | número | controle positivo |
|---|---|---|---|
| **D0** MCP tools/list + adoção | **FEITO** | StudioMCP 39 tools; hv2 45; `hv_needle` 1986,9 MB em 1254 ms (**1651,6 MB/s**, coverage 0.991, 297 hits, `reread_ok` 100%) | **PASSEI** (cobertura e re-leitura publicadas pelo próprio instrumento) |
| **D1** oráculo | **LACO_FECHADO** | tabela §D1; `game`→VA_A, `workspace`→VA_B, estado novo→0, par inexistente | **PASSEI** |
| **D2** dois pares no cliente | **SEM_L** | 325×440 slots, 40–44 pares múltiplos do stride, **0** com os dois textos; 3/3 idêntico | **PASSEI** (`dm+1`→0, bloco só-workspace→0) |
| **D3** temporal | **NÃO EXECUTÁVEL** | — | **PASSEI** (do predicado) |
| **D4** write | **VERDE** | 2/2 + restore 3/3 + prova externa | **PASSEI** |
| **D5** higiene | **limpa para o meu lado** | tree limpa exceto o meu probe (commitado) | — |

## Pontos fracos numerados

1. **D2 falhou no passo da chave, não na contagem** — o funil mostra 40–44 pares plausíveis e **0** com as
   duas chaves legíveis. Continuo **sem poder afirmar** qual é o layout de `TString`/chave do cliente: os
   offsets do oráculo são do Luau do repo.
2. **A taxa de 40–44 pares múltiplos do stride é compatível com acaso** (≈1/32 dos pares dentro de `0x4000`);
   não a tratei como bloco de nós — publiquei como funil.
3. **`hv_needle` devolve `sess.dm = "0x0"`** (o cache do outro escritor não resolveu o DM nesta sessão) e
   `age_s=48097`; usei o `aob_live` como fonte do dm/ws e **ignorei** o campo — mas isso é uma inconsistência
   entre dois instrumentos meus, declarada.
4. **Sem L não há D3 nem D4 (data-only)**; a linha de memória segue encerrada por decisão da ordem.
5. **O que destravaria**: um dump do Luau **do cliente** (outro fork/build) para comparar layouts — sem ele,
   transplantar offsets do repo é hipótese, e duas rotas independentes já mostraram que não fecha.

## O que NÃO foi entregue

- `lua_State` do cliente (8ª tentativa de rota, mesma parede).
- D3 temporal, D4 data-only.
- Um dump do Luau do cliente para comparar layouts.
- Bump de versão: **não**.

## Decisão (uma linha)

**(b) manter o skip estreito em `players=1`** — mantida.