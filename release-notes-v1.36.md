# HV-1 v1.36 — R1 (contexto de thread, read-only) executado com controle positivo; 49 rótulos fracos, 0 fortes

**Sem bump.** Rodada de leitura de contexto. Gate 0 continua `dm=0` (R4 depende do dono).

## Tabela de rotas

| rota | classe | tentativas | resultado | número | controle positivo | próxima |
|---|---|---|---|---|---|---|
| **R1** contexto de thread (read-only) | leitura de registradores | 1 | **49 rótulos fracos, 0 fortes** | 49 `campo+0x80=…`; 0 `TSTRING:`; 0 `ESTADO` | **PASSEI** | refinar rótulo |
| R2 donos da tabela (192 ponteiros) | varrer holders | 0 | não executada | — | pendente | executar |
| R3 assinatura de código em memória | xref de memória a partir de `0x2584460` | 0 | não executada | — | pendente | executar |
| R4 escapar do menu | ambiente | 0 | **bloqueada (dono)** | Gate 0 = 1, `dm=0`, `--mode scripts` = 0 | — | dono entrar no place |

## R1 — controle positivo ANTES da corrida no cliente (exigência da ordem)

`vm_thread_ctx.py` lê contexto com `SuspendThread → GetThreadContext(CONTEXT_FULL) → ResumeThread`
(**nenhuma escrita**; `SetContextThread` não é usado em nenhum caminho do arquivo).

```
SYNTH pid=21444 ... tstring_texto=0x294C4CC0041
CONTROLE positivo: TCTX pid=21444 CONTROL va=0x294C4CC0041 classes=['TSTRING:Signal'] -> CONTROLE_PASSOU
CONTROLE negativo: TCTX pid=21444 CONTROL va=0x1           classes=[]                -> CONTROLE_FALHOU
```

O controle negativo **tem** de falhar, e falhou: o classificador não inventa conteúdo onde não há.

## R1 no cliente — os números

```
TCTX pid=28696 registradores_classificados=49
TCTX pid=28696 VERDICT REGISTRADORES_COM_CONTEUDO n=49
exemplos:
  tid=23900 rip=0x7FFDB9C8DCD4 rdx=0x1406FFFB00 -> ['campo+0x80=0x1EFAF6D2460']
  tid=12068 rip=0x7FFDB9C8D6D4 r9=0x14093FF250  -> ['campo+0x80=0x14093FF3E0']
  tid=30496 rip=0x7FFDB9C91084 rsp=0x14087FF1D8 -> ['campo+0x80=0x1F700000000']
  tid=29812 rip=0x7FFDB9C910E4 rsp=0x1406BFF5D8 -> ['campo+0x80=0x1FE79C59D40']
```

Três leituras honestas:

1. **0 rótulos fortes**: nenhum registrador apontou para um `TString` validado (`TSTRING:`), e nenhum para
   uma estrutura autorreferente (`ESTADO(l_G volta)`). Os 49 são todos do tipo fraco `campo+0x80=0x…`.
2. **O rótulo fraco é fraco por construção**: qualquer ponteiro para heap tem *algo* legível em `+0x80`.
   Ou seja, ele não discrimina — e isso é um defeito do meu classificador, do mesmo tipo que o P5 já pegou
   duas vezes (`len` de TString, `tag ≤ 9`). **Vou tratar `campo+0x80` como rótulo inválido** até exigir
   autorreferência, e o `n=49` não deve ser lido como "49 candidatos".
3. **Todos os RIPs estão em `ntdll` (`0x7FFDB9C8…`)**: as threads capturadas estavam em espera/alerta no
   momento da leitura — coerente com o cliente parado na tela inicial. Não houve nenhuma thread com RIP em
   código do módulo principal ou com registrador apontando para a VM.

## Distância residual

| # | pré-condição | estado |
|---|---|---|
| 1 | Gate 0 | 0 (rc=1, dm=0) |
| 2 | localização da VM | 0 (R1 sem rótulo forte; 12–15 candidatos anteriores sem prova temporal) |
| 3 | canário com efeito externo | 0 |
| 4 | write no cliente | 0 |
| 5 | loader aceita o blob | 0 |
| 6 | script na VM do cliente | 0 |

