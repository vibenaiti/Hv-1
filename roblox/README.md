# HV-1 — Roblox M/O (release 1.0)

Executor estilo Wave para Roblox rodando **sobre o hypervisor HV-1** (leitura/escrita de
memória física via canal `\\.\NUL` + CR3-walk no driver). **Zero injeção, zero módulo no
processo alvo** — Hyperion/Byfron (user-mode) é estruturalmente cego para acesso físico.

## Componentes

| Binário | Papel |
|---|---|
| `mo-rbx-ui.exe` | Executor GUI: overlay in-game + painel de scripts (INSERT/F4/HOME) + host Lua 5.4 + Drawing |
| `mo-rbx.exe` | CLI: probe, radar, walkspeed/ws2/jump/wslock, scripts, cdump |
| `mo-rbx-host.exe` | Host Lua console (linha de comando, mesma API base) |

## Leis calibradas (Hyperion, build 0.745.x)

- **READ físico: invisível** (estrutural; igual à Lei 1 do Vanguard).
- **WRITE físico em heap: invisível para o AC** — o limite é a validação do servidor do jogo.
- **WalkSpeed e WalkspeedCheck devem ser escritos juntos** (sync) — divergência = kick 268.
  Com sync: testado até WS 250 / JP 120 sem kick (Grand Blue).
- Mods morrem com o Humanoid (respawn/kick); rejoin limpa tudo.

## Uso rápido

1. HV ativo (`C:\hvstack_v2\hv-up.bat`) + Roblox aberto.
2. `mo-launch.exe --svc --nowin @rbxui-cmd.txt` (ou execute `mo-rbx-ui.exe` na sessão 1).
3. **INSERT** abre o painel executor → cole o script → EXECUTE.
4. Status/lock embutidos: F5/F7 speed ∓/±5 (Shift=±1), F6 lock ws, F8 jump, F3 toggle overlay, F9 sair.

## API de script (v1.0)

```lua
-- info/controle
getlocalplayer() -> string
getplayers() -> {1=name,...}
getposition([name]) -> x,y,z      gethealth([name]) -> hp
setwalkspeed(n)  setjumppower(n)  getwalkspeed()
teleport(x,y,z)  hv_version()
function ontick(dt) end           -- chamado a cada 50ms

-- camada executor
game:HttpGet(url)                 game:GetService("Players"/"Workspace"/...)
game.PlaceId  game.JobId          workspace
loadstring(code)  getgenv  wait(s)  task.wait(s)  tick()

-- instances (userdata)
inst.Name/.ClassName/.Parent      inst:FindFirstChild(n) / :WaitForChild(n[,t]) / :GetChildren() / :IsA(cls)
players.LocalPlayer  player.UserId/.DisplayName/.Team/.Character
humanoid.WalkSpeed/.JumpPower/.Health (get+set)
part.Position <-> Vector3         workspace.CurrentCamera.ViewportSize/.FieldOfView

-- drawing (overlay in-game)
Drawing.new("Text"/"Square"/"Line") -> obj
  .Visible .Text .Position .Size .From .To .Color .Thickness .Filled .Center .Outline .Transparency
  obj:Remove()
Vector2.new(x,y)  Vector3.new(x,y,z)  Color3.new(r,g,b) / Color3.fromRGB(r,g,b)
```

## Exemplo (ESP mínimo)

```lua
local players = game:GetService("Players")
local cam = workspace.CurrentCamera
function ontick()
    local me = players.LocalPlayer
    local hum = me.Character and me.Character:FindFirstChild("Humanoid")
    if hum and hum.WalkSpeed ~= 60 then hum.WalkSpeed = 60 end
    -- desenho: ver results/ para ESP completo com W2S
end
```

## Build

Requer HV-1 mapeado + MSVC + SDK (ver `build/`). Fontes em `src/`.
Offsets: `offsets.imtheo.lol/version-<build>/` (pin por versão do client).

## Limites honestos (v1.0)

- Scripts comerciais ofuscados (Luraph + GUI lib tipo Rayfield) ainda não rodam — exigem
  `Instance.new` (criação de objetos no jogo), `hookfunction`, `getrawmetatable`, `crypt`,
  `RenderStepped`. Expansão da API é caso-a-caso.
- Drawing v1: Text/Square/Line, GDI ~20fps, sem anti-alias.
- Sem W2S helper ainda (ViewMatrix já mapeada nos offsets — próximo incremento).

## Créditos da base

HV Stack v0.39 (canal Null stealth), mo-* toolchain, Fishstrap (loader do jogo na bancada).
