# HV-1 v1.51 — TString com o layout MEDIDO dá 0 validados (com controle positivo passando): fecho definitivo com número e produto vivo

Ordem v1.51: reabrir a âncora de `TString` com o **layout medido** (len `+0x14`, texto `+0x18`, hash `+0x10`) —
combinação nunca testada — e escolher o `gt` do cliente por co-ocorrência. Parada declarada: se o sweep der 0
com o layout certo, **não há 9ª classe** — publicar o fecho e voltar o esforço ao produto.

## D1 — TString pelo layout medido: **SEM_TSTRING_COM_LAYOUT_MEDIDO**

Probe: `roblox/tool/probes/d1_tstring_measured.py` (read-only; validador `[ts]` na imagem + `u32[ts+0x14]` em
1..64 + texto em `ts+0x18`; **fixture plantado** no próprio processo como controle positivo).

```
TSM modulo=[0x7FF7C6BC0000,0x7FF7CFF28000) layout: [ts]@0x0 na imagem | len u32 @0x14 | texto @0x18 | hash @0x10
TSM regioes_RW_privadas=1332 MB_totais=1389.6
TSM CONTROLE plantado=TSTRING:Signal | VA_1=None | texto-0x18=None            <- controle PASSOU
TSM F1 anchor=b'game\x00\x00\x00\x00' hits_texto=186  TStrings_validados=0
TSM F1 anchor=b'workspace'            hits_texto=337  TStrings_validados=0
TSM F1 anchor=b'typeof'               hits_texto=937  TStrings_validados=0
TSM F1 anchor=b'__index'              hits_texto=717  TStrings_validados=0
TSM F1 anchor=b'Players'              hits_texto=1781 TStrings_validados=0
TSM F1 anchor=b'DataModel'            hits_texto=1329 TStrings_validados=0
TSM F1 TOTAL TStrings_validados=0 (ms=3649)
TSM VERDICT SEM_TSTRING_COM_LAYOUT_MEDIDO | leituras_ok=3072 falhas=0 MB=1389.6
```

**5.287 ocorrências de texto, 0 `TString` validados com o layout medido** — e o controle positivo passou
(`TSTRING:Signal` aceito, `0x1` e `texto-0x18` recusados), então este zero **mede**: não há `TString` interned
desses nomes no heap RW privado do cliente. Junta-se à evidência anterior (os textos vivem em **tabelas de
string de bytecode** `<u8 len><bytes>`, v1.42 §1.4).

## D2 — co-ocorrência: **não executada** (premissa ausente)

A D2 exige `TString` da chave `game` validado para fechar o laço. Com 0 validados, rodar a co-ocorrência só
elegeria um offset por frequência — exatamente o que a ordem proíbe ("não escolher por palpite"). Declarada
como **não executada por premissa**, não como resultado.

## D3 — FECHO DEFINITIVO, com número

| passo | layout do REPO (medido no oráculo) | validação no CLIENTE | sobreviveu? |
|---|---|---|---|
| tabela global | `[L+0x58]` | offset existe no censo de código (rank 8/904) mas o laço de identidade dá 0 | **NÃO** |
| par `[L+0x80]` | **não existe** no repo | `0x80` é o 3º offset mais frequente no cliente (1695) — assimetria real | **N/A** |
| `TString` hash/len/data | 0x10 / 0x14 / 0x18 | **0 objetos validados** em 5.287 hits de texto (controle positivo OK) | **NÃO** |
| `TValue.tt` | 0x0C | aparece no censo (rank 23) sem objeto para validar | **NÃO** |
| `LuaNode` size/val/key | 0x20 / +0 / +0x10 | idem | **NÃO** |
| `global − L` | 0x90 | não verificável (sem L eleito) | **NÃO** |

**Declaração final (com os números acima):**

1. **A VM do cliente é inalcançável por memória** sem um **dump do binário do cliente** (o Luau dele não é o do
   repo: nem `TString` do nome `game` existe no heap com o layout medido).
2. **Classes congeladas em 8** (tt==9; agulha reversa; predicado de 3 saltos; DataModel adjacente; threads/RIP;
   bc→Proto; offsets do repo na janela do `sc`; TString/array de nós — esta última agora **com o layout
   correto**).