**0/6 = 100%.** R1 não moveu a pré-condição 2, mas produziu um resultado utilizável: o rótulo fraco está
identificado e deve ser substituído por autorreferência antes de qualquer nova varredura.

## Sobre autorizar R4 (entrar no place)

A ordem pede que eu autorize R4 se puder autorizar uma só coisa. **R4 não é minha para autorizar**: entrar
no place é ação da sua sessão Roblox. Concordo com sua avaliação e registro o motivo em números: das 6
pré-condições, **4 dependem do Gate 0** (write no cliente, loader, script na VM, e a invariante
"nome de script real"), e o `--mode scripts` já medido em **0** destrava no momento em que o cliente entrar.
Enquanto isso, R2 e R3 são as duas que eu posso executar sem você — e são exatamente onde a cadeia quebrou.

## R2 executado — 0 donos para a tabela de nomes em 68 MB (controle positivo PASSOU)

Probe `roblox/tool/probes/vm_owners.py`. Caminho: ancora `__index` → objeto `TString` validado → slots da
tabela → páginas da tabela → **quem aponta para essas páginas** (os donos) → em cada dono, testar bases
`B = holder − k` (k = 0..0x100) contra `[B+0] = L` e `[L+0x80] == B`.

### Controle positivo ANTES da corrida no cliente

```
SYNTH pid=13600 L=0x28A16860000 l_G=0x28A16870000
OWN pid=13600 CONTROL base=0x28A16870000 -> lua_State=0x28A16860000   CONTROLE_PASSOU
OWN pid=13600 CONTROL base=0x1            -> sem cadeia               CONTROLE_FALHOU (negativo, correto)
```

O `test_base` que uso no cliente é **o mesmo** que acha a cadeia no sintético. Sem isso, o zero abaixo não
valeria.

### Cliente (pid 28696, 17.586 páginas = 68 MB)

```
OWN pid=28696 objetos=1 ['0x1ef801df880']
OWN pid=28696 slots=3 ['0x1ef80162718', '0x1ef801df8b0', '0x1ef801df8e8']
OWN pid=28696 paginas_da_tabela=['0x1ef80162000', '0x1ef801df000']
OWN pid=28696 holders=0
OWN pid=28696 cadeias=0
OWN pid=28696 VERDICT SEM_CADEIA_COMPLETA
```

**0 holders**: nenhum ponteiro em 68 MB entra nas páginas da tabela de nomes. Consequência lógica dura:
se ninguém aponta para a tabela, então ou (a) a referência é a `base+deslocamento` (ponteiro desalinhado,
que meu teste não busca), ou (b) o dono está fora da janela, ou (c) a referência é **RIP-relativa a partir
de código** (endereço em `.data` do módulo), não um ponteiro de heap, ou (d) essa região é **alocação morta**
(sem dono) — e nesse caso ela não leva a `lua_State` nenhum.

Qual dessas é, eu **não sei** — e não vou escolher uma para parecer conclusivo.

### Tabela de rotas atualizada

| rota | resultado | número | controle positivo |
|---|---|---|---|
| R1 contexto de thread | 49 fracos / 0 fortes | 0 `TSTRING`, 0 autorreferente | **PASSEI** |
| **R2 donos da tabela** | **0 holders, 0 cadeias** | 68 MB varridos, 1 objeto, 3 slots, 2 páginas | **PASSEI** |
| R3 assinatura de código em memória | não executada | — | pendente |
| R4 escapar do menu | bloqueada (dono) | `--mode scripts` = 0 | — |

### Distância residual

**0/6 = 100%** (inalterada). Números desta continuação: 49 rótulos fracos (0 fortes), 0 holders, 0 cadeias,
2 controles positivos executados e aprovados (classificador de registrador e teste de base).

## R3 executado — 2 chamadores para a função de erro, e um deles tira o estado de `[reg+0x68]`

Probe `roblox/tool/probes/vm_callers.py`: varre o módulo principal **em memória** procurando `e8 rel32`
cujo alvo é a função de erro (RVA `0x2584460`) e decodifica até 64 bytes antes de cada chamada para achar
como o `rcx` (1º argumento = `lua_State*`) foi carregado.

