# MCP NATIVO — receita operacional medida (v1.56)

Dois servidores, dois papéis. `robloxstudio` (53 tools) = Studio/vivo; `hv2` (61 tools) = produto HV-1 (offsets,
ledger, execução, delta de UI). O `StudioMCP.exe` por stdio só continua útil onde é preciso **ler fonte do disco e
devolver SHA** (autoria); todo o resto passa pelas tools nativas.

## 1. Ciclo de playtest

```
mcp__robloxstudio__get_connected_instances            -> instance:yj2-8l0 (placeId 70436455086277)
mcp__robloxstudio__solo_playtest action=status
mcp__robloxstudio__solo_playtest action=start mode=play timeout=90
mcp__robloxstudio__solo_playtest action=stop  timeout=30
```
`roles` devolvidos no start: `["edit","server","client-1"]`. `execute_luau` aceita `target="client-1"` para rodar
**no cliente** (não no Edit).

## 2. Ler estado na VM viva (o instrumento principal)

```
mcp__robloxstudio__eval_client_runtime {code}     # roda no VM do cliente, compartilha o require cache
```
Regras medidas:

- **`CoreGui` é `nil` para um LocalScript** (identidade 2): `pcall(function() return game:GetService('CoreGui') end)`
  devolve `ok=true, nil`. Indexar o resultado estoura (`attempt to index nil with 'FindFirstChild'`).
  Todo código que toca `CoreGui` precisa de guarda e de fallback para `PlayerGui`.
- `chr()` não existe em Luau (é `string.char`); `#instance` não existe (é `#instance:GetDescendants()`).
- `AbsolutePosition` não existe em `UIListLayout`/`UICorner`: filtre por `c:IsA('GuiObject')` antes de ler posição.
- Retorne **string** (tabela não serializa de forma útil).

## 3. Clique real em GuiButton (D3)

`simulate_mouse_input` (input do OS) **não** serve para GuiButton neste cliente: o primeiro clique virou
**arrasto** e moveu a janela ~480 px. O caminho que fecha é o virtual input, no script do clique:

```lua
local inset = game:GetService('GuiService'):GetGuiInset()
local p = Vector2.new(o.AbsolutePosition.X + o.AbsoluteSize.X/2 + inset.X,
                      o.AbsolutePosition.Y + o.AbsoluteSize.Y/2 + inset.Y)
local vi = game:GetService('UserInputService'):CreateVirtualInput()
vi:SendMousePosition(p)                         -- move primeiro
vi:SendMouseButton(p, Enum.UserInputType.MouseButton1, true)
vi:SendMouseButton(p, Enum.UserInputType.MouseButton1, false)
```

- **Some o `GuiInset` mesmo com `ScreenGui.IgnoreGuiInset = true`** (medido: sem somar, o clique cai 58 px acima e
  nenhuma transição acontece; com `inset=(0,58)` as 5 transições acontecem).
- `SendMouseButton(position, button, isDown)` — a posição é o 1º argumento. `SendPointerAction(position, dict)`
  aceita só `{Wheel|Pan|Pinch}`; não existe a forma `(tipo, estado, pos)`.
- **Releia a posição no MESMO script do clique**: a janela se move entre chamadas (arrasto/re-layout).
- Deixe para trás de cada clique: valor **antes** e **depois** do atributo que o próprio script expõe; e rode um
  **controle** (clique em área vazia → 0 mudança).

## 4. Logs e captura

```
mcp__robloxstudio__get_runtime_logs {filter='Features amarradas', tail=5, cursor}
mcp__robloxstudio__capture_screenshot {format='png'}
```
O console do Studio é **cumulativo**: filtre pelo texto da rodada. `capture_screenshot` devolve também
`studioFastPathUnavailable` quando o CaptureService não pode capturar o DataModel — a imagem ainda vem.

## 5. Autoria (quem ainda usa o caminho stdio)

`roblox/tool/place_author_v155.py --sibling=<arquivo> [--only-sibling] [--only-client] [--client=<arquivo>]`
autora `HVClient_v155` (LocalScript), o irmão `script` (ModuleScript) e `HVRelay_v155` (Script), liga
`HttpService.HttpEnabled`, lê o `Source` de volta e publica `sha_src == sha_readback` dos três. Fecha com exit 0.

## 6. Cross-check institucional

`mcp__hv2__hv_ui_delta {project, control=true}` faz settle + snapshot + delta + new_guis + ret_type e o controle no
mesmo comando (~148 s por modo). Medido em 2026-11-21: `before=643` no controle (o mesmo 643 do instrumento
independente), `delta=0`, `same=true`. Use-o quando precisar de número de fora do meu harness.

`mcp__hv2__hv_where` devolve sessão + cadeia do DataModel + offsets vivos/refutados + próximo passo em **1**
chamada — é o primeiro comando de qualquer rodada que dependa do cliente.

## 7. Bundle do projeto do dono (reprodutível)

```
C:/hv/darklua/darklua.exe process main.luau  _main.bundle.lua  -c roblox/tool/rbxcc/bundle.json5   # 54.839 B
C:/hv/darklua/darklua.exe process script.luau _script.bundle.lua -c roblox/tool/rbxcc/bundle.json5 # 26.414 B
```
`_main.bundle.lua` sai **byte-idêntico** ao `_t.lua` medido na v1.54. A variante diagnóstica do irmão
(`v155_sibling_guarded.lua`) é gerada por `gen_sibling_guarded.py`, que copia `src/` para `src_guarded/` e aplica
só dois consertos (CoreGui tolerado; container cai no PlayerGui).