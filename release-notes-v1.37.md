# HV-1 v1.37 — Laboratório: Studio analisado, e a resposta medida à pergunta "Studio serve como o cliente?"

**Sem bump.** Rodada de reconhecimento do ambiente novo (Studio com `mmo2` em Play), com números.

## 1. O que está vivo agora (medido)

```
RobloxStudioBeta.exe    pid=29920   3.064 MB RSS
RobloxCrashHandler.exe  pid=21892
RobloxPlayerBeta.exe    AUSENTE  (Gate 0 = 2 = fechado)
```

**O playtest do Studio NÃO cria um processo `RobloxPlayerBeta.exe`** — medido: só Studio e o crash handler.
Consequência direta: nenhum dos meus gates de cliente (`client_ready.sh`, `aob_live.py`, o injetor com os
offsets do cliente) tem a quem se anexar enquanto o alvo for Studio.

## 2. Studio × Player — comparativo medido

| item | Studio | Player |
|---|---|---|
| executável | `RobloxStudioBeta.exe` base `0x7FF605390000` size `0xE032000` = **234 MB** | `RobloxPlayerBeta.exe` base `0x7FF7C6BC0000` size `0x9368000` = **154 MB** |
| meu probe de DataModel (`aob_live.py`) | **falha**: `{"ok":false,"error":"modulo nao encontrado","wanted":"RobloxPlayerBeta.exe"}` | funciona quando há place |
| chamada de playtest cria processo do cliente | **não** (medido) | n/a |
| RVAs que eu já localizei (função de erro `0x2584460`) | binário diferente → **não transferem** | válidos (medido e estável entre sessões) |
| nomes de script legíveis | **sim**, pelo canal sancionado: StudioMCP peer **Server** | só com place carregado |

## 3. Resposta conhecida (o que o laboratório tem)

Via StudioMCP (peer Server, modo Play), o censo de scripts do `mmo2` — 30+ entradas com nome e tamanho:

```
Script|Workspace.Massachusetz_pt.Health|703
LocalScript|Workspace.Massachusetz_pt.Animate|28802
LocalScript|Players.Massachusetz_pt.PlayerGui.Freecam.FreecamScript|66415
LocalScript|StarterPlayer.StarterPlayerScripts.Boot.client|3308
ModuleScript|StarterPlayer.StarterPlayerScripts.Render.CameraController|8756
ModuleScript|StarterPlayer.StarterPlayerScripts.Render.CharacterAnimator|6371
ModuleScript|StarterPlayer.StarterPlayerScripts.Net.ClientNet|2490
ModuleScript|StarterPlayer.StarterPlayerScripts.Prediction.ClientPrediction|5281
ModuleScript|StarterPlayer.StarterPlayerScripts.Combat.WeaponController|10419
...
```

Isso é o "resposta conhecida" que o laboratório precisava: eu sei o **nome** e o **tamanho** de cada script.

## 4. Mas os nomes NÃO aparecem no heap como string do Luau (medido)

Procurei as duas formas, em **60.018 páginas (234 MB)** do heap do Studio:

| forma buscada | ocorrências "blob" | ocorrências como `TString` (NUL-delimitado + cabeçalho não-ASCII) |
|---|---|---|
| `WeaponController` | 29 | **0** |
| `Boot` | 436 | **0** |
| `FreecamScript` | 5 | **0** |
| `CharacterAnimator` | 5 | **0** |
| `ClientPrediction` | 5 | **0** |
| `@StarterPlayerScripts`, `@Boot`, `@WeaponController`, … | — | **0** |

Detalhe que evita eu me enganar: as 29 ocorrências de `WeaponController` têm contexto
`...PlayerScripts.Combat.WeaponController|10419\nModul...` — é o **buffer da minha própria resposta do
StudioMCP**, não dado da VM. O teste de cabeçalho (`[texto−0x10]` não-ASCII) é justamente o que separa as
duas coisas, e ele diz: **nenhuma é `TString` da VM nesta janela**.

## 5. Resposta à pergunta do dono

**Sim, Studio é materialmente diferente — e técnicas validadas no Studio não substituem a verificação no
cliente.** Três razões, todas medidas:

1. **Binário diferente** (234 MB × 154 MB, outro nome de módulo): todo RVA/offset que eu obtenha no Studio é
   inútil no Player, e vice-versa. O que transfere é só o **layout estrutural do Luau** (cabeçalho de
   `TString` = 0x10, tabela de strings, `lua_State`), que é o mesmo engine.
2. **O playtest não cria processo de cliente** — então não há "cliente" para os gates medirem.
3. **Os nomes de script não estão como `TString` na janela varrida**, nem na forma curta nem na forma
   `@caminho`. O canal que lê nomes é o StudioMCP (sancionado), não a memória.