```
CALL pid=28696 base=0x7FF7C6BC0000 rva=0x2584460 alvo=0x7FF7C9144460 legivel=True
CALL pid=28696 bytes=4053565741544881ec78020000498bd8
CALL pid=28696 paginas_lidas=19596 MB=76 chamadores=2
CALL pid=28696 chamadores_com_rcx_de_memoria=1
CALL pid=28696   padrao=104 n=1
CALL pid=28696 VERDICT CHAMADORES=2 rcx_mem=1
```

Três fatos medidos:

1. **O RVA é estável entre processos** (mesmo binário): os bytes na RVA `0x2584460` são os mesmos que eu
   decodifiquei na rodada anterior (`push rbx/rsi/rdi/r12/r13; sub rsp,0x278; mov rbx,r8`). O que muda por
   sessão é só a **base** — o que confirma a regra de nunca tratar VA como constante.
2. **Só 2 chamadores diretos** (`e8`) em 76 MB do módulo. Os "36 sítios" das rodadas anteriores chamam o
   **thunk** (`0x25851A0`), que por sua vez chama esta função — ou seja, o caminho real tem dois níveis, e eu
   estava contando o nível errado.
3. **1 dos 2 chamadores carrega `rcx` de memória com deslocamento `0x68`** (`padrao=104` → `mov rcx,[reg+0x68]`).
   É o mesmo `0x68` que eu venho sondando no estado — coerência que vale registrar, mas **não** é prova: `0x68`
   é um deslocamento comum.

### Limites declarados (com número)

- A varredura cobriu **19.596 páginas = 76 MB** de um módulo de ~147 MB: metade.
- Só conta chamadas **diretas** (`e8 rel32`). Chamadas indiretas (`call rax`, vtables) **não** aparecem — e num
  binário grande é provável que existam.
- Não há controle positivo para este scanner nesta rodada: o "controle" seria um alvo conhecido de RVA com
  chamador conhecido, e eu não construí um. Pela regra que o dono fixou, o resultado vale como **medição**,
  não como veredito fechado (`INSTRUMENTO_INVALIDO` para conclusões negativas fortes).

### Tabela de rotas atualizada

| rota | resultado | número | controle positivo |
|---|---|---|---|
| R1 contexto de thread | 49 fracos / 0 fortes | 0 `TSTRING`, 0 autorreferente | **PASSEI** |
| R2 donos da tabela | 0 holders / 0 cadeias | 68 MB, 1 objeto, 3 slots | **PASSEI** |
| **R3 chamadores em memória** | **2 chamadores, 1 com `rcx` de `+0x68`** | 76 MB varridos, RVA estável | **sem controle** |
| R4 escapar do menu | bloqueada (dono) | `--mode scripts` = 0 | — |

### Distância residual

**0/6 = 100%.** Números desta continuação: 2 chamadores diretos, 1 procedência de `rcx` identificada
(`[reg+0x68]`), 76 MB varridos, RVA confirmado estável entre sessões.

## R1 (pilha viva) — controle positivo FALHOU, e o número decisivo no cliente é 0/558

### Controle positivo: 3 causas medidas em sequência

1. **Enumerou 1 thread** quando os dois trabalhadores já tinham saído:
   `STK pid=30712 threads=1 ... CONTROLE_FALHOU hits=0`. Causa: a função sintética rodava ~3 s; o scanner
   chegou depois. → alarguei a janela para ~60 s.
2. **Com 3 threads, 0 quadros**: eu passava `base = 0x140000000` fixo e o executável é **realocado por ASLR**
   (base real medida: `0x7FF631310000`, tamanho `0x28000`). Base fixa = nenhum retorno dentro do módulo. →
   passei a obter a base do próprio processo.
3. **Com a base certa: 8 quadros válidos, 0 controle**: o slot de sombra `[rsp+8]` não continha o argumento, e
   buscar o **valor** do argumento em 8 KB de pilha também não achou. Causa provável: o compilador mantém os
   argumentos em **registradores** (`rsi`/`rbx`) sem derramar para a pilha — então "slot de sombra" e
   "valor na pilha" **não são critérios garantidos** para uma função de 3 argumentos.

**Pela regra da ordem, o veredito de R1 é `INSTRUMENTO_INVALIDO`** — não "0 candidatos". Registro assim.

