# HV-1 v1.53 — ENTREGA NA VM DO CLIENTE pela REPLICAÇÃO: 3/3 com `is_client=true` e `user_id` do jogador

Ordem v1.53: parar a linha de memória e entregar na **VM do cliente** por replicação — `LocalScript` em
`StarterPlayer.StarterPlayerScripts` autorado pelo MCP, provando origem pelo payload.

## O que foi medido, em ordem

| # | passo | resultado |
|---|---|---|
| 1 | `place_run --client` (LocalScript → POST direto) | **3 tentativas: `events=0`, `exit 4 CLIENT_SCRIPT_NAO_RODOU`** |
| 2 | diagnóstico do console | `PLACE_C is_client=true uid=4960247074 POST ok=false resp=`**`Http requests can only be executed by game server`** |
| 3 | correção de rota: **relay** (cliente → RemoteEvent → servidor → HTTP) | **3/3 `ok=true`, `is_client=true`, `user_id=4960247074`, `exit 0`** |
| 4 | controle negativo (Script de servidor, `is_client=false`) | 1/1 `ok=true`, `is_client=false`, `user_id=0`, `exit 0` |
| 5 | caso negativo (LocalScript com erro de sintaxe) | `ok=false`, `events=0`, **`exit 3`** (`SYNTAX_ERROR_CONSOLE`) |

**O passo 2 é o achado que decide**: o `LocalScript` **roda na VM do cliente** (`is_client=true`, UserId real
`4960247074`), mas **HTTP é server-only** no Roblox — o efeito não pode sair do processo direto do cliente.
A entrega passa a ser **cliente → `RemoteEvent` → servidor do lugar → POST** (o payload publicado carrega
`user_id`/`player_name` do jogador que disparou, então o evento prova que o LocalScript rodou).

## E1 — tabela comando → evidência

```
place_run.py roblox/tool/baits/relay_client.lua --client \
             --also-server roblox/tool/baits/relay_server.lua --wait 20 --init-wait 5
```
| passo | comando MCP | evidência |
|---|---|---|
| relay no servidor | `execute_luau` Edit | `{"relay":"HVRelay_f3187f04","ok":true}` |
| LocalScript no cliente | `execute_luau` Edit | `parent=StarterPlayerScripts`, `len=…`, `sha_src == sha_readback` |
| rodar | `start_stop_play` true/false | `Game Started` / `Game Stopped` |
| efeito fora do processo | listener 8765 | `is_client=true`, `user_id=4960247074`, `nonce=R-…` |
| console | `get_console_output` | `HVRELAY from=Massachusetz_pt uid=4960247074 is_client=true POST ok=true` |

**3/3 idênticos** (runs 1, 2, 3: `ok=true`, `events=1`, `origem_ok=true`, `exit 0`; `wall_ms ≈ 118–123 s`).

## E2 — tabela cliente × servidor (a prova de que é a VM do cliente)

| fonte | `is_client` | `user_id` | `events` | exit |
|---|---|---|---|---|
| LocalScript em `StarterPlayerScripts` (via relay) | **true** | **4960247074** (o LocalPlayer real) | 1 (×3 runs) | **0** |
| Script em `ServerScriptService` (controle negativo) | **false** | **0** (no servidor não há LocalPlayer) | 1 | **0** |

Controle positivo (cliente) exige `is_client=true` **e** `user_id != 0`; controle negativo (servidor) exige
`is_client=false` — verificados em código no `place_run.py` (campo `origem_ok`).

## E3 — fecho formal da linha de memória

| # | pré-requisito | estado |
|---|---|---|
| 1-4 | cliente legível, leitura de estado, F1, F2 | **1** |
| **5** | loader aceita o blob | **VERDE POR OUTRA VIA**: entrega por replicação, medida por efeito fora do processo |
| **6** | script na VM do cliente | **VERDE POR OUTRA VIA**: `is_client=true` + `user_id` do LocalPlayer, 3/3 |

O bloqueio por protetor (49% da imagem em `PAGE_NOACCESS`, 4º salto do `bc` em NOACCESS, 8 classes refutadas)
fica registrado como **limite da via de memória**, não do produto. Anexo histórico mantido: tabela das 8
classes, dump (`sha256 8c6a375d…`, AOA no RVA `0x2551BB0`) e o mapa de proteção.

## E4 — higiene

- Duas flakiness do `compat` mantidas corrigidas (mapper 2/3 com publicação; selftest com retry + `attempt=`),
  provadas com 2 execuções do bench (39/39 duas vezes).
- Canônico: `--no-build` em foreground e com build em background (WALL_S publicados).
- Nenhum arquivo do outro escritor tocado; árvore limpa no commit.
- **Bug próprio encontrado e corrigido nesta rodada:** o console do Studio é **cumulativo** e um erro de
  sintaxe de rodada anterior derrubava um run limpo (`exit 3` sem erro) — agora o erro é casado com o **nome do
  script desta rodada**.
- Leftovers de rodadas anteriores (relay/cliente no lugar) também contaminavam o controle negativo (2 eventos);
  limpos (`limpos_server=1 limpos_client=2`) antes da medição final.

## Tabela de rotas (v1.53)

| rota | resultado | número | controle positivo |
|---|---|---|---|
| `--client` POST direto | **REFUTADA pela plataforma** | 3× `events=0`, `exit 4 CLIENT_SCRIPT_NAO_RODOU`; console: `Http requests can only be executed by game server` | **PASSEI** (o print prova que o script rodou: `is_client=true uid=4960247074`) |
| **cliente via relay** | **FECHADO** | **3/3** `ok=true`, `is_client=true`, `user_id=4960247074`, `exit 0` | **PASSEI** |
| servidor (controle negativo) | **FECHADO** | 1/1 `is_client=false`, `user_id=0`, `exit 0` | **PASSEI** |
| negativo de sintaxe (cliente) | **FECHADO** | `ok=false`, `events=0`, **exit 3** | **PASSEI** |

## Pontos fracos numerados

1. **O cliente não pode fazer HTTP** — medido; o relay não é escolha de estilo, é a única forma de o efeito sair
   do processo mantendo a origem do cliente.
2. **O relay precisa de dois scripts** (LocalScript + Script) — `--also-server` existe para isso, mas o par tem
   de ser autorado junto; sozinho, o `--client` falha com `CLIENT_SCRIPT_NAO_RODOU`.
3. **`user_id` no evento do relay vem do `Player` do servidor** (não do payload do cliente): é a identidade do
   jogador que disparou, o que prova a execução no cliente *daquele jogador* — mas se o servidor mentir, o número
   não detecta. O discriminador de cliente continua sendo `is_client=true` (calculado no cliente).
4. **Leftovers contaminam**: scripts de rodadas anteriores no lugar geram eventos extras (medido: 2 eventos no
   controle). Limpar antes de medir; o JSON traz o **último** evento.
5. **`get_console_output` é cumulativo** — corrigido casando o erro com o nome do script; ainda assim, um nome
   repetido entre rodadas pode confundir.
6. **3/3 é amostra de uma sessão** do Studio, não de N máquinas.

## O que NÃO foi entregue

- Entrega na VM do cliente **sem** relay (impossível: HTTP é server-only) — declarado.
- Publicação no lugar (o script fica na sessão de edição; `--clean` remove).
- Bump de versão: **não**.

## Decisão (uma linha)

**(b) manter o skip estreito em `players=1`** — mantida.