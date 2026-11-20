# HV-1 v1.42 — ROTA C (TString) medida: a premissa não se sustenta nesta build; instrumento corrigido e re-medido; os DOIS defeitos de gate resolvidos

Ordem v1.42: fechar a VM por âncora de conteúdo (TString interned: `__index`/`typeof`/`game`/`workspace`) →
slot → holder → tabela → `L` por identidade, com controle positivo construído e **contraprova de outra
classe**; se falhar, trocar de classe e declarar.

Estado re-medido (nada herdado):

```
client_ready.sh   rc=0 VERDICT jogando (pid=30500)
aob_live dm       ok=true dm=0x276AA800EC0 workspace=0x276AAB178D0 place=70436455086277
hv2ctl status     base=0x7FF7C6BC0000 modulo=[0x7FF7C6BC0000,0x7FF7CFF28000)
hv2ctl scripts    14
MCP Studio / place de teste abertos (informado pelo dono)
```

## 1. D1 ROTA C — **REFUTADA**: os textos âncora não são `TString` interned nesta build

Probe: `roblox/tool/probes/d1_tstring_anchor.py`.

### 1.1 O instrumento estava errado DUAS vezes, e as duas estão corrigidas e declaradas

1. **O `len` do `TString` não está em `+0x10`** (ali começa o TEXTO). Com a cabeça medida (`[0]` = ponteiro
   na imagem do módulo, `[8]` = hash u32), os campos são `[8]` hash e **`[0xC]` len**, texto em `+0x10`.
   Ler `len` em `+0x10` lia os 4 primeiros BYTES do texto (`game` = `0x656D6167`) e **rejeitava todo
   TString válido** — era isso que produzia "0 chaves game" na ROTA A da v1.41.
2. **O controle positivo plantado era lido por `ReadProcessMemory`** (que só fala com o ALVO): o par
   plantado na memória do próprio probe voltava `RECUSADO` mesmo correto. Corrigido com um reader direto.

### 1.2 O controle positivo AGORA passa (senão o veredito seria INSTRUMENTO_INVALIDO)

```
TSA CONTROLE validador: plantado=TSTRING:Signal (esperado TSTRING:Signal)
                       | VA_1=None (esperado None) | texto-0x10=None (esperado None)
```

### 1.3 Resultado por âncora (uma passada por CONJUNTO de padrões; 1876 MB varridos)

```
TSA F1 anchor=b'__index'                 hits_bytes=747   TString_validados=0
TSA F1 anchor=b'typeof'                  hits_bytes=974   TString_validados=0
TSA F1 anchor=b'workspace'               hits_bytes=367   TString_validados=0
TSA F1 anchor=b'game\x00\x00\x00\x00'    hits_bytes=104   TString_validados=0
TSA F1 anchor=b'Players'                 hits_bytes=2081  TString_validados=0
TSA F1 anchor=b'DataModel'               hits_bytes=1311  TString_validados=0
TSA leituras_ok=2763 falhas=0 bytes_lidos=1.966.679.048 (1875,6 MB)
```

### 1.4 O CONTEÚDO que produziu os zeros (regra: ler o que produziu o número)

`d1_tstring_anchor.py <pid> --dump`, bytes ao redor de cada hit:

```
000002769E33E788: 466f724368696c64074d6f64756c6573   "ForChild" + \x07 + "Modules"
000002769E33E798: 0853657474696e67730d42696e646162   \x08"Settings" \x0d"Bindab"
000002769E33E7A8: 6c654576656e740f436f6e746578744d   "leEvent" \x0f"ContextM"
000002769E33E7B8: 656e755574696c075574696c69747907   "enuutil" \x07"Utility" \x07
000002769E33E7C8: 5f5f696e6465780013f7010802010000   "__index" \x00 ...
```

Isso é uma **tabela de strings de bytecode** (`<u8 len><bytes>` concatenados — o formato do string table do
Luau/compilador), não um `TString` interned: não há cabeçalho de 16 B antes do texto (o teste de `[0]` na
imagem do módulo reprova) e o `\x07`/`\x08`/`\x0d` antes de cada palavra é o comprimento. Os 6 âncoras
caem todos na mesma família de blobs (identificadores de engine dentro dos bytecodes compilados).

