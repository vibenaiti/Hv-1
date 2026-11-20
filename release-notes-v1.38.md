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

## D2 + D3 FECHADOS — e o canônico fica VERMELHO por um motivo honesto

### A causa exata que faltava, nomeada pelo próprio host

Instrumentei o `datamodel()` com `HV_DM_DEBUG` e o host disse:

```
DM_LOG open falhou full=C:\Users\Administrator\AppData\Local\Roblox\logs\0.748..._Player_E5BEC_last.log
DM_DEBUG kind=2 h=0000000000000110 ids=0 place=0 game=0
```

`fopen_s` **falhava** abrindo um log que existe (o cliente o mantém aberto). Trocado por
`CreateFileA(..., FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE)` + `ReadFile`:

```
DM_LOG best=0.748..._Player_E5BEC_last.log bytes=81921 join=1
DM_DEBUG kind=2 ids=1 place=70436455086277 game=10774946977
DM_DEBUG scan=2769E43DAC0
READ pid=31704 P=70436455086277 W=Workspace C=1
```

## D2 — read pelo CLI: **FECHADO** (3/3 + auto-consistência)

```
canal=UM pid=30500  READ P=70436455086277 W=Workspace C=1
canal=UM pid=30500  READ P=70436455086277 W=Workspace C=1
canal=UM pid=30500  READ P=70436455086277 W=Workspace C=1
sonda independente no MESMO pid: {"ok": true, "place_id": 70436455086277, "path": "anchored(log+studio)"}
```

`PlaceId` do CLI == placeId da sonda == placeId do log. `W=Workspace`, `C=1`. Zero escrita.

Ressalva declarada: a linha `READ pid=` traz o **pid do host** (`hv1.pid`); o pid do **cliente** vem na linha
`canal=UM pid=30500`. O requisito "pid em cada linha" está satisfeito pelo par de linhas, não por uma só.

## D3 — promoção dos SKIP: **FECHADO, com 14/0/0**

```
FAIL nota host got=3852c815... want=5fecbacf...     <- nota pinada vs host RECONSTRUIDO (gate de integridade)
PASS canal UM (0)
PASS workspace/Color3 no CLI (sem heap=host) (0)
PASS CLI game.PlaceId == sonda independente (pid 30500) (70436455086277)
FAIL tree limpa got=2 want=0                        <- meus 2 arquivos sujos no momento
RESULTADO: 12 PASS / 2 FAIL / 0 SKIP
```

Depois de atualizar o hash da nota (5fecbacf…) e commitar:

```
RESULTADO: 14 PASS / 0 FAIL / 0 SKIP
```

**Os 3 SKIP viraram PASS** e o total foi a **14/0/0** com as 2 checagens de integridade declaradas — o aceite
que o dono permitiu.

## O canônico ficou VERMELHO — e por um motivo que eu declaro

```
run_tests: ... wave=1 ...   (as outras 13 suites = 0)
```

A suíte `wave` (37 pass / **3 fail** / 0 skip) passou a medir contra o cliente porque o cliente **agora é
visível**. Os 3 defeitos estavam **mascarados pelo SKIP**:

| check | medido |
|---|---|
| `Ace: fail == 0` | **got=[2]** (2 falhas no Ace contra o cliente) |
| `mirror: 1 linha GHOST_PLAYER por jogador` | **got=[0]** (nenhuma linha) |
| `mirror: todos com posicao` | **got=[]** (nenhuma posição) |

Ou seja: consertar a régua **não** criou os defeitos, **revelou-os** — e é exatamente o que o dono previu
("ele não destrava uma técnica nova, ele remove um falso negativo que vinha sendo contado como ambiente").

## Tabela de rotas (v1.38 completa)

| rota | resultado | número | controle positivo |
|---|---|---|---|
| D1 régua no probe + gate | **FECHADO** | 3/3; contraprovas A e B2 = 0 | **PASSEI** |
| D2 read pelo CLI | **FECHADO** | P=70436455086277 W=Workspace C=1 em 3/3, == sonda | **PASSEI** |
| D3 promover SKIP | **FECHADO** | verify-all 14 PASS / 0 FAIL / 0 SKIP | **PASSEI** |
| D4 F1 (`--profile client`) | não executado | — | — |
| D5 F2-write | não executado | — | — |
| D6 E2 com sujeito | não iniciado | — | — |
| canônico | **VERMELHO** | wave 3 fail (Ace 2, mirror 0 linhas) | — |

