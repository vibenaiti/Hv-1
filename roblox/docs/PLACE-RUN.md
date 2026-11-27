# place-run — entrega pelo LUGAR (servidor do ambiente de edição)

**O que é:** roda um script `.lua` **no servidor do lugar** (Studio), coleta o efeito **fora do processo**
(requisição HTTP para um listener local), lê a fonte de volta e prova `sha_src == sha_readback`.
**O que NÃO é:** execução na VM do cliente (`RobloxPlayerBeta.exe`). São produtos diferentes — não confunda
(é o erro mais caro desta linha de trabalho).

## Instalação (2 arquivos, nada de dependência nova)

```
roblox/tool/place_run.py            # a ferramenta
roblox/build/hv2ctl-place-run.bat   # o comando (copia pronta em C:\hv\hv2ctl-place-run.bat)
```
Requisitos: Studio aberto **em Edit** com a ponte `StudioMCP.exe` respondendo (o próprio Studio a instala);
Python do Blender em `C:\Program Files\Blender Foundation\Blender 5.3\5.3\python\bin\python.exe`
(o `.bat` cai para `python` se não achar).

## Listener (o efeito fora do processo)

```
python roblox/tool/probes/e1_listener.py 8765 3600     # grava tudo em C:/hv/e1_events.log
```
O script do lugar faz `HttpService:PostAsync("http://127.0.0.1:8765/e1", body)`. `HttpEnabled` é ligado **na
sessão** pela ferramenta (não salva o lugar).

## Uso

```
C:\hv\hv2ctl-place-run.bat roblox/tool/baits/place_a_post.lua --wait 12 --clean
```
| flag | efeito |
|---|---|
| `--name NOME` | nome do `Script` (default `HVPlace_<sha8>` do fonte) |
| `--wait S` | quanto esperar pelo evento (default 20) |
| `--clean` | apaga o `Script` ao fim |
| `--init-wait S` | espera do bind do MCP (default 6) |
| `--console-pattern P` | padrão extra que classifica falha no console |

Saída: **uma linha JSON**
`{ok,name,sha_src,sha_readback,same,events,event_nonce,console_head,play,wall_ms,script,exit}`.

## Códigos de saída (nomeados, nunca "ok" falso)

| exit | significado |
|---|---|
| 0 | ok: `same=true` **e** ≥1 evento fora do processo **e** sem erro de sintaxe no console |
| 3 | premissa violada: erro de sintaxe/execução no console (`error=SYNTAX_ERROR_CONSOLE`) |
| 4 | efeito não observado (`events=0`) |
| 5 | instrumento: Studio fora de Edit, autoría falhou, script ausente |

## Medido (2026-11-20, place 70436455086277)

```
A (só POST)         3/3 ok  sha 868e7ea4… == 868e7ea4…  events=1  exit 0
B (GET + POST)      3/3 ok  sha 7a3349a4… == 7a3349a4…  events=1  exit 0   (console: GET ok=true resp=ok)
NEG (sintaxe)       1/1 ok=false events=0 exit 3 (SYNTAX_ERROR_CONSOLE)
wall_ms ≈ 118 s por execução (5 chamadas MCP, cada uma abre um processo StudioMCP.exe)
```

## Limites declarados

- Precisa do **Studio** aberto e em Edit; não roda em cliente publicado.
- Um `Script` de teste por execução; num lugar com outros Scripts de teste você verá **mais de um evento**
  (o JSON traz `event_nonce` do último, não a lista).
- **Não** entrega código na VM do cliente: isso está bloqueado por protetor e congelado como limite de produto
  (ver `release-notes-v1.45.md`…`v1.51.md`).

## Modo `--client`: entrega na VM DO CLIENTE (replicação)

```
C:\hv\hv2ctl-place-run.bat roblox/tool/baits/relay_client.lua --client     --also-server roblox/tool/baits/relay_server.lua --wait 20
```
- `--client` autora um **LocalScript** em `StarterPlayer.StarterPlayerScripts` (roda na VM do cliente quando o
  jogador spawna).
- **HTTP é server-only** no Roblox (`Http requests can only be executed by game server` — medido): o cliente
  **não** pode postar. Por isso o par `--also-server` (um `Script` com `RemoteEvent`) transporta o payload.
- Prova de origem no JSON: `is_client` e `user_id` (o `--client` exige `is_client=true` **e** `user_id != 0`;
  o modo servidor exige `is_client=false`).
- Medido: cliente 3/3 (`is_client=true`, `user_id=4960247074`, `exit 0`) · servidor 1/1 (`is_client=false`,
  `user_id=0`, `exit 0`) · negativo de sintaxe `exit 3`.
- **Limpe antes de medir**: scripts de rodadas anteriores geram eventos extras (o JSON traz o último evento).

## v1.54 — o projeto do dono rodando na VM do cliente (medida com CONTROLE)

```bash
C:/hv/hv2ctl-place-run.bat roblox/tool/baits/owner_client.lua --client     --also-server roblox/tool/baits/owner_server.lua --wait 45 --clean     --console-grep "OWNER|Script Error|HVClient"
C:/hv/hv2ctl-place-run.bat roblox/tool/baits/owner_control.lua --client     --also-server roblox/tool/baits/owner_server.lua --wait 45 --clean   # CONTROLE (sem o bundle)
```
- `owner_client.lua` e `owner_control.lua` sao gerados por `roblox/tool/gen_owner_v154.py` a partir do bundle
  darklua do projeto (`Wave/Projects/123/src/_t.lua`, 54.102 B).
- O harness espera o `PlayerGui` do lugar **assentar** (2 leituras iguais, 0,5 s de passo, teto 20 s), tira
  snapshot, roda o corpo e reporta o **DELTA** por classe + `new_guis` + `ret_type`.
- **O controle e' obrigatorio**: a UI do lugar nasce nos primeiros ~650 ms do spawn (medido: antes=2 -> depois=558,
  `HUD_Unificada`/`Bag_Inventario`), entao um inventario global mede o jogo, nao o script.
- Medido (place 70436455086277): projeto **delta 21 nos / 1 ScreenGui (`Glorybound_Refined_UI` enabled=true),
  antes 558 -> depois 579, corpo 5.034 ms, ret=table**; controle **delta 0, 558 -> 558, 117 ms, ret=nil**.
  Origem `is_client=true` / `user_id=4960247074` / `exit 0` nas duas.
- Saida do JSON ganhou `payload` (relatorio do cliente) e `console_hits` (`--console-grep`).
