# HV-2 3.0.0 — in-process provado IN-GAME: place, job, 59k instancias e 38,5k scripts lidos de dentro do cliente

Data: 2026-11-14 · bancada `C:\hv` · base: `1e17e17` (regime de jmp absoluto, provado na tela inicial)
· cliente vivo `RobloxPlayerBeta.exe` 0.747.0.7471481 (Fishstrap `version-4ea8e85481e34f46`).

Esta release fecha a **pendencia 1** do handoff v3: o regime absoluto de 14 bytes nao estava provado
dentro de um jogo. Agora esta. Nao move o numero do UNC (segue **33 % — 27 de 83**): a metrica so
muda quando existir VM Luau propria no processo.

## Numero medido (nao inferido)

```
alvo          pid=8432  RobloxPlayerBeta.exe  base=0x7FF6A8AE0000
inproc_dll    0x1A08EDB0000    hook_engine=abs-jmp
place_id      137629355240872
job_id        362f8810-25c6-4621-b290-e780da6fe5f3
dm            0x1989CEA5CC0
instancias    59237 visitadas · classname_fail=0 · skipped=59236 (nos de ligacao)
scripts       38555   (Script + LocalScript + ModuleScript)  <- antes era 0, contador morto
players       5      workspace_children=24
custo         9 ciclos · tick_last=1.1 ms · tick_total=13.2 ms · queue_max=20027
prova         C:\hv\inject-proof.log escrito de dentro do processo
```

**Validacao cruzada por fora** (processo independente, `hv_mem read` + `roblox/tool/probes/dmchain.py`
— cadeia `base+0x8f8e968 -> +0x1f8`), nos dois clientes medidos:

| campo | dentro do cliente | por fora (API / leitura independente) |
|---|---|---|
| place_id | 137629355240872 | `games.roblox.com/v1/games?universeIds=10768652372` -> `rootPlaceId` = 137629355240872 |
| game_id | 10768652372 | nome `[RANKED] GloryBound`, creator 133371363 (SphereX Studio) |
| job_id | 362f8810-25c6-4621-b290-e780da6fe5f3 | mesma string lida antes da injecao |
| dm | 0x1989CEA5CC0 | mesmo ponteiro antes da injecao |

Primeira injecao in-game (pid=20300, binario anterior desta serie): `visited=60149`, `scripts=38561`,
`players=8`, `tick_last=1.3 ms`, `place_id=137629355240872`. Baseline 2.8.0 (outra sessao, mesmo jogo):
63.504 instancias e `ModuleScript=38532` — o mesmo bucket hoje da 38532, o que fecha a duvida sobre a
distribuicao de classes (nao e erro de leitura, e o conteudo do jogo).

## O que esta release conserta

1. **`scripts=0` era contador morto** (pendencia 2). `walk_step` agora classifica por comparacao exata
   sem libc (`eqz`) e conta `Script`/`LocalScript`/`ModuleScript`: **0 -> 38.555** no cliente vivo.
2. **`job_id=?` no payload** (pendencia nova, medida nesta sessao). O JobId do DataModel **nao** e
   `std::string` da MSVC: o ponteiro em `dm+0x108` aponta para 36 chars ASCII + NUL, sem campo de
   tamanho em `+0x10` (dump literal: `7f3c7739-dde8-...` seguido de `00 02 00 00 00 01 00 00 00`).
   `msstr` lia o campo errado e desistia. Novo `read_inline_ascii` le o prefixo imprimivel com tamanho
   minimo. Resultado no cliente vivo: `job_id=362f8810-25c6-4621-b290-e780da6fe5f3`, identico a leitura
   externa.
3. **Captura de crash exercitada pela primeira vez** (pendencia 3) e a falha silenciosa do minidump
   virou erro medido. Ver abaixo.

## Captura de crash — validada no alvo de controle

Modo novo `victim.exe spinw-crash` (spinw que provoca AV depois de 2,5 s). Injecao `--stage 3`, dois
runs independentes:

```
crash/exc-22960-53076984   {"event":"crash","pid":22960,"ticks":86,"code":"0xC0000005",
                            "module":"C:\\hv\\victim.exe","module_offset":"0x119A",
                            "rip":"0x7FF60C13119A","rax":"0x0","place_id":0,
                            "readable":true,"dump_ok":0,"dump_err":2147943398}
crash/exc-19936-52993593   mesmo formato, ticks=83 (run anterior, sem os campos dump_*)
```

`dump_err=2147943398` = `0x800703E6` (`ERROR_NOACCESS`): `MiniDumpWriteDump` chamado de dentro do
processo que esta morrendo devolve 0 e o `.dmp` fica com 0 byte. Antes esse retorno era ignorado — o
arquivo vazio parecia dump. Agora o codigo do erro esta no proprio registro de crash.

## Known issues (explicitos)

1. **Minidump sempre 0 byte** em crash in-process (`0x800703E6`). O registro JSON e completo; o dump
   nao. Caminho de correcao: dumpar de fora (`hv_watch.exe`), nao no filtro de excecao.
2. Nome do arquivo de crash e `exc-<pid>-<tick>` **sem extensao** `.json` (a doc diz `exc-*.json`).
   Cosmetico, nao corrigido aqui.
3. **O cliente pid=20300 morreu 119 s apos a injecao com `0xC0000409`** (fail-fast, que ignora o
   `SetUnhandledExceptionFilter` — por isso nao ha `exc-*.json` desse pid). O log do proprio cliente
   termina sem excecao; 80 s antes dele havia `Websocket closed` e um `CreatorWarning` de script
   rodando 19,9 s. **Causa nao isolada**: pode ser o payload ou o proprio jogo. A injecao seguinte
   (pid=8432) sobreviveu o periodo medido nesta release — dado insuficiente para atribuir culpa em
   qualquer direcao. Registrado, nao maquiado.
4. `PeekMessageW` deixa de disparar com a janela do cliente em 16x16 invisivel (medido nesta sessao:
   `hwnd=919668 vis=False rect=0,0,16,16`), e entao `ticks` congela sem que o hook tenha morrido. O
   `hv_watch --stall-sec 20` acusa "stall" nesse estado — e a janela, nao o hook.
5. UNC/sUNC segue **33 % (27 de 83)**. Esta release nao mede nem move essa metrica.

## Hashes (SHA-256)

```
42823a77edffd299f37f8a1b448fa43f2dd3002e49eafba2a4400ce64729a317  mo-client.dll
a3003976d934708b3272d457c2349698c7de52650a82b366c097ac790887819d  hv_load.exe
a2f5438c516f47cdd81460b57047930f42c93d563ab10e9f7a03ea396c60b68f  hv_mem.exe
09f1872e33d73620953ec11798e6dc92aa8826dc672541ef97f84c3c9ab99cd5  hv_watch.exe
e3917a2bf363562ce9a346b8bc061a1711d50771e9a2f37549b5b2860241ac99  victim.exe
9cfee0138521294ceffe2cc59cf0023024f513a3fbb27a86aea37954dccdb69d  hv_probe.exe
```

## Ferramenta nova

`roblox/tool/probes/dmchain.py` — le a cadeia do DataModel por fora (`hv_mem read`), imprime
place/game/job/dm. Foi o instrumento da validacao cruzada e e o jeito barato de checar em qual jogo o
cliente esta antes de injetar.
## Addendum (2026-11-14 15:18) — segunda morte, e o que ela mede

O known issue 3 passou de uma para **duas** ocorrencias, com o mesmo codigo e a mesma pre-condicao:

| pid | injecao | morte | codigo | prova antes da morte |
|---|---|---|---|---|
| 20300 | ~18:09:25Z | 18:11:24Z (+119 s) | `0xC0000409` | place/job/60.149 inst |
| 8432 | ~18:13:30Z | 18:15:27Z (+117 s) | `0xC0000409` | place/job/59.237 inst, scripts 38.555 |