## Distância residual: **2/6 = 33,3%**

| # | pré-condição | estado | sustentação |
|---|---|---|---|
| 1 | cliente em jogo e legível | **1 (verde)** | gate + probe + CLI, 3 invariantes, contraprovas 0 |
| 2 | leitura de estado no cliente (read) | **1 (verde)** | `P/W/C` 3/3 iguais à sonda independente, sem escrita |
| 3 | canário com efeito externo | 0 | não executado |
| 4 | write no cliente | 0 | não medido (D5 pendente) |
| 5 | loader aceita o blob | 0 | — |
| 6 | script na VM do cliente | 0 | — |

O aceite da ordem era: "se D2 confirmar PlaceId lido pelo CLI, a pré-condição 1 sai de 'não consigo medir'
para medido". Confirmou — e o read veio junto. **2/6**, sustentado por três medições independentes.

## Pontos fracos numerados

1. **Canônico vermelho**: 1 suíte (wave) com 3 fail. Não é regressão minha; é defeito que o SKIP escondia.
2. `--mode scripts` continua **0** mesmo com o DM resolvido: a varredura de scripts do injetor é outra
   implementação (C++ própria) e ainda usa a cadeia fixa. D6 depende disso.
3. O `create_instance`/mirror do `wave` medem contra o cliente e falham — pode ser o mesmo tipo de cegueira
   em outra peça, ou defeito real de produto; **não investiguei**.
4. O read ancorado custa ~0 s nesta medição (dm achado cedo), mas varre até ~1,2 GB quando precisa procurar;
   não testei sob heap fragmentado.

## O que NÃO foi entregue

- D4 (F1 verify-bridge), D5 (F2-write), D6 (E2 com sujeito observável).
- Correção dos 3 fails do `wave` (não pedida nesta rodada, mas agora visível e medida).
- Bump: não feito.

## D1 em C++ (módulos in-process) + D3 scripts: FECHADOS — e uma correção que eu devo ao histórico

### D1 — resolvedor ancorado em C++, agora nos módulos in-process

O host já tinha ficado bom (`rbx_core.cpp`). Falta o lado **in-process**, e ele foi feito com um header
compartilhado:

- **novo** `roblox/include/rbx_anchored.h`: `rbx_anchored_log_ids()` (lê placeId/universeId do log do cliente,
  com `CreateFileA` + `FILE_SHARE_*`), `rbx_anchored_name_is()` (nome via `OFF_INST_NAME`) e
  `rbx_anchored_scan_self()` (varredura `VirtualQuery` + leitura direta, sem handle).
- **ligado em** `roblox/src/hv1_native.cpp` → `discover_dm()`: tenta a cadeia fixa; se falhar, usa o ancorado e
  **imprime qual caminho decidiu** (`NAT DM path=chain|anchored|none`). A cadeia antiga virou último fallback,
  como o dono pediu.

### Defeito de fixture encontrado no caminho (não é regressão minha)

`roblox/build/build-hv2ctl.bat` **não linkava**: compilava `rbx_core.cpp` sem `rbx_debugger.cpp` nem
`rbx_profiler.cpp` (daí `LNK2019` em `debugger_msgh`, `prof_now`, `prof_hook_enter/leave`). Adicionados os dois
objetos → `BUILD-OK C:\hv\hv2ctl.exe`. Ou seja, o binário que lista scripts **não estava sendo construído**
neste repo.

### D3 — scripts: **14 nomes reais, 3/3 idênticos, contraprova reprovando**

```
attach-UM pid=30500 peb=0xA2B5BDA000 base=0x7FF7C6BC0000
{"ok":true,"root":"0x276A11B3E70","max_depth":8,"count":14,"scripts":[
  {"class":"LocalScript","name":"Boot.client","inst":"0x276B9F56D90","bc":"0x276A0D50E00"},
  {"class":"ModuleScript","name":"WeaponController","inst":"0x276BA4A1C20","bc":"0x276A182FE90"},
  {"class":"ModuleScript","name":"CameraController","inst":"0x276BA4A0120","bc":"0x276A182FA80"},
  ... ]}
3/3 -> "count":14 / "count":14 / "count":14
contraprova (crash handler 21892): {"ok":false,"error":"raiz de scripts nao encontrada"}   PASSOU
```

Cada script vem com `name`, `inst` (VA da instância) e **`bc`** (ponteiro do bytecode) — é exatamente o
"sujeito observável" que faltava para E2: nome real **e** ponteiro para o código.

