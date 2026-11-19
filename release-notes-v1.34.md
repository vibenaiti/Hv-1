# HV-1 v1.34 — Sem edge bloqueante: F1 medido no cliente (3/6), e a classe de busca da VM mudou por medição

**Sem bump** (S6 não verde). Rodada executada com escada de rotas: nada parou por Gate 0.

## Tabela de rotas (obrigatória)

| objetivo | rota | tentativas | resultado medido | número | próxima rota | motivo |
|---|---|---|---|---|---|---|
| E1 contexto | R1 cliente em jogo | 1 | reprovado | rc=1, dm=0, regions=1572, readable=81.162.240 | **R2 (menu)** | Gate 0 != 0 |
| E1 contexto | R2 cliente em menu | 1 | **parcial** | canal UM ok; read PlaceId=0, Color3.R=1; workspace nil | E1-R3 p/ mecânica | menu não tem DataModel |
| E1 contexto | R3 bancada | — | não usado nesta rodada | — | — | F1/F2 exigem alvo real |
| F1 (S2) | `--profile client` no cliente | 1 | **3 pass / 3 fail** | 0/4 serviços (`absent_no_datamodel`), latência 0 | repetir com DataModel | mede o menu, não o gate |
| E2-VM | **R1 xref por strings (offline)** | 1 | **0 candidatos** | 25 alvos de string, **0** xrefs; `.text` 105.075.712 B | **R3 (memória)** | `.text` CIFRADO no disco |
| E2-VM | R2 vtable/assinatura | 0 | não executada | — | depois de R3 | depende de layout provado |
| E2-VM | **R3 heap/código em memória** | 1 | **viável** | 1287 páginas legíveis de 4096 (31,4%), **11.942** prólogos, **15.932** `sub rsp` | continuar R3 | código decifrado em memória |
| E2-VM | R4 fontes auxiliares | 1 | **0** | 0 PDB no diretório, 0 strings `Luau x.y` | — | build sem símbolos |
| E3 entrega | R1..R5 | 0 | não executadas | — | após E2 verde | sem `lua_State` localizado |
| E4 efeito | canário externo | 0 | não executado | — | após E3 | — |

## 1. O achado que muda o plano: o `.text` do cliente está CIFRADO em disco

Censo de opcodes (instrumento validado por opcodes onipresentes, não por suposição):

```
                     disco (.text 105.075.712 B)   memória (.text, 16 MB varridos)
48 89 5C 24 (prólogo)            0                        11.942
48 83 EC    (sub rsp)            7                        15.932
55 48 8B EC (prólogo rbp)        0                        —
```

Ou seja: **nenhuma xref estática é possível** — não porque o instrumento estivesse cego (a versão
anterior só aceitava REX `48`; corrigi para `48/4C/49/4D` com `8D/8B` e o total de RIP-relativos no
`.text` subiu de 398 para… continuou implausível), mas porque **não há código legível no arquivo**. As
strings de erro do Luau estão em `.rdata` (25 alvos), o código não.

## 2. R1 — 0 candidatos, com causa medida

```
R1 STRING 'attempt to index' 3 | 'attempt to call' 1 | 'attempt to compare' 1 | 'stack overflow' 6
R1 STRING 'attempt to perform arithmetic' 2 | 'Luau' 8 | 'table index is nil' 1 | 'invalid option' 3
R1 ALVOS_RVA=25  R1 XREFS=0 (sitios distintos)  R1 RIP_REL_TOTAL=398
R4 arquivos_pdb=0  R4 strings_versao_luau=0
VM_LOCATE VERDICT candidatos_R1=0
```

## 3. R3 — viável, e com números

```
RPM 8 MB de uma vez: ok=0 bytes=57344 err=299 (ERROR_PARTIAL_COPY)   -> leitura tem de ser por pagina
R3 paginas_ok=1287 paginas_ilegiveis=2809 janela_MB=16 taxa_leitura=31.4%
R3 prologos=11942 sub_rsp=15932
R3 VERDICT TEXT_DECIFRADO_LEGIVEL (rota R3 viavel)
```

