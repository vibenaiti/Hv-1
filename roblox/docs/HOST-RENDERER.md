# HOST-RENDERER — API host-side → o que desenha → limite (v1.59)

## Fluxo

```
script Lua  --->  Instance.new / propriedades      (VM do host, anexado ao RobloxPlayerBeta)
                     |
                     v
              BrSlot (heap do HOST: cls, name, text, posx/posy, sizex/sizey, escala, cores, visible, parent_ref)
                     |
              bridge_ui_snapshot()   ->  BridgeUiSlot[] (POD, sem expor BrSlot)
                     |
              slots_render(HDC,w,h)  ->  GDI: fundo, borda, texto; ordena por profundidade; QPC por passe
                     |
              mo-rbx-ui (overlay)    ->  mesmo HDC, janela WS_EX_LAYERED|TRANSPARENT sobre o cliente
```

## API (o que existe hoje, medido)

| símbolo | o que faz |
|---|---|
| `hv1.bridge.install_factory()` | roteia `Instance.new` para a Ponte (heap do host). Sem isso, `Instance.new` falha nomeado |
| `hv1.bridge.slots()` | inventário autoritativo: `{idx, class, name, parent_ref, remote_ref, is_ui}` |
| `hv1.bridge.slots_render(w,h)` | desenha a árvore num DC de memória e devolve `{nodes, classes, skipped, us, w, h}` |
| `hv1.bridge.fire_event(inst, nome, arg)` | dispara um handler registrado por `:Connect` (eventos da Ponte) |
| `hv1.bridge.events_stats()` | `{conexoes, handlers_ativos, disparos, erros_no_handler}` |

Propriedades de UI com **leitura e escrita + readback** no slot: `Name`, `Visible`, `Size` (UDim2 → px + escala),
`Position` (UDim2 → px), `BackgroundColor3`, `TextColor3`, `TextSize`, `Text`, `Parent`.

## O que o renderer desenha

- `Frame` / `ScrollingFrame` / `TextButton`: retângulo preenchido (`BackgroundColor3`) + borda (`UIStroke`/cor padrão).
- `TextLabel` / `TextButton`: texto (`Text`, `TextSize`), alinhado à esquerda com 6 px de padding.
- Ordem: pai antes de filho (profundidade calculada subindo `parent_ref` até 8 níveis).
- Rect absoluto: soma das `Position` dos ancestrais + `scale * rect_do_pai` + `Size` próprio.
- `visible = 0` ou rect degenerado → `skipped` (não desenha).

## Custo medido (1280×720, DC de memória, cliente real pid 20060)

```
projeto do dono: 65 slots de UI -> 17 desenhados / 5 classes / 3 pulados
                 p50 = 526,3 us   p95 = 773,5 us   (100 passes; 1o passe frio 4.272-10.530 us)
controle (sem bundle): 0 slots -> 0 desenhados, 6,5 us
```

## Limite (o que este caminho NÃO faz)

- **Não é o engine**: `Highlight`/silhueta, animação, física e o render 3D continuam no cliente. O host desenha
  apenas a árvore de GUI que ele mesmo criou.
- **CoreGui do jogo** (chat, topbar, HUD do próprio ActionMMO) não é nosso e não aparece no snapshot.
- **Input ainda não**: o overlay é `WS_EX_TRANSPARENT`; a bomba (hit-test + `fire_event`) está planejada e não medida.
- **`visible` nasce 0** no slot criado pela Ponte — a biblioteca do dono só marca parte da árvore; por isso 17 de 65.
- **Dedupe de UI** (v1.14) pode fundir nós de mesma (classe, nome, pai) — `TextLabel=2` num projeto com 7 toggles é
  suspeito e precisa de medição própria.
- **Version-locked**: os offsets (câmera, instância) são da build `pe-4F25C703`; build nova exige re-medir RVA.