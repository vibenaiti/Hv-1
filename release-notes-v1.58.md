# HV-1 v1.58 — EXECUTOR HOST-SIDE NO CLIENTE REAL (RobloxPlayerBeta.exe pid 20060)

> Base: `57d7ad8` (v1.57). **A v1.55 é do outro escritor**; esta rodada é a **v1.58**.
> **Mudança de métrica desta ordem**: evidência só vale com `client_pid == pid do RobloxPlayerBeta.exe`.
> O `FUNCIONA` da v1.57 foi medido no playtest do Studio → fica **bench-only** e o veredito é **reescrito** aqui.
> Studio = bancada; cliente real = produto. Injeção no cliente real segue **refutada por medição** (não reaberta).

## D0 — o PAR roda na VM do host anexado ao cliente real: ACEITE FECHADO

`roblox/tool/probes/p_v158_d0d1.lua`, `mo-rbx-host.exe --attach` em **pid 20060**
(`hv1.target_pid=20060`; `hv1.pid` = o host), com `script` / `require` / `WaitForChild` fornecidos pelo host
(o `ModuleScript` irmão carrega o fonte do `script.luau`; `require` compila e cacheia).

```
D0 run=true ret=table ms=74        (2 execucoes com binarios diferentes: 71 e 74 ms)
[INFO] 🚀 Features amarradas aos elementos nativos da UI.      <- log do PROPRIO projeto (Controller.Initialize)
HOST slots=76 classes=[Folder=3,Frame=7,LocalScript=1,ModuleScript=1,ScreenGui=2,ScrollingFrame=6,
                       TextButton=7,TextLabel=3,UICorner=25,UIGridLayout=1,UIListLayout=6,UIPadding=5,UIStroke=9]
bridge slots=76 created=99 cframe_writes=27 readback_fail=0 handlers=2
events conexoes=22 ativos=22 disparos=0 erros=0
```

**Iteração de API desta rodada (um erro por vez; conserto no HOST, nunca no script do dono):**

| # | erro exato | causa medida | conserto no host |
|---|---|---|---|
| 1 | `invalid argument #2 to 'cs_addtag' (RBX.Instance expected, got Instance)` | a camada de instância só aceitava VA viva; objeto do host é outra família | `any_ref()` + `rbx_bridge_ref_of()` (`rbx_bridge_api.h`) — CollectionService aceita as duas |
| 2 | `owner_main:1017: attempt to index nil with 'Connect'` (`dragZone.InputBegan`) | objeto do heap do host não tinha **evento** | `rbx_bridge_events.inc`: 35 eventos + `Connect/Once/Disconnect`, `hv1.bridge.fire_event`, `events_stats` |
| 3 | `owner_main:1275: attempt to call missing method 'GetPropertyChangedSignal'` | método ausente | `GetPropertyChangedSignal` → sinal `Changed:<prop>`; `WaitForChild` (teto 0,2 s), `FindFirstChildOfClass`, `GetDescendants` |
| 4 | `line 247: attempt to index nil with 'Connect'` **no irmão** (`LogService.MessageOut`) | evento pedido a objeto **VIVO** não passava pelo fallback (a leitura de memória devolvia nil antes) | fallback de evento movido para o TOPO do `br_index`; chave unificada `uint64` (VA viva **ou** id do host); `bridge_event_signal()` também no `inst_index` |

## D1 — as classes da biblioteca: 10/10 com leitura/escrita/readback

```
ScreenGui       create=ok name=true parent=true size=roundtrip visible=roundtrip
Frame           create=ok name=true parent=true size=roundtrip visible=roundtrip
TextLabel       create=ok name=true parent=true size=roundtrip text=roundtrip visible=roundtrip
TextButton      create=ok name=true parent=true size=roundtrip text=roundtrip visible=roundtrip
ScrollingFrame  create=ok name=true parent=true size=roundtrip visible=roundtrip
UICorner        create=ok name=true parent=true size=roundtrip visible=roundtrip
UIStroke        create=ok name=true parent=true size=roundtrip visible=roundtrip
UIListLayout    create=ok name=true parent=true size=roundtrip visible=roundtrip
UIPadding       create=ok name=true parent=true size=roundtrip visible=roundtrip
UIGridLayout    create=ok name=true parent=true size=roundtrip visible=roundtrip
```
`readback_fail=0`; `Instance.new` não devolve "indisponivel" (a porta de falha da v1.8 virou histórica: o factory
host-side é o que roda quando `hv1.bridge.install_factory()` está ligado).

## D2 — RENDERER: NÃO entregue nesta rodada (declarado)