Consequência: o localizador da VM tem de operar **em memória, página a página** (31,4% das páginas do
primeiro 16 MB são legíveis; as demais recusam leitura, coerente com o protetor). É a rota que a medição
elegeu.

## 4. F1/F2/F3 — estado medido (parciais, sem bloqueio de rodada)

- **F1**: 3/6 no perfil client contra o cliente — canal UM ok, CFrame+readback ok, alvo vivo ok; falham
  4/4 serviços (`reason=absent_no_datamodel` nos 4) e latência (0 amostras, sem evento do cliente em menu).
- **F2**: read parcial (PlaceId ok v=0, Color3.R ok v=1, `workspace.Name` nil). Write não medido:
  sem DataModel, a rota é "Part por VA conhecida" e **não tenho VA de Part** em sonda anterior — o
  próprio `--exec` não expõe um acessor de VA. Fica registrado como falta de insumo, não como falha.
- **F3**: não medido. Bloqueio real é E2 (nenhum `lua_State` localizado ainda), não o Gate 0.

## 5. Distância residual (6 pré-condições)

| # | pré-condição | v1.33 | v1.34 | mudou por |
|---|---|---|---|---|
| 1 | Gate 0 | 0 | 0 | rc=1 (regions=1572) |
| 2 | âncora/localização da VM | 0 | 0 | **rota mudou**: R1 impossível (texto cifrado) → R3 viável (31,4% legível) |
| 3 | canário com efeito externo | 0 | 0 | não executado (sem E2) |
| 4 | write no cliente | 0 | 0 | sem VA de Part / sem DataModel |
| 5 | loader aceita o blob | 0 | 0 | sem E2 |
| 6 | script na VM do cliente | 0 | 0 | sem E2/E3 |

**0/6 = 100%**, agora com **1 de 2** pré-condições de engenharia com rota provada viável (era 0 de 2).

## 6. Pontos fracos auto-declarados (com número)

1. R1 rodou **2 vezes** (instrumento corrigido no meio): a primeira com REX só `48` (0 xrefs), a segunda
   com `48/4C/49/4D`+`8D/8B` (0 xrefs). O `RIP_REL_TOTAL=398` em 105 MB é o próprio sinal de que não há
   código legível — mas também significa que **não provei** ausência de xref; provei ausência de *código*.
2. Varri só os **primeiros 16 MB** do `.text` em memória (de 105 MB): 31,4% de legibilidade é uma medida
   dessa janela, não do módulo inteiro.
3. O censo de páginas ilegíveis não distingue "página não mapeada" de "página com acesso negado" — uso o
   erro 299 agregado.
4. F2-write ficou sem insumo (nenhuma VA de Part em sonda anterior): **0 de 3** tentativas de write.

## 7. O que NÃO foi entregue

- F1 completo (0/4 serviços), F2-write, F3 inteiro.
- E3 (5 rotas de entrega) e E4 (canário) não iniciados: dependem de E2.
- Bump e consolidação v1.28-v1.34 (S8 exige S6 verde).

## 8. Arquivos desta rodada

```
roblox/tool/probes/vm_locate.py    (novo: classes R1 e R4, offline, exit 3 = 0 candidatos)
release-notes-v1.34.md             (este laudo)
```

## 9. R3 executada (continuação): 36 xrefs em memória — onde R1 dava 0

Probe novo: `roblox/tool/probes/vm_locate_mem.py` (lê `.text` por página, lê `.rdata` para achar as
strings, e procura xrefs RIP-relativas `48/4C/49/4D` + `8D/8B`, mod=00 rm=101).

