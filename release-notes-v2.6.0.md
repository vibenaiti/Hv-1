# HV-2 2.6.0 — superficie Wave implementavel fora de processo + manifesto reconciliado

Data: 2026-11-14 · bancada `C:\hv` · base: v2.5.0 (commit `68d6eb9`) · retomada pos-crash.

Foco desta versao: **fechar a lacuna entre o runtime e o manifesto** e **subir a superficie de
compatibilidade com o Wave** reinando os nomes que o desenho out-of-process permite implementar
de verdade. Nada de kernel: esta release e 100% user-mode (sem driver, sem BYOVD, sem IOCTL).

## Contexto: por que esta versao existe

A maquina caiu **duas vezes** no dia 2026-11-14 (00:21 BSOD `0x50 PAGE_FAULT_IN_NONPAGED_AREA`,
confirmado no header do minidump; 00:28 freeze sem dump). Ambas as quedas ficam em volta do
**mapa BYOVD de driver de hypervisor** (`kdu -prv 30 -map HvCoreLab.sys`), nao do executor.
O `kdnet` **nao esta up** (falta o flag `debug` em `{current}`), logo BYOVD fica vetado nesta
janela. A forense completa esta em `roblox/docs/analysis/` e no vault.

## Correcoes com numero

| # | defeito | antes | depois |
|---|---|---|---|
| 1 | manifesto mentia por omissao: `loadstring`/`load` (mod_env.cpp:105-106) e `writeclipboard`/`write_clipboard` (mod_misc.cpp:89-91) existiam no runtime mas nao estavam declarados | `--status` 18 modulos / 120 funcoes | 18 modulos / **140 funcoes** |
| 2 | superficie do Wave ausente (nomes que o Wave expoe e o HV-2 nao) | 68/203 nomes do Wave presentes | +16 nomes novos registrados (todos testados no selftest); manifesto 120 -> 140 |
| 3 | docs/MODULES.md desatualizado (dizia 2.4.0 / 120 / 51 asseracoes; a soma "99" nao fechava) | texto divergente do binario | gerado de `--status` (140) e do selftest (81 assercoes) |

## Superficie Wave adicionada (16 nomes registrados de novo, todos com comportamento real)

| nome | modulo | semantica implementada |
|---|---|---|
| `base64.encode` / `base64.decode` | crypt | mesma rotina RFC 4648 ja testada, forma do Wave |
| `crypt.base64.encode` / `crypt.base64.decode` | crypt | idem, nome qualificado |
| `http.Request` / `http.request` / `http.Get` | http | mesma tabela WinHTTP de `request`/`httpget` |
| `executescript(src)` | environment | compila (Luau) + roda; devolve `(ok, resultado|erro)` |
| `isrbxactive()` | misc | janela em foco cujo processo e' `Roblox` (QueryFullProcessImageNameW) |
| `iswindowactive()` | misc | existe janela em foco |
| `mouse2press` / `mouse2release` | input | botao direito via `SendInput` |
| `rconsolecreate` / `rconsoledestroy` | console | alias direto dos `console*` |
| `rconsolename` / `rconsolesettitle` | console | titulo guardado e ecoado no log |

## Verificacao (prova, nao adjetivo)

- `mo-rbx-host.exe --selftest tests\selftest.luau` -> **81 pass / 0 fail** em 4006,0 ms
  (era 64/0 em 2.5.0; +17 assercoes, todas da superficie nova).
- `mo-rbx-host.exe --status` -> `HV-2 2.6.0 — 18 modulos, 140 funcoes`.
- `base64.encode("Man") == "TWFu"`, `base64.decode("TWFu") == "Man"`, `crypt.base64.*` idem,
  `executescript("return 3+4")` -> `(true, 7)`, `executescript("return )")` -> `(false, erro)`.

## Corpus (nao se moveu, e o motivo esta medido)

O corpus de 19 scripts continua **11 RUNS / 4 INSTANCE / 2 MISSING / 1 OTHER / 1 TIMEOUT**.
O veredito completo esta em `roblox/docs/analysis/corpus-verdict-2.5.0.md`; resumo honesto:

1. Os 4 `INSTANCE` morrem todos na linha 756 com `game:GetObjects("rbxassetid://10804731440")`
   (modelo *Rayfield Interface Suite*) — **fronteira de desenho**: exige instanciar no heap do
   cliente. Nao e bug; nao entra sem injecao (vetada nesta janela).
2. `test.lua` (loop proposital) e `test2.lua` (fragmento que espera `getgenv().AKKIWI_CONFIG`)
   nao sao alvos de compatibilidade.
3. `storage-hunters-open-world` -> `missing argument #1` **sem nome de funcao**: so `luaL_checkany`
   emite essa forma (`C:\hv\luau\VM\src\laux.cpp`). Rodando o arity_probe, os unicos 4 nomes que
   produzem a forma crua sao `rawequal`, `getmetatable`, `tonumber`, `assert`; o payload usa
   `tonumber` 197x (perfil v2.4.0). Hipotese: um retorno de 0 valores a montante — **precisa de
   traceback no cliente vivo** para nomear o call-site.
4. `grow-a-chicken-fighter` -> `attempt to index nil with 'WaitForChild'` (devolvemos nil onde o
   cliente devolve instancia) — **precisa de traceback no cliente vivo** para nomear o objeto.

## Limites conhecidos (o que NAO funciona)

1. Familia Rayfield / `Instance.new` / `game:GetObjects` — **fora do desenho** (in-process).
2. `hookfunction`, `getrawmetatable`, `getconnections`, `firesignal`, `decompile`,
   `getgc`/`filtergc`, `debug.getconstants/getprotos`, `WebSocket.connect` — declarados `absent`
   com motivo; exigem VM dentro do processo alvo.
3. `setfpscap`/`queue_on_teleport` devolvem `false` com motivo (sem gancho no cliente).
4. `rconsoleinput` (leitura interativa de stdin) **nao** implementado — nao ha stdin no painel.
5. Os dois bloqueios C1/C2 acima nao foram fechados nesta release: dependem de medicao no
   cliente vivo (Roblox) com painel recem-iniciado.

## Evidencia embarcada (novo)

- `roblox/docs/analysis/wave-module-report.md` — caracterizacao estatica do runtime do Wave
  (`bin\Module.dll`/`Loader.exe` Themida; canal `MemoryMappedFile`+mutex `Local\WaveM_{PID}`).
- `roblox/docs/analysis/wave-capability-gap.md` — diff Wave (203 nomes) x manifesto HV-2.
- `roblox/docs/analysis/corpus-verdict-2.5.0.md` — veredito por script do corpus.

## Binarios (bancada C:\hv)

- `mo-rbx-ui.exe` sha256 `8d5db7d22ca8de07c43287cd9d621f25ce78a3f458971fbd8ca30e67390b2b46`
- `mo-rbx-host.exe` sha256 `4280d8f1919ca4df49ab8b9665d78244131843d8cd1103482a3d24eb578b8461`

## Proximo ciclo

Fechar C1/C2 com o cliente vivo (traceback nomeando o call-site), depois re-medir o corpus e
decidir explicitamente sobre in-process (unico caminho para a familia Rayfield).
