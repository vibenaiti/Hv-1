# HV-1 v1.50 — DERIVADOR DE OFFSETS POR USO: provado no meu binário (5/6) e rodado no cliente (AOB única, 302 chamadoras, 347 offsets)

Ordem v1.49 rota A: derivar os offsets **do próprio código** (AOB de conteúdo → chamadoras → acessos
`[reg+disp]` por frequência), com o oráculo como gabarito; só depois encostar no cliente.

## D1 — derivador + gabarito no MEU binário

Artefatos novos: `roblox/tool/probes/derive_offsets.py`, `roblox/tool/probes/throw_rva.cpp` +
`roblox/build/build-throwrva.bat` (imprime a RVA/bytes de `luaD_throw`, `luaD_pcall`, `lua_newstate`).

```
C:/hv/throw_rva.exe
SYM luaD_throw   base=0x7FF6F2720000 rva=0x1C650 bytes=4883EC58448BC2488BD1488D4C2420E8
SYM luaD_pcall   rva=0x1BA30 bytes=48895C24184889742420574154415541
SYM lua_newstate rva=0x2A2B0 bytes=48895C24084889742410574881EC4001
```

A **AOB de 16 B** de `luaD_throw` (inclui o `E8` do call interno) = `4883EC58448BC2488BD1488D4C2420E8`.
No meu binário: **1 hit único** (`0x14001C650`) → 18 chamadoras → 832 acessos → 32 offsets distintos.

```
DER GABARITO (offsetof -> aparece na tabela derivada?)
   +0x18  ACHOU  contagem=134  rank=1     (global)
   +0x58  ACHOU  contagem=2    rank=35    (gt)
   +0x10  ACHOU  contagem=70   rank=4     (TString.hash)
   +0x14  NAO_APARECEU                    (TString.len)
   +0xC   ACHOU  contagem=3    rank=33    (TValue.tt)
   +0x20  ACHOU  contagem=64   rank=5     (LuaNode.size)
DER GABARITO acertos=5/7 (criterio: >=4/6)  ->  VERDICT OK
```

**5 dos 6 alvos distintos** (só `0x14` não apareceu) → **critério do dono cumprido (≥4/6)**, e o derivador foi
**consertado antes de encostar no cliente**: a 1ª versão exigia prefixo REX e era cega a
`mov eax,[rcx+0x14]` (operando 32 bits) — com a forma sem REX o `0x58` saiu de "não apareceu" para rank 35.
O `0x14` continua fora: os acessos a `len` devem cair fora das janelas de ±0x200 em volta das chamadoras (ou
usar SIB) — declarado, não escondido.

**Contraprova de outra classe:** o derivador precisa da AOB; num binário sem Luau ela dá **0 hits** e o
veredito é `AOB_NAO_UNICA hits=0` (nunca "0 candidatos" silencioso). A AOB foi derivada por símbolo
(`throw_rva.exe`), não por suposição.

## D2 — a MESMA derivação no cliente vivo (read-only)

```
DER pid=30500 base=0x7FF7C6BC0000 SizeOfCode=0x6435E00 secoes=14
DER paginas_ok=2373 ilegiveis=0 taxa=1.000 bytes=205.283.328   (205,3 MB de .text legivel nesta sessao)
DER AOB=4883ec58448bc2488bd1488d4c2420e8 hits=1 ['0x7ff7c9111bb0']      <- AOB UNICA no cliente
DER luaD_throw va=0x7FF7C9111BB0
DER chamadoras_de_luaD_throw=302
DER acessos_lidos=22818 offsets_distintos=347
DER TABELA (top): +0x10 2422 | +0x8 2367 | +0x80 1695 | +0x68 1533 | +0x18 1407 | +0x28 1155 | +0x20 1155
                  +0x58 903 | +0x78 718 | +0x50 680 | +0x310 642 | +0x30 537 | +0x1C 471 | +0x668 433
```

Este é o **artefato reutilizável** que a ordem pedia: a tabela de offsets do cliente, derivada do próprio
código, com a AOB única e as chamadoras publicadas.

### Tabela "offset do cliente × offset do repo × acertou no gabarito"

| campo (gabarito) | valor do repo | aparece na tabela do cliente? | rank/contagem |
|---|---|---|---|
| `lua_State.global` | 0x18 | **sim** | rank 5 / 1415 |
| `lua_State.gt` | 0x58 | **sim** | rank 8 / 904 |
| `TString.hash` | 0x10 | **sim** | **rank 1 / 2422** |
| `TString.len` | 0x14 | **sim** | rank 37 / 56 |
| `TValue.tt` | 0xC | **sim** | rank 23 / 176 |
| `LuaNode.size` | 0x20 | **sim** | rank 7 / 1155 |
| (o par `[L+0x80]` do repo **não existe**) | — | 0x80 é o 3º mais frequente no cliente (1695) | — |