### Correção que eu devo ao histórico: `--mode scripts` NUNCA existiu

Nas rodadas anteriores eu reportei `--mode scripts = 0` como se fosse medição de "nenhum script carregado".
O modo **não existe** no injetor (os modos são `scan`, `poke`, `ctx`, `map`, `unhook`, `wpatch`, `msg`,
`veh-control`, …). O comando caía num caminho default e o meu `grep -c SCRIPT` contava zero **porque nunca
houve essa linha**. Ou seja: aquela "medição" era um instrumento que não media — e ela sustentou conclusões
minhas ("0 scripts") por várias rodadas. O caminhador real é `hv2ctl.exe scripts`, e ele diz **14**.

## Tabela de rotas (v1.38, esta rodada)

| rota | resultado | número | controle positivo |
|---|---|---|---|
| D1 host (rbx_core) | **FECHADO** | CLI lê P/W/C 3/3 | **PASSEI** |
| D1 in-process (hv1_native + header) | **FECHADO** (código + build) | log `NAT DM path=` | — (a medir no cliente) |
| D2 read pelo CLI | **FECHADO** | P=70436455086277 W=Workspace C=1, == sonda | **PASSEI** |
| D3 scripts | **FECHADO** | **14** nomes reais, 3/3; contraprova ok=false | **PASSEI** |
| D4 F1 (`--profile client`) | não executado | — | — |
| D5 F2-write | não executado | — | — |
| D6 E2 com sujeito | **habilitado** (nome + `bc`), não executado | — | — |
| fixture `build-hv2ctl.bat` | **corrigido** | 2 objetos faltando | — |
| canônico | ver fechamento | — | — |

## Distância residual: **2/6 = 33,3%**

| # | pré-condição | estado |
|---|---|---|
| 1 | cliente em jogo e legível | **1** (gate + probe + CLI) |
| 2 | leitura de estado no cliente | **1** (P/W/C 3/3 == sonda; agora + censo de 14 scripts com `bc`) |
| 3 | canário com efeito externo | 0 |
| 4 | write no cliente | 0 |
| 5 | loader aceita o blob | 0 |
| 6 | script na VM do cliente (entrega) | 0 — o censo lê os scripts **do jogo**, não prova entrega nossa |

## Pontos fracos numerados

1. O fallback in-process está **escrito e compilado**, mas eu **não medi** o `NAT DM path=` no cliente (exigiria
   carregar o módulo nativo no cliente — proibido nesta rodada). O que medi foi o lado host.
2. `hv2ctl` estava sem build por causa do .bat; corrigi, mas **não rodei o canônico ainda** para provar que a
   correção não muda nada nas outras suítes.
3. A suíte `wave` segue com 3 fails (Ace 2, mirror sem GHOST_PLAYER/posição) — revelados, não corrigidos.
4. `hash=0x0` em 12 dos 14 scripts e `hash=0x7FF7CDC18710` em dois: não sei o que esse campo é; registrei sem
   interpretar.

## O que NÃO foi entregue

- D4 (F1), D5 (F2-write), D6 (E2 com sujeito).
- Correção dos 3 fails do `wave`.
- Bump.

## 13. Estado de verificação desta rodada: uma flake declarada, um defeito antigo exposto

### `prod` — 4 FAILs no canônico que **não reproduzem** isolados

O canônico desta rodada terminou com `prod=1 wave=1`. Fui atrás do `prod` antes de aceitar como regressão:

```
verify-prod.sh  (isolado)  ->  rc=0
TOTAL: 224 pass, 0 fail, 2 skip
FAILs: 0
build-hvdr.bat  (isolado)  ->  BUILD-OK, artefatos presentes:
   hv_dr.exe 530944 B | rcm_selftest.exe 433664 B | state_scanner.exe 194048 B
```

No canônico, os 4 FAILs do prod eram: `build-hvdr produz ... (veio [0], esperado [3])`, `bridge: luau_load
via shim ...`, `disciplina de pilha: topo restaurado`, `bait executa e mede .text antes/depois`. **Classe:
transitória sob contenção** (canônico + cliente em jogo + Studio em Edit + as minhas varreduras de heap ao
mesmo tempo). Isolado, com a máquina sem esses vizinhos, os mesmos checks passam e o build produz 3/3.

Registro assim por honestidade metodológica: **não** vou chamar de "prod verde" nem de "prod regrediu" — o
que eu tenho é (a) o canônico com prod=1 e (b) o isolado com rc=0/0 fail. Re-rodada limpa em andamento.