Pre-condicoes iguais nos dois: janela do cliente em **16x16 invisivel** (`hwnd` visivel=False, rect
`0,0,16,16`) — logo `PeekMessageW` para de disparar e `ticks` congela —, `Disconnected - Websocket
closed` e `CreatorWarning` de script do jogo rodando 19,9 s / 20,6 s no log do proprio cliente, nenhuma
linha de excecao do Roblox e nenhum `exc-*.json` (fail-fast nao passa pelo `SetUnhandledExceptionFilter`).

**Teste de isolamento (feito):** o mesmo `mo-client.dll` injetado no alvo de controle `victim.exe spinw`
segue **vivo com 161 s de uptime, ticks=10.200 e prova fresca** (mtime 15:18:41). Ou seja, o payload
nao se mata sozinho com o tempo; a diferenca esta no alvo (Roblox + sessao de jogo).

**Ainda nao atribuivel.** Falta o controle que decide: um cliente Roblox **sem injecao**, janela visivel,
mesma cena, 5 min. Isso exige o dono entrar no jogo (sem ticket de auth o cliente fica em `place_id=0`).

## Addendum 2 (2026-11-14 15:30) — canal do MCP consertado, crash JSON valido, build reproduzivel

Tres defeitos encontrados porque o MCP dedicado foi usado de verdade pela primeira vez nesta linha:

1. **`hv2ctl` abria o canal do DRIVER**: `chan_open(CHAN_HV)` chamava `DeviceIoControl` num host sem
   driver e devolvia `{"ok":false,"error":"attach falhou (status=0, err=1)"}` — exatamente o
   `GetLastError=1` (`ERROR_INVALID_FUNCTION`). Por isso `hv_probe`, `hv_players`, `hv_status`,
   `hv_scripts` e companhia degradavam e eu estava medindo com `hv_load/hv_mem/dmchain.py` na mao.
   Agora `hv2ctl` tenta **`CHAN_UM` primeiro** (OpenProcess + ReadProcessMemory, sem driver) e so cai
   no driver como segunda tentativa, com os dois erros no JSON.

   Medido depois do fix (`hv2ctl probe`, pid=21076):
   ```
   attach-UM pid=21076 peb=0x96E971000 base=0x7FF6A8AE0000
   place_id=137629355240872  game_id=10768652372  job_id=362f8810-25c6-4621-b290-e780da6fe5f3
   server=128.116.86.33|65403  local_player=Massachusetz_pt (Guska2, 4960247074)
   humanoid: health=331 max=331 walkspeed=55   camera: viewport=2560x1080 fov=70
   hv_players -> 5 jogadores com pos/distancia/health
   ```

2. **O registro de crash nao era JSON valido**: o campo `module` escrevia `C:\hv\victim.exe` com
   backslash cru e nenhum parser aceitava (`Invalid \escape`, char 132). Corrigido com escape de `\` e
   `"`. Prova: `crash/exc-21012-53816437` -> `json.loads` OK, `code=0xC0000005`,
   `module_offset=0x119A`, `dump_ok=0`, `dump_err=2147943398`.

3. **Build nao era reproduzivel**: dois `build-probe.bat` seguidos davam SHA-256 diferentes (timestamp
   do PE), entao o hash publicado nao identificava nada. `/Brepro` no `mo-client` resolveu: duas builds
   independentes -> `f5e80605a3120b0ecac631e54a17c878c8ad0edbca65c46297590360e46bbd1b`, identico.

`mo-client.dll` desta versao passa a ser `f5e80605...bbd1b` (o `42823a77...` do topo destas notas foi
substituido; a diferenca sao os dois fixes acima + `/Brepro`, nenhuma mudanca de arquitetura).

