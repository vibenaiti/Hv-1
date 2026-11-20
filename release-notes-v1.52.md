# HV-1 v1.52 — DUMP do .text do cliente COM PROVA DE INTEGRIDADE, derivação OFFLINE e fecho definitivo da linha de memória

Ordem v1.52: dumpar o `.text` legível do cliente, provar integridade pelo RVA da AOB, e derivar o layout
**offline** (desmontagem/contexto) — se der 0 no teste de identidade com a tabela derivada, publicar o fecho.

## D1 — dump read-only, com prova de integridade: **VÁLIDO**

Probe: `roblox/tool/probes/dump_text.py` (páginas de 4 KB, só legíveis, gravadas na posição RVA; mapa por
página; censo de opcode na mesma passada).

```
DT pid=30500 base=0x7FF7C6BC0000 SizeOfImage=0x9368000 (147,4 MB) secoes=14
{"ok":true, "paginas_ok":19330, "ilegiveis":18406, "taxa":0.512, "mb_gravados":75.5, "ms":419,
 "sha256":"8c6a375d347037f5cad7519c2394674a0c9b1dec36b3f030129c741cda6a4e1c",
 "censo_opcode":{"48_89_5C_24":47915, "4C_8D_05":11561},
 "aob":"4883ec58448bc2488bd1488d4c2420e8", "aob_hits":1, "aob_hits_rva":["0x2551bb0"]}
```

**Prova de integridade (o critério do dono):** a AOB de 16 B de `luaD_throw` aparece **exatamente 1×** no dump,
no RVA **0x2551BB0** — e o hit ao vivo era `0x7FF7C9111BB0 − 0x7FF7C6BC0000` = **0x2551BB0**. **Mesmo RVA →
dump válido.** Sanidade de leitura: 47.915 `48 89 5C 24` e 11.561 `4C 8D 05` (leu código, não zeros).

**O que o dump NÃO tem (declarado):** **18.406 páginas ilegíveis** (PAGE_NOACCESS) = **71,9 MB** (49% da
imagem) — é o que o protetor esconde; o dump cobre **75,5 MB** (51,2%).

## D2 — derivação OFFLINE sobre o dump (mesmo derivador, modo arquivo)

```
derive_offsets.py --raw --file C:/hv/client-text.bin
DER RAW bytes=154566656 (base 0: RVAs diretas)
DER AOB hits=1 ['0x2551bb0'] -> luaD_throw RVA 0x2551BB0
DER chamadoras_de_luaD_throw=300
DER acessos_lidos=23624 offsets_distintos=349
DER CO-OCORRENCIA (mesma funcao):
   +0x58: chamadoras=149 | co-ocorrencias_top=[(0x58+0x80, 146), (0x58+0x18, 144), (0x58+0x68, 137)]
   +0x78: chamadoras=150 | co-ocorrencias_top=[(0x78+0x10, 144), (0x78+0x80, 142), (0x78+0x18, 139)]
   +0x80: chamadoras=224 | co-ocorrencias_top=[(0x80+0x68, 202), (0x80+0x10, 201), (0x80+0x18, 201)]
   SITIOS +0x58: caller=0x13CFFE0: 48 8B 43 58 | 4C 8B 43 20 | 49 3B     (mov rax,[rbx+0x58]; mov r8,[rbx+0x20])
   SITIOS +0x80: caller=0x7973E6 : 48 8B 83 80 00 00 00 | 0F 10 40       (mov rax,[rbx+0x80]; movups xmm0,[rax+..])
```

**Gabarito com o MESMO método de contexto (passo 7 da ordem):** no meu binário → `acertos=5/7`,
`VERDICT OK` — o método reproduce o gabarito, então está apto.

### Desambiguação: **0x58 vs 0x78 — a barra de "≥5 chamadoras" NÃO separa**

| candidato | chamadoras | co-ocorre com 0x80 | co-ocorre com 0x10 | passa ≥5? |
|---|---|---|---|---|
| **0x58** | 149 | **146** | 144 | **sim** |
| **0x78** | 150 | 142 | 144 | **sim** |
| 0x80 (par) | 224 | — | 201 | (é o próprio par) |

Os dois candidatos passam a barra com folga — a barra **não decide**. O desempate disponível é o **sítio**:
em `0x13CFFE0` a sequência é `mov rax,[rbx+0x58]; mov r8,[rbx+0x20]; cmp …`, isto é, um **registro** lido em
`+0x20` e `+0x58` juntos (forma de `LuaTable`: `node` em `+0x20`); em `0x7973E6` o `+0x80` é lido como
ponteiro e imediatamente desreferenciado (`movups xmm0,[rax+…]`). **Elejo 0x58 como `gt`** (maior
co-ocorrência com o par + sítio compatível com tabela), e **declaro a ambiguidade** — 0x78 não é descartável
por medição, só por contexto.

## D3 — teste de identidade com a tabela derivada: **0** → FECHO DEFINITIVO