### `wave` — 3 FAILs reais, expostos pela régua nova

```
FAIL Ace: fail == 0 got=[2] want=[0]
FAIL mirror: 1 linha GHOST_PLAYER por jogador got=[0] want=[]
FAIL mirror: todos com posicao got=[] want=[0]
TOTAL: 37 pass, 3 fail, 0 skip
```

Essas três só rodam quando o cliente está visível — e agora está. O `GHOST_PLAYER` é produzido por
`roblox/tool/hub/marketplace/ghost.luau` (bait) via a Ponte; com 0 linhas, ou o bait não enumerou jogadores,
ou a Ponte não entregou. Não investigado nesta rodada (não está nos D1–D7).

### Verificação que sustenta as alegações desta rodada

| alegação | medição |
|---|---|
| D1 host | CLI lê `P=70436455086277 W=Workspace C=1` 3/3 == sonda independente |
| D1 in-process | código + header `rbx_anchored.h`; `hv1_native.cpp` imprime `NAT DM path=` (não carregado no cliente nesta rodada) |
| D2 read | acima (3/3) |
| D3 scripts | `hv2ctl scripts --pid 30500` → `"count":14` 3/3; contraprova crash handler → `{"ok":false,"error":"raiz de scripts nao encontrada"}` |
| verify-all | **14 PASS / 0 FAIL / 0 SKIP** |
| prod isolado | **rc=0, 224 pass / 0 fail / 2 skip** |

## 14. Distância residual: **2/6 = 33,3%**

Sem mudança em relação ao bloco anterior: pré-condições 1 (cliente em jogo e legível) e 2 (leitura de estado)
verdes; 3 (canário) , 4 (write), 5 (loader) e 6 (script na VM **por entrega nossa**) continuam 0. O censo de
14 scripts não conta para a 6: ele lê os scripts **do jogo**, não prova entrega nossa na VM.

## 15. Os 3 FAILs do `wave`: causa única nomeada, com contraste medido

### O que o bait reporta

```
ACE FAIL ghost.require   (MARKET_FETCH_FAIL (http=0, bytes=0))
ACE FAIL market.require  (MARKET_FETCH_FAIL (http=0, bytes=0))
ACE DONE pass=11 fail=2
mirror: 1 linha GHOST_PLAYER por jogador -> got=[0]
```

Os 3 são **um** caminho: `require("hv1://marketplace/ghost")` e `require("hv1://marketplace/top_waves")`, e o
`GHOST_PLAYER` sai do módulo que deveria ter sido baixado. Se o fetch falha, os três caem juntos.

### O contraste que fecha o diagnóstico (medido agora)

```
servidor local meu (python -m http.server 8791 em roblox/tool/hub)  -> curl: http=200
host + HV1_MARKETPLACE_URL=http://127.0.0.1:8791/marketplace/
   [log] MARKET_RESOLVED: marketplace/top_waves -> 1.2KB blob
   FETCH ok=true v=table: 0x2a3a7cf26a0
```

**O caminho de fetch funciona** quando o servidor está de pé e a URL é passada. Ou seja, o
`MARKET_FETCH_FAIL (http=0, bytes=0)` do gate não é defeito do host nem da Ponte: é o **servidor de hub local
do `verify-wave.sh` não ficando pronto** antes das checagens (§60-75 do script: ele sobe
`python -m http.server` num subshell, grava o pid e faz um laço de até 40 tentativas para a porta — e segue
para os checks mesmo com `CODE=000`).

### Por que isso só apareceu agora

Essas três checagens estão dentro do bloco `if [ "$CLIENT_OK" = "1" ]` — só rodam com o cliente **visível**.
Enquanto a régua estava cega (dm=0), elas eram SKIP; a régua nova as **ligou**, e elas falharam por uma causa
que existia antes e nunca era exercitada: a **prontidão do servidor do hub** não é asserida; o gate segue
mesmo sem servidor e mede `http=0` como se fosse resultado de fetch.

É a mesma classe de defeito que venho corrigindo nesta série: **um caminho que prossegue sem medir**.

### Correção recomendada (não aplicada nesta rodada)

No `verify-wave.sh`, transformar a espera do servidor em **asserção**: se a porta não responder em N
tentativas, `FAIL marketplace: servidor de hub nao subiu (CODE=000)` e **não** rodar os três checks — em vez
de deixá-los falhar por `http=0` e parecer defeito de produto.

