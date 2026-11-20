# HV-1 v1.38 — D1 e D2 FECHADOS com contraprova; D3 parcial com a causa medida

**Sem bump.** A régua do Gate 0 está consertada e o gate já decide por ela. O caminho de leitura (C++) ainda
usa a cadeia morta — e agora eu sei **por que** ela não pode ser só "atualizada".

## D1 — Resolvedor de DataModel não-circular: **FECHADO**

Duas validações cujos valores vêm de fora da memória do cliente:

| # | validação | fonte do valor |
|---|---|---|
| a | `[dm+0x198] == 10774946977` (universeId) | censo do **Studio MCP** (`game.GameId`) |
| b | `[dm+0x168]` → objeto cujo nome lê **`Workspace`** | **Studio MCP** (`tostring(game.Workspace)`) |

Probe: `roblox/tool/probes/dm_resolve.py <pid> <placeid> <gameid> [max_mb]` (o placeId vem do **log do
cliente**, o gameId do Studio — nenhum dos dois sai do próprio acerto).

```
contraprova 1 (universeId falso 12345)  -> ocorrencias=138 candidatos=0  VERDICT SEM_DM      PASSOU
contraprova 2 (placeId   falso 12345)   -> ocorrencias=53  candidatos=0  VERDICT SEM_DM      PASSOU
real (placeId+universeId externos)      -> ocorrencias=379 candidatos=1
   DM_OK dm=0x2769E43DAC0 workspace=0x2769E11A8D0 nome=Workspace
```

**1 candidato com (a)+(b), contraprova 0/0.** Aceite do D1 cumprido.

## D2 — Gate 0 religado no D1: **FECHADO**

`client_ready.sh` ganhou o caminho novo antes do antigo: lê `placeid:` e `universeid:` do log do próprio
cliente, chama o `dm_resolve` e decide por ele; se falhar, cai na cadeia antiga e **imprime qual caminho
decidiu**.

```
EM JOGO:   CLIENT_READY tentativa=1 pid=30500 log_place=70436455086277 log_universe=10774946977
           CLIENT_READY D1 DM pid=30500 DM_OK dm=0x2769E43DAC0 workspace=0x2769E11A8D0 nome=Workspace
           CLIENT_READY VERDICT jogando (pid=30500; decidiu por D1: log do cliente + memoria validada)
           rc=0   (tempo: 2 s)
CONTRA:    HV_FAKE_UNIVERSE=12345 -> "D1 sem DM ... -> caindo para a cadeia antiga"
           CLIENT_READY VERDICT MENU_OU_LOADING ... rc=1        (não-vacuidade provada)
```

O mesmo gate que reprovava um cliente em jogo agora **aprova** (rc=0) e **reprova** quando eu injeto um
universeId falso (rc=1). Foi de "cego" para "discriminante", com contraprova.

## D3 — Escada com a régua boa: **PARCIAL**, com a causa medida

| passo | resultado | número |
|---|---|---|
| `--mode scripts` | **0 entradas** (era o esperado ser > 0) | 0 |
| read pelo CLI (`--attach --exec`) | falha | `attempt to index nil with 'Name'` em `workspace.Name` |
| canal UM | **ok** | `canal=UM pid=30500` |

**Causa única e medida**: o caminho de leitura em C++ resolve o DataModel pela cadeia fixa
(`OFF_FDM_PTR = 0x8f8e968` → `+0x1F8`), usada em **dois** lugares:
`roblox/src/hv1_native.cpp:146` e `roblox/src/mo-client.cpp:186`.

E a cadeia **não pode ser só atualizada**, porque a *forma* dela desapareceu neste build:

```
dm real = 0x2769E43DAC0 (placeid/universeid confirmados)
slots que guardam o dm            = 236
candidatos a "fake" (F: [F+0x1F8]==dm) = 236
fakes apontados pelo MÓDULO       = 0        <-- o elo estático módulo->fake não existe mais
```