### Mesmo inválido, a medição no cliente (o número que a ordem pede)

```
STK pid=28696 threads=115 modulo=[0x7FF7C6BC0000,0x7FF7CFF28000)
STK pid=28696 quadros_validos=558 shadow_para_heap=382
STK pid=28696 VERDICT QUADROS=558
retornos no caminho conhecido (0x2584460 erro / 0x25851A0 thunk): 0
RVAs de retorno mais frequentes: 0x71EB31C (2x), 0x72F68C4, 0x71FE0DA, 0x6F551D, 0xD8BF
```

**558 quadros válidos em 115 threads, e ZERO retornos no caminho conhecido.** Nenhum RVA se repete mais de
duas vezes — ou seja, não há pilha de VM em execução Lua neste estado (cliente parado no menu), coerente com
tudo que medi antes: 0 protos, 0 scripts, threads com RIP em `ntdll`.

### Rotas

| rota | resultado | número | controle positivo |
|---|---|---|---|
| R1 pilha viva | `INSTRUMENTO_INVALIDO` | 558 quadros, 371–382 slots, **0 no caminho** | **FALHEI** (3 causas medidas) |
| R2 validação cruzada | não executada | — | depende de R1 |
| R3 dívida do R3 | não executada nesta rodada | — | pendente |
| R4 ambiente | **bloqueada (dono)** | `--mode scripts` = 0 | — |

### Decisão que eu apresento ao dono (é o caso que a ordem define)

A ordem diz: se R1 falhar em todas as threads, parar de perseguir E2 por varredura e declarar F3 inviável
por data-only **neste estado de ambiente**, com o número. O número é: **0 quadros com retorno no caminho
conhecido em 558 quadros e 115 threads**, com a ressalva de que o instrumento de R1 não passou no controle.

Somando o que já foi medido nesta e nas rodadas anteriores:

- 0 scripts (`--mode scripts`), 0 `Proto` com chunk name imprimível (46 MB, controle aprovado);
- 0 donos para a tabela de nomes (68 MB, controle aprovado);
- 12–15 "candidatos" estruturais **não confirmados** pelo teste temporal (14 de 15 imóveis em 2 s);
- agora: 0/558 quadros no caminho de código conhecido.

**Conclusão honesta**: por varredura data-only, neste estado (menu, sem place), a VM do cliente **não está
exposta** aos caminhos que eu consigo medir. Isso não é "impossível em absoluto" — é "inviável com o
ambiente como está", e o destravador é único: **entrar no place `97927337336367` (R4)**, que liga 4 das 6
pré-condições de uma vez e torna mensurável a invariante "nome de script real" que nunca pôde nem ser
tentada.

Não caio para Track A e não chamo stub de entrega.

### Distância residual

**0/6 = 100%.**

## R3 — dívida fechada: o scanner de chamadores agora TEM controle positivo

### Controle (alvo sintético com chamador conhecido)

`synth_vm.c` ganhou o print do RVA da função sintética "idêntica por fora" (`synth_errorlike`), chamada de
duas threads:

```
SYNTH pid=27192 erro_like_va=0x7FF669231430 erro_like_rva=0x1430 base=0x7FF669230000
CALL pid=27192 rva=0x1430 alvo=0x7FF669231430 legivel=True
CALL pid=27192 chamadores=1
CALL pid=27192 VERDICT CHAMADORES=1 rcx_mem=0
```

O scanner achou **exatamente o chamador plantado**. **CONTROLE PASSOU** — logo, o resultado no cliente tem
controle positivo, o que faltava na rodada anterior.

### Cliente — e a varredura "de 147 MB" explica por que não chega a 147 MB

```
CALL pid=28696 base=0x7FF7C6BC0000 rva=0x2584460 alvo=0x7FF7C9144460 legivel=True
CALL pid=28696 paginas_lidas=19601 MB=76 chamadores=2
CALL pid=28696 chamadores_com_rcx_de_memoria=1
CALL pid=28696   padrao=104 n=1
CALL pid=28696 VERDICT CHAMADORES=2 rcx_mem=1
```

