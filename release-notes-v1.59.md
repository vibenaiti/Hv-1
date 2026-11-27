# HV-1 v1.59 — RENDERER HOST-SIDE no CLIENTE REAL (RobloxPlayerBeta pid 20060). Studio fora.

> Base `0320a14` (v1.58). **v1.55 é do outro escritor**; esta é a **v1.59**.
> Nenhum número desta entrega vem de `solo_playtest`: tudo é `mo-rbx-host.exe --attach` no **pid 20060**.
> Injeção no cliente continua refutada (não reaberta); API de executor não é emulada.

## D0 — identidade do alvo (2 invocações, mesmos números)

```
pid=20060  base=0x7FF62C4B0000 (140695281795072)  build=pe-4F25C703-154566656
place=70436455086277  game=10774946977  datamodel=1696975253184  workspace=1696607318224
regions=1581  readable_bytes=72.396.800 / 72.392.704 (as duas invocações)
host=19440/18008/21264 (muda por execução)  target=20060 (estável)
```
Sonda: `roblox/tool/probes/aob_live.py 20060 dm` (caminho `anchored(log+studio)`); par host/target por `hv1.pid`/`hv1.target_pid`.

## D1 — RENDERER: o que o script criou é desenhado a partir do BrSlot

Implementado: `roblox/src/rbx_slots_render.{h,cpp}` (GDI puro, sem janela — serve memória e overlay) +
`bridge_ui_snapshot()` + `hv1.bridge.slots_render(w,h)` na Ponte. Propriedades de UI que faltavam no `BrSlot`:
`Position/Size` (UDim2 → px + escala), `BackgroundColor3`, `TextColor3`, `TextSize` — leitura **e** escrita com
readback, via `rbx_udim2_parts`/`rbx_color3_parts` (donos dos tipos ficam no `mod_instance.cpp`).

Medido no cliente real (2 execuções, binários 1.58 e 1.59):

```
PAR run=true ret=table                     (o par do dono roda; Initialize executa)
SLOTS 65  [Folder=2 Frame=6 LocalScript=1 ModuleScript=1 ScreenGui=1 ScrollingFrame=5 TextButton=6
           TextLabel=2 UICorner=24 UIListLayout=5 UIPadding=4 UIStroke=8]
RENDER nodes=17 classes=5 skipped=3        (1280x720, DC de memória)
RENDER100 p50=477,6 us  p95=608,2 us  min=446,9  max=846,1     (3a medicao, binario final)
primeiro passe (frio, cria fontes) = 4.272-10.530 us
CONTROLE (factory desligado, sem bundle): SLOTS 0 -> RENDER nodes=0 classes=0 us=6,5
```

**Leitura honesta de `nodes=17`:** são os slots com `Visible=1` **e** rect não degenerado. `skipped=3` cobre
invisível/rect vazio; os outros ~45 slots de UI não entram porque `visible` nasce 0 no slot criado pela Ponte
(a biblioteca do dono só marca Visible em parte da árvore) — é o primeiro ajuste do próximo passo.

## D2 — INPUT: NÃO entregue (declarado)

O overlay é `WS_EX_TRANSPARENT` (click-through) e não recebe WM_LBUTTON*. A bomba de input planejada não rodou:
hit-test por `GetCursorPos` + `GetAsyncKeyState` no tick, disparando `hv1.bridge.fire_event(slot,"MouseButton1Click")`.
Nada disso foi medido ainda — **não há número de clique nesta entrega**.

## D3 — ESP no cliente real: NÃO entregue (declarado)

`WorldToViewportPoint` do host devolveu **0,0 z=0** (v1.58, medido) e `Drawing` só existe no `mo-rbx-ui`
(processo do overlay), não no CLI. Desenhar caixa por projeção de 2 pontos depende destes dois consertos.

## D4 — latência/estabilidade 5 min: NÃO executado (declarado)

Sem D2/D3 não há bomba nem render contínuo para medir 5 min. O que existe: custo do passe isolado (D1 acima) e
`readback_fail=0`, 0 escrita no cliente (a Ponte só escreve no heap do host nesta via).

## D5 — corpus no cliente real: NÃO executado (declarado)

A classificação por identidade (4 faixa-i / 11 faixa-ii / 23 faixa-iii) está medida em texto
(`roblox/tool/corpus/corpus_classify.py`). Rodar cada um no host exige o runner por script (não feito).

## D6 — entrega

`version.json` = **1.59**, `rbx_version.h` = **1.59**; `docs/HOST-RENDERER.md` com API → desenho → limite;
gate: ver `scripts/run_tests.sh` desta rodada (15 suítes) + `verify-all`.

## Pontos fracos (obrigatórios)

1. **1 máquina, 1 build** (`pe-4F25C703`); offsets são version-locked.
2. **O que o host desenha não é o engine**: Highlight/silhueta, animação e física continuam no cliente.
3. **17 de 65 slots desenhados**: `visible` nasce 0 no slot criado pela Ponte (ajuste conhecido).
4. **Widgets de CoreGui** do jogo não são nossos.
5. **D2/D3/D4/D5 não entregues** — os aceites de input, ESP, latência e corpus seguem abertos.
6. **Regressao encontrada e corrigida na propria rodada**: linkar o renderer DENTRO do `hv1_native.dll` fez o
   mapper cair (medido: `verde=0`, `host_alive=0`, `imports=219`); o renderer passou a ser registrado por
   ponteiro (`bridge_set_slot_render`), so' no host e na UI, e o DLL voltou a `imports=216 / verde=1`.
   **Linha de registro no `mo-rbx-ui` IMPLEMENTADA** (includes + `rbx::bridge_set_slot_render(&slots_render)` apos `rbx::register_all`) — o hash da UI foi reapinado.
7. **Dedupe de UI** (v1.14) pode fundir nós de mesmo (classe,nome,pai): `TextLabel=2` num projeto com 7 toggles é
   suspeito e precisa de medição própria antes de virar conclusão.

## Binários (hashes medidos nesta entrega)

- `mo-rbx-host.exe` — `fa5a6d6a572870cefa0c84dfb5a1b272767fd3ec40386dbf7de2adeb975f2294`
- `mo-rbx-ui.exe` — `dc25710c7489ccd1f37f325dc0983a688e642ad49821f61198af2aee573507e0`
- `mo-client.dll` — `a46c86d16e1bb3537c65748c3e10e8653584f0e9fff5bdda7a4ee7119cf63bb3`
- `hv1_native.dll` — `dd900aa02edeb561b9d9e8830dacdcfdff06de1d8910af54b7cccb28b4ae38a0`
- `bridge_target.exe` — `07c3c0d6f25aa25956615ff15ba32a1e23e957ec009d0029278014dd2df13d4f`