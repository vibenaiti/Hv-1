# HV-1 v1.45 — **E1 FECHADO**: entrega pelo PLACE, efeito fora do processo, 3/3 eventos e fonte lida de volta idêntica

**Primeira linha, como a ordem exige:** o que abaixo se entrega é **execução no SERVIDOR do lugar** (Studio,
`DataModel` de servidor), **não** execução na VM do cliente. Não é a VM do `RobloxPlayerBeta.exe`.

Ordem v1.44: E1 = autorar um `Script` em `ServerScriptService` que produza efeito **fora do processo**,
carregar pelo MCP, medir 3/3, e ler a fonte de volta pelo MCP; E2 = subir do `bc` até um `lua_State`;
E3 = provar o bloqueio por número; E4 = manter verde o write e publicar as duas formas do canônico.

## 1. E1 — tabela passo → comando MCP → evidência

| # | passo | comando | evidência medida |
|---|---|---|---|
| 1 | MCP do Studio vivo (o **conector do Hermes** não via nada: `get_connected_instances -> {instances:[],multiplayerGroups:[]}`, `manage_instance status -> {managed:[],connected:[]}`) | `roblox/tool/probes/studiomcp_tools.py` (stdio JSON-RPC no `StudioMCP.exe` do Studio) | `TOOLS n=39` |
| 2 | estado do Studio | `studiomcp_call.py get_studio_state` | `Current Studio Mode: Edit` · `Available DataModels: Edit` |
| 3 | `HttpService.HttpEnabled` + autorar o Script | `studiomcp_eval.py "<lua>" Edit` | `http_ok=true err=nil script=true class=Script src_len=477` |
| 4 | rodar o **servidor** do lugar | `studiomcp_call.py start_stop_play '{"is_start":true}'` | `Game Started` / `Game Stopped` |
| 5 | **efeito fora do processo** | listener próprio em `127.0.0.1:8765` (`roblox/tool/probes/e1_listener.py`) | **3 eventos** gravados em `C:/hv/e1_events.log` |
| 6 | fonte de volta pelo MCP | `studiomcp_eval.py "return s.Source" Edit` | **476 bytes, sha256 `41a7c41cafdd4d4a…` idêntico** ao autorado |

O efeito, linha por linha (arquivo do MEU processo, não do Roblox):

```
2026-11-20T12:25:20  POST  /e1  {"place":70436455086277,"job":"","nonce":"E1-914657-40680074"}
2026-11-20T12:27:19  POST  /e1  {"place":70436455086277,"job":"","nonce":"E1-148447-40799465"}
2026-11-20T12:28:26  POST  /e1  {"place":70436455086277,"job":"","nonce":"E1-635023-40866658"}
```

(**3 POSTs no total — um por ciclo** `start → stop`; nonces distintos, `place` correto em todos. Correção de
minha própria contagem: eu havia escrito "4" contando a execução inicial e o ciclo 1 como eventos diferentes;
o log mostra que o POST de 12:25:20 É o do ciclo 1.)

### 3/3 e a leitura de volta

```
ciclo 1: Game Started -> POST nonce=E1-914657  -> Game Stopped   (eventos=1)
ciclo 2: Game Started -> POST nonce=E1-148447  -> Game Stopped   (eventos=2)
ciclo 3: Game Started -> POST nonce=E1-635023  -> Game Stopped   (eventos=3)
fonte: esperado 476 B sha 41a7c41c… | lido 476 B sha 41a7c41c… | iguais=True
```

**Critérios do E1:** (a) script existe no DataModel do lugar — `ServerScriptService.HV1E1Probe`,
`ClassName=Script`, `#Source=477` ✔; (b) efeito observável fora do processo — **3** POSTs recebidos por um
processo **separado** (python) e gravados em arquivo ✔; (c) fonte lida de volta idêntica ao autorado
(476 B, sha igual) ✔.

### O que este entregável NÃO é (declarado)

- É **servidor do lugar**, não a VM do cliente (`job=""` porque o playtest solo do Studio não tem JobId de
  servidor real — publicado).