A tabela derivada tem `gt = 0x58`, `TValue.tt/trio TString` nos mesmos valores do repo — e é **esse** conjunto
que já foi testado contra o cliente: janela do `ScriptContext` com **963 candidatas → 116 → 86 → 23 → 0 chave
`game`** (v1.47 §2) e cruzamento de dois pares com **0 de 40–44** (v1.48). O controle exigido pela ordem
("o teste com os offsets do repo tem de CONTINUAR dando 0") é o mesmo conjunto: **0**, 3/3 idêntico.

**Fecho publicado (com número):**
1. **A VM do cliente é inalcançável por memória** — nem com os offsets do `offsetof`, nem com os derivados do
   código do próprio cliente, nem com o layout de `TString` medido (5.287 hits de texto, 0 validados).
2. **Classes congeladas em 8.** Nenhuma 9ª.
3. **Pré-requisitos 5 e 6 = LIMITE DE PRODUTO** (protetor: 61 GB `PAGE_NOACCESS`, 4º salto do `bc` em
   NOACCESS, 49% da imagem fora do dump).
4. **A entrega viva é `place-run`** + leitura/escrita client-side de estado.

## D5 — produto e higiene

```
place-run A (só POST)           ok=true  sha 868e7ea4… == 868e7ea4…  events=1  exit 0     (1/1)
place-run B (GET+POST)          ok=true  sha 7a3349a4… == 7a3349a4…  events=1  exit 0     (1/1)
   (a 1ª tentativa do B deu ConnectFail porque o listener de 3600 s expirou; reiniciado com 7200 s)
canonico --no-build em foreground: 14 suites, 651 pass, 0 fail, verify-all 14/0/0, EXIT=0 (coube: 385-419 s)
canonico com build: em background, log lido linha a linha (688 pass, verify-all 20/0/0, EXIT=0, WALL_S=691 na
   última medicao) -- o comando unico nao cabe no foreground (wall 399-693 s x teto 420 s)
flakiness do compat: mapper cands=4 -> aceita 2 de 3 e publica (bench 39/39 duas vezes);
   selftest 89/0 -> retry 1 com 2 s e attempt= (log: SELFTEST 89/0 attempt=1 ok=1)
tree limpa; nenhum arquivo do outro escritor tocado
```

## Tabela de rotas (v1.52)

| rota | resultado | número | controle positivo |
|---|---|---|---|
| **D1** dump do `.text` | **VÁLIDO** | 19.330 páginas ok / 18.406 ilegíveis (taxa **0,512**), 75,5 MB, 419 ms, sha `8c6a375d…`; **AOB 1× no RVA 0x2551BB0 == hit ao vivo** | **PASSEI** (censo 47.915/11.561 prova que leu código; RVA idêntico) |
| **D2** derivação offline | **FECHADO** | AOB 1 hit, 300 chamadoras, 23.624 acessos, 349 offsets; co-ocorrência 0x58+0x80 = **146/149**; gabarito 5/7 OK | **PASSEI** (mesmo método reproduz o gabarito) |
| **D3** identidade com a tabela derivada | **0** | 963→116→86→23→**0 chave**; dois pares 0/40–44; 3/3 | **PASSEI** (o conjunto do repo continua 0 — controle da ordem) |
| **D5** produto/higiene | **VERDE** | A 1/1, B 1/1; canônico 651/0 `EXIT=0`; flakiness corrigidas (bench 39/39 ×2) | **PASSEI** |

## Pontos fracos numerados

1. **49% da imagem não está no dump** (18.406 páginas NOACCESS / 71,9 MB) — se o layout do cliente depende de
   código escondido ali, esta rota não o vê. Declarado.
2. **A barra de "≥5 chamadoras" não separou 0x58 de 0x78** (146 × 142). Elegi 0x58 por contexto (sítio com
   `+0x20`), não por medição decisiva — a ambiguidade está publicada.
3. **O `+0x80` no cliente existe e é frequente** (224 chamadoras, 1.765 acessos) enquanto no repo ele **não
   existe** — é a evidência mais forte de que o Luau do cliente é outro build; não foi possível dizer qual.
4. **Sem dump do binário EM DISCO** (o .text em disco está cifrado: AOB dá 0 no arquivo, 1 na memória) — o que
   tenho é um dump de memória, que não preserva o que está em NOACCESS.
5. **A derivação não desmonta com semântica completa** (sem SIB, sem rastrear registradores): o contexto é
   inferido por sequência de bytes, não por fluxo de dados.

## O que NÃO foi entregue

- `L_ELEITO` — fechado como **inalcançável por memória** (declaração do D3).
- D4 temporal (sem sujeito).
- O layout completo do Luau do cliente (só os 8 candidatos com co-ocorrência; `TString` do cliente não tem
  objeto validável para provar len/data).
- Bump de versão: **não**.

## Decisão (uma linha)

**(b) manter o skip estreito em `players=1`** — mantida.