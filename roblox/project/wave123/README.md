# Projeto do dono (Wave `123`) — cópia VENDORIZADA com o conserto da v1.57

Origem: `%LOCALAPPDATA%\Wave\Projects\123\src` (10 arquivos `.luau`). Aqui ficam só os dois arquivos que mudaram e
os dois bundles empacotados, para o conserto ficar versionado no repo.

## O que foi corrigido (e por quê)

No cliente real, `game:GetService("CoreGui")` devolve **nil** (o LocalScript roda na identidade 2). O projeto
pegava esse nil no load do módulo e o indexava, então `require(script)` estourava com
`...PlayerScripts.script:357: attempt to index nil with 'FindFirstChild'` e o `pcall(require)` do `main.luau`
engolia o erro: `Controller.Initialize` nunca rodava (0 abas, 0 ESP).

| arquivo | conserto |
|---|---|
| `visuals.luau` | `CoreGui` resolvido com `pcall` + `espContainer()` que cai no `PlayerGui`; `getESPFolder`/`folder.Parent` usam `espContainer()` |
| `script.luau` | acesso a `CoreGui` no toggle do Damage Meter guardado (o `or PlayerGui` que já existia não era alcançado porque o lado esquerdo estourava) |

Backup dos originais do dono: `src/_pre_v157/ORIG_visuals.luau` e `ORIG_script.luau` (fora do repo).
Script reprodutível: `roblox/tool/patch_project_fix.py`.

## Números (medidos 2026-11-21, place 70436455086277)

```
visuals.luau  4.548 -> 5.099 B      script.luau  3.266 -> 3.418 B
main.bundle.lua  54.839 -> 55.542 B (sha 37856eb6b5f36a1b)
script.bundle.lua 26.414 -> 27.117 B (sha 9eed4010db4ddc58)
cliente: PlayerGui 558 -> 643 (+85)   abas Farm(17)/Combate(9)/Screen(25)   corpo 2 ms
ESP: 1 Highlight no DataModel (Adornee Workspace.TrainingDummy, FillColor 255,100,0)
cliques: 5 transições medidas + 1 controle sem mudança (ver release-notes-v1.57.md)
```

## Para usar no Wave / em outro lugar

1. Leve `visuals.luau` e `script.luau` desta pasta para o `src/` do projeto.
2. Reempacote com darklua 0.19.0 + `roblox/tool/rbxcc/bundle.json5`:
   `darklua process main.luau _main.bundle.lua -c bundle.json5` e o mesmo para `script.luau`.
3. O `main` precisa rodar como **LocalScript** e o `script` precisa existir como **ModuleScript irmão com o nome
   `script`** no mesmo parent (o bundle faz `WaitForChild("script")` e chama `Initialize(window)`).

## Limite conhecido

O container do ESP passa a nascer no `PlayerGui` (não na CoreGui) porque `CoreGui` é nil para LocalScript. Num
executor com identidade elevada a CoreGui existe e o `espContainer()` a usa — o código serve nos dois mundos.