**Recomendação**: **publique o jogo no cliente normal.** É lá que (a) os gates que eu já validei existem,
(b) o `RobloxPlayerBeta.exe` aparece como processo, (c) o `--mode scripts` deixa de ser 0, e (d) a invariante
"nome de script real" passa a ter sujeito — exatamente os 4 itens que estão travados em 0/6.

O que eu entrego assim que o cliente estiver no place, em ordem: `client_ready.sh` (Gate 0), `--mode scripts`
(contagem + nomes), `aob_live.py dm` (PlaceId real), depois os 3 checks do `verify-all` e o `--profile client`
do `verify-bridge`.

## 6. O que NÃO foi entregue

- Nenhuma invariante nova fechada: o laboratório deu **resposta conhecida** (nomes de script) mas os nomes
  **não** foram localizáveis no heap pelas duas formas testadas.
- R1/R2 de E2 continuam como estavam (INSTRUMENTO_INVALIDO / não executada).
- Varredura limitada a 234 MB dos ~3,4 GB de heap do Studio (7%).

## Distância residual

**0/6 = 100%.** O ambiente mudou (Studio em Play), mas nenhuma das 6 pré-condições depende do Studio: 4 delas
exigem o **cliente** no place, e as 2 de engenharia seguem sem invariante validada.

## 7. O cliente ENTROU no place — e o meu Gate 0 é que está errado (medido)

### Evidência independente (o log do próprio cliente)

```
log: 0.748.0.7481526_20261120T041900Z_Player_E5BEC_last.log
2026-11-20T04:19:04 [FLog::GameJoinLoadTime] placeid:70436455086277, join_time:3.48095022...
2026-11-20T04:19:04 [FLog::Network] Replicator created for player 128.116.86.33|54243
2026-11-20T04:21:05 [FLog::CreatorOutput] [WeaponController] SolicitacaoAtaque -> hit 1 dir -0.622...
2026-11-20T04:21:06 [FLog::CreatorOutput] [WeaponController] SolicitacaoAtaque -> hit 2 dir -0.625...
2026-11-20T04:21:06 [FLog::CreatorOutput] [WeaponController] SolicitacaoAtaque -> hit 3 dir ...
21 linhas CreatorOutput no total
```

O cliente está no place `70436455086277` **e o jogo está rodando** (o `WeaponController` que aparece no censo
do Studio está imprimindo em tempo real).

### E os meus instrumentos dizem o contrário

```
client_ready.sh 3 10            -> rc=1  MENU_OU_LOADING (pid=30500 dm=0, place_id=None)
aob_live.py 30500 dm            -> {"ok": false, "datamodel": 0, "regions": 1513, "readable_bytes": 73265152}
injector --pid 30500 --mode scripts -> 0 entradas de SCRIPT
```

**Três instrumentos meus reprovam um cliente que está visivelmente em jogo.** Isso reclassifica a leitura
das rodadas anteriores: o "0/6" incluía uma pré-condição que eu estava julgando com régua quebrada.

### A causa, medida

`aob_live.py` resolve o DataModel por cadeia fixa: `fake = *(base + 0x8F8E968)` e `dm = *(fake + 0x1F8)`.
Medido neste build: `fake` devolve `0xB15E…` — valor implausível como ponteiro. Os offsets **do DataModel**
seguem válidos, o que quebrou foi o ponteiro estático:

```
DMP pid=30500 placeId=70436455086277 ... 
DMP pid=30500   dm=0x2769E43DAC0 placeid=70436455086277 gameid=10774946977 workspace=0x2769E11A8D0
```

`[dm+0x1A0]` = placeId correto e `[dm+0x198]` = universeId `10774946977`, coerente entre ocorrências — ou seja
**os offsets estão certos e a cadeia fixa está errada**. E **nada aponta para esse `dm`** (0 referências em
toda a varredura), então o caminho estático antigo mudou de forma neste build.

### E o meu resolvedor novo também não vale: controle negativo FALHOU

```
placeId FALSO (12345)  -> DMP VERDICT DM_VALIDADO n=53
placeId REAL           -> DMP VERDICT DM_VALIDADO n=268
```

O critério é **circular**: eu derivo `dm = ocorrência − 0x1A0` e depois "confirmo" lendo `[dm+0x1A0]`, que é a
própria ocorrência. O único filtro real era `gameid != 0`, quase sempre verdade. **53 candidatos com alvo
falso = instrumento inválido** (a mesma regra que o dono fixou). O que sobra de útil desse scan é a
confirmação de que os offsets do DataModel estão vivos.

## 8. Tabela de rotas (v1.37)

