# v2.1.0 — camada de controle: MCP local, pipe da UI, módulo `bit`, getgenv dual

Primeira release em que um agente controla o executor inteiro: jogo, loader, compilador e
UI. Tudo verificado na bancada com o client 0.747 em partida.

## Validado

- **MCP local registrado no Hermes**: `hermes mcp list` → `hv2  cmd.exe /c C:\hv\hv2mcp\run.cmd
  all  enabled`, **17 ferramentas** descobertas com schema, habilitadas 17/17.
- **Ferramentas respondendo com dados reais**:
  - `hv_status` → `{"ok":true,"pid":11884,"base":"0x7FF772EE0000","attached":true,
    "ws_target":55,"lock":1,"place_id":137629355240872,"players":20}`
  - `hv_probe` → `LocalName=Massachusetz_pt UserId=4960247074 Health=319.0 WS=55.00
    pos=[-0.41,3.00,117.72]`, câmera `fov 70.00` `viewport 2560x1080`
  - `hv_players` → 20 jogadores (nome, display, UserId, pos, dist, HP)
  - `hv_radar --ticks 1` → tick completo com auto-posição
  - `hv_exec` → `mcp online HV-2 2.1.0` apareceu no log do executor
  - `hv_ui overlay on/off` → aplicado na hora (0/1 confirmado)
- **`hv2ctl.exe`** (controlador único, JSON de 1 linha): status, probe, read, write, ws, jp,
  players, radar, scripts, child, class, tree, uis/raws.
- **Pipe `\\.\pipe\hv2-ctl`** na UI: status, log, exec, execfile, execurl, ws, jp, lock,
  overlay, panel, modules, hotkey, quit.
- **Script de build+execute local e web**: `execfile` (com empacotamento de `require("./x")`)
  e `execurl` (`loadstring(game:HttpGet(url))()`).
- Selftest: **64 pass / 0 fail em 4015 ms** (era 51 na 2.0). Manifesto: **18 módulos / 111 nomes**.

## Mudanças

- `src/hv2ctl.cpp` — controlador CLI novo (canal HV + ponte para o pipe da UI).
- `src/ui_pipe.inc` — servidor do pipe dentro da UI (mini JSON, thread própria, comandos
  acima) com controle de thread-safety no `g_luaLock`.
- `src/mod_bit.cpp` — biblioteca `bit` estilo LuaJIT (tobit/bnot/band/bor/bxor/lshift/rshift/
  arshift/rol/ror/bswap/tohex) sobre uint32. Foi o global que o loader Luarmor/Kalihub pedia.
- `mod_env.cpp` — `getgenv`/`getrenv` agora são **a tabela global com `__call`**: funcionam
  tanto `getgenv().x = 1` quanto `getgenv()`. No 1.0, `getgenv()` estourava
  "attempt to call a table value" (medido no log da compat).
- F3 corrigido de verdade: `esp_track()` reexibia a janela a cada 50 ms por causa do
  `SWP_SHOWWINDOW`; agora existe `g_espEnabled` e o render nem pinta com overlay desligado.
- `WinMain` não sai mais mudo: sem HV mapeado mostra o comando do `hv-up.bat`; sem cliente,
  avisa e espera até 10 min anexando sozinho.
- `FieldOfView` convertido de radianos para graus (a build 0.747 expõe 1.2217 rad = 70°).
- Selftest ganhou 11 asserções de `bit` e 3 de `getgenv`.

## Binários e SHA-256

| Binário | Bytes | SHA-256 |
|---|---:|---|
| mo-rbx.exe | 232448 | `5ADFE192284368630E3D2A47A260F3351B2ABA36B02F799D5DFF1E6CAEB0BCEA` |
| mo-rbx-host.exe | 1415680 | `3E268F50E19E46B3599BFE4EADA0665CE31388B4D7C28EB919FBD8F8374E01FF` |
| mo-rbx-ui.exe | 1454080 | `65FA1A20C152A13D9A0144714EAD7917C3B01B768C6899CE434CC30E5C90AFBF` |
| hv2ctl.exe | 790016 | `C62D7C637E80B3C5289857A5963DFFBC1FC98797342A6B9FAB8BEA15025E41D5` |
| rbxcc.exe | 147456 | `C34C612712C9F0BDCACE207B2BF697B4FDD5708FC94773CC399EED1E6E8FDB2E` |

## Documentação

`roblox/docs/MCP.md` (17 ferramentas, comandos do `hv2ctl`, protocolo do pipe, limites) e a
nota no vault `Hv-2-MCP-Comandos.md`.

## Known issues

- Pipe sem autenticação (canal local da bancada). Documentado.
- `hv_test_run` corta o log por diferença de tamanho; se o buffer girar, confira com `hv_log`.
- UI/loader **ainda não** repintados no padrão visual Null/Vision (próxima fase: sidebar
  102 px, `RGB(15,17,19)`/`RGB(23,26,29)`/acento `RGB(9,220,126)`, Segoe UI + Consolas).
- `scripts`/bytecode segue `partial`: `size=0` em todos os scripts — `OFF_SCR_BC_SZ` (0x28)
  não bate nesta build (o dump expõe `ByteCode` em 0x120; o tamanho não é exposto).
- Absent por desenho: `hookfunction`, `newcclosure`, `getrawmetatable`, `hookmetamethod`,
  `getconnections`, `firesignal`, `decompile`, `WebSocket`, `Instance.new`.
- Testes contínuos automáticos ainda não estão agendados (a saída de cron não volta para a
  sessão CLI; quando rodarem, precisam entregar em arquivo/plataforma).

## Commits incluídos

Diff de `v2.0.1..v2.1.0` em `main`.
