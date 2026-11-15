# HV-2 v3.3.0 — sinais de instância, Enum e tipos-valor: o ESP externo chega a rodar o loop de render

Data: 2026-11-15 · máquina `SecHex-T0LZZT1` · cliente 0.747.0.7471481 (pid 13664) · repo `vibenaiti/Hv-1`

## Por que esta release existe

O corpus tinha 24 scripts, todos da família Rayfield, que param na fronteira `game:GetObjects`
(instanciar modelo no heap do cliente). Isso mantinha `FUNCIONA = 0/24` **por falta de candidato**,
não por falta de capacidade: nenhum script do corpus tinha UI host-side. Foram adicionados 4 ESP
externos reais (só `Drawing`, zero `GetObjects`/`Instance.new`), com URL e hash:

| script | origem | bytes |
|---|---|---|
| `drawing/vcsk-universal-box-esp.lua` | `raw.githubusercontent.com/Vcsk/VcskV/.../Universal-Box-ESP.lua` | 3.145 |
| `drawing/wa0101-esp.lua` | `raw.githubusercontent.com/wa0101/Roblox-ESP/main/esp.lua` | 47.214 |
| `drawing/deproxies-esplibrary.lua` | `raw.githubusercontent.com/deproxies/Main/.../ESPLibrary.lua` | 13.264 |
| `drawing/5carr3d-esp.lua` | `raw.githubusercontent.com/5carr3d/esp/main/main.lua` | 20.651 |

Corpus agora: **28 scripts / 6.467.608 B** (manifesto `C:\hv\verdicts\corpus.json`).

## O que mudou no produto (tudo por bloqueio medido, na ordem em que apareceu)

| bloqueio medido | implementação |
|---|---|
| `Rect.new` nil (`lib/windui.lua:38`) | `Rect`, `UDim`, `UDim2` (`mod_instance.cpp`) |
| `missing method 'GetPlayers' of Instance` | `Players:GetPlayers()`, `:GetPlayerFromCharacter()`, `Players.LocalPlayer` |
| `nil` com `Connect` (`players.PlayerAdded`) | sinais: `Connect`/`Once`/`Disconnect` + **pump no tick** (`set_tick_hook` no core) |
| `RunService.Heartbeat` nil | `Heartbeat`/`RenderStepped`/`Stepped` disparam por tick |
| `Enum.RenderPriority` nil | `Enum` sintético: `.Value` numérico + `.Name`, **avisado no log** como sintético |
| `missing method 'BindToRenderStep' of table` | o `game:GetService("RunService")` devolvia o proxy `__HV2_RUNSVC` do compat (tabela); o proxy foi **removido** e a camada de instância é a dona única dos sinais; `BindToRenderStep`/`UnbindFromRenderStep` implementados |

Sinais reconhecidos: 23 nomes. **Disparam de verdade**: `PlayerAdded` (replica os jogadores já
presentes no 1º tick, como fazem os executores reais) e `Heartbeat`/`RenderStepped`/`Stepped`.
Os outros devolvem conexão válida e **não** disparam — com o nome no log (`[gap] sinal '%s' ...`),
jamais um stub silencioso.

## Medições (execução real, painel `mo-rbx-ui.exe` + canal UM)

```
[sinais] heartbeat_ticks = 16/s      (pump no tick do painel)
playeradded = 9                      (9 jogadores já no jogo, todos replicados no 1º tick)
players:GetPlayers() = 8..9          (varia com quem entra/sai)
ESP externo (vcsk): [exec] ok (scheduler) -> conecta -> BindToRenderStep -> LOOP DE RENDER ATIVO
   bloqueio seguinte: chunk:57  character:GetModelCFrame()  (falta CFrame/GetModelCFrame/WorldToViewportPoint)
selftest: 83 pass / 0 fail
```

Ledger de veredito (`roblox/tool/corpus/verdict.py`), 28 scripts:

```
nao_roda           12
roda_sem_feature   12     (scripts de teste curtos: rodam, sem UI)
roda_sem_ui         1     (o ESP externo: roda e anima, ainda não desenha)
sem_veredito        3
FUNCIONA            0     <- e agora com candidato capaz de chegar lá
```

## Armadilha medida nesta sessão (importante)

`pa=0` foi observado por 5 s com `getplayers=8` e depois `pa=9` no processo seguinte: o
`g_seen` do módulo **persiste entre scripts no mesmo processo**, então a 1ª rodada já tinha
"visto" todos os jogadores. Conclusão: sonda de sinal só vale em **processo recém-iniciado**.

## Known issues

1. `CFrame` / `Model:GetModelCFrame()` / `Camera:WorldToViewportPoint()` ausentes — é o que impede
   o ESP de desenhar. Próximo bloco.
2. `game:GetObjects`/`Instance.new` continuam porta de falha nomeada (heap do cliente, in-process).
3. `Enum` é sintético (números sequenciais), avisado no log; não é o enum real do engine.
4. `--run` do CLI não roda o loop de tick sem `ontick` no script; o caminho medido é o painel.

## Hashes (emitidos pelas próprias builds)

| arquivo | SHA-256 |
|---|---|
| `C:\hv\mo-rbx-host.exe` | `cda4bbf1ea9e413ce35fe3d83e3b1cdcbc31cf7f1db0876c34b441a5b03728e7` |
| `C:\hv\mo-rbx-ui.exe` | `2a1f6ef5573076ec49b65253c4c13c986a178a4481dc1a33952b793a4c84a6d1` |
| `C:\hv\mo-client.dll` (inalterado) | `a46c86d16e1bb3537c65748c3e10e8653584f0e9fff5bdda7a4ee7119cf63bb3` |

Verificação: `bash roblox/tool/verify-all.sh` (comando canônico do repo; compara hash afirmado nas
notas contra `sha256sum`, roda a suíte, o canal, o CLI e o ledger).