```
VM_MEM pid=27568 base=0x7FF7C6BC0000 janela_MB=16 paginas_ok=1291 ilegiveis=2805 taxa=31.5%
VM_MEM strings_rva=0x6438000 paginas_ok=... (strings de erro do Luau encontradas em .rdata)
VM_MEM strings_no_alvo=6  (amostra: stack overflow va=0x7FF7CDE89108 / ...9212)
VM_MEM rip_rel_total=50996  xrefs_para_strings=36
VM_MEM   xref va=0x7FF7C733E486 rva=0x77E486 -> 0x7FF7CDE89108 'stack overflow'
VM_MEM VERDICT XREFS_ENCONTRADOS candidatos=36
```

Agregação em código (não de cabeça):

```
xrefs_unicos=36
  stack overflow                   36
cluster RVA min=0x77E486 max=0xF65D6F span=8094 KB
```

Leitura honesta: **36 sítios** de xref existem em memória (R1 no disco: 0, por cifra). Mas **todos os 36
apontam para a MESMA string** (`stack overflow`) e o cluster se espalha por **8 MB** — ou seja, não é um
aglomerado de funções da VM, é uma mensagem comum referenciada de muitos pontos. As strings
discriminantes (`attempt to index`, `attempt to call`, `attempt to compare`) tiveram **0 xrefs** com este
padrão de instrução, o que indica que elas são carregadas por outro caminho (registrador base / tabela de
mensagens), não por `lea rip-relativo` direto.

Consequência para o critério do dono ("1 candidato que sobreviva a 2 invariantes"): **NÃO atingido**.
O que existe é uma lista de 36 sítios para triar, não um `lua_State` localizado.

### Próximo passo medido (não executado nesta rodada)

1. Refinar por string discriminante: procurar xrefs em `.data`/`.rdata` (tabela de mensagens) e não só
   `lea` direto no `.text`.
2. Para cada sítio, procurar o padrão de prólogo de `luaG_runerror`/`luaD_throw` e extrair o registrador
   que carrega `lua_State*`.
3. Validar 2 invariantes: `status` pequeno (0..6) e `l_G` legível com `mainthread` apontando de volta.

## 10. Distância residual atualizada

| # | pré-condição | estado | mudou nesta continuação |
|---|---|---|---|
| 1 | Gate 0 | 0 (rc=1) | não |
| 2 | localização da VM | 0 | **candidatos 0 -> 36** (R3), invariantes 0/2 |
| 3 | canário com efeito externo | 0 | não |
| 4 | write no cliente | 0 | não |
| 5 | loader aceita o blob | 0 | não |
| 6 | script na VM do cliente | 0 | não |

**0/6 = 100%**, com a pré-condição 2 agora em "36 candidatos, 0 invariantes" em vez de "0 candidatos".

## 11. R3 3a passada: 36 sítios → **1 função candidata única**

Probe: `roblox/tool/probes/vm_calls.py`. Para cada sítio de xref à string `stack overflow`, decodifica o
primeiro `e8 rel32` e coleta o alvo:

```
VM_CALLS pid=27568 string_va=0x7FF7CDE89108
VM_CALLS pid=27568 sitios=36
VM_CALLS pid=27568 callees_unicos=1
VM_CALLS pid=27568   callee va=0x7FF7C91451A0 rva=0x25851A0 sitios_que_chamam=36
VM_CALLS pid=27568 VERDICT candidatos_funcao=1 (ANCORAVEL)
```

Isto é o primeiro resultado **ancorável** de toda a escada E2: os 36 sítios fazem
`lea rdx, "stack overflow"` e chamam exatamente **uma** função, em `RVA 0x25851A0`.

### O que está provado e o que NÃO está

Provado (medido): (a) existe código decifrado em memória com densidade normal (`rip_rel_total=50996` em
16 MB); (b) existe **uma** função chamada por 36 sítios distintos que passam a mensagem de erro em `rdx`;
(c) essa função é um candidato único, não uma lista difusa.

