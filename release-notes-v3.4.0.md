# HV-2 v3.4.0 — o ESP externo para de falhar: loop de render limpo (sem erro por frame)

Data: 2026-11-15 · máquina `SecHex-T0LZZT1` · cliente 0.747.0.7471481 (pid 13664) · repo `vibenaiti/Hv-1`

## O que mudou (cada item é o bloqueio que a medição apontou, na ordem)

| bloqueio medido | implementação |
|---|---|
| `chunk:57 character:GetModelCFrame()` ausente | `Model:GetModelCFrame()` / `GetPivot()` / `PrimaryPart` (PrimaryPart -> HumanoidRootPart -> 1º BasePart, lendo a posição do Primitive) |
| `nil` com `'Connect'` em `players.PlayerRemoving` | lista de sinais ampliada para 23 nomes; os que não disparam ficam **nomeados no log** |
| `Vector2.new` nil | defeito meu: o módulo criava userdata `RBX.Vector2` **sem nunca registrar** metatable nem global. Agora `Vector2` existe (new/X/Y/Magnitude/tostring) |
| `Enum.RenderPriority` nil | `Enum` sintético (`.Value` numérico + `.Name`), **avisado no log** |
| `BindToRenderStep` ausente | implementado; remove o proxy `__HV2_RUNSVC` do compat (dono único dos sinais) |
| `camera.FieldOfView` / `workspace.CurrentCamera` | `Workspace.CurrentCamera` (0x4a0), `Camera.Position/ViewportSize/FieldOfView/CFrame` |
| `WorldToViewportPoint` inexistente | portado para o **core** (`rbx::world_to_screen`, dono único — a UI passou a chamar o mesmo código) e exposto como `Camera:WorldToViewportPoint` |
| `attempt to perform arithmetic (mul) on nil` (chunk:63) | contrato errado **meu**: a API devolve **Vector3** (X/Y na tela, **Z = profundidade**) + booleano; eu devolvia Vector2+bool+número e o script fazia `a.Z` |
| `player.TeamColor.Color` (chunk:69) | `Player.TeamColor`/`Team` + `BrickColor` (`.Number` **real** lido da memória; `.Color` **cinza sintético**, avisado) |
| `draw_newindex ... (RBX.Vector2 expected, got nil)` (chunk:72) | defeito real da Drawing API: o **getter** não tinha `Position`/`From`/`To`/`Size`/`Color` — o objeto aceitava a escrita e devolvia `nil` na leitura. Round-trip corrigido (+ flag `size_is_vec`) |
| log inundado (um erro por frame) | limite: 1ª ocorrência de cada mensagem + a cada 120 repetições (`[erro] sinal (x121)`) |

## Medições (execução real)

```
ESP vcsk-universal-box-esp.lua no painel (canal UM):
  [exec] ok (scheduler)
  [gap] Enum.RenderPriority: valores sinteticos (so .Value numerico e .Name)
  [gap] CFrame parcial: so posicao (X/Y/Z/Position); rotacao vem [0,0,-1]
  [gap] BrickColor: .Number e' real; .Color e' cinza sintetico (paleta oficial ausente)
  -> e MAIS NENHUM ERRO (antes: um erro por frame, centenas de linhas)

CLI, com o canal vivo (pid 13664, base 0x7FF6A8AE0000):
  Vector2.new(3,4)  -> X=3 Y=4 Magnitude=5
  CFrame.new(1,2,3) -> Position.X=1 Y=2   (partial: rotacao nao modelada)
  workspace.CurrentCamera.ViewportSize -> 2560, 1080
  player.Character:GetModelCFrame().Position.Y -> 5.06  (posicao real)
  WorldToViewportPoint(mundo -102,5,-15) -> tela (1275,537), visivel, depth 12
  WorldToViewportPoint(mundo +3y)        -> tela (1274,359)  (sobe na tela: y 537->359)
selftest: 83 pass / 0 fail
```

## Known issues

1. **`FUNCIONA` continua 0/N**: o script roda limpo, mas "funciona" exige veredito do dono
   (`ui` apareceu + `feature` funcionou). O ledger espera essa resposta.
2. `CFrame` é **parcial**: só posição; rotação devolve `[0,0,-1]` e isso vai ao log.
3. `BrickColor.Color` é sintético (cinza derivado do número); `.Number` é real. A paleta oficial do
   engine não está embarcada — não invento tabela de cores.
4. `Enum` é sintético (números sequenciais), avisado no log.
5. `game:GetObjects`/`Instance.new` seguem porta de falha nomeada (heap do cliente, in-process).
6. `WorldToViewportPoint` projeta no tamanho do monitor (`GetSystemMetrics`), não no viewport interno
   do cliente: quando a janela do jogo não ocupa a tela, a coordenada não coincide com o overlay.

## Hashes (emitidos pelas próprias builds)

| arquivo | SHA-256 |
|---|---|
| `C:\hv\mo-rbx-host.exe` | `5899c88e9690dbd57a961930779391f61599c995956bdd7d1b0b35dbce88f407` |
| `C:\hv\mo-rbx-ui.exe` | `feb8a866d4a78b34475c7f5419fb9aeffbd1556892567218b9f5e77c8d7f6b11` |
| `C:\hv\mo-client.dll` (inalterado) | `a46c86d16e1bb3537c65748c3e10e8653584f0e9fff5bdda7a4ee7119cf63bb3` |

Verificação: `bash roblox/tool/verify-all.sh` (com `NOTES=release-notes-v3.4.0.md`).