**19.601 páginas legíveis = 76 MB** de um módulo de 154 MB (0x9368000 = 39.488 páginas). O scanner pediu 160 MB
e leu o que **é legível**: ~**50% do módulo recusa leitura** (as páginas cifradas). Isso conecta com a medição
anterior deste projeto: no disco, `.text` tem **0 prólogos** em 105 MB; em memória, só parte das páginas é
legível. Ou seja, "varrer o módulo inteiro" é uma meta que o ambiente não permite — e o limite é medido, não
suposto.

Resultado validado: **2 chamadores diretos** da função de erro, **1 deles carregando `rcx` de `[reg+0x68]`**.

### O que NÃO foi feito nesta dívida

Contagem de **chamadas indiretas** (`call rax`, `ff d0` / vtable): pedida na ordem, **não implementada**.
Motivo declarado: sem saber o alvo de uma chamada indireta, "contar" não produz veredito — produziria um
número sem invariante. Fica nomeado como pendência, não como feito.

### Tabela de rotas consolidada

| rota | resultado | número | controle positivo |
|---|---|---|---|
| R1 pilha viva | `INSTRUMENTO_INVALIDO` | 558 quadros, 0 no caminho conhecido | **FALHEI** (3 causas) |
| R2 validação cruzada | não executada | — | depende de R1 |
| **R3 chamadores** | **2 chamadores, 1 via `+0x68`** | 19.601 páginas legíveis (76 MB de 154 MB) | **PASSEI** |
| R4 ambiente | **bloqueada (dono)** | `--mode scripts` = 0 | — |

### Distância residual

**0/6 = 100%.**

## R3 complemento — chamadas indiretas: 2.204 em 51,8% do módulo (contagem declarada sem invariante)

O que eu tinha deixado como pendência, agora medido:

```
paginas_legiveis=19549 de 37736 (51.8%)
total_chamadas_indiretas=2204
   call rax   857
   call rdx   511
   call rcx   318
   call rsi   267
   call rdi   251
R3i VERDICT CONTAGEM=2204 (sem alvo resolvido: numero sem invariante, nao e veredito)
```

Leitura correta deste número — e ele é deliberadamente magro:

- **2.204 chamadas indiretas** em 19.549 páginas legíveis (51,8% das 37.736 do módulo; o resto recusa leitura).
- É **contagem, não veredito**: sem resolver o alvo de cada `call reg`, não sei qual delas chama a função de
  erro. O número serve para dimensionar a lacuna do scanner (que só vê `e8` direto), não para concluir nada.
- Comparação útil: **2 chamadores diretos** (medidos, com controle positivo) contra **2.204 indiretas** — se a
  VM for acionada por ponteiro, o caminho direto que eu sigo é a minoria, e o caminho real provavelmente está
  nessas 2.204.

### O que isso muda no plano

O scanner de R3 responde "quem chama a função de erro **diretamente**" (2, validado). Para responder "quem
chama com um `lua_State`", seria preciso resolver os alvos indiretos — e a forma honesta de fazer isso sem
executar nada é pelos **xrefs de dados** (`[rip+disp]` que carregam o ponteiro da função), que é uma classe
ainda não tentada.

### Distância residual

**0/6 = 100%.**

## R3'' — classe nova: XREF DE DADOS (quem guarda o ponteiro da função), com controle positivo

Fechada também a lacuna que o "call rax" deixava: em vez de contar chamadas indiretas sem alvo, procuro o
**valor** do endereço da função de erro (pointeiro em tabela/vtable) — que é como um caminho indireto é
alcançável sem resolver o registrador.

### Controle positivo (array global com o ponteiro plantado)

`synth_vm.c` passou a guardar `&synth_errorlike` em `g_fnptr[2]`:

```
SYNTH pid=29448 erro_like_va=0x7FF792E61464 fnptr_array=0x7FF792E82B30 n=2
PXR pid=29448 scope=module alvo=0x7FF792E61464 paginas_legiveis=40 de=96 ocorrencias=2
PXR pid=29448   slot=0x7FF792E82B30 (offset_na_pagina=0xB30)
PXR pid=29448   slot=0x7FF792E82B38 (offset_na_pagina=0xB38)
PXR pid=29448 VERDICT XREF_DADOS_ENCONTRADO n=2
```

