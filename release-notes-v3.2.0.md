# HV-2 v3.2.0 — `game` no CLI (D3) + camada de instância com dono único + Color3

Data: 2026-11-14 · máquina `SecHex-T0LZZT1` · cliente 0.747.0.7471481 (Fishstrap
`version-4ea8e85481e34f46`, pid 13664) · repo `vibenaiti/Hv-1`

## O que mudou

1. **D3 fechado: `game`/`workspace`/instâncias existem no CLI.** A camada de instância morava
   **só** no `mo-rbx-ui.cpp` (o CLI host tinha `game = nil` mesmo com o canal aberto). Foi extraída
   para `src/mod_instance.cpp` + `include/rbx_instance.h` e agora é registrada por
   `rbx::register_all` — **um dono por nome global** (regra do projeto).
2. **Ordem corrigida no host: canal primeiro, registro depois.** `register_all` resolve o global
   `workspace` no momento do registro; registrar antes de abrir o canal deixava `workspace = nil`
   (medido). O `--attach` agora abre o canal antes de criar a VM.
3. **`Color3` implementado** (`new`, `fromRGB`, `fromHSV`, `R/G/B`, `tostring`, `==`). Gap medido no
   sweep do corpus: `Color3.fromRGB` era o primeiro bloqueio de 5 scripts.
4. `--attach` do host já vinha da v3.1.0 (user-mode primeiro). O `lua_pushcfunction` (Luau exige
   debugname) virou shim único em `rbx_core.h`, não mais duplicado por arquivo.
5. `Vector2/3` também passaram para o módulo (metatable `RBX.Vector3` tinha duas donas).

## Validado por execução (2026-11-14)

```
C:/hv/mo-rbx-host.exe --attach --exec "..."
  game=table place=137629355240872 ws=Workspace wsClass=Workspace players=16 firstChild=Camera

Color3.fromRGB(255,128,0)  -> 1.000000, 0.501961, 0.000000  (R=1 G=0.501961 B=0)
Color3.new(0.5,0.5,0.5).R  -> 0.5        Color3.fromHSV(0,1,1).R -> 1

suite: C:/hv/mo-rbx-host.exe --selftest roblox/tests/selftest.luau  ->  83 pass / 0 fail  (exit 0)
painel: mo-rbx-ui.exe sobe e fica vivo (medido 6.2 s, pid 13524) antes de ser encerrado
```

## Sweep do corpus (24 scripts, `--attach`, canal UM, timeout 20 s cada)

| | antes (v3.1.0) | depois (Color3) |
|---|---|---|
| carregou e executou (rc=0) | 12 | 12 |
| falhou (rc=1) | 11 | 11 |
| timeout (rc=124) | 1 | 1 |
| **primeiro bloqueio dominante** | `Color3.fromRGB` (5 scripts) | `game:GetObjects indisponivel` (5 scripts, linha 756/874/117) |

O que importa não é a contagem e sim **onde** os scripts param: os 5 que morriam em
`Color3.fromRGB` (linha ~38/490) agora chegam à **linha 756/874/117** — a carga do modelo de GUI
(`game:GetObjects("rbxassetid://…")`), que é a fronteira de desenho (exige heap do cliente,
in-process). Os 12 que "carregam" são scripts curtos de teste (`test`, `bite`, `on fait un test de
plus`) e o `Hub.lua`, que roda até a decisão do próprio script
(`[VoidHub] No script for this game`).

**Ledger de veredito** (`tool/corpus/verdict.py`): 24 scripts com veredito **de máquina**
(12 `ran=yes`, 12 `ran=no`), todos com arquivo de log como evidência. `FUNCIONA = 0/24` porque
`ui` e `feature` dependem do veredito do dono — nenhum script ainda subiu UI.

## Known issues (explícitos)

1. **`game:GetObjects` é o bloqueio dominante** (5 de 24) — fronteira de desenho: carregar o modelo
   da GUI exige instanciar no heap do cliente (in-process). Nada mudou aqui.
2. **`Rect` não existe** — `lib/windui.lua:38` morre em `Rect.new(512,512,512,512)`. Gap novo, nomeado.
3. `test2.lua` falha por ser fragmento de teste (precisa do `akkiwiCfg` dele), não por defeito nosso.
4. `storage-hunters-open-world.lua` segue na classe do `missing argument #1` (script ofuscado).
5. `grow-a-chicken-fighter.lua` estoura o timeout de 20 s (loop longo): `ran=no` é medido, não
   ausência.
6. Os 12 `roda_sem_feature` são scripts de teste curtos: rodam, não têm UI nem feature — não contam
   como compatibilidade.

## Artefatos e hashes

| arquivo | SHA-256 |
|---|---|
> **Atenção:** o hash do host abaixo é **artefato não reproduzível** — a build desta release
> rodava sem `/Brepro` e o `cl.exe` grava timestamp no PE. Hash canônico a partir da v3.2.1.
>
> | arquivo | SHA-256 |
| `C:\hv\mo-rbx-host.exe` (**HASH INVALIDO** — build nao rodava; ver v3.2.2) | `1f3f92fea687a7462db44e5fab684437f5761eeecafab657f06d026e5e39a5b6` |
| `C:\hv\mo-rbx-ui.exe` (**HASH INVALIDO** — idem) | `6c0440b31d0f0b091a7419553c94e891524032f68cb7843944980dacf8d63f4a` |
| `C:\hv\mo-client.dll` (inalterado) | `a46c86d16e1bb3537c65748c3e10e8653584f0e9fff5bdda7a4ee7119cf63bb3` |

Código: `roblox/src/mod_instance.cpp` (novo, 600+ linhas), `roblox/include/rbx_instance.h` (novo),
`roblox/src/mo-rbx-ui.cpp` (perdeu a cópia), `roblox/src/rbx_modules.cpp` (manifesto),
`roblox/src/mo-rbx-host.cpp` (ordem canal→registro), `roblox/build/{build-host,build-ui}.bat`.
Logs do sweep: `C:\hv\logs\sweep2\` (24 arquivos + `RESULTS.txt`).