O `mo-rbx-ui` desenha o **próprio painel** (GDI), não a árvore de slots do host. Falta mapear `BrSlot`
(size/position/color/text/visible) para GDI sobre a janela do cliente e ligar input ao `hv1.bridge.fire_event`.
Sem isso não existe "janela visível sobre o jogo" no cliente real: o que há hoje é a árvore no heap do host,
medida por classe acima, e o teste de clique do **Studio** (v1.57, bench-only).

## D3 — Drawing/ESP: NÃO entregue; dois gaps nomeados e medidos

Medido com `roblox/tool/probes/p_v158_d3_drawing.lua` no cliente real (pid 20060):

```
cam=Camera (0x18B2003C4F0) | FieldOfView=70.0 (GRAUS) | ViewportSize=2560x1017 | alvo=TrainingDummy dist=19.8
WorldToViewportPoint -> 0,0 z=0        <- GAP 1: o host devolve 0,0 (o aceite exige "não visível", nunca 0,0)
box_proj=0.0 vs box_tan=183.3          <- consequência do gap 1
Drawing=nil                            <- GAP 2: Drawing é registrado por mo-rbx-ui.cpp (processo do OVERLAY), não pelo CLI host
```

`Drawing` **existe no produto** (`--status`: `drawing partial 4 funcs — overlay GDI; Text/Square/Line`), mas vive no
`mo-rbx-ui.exe`, que é quem cria a janela `g_esp` (WS_EX_LAYERED|TRANSPARENT|TOPMOST) e pinta por GDI. Ou seja: D3 é
trabalho no overlay, não no CLI; e a caixa depende de consertar o `WorldToViewportPoint` do host (gap 1) e usar
projeção de 2 pontos — a fórmula `tan(fov/2)` mediu **1,51x** acima na v1.56.

## D4 — segundo externo: NÃO executado (declarado)

Sem renderer, rodar um externo do corpus no cliente real mediria só o ponto de morte — útil, mas é uma rodada
própria. A classificação por identidade já está medida em texto: `roblox/tool/corpus/corpus_classify.py`
(faixas i/ii/iii = **4/11/23**; JSON em `C:/hv/corpus_class.json`).

## D5 — veredito e entrega

- `verdict.py record wave123/main.luau --ran yes --ui no --feature no`, evidência = este arquivo, nota:
  a evidência da v1.57 é **bench-only**; no cliente real o par roda e `Initialize` executa (host-side), mas não há
  renderer. `FUNCIONA` volta a **0** — a régua mudou, não o produto.
- `verify-all`: o check deixou de afirmar `funciona>=1` e passou a afirmar `total==38`, **publicando** `funciona`
  no output (número que muda por medição não pode ser pin de gate).
- Diferença de API fechada nesta rodada: 4 consertos no host. Gaps que permanecem no laudo: `Enum.*` sintético,
  `CollectionService` é registro local, `Highlight` não existe host-side.

## Pontos fracos (obrigatórios)

1. **1 cliente, 1 lugar**: pid 20060, place 70436455086277 — amostra de sessão.
2. **D2/D3/D4 não entregues** — `ui`/`feature` no cliente real dependem deles.
3. **`FUNCIONA` caiu de 1 para 0** por mudança de régua (bench → cliente real), não por regressão.
4. **Inventário do `PlayerGui` real mistura o que o jogo já tinha** (`=5173` objetos sem ClassName legível + a UI
   viva do ActionMMO); o número autoritativo é `HOST slots=76` por classe.
5. **`WaitForChild` no host não tem scheduler**: poll curto (0,2 s) + `Sleep(1)`; script que cede para sempre
   travaria a thread do host (medido no bench: 100 s sem devolver).
6. **`Enum`/`CollectionService` sintéticos** aparecem como "quase funciona" — declarados, não silenciados.

## Binários (hashes medidos nesta entrega)

- `mo-rbx-host.exe` — `f1b34994f2cadb3cc97107e8ad3228fd64a86587cc87c48a358ce7de589d78ab`
- `mo-rbx-ui.exe` — `9bb59ce06b5af791c36343eb8933d696157ed46d036d0329988858d0bbe7bc00`
- `mo-client.dll` — `a46c86d16e1bb3537c65748c3e10e8653584f0e9fff5bdda7a4ee7119cf63bb3`
- `hv1_native.dll` — `dc484c144676933a8d2b5b2ac686d2ff6123d03fffae0fb11139a116fc5b0889`
- `bridge_target.exe` — `bc864774bea924a4ba3f85e8acaab831b5e0ca184c8adf4cdefdb5b2d2541966`

`version.json` = **1.58** e `roblox/include/rbx_version.h` (`RBX_EXECUTOR_VERSION`/`RBX_CLI_VERSION`) = **1.58**.
Hashes medidos DEPOIS do ultimo build (regra: nota escrita depois do build; o pin do `hv1_native.dll` mudou
de `99768c6d` para `dc484c14` quando o `build-native.bat` rodou).