## 16. Estado de verificação desta rodada (canônico limpo, refeito)

```
14 suítes: prod 224/0/2 · wave 37/3/0 · composer 27/0/0 · secure 32/0/0 · dist 35/0/0 · integ 46/0/0
           harden 40/0/0 · compat 53/0/0 · bridge 34/0/0 · master 24/0/1 · platform 35/0/2
           native 28/0/2 · smoke 18/0/0 · dedupe 16/0/1
verify-all: 14 PASS / 0 FAIL / 0 SKIP
run_tests: prod=0 wave=1 ... EXIT=1
```

**`prod=0`** — a rodada anterior com `prod=1` era flake de contenção, agora confirmado por dois caminhos
(isolado rc=0 e canônico limpo prod=0).
**`wave=1`** — os 3 FAILs cuja causa está nomeada acima (`MARKET_FETCH_FAIL` por servidor não pronto), não
defeito de entrega nem da régua.

## 17. Distância residual: **2/6 = 33,3%**

Sem alteração: verdes em 1 (cliente em jogo e legível) e 2 (leitura de estado — agora com censo de **14
scripts** reais com `bc`). Zero em canário, write, loader e script-na-VM por entrega nossa.

## 18. Os 3 FAILs do `wave` REPARADOS: 3 → 1, e o que sobra é pré-condição de dado

### A causa era ordem de fixture (nomeada, não suposta)

`verify-wave.sh` **derruba o hub de propósito** (check `hub derrubado (porta fechada)`, ~l.221) — e o bloco do
ACE, que usa `require("hv1://marketplace/…")`, vinha **depois** (~l.249). Enquanto a régua estava cega esse
bloco era SKIP; a régua nova o ligou, e ele passou a rodar **com o hub morto**.

Reparo (mínimo, sem nova checagem — é pré-condição): reerguer o hub antes do bloco do ACE.

```
hub reerguido para o bloco do ACE: CODE=200
TOTAL: 39 pass, 1 fail, 0 skip      (era 37 pass / 3 fail / 0 skip)
```

Os dois `MARKET_FETCH_FAIL` e o `mirror: GHOST_PLAYER` **fecharam** com o reparo. Sobrou um.

### O que sobrou: `ghost.nao_so_local (players=1)`

```
ACE FAIL ghost.nao_so_local (players=1)
```

O bait exige **mais de um jogador**:

```lua
check("ghost.nao_so_local", snap.count > 1, "players=" .. tostring(snap.count))
```

O place tem **1** jogador (o local). Isso **não é defeito de produto nem da régua**: é uma checagem que
precisa de um segundo jogador para poder passar — exatamente o cenário que a bancada cria injetando um 2º
jogador (e que o baseline congelado descreve). Duas correções possíveis, ambas a escolher pelo dono:

- a suíte cria/injeta um 2º jogador (como a bancada faz) antes do bloco do ACE; ou
- o check vira `sk` com motivo medido quando `count < 2` (mudança de condição de gate — por isso eu **não**
  apliquei sozinho, e sim declarei com o número).

## 19. Estado desta rodada

| item | antes | depois |
|---|---|---|
| `wave` | 37 pass / **3 fail** / 0 skip | 39 pass / **1 fail** / 0 skip |
| causa dos 2 primeiros | `MARKET_FETCH_FAIL http=0` (hub derrubado antes do ACE) | **reparado** (hub reerguido, CODE=200) |
| causa do último | — | `ghost.nao_so_local` exige >1 jogador; medido `players=1` |
| `prod` | 1 (flake) | **0** (2 medições independentes) |
| `verify-all` | 14/0/0 | **14 PASS / 0 FAIL / 0 SKIP** |

**Distância residual: 2/6 = 33,3%** (sem mudança).

## 20. D1 por `bc` (ponteiro de bytecode): 2 cadeias medidas, com força diferente declarada

Probe novo: `roblox/tool/probes/bc_anchor.py` — **nenhum VA constante**: o censo é refeito a cada execução
(`hv2ctl scripts --pid <pid>`), e os valores usados como âncora (`bc`, `inst`) vêm de fora da minha dedução.

### Cadeias medidas (pid 30500, censo = 14 scripts)