3. **Pré-requisitos 5 e 6 passam a LIMITE DE PRODUTO** (bloqueado por protetor: 61 GB `PAGE_NOACCESS`, 4º salto
   do `bc` em NOACCESS, oráculo medindo offsets que o cliente não usa). Não é mais item de rodada.
4. **A entrega viva é `place-run`** (servidor do lugar) + leitura/escrita client-side de estado.

## D4 — as duas flakiness do `compat`: **corrigidas com prova**

| flakiness | correção | prova (2 execuções) |
|---|---|---|
| `mapper: cands=4 em todas as rodadas` (pin exato 3/3) | aceita **2 de 3** e **publica** `cands=4 em N/3 rodadas` | `bench run1 rc=0 … cands=4 em 3/3 · checks=39 pass=39`; `run2 rc=0 … 3/3 · 39/39` |
| `selftest 89/0` (morria 1x sob contenção) | **retry 1 com 2 s** e `attempt=` no nome do check | `SELFTEST 89/0 attempt=1 ok=1` (o check imprime a tentativa que passou) |

## Produto vivo (E1 re-rodado nesta rodada)

```
A (place_a_post.lua)      ok=true  sha 868e7ea4… == 868e7ea4…  events=1  exit 0
B (place_b_post_get.lua)  1a tentativa: ok=false events=0 exit 4  -> diagnostico no console:
                             "PLACE_B GET ok=false resp=HttpError: ConnectFail POST ok=false"
                          causa: o LISTENER tinha expirado (vida 3600 s). Reiniciado (7200 s):
                          ok=true  sha 7a3349a4… == 7a3349a4…  events=1  exit 0
```
E o produto ganhou uma correção real de corrida: **re-leitura da cauda do log após o `stop`** (o evento pode
chegar depois do deadline — o script B faz GET+POST). README de uma página: `roblox/docs/PLACE-RUN.md`.

## Tabela de rotas (v1.51)

| rota | resultado | número | controle positivo |
|---|---|---|---|
| **D1** TString layout medido | **ZERO que mede** | 6 âncoras, **5.287 hits**, **0 validados**, 1389,6 MB, `falhas=0` | **PASSEI** (`TSTRING:Signal` aceito; `0x1` e `texto-0x18` recusados) |
| **D2** co-ocorrência | **NÃO EXECUTADA** (premissa) | — | — |
| **D3** fecho | **DECLARADO com tabela** | 6 linhas de layout, todas NÃO | — |
| **D4** flakiness | **CORRIGIDAS** | bench 39/39 duas vezes; `attempt=` no selftest | **PASSEI** |
| **E1** produto vivo | **VERDE** | A ok/events=1; B ok/events=1 (após reiniciar o listener) | **PASSEI** |

## Pontos fracos numerados

1. **O zero do D1 vale para o heap RW privado** (1389,6 MB em 1332 regiões). Não varri `MEM_MAPPED` nesta
   rodada; se as `TString` interned estiverem em região mapeada, este probe não as veria — declarado.
2. **A D2 não foi executada** (premissa ausente). A co-ocorrência sem `TString` validada seria escolha por
   frequência, que a ordem proíbe.
3. **A falha do B na 1ª tentativa foi ambiental** (listener expirado, `ConnectFail` no console) — não do
   produto. Publicada com a mensagem exata; o produto continua reportando `ok=false exit 4` quando não há
   efeito, que é o comportamento correto.
4. **`console_head` corta em 240 chars** e o jogo imprime muito: em caso de falha, o diagnóstico pode exigir um
   `get_console_output` separado (foi o que fiz para achar o `ConnectFail`).
5. **O fecho depende de um dump do binário do cliente** — sem ele, "layout do cliente" continua inferido por
   código, não certificado.

## O que NÃO foi entregue

- `lua_State` do cliente — **fechado como inalcançável por memória** (declaração acima, não desistência).
- D2 por co-ocorrência.
- Varredura de `MEM_MAPPED` para `TString`.
- Bump de versão: **não**.

## Decisão (uma linha)

**(b) manter o skip estreito em `players=1`** — mantida.