# UI — padrão visual NULL SIGNAL

Referência única: o **NullSignal** (o print em `C:\Users\Administrator\Desktop\…`, 620×431).
Nada aqui deriva de outro produto. As cores foram **medidas no PNG** com um leitor próprio
(`pngstats.js`), não estimadas por olho.

## Tokens (fonte: `src/ui_theme.h`)

| Papel | Hex medido | RGB |
|---|---|---|
| fundo da janela | `#0b0d12` | 11, 13, 18 |
| cartões | `#13171f` | 19, 23, 31 |
| superfície ativa (pill/hover) | `#191d28` | 25, 29, 40 |
| borda forte | `#2f3849` | 47, 56, 73 |
| borda suave | `#272f41` | 39, 47, 65 |
| CTA (indigo) | `#7488cf` | 116, 136, 207 |
| CTA hover | `#8c9ede` | 140, 158, 222 |
| ok / online | `#59ba8d` | 89, 186, 141 |
| alerta | `#ffa630` | 255, 166, 48 |
| texto | `#ebeff6` | 235, 239, 246 |
| texto secundário | `#8b93a7` | 139, 147, 167 |
| rodapé | `#606778` | 96, 103, 120 |

Tipografia: **Segoe UI** (título 20 bold, seção 13 bold, corpo 10, label 8 bold) e
**Consolas** (editor 10, log 9) — as mesmas famílias do Null.

## Layout (820×648, sem borda, topmost, arrastável pelo header)

```
+----------------------------------------------------------------------+
| [HV] HV-2            [* ATTACHED  pid 11884]        >   i   -   x     |  68
|      Roblox M/O executor                                              |
+----------------------------------------------------------------------+
| (EXECUTOR) (SCRIPTS) (INFO)                                          |  pills 32
+----------------------------------------------------------------------+
| + Script ------------------------------------------------------+      |
| | cole o codigo e clique EXECUTE                               |      |
| | +--------------------------------------------------------+   |      |
| | | editor (Consolas, unicode, scrollbar escura)            |   |      |
| | +--------------------------------------------------------+   |      |
| | [EXECUTE] [CLEAR] [RELOAD] [SAVE]                             |      |
| +--------------------------------------------------------------+      |
| + Output ------------------------------------------------------+      |
| | log ao vivo (auto-scroll)                                    |      |
| +--------------------------------------------------------------+      |
+----------------------------------------------------------------------+
| * HV-2  WS 55.0 >> 55.0 [LOCK]          pipe hv2-ctl active  v2.3.0 |  46
+----------------------------------------------------------------------+
```

- Header: logo desenhado em GDI (marca própria "HV"), wordmark, chip de estado com dot
  verde (`#59ba8d`) ou laranja, e os ícones `>` (executa), `i` (aba INFO), `-`/`x` (ocultam).
- Pills de aba: 32 px de altura, raio 16, ativa em `PanelAlt` + borda; hover em `PanelBack`.
- Botões: primário = CTA indigo com texto escuro; secundário = `PanelBack` com borda.
- Editor e log são controles **Unicode** (UTF-8 ⇄ UTF-16); o Luau segue recebendo UTF-8.

## Abas

| Aba | Conteúdo |
|---|---|
| EXECUTOR | editor + EXECUTE/CLEAR/RELOAD/SAVE + log |
| SCRIPTS | duas listas (LOCAL em `rbx-scripts`, LIBRARY em `rbx-scripts\library`) + RUN LOCAL / RUN LIB / RUN URL / REFRESH + campo de URL + FETCH / AUTOLOAD + log |
| INFO | versão, módulos/funções, pid/base, place/job, WS/JP, overlay/painel, canal, scripts dir, teclas (2 Hz) |

## Flicker (corrigido na 2.3.0)

Duas causas, ambas atacadas:

1. **Repintura a 20 Hz.** O loop chamava `InvalidateRect` a cada 50 ms mesmo sem mudança.
   Agora o footer só invalida quando o texto muda (`strcmp`), e a aba INFO invalida a 2 Hz.
2. **Sem buffer.** A pintura ia direto para a tela. Agora `panel_paint` monta o frame num
   `CreateCompatibleDC` + `BitBlt` (buffer duplo), e `WM_ERASEBKGND` devolve 1.

## Scripts externos (estilo Wave)

- `rbx-scripts\library\*.lua` — biblioteca local. `FETCH` baixa a URL (WinINet) e salva com
  o nome derivado do último segmento; `RUN LIB` executa; `AUTOLOAD` copia para
  `rbx-scripts\autoload\`.
- `rbx-scripts\autoload\*.lua` — executados **antes** de cada script do usuário (log
  `[auto] <arquivo> ok`), o equivalente ao autoload do Wave.
- Pelo MCP: `hv_library {op: list|fetch|run|autoload|remove}`.

## Evidência

- `docs/screens/panel-executor-2.3.0.png`
- `docs/screens/panel-scripts-2.3.0.png` (LOCAL + LIBRARY com `hello.lua` e `kalihub.lua`)
- `docs/screens/hud-2.2.0.png` (HUD in-game 306×110 no mesmo padrão)

## Limites conhecidos

- Sem DPI > 100% e sem redimensionamento (fontes e layout em pixels fixos).
- Logo é marca própria em GDI; `Null.png`/`Null.ico` não foram copiados.
- `FETCH` não segue redirects (WinINet direto); URLs com redirect precisam do MCP
  (`hv_library fetch`, que segue até 3 saltos).
- HUD in-game não tem medidor de FPS nem lista de scripts; é status + teclas.