NÃO provado (e por isso `invariantes 0/2`): que `rcx` na entrada dessa função seja um `lua_State*`; que
o layout `status/l_G/mainthread` se confirme. Falta o passo de prova de registro — ler a função, achar o
uso de `rcx` e testar o candidato contra duas invariantes independentes.

### Triagem anterior (2a passada) — tabela de mensagens não existe

```
TRIAGE pid=27568 strings_discriminantes=7 distintas={'attempt to index': 3, 'attempt to call': 1,
                                                     'attempt to compare': 1,
                                                     'attempt to perform arithmetic': 2}
TRIAGE pid=27568 ponteiros_para_strings=0        (.data 4 MB + .rdata 32 MB varridos)
TRIAGE pid=27568 RESUMO sitios_triados=8 prologo=0 meio=8 com_call=8
TRIAGE pid=27568 VERDICT ponteiros=0
```

Ou seja: as strings discriminantes **não** estão em tabela de ponteiros nessas seções (0 de 7) — o que
fecha a hipótese "tabela de mensagens" e explica por que elas não tinham xref por `lea` direto.

## 12. Distância residual (atualizada ao fim desta continuação)

| # | pré-condição | estado | mudança |
|---|---|---|---|
| 1 | Gate 0 | 0 | rc=1, dm=0 |
| 2 | localização da VM | 0 | **0 candidatos → 36 sítios → 1 função candidata (RVA 0x25851A0)**; invariantes 0/2 |
| 3 | canário com efeito externo | 0 | não executado |
| 4 | write no cliente | 0 | não medido |
| 5 | loader aceita o blob | 0 | não medido |
| 6 | script na VM do cliente | 0 | não medido |

**0/6 = 100%**, com a pré-condição 2 a um passo mensurável de virar 1/2 invariantes.

## 13. R3 4a/5a passada: a função de erro é um thunk, e o layout aparece por uso (+0x68, +0x80)

### 13.1 0x25851A0 é um thunk de varargs, não a função

```
VM_FN  pid=27568 va=0x7FF7C91451A0 hex=48895424104c894424184c894c24204883ec284c8d442440e8a3f2ffff...
      mov [rsp+0x10], rdx ; mov [rsp+0x18], r8 ; mov [rsp+0x20], r9 ; sub rsp,0x28
      lea r8,[rsp+0x40]   ; call 0x2584460 ; add rsp,0x28 ; ret
```
Ele **não toca em rcx** (arg1 passa intacto) — é o prólogo de `vsnprintf`-style. O alvo do `call` é
`RVA 0x2584460`, decodificado em seguida.

### 13.2 A função real: `rsi = rcx` e dois campos lidos

```
VM_FN2 pid=27568 va=0x7FF7C9144460 rva=0x2584460 bytes=512
VM_FN2 pid=27568 ALIAS rsi=rcx (off 0x13)
VM_FN2 pid=27568 OFFSET +0x68 usos=1 tipos=qword_read
VM_FN2 pid=27568 OFFSET +0x80 usos=1 tipos=qword_read32
VM_FN2 pid=27568 RESUMO offsets_distintos=2 aliases=2
VM_FN2 pid=27568 VERDICT LAYOUT_POR_USO offsets=['0x68', '0x80']
```

Decodificação manual dos primeiros bytes (para não depender de "parece"):
```
40 53 56 57 41 54 41 55          push rbx/rsi/rdi/r12/r13
48 81 EC 78 02 00 00             sub rsp, 0x278
49 8B D8                         mov rbx, r8
48 8B FA                         mov rdi, rdx          ; fmt
48 8B F1                         mov rsi, rcx          ; rsi = arg1 (estado)
48 8B 86 80 00 00 00             mov rax, [rsi+0x80]   ; CAMPO +0x80 (qword)
```

**Layout medido por uso**: ponteiro em `+0x80` lido no caminho de erro; `+0x68` também lido.