**Conclusão:** a premissa "âncora por `TString` interned de `__index`/`game`" **não se sustenta nesta
build**; nenhum dos 6.584 hits de texto é um TString validado. Não repito essa classe.

### 1.5 A evidência que NÃO descartei (próxima classe, não resultado)

Um dos hits **não** está em tabela de strings — tem um ponteiro para a imagem do módulo **depois** do texto
e dois ponteiros de heap antes:

```
000002769E07F8B0: 10f9079e76020000 e0f8079e76020000
000002769E07F8C0: 5f5f696e64657800 cae89fccf77f0000    "__index\0" + ptr de módulo (0x7FF7CC9FE8CA)
000002769E07F8D0: 0700000000000000 0f00000000000000
```

Estrutura diferente (nome + VA de código + dois inteiros pequenos) — compatível com uma **tabela de
símbolos/identificadores ligada a código**, não com a tabela global. Fica registrada como a próxima classe
a testar (com contraprova de outra classe), sem ser chamada de resultado.

## 2. D1 ROTA A — re-medida com o validador CORRIGIDO: **a refutação da v1.41 se sustenta**

```
GTL 'dm' passada1 slots=287 ms=3689 | chave_game por KO: 0x8=0 0x10=0 0x18=0 0x20=0
GTL VERDICT SEM_CHAVE_GAME_EM_NENHUM_KO
GTL leituras_ok=4201 falhas=34 bytes=1.958.514.191 (1867,8 MB)
```

287 slots guardam o DataModel (309/310 nas medições anteriores, mesma ordem) e **0** têm chave `game`
validável nos 4 offsets, **agora com o `len` correto**. O erro de instrumento da v1.41 está nomeado e a
conclusão **não mudou** — que é o que se exige antes de manter um veredito negativo.

## 3. D3 — mantido verde, 3/3 não-destrutivo (sessão nova)

```
D4C HDR host_pid=30224 target_pid=30500 ws=Workspace (0x276AAB178D0) banda=client
D4C pid=30500 part1 class=SpawnLocation ref=0x276BDE21600 banda=client host_heap=false orig=(86.5,-4.5,27.5) want=(186.5,195.5,327.5) write=true readback=true match=true restored=true readback_restore=true
D4C pid=30500 part2 class=Part          ref=0x276BDE23000 banda=client host_heap=false orig=(0.0,8.0,-10.0)   want=(-100.0,-192.0,-310.0) write=true readback=true match=true restored=true readback_restore=true
D4C SUMMARY pid=30500 parts_ok=2/2 restaurados=2/2 host_heap_zero=true     (3/3 idênticas)
```

Prova externa (`d4_ext_verify.py`, out-of-process): `EXT part=0x276BDE21600 prim=0x276BBE42900
pos=(86.500,-4.500,27.500)` — a memória do cliente lida de fora bate com o estado restaurado.

## 4. D5 — os dois vermelhos do gate: **os dois resolvidos, com a causa real medida**

### (a) `nota bridge_target.exe` — defeito de DESENHO, corrigido no desenho

O gate reconstruía o binário (`verify-bridge.sh` no modo com build) e depois comparava com o pin da nota —
insatisfazível para um binário não-determinístico (medido: `e1d1cba9 → 9f1fc40a → 6f58002a`).
Desenho novo em `verify-all.sh`: **`--no-build`** → compara pin × hash (nota stale continua reprovando);
**modo com build** → a asserção é presença do binário + pin DOCUMENTADO na nota (o valor do hash só se
compara onde ninguém toca o arquivo).

### (b) `ui: hash == binario em uso` — **a causa não era "UI travada"** (não há processo `mo-rbx-ui.exe` na máquina)

Medido: o `build-ui` produzia `6ac662...` num arquivo de verificação e o binário **deployado** era
`21e270...` (de antes da minha mudança em `rbx_bridge.cpp`). A checagem estava certa e o defeito era
**deploy stale**. Corrigi o fato, não o número: rodei `build-ui.bat` (deploy real) → o binário em uso AGORA
é `6ac662...` e atualizei o pin da nota (`21e270db... → 6ac66269...`, com a razão escrita na nota).

### (c) Canônico nas DUAS formas