Suite desta entrega: `roblox/tool/probes/verify-hv2.py` -> **17 de 17 PASS** (build limpo, hash,
`read_inline_ascii` no job_id, `g_scripts` no walk, registro de crash com code/offset/dump_err, alvo de
controle vivo 30 s com ticks 240->2040, sem crash no controle, `hv2ctl probe` ok lendo place_id).

## Addendum 3 (2026-11-14 15:31) — o jmp permanente e o que mata o cliente; desarme automatico

Terceira morte, agora com controle limpo do mesmo processo:

```
pid 21076   sem injecao, vivo 645 s   (medido antes)
pid 21076   injetado 15:26:21  ->  0xC0000409 as 15:28:16   alive_ms=112828
```

Tres injecoes in-game, tres mortes por fail-fast, com `alive_ms` de **112672 / 116000 / 112828**
(~113 s, sempre contados do `watch_start`, 2-3 s antes da injecao) e **zero** excecao registrada —
`0xC0000409` nao passa pelo `SetUnhandledExceptionFilter`. O mesmo DLL no `victim.exe` fica vivo
indefinidamente (274 s, 17.400 ticks, sem crash). Logo: o gatilho nao e o payload em si, e o **jmp de
14 bytes instalado em `user32!PeekMessageW` por tempo indeterminado**.

Fix: **desarme automatico**. Assim que a prova esta completa (fila do walk vazia) e passaram 4 s do
boot, o payload devolve os 15 bytes originais ao entry e passa a se declarar `abs-jmp-desarmado`.
Medido no alvo de controle:

```
t=3.3s  bytes=FF2500000000404A5750BC0200001857  kind=patch14-nosso  engine=abs-jmp            ticks=120
t=4.3s  bytes=48895C240848896C2410488974241857  kind=prologo-original engine=abs-jmp-desarmado ticks=257 (congela)
vivo: sim
```

Ou seja: janela de modificacao de ~4 s, prova escrita antes disso, e nenhuma pagina liberada (regra §7).

`mo-client.dll` -> `a46c86d16e1bb3537c65748c3e10e8653584f0e9fff5bdda7a4ee7119cf63bb3` (build
reproduzivel com `/Brepro`).

**O que ainda NAO esta provado**: que o desarme evita a morte no cliente Roblox. Testar exige um
cliente em jogo (auth ticket), que este host nao tem. O teste e injetar com desarme e sobreviver
> 5 min; se ainda morrer, o gatilho nao e a duracao do patch.

## Addendum 4 (2026-11-14 15:39) — minidump funcionando, de fora do processo

O known issue 1 (`.dmp` sempre com 0 byte) foi fechado do jeito que a medicao mandava: dump **fora** do
processo que morre. `hv_watch.exe --dump` agora entra como depurador (`DebugActiveProcess`), pega o
`EXCEPTION_DEBUG_EVENT`, congela os threads e escreve o dump com `MiniDumpWriteDump` a partir de um
handle externo.

Medido em `victim.exe spinw-crash` com o payload injetado:

```
{\"ok\":true,\"watching\":17624,...}
DUMP pid=17624 code=0xC0000005 bytes=29350
EXIT pid=17624 code=0xC0000005 (1500 ms)
crash/dm-17624-C0000005.dmp  -> 29350 bytes, magic MDMP
event: {"event":"dump","pid":17624,"code":3221225477,"hex":"0xC0000005","bytes":29350,"thread":20072}
```

Contraste que fecha a causa: mesmo crash, `MiniDumpWriteDump` chamado do filtro de excecao **dentro**
do alvo devolve `0x800703E6` (`ERROR_NOACCESS`) e grava 0 byte; como depurador externo grava 29.350
bytes com o exception stream correto. O registro JSON in-process continua existindo (rapido, sem
depurador); o dump completo e o caminho externo.

## Addendum 5 (2026-11-14 15:51) — duracao do patch nao e o gatilho; o protocolo `--restore` sobrevive