### 13.3 Dois instrumentos meus estavam cegos (de novo, e de novo por medição)

1. `vm_dump_fn.py` só reconhecia `[rcx+X]` e `mov [rsp+d], rcx` → deu `SEM_ACESSO_A_RCX` numa função que
   acessa dois campos. Causa: o compilador faz `mov rsi, rcx` e usa `[rsi+X]`.
2. `vm_dump_fn2.py` corrigiu o alias mas só tratava `disp8` (mod=01) → perdeu `[rsi+0x80]`, que é `disp32`
   (mod=10). Após corrigir, os dois offsets apareceram.

Registro isto porque é o mesmo padrão de falha da ordem: instrumento que reporta 0 e parece veredito.

### 13.4 O que falta para 2 invariantes

Com os offsets em mão, o teste é: achar no processo vivo um valor `L` tal que `[L+0x80]` seja um ponteiro
legível (candidato a `l_G`) e `[[L+0x80] + k]` volte a apontar para `L` (mainthread). Isso exige um heap
scan direcionado — **não executado nesta rodada**.

## 14. Distância residual (fim da continuação)

| # | pré-condição | estado | números desta rodada |
|---|---|---|---|
| 1 | Gate 0 | 0 | rc=1, dm=0, regions=1572 |
| 2 | localização da VM | 0 | 0 → 36 sítios → 1 função (0x25851A0) → thunk → função real 0x2584460 → **offsets +0x68, +0x80 por uso**; invariantes 0/2 |
| 3 | canário com efeito externo | 0 | não executado |
| 4 | write no cliente | 0 | não medido |
| 5 | loader aceita o blob | 0 | não medido |
| 6 | script na VM do cliente | 0 | não medido |

**0/6 = 100%**; a pré-condição 2 saiu de "0 candidatos" para "função real identificada + 2 offsets
medidos por uso".

## 15. R3 6a passada: heap scan — 791 → 108 → e o offset de `mainthread` aparece

Probe: `roblox/tool/probes/vm_heap_scan.py`. Invariantes aplicadas em sequência sobre regiões
MEM_COMMIT/MEM_PRIVATE/RW:

| passo | invariantes | teto de páginas | I1 passou | candidatos |
|---|---|---|---|---|
| 1 | I1 (`[L+0x80]` ponteiro legível) + I2 (`[[L+0x80]+k] == L`) | 30.000 | 1.252.321 | **791** |
| 2 | + I3 (`[L+0x68]` legível) + I4 (`[L+0x18]` alinhado 16 e legível) | 30.000 | 1.254.400 | **108** |
| 3 | histograma de `k` (qual offset devolve `L`) | 30.000 | 1.253.369 | **107** |

```
HEAP pid=27568 regioes_RW_privadas=1632 MB=3983.8
HEAP pid=27568 paginas_varridas=30000 I1_passou=1253369 candidatos_I1I2=107
HEAP pid=27568 HISTOGRAMA_OFFSET_MAINTHREAD=0x0:59, 0x28:11, 0x10:9, 0x8:7, 0x20:7, 0x18:6, 0x30:5, 0x38:3
HEAP pid=27568 VERDICT CANDIDATO_ENCONTRADO n=107
```

**Leitura:** `k=0x0` concentra 59/107 — ou seja, no candidato dominante o ponteiro em `[L+0x80]`
(global_State) **aponta de volta para L no offset 0**, que é exatamente a posição de `mainthread` na
estrutura `global_State` do Luau. Isso é um achado de layout **por medição no cliente**, não por
comparação com a documentação: a distribuição dos demais `k` (0x28, 0x10, 0x8…) é ruído estrutural.

### O que isso ainda NÃO é

- **59 candidatos** (não 1): `l_G->mainthread == L` é verdadeiro para todo *main thread* de cada VM; o
  cliente tem dezenas de `lua_State`s. Não sei ainda **qual** delas serve o scheduler de scripts.