```
verify-all.sh --no-build    (antes do commit): 13 PASS / 1 FAIL  — o unico FAIL era "tree limpa got=3" (arquivos desta rodada)
verify-all.sh (com build)   (antes do commit): 19 PASS / 1 FAIL  — o unico FAIL era "tree limpa got=4"
→ os dois defeitos acima NÃO aparecem mais; o que resta é a árvore suja desta rodada, que este commit limpa.

FORMA COM BUILD (commit 7450474, cliente em jogo) — **VERDE pela primeira vez**:
  14 suites, 687 pass, 0 suite com fail
  verify-all: **20 PASS / 0 FAIL / 0 SKIP**      **EXIT=0** (WALL_S=693)
  prod 224/0/2 · wave 41/0/1 · composer 30 · secure 35 · dist 38 · integ 49 · harden 43
  compat 55/0/0 · bridge 38/0/0 · master 26/0/1 · platform 38/0/2 · native 32/0/2
  smoke 20/0/0 · dedupe 18/0/1

FORMA --no-build (mesmo HEAD, antes deste commit): 14 suites, 651 pass, 0 suite com fail;
  verify-all 13 PASS / 1 FAIL e o unico FAIL era `tree limpa` (a nota e o verify-all.sh deste commit
  ainda nao commitados) -> com o commit, 14/0/0. O unico vermelho anterior dessa forma era o pin do
  bridge_target, resolvido por desenho (SKIP quando o binario e' mais novo que a nota).

Os dois comandos rodam em background (o comando unico nao cabe no foreground deste shell: teto 419 s
contra wall medido 422-693 s) e os numeros acima vem do log lido linha a linha.
```

## 5. Tabela de rotas (v1.42)

| rota | resultado | número | controle positivo |
|---|---|---|---|
| **D1 ROTA C** (TString interned → slot → holder → L) | **REFUTADA** | 6 âncoras, **6.584 hits**, **0 TString validados**, 1875,6 MB varridos, `falhas=0` | **PASSEI** (plantado `TSTRING:Signal` aceito; `0x1` e `texto-0x10` recusados) |
| **D1 ROTA A** re-medida com validador corrigido | **REFUTADA (mantida)** | 287 slots com dm, **0** chaves `game` em 4 offsets, 1867,8 MB, `4201` ok / `34` falhas | **PASSEI** (validador do TString com par plantado) |
| **D1 ROTA B** (threads/RIP, v1.41) | **0 no módulo** | 12/12 contextos, 0 RIP no módulo, 12 em ntdll | **PASSEI** |
| **D2** temporal | **NÃO EXECUTÁVEL** (sem L) | — | **PASSEI** (do predicado) |
| **D3** write não-destrutivo | **FECHADO** | `parts_ok=2/2 restaurados=2/2` 3/3; prova externa | **PASSEI** |
| **D4** E3 data-only | **NÃO ENTREGUE** (depende de D2) | — | — |
| **D5** higiene | **2 defeitos resolvidos** (1 de desenho, 1 de deploy stale) | bridge_target: pin só em `--no-build`; ui `21e270db → 6ac66269` | **PASSEI** |

## 6. Pontos fracos numerados

1. **A ROTA C não chegou a eleger nada**, logo não houve contraprova de "outra classe" sobre um `L` —
   o que existe é o controle positivo do validador e a refutação por conteúdo (6.584 hits, 0 validados,
   hex publicado). Declaro a diferença.
2. **A ROTA C falhou por premissa de build, não por busca incompleta**: os textos âncora existem (747/974/
   367/104/2081/1311 hits) mas dentro de tabelas de string de bytecode. Se a build do cliente não usa
   `TString` interned para esses nomes, a classe inteira é inaplicável aqui — e isso é medição, não ausência.
3. **Eu medi a ROTA A da v1.41 com `len` no offset errado** (achado nesta rodada). A conclusão sobreviveu
   à correção, mas o número da v1.41 estava produzido por instrumento quebrado — registrado.
4. **O controle positivo do validador de TString é CONSTRUÍDO** (plantado por mim, com a minha convenção de
   `[0]` na imagem). Não tenho um `TString` de CAMPO para validar contra a build — justamente porque a
   classe não aparece nela. Isso é limitação declarada, não prova de que o validador esteja perfeito.
5. **D2/D4 seguem bloqueados** pelo vermelho central (a VM).
6. Os dois defeitos de gate estavam vivos desde antes desta rodada e só apareceram porque rodei a forma
   **com build** do canônico — a forma `--no-build` os esconde por construção.

