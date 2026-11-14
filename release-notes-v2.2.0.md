# v2.2.0 — UI no padrão NULL/VISION (painel, HUD, UTF-8) + aba de scripts

Repintura completa do executor com os tokens do NullSignal/Vision, medidos no código dele, e
primeira versão da aba de scripts (lista local + execução de arquivo e de URL).

## Validado visualmente (capturas no repo)

- `roblox/docs/screens/panel-2.2.0.png` — painel 780×620 sem borda: sidebar 102 px com logo
  próprio, abas EXECUTOR/SCRIPTS/INFO, header com título + badge `ATTACHED`, editor e log
  com scrollbar escura, botões owner-draw (primário em acento), footer com WS/JP ao vivo.
- `roblox/docs/screens/hud-2.2.0.png` — HUD in-game 306×110 no mesmo padrão (cartão escuro,
  barra de acento, título `HV-2  M/O`, versão à direita, linhas de estado).
- UTF-8 de ponta a ponta provado no log: `bytes: 195 167 195 163 111` / `texto: ção`
  (editor e log agora são controles Unicode com conversão UTF-8 ⇄ UTF-16; o Luau continua
  recebendo bytes UTF-8).
- Selftest: **64 pass / 0 fail em 4007 ms**; `--status` 18 módulos / 111 nomes.

## Mudanças

- `src/ui_theme.h` — paleta e tipografia do Null/Vision (Back 15,17,19 · PanelBack 23,26,29 ·
  Sidebar 18,20,22 · Accent 9,220,126 · AccentDim 6,150,86 · Muted 132,137,143 ·
  Warn 255,166,48 · Sep 40,44,48 · SelBack 32,70,55), Segoe UI + Consolas.
- `src/ui_panel.inc` — painel novo: janela sem borda arrastável (`WM_NCHITTEST` →
  `HTCAPTION`), abas com barra de acento, badge de estado, botões `BS_OWNERDRAW`,
  scrollbars escuras (`SetWindowTheme DarkMode_Explorer`), editor/log Unicode.
- Aba SCRIPTS — lista `C:\hv\rbx-scripts\*.lua|*.luau`, RUN FILE, REFRESH, campo de URL e
  RUN URL (executa via `game:HttpGet` + `loadstring`, com empacotamento de `require` quando
  o script tem require de caminho).
- Aba INFO — versão, módulos/funções, pid/base, place/job, WS/JP, overlay/painel, pipe,
  compat e teclas, atualizando a 2 Hz.
- HUD in-game reescrito (`hud_paint`) no mesmo padrão; o título deixou de ser literal
  `"HV-2 M/O 2.0.1"` e passa a usar `RBX_VERSION`.
- Log agora auto-rola para o fim (antes travava no topo).

## Binários e SHA-256

| Binário | Bytes | SHA-256 |
|---|---:|---|
| mo-rbx-host.exe | 1415680 | `A1837560E756B2F60359D11DEFD3FC9003B8991620DC9ACDCEA2052C5AB526C4` |
| mo-rbx-ui.exe | 1468928 | `22022AFB827B655E0A97C596BCFB4FF30C1EC7B2DBC191FA18358A5611C986BE` |
| hv2ctl.exe | 790016 | `C62D7C637E80B3C5289857A5963DFFBC1FC98797342A6B9FAB8BEA15025E41D5` |
| mo-rbx.exe | 232448 | `5ADFE192284368630E3D2A47A260F3351B2ABA36B02F799D5DFF1E6CAEB0BCEA` |
| rbxcc.exe | 147456 | `C34C612712C9F0BDCACE207B2BF697B4FDD5708FC94773CC399EED1E6E8FDB2E` |

## Known issues

- Sem suporte a DPI > 100% (fontes em pixels fixos) e sem redimensionamento.
- Logo é marca própria desenhada em GDI; `Null.png`/`Null.ico` não foram copiados.
- Aba SCRIPTS sem favoritos, autoload e "build antes de rodar" (próxima fase).
- Testes contínuos agendados ainda não estão no ar.
- `scripts`/bytecode segue `partial` (`size=0`: o dump não expõe o tamanho do blob).
- Absent por desenho: hooks/metatable/connections/decompile/WebSocket/Instance.new.

## Documentação

`roblox/docs/UI.md` (tokens, layout, abas, limites) e as duas capturas em `docs/screens/`.