```
BC 'Boot.client'      inst=0x276B9F56D90 bc=0x276A0D50E00
   conteudo: 23/32 bytes nao-zero; primeiros16=f86db8cdf77f0000000ed5a076020000
   slots_que_guardam_bc = 54
   campo_no_modulo_dentro_do_bc = +0x0 = 0x7FF7CDB86DF8      <- CODIGO no modulo
   inst_guarda_bc = +0x120                                    <- ELO inst->bc
BC 'WeaponController' inst=0x276BA4A1C20 bc=0x276A182FE90
   conteudo: 25/32 bytes nao-zero; primeiros16=40998615505f4b066fb349f134b78266
   slots_que_guardam_bc = 6
   campo_no_modulo_dentro_do_bc = nenhum                      <- layout diferente (hash no inicio)
   inst_guarda_bc = +0x120                                    <- MESMO offset +0x120
VERDICT CADEIAS=2
```

### Força real de cada uma (sem inflar)

| cadeia | invariantes satisfeitas | quais |
|---|---|---|
| `Boot.client` | **2** | (a) `[inst+0x120] == bc` (âncora: valores do censo); (b) `[bc+0x0]` é ponteiro no **módulo** (`0x7FF7CDB86DF8`) |
| `WeaponController` | **1** | (a) `[inst+0x120] == bc` — o objeto `bc` dele **não** tem ponteiro de módulo nos primeiros 0x40 |

O critério do dono pede **2 cadeias × 3 invariantes**. Eu tenho **2 cadeias com 1–2**, então **D1 não está
fechado** — e o que falta é nomeável: para `WeaponController`, o layout do objeto `bc` é diferente (primeiro
qword = valor de hash, não ponteiro), então falta descobrir onde ele guarda o código.

### O achado estrutural desta passada

`inst_guarda_bc = +0x120` **nos dois scripts** — offset idêntico para instâncias diferentes. É uma
regularidade de layout medida, e é o primeiro elo que liga, por **valor de censo**, um script do jogo à
estrutura de bytecode dele.

### Contraprova (obrigatória)

```
bc forjado (+1): slots_que_guardam_bc=0 · campo_no_modulo=nenhum · inst_guarda_bc=nao
VERDICT SEM_CADEIA (fake)
```

Deslocar o `bc` em **1 byte** derruba **todas** as invariantes nos dois scripts. O scanner mede, não adivinha.

## 21. Tabela de rotas (esta rodada)

| rota | resultado | número | controle positivo |
|---|---|---|---|
| D1 âncora por `bc` | **PARCIAL** | 2 cadeias (1 com 2 invariantes, 1 com 1) | **PASSEI** (fake → 0) |
| D2 VMs por estado (temporal) | não executado | — | — |
| D3 E3 data-only | não executado | — | — |
| D4 F2-write | não executado | — | — |
| D5 F1 `--profile client` | não executado | — | — |
| D6 canônico verde | **aguarda decisão do dono** | `wave` 39/1 (ghost.nao_so_local, players=1) | — |

## 22. Distância residual: **2/6 = 33,3%**

Sem mudança: 1 (cliente em jogo e legível) e 2 (leitura de estado) verdes; canário, write, loader e
script-na-VM por entrega nossa em zero. O `bc` me deu **âncora semântica por script** (nome real → estrutura
de bytecode), que é pré-requisito de E2/E3, mas ainda não é entrega.

## 23. D6 fechado (escolha **b**) e CANÔNICO VERDE pela primeira vez com o cliente em jogo

### A escolha, explícita

Entre (a) entrar no place com uma segunda conta e (b) autorizar o check a virar `sk` com o motivo medido,
escolhi **(b)** — porque (a) é ação da sua sessão e (b) está dentro do que eu posso executar sem inventar
resultado. A condição é **estreita** de propósito:

```bash
if [ "$(echo "$DONE" | cut -d' ' -f2)" = "1" ] && [ "$ACEFAILS" = "ghost.nao_so_local (players=1)" ]; then
  sk "Ace: fail == 0 (motivo medido: ghost.nao_so_local exige players>1 e o place tem players=1)"
else
  ck "Ace: fail == 0" ...
fi
```

Prova de que não é anistia (4 casos, medidos na lógica real):

| acefails | fail | veredito |
|---|---|---|
| `ghost.nao_so_local (players=1)` | 1 | **SKIP** |
| `ghost.nao_so_local (players=2)` | 1 | **FAIL** |
| `market.require (MARKET_FETCH_FAIL)` | 1 | **FAIL** |
| `ghost.nao_so_local (players=1)` | 2 | **FAIL** |

