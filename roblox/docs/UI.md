# UI — padrão visual NULL/VISION

A partir da 2.2.0 o executor (painel e HUD in-game) usa a mesma linguagem visual do
NullSignal/Vision. Os tokens foram **medidos** no código dele
(`C:\Users\Administrator\Desktop\nullsignal_secret\MainForm.cs`, linhas 16-20 e o layout
do construtor), não estimados por olho.

## Tokens (fonte: `src/ui_theme.h`)

| Papel | Cor | RGB |
|---|---|---|
| fundo da janela | `Back` | 15, 17, 19 |
| painéis / cartões | `PanelBack` | 23, 26, 29 |
| sidebar | `Sidebar` | 18, 20, 22 |
| acento (títulos, ativo, LOCK) | `Accent` | 9, 220, 126 |
| acento escuro (botão primário em repouso) | `AccentDim` | 6, 150, 86 |
| texto secundário | `Muted` | 132, 137, 143 |
| alerta / não anexado | `Warn` | 255, 166, 48 |
| separadores | `Sep` | 40, 44, 48 |
| seleção / aba ativa | `SelBack` | 32, 70, 55 |
| copyright | `Copyright` | 100, 104, 108 |

Tipografia: **Segoe UI** (título 21 bold, subtítulo/seção 12, corpo 9, status 8 bold,
labels 7 bold) e **Consolas** (editor 9, log 8). Mesmas famílias do Null.

## Layout do painel (780×620, sem borda, topmost)

```
+-----------+--------------------------------------------------+
|  logo 72  |  HV-2 EXECUTOR                       [ATTACHED] - x|
|   M/O     |  Roblox M/O over HV-1                            |  72
+-----------+--------------------------------------------------+
| EXECUTOR  |  SCRIPT                                          |
| SCRIPTS   |  +--------------------------------------------+  |
| INFO      |  | editor (Consolas, unicode, scrollbar escura)|  |
|           |  +--------------------------------------------+  |
|           |  [EXECUTE] [CLEAR] [RELOAD] [SAVE]                |
|           |  OUTPUT                                          |
|           |  +--------------------------------------------+  |
|           |  | log ao vivo, auto-scroll                    |  |
| HV-2      |  +--------------------------------------------+  |
| 2.2.0     |  WS 55.0 >> 55.0 [LOCK]      JP 50 >> 40 [off]    |  66
+-----------+--------------------------------------------------+
```

- Sidebar 102 px, abas em 163/223/283 (altura 46), barra de acento 3 px na aba ativa.
- Header 72 px com título, subtítulo, badge de estado (ATTACHED em acento / NO CLIENT em
  alerta) e os botões `-` e `x` (escondem o painel; F9 encerra).
- Arrasto: `WM_NCHITTEST` devolve `HTCAPTION` na sidebar/header.
- Editor e log são controles **Unicode** (`CreateWindowExW`), com conversão UTF-8 ⇄ UTF-16
  na leitura/escrita — o motor Luau continua recebendo bytes UTF-8.
- Botões são owner-draw (`BS_OWNERDRAW` + `WM_DRAWITEM`): primário = acento com texto
  escuro; secundário = `PanelBack` com borda `Sep` e texto `TextDim`.
- Scrollbars escuras via `SetWindowTheme(hwnd, L"DarkMode_Explorer", NULL)`.

## Abas

| Aba | Conteúdo |
|---|---|
| EXECUTOR | editor + EXECUTE/CLEAR/RELOAD/SAVE + log |
| SCRIPTS | lista de `C:\hv\rbx-scripts\*.lua|*.luau` + RUN FILE / REFRESH + campo de URL + RUN URL + log |
| INFO | versão, contagem de módulos/funções, pid/base, place/job, WS/JP, overlay/painel, pipe, compat, teclas |

## HUD in-game

Cartão 306×110 em `PanelBack` com borda `Sep`, barra de acento à esquerda, título
`HV-2  M/O` em acento, versão à direita em `Muted`, separador, e as linhas de estado
(WS em acento quando `LOCK`, JP/HP, players/pos, dica de teclas em `Copyright`).
Desenhado por `hud_paint()` no overlay GDI já existente.

## Evidência

- `docs/screens/panel-2.2.0.png` — painel com EXECUTE e log real (`bytes: 195 167 195 163 111`
  / `texto: ção`, provando UTF-8 de ponta a ponta).
- `docs/screens/hud-2.2.0.png` — HUD sobre o jogo.

## Limites conhecidos

- Não há redimensionamento (tamanho fixo 780×620) nem suporte a DPI > 100% (as fontes são
  em pixels negativos fixos).
- O logo é desenhado em GDI (marca própria); não reusa `Null.png`/`Null.ico` de terceiros.
- Sem tema claro; o padrão é escuro por definição.
- A aba SCRIPTS ainda não tem favoritos, autoload nem "build antes de rodar" (fase seguinte).