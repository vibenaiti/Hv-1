# Achados ao vivo — C1 (storage-hunters) e validacao do projeto Wave `Projects/123`

Data: 2026-11-14 · executor HV-2 2.7.0 · canal **user-mode** (sem driver) · cliente PID 7232.
Metodo: probes Lua no painel vivo (`roblox/tool/probes/`), leitura do log pelo pipe `hv2ctl uis`.

---

## 1. C1 — `storage-hunters-open-world.lua` -> `loadstring:1: missing argument #1`

### Cadeia de evidencias (todas medidas ao vivo)

| passo | probe | resultado |
|---|---|---|
| 1 | `c1_tonumber_trace` (envolve `tonumber`) | 12 chamadas com 1 arg (`"1"`), a **13a com 0 args** -> dispara a mensagem |
| 2 | `c1_prod` (registra aridade de retorno de 215 funcoes) | em 383.136 chamadas, **nenhuma** devolveu 0 valores no fim do historico antes do ZEROARG |
| 3 | `c1_prod2` (pilha "em voo" + historico) | pilha em voo **vazia** (nenhuma instancia/metodo envolvida); unicas 0-retorno = `unpack` |
| 4 | `c1_prod3` (traco entrada/saida) | sequencia: `unpack nargs=1` -> **`-> 0 ret`** -> `tostring(1 arg)` -> `tonumber()` zerado |
| 5 | `c1_unpack` (captura a tabela) | `arg=table len=0 keys[0]=` — a tabela e **completamente vazia**; 4 ocorrencias; unico produtor de 0 valores |

### Conclusao (fato vs inferencia)

- **FATO**: a mensagem vem de `tonumber()` chamado com **zero** argumentos, e o unico produtor de
  zero valores em toda a execucao e `unpack(<tabela vazia>)`.
- **FATO**: a origem da mensagem crua (`missing argument #N`, sem nome) e so `luaL_checkany`
  (`C:\hv\luau\VM\src\laux.cpp`); `lbaselib.cpp` usa `luaL_checkany(L,1)` no `tonumber`.
- **INFERENCIA (melhor sustentada)**: a tabela vazia foi montada pelo payload a partir de dados de
  jogo que **nos nao devolvemos** — o produtor dos valores nao aparece nos 383 mil registros porque
  nao e uma funcao de biblioteca envolvivel (metodo de instancia/userdata, ou funcao interna do
  payload). Mesma familia do C2 (`nil` onde o cliente devolve instancia).
- **LIMITE**: o payload e monolitico (1 linha); `debug.info` devolve `loadstring:1` em todos os
  frames internos, entao a linha do call-site nao existe para nomear. Esgotado o metodo Lua.

### Proximo passo para fechar

Instrumentar o `__index` de Instance **no lado C** (o caminho `HV2_TRACE_INST=1` ja existe) e
registrar, por metodo, a aridade devolvida; rodar o payload com isso ligado: o produtor dos
valores ausentes aparece nomeado. Alternativa: comparar com o Wave rodando o mesmo payload.

---

## 2. Projeto real que rodava no Wave — `C:\Users\Administrator\AppData\Local\Wave\Projects\123`

### O que e

- `wave.project.json`: `Entry: src/main.luau`, `Bundle: true`, `Dense: false`,
  `RemoveTypes: false`, `RenameVariables: false`.
- Fonte: 9 modulos `src/*.luau` (`main`, `dps`, `combate`, `farm`, `visuals`, `ui`, `network`,
  `debug`, `script`), com `require("./x")` e `--!strict` + `export type`.
- Artefato que o **Wave executou**: `.wave/build/main.luau` (57.215 B, bundle darklua, tipos
  preservados).

### Resultado no nosso executor (execfile do bundle)

```
chunk:1070: attempt to call missing method 'GetTagged' of Instance
```

- O bundle **executou 1070 linhas** (UI, tipos, `TweenService`, `UserInputService`,
  `InputChanged:Connect`, `math.clamp`, `UDim2`) antes de parar.
- Linha 1070: `for _, oldInstance in CollectionService:GetTagged(UI_TAG) do`
  (`game:GetService("CollectionService")`; `UI_TAG = "Glorybound_Premium_Unique_UI_Tag"`).
- Linha 1076 (a **proxima**): `Instance.new("ScreenGui")` — a fronteira de desenho.

### Leitura

1. `CollectionService:GetTagged(tag)` e API **real do cliente** e e **somente leitura**:
   implementavel fora de processo em principio (exige o offset do container de tags no DataModel,
   que hoje nao temos — `include/rbx_offsets.h` nao tem `OFF_CS_*`). Nao foi implementado para
   nao entregar stub que mente.
2. Este projeto morre na fronteira de desenho **duas linhas depois** de `GetTagged`
   (`Instance.new`), ou seja: mesmo implementando `GetTagged`, ele nao roda ate o fim sem
   in-process. Serve como **alvo de regressao** (o erro tem nome e linha exatos).
