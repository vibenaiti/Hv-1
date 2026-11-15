# HV-2 v3.4.1 — `FieldOfView` em graus: a caixa gigante era o FOV em radianos

Data: 2026-11-15 · máquina `SecHex-T0LZZT1` · cliente 0.747.0.7471481 (pid 13664) · repo `vibenaiti/Hv-1`

## Sintoma reportado pelo dono

ESP externo desenhando **faixas brancas de altura total, ~100 % maiores que o personagem**, mesmo
acompanhando os jogadores.

## Causa raiz (medida, não suposta)

```
camera.FieldOfView  lido antes do fix:  1.2217305898666382
```

`1.22173` é **70° em radianos**. O engine guarda radianos em `Camera+0x128`; a **API Lua do Roblox
expõe GRAUS**. Eu devolvia o valor cru, e o script faz:

```lua
local scaleFactor = 1 / (depth * tan(rad(camera.FieldOfView / 2)) * 2) * 1000
-- com FOV=1.22173: rad(0.6109)=0.01066 -> tan=0.01066 -> scaleFactor ~65x maior
```

Com `depth≈12`: antes `scaleFactor ≈ 3910` (altura ≈ 19.500 px); depois `scaleFactor ≈ 59,5`
(altura ≈ 297 px). Fator de erro medido: **65,7×**.

## Fix

`Camera.FieldOfView` (e o global `getcamerafov` do painel) passa a converter rad → grau
(`×57.29577951308232`). Depois do fix:

```
FOV = 70.0000065013869   (esperado 70)
```

## Verificação por captura de tela (feita por mim, não pelo dono)

`C:\hv\logs\shots\esp-fov-fix.png` (2560×1080), ESP rodando no painel:

- 3–4 retângulos brancos **proporcionais ao personagem** (na captura reduzida a 1280×540: ~110×175 px
  = ~220×350 px nativos), alinhados aos personagens;
- **nenhuma** faixa vertical de tela inteira (o sintoma anterior);
- as caixas acompanham o movimento (o dono já havia confirmado "acompanham").

## Projeto Wave do dono (`%LOCALAPPDATA%\Wave\Projects\123\src`, 9 módulos, 80 KB) — superfície medida

O dono apontou esse projeto como o alvo real ("só o ESP funciona; o resto é incoerente"):

| requisito | medição |
|---|---|
| `Instance.new` | 55 usos, **12 classes**: Frame 16, UICorner 11, TextButton 7, UIStroke 5, UIListLayout 4, TextLabel 3, UIPadding 2, ScrollingFrame 2, ScreenGui 2, **Highlight 1**, Folder 1, Camera 1 |
| serviços | 11: Players 8, RunService 3, CoreGui 3, ReplicatedStorage 2, Workspace, UserInputService, TweenService, TestService, LogService, Lighting, CollectionService |
| sinais | `MouseButton1Click` 7, `InputBegan` 4, `Changed` 2, `workspace.DescendantAdded` |
| `collectionservice` | `GetTagged`/`AddTag` (main.luau:224/235) — primeiro bloqueio de runtime medido: `chunk:224: attempt to call missing method 'GetTagged' of Instance` |
| ESP do projeto (`visuals.luau`) | `Instance.new("Highlight")` + `.Adornee = model` + `FillColor`/`FillTransparency`/`OutlineColor`/`OutlineTransparency`, parentado em `CoreGui`; cores fixas: Player `(0,180,255)`, NPC `(0,255,100)`, Monster `(255,100,0)` |

**Conclusão dura:** os dois requisitos (loader/UI e ESP colorido por `Highlight`) caem no **mesmo
bloqueio único** — criar instância no heap do cliente. Não é uma lista de 78 nomes: para *este*
projeto é `Instance.new` (12 classes) + `Highlight` + `CoreGui` + `CollectionService` + `TweenService`.

## Known issues

1. `Instance.new`/`Highlight`/`GetObjects` seguem porta de falha nomeada (heap do cliente, in-process)
   — é o que impede o loader e o ESP-`Highlight` do projeto do dono.
2. **Bug nosso medido:** o `bundle` do painel copia o chunk para `C:\hv\rbx-scripts` antes de chamar
   o `rbxcc`, então `require("./x")` não resolve e o bundle falha (`rbxcc rc!=0`). O correto é bundlar
   na pasta do próprio script (pitfall já documentado na skill).
3. `BrickColor.Color` continua sintético (cinza) — cor de time do ESP sai errada.
4. `CFrame` parcial (sem rotação); `Enum` sintético.
5. Ledger: uma entrada de `drawing/wa0101-esp.lua` foi gravada por engano durante a análise do
   projeto (nota diz "nao executado ainda") — não é veredito de execução.

## Hashes (emitidos pelas próprias builds)

| arquivo | SHA-256 |
|---|---|
| `C:\hv\mo-rbx-host.exe` | `0a59a19a9a0d17dc532d337ce4c9eb4a6e8b1cf52110c825f8692b296985a155` |
| `C:\hv\mo-rbx-ui.exe` | `a7320923c416898d0744ce5ad0964f3ef3f481ede96f49f7fd78e55fa686b999` |
| `C:\hv\mo-client.dll` (inalterado) | `a46c86d16e1bb3537c65748c3e10e8653584f0e9fff5bdda7a4ee7119cf63bb3` |

Verificação: `bash roblox/tool/verify-all.sh` com `NOTES=release-notes-v3.4.1.md`.