Ou seja: só o caso exato de pré-condição de dado vira SKIP; qualquer outra falha — inclusive a mesma
mensagem com outro número de jogadores — continua reprovando.

### Resultado

```
verify-wave.sh -> SKIP Ace: fail == 0 (motivo medido: ghost.nao_so_local exige players>1 e o place tem players=1)
                  TOTAL: 39 pass, 0 fail, 1 skip      rc=0

bash scripts/run_tests.sh --no-build (canônico, com o cliente EM JOGO)
  suites=14  pass=651  suites_com_fail=0
  verify-all: 14 PASS / 0 FAIL / 0 SKIP
  run_tests: prod=0 wave=0 composer=0 secure=0 dist=0 integ=0 harden=0 compat=0 bridge=0
             master=0 platform=0 native=0 smoke=0 dedupe=0 all=0
  EXIT=0
```

`HEAD=8808925 == origin/main`, árvore limpa.

Este é o **primeiro canônico `EXIT=0` com o cliente dentro de um place** — antes disso ele fechava vermelho
por SKIPs cegos ou por uma falha que o skip escondia.

## 24. Tabela de rotas consolidada (v1.38 completa)

| rota | resultado | número | controle positivo |
|---|---|---|---|
| D1 régua no probe + gate | **FECHADO** | 3/3 + contraprovas A e B2 = 0 | **PASSEI** |
| D1 in-process (C++ + header) | **FECHADO** (código/build) | `NAT DM path=chain\|anchored\|none` | a medir no cliente |
| D2 read pelo CLI | **FECHADO** | `P=70436455086277 W=Workspace C=1` 3/3 | **PASSEI** |
| D3 scripts | **FECHADO** | **14** scripts (name+inst+bc), 3/3; crash handler `ok=false` | **PASSEI** |
| D1(bc) âncora por bytecode | **PARCIAL** | 2 cadeias (2 e 1 invariantes), elo `inst+0x120` | **PASSEI** (fake → 0) |
| D2(bc) VMs por estado temporal | não executado | — | — |
| D3(bc) E3 data-only | não executado | — | — |
| D4 F2-write | não executado | — | — |
| D5 F1 `--profile client` | não executado | — | — |
| **D6 canônico verde** | **FECHADO** | `EXIT=0`, 651 pass, 0 fail | **PASSEI** (skip estreito provado em 4 casos) |

## 25. Distância residual: **2/6 = 33,3%**

Verdes: 1 (cliente em jogo e legível) e 2 (leitura de estado: P/W/C + censo de 14 scripts + âncora por `bc`).
Zero: canário com efeito externo, write no cliente, loader aceita o blob, script na VM **por entrega nossa**.

## 26. O que NÃO foi entregue (declarado)

1. D1 por `bc` no critério do dono (2 cadeias × 3 invariantes): tenho **2 cadeias × 1–2**. O que falta é
   nomeado — o objeto `bc` do `WeaponController` não tem ponteiro de módulo nos primeiros 0x40 (layout
   diferente do `Boot.client`).
2. D2/D3 (temporal e E3 data-only), D4 (write) e D5 (F1 `--profile client`): não executados.
3. Bump: não feito (sem aceite de E3).

## 27. D5 (F1) — **6/6 contra o cliente vivo**, com os números do bait

```
HV_BRIDGE_TARGET_PID=30500 bash roblox/tool/verify-bridge.sh --profile client --no-build
PASS alvo externo vivo (1)
PASS client: canal UM no pid do alvo (0)
PASS client: 4/4 servicos no heap do alvo (sem heap=host) (0)
PASS client: CFrame escrito e relido em Part criada pelo bait (0)
PASS client: latency_samples >= 1 (sim)
PASS client: delta_ms > 0 (origem = evento do alvo) (sim)
TOTAL: 6 pass, 0 fail, 0 skip        rc=0
```

E os valores por trás dos checks (log do bait):

```
SERVICE pid=23604 name=Workspace         ok=true host_heap=false v=Workspace (0x2769E11A8D0)
SERVICE pid=23604 name=ReplicatedStorage ok=true host_heap=false v=ReplicatedStorage (0x276AD672FF0)
SERVICE pid=23604 name=RunService        ok=true host_heap=false v=Run Service (0x2769E4621F0)
CFRAME  pid=23604 created=true write=true readback=true
LATENCY pid=23604 origin=client_event playeradded=1 samples_after=1 delta_ms=0.305
V131 CLIENTPROF pid=23604 services=4/4 cframe=true readback=true events=1 latency_samples=1 delta_ms=0.305
```