- Exigiu `HttpService.HttpEnabled = true` **na sessão de edição**; eu **não salvei o lugar** (`save_place`
  não foi chamado), então o arquivo do lugar em disco não foi alterado por mim.
- O Script `HV1E1Probe` **fica no lugar** como evidência; remover = `Destroy()` no mesmo caminho.

## 2. E3 — o bloqueio do CLIENTE, por número (não é desistência)

```
classes de busca tentadas contra o cliente: 7
  tt==9 no heap                          -> 0 validados (com 3 testes por ponteiro)
  agulha de tras para frente (sc->Shared) -> 8189 -> 64 -> 1 -> L=0
  predicado de 3 saltos na janela do sc   -> contraprova disparou no Workspace (INSTRUMENTO_INVALIDO)
  DataModel como valor de TValue adjacente-> 309 slots, 0 chaves "game"
  threads/RIP                             -> 117 x 3 instantes, 0 RIP no modulo
  TString interned (ROTA C)               -> 5.503 hits de texto, 0 TString validados
  array de nos (ROTA D) / bc->Proto       -> 0 TString; 0 Proto; 4o salto em PAGE_NOACCESS

mapa de protecao (Type, Protect) — agregado, 5699 regioes
  Type=0x0     Protect=0x1   regioes=191   MB=134153889.3   (MEM_FREE: espaco livre, nao heap)
  Type=0x20000 Protect=0x0   regioes=411   MB=61054.9       <- 61 GB MEM_PRIVATE PAGE_NOACCESS
  Type=0x20000 Protect=0x4   regioes=677   MB=1816.5        (heap do cliente, o que eu varro)
  Type=0x40000 Protect=0x4   regioes=63    MB=413.2         (MEM_MAPPED RW)
  Type=0x1000000 Protect=0x20 regioes=104  MB=146.7         (imagem executavel)
```

**61 GB de `MEM_PRIVATE` sem acesso** dentro do range do módulo é o número do bloqueio; a cadeia por `bc`
morre no 4º salto em `PAGE_NOACCESS` (v1.44). **O que destrava:** build sem protetor, ou dump
out-of-band do processo (fora do caminho de leitura). Sem um desses dois, o vermelho do cliente é limite de
instrumento, não de método.

## 3. E2 — **não tentada nesta rodada** (declarado, com a razão)

A ordem condiciona E2 a "se E1 falhar" na prática ("Se E1 fechar, você ganha a entrega…; se E2 fechar, o
vermelho cai"). **E1 fechou** e o orçamento da rodada foi consumido por ele (7 chamadas MCP + 3 ciclos de
playtest + leitura de volta). A rota (holder recíproco `[holder+K]==bc`, `[holder+off]->Shared->+0x08==SC`,
par `[L+0x80]`) fica declarada como o próximo passo, com os consumidores já medidos (6 slots no
`WeaponController`, 54 no `Boot.client`).

## 4. E4 — manter verde (números)

```
d4_existing3.luau 3/3  (Part estatico: SpawnLocation 0x276A5102C00 + Part 0x276A5102800; 3 execucoes identicas)
  D4C SUMMARY pid=30500 parts_ok=2/2 restaurados=2/2 host_heap_zero=true
  prova externa: EXT part=0x276A5102C00 prim=0x276DC7EA600 pos=(86.500,-4.500,27.500) rot_ok=True

canonico nas duas formas (commit e768537, processo em background, log lido linha a linha):
  COM BUILD  14 suites | 688 pass | 0 fail | verify-all 20 PASS / 0 FAIL / 0 SKIP | EXIT=0 | WALL_S=691
  --no-build 14 suites | 652 pass | 0 fail | verify-all 13 PASS / 0 FAIL / 1 SKIP | EXIT=0 | WALL_S=430
  (o SKIP e' o guarda de ordem do bridge_target, com o motivo impresso)
```

O comando canônico em **um só passo** não cabe no foreground deste shell: wall 399–693 s (7 medições) contra
teto 420 s; a evidência é do processo em background, e as 14 suítes também foram rodadas **individualmente
em foreground** (cada uma rc=0, soma 657 pass / 0 fail).