Ou seja: o resolvedor novo (âncora por placeId/universeId + nome do Workspace) é o caminho, e ele precisa
ser **levado para dentro do C++** — não há offset novo para colocar no `rbx_offsets.h`.

## Tabela de rotas

| rota | resultado | número | controle/contraprova |
|---|---|---|---|
| D1 resolvedor não-circular | **FECHADO** | 1 candidato; contraprovas 0/0 | **PASSOU** |
| D2 Gate 0 religado | **FECHADO** | rc=0 em jogo (2 s); rc=1 com universe falso | **PASSOU** |
| D3 scripts carregados | **0** | `--mode scripts` = 0 | instrumento = cadeia morta (medida) |
| D3 read CLI | **falha nomeada** | `workspace.Name` nil | idem |
| D3 canal UM | ok | `canal=UM pid=30500` | — |
| D4 E2 com sujeito | não iniciada | — | depende de D3 |

## Distância residual: **1/6 = 16,7%**

| # | pré-condição | estado | sustentação |
|---|---|---|---|
| 1 | **cliente em jogo e legível** | **1 (verde)** | 3 invariantes independentes + 2 contraprovas; o *gate* decide por isso |
| 2 | localização da VM | 0 | sem invariante validada (R1 INSTRUMENTO_INVALIDO) |
| 3 | canário com efeito externo | 0 | não executado |
| 4 | write no cliente | 0 | não medido (read ainda falha) |
| 5 | loader aceita o blob | 0 | — |
| 6 | script na VM do cliente | 0 | — |

É o primeiro **1/6** que se sustenta em número: antes a pré-condição 1 era 0 porque o instrumento era cego;
agora ela é 1 porque o instrumento foi validado e o gate discrimina (rc=0 em jogo, rc=1 na contraprova).

## Pontos fracos auto-declarados (com número)

1. O `dm_resolve` varre até ~1,2 GB por chamada; o gate leva **2 s** porque a leitura é rápida — mas isso é
   medido numa máquina ociosa, com o cliente em menu/jogo leve. Não testei sob carga.
2. A "fonte independente" do placeId é o **log do cliente**: se o log estiver truncado/rotacionado, o gate cai
   para a cadeia antiga (cega) — está declarado na própria saída.
3. O caminho novo está **só no gate** (bash). O read path (C++) continua cego: por isso D3 não mediu scripts
   nem read, e D4 nem começou.
4. `--mode scripts` = 0 não é evidência de "sem scripts" — é evidência de cadeia morta, e o censo do Studio
   mostra 30+ scripts no mesmo lugar.

## O que NÃO foi entregue

- D3 completo (scripts/read/write) e D4 (E2 com sujeito observável): bloqueados pela propagação do resolvedor
  para o C++.
- Bump: não feito.

## D1 (v1.38, esta continuação) — régua FIADA no probe de leitura, com 3 controles

`aob_live.py` ganhou o caminho ancorado: o placeId/universeId vêm do **log do próprio cliente**
(`GameJoinLoadTime`) — ou de `HV_PLACEID`/`HV_GAMEID` para contraprova — e a memória apenas **confirma**, com
o nome do Workspace lido por conteúdo (`OFF_INST_NAME = 0x68`). A saída diz **qual caminho decidiu**.

### Controles (exigidos pelo dono)

| controle | comando | resultado |
|---|---|---|
| positivo 3/3 | `aob_live.py 30500 dm` ×3 | `ok=true path="anchored(log+studio)" place_id=70436455086277 game_id=10774946977 workspace_name="Workspace" datamodel=2708484643520` **idêntico nas 3** |
| contraprova A | `HV_PLACEID=12345` | `ok=false path="chain_old" datamodel=0` **PASSOU** |
| contraprova B2 | `aob_live.py 21892 dm --module RobloxCrashHandler.exe` (valores certos, processo errado) | `ok=false fake_dm=null datamodel=null` **PASSOU** |