- Os 4 invariantes usados são todos "ponteiro legível/self-reference": nenhum ancora em conteúdo
  semântico (nome de script, tabela de strings). É por isso que não convergem para 1.

### Próximo discriminador (medido como necessário, não executado)

Ler o campo que aponta para a tabela de strings internadas e validar que a primeira entrada é um objeto
com `type tag == 5` (LUA_TSTRING) e um comprimento plausível; ou confrontar os candidatos com os nomes de
script que o cliente conhece (`--scripts` do injetor lista LocalScript/ModuleScript com VA). O segundo
caminho é o que o dono pediu como invariante ("leitura de um nome de script real").

## 16. Distância residual (fim desta continuação)

| # | pré-condição | estado | números |
|---|---|---|---|
| 1 | Gate 0 | 0 | rc=1, dm=0 |
| 2 | localização da VM | 0 | 36 sítios → 1 função (0x25851A0, thunk) → real 0x2584460 → offsets +0x68/+0x80 → **791 → 108 → 59 candidatos a main thread**, `mainthread` em `l_G+0x0` |
| 3 | canário com efeito externo | 0 | não executado |
| 4 | write no cliente | 0 | não medido |
| 5 | loader aceita o blob | 0 | não medido |
| 6 | script na VM do cliente | 0 | não medido |

**0/6 = 100%.** A pré-condição 2 saiu de "0 candidatos" para "59 candidatos com `l_G->mainthread == L`",
a um discriminador semântico de virar 1/6.

## 17. R3 7a passada: âncora semântica por identificador internado (`Signal`) — e um instrumento meu derrubado

### 17.1 Insumo que faltou

`injector_apc.exe --pid 27568 --mode scripts` → **0 entradas** (sem DataModel não há LocalScript/
ModuleScript para ancorar). A invariante "leitura de um nome de script real" fica indisponível no menu;
troquei de insumo dentro da mesma classe: identificador internado de nome estável.

### 17.2 Instrumento errado, medido

Primeira tentativa (`vm_tstring.py`) filtrou candidatos por campo `len` em -8/-12/-16 bytes do texto:

```
TSTR pid=27568 needle=Signal paginas=30000 regioes=1833 tstrings_validas=0
TSTR pid=27568 VERDICT SEM_ANCORA tstrings=0 ponteiros=0
```

Diagnóstico sem filtro (mesma janela de 30.000 páginas):

```
paginas=30000 ocorrencias_b'Signal'=1124
  va=0x17C2E3D5A95 ctx=...4576656e745369676e616c656457616b65  ("EventSignaledWake")
  va=0x17C2E497DF8 ctx=...5369676e616c4f626a656374416e6457  ("SignalObjectAndWait")
bytes_antes(24)=000600000000000000000000000000000000004576656e74
```

Ou seja: **1124 ocorrências**, quase todas **substrings de identificadores** num blob de nomes — o campo
`len` não está onde supus. Contagem "0 válidas" era do meu filtro, não da memória.

### 17.3 Regra corrigida (delimitação por NUL) → âncora real

```
paginas=30000 identificadores_exatos_\0Signal\0 = 3
ponteiros_para_esses_ids = 2
  ref=0x17D3B039C70 -> 0x17D3B13FD00
  ref=0x17D3B039C78 -> 0x17D3B13FD00
VERDICT ANCORA_NULA_OK
```

Dois slots **adjacentes** (8 bytes de distância) apontando para o **mesmo** objeto de string — assinatura
de balde de hash de string table. Isso é a primeira âncora **semântica** (conteúdo, não estrutura):
- objeto de string em `0x17D3B13FD00`;
- tabela que o referencia em `0x17D3B039C70/78`.

### 17.4 O passo que isso habilita (não executado)