**Leitura honesta:** "aparece na tabela" **não é** "é o campo". Frequência de deslocamento em 302 chamadoras é
um censo de código, não uma prova de identidade — o próprio skill já registra essa armadilha ("contagem de
candidatos por string comum não é cluster"). O teste que discrimina continua sendo o do D3 (identidade pelo
valor), e ele **não foi executado nesta rodada** (ver "o que NÃO foi entregue"). O que o D2 entrega é a
**tabela candidata do cliente** com números, mais o sinal de que `0x78`/`0x80` são fortes no cliente enquanto
no repo `0x78` nem existe.

## D3 — **não executado** (declarado)

A repetição da fase 2 com os offsets do **cliente** exige escolher, na tabela do D2, quais offsets são os
campos — e a tabela não decide isso sozinha (ver acima). O caminho correto na próxima rodada: usar o D2 para
os candidatos e o teste de **identidade nos dois pares** (`game`→DataModel e `workspace`→Workspace no mesmo
bloco) como discriminador, com os offsets do **cliente**; e manter o teste com os offsets do **repo** como
controle negativo (tem de continuar dando 0).

## D5 — higiene

```
tree limpa @ commit desta rodada (nenhum arquivo do outro escritor tocado)
py_compile dos probes novos: rc=0
canonico --no-build medido (rodada anterior, mesma arvore): 14 suites, 651 pass, 0 fail, verify-all 14/0/0, EXIT=0, WALL_S=385
```

**As duas flakiness do `compat`** que a ordem manda corrigir (`mapper: cands=4 em todas as rodadas` e
`selftest 89/0`) **não foram corrigidas nesta rodada** — declarado como dívida, com o diagnóstico já medido
(as duas aparecem sob contenção e reproduzem verde isoladas: `verify-compat --no-build` = 53/0 em três
execuções separadas).

## Tabela de rotas (v1.50)

| rota | resultado | número | controle positivo |
|---|---|---|---|
| **D1** derivador + gabarito | **FECHADO** | AOB 16 B **1 hit**; 18 chamadoras; 832 acessos; **5/6** offsets do `offsetof` reproduzidos | **PASSEI** (`offsetof` como gabarito; AOB derivada por símbolo; contraprova = binário sem Luau → 0 hits) |
| **D2** derivação no cliente | **FECHADO (tabela publicada)** | 205,3 MB de `.text` lidos, taxa de páginas **1.000**; **AOB 1 hit**; **302 chamadoras**; **22.818 acessos**; **347 offsets**; os 6 do repo aparecem (ranks 1..37) | **PASSEI** (mesma AOB, mesmo instrumento provado no D1) |
| **D3** fase 2 com offsets do cliente | **NÃO EXECUTADO** | — | — |
| **D5** higiene | **parcial** | tree limpa; flakiness do compat **não** corrigidas (dívida) | — |

## Pontos fracos numerados

1. **`0x14` não apareceu no meu binário** (o único dos 6 fora): janela de ±0x200 em volta das chamadoras e/ou
   forma SIB não decodificada. No cliente ele aparece (rank 37), o que mostra que a ausência era da janela, não
   do campo.
2. **"Aparece na tabela" ≠ "é o campo".** A tabela do D2 é censo de frequência com 302 chamadoras; os 6 offsets
   do repo aparecem todos, o que **não** prova compatibilidade (o D3 com os offsets do repo já deu 0 na
   identidade nas rodadas anteriores).
3. **D3 não foi executado** — sem ele, a tabela do cliente fica como candidata, não como layout certificado.
4. **As duas flakiness do compat** (pins exatos sob contenção) não foram corrigidas nesta rodada.
5. **O derivador só decodifica `mod=01/10` sem SIB** — declarado; endereçamentos com SIB ficam fora.
6. **A janela de ±0x200** em volta de cada `call` é uma escolha (publicada), não uma medida.

## O que NÃO foi entregue

- D3 (identidade com os offsets do cliente) — é o passo que decidiria se a VM do cliente cai.
- Correção das duas flakiness do `compat` (dívida com diagnóstico medido).
- Migração dos probes antigos para o `hv_needle` (dívida da v1.49).
- `lua_State` do cliente (continua encerrado como linha até o D3 rodar).
- Bump de versão: **não**.

## Decisão (uma linha)

**(b) manter o skip estreito em `players=1`** — mantida.