**Contraprova descartada, declarada**: tentei usar o **Studio** (29920) como "processo sem o objeto" e ele
devolveu `ok=true` — corretamente, porque o Studio tem **o mesmo place** aberto (mesmo placeId/universeId).
Isso **não** é contraprova válida; troquei pelo crash handler, que não tem o dado.

```
gate com a régua fiada (3/3):
  CLIENT_READY VERDICT jogando (pid=30500; decidiu por D1: log do cliente + memoria validada)
  CLIENT_READY VERDICT jogando (pid=30500; decidiu por D1: log do cliente + memoria validada)
  CLIENT_READY VERDICT jogando (pid=30500; decidiu por D1: log do cliente + memoria validada)
```

## D2–D6 — bloqueados por UMA peça, com a causa medida

O read pelo CLI (`--attach --exec`) ainda falha (`workspace.Name` nil) porque o **host é C++** e resolve o
DataModel pela cadeia morta:

- `roblox/src/mo-client.cpp:186` (host) e `roblox/src/hv1_native.cpp:146` (módulo nativo) usam
  `OFF_FDM_PTR = 0x8f8e968` → `+0x1F8`.

E a cadeia **não pode ser atualizada por offset**, porque a forma dela desapareceu neste build (medido):

```
dm = 0x2769E43DAC0 (placeid/universeid confirmados)
slots que guardam o dm                    = 236
candidatos a "fake" (F tal que [F+0x1F8]==dm) = 236
desses, apontados pelo MÓDULO              = 0     <-- o elo estático não existe mais
```

Portanto o caminho é **portar o resolvedor ancorado para o C++** (mesma lógica do `aob_live.py`: varredura de
regiões RW privadas atrás do placeId, com validação por universeId + nome do Workspace). Isso é uma função
nova no host, não um offset novo no header.

## Tabela de rotas (v1.38 completa)

| rota | resultado | número | controle positivo |
|---|---|---|---|
| D1 régua no probe de leitura | **FECHADO** | 3/3 idênticas; A e B2 = 0 | **PASSEI** |
| D2 read pelo CLI | **não mede** | `workspace.Name` nil | **FALHEI** (C++ na cadeia morta) |
| D3 promover SKIP | não executado | verify-all segue 11/0/3 | — |
| D4 F1 (verify-bridge --profile client) | não executado | — | — |
| D5 F2-write | não executado | — | — |
| D6 E2 com sujeito (Boot.client/WeaponController) | não iniciado | — | — |

## Distância residual: **1/6 = 16,7%**

Pré-condição 1 (cliente em jogo e legível) segue **verde**, agora com a régua fiada no probe de leitura *e*
no gate, sustentada por: 3 execuções idênticas + 2 contraprovas que derrubam + o gate decidindo por ela.
As outras 5 continuam 0 — e as 4 que dependem do read path (2, 4, 5, 6) estão presas na mesma peça de C++.

## Pontos fracos numerados

1. O caminho ancorado custa **~2–20 s** por chamada (varre até ~1,2 GB); o gate mediu 2 s com o cliente leve.
   Não testei sob carga.
2. Contraprova por "pid sem o objeto" é **frágil por natureza**: o Studio quase me deu um falso PASSOU
   (`ok=true`) porque tem o mesmo place. Vale só com processo que comprovadamente não tem o dado.
3. `datamodel` mudou de `0x2769DF113D8` (leitura anterior) para `0x2769E43DAC0` — **mesmo pid, endereço
   diferente**: confirma a regra de redescobrir no instante do uso, e significa que nenhum VA pode ser
   cacheado entre rodadas.
4. O C++ continua cego: enquanto isso, qualquer gate que dependa de `--mode scripts` ou do read pelo CLI
   mede errado (é o caso de D2–D6).

## O que NÃO foi entregue

- D2, D3, D4, D5, D6: todos presos na portabilidade do resolvedor para o C++.
- Bump: não feito.