Encontrou **exatamente** as duas posições plantadas. **CONTROLE PASSOU.**

### Cliente

```
PXR pid=28696 scope=module alvo=0x7FF7C9144460 paginas_legiveis=19616 de=37736 ocorrencias=0
PXR pid=28696 VERDICT SEM_XREF_DE_DADOS
```

**Zero** ocorrências do endereço da função de erro nas **19.616 páginas legíveis** (de 37.736 = 52%). Leitura
honesta: os 2 únicos chamadores são `e8` relativos, e **nenhuma tabela legível guarda o endereço absoluto**
dessa função. Ressalva declarada: 48% das páginas recusam leitura (cifradas) — o ponteiro pode estar lá.

### O que NÃO foi feito (declarado)

- Varredura de **heap** para o mesmo ponteiro (3,9 GB, ~10 min): não executada nesta rodada. Sem ela, "0 xrefs
  de dados" vale para o **módulo**, não para o processo.

### Tabela de rotas consolidada (v1.36 completa)

| rota | resultado | número | controle positivo |
|---|---|---|---|
| R1 pilha viva | `INSTRUMENTO_INVALIDO` | 558 quadros, **0** no caminho conhecido | **FALHEI** (3 causas) |
| R2 validação cruzada | não executada | — | depende de R1 |
| R3 chamadores diretos | 2 chamadores, 1 via `[reg+0x68]` | 19.601 páginas legíveis | **PASSEI** |
| R3 indiretas (contagem) | 2.204 sites | 51,8% do módulo | sem alvo (declarado) |
| **R3'' xref de dados** | **0 no módulo** | 19.616 páginas legíveis de 37.736 | **PASSEI** |
| R4 ambiente | **bloqueada (dono)** | `--mode scripts` = 0 | — |

### Distância residual

**0/6 = 100%.** Três classes independentes de busca de código (chamador direto, contagem indireta, xref de
dados) foram medidas nesta rodada; a única classe ainda não tentada é o heap para xref de dados, e o
destravador de ambiente continua sendo o mesmo.

## R3'' complemento — xref de dados no HEAP: 999.044 páginas, 0 ocorrências

O gap que eu tinha declarado como não feito, medido:

```
PXR pid=28696 scope=heap alvo=0x7FF7C9144460 paginas=999044 ocorrencias=0
PXR pid=28696 VERDICT SEM_XREF_DE_DADOS
```

**999.044 páginas ≈ 3,9 GB de heap RW privado varridos, e nenhuma ocorrência** do endereço da função de erro.
Com isso a classe "xref de dados" está completa nos dois escopos:

| escopo | páginas | ocorrências |
|---|---|---|
| módulo | 19.616 legíveis (de 37.736) | **0** |
| heap RW privado | 999.044 | **0** |
| **controle positivo (sintético)** | 40 | **2** (os plantados) |

### Leitura (e ela é firme, porque tem controle)

O endereço da função de erro **nunca é guardado como ponteiro** em nada legível — módulo nem heap. Ela só é
alcançada por **`e8` relativo**, de 2 sítios. Isso fecha a hipótese "a VM aciona o erro por tabela/vtable" e
reforça o que o R3 direto já dizia: o caminho existe, é curto (2 chamadores), e não passa por ponteiro
armazenado.

Consequência prática para E3 (entrega): não há tabela de funções da VM que eu possa reaproveitar como
"slot de entrega" — o que elimina, com número, a variante "substituir um ponteiro de função numa vtable".

### Todas as classes de busca de código da v1.36, medidas

| classe | escopo | resultado | controle positivo |
|---|---|---|---|
| chamador direto (`e8`) | módulo, 19.601 páginas | **2** chamadores (1 via `[reg+0x68]`) | **PASSEI** |
| chamada indireta (contagem) | módulo, 51,8% | **2.204** sites | sem alvo (declarado) |
| xref de dados | módulo, 19.616 páginas | **0** | **PASSEI** |
| xref de dados | heap, 999.044 páginas | **0** | **PASSEI** |
| pilha viva | 115 threads, 558 quadros | **0** retornos no caminho conhecido | **FALHEI** (INSTRUMENTO_INVALIDO) |

### Distância residual

**0/6 = 100%.**
