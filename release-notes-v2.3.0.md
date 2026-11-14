# v2.3.0 — UI Null (fim do flicker) + load de scripts externos (biblioteca, fetch e autoload)

Release que fecha as duas exigências abertas: **integridade visual no padrão Null sem
flicker** e **carregamento de scripts externos como o Wave**.

## Validado

- **Visual (capturas no repo)**: `docs/screens/panel-executor-2.3.0.png` e
  `docs/screens/panel-scripts-2.3.0.png`. Paleta medida no PNG de referência com leitor
  próprio (`pngstats.js`), não estimada: fundo `#0b0d12`, cartões `#13171f`, ativo
  `#191d28`, borda `#2f3849`, CTA `#7488cf`, ok `#59ba8d`, texto `#ebeff6`.
- **Flicker**: duas causas eliminadas. (1) o loop repintava 20×/s — agora só invalida
  quando o texto do footer muda (aba INFO a 2 Hz); (2) pintura direta na tela — agora
  buffer duplo (`CreateCompatibleDC` + `BitBlt`) e `WM_ERASEBKGND` = 1.
- **Scripts externos**:
  - `hv_library fetch url=https://kalihub.xyz/loader.lua name=kalihub.lua` → arquivo de
    **93370 bytes** salvo em `rbx-scripts\library\` (conferido no disco).
  - `hv_library autoload name=hello.lua` → cópia em `autoload\`; o log do próximo exec
    mostrou `[hello] autoload rodou HV-2 2.3.0` e `[auto] hello.lua ok` **antes** do script
    do usuário — comportamento de autoload do Wave.
  - Painel: aba SCRIPTS com listas LOCAL (23 scripts) e LIBRARY (2), RUN LOCAL / RUN LIB /
    RUN URL / REFRESH / FETCH / AUTOLOAD, campo de URL e log.
- **MCP**: 18 ferramentas (`hv_library` nova; `hv_ui` ganhou `tab`), servidor validado com
  `node --check` e `tools/list`.
- Selftest: **64 pass / 0 fail em 4007 ms**; `--status` 18 módulos / 111 funções.

## Correções de defeito encontradas nesta release

- Literal de caminho gerado com barra simples (`"C:\hv\rbx..."` → `\r` = CR): a listagem da
  biblioteca falhava com 0 itens e o painel mostrava lista vazia. Agora o caminho é montado
  em runtime a partir de `RBX_SCRIPTS_ROOT`.
- `FindFirstFile` usava `"%s\*"` (escape inválido) na biblioteca — corrigido para `"%s\\*"`.
- Botões da aba EXECUTOR sobrepunham os últimos 10 px do editor — linha movida para `+220`.
- Título/subtítulo da aba SCRIPTS colidiam com os rótulos LOCAL/LIBRARY — espaçamento refeito.
- O servidor MCP morria antes de responder quando o stdin fechava (uso por pipe/CLI) —
  agora mantém um contador de requisições pendentes e só sai depois de responder.
- Menções a "Vision" removidas do produto (código, UI, docs e notas atuais). A referência
  visual é **somente o Null**.

## Binários e SHA-256

| Binário | Bytes | SHA-256 |
|---|---:|---|
| mo-rbx-ui.exe | 1475072 | `D9F76DCCC138DCEBE04152CFD7485887607DED4418938D5ECE6C6D9063000E88` |
| mo-rbx-host.exe | 1415680 | `E76A0D2196A330D15C1B9FC1963C5A3B426BA5D56C9930C2CA99EFC12100416E` |
| mo-rbx.exe | 232448 | `5ADFE192284368630E3D2A47A260F3351B2ABA36B02F799D5DFF1E6CAEB0BCEA` |
| hv2ctl.exe | 790016 | `C62D7C637E80B3C5289857A5963DFFBC1FC98797342A6B9FAB8BEA15025E41D5` |
| rbxcc.exe | 147456 | `C34C612712C9F0BDCACE207B2BF697B4FDD5708FC94773CC399EED1E6E8FDB2E` |

## Known issues

- `FETCH` do painel usa WinINet e **não segue redirect**; para URL com redirect use o MCP
  (`hv_library fetch`, que segue até 3 saltos).
- Sem DPI > 100%, sem redimensionamento; logo é marca própria em GDI (não copia assets do Null).
- `scripts`/bytecode segue `partial` (`size=0`: o dump não expõe o tamanho do blob).
- Absent por desenho: `hookfunction`, `newcclosure`, `getrawmetatable`, `hookmetamethod`,
  `getconnections`, `firesignal`, `decompile`, `WebSocket`, `Instance.new`.
- Autoload roda a cada execução no cliente; se o script de autoload tiver efeito colateral
  repetitivo, ele se repete (não há deduplicação por sessão ainda).
- Testes contínuos agendados (cron) continuam pendentes.

## Documentação

`roblox/docs/UI.md` (tokens medidos, layout, flicker, biblioteca/autoload, limites),
`roblox/docs/MCP.md` (18 ferramentas incl. `hv_library`), capturas em `docs/screens/`.