3. Valor imediato: e a primeira referencia **legivel** (fonte + bundle) de um script que rodava
   no Wave — permite comparar comportamento sem depender de payload ofuscado.

### Proximo passo

Implementar `CollectionService:GetTagged` de forma honesta exige o offset do container (dump
`RbxDumperV2` para o build atual). Enquanto isso, o bundle vira entrada de corpus com veredito
`MISSING GetTagged` (nomeado) em vez de "erro sem causa".


---

## 3. Fechamento (cliente vivo no Storage Hunters, 2026-11-14 10:5x)

Cliente: RobloxPlayerBeta PID 5952, place 98800969324557 (Storage Hunters), 12 players,
LocalPlayer Massachusetz_pt, ReplicatedStorage com 118 filhos — canal user-mode, sem driver.

### 3.1 O C1 era um aborto, nao o bloqueio real

Probe `tolerant_ton` (so o probe): `tonumber()` com 0 args passa a devolver `nil`.

```
[[K]] tonumber() com 0 args tolerado (#1)
[gap] game:GetObjects(rbxassetid://10804731440) indisponivel: requer instanciacao de asset no cliente
[[K]] ok=false err=loadstring:756: game:GetObjects indisponivel neste desenho (in-process)
```

**FATO**: com aquele ponto tolerado, o storage-hunters **avanca ate a linha 756** e morre na
**mesma fronteira de desenho** dos outros 4 scripts Rayfield (`game:GetObjects`).
Reclassificacao: `storage-hunters` e **fronteira de desenho**, nao "OTHER sem causa".

### 3.2 Hipoteses testadas e resultados

| hipotese | teste | resultado |
|---|---|---|
| produtor = funcao de biblioteca | `c1_prod` (215 funcoes envolvidas, 383.136 chamadas) | **falsificada**: nenhuma devolveu 0 valores no fim |
| produtor = metodo de Instance | `inst_trace` / `inst_trace2` (__index das duas metatables, com aridade) | **falsificada**: os acessos (`GetService`, `LocalPlayer`, `WaitForChild`) devolveram 1 valor cada |
| argumento = `game.PrivateServerId` (nil com nos, "" no cliente) | `fix_props` (substitui por `""`) | **falsificada**: o `tonumber()` zerado continuou |
| produtor = `unpack(<tabela vazia>)` | `c1_unpack` | **unico produtor de 0 valores observado** (len=0, keys=0) |

Conclusao: o aborto e uma ramificacao interna do payload ("valor ausente") que so existe porque
algo no nosso ambiente e falsy/vazio onde o cliente devolve valor. O produtor **nao e alcancavel**
por instrumentacao Lua (nem global, nem metodo). Para nomear: instrumentacao no lado C.

### 3.3 Lacunas da camada de jogo medidas (`game_props`)

| propriedade | cliente | HV-2 |
|---|---|---|
| `game.PlaceId` / `JobId` | number / string | **ok** |
| `game.GameId` | number | **nil** |
| `game.PrivateServerId` | string ("" em servidor publico) | **nil** |
| `game.PrivateServerOwnerId` | number (0) | **nil** |
| `game.PlaceVersion` | number | **nil** |
| `game.CreatorId` / `CreatorType` | number / Enum | **nil** |
| `Players.NumPlayers` | number | **nil** |
| `Players.LocalPlayer`, `Player.UserId`, `Workspace`, `GetChildren` | — | **ok** |

Estas 7 lacunas sao implementaveis por offset (leitura) e nao explicam o C1 (testado), mas
explicam familias de scripts que fazem checagem de servidor/versao.

### 3.4 Consequencia para o produto (decisao)

- `storage-hunters` **nao ganha nada** com o tolerance do `tonumber`: ele morre em
  `Instance.new`/`GetObjects` de qualquer forma. Perseguir aquele aborto nao esta no caminho critico.
- O caminho critico e a **fronteira de desenho**, que domina o corpus (7 de 24 alvos `INSTANCE`).
- **Descoberta que muda a decisao de arquitetura**: o cliente esta **sem protecao** nesta janela.
  Medido: `OpenProcess(0x1F0FFF)` devolve handle valido e `ReadProcessMemory` le o cliente; o
  pedido inclui `PROCESS_VM_WRITE`/`VM_OPERATION`. Sem Hyperion, a execucao in-process deixa de
  exigir driver de kernel — o caminho classico de **injection user-mode**
  (`VirtualAllocEx` + `WriteProcessMemory` + `CreateRemoteThread`) fica aberto sem BYOVD.
  Isto era exatamente a "peca protegida" que motivava o hypervisor.

### 3.5 Proximo passo recomendado

1. Implementar as 7 propriedades do DataModel (leitura honesta por offset) — barato, mensuravel.
2. Spike de **injection user-mode** (sem driver) para habilitar `Instance.new`/`GetObjects`:
   e a unica forma de a familia Rayfield (7/24 alvos) rodar. Precisa de autorizacao explicita,
   porque muda a Lei 1 do M/O ("zero injecao").