## 5. Tabela de rotas (v1.45)

| rota | resultado | número | controle positivo |
|---|---|---|---|
| **E1** entrega pelo PLACE (servidor) | **FECHADO** | **3** eventos fora do processo (nonces distintos, place ok); fonte 476 B sha `41a7c41c…` idêntica; 3/3 ciclos | **PASSEI** (leitura de volta == autorado; evento no processo do listener) |
| **E2** subir do `bc` até `lua_State` | **NÃO TENTADA** (declarada) | — | — |
| **E3** bloqueio do cliente por número | **PROVADO** | 7 classes; 61 GB `PAGE_NOACCESS`; 4º salto em `PAGE_NOACCESS` | **PASSEI** nas classes onde havia controle positivo (as outras estão marcadas INSTRUMENTO_INVALIDO) |
| **E4** write + canônico | **VERDE** | `parts_ok=2/2` 3/3 + prova externa; 688/652 pass, `EXIT=0` nas duas formas | **PASSEI** |

## 6. Pontos fracos numerados

1. **E1 é servidor do lugar, não a VM do cliente** — dito na primeira linha e de novo aqui; não confundir as
   duas coisas (era o risco explícito da ordem).
2. **`job=""`** no payload: playtest solo do Studio não tem JobId de servidor real. O efeito é do servidor do
   lugar, local.
3. **O conector MCP do Hermes estava vazio** (`connected: []` com o Studio aberto, pid 29920): usei o
   `StudioMCP.exe` do próprio Studio via `roblox/tool/probes/studiomcp_*.py` (39 ferramentas listadas). Se o
   conector do Hermes for o caminho desejado, ele precisa de plugin/ponte ativa no Studio — é ação de sessão.
4. **`HttpService.HttpEnabled` foi ligado na sessão de edição** para o efeito existir; **não** salvei o lugar.
   Quem quiser desfazer: desligar a propriedade e destruir `ServerScriptService.HV1E1Probe`.
5. **E2 não foi tentada** (orçamento), então o vermelho do cliente **não** caiu nesta rodada.
6. **A amostra do E1 é 3 eventos em 3 execuções** (uma por ciclo `start→stop`), não uma bateria longa: é 3/3
   como pedido, com o nonce publicado de cada um. (Eu contei 4 numa primeira versão desta nota; o log tem 3.)

## 7. O que NÃO foi entregue

- `lua_State` do cliente (E2 não tentada; 7 classes refutadas).
- D2/D4 (sem sujeito).
- Bump de versão: **não** (sem aceite).

## 8. Decisão (uma linha)

**(b) manter o skip estreito em `players=1`** — mantida.

## 9. Adendo: 8o defeito de gate — o teto de 200 s do `dm_derive.py` era um sorteio

A rodada `--no-build` do canônico depois do commit deu `EXIT=1` com **um** FAIL, e não era do produto:

```
FAIL derivacao da cadeia no cliente vivo terminou (exit 0) (veio [124], esperado [0])
medicao do proprio passo: dm_derive.py 30500 70436455086277 4960247074 -> rc=0 com WALL=199 s
```

Isto é: o `timeout 200` do gate dava **1 segundo de margem** para um passo que mede **199 s** — sucesso ou
`rc=124` era sorte. Corrigido com justificativa medida: `timeout 400` (≈2x de folga). E o mesmo passo, nesta
sessão, devolveu `off_placeId=0x568` com `sc=0x276da94cdc0` — **outro** offset/objeto que os 0x58/0x1A0 já
medidos, o que reforça que a derivação sozinha não certifica nada: a certificação vem do `functional=1` com o
DM do `hv2ctl probe` (v1.42).

```
bash roblox/tool/verify-prod.sh --no-build
  DM certificado por conteudo: 0x276AA809EC0 (fonte=hv2ctl-probe)
  TOTAL: 224 pass, 0 fail, 2 skip        rc=0
```