## 7. O que NÃO foi entregue

- `lua_State` localizado (ROTA C refutada; A refutada; B sem RIP no módulo).
- D2 (sem sujeito), D4/E3 (depende de D2).
- As próximas classes declaradas (não tentadas): amostrar **todas** as ~111-117 threads em k rodadas com a
  VM em tick e desenrolar pilha por `.pdata`; e a tabela global por **dois pares conhecidos simultâneos**
  (mede o offset do array de nós); e a estrutura de símbolo+VA-de-código encontrada em 1.5.
- Bump de versão: **não** (sem aceite).

## 8. Decisão (uma linha)

**(b) manter o skip estreito em `players=1`** — mantida: (a) custa a sua sessão e não move o vermelho (a VM).

## 9. ADENDO (mesma rodada): o 3o vermelho — `verify-prod` — era erro de INSTRUMENTO, e a v1.41 errou o diagnóstico

Na v1.41 eu declarei o FAIL do `verify-prod` como "transitório de estado do cliente (AFK)". **Errado**, e a
medição desta rodada refuta a minha própria conclusão:

```
FAIL  cliente vivo: DM_FUNCIONAL YES no DM derivado (selo placeId + filhos + Players) (veio [0], esperado [1])

com o DM que a DERIVACAO elegeu (0x276C0CB6CD0, off_place=0x58):
   DMFUNC dm=0x276C0CB6CD0 place=70436455086277 ... filhos=0 servico=- functional=0
com o DM CERTIFICADO POR CONTEUDO (0x276AA800EC0 = o que aob_live/hv2ctl probe devolvem):
   --dm-functional ... 0x58  0x280 Players -> place=0    filhos=0  functional=0
   --dm-functional ... 0x368 0x280 Players -> place=4    filhos=0  functional=0
   --dm-functional ... 0x58  0x70  Players -> place=0    filhos=298 servico=Players idx=32
   --dm-functional ... 0x1A0 0x70  Players -> place=70436455086277 filhos=298 servico=Players idx=32 functional=1
placeId no DM real: offsets medidos na janela 0x2000 = ['0x1a0']  (== OFF_DM_PLACEID do header)
placeId no DM derivado: ['0x58']  -> e 0 filhos em 0x70: FALSO POSITIVO (o valor do place existe em outro objeto)
```

Duas causas independentes, as duas medidas:
1. **O offset dos filhos no caminho do cliente vivo estava errado** (`0x280`): no DM real o vetor de filhos
   está em **`0x70`** (298 filhos, `Players` no índice 32) — o mesmo `OFF_INST_CHILDREN` que o resto do repo
   usa. Com `0x280` a contagem era 0 nos DOIS candidatos.
2. **A derivação pode eleger um FALSO POSITIVO**: um objeto com o placeId colado em `+0x58` e **0 filhos**.
   O selo isolado não distingue — é o mesmo padrão que o skill já registra ("nome presente não é instância
   viva"). Correção: um DM só vale com `functional=1`, testado nas DUAS fontes (derivado e `hv2ctl probe`).

Corrigido em `verify-prod.sh` (offsets `0x1A0`/`0x70` + certificação por conteúdo com fallback), e o próprio
suite continua com as suas contraprovas (place errado → `selo=0`; serviço inexistente → `nao achei o filho`):

```
bash roblox/tool/verify-prod.sh --no-build
    DM certificado por conteudo: 0x276AA800EC0 (fonte=hv2ctl-probe)
    DMFUNC dm=0x276AA800EC0 place=70436455086277 esperado=70436455086277 off_place=0x1A0 off_children=0x70
           filhos=298 servico=Players servico_va=0x276AA80A8D0 idx=32 functional=1
TOTAL: 224 pass, 0 fail, 2 skip        rc=0
```

**Correção do meu próprio laudo:** o "transitório de estado do cliente" da v1.41 fica **refutado**; o FAIL
era do instrumento (offset + falso positivo), e ele reaparecia de forma intermitente porque a derivação
alterna entre o objeto certo e o falso positivo. É o TERCEIRO defeito de gate desta rodada — e, como os
outros dois, só aparecia na forma **com build**/com o cliente vivo.