Quatro injecoes in-game no mesmo dia, com o entry de `user32!PeekMessageW` auditado por `hv_mem peek`
(`patch14-nosso` x `prologo-original`) e o processo vigiado por `hv_watch`:

| # | pid | patch instalado | patch removido em | morte | veredito |
|---|---|---|---|---|---|
| 1 | 20300 | 18:09:25Z | nunca | 18:11:24Z (+119 s) | `0xC0000409` |
| 2 | 8432 | 18:13:30Z | nunca | 18:15:27Z (+117 s) | `0xC0000409` |
| 3 | 18248 | 18:43:16Z | 18:44:21Z (t+65 s, via `hv_mem write` confirmado) | 18:45:08Z (+112 s) | `0xC0000409` — **remover o patch 47 s antes nao salvou** |
| 4 | 21980 | 18:48:30Z | 18:48:33Z (t+3 s, `--restore` do proprio injetor) | — | **vivo** |

Teste de controle no mesmo pid=21980, antes do #4:

```
hv_load --stage 0 --restore   -> TICKS delta=5760, PATCH removido, imagem em 0x21E1B120000
                                vivo a t+141 s (passou a janela de ~113 s)  => imagem mapeada sozinha nao mata
hv_load --stage 3 --restore   -> dllmain_rodou=1, place=137629355240872, visited=59623, scripts=38559,
                                PATCH removido em t+3 s
                                vivo a t+344 s (5min44) e ainda vivo a t+~18 min
                                (uptime 1273 s as 16:06Z, ainda em jogo, job novo 9b61e730)
```

Leitura honesta: **a hipotese "patch permanente mata" esta refutada como causa unica** (o caso 3 removeu
o patch e morreu igual), e **o caso 4 mostra que o mesmo payload, com o patch vivo por ~3 s, atravessa a
janela onde os outros morreram**. O que ainda nao esta isolado e o que existe entre 3 s e 65 s de
exposicao — pode ser tempo de patch ou o instante de uma varredura periodica do anti-tamper.

Protocolo a partir de agora: **`hv_load <pid> C:/hv/mo-client.dll "user32.dll!PeekMessageW" --stage 3
--restore`** e, para medicao longa, `hv_watch <pid> --stall-sec 25`. O `--restore` e' o que mantem a
janela de modificacao em ~3 s.

## Addendum 6 (2026-11-14 16:03) — dump por fora estava 2/5 e virou 5/5 (com o erro medido)

O dump externo do addendum 4 era instavel e isso so apareceu quando o proprio teste rodou 5 vezes:

```
2/5  (primeira versao)   falhas com MiniDumpWriteDump=0, err=0x800706F8 (ERROR_INVALID_USER_BUFFER)
3/5  (dump so na 2a chance, dwFirstChance==0)
5/5  (3 estrategias em cascata + crash do alvo em 9 s em vez de 2,5 s)
```

Duas causas, ambas medidas:

1. **Exception stream do `MiniDumpWriteDump` falha de forma intermitente** com `0x800706F8` mesmo com o
   alvo parado no AV. Agora o `hv_watch` tenta em cascata: `MiniDumpNormal` + exception stream ->
   `MiniDumpNormal` sem exception stream -> `MiniDumpWithDataSegs` sem exception stream, e grava no
   evento qual modo pegou (`"mode":0|1|2`). Nas 5 rodadas: 4 x modo 0, 1 x modo 1 — a cascata e' o que
   garante o dump.
2. **`victim.exe spinw-crash` crashava em 2,5 s, antes do `hv_load` terminar de mapear (~3 s)**, o que
   fazia o dump sair de um processo meio-injetado. O modo agora aceita o atraso: `spinw-crash 9000`.

Suite final: `roblox/tool/probes/verify-hv2.py` -> **24 checks, exit 0**, incluindo
`hv_watch --dump gera MDMP -- 41742 bytes` e a checagem de offset agora valida
`module_base + module_offset == address` em vez de fixar o RVA do `victim.exe` (que muda a cada edit).