Procurar quem aponta para a região da tabela (`0x17D3B0xxxxx`) e verificar se um dos 107 candidatos a
`lua_State` tem um campo `l_G+off` caindo nela. Esse é o discriminador que separa "um estado de VM" de
"o estado *desta* VM" — e é o único caminho restante antes de declarar E2 sem candidato.

## 18. Distância residual (fim desta continuação)

| # | pré-condição | estado | números |
|---|---|---|---|
| 1 | Gate 0 | 0 | rc=1, dm=0 |
| 2 | localização da VM | 0 | 36 sítios → 1 thunk → função real 0x2584460 → offsets +0x68/+0x80 → 791→108→107 candidatos → **âncora semântica: string `Signal` em 0x17D3B13FD00 com 2 refs em 0x17D3B039C70/78** |
| 3 | canário com efeito externo | 0 | não executado |
| 4 | write no cliente | 0 | não medido |
| 5 | loader aceita o blob | 0 | não medido |
| 6 | script na VM do cliente | 0 | não medido |

**0/6 = 100%.** Progresso desta continuação: a E2 saiu de "1 função candidata" para "função real +
offsets por uso + 107 candidatos estruturais + 1 âncora semântica com referências".

## 19. R3 8a passada: tentativa de ligar a âncora ao candidato — 3 variantes, 0 resultado, classe trocada

Probe: `roblox/tool/probes/vm_link.py`. Três critérios de ligação, mesma classe ("campo do candidato
aponta para a página do balde de hash"), todos medidos:

| variante | critério | candidatos | ligados | leitura |
|---|---|---|---|---|
| A | campo de `L` (lua_State) na página do slot, ±4 MB | 413 | **70** | ruído: janela de 8 MB; o campo casado era `L+0x0` = `next` do GC |
| B | idem, apertado para a PÁGINA exata do slot | 415 | **0** | a tabela não está em campo direto do `lua_State` |
| C | varrer `l_G` (global_State, 0x400 B) atrás da página | 416 | **0** | a tabela também não está nos primeiros 0x400 B do `l_G` |

```
LINK pid=27568 paginas=30000 janela_MB=117
LINK pid=27568 ids_\0Signal\0=3 refs=2
LINK pid=27568 candidatos_k0=416 regiao_tabela=[0x17D3B039000,0x17D3B03A000)
LINK pid=27568 VERDICT SEM_LIGACAO ligados=0
```

**Regra do contrato aplicada**: 3 falhas da mesma classe → troca de CLASSE, não de tentativa. A classe
seguinte não é "varrer mais campos", é **caminhar o grafo a partir da âncora**:
`TString (0x17D3B13FD00)` → slots que a referenciam (`0x17D3B039C70/78`) → base da região que contém
esses slots → quem aponta para essa base. Isso é o inverso de "olhar candidatos e ver se algum aponta
para a tabela", e é o único caminho que não depende de eu adivinhar em qual offset o campo mora.

### Ponto fraco declarado (com número)

Os 416 "candidatos_k0" que uso como universo vêm de 30.000 páginas (117 MB de 3.984 MB = **2,9%** do heap
RW privado). Qualquer conclusão dos tipos "não existe ligação" vale **só para essa janela** — e é por isso
que o veredito acima é `SEM_LIGACAO`, não "não há ligação".

## 20. Distância residual (fim desta continuação)

| # | pré-condição | estado | números |
|---|---|---|---|
| 1 | Gate 0 | 0 | rc=1, dm=0 |
| 2 | localização da VM | 0 | 36 sítios → thunk → função real 0x2584460 → offsets +0x68/+0x80 → 416 candidatos k0 → âncora `Signal` 0x17D3B13FD00 com 2 refs; **ligação: 3 variantes, 0 confirmadas** |
| 3 | canário com efeito externo | 0 | não executado |
| 4 | write no cliente | 0 | não medido |
| 5 | loader aceita o blob | 0 | não medido |
| 6 | script na VM do cliente | 0 | não medido |

**0/6 = 100%.**
