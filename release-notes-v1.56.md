# HV-1 v1.56 — FEATURE NA VM DO CLIENTE: o irmão é o elo, `CoreGui` é o bloqueio, a janela opera (5 transições)

> **Numeração**: a **v1.55** desta linha foi entregue pelo outro escritor (MCP v2.5.0: 45→61 tools, ledger de
> rejeição, `hv_doctor`, `hv_ui_delta`, 15 suítes 736/0/9, HEAD `3ac1f0b`). Esta entrega **não tocou** nenhum
> arquivo dele; ocupa o número seguinte, **v1.56**, e usa as tools que ele publicou.
> Base desta rodada: `3ac1f0b`, tree limpa, canônico 15 suítes **736/0/9** + verify-all **21/0/0**.

Ordem v1.56: parar de entregar código e passar a **autorar o par que o projeto espera** (LocalScript + ModuleScript
irmão `script` com `Initialize`), medindo o anexo do ESP e a operação da janela por **input injetado**, com
controle negativo. Bancada: playtest do Studio no place do dono (**70436455086277**), cliente
`Massachusetz_pt` uid `4960247074`.

## Adaptação ao MCP novo (o que mudou no fluxo de trabalho)

O `robloxstudio` (53 tools) e o `hv2` (61) passaram a ser o caminho principal; o `StudioMCP.exe` por stdio ficou
só na **autoria** (`place_author_v155.py`, porque ela precisa ler fonte do disco e devolver SHA):

| antes (v1.54) | agora (v1.56) |
|---|---|
| `start_stop_play` via stdio | `solo_playtest action=start/stop` |
| `get_console_output` (cumulativo) | `get_runtime_logs filter=... tail=N` (com cursor) |
| ler estado por relay/local script | **`eval_client_runtime`** — Luau dentro da VM viva, com `require` cache |
| clique por `simulate_mouse_input` (OS) | **`execute_luau target=client-N` + `UserInputService:CreateVirtualInput()`** |
| captura manual | `capture_screenshot` (2346x778) + leitura por visão |
| delta de UI só no nosso harness | `hv2:hv_ui_delta` (cross-check institucional) |

Assinaturas medidas (a doc oficial confirma, e errar custa chamada):
`SendMousePosition(Vector2)` · `SendMouseButton(position, button, isDown)` ·
`SendPointerAction(position, {Wheel|Pan|Pinch})` — **não** existe `SendPointerAction(tipo, estado, pos)`.

## D0 — a premissa "o irmão é o elo": confirmada na busca, refutada como bloqueio

| passo | medição |
|---|---|
| par autorado (Edit) | `HVClient_v155` LocalScript **62.420** chars + ModuleScript `script` **26.235** chars + relay `HVRelay_v155` **1.092** · `sha_src == sha_readback` nos três · exit 0 (90 s) |
| irmão na VM do cliente | `sib=ModuleScript` (`PlayerScripts:FindFirstChild("script")`) |
| `require(sibling)` **original** | **FALHA**: `Players....PlayerScripts.script:357: attempt to index nil with 'FindFirstChild'` |
| `game:GetService('CoreGui')` num LocalScript | `pcall` **ok**, retorno **nil** (`cg_type=nil`) — CoreGui é nil na identidade 2 |
| efeito no bundle | o `pcall(require)` do `main.luau` engole o erro → `Initialize` nunca roda → **0 abas novas, 0 Highlight** (`PlayerGui` 579 → 579) |
| variante guardada (2 consertos) | `require` ok → `Controller.Initialize` roda: **579 → 643 nós (+64)**, abas `Farm_Content (17 nós)`, `Combate_Content (9)`, `Screen_Content (25)` |
| prova no console do próprio projeto | `[00:26:26] [INFO] 🚀 Features amarradas aos elementos nativos da UI.` (último `Logger.log` de `Controller.Initialize`) |

