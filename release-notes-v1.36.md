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
