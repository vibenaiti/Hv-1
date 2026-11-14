# HV-2 2.7.0 — canal user-mode (sem driver) e corpus re-medido com cliente vivo

Data: 2026-11-14 · bancada `C:\hv` · base: v2.6.0 (commit `9c6c63f`).

Release de arquitetura: o executor passa a ler e escrever o cliente Roblox **sem driver de
kernel e sem BYOVD**. Isto remove a dependencia que causou as duas quedas do dia e libera a
medicao viva sem tocar em area de driver.

## O achado que muda o desenho

Medido no cliente vivo (RobloxPlayerBeta PID 7232, 1,9 GB), com `ctypes` antes de escrever
qualquer codigo:

| checagem | resultado |
|---|---|
| `OpenProcess(0x1F0FFF)` | **sucesso** (handle valido, erro 0) |
| `ReadProcessMemory` no base do modulo | **sucesso**, 16 bytes = `4d5a9000...` (cabecalho MZ) |

Conclusao (fato): **o cliente nao estava protegido** (sem Hyperion/Byfron ativo nesta sessao).
Logo a leitura/escrita pode ser feita de user-mode, e o canal de driver deixa de ser
obrigatorio. O canal HV (`\\.\NUL` + `DeviceIoControl`) continua existindo e e tentado primeiro;
o user-mode e o fallback.

## Canal novo (`CHAN_UM`)

- `src/rbx_core.cpp`: `ChanKind` ganhou `CHAN_UM = 2`; `chan_open` abre por
  `OpenProcess(PROCESS_QUERY_INFORMATION|VM_READ|VM_WRITE|VM_OPERATION)` e resolve o base pelo
  **PEB** (`NtQueryInformationProcess(ProcessBasicInformation)` -> `PEB+0x10` = ImageBaseAddress);
  `mem_read`/`mem_write` roteiam para `ReadProcessMemory`/`WriteProcessMemory`.
- `src/mo-rbx-ui.cpp`: no attach, se o IOCTL do canal HV falhar, cai para user-mode (mesmo PEB).
  O log passa a declarar o canal ativo.
- `mo-rbx-host.exe`: flag `--um` para forcar o canal user-mode no CLI.
- Fail-closed preservado: canal nulo continua fazendo toda leitura de jogo falhar.

## Verificacao (medido, nao adjetivo)

- `mo-rbx-host.exe --attach 7232 --um` -> `attach-UM pid=7232 peb=0xB6852C0000 base=0x7FF6A8AE0000`.
- Painel: `[chan] user-mode ativo (sem driver): pid=7232 base=0x7FF6A8AE0000`, e
  `status` = `attached:true`, `place_id:137629355240872`, `job_id:abcfa071-...`, **`players:18`**
  (leitura viva dos jogadores).
- Os offsets pinados em `version-5a21b87bbc2641cf` (0.745) resolvem o cliente atual sem
  recalibracao para PlaceId/GameId/job/Players.
- Selftest **81 pass / 0 fail** (4007,7 ms). `--status`: `HV-2 2.7.0 — 18 modulos, 140 funcoes`.

## Corpus re-medido com o cliente vivo (sem driver)

Corpus ampliado (19 scripts + 5 alvos de biblioteca = **24**):

```
RESUMO: 11/24 carregaram e iniciaram
  RUNS           11
  INSTANCE        7
  TIMEOUT/LOOP    3
  MISSING         2
  OTHER           1
```

`INSTANCE` (7) = todos `game:GetObjects("rbxassetid://10804731440")` — familia Rayfield/`lib`
(`lib/RayVoid.lua`, `lib/rayfield-*`, `lib/windui.lua` nao chega a isso: morre antes, em
`loadstring:38: attempt to index nil with 'new'`). Fronteira de desenho, nao bug.

## C1 — `storage-hunters` (`missing argument #1`): causa nomeada ate o call

Trace ao vivo (probe que envolve `tonumber`, `gap2_ton1.lua`/`gap2_ton3.lua`):

```
[[TN]] 1..12  tonumber nargs=1 [string(1)]
[[TN]] 13     tonumber nargs=0 []          <- dispara "missing argument #1"
traceback: loadstring:1 x5 -> chunk:56 -> chunk:3
```

Fato: o payload chama **`tonumber()` com zero argumentos** (12 chamadas anteriores, todas com
1 argumento `"1"`). A forma crua da mensagem confirma a origem: so `luaL_checkany` em
`C:\hv\luau\VM\src\laux.cpp` emite `missing argument #%d` sem nome, e `lbaselib.cpp` usa
`luaL_checkany(L,1)` no `tonumber`.

Limite honesto desta rodada: o payload e **monolitico (1 linha)**, entao o frame interno
imprime `loadstring:1` e nao da a linha do call-site. O que resta provar: **qual expressao
devolveu 0 valores** para o `tonumber` (hipotese: um retorno de 0 valores a montante, nosso).
Proximo probe: registrar a ultima chamada que devolveu 0 valores imediatamente antes do
`ZEROARG` (historico de aridade por chamada de global).

## Limites conhecidos

1. `Instance.new` / `game:GetObjects` — in-process, fora do desenho (7 scripts do corpus).
2. Closures/metatable/connections/decompile/WebSocket — `absent` declarado.
3. O canal user-mode **depende de o cliente nao estar protegido**; se o Hyperion subir, o
   fallback falha e o caminho volta a exigir o canal HV (e o gate do kdnet).
4. `lib/windui.lua`: `attempt to index nil with 'new'` na linha 38 — novo alvo nomeado.

## Binarios (bancada C:\hv)

- `mo-rbx-ui.exe` sha256 `17495d00a59c792815b7dc30db72cd40f21acdbf718f35a0dd62d9b0b7fc628a`
- `mo-rbx-host.exe` sha256 `a27e66a8cc8c4cd84f7c9dfaa39dc52531cef23e3dacb73edaacbb362e9dd1f4`

## Proximo ciclo

Probe de "ultimo retorno de 0 valores" para fechar C1; repetir para C2/`windui 'new'`; so
depois decidir in-process para a familia Rayfield.