**Veredito D0:** o irmão **é** o elo (o bundle o procura e chamaria `Initialize`); o bloqueio real é **defeito de
runtime do código do dono** — `visuals.luau:3` pega `CoreGui` (nil no cliente) e `:31` o indexa no load do módulo.
Conserto = **2 linhas** (container tolerante a `CoreGui` nil, caindo no `PlayerGui`), aplicado numa **variante**
(`src_guarded/` → `v155_sibling_guarded.lua`, 26.980 B, sha `96bef396098eec02`); o original ficou intocado
(`v155_sibling.lua`, 26.414 B, sha `7fe35e55412276c7`). Reprodução dos bundles: `gen_owner_v155.py` +
`gen_sibling_guarded.py` (darklua 0.19.0 + `rbxcc/bundle.json5`; o bundle do `main.luau` sai **byte-idêntico** ao
`_t.lua` que a v1.54 mediu: 54.839 B).

## D1 — ESP: Highlight no DataModel, não no PlayerGui

| estado | Highlight no DataModel | pasta `Glorybound_ESP_Cache` |
|---|---|---|
| antes do `Initialize` (bundle, toggle off) | **0** | 0 (criada, vazia) |
| depois do clique no switch ESP (`CLICK2`) | **1** — `Adornee = Workspace.TrainingDummy`, `FillColor` 255,100,0 | **1** |
| depois do clique de desligar (`CLICK1`) | **0** | **0** |
| CONTROLE (harness sem bundle) | **0** | ausente |

Instrumento errado, medido e descartado: contar "modelos com filho `GloryHighlight`" dá **0 com o ESP ligado**,
porque `applyESP` parenta o Highlight na **pasta** (`highlight.Parent = Visuals.ESPFolder`), não no modelo.

## D3 — a janela opera: 5 transições medidas + 1 controle

Coordenada = `AbsolutePosition + AbsoluteSize/2 + GuiService:GetGuiInset()`. **O inset soma mesmo com
`ScreenGui.IgnoreGuiInset = true`** (medido: sem somar, o clique cai 58 px acima e não muda nada; com
`inset=(0,58)` as 5 transições acontecem).

| # | alvo | antes | depois |
|---|---|---|---|
| 1 | switch ESP (2304,362) | `sw=0,162,255` (ON) `cache=1` | `sw=40,39,49` (OFF) `cache=0` |
| 2 | switch ESP (2304,362) | `sw=40,39,49` `cache=0` | `sw=0,162,255` `cache=1` |
| 3 | aba Farm (1856,228) | `active=Screen_Content` | `active=Farm_Content` |
| 4 | toggle × (2319,152) | `win=560x380 side=true cont=true toggle=[×]` | `win=220x38 side=false cont=false toggle=[＋]` |
| 5 | toggle ＋ (2149,323) | colapsada | restaurada `560x380` |
| C | **controle** área vazia (400,658) | `win=560x380 side=true cont=true active=Farm_Content cache=1` | **idêntico** (0 mudança) |

A janela **muda de posição entre leituras** (arrasto/re-layout): cada clique relê a posição no MESMO script.
`simulate_mouse_input` (OS) **não serve** para GuiButton aqui — o 1º clique virou arrasto e moveu a janela ~480 px.

## D2 — geometria: FOV, viewport e caixa (projeção como gabarito)

```
fov = 70.0 (graus, API)      viewport = 2346x778      alvo = Workspace.TrainingDummy.HumanoidRootPart
dist = 16.4 studs            W2S = 1132,366 z=16.4    caixa dentro do viewport: true
caixa por PROJEÇÃO (2 pontos, ±2.5 studs) = 111.5 px
fórmula tan(rad(fov/2))                   = 169.1 px  -> razão proj/fórmula = 0.660 (fórmula 1,51x maior)
fórmula com fov tratado como RADIANOS     = 249.9 px  -> 2,24x maior
```

Captura de evidência: `C:\Users\Administrator\AppData\Local\hermes\cache\images\img_ca89109bb5bc.png` (janela na
aba Farm, boneco laranja à esquerda). O aceite "caixa dentro da tela" **passa**; a comparação com a projeção real
mostra que a fórmula padrão de ESP **superestima a caixa em 1,51x** neste cliente — achado novo, declarado aberto.

## D4 — custo: os "5 s" eram o TIMEOUT do irmão ausente