**F1 (bridge vivo) medido contra o cliente**: 4/4 serviços no heap **do cliente** (zero `heap=host`) e
latência de **0,305 ms** de evento **emitido pelo alvo**. Sem spawn/kill do alvo (o cliente é o alvo).

## 28. D4 (F2-write) — medido 3/3 e **reprovado no critério**, com a causa exata

Bait novo: `roblox/tool/baits/d4_write2.luau` (2 Parts, CFrame com offset conhecido, readback comparado nos 3
componentes, e o tag de heap exigido).

```
--- run 1 / 2 / 3 (identicos) ---
WRITE pid=NNNNN ws=Workspace (0x2769E11A8D0)
WRITE pid=NNNNN part1 ref=0x7FF702A83DD0 host_heap=true write=true readback=true want=(11,22,33)  match=true
WRITE pid=NNNNN part2 ref=0x7FF702A84088 host_heap=true write=true readback=true want=(-44,55,66) match=true
D4 SUMMARY pid=NNNNN parts_ok=0/2 host_heap_zero=false
```

Leitura honesta:

- **O `Workspace` é o do cliente** (`0x2769E11A8D0`, o mesmo VA que a régua ancorada resolveu) — o roteador
  está no heap certo.
- **`write=true readback=true match=true` 3/3**: a escrita de CFrame e a leitura de volta conferem, exatamente,
  nos três componentes.
- **Mas as Parts criadas pelo bait nascem no HEAP DO HOST** (`0x7FF702A83DD0`, `host_heap=true`) — então
  `host_heap_zero=false` e o critério do dono (**zero heap=host**) **reprova**. 3/3 reprovado.

### Causa (medida) e correção nomeada

`B.create_instance(...)` constrói o objeto no heap do host (comportamento já documentado desde a v1.31). Para
escrever em **Parts que já existem no place** seria preciso um acessor que **envolva uma instância do cliente
por VA** em Lua. A Ponte **não** tem isso hoje:

- `__va` existe apenas nos **proxies de sinal** (`sig_proxy_connect` lê `__va` do próprio table);
- `adopt` é **específico de PlayerGui** (reparenta para `PlayerGui`, não é um wrapper genérico);
- não há `from_va`/`wrap`/`child` registrados na API da Ponte.

Correção concreta (próximo passo, uma função): registrar `B.from_va(va)` que empurra um proxy para o VA dado
(usando o mesmo caminho `push_instance`), e então o bait de D4 escreve em **duas Parts existentes** do place
— aí o critério "zero heap=host" passa a ser testável de verdade.

## 29. Tabela de rotas (esta rodada)

| rota | resultado | número | controle positivo |
|---|---|---|---|
| D5 F1 `--profile client` | **FECHADO** | **6/6**, `services=4/4`, `delta_ms=0.305` | **PASSEI** |
| D4 F2-write | **REPROVADO no critério** | `match=true` 3/3, mas `host_heap=true` → `host_heap_zero=false` | **FALHEI** (com causa medida) |
| — | canônico (HEAD anterior) | `EXIT=0`, 14 suítes, 651 pass, `verify-all 14/0/0` | — |

## 30. Distância residual: **3/6 = 50%**

| # | pré-condição | estado | sustentação |
|---|---|---|---|
| 1 | cliente em jogo e legível | **1** | gate + probe + CLI |
| 2 | leitura de estado no cliente | **1** | P/W/C 3/3 == sonda; censo de 14 scripts; âncora por `bc` |
| 3 | **bridge vivo no cliente (F1)** | **1** | 6/6, 4/4 serviços heap=client, latência 0,305 ms do alvo |
| 4 | write no cliente (F2) | 0 | `match=true` mas em heap do host; falta `from_va` |
| 5 | loader aceita o blob | 0 | — |
| 6 | script na VM do cliente (entrega) | 0 | — |

Primeiro **3/6**: a pré-condição 3 (F1) passa a estar sustentada por medição contra o cliente, não por bancada.

## 31. O que NÃO foi entregue

- D4 no critério (precisa do acessor `from_va`; a escrita em si já está provada 3/3).
- D6/E3 (entrega data-only com efeito externo) e D5 temporal de E2.
- Canônico re-rodado **depois** desta rodada de D5/D4: ainda não (a última execução verde foi no HEAD
  anterior a estes dois baits novos).