| rota | resultado | número | controle positivo |
|---|---|---|---|
| Studio como laboratório | **não substitui o cliente** (binário 234 MB × 154 MB; playtest não cria processo de cliente) | — | n/a |
| Gate 0 no cliente **em jogo** | **rc=1 (falso)** | log diz placeid 70436455086277 + 21 CreatorOutput | **FALHEI** |
| `aob_live.py dm` | **0 (falso)** | `fake=0xB15E…` implausível | **FALHEI** |
| `--mode scripts` | **0 (falso)** | 0 entradas com o jogo rodando | **FALHEI** |
| DM por âncora no placeId | offsets do DM válidos, cadeia fixa morta | dm=0x2769E43DAC0, gameid=10774946977, workspace=0x2769E11A8D0 | **FALHEI** (controle negativo deu 53) |

## 9. O que NÃO foi entregue

- Nenhuma pré-condição fechada nesta rodada: os três instrumentos que decidem a pré-condição 1 estão
  reprovando um cliente que está em jogo.
- O resolvedor ancorado **não** foi corrigido para ser não-circular (falta exigir universeId conhecido **e**
  ler o nome do `workspace` como "Workspace").

## 10. Distância residual (reclassificada, com honestidade)

**0/6 = 100% continua**, mas com uma mudança de leitura importante: a pré-condição 1 **não é 0 porque o
cliente está em menu** — é 0 porque **eu não consigo medir** que ele está em jogo. A diferença é grande e
muda o próximo passo: antes de qualquer E2/E3, tenho de consertar a régua.

## 11. Próximo passo (não executado)

Corrigir o resolvedor com critério **não circular**: exigir `[dm+0x198] == universeId conhecido` (o log/console
dá o universeId) **e** `[dm+0x168]` apontando para um objeto cujo campo de nome leia `Workspace` — duas
validações cujos valores eu não derivei do próprio acerto. Só então o Gate 0 pode voltar a decidir.

## 12. A régua consertada: DataModel resolvido por 3 invariantes com fontes INDEPENDENTES

### As respostas conhecidas vieram de fora (Studio MCP, peer Edit)

```
PlaceId=70436455086277 GameId=10774946977 Workspace=Workspace Parts=4
```

E o `GameId` **bate** com o que eu havia lido da memória do cliente (`[dm+0x198] = 10774946977`) — cruzamento
entre duas fontes que não se conhecem.

### O critério não circular

O erro anterior era derivar o esperado do próprio acerto (por isso 53 candidatos com placeId falso). Agora:

| # | invariante | fonte do valor esperado |
|---|---|---|
| 1 | `[dm+0x1A0] == 70436455086277` (placeId) | **log do cliente** (`GameJoinLoadTime`) |
| 2 | `[dm+0x198] == 10774946977` (gameId) | **Studio MCP** (`game.GameId`) |
| 3 | `[dm+0x168]` é instância cujo nome lê `Workspace` | **Studio MCP** (`tostring(game.Workspace)`) |

### Resultado

```
NEGATIVO (placeId falso 12345, gameId real) -> ocorrencias=59 candidatos_validos=0  VERDICT SEM_DM  (PASSOU)
REAL     (placeId+gameId das fontes externas) -> candidatos_validos=3               (era 268)
  dm=0x2769E10D1B0 workspace=0xF              -> degenerado
  dm=0x2769E43DAC0 workspace=0x2769E11A8D0    -> nome_ptr='Workspace'  <-- O DataModel
  dm=0x2769EE83C58 workspace=0x0              -> degenerado
```

**Um único DataModel sobrevive às 3 invariantes**, com o nome do Workspace lido por conteúdo (`'Workspace'`,
via `OFF_INST_NAME = 0x68 -> ponteiro -> bloco com tamanho u32`).

### O que isso desbloqueia

A pré-condição 1 deixou de ser "não consigo medir": existe agora um caminho **validado e não circular** para
dizer "o cliente está no place X" — placeId do log, gameId do Studio, nome do Workspace da memória. O
`client_ready.sh` e o `aob_live.py` ainda usam a cadeia fixa morta (`base+0x8F8E968`), então **a régua está
consertada na bancada, mas ainda não está ligada no gate** — isso é o próximo passo, e é uma linha de
fixture, não uma descoberta.

### Números desta rodada

| medida | valor |
|---|---|
| offsets do DataModel | vivos (`+0x1A0` placeId, `+0x198` gameId, `+0x168` workspace) |
| cadeia fixa antiga | **morta** (`*(base+0x8F8E968)` → `0xB15E…`, implausível) |
| candidatos, critério circular | 268 (e 53 com alvo falso) → **inválido** |
| candidatos, critério com 2 âncoras externas | **3** |
| candidatos, com nome do Workspace | **1** |
| controle negativo | **0** (PASSOU) |

### Distância residual

A pré-condição 1 passa a ter **evidência positiva e validada** de que o cliente está no place
(`placeid 70436455086277`, `universeid 10774946977`, Workspace lido por nome). Mas o **aceite da rodada**
continua sendo do dono: o gate oficial ainda mede com a régua velha. Declaro **0/6 fechadas** e a
pré-condição 1 como **"verde na bancada, pendente de fiação no gate"** — não como entregue.