| configuração | amostras (ms) | mediana | pior |
|---|---|---|---|
| v1.54: **sem** irmão | 5.033 | — | 5.033 (`WaitForChild("script", 5)` estourando) |
| com irmão **original** (require falha) | 2 | — | 2 |
| com irmão **guardado** | **3, 4, 3** | **3** | **4** |

**A premissa de D4 ("5.034 ms para 21 nós é caro") está refutada por medição**: 5.033 ms é o timeout de 5 s do
`WaitForChild`, não o custo da janela. Com o irmão presente, o corpo leva 3-4 ms. **D4b (diferir abas) não abre.**

## D5 — ledger

`wave123/main.luau` gravado **ran=yes, ui=yes, feature=no**, nota com o bloqueio nomeado
(`visuals.luau:3/31 CoreGui nil no cliente -> require falha`) e o número da variante que fecha (+64 nós, 1
Highlight, 5 transições). **Decisão declarada:** a métrica diz que `ui`/`feature` são **julgados pelo dono** e o
artefato do dono, como está, não entrega a feature; a variante entrega. Para virar o veredito, se o dono aceitar a
variante: `verdict.py record --name wave123/main.luau --ran yes --ui yes --feature yes --evidence <este arquivo>`.

Cross-check institucional: `hv2:hv_ui_delta` (tool da v1.55) no mesmo place devolveu `before=643` no modo
controle — o MESMO 643 que a minha medição independente (`eval_client_runtime`) contou com o par autorado —
`delta=0` no controle, `same=true` (len 2537 == 2537). Dois instrumentos, um número.

## Binários (hashes medidos nesta entrega)

- `mo-rbx-host.exe` — `b164b3ea18b0eb3dad708c17526ed856306f709cef04b8fab652a8480452a41a` (mudou por causa do bump 1.55 → 1.56 embutido; build imprime o próprio sha)
- `mo-rbx-ui.exe` — `a6397efadcd731bf7588d308ce2374e6e52b0f6ce9c3891c094eb32732d4a6c0` (inalterado)
- `mo-client.dll` — `a46c86d16e1bb3537c65748c3e10e8653584f0e9fff5bdda7a4ee7119cf63bb3` (inalterado)
- `hv1_native.dll` — `f581568367e691343aab1673e5da99eaa63d43e819f3be47bae203c54235105a` (determinístico, 2 builds)
- `bridge_target.exe` — `9208c9fd3fe655c876aee8e7db41459cb367df71847d5404f783c5697fee2add` (não determinístico; no modo com build o gate compara presença + pin documentado)

`version.json` = **1.56** e `roblox/include/rbx_version.h` (`RBX_EXECUTOR_VERSION`/`RBX_CLI_VERSION`) = **1.56**
(as duas fontes, como o `verify-harden` exige).

## Pontos fracos (medidos)

1. **1 lugar (70436455086277), ~12 ciclos de playtest** — amostra de sessão, não de N máquinas.
2. **A feature fecha com uma VARIANTE de 2 linhas**, não com o código do dono como está; sem aceitar a variante,
   `feature=no` permanece.
3. **`user_id` do relay vem do `Player` do servidor** — se o servidor mentir, o número não detecta.
4. **Highlight só em 1 modelo** (`TrainingDummy`): 4 modelos em `workspace`, 2 com `HumanoidRootPart` (o outro é o
   personagem local, ignorado por desenho). Não medi jogo cheio.
5. **Fórmula de caixa do ESP 1,51x acima da projeção real** — aberto; não sei ainda se é `FieldOfViewMode`
   (MaxAxis × Vertical) ou o `h=5` do alvo.
6. **Clique por coordenada é frágil**: a janela se move entre leituras; o protocolo é reler no mesmo script.
7. **`get_scene_analysis`/`search_objects` não foram usados** como contagem independente nesta rodada (a fonte foi
   `eval_client_runtime` + `hv_ui_delta`).
8. **Place deixado limpo**: `limpos_client=2 limpos_server=2` (destruídos `HVClient_v155`, `script`,
   `HVRelay_v155`, `HVPlace_*`); restam só os scripts do jogo. O dono que quiser rever a janela precisa reautorar
   o par (`place_author_v155.py --sibling=...v155_sibling_guarded.lua`).