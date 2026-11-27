# CAPABILITY-GAP — nomes que o Wave expoe e faltam no manifesto HV-2 (ranqueado)

> Fato medido = nome presente no Wave com arquivo/offset. Inferencia = custo/viabilidade (estimativa).

## Fontes
- Superficie Wave: `C:\hv\decode\out\wave-lsp.d.luau` (203 funcoes + 18 classes = 221 identificadores;
  parse por regex `declare function`/`function`). Espelhada em `C:\hv\wave-analise\WAVE-SURFACE.md` §3.2.
- Manifesto HV-2: `C:\Users\Administrator\work\hv-1\roblox\src\rbx_modules.cpp` (arrays `F_*`;
  fonte de verdade; espelhado em `docs/MODULES.md`). CLI confirma: `mo-rbx-host.exe --status` = 18 modulos, 120 funcoes.
- Corpus: 19 arquivos `C:\hv\rbx-fs\corpus\*.lua`.

## Numeros (medidos)
- Wave declara **203 funcoes** (das 221 ids; 18 sao classes).
- Presentes no manifesto HV-2: **68** funcoes do Wave (interseccao Wave ∩ manifesto = 203 − 135).
- **Ausentes no manifesto: 135** funcoes. Viabilidade: **implementavel = 61**, so-in-process = 73, irrelevante = 1.
- Refs do corpus: **apenas `loadstring` aparece (1/19, em `Hub.lua`)**; todos os outros 134 = 0/19. O corpus e majoritariamente ofuscado e nao chama a superficie do executor por nome.
- Discrepancia honesta: o Anexo C do WAVE-SURFACE afirma 151 ausentes; a  medicao direta (lsp ∩ manifesto) da **135**. Os 22 nomes a mais no Anexo C ja existem no manifesto (ex. `Drawing.new`, `crypt.hash`, `debug.getupvalues`, `httpget`, `keyrelease`, `queueonteleport`, `get_thread_identity`).
- Ja registrados no runtime mas **nao declarados** no manifesto: `loadstring` (`mod_env.cpp:105`), `write_clipboard` (`setclipboard`/clipboard em `mod_misc.cpp`). Corrigir doc, nao codigo.

## Ranking (refs corpus desc > implementavel > custo asc > alfabetico)

| # | nome | categoria Wave | offset DLL | refs corpus | implementavel? | custo | motivo |
|---:|---|---|---:|---:|---|---:|---|
| 1 | `loadstring` | Environment / executor | 0x178b9a | 1/19 | implementavel | 0 | SIM, custo 0 — ja registrado no runtime, falta so declarar no manifesto |
| 2 | `write_clipboard` | Environment / executor | 0x1789f4 | 0/19 | implementavel | 0 | SIM, custo 0 — ja registrado no runtime, falta so declarar no manifesto |
| 3 | `base64.decode` | Crypt / compression | 0x179bea | 0/19 | implementavel | 1 | SIM — alias/wrapper de 1 linha sobre API ja existente |
| 4 | `base64.encode` | Crypt / compression | 0x179b90 | 0/19 | implementavel | 1 | SIM — alias/wrapper de 1 linha sobre API ja existente |
| 5 | `compareinstances` | Environment / executor | 0x175f72 | 0/19 | implementavel | 1 | SIM — alias/wrapper de 1 linha sobre API ja existente |
| 6 | `crypt.base64.decode` | Crypt / compression | 0x179b2a | 0/19 | implementavel | 1 | SIM — alias/wrapper de 1 linha sobre API ja existente |
| 7 | `crypt.base64.encode` | Crypt / compression | 0x179ac4 | 0/19 | implementavel | 1 | SIM — alias/wrapper de 1 linha sobre API ja existente |
| 8 | `executescript` | Environment / executor | 0x17d4d6 | 0/19 | implementavel | 1 | SIM — alias/wrapper de 1 linha sobre API ja existente |
| 9 | `getfpscap` | Environment / executor | 0x17d74a | 0/19 | implementavel | 1 | SIM — alias/wrapper de 1 linha sobre API ja existente |
| 10 | `http.Request` | HTTP / WebSocket | 0x17c8e6 | 0/19 | implementavel | 1 | SIM — alias/wrapper de 1 linha sobre API ja existente |
| 11 | `isrbxactive` | Environment / executor | 0x17894e | 0/19 | implementavel | 1 | SIM — alias/wrapper de 1 linha sobre API ja existente |
| 12 | `iswindowactive` | Environment / executor | 0x17499c | 0/19 | implementavel | 1 | SIM — alias/wrapper de 1 linha sobre API ja existente |
| 13 | `mouse2press` | Input | 0x174bbe | 0/19 | implementavel | 1 | SIM — alias/wrapper de 1 linha sobre API ja existente |
| 14 | `mouse2release` | Input | 0x174c04 | 0/19 | implementavel | 1 | SIM — alias/wrapper de 1 linha sobre API ja existente |
| 15 | `rconsolecreate` | Console | 0x179dfa | 0/19 | implementavel | 1 | SIM — alias/wrapper de 1 linha sobre API ja existente |
| 16 | `rconsoledestroy` | Console | 0x179e36 | 0/19 | implementavel | 1 | SIM — alias/wrapper de 1 linha sobre API ja existente |
| 17 | `rconsoleinput` | Console | 0x1756b0 | 0/19 | implementavel | 1 | SIM — alias/wrapper de 1 linha sobre API ja existente |
| 18 | `rconsolename` | Console | 0x175606 | 0/19 | implementavel | 1 | SIM — alias/wrapper de 1 linha sobre API ja existente |
| 19 | `rconsolesettitle` | Console | 0x179fc2 | 0/19 | implementavel | 1 | SIM — alias/wrapper de 1 linha sobre API ja existente |
| 20 | `appendfileasync` | Filesystem | 0x17b1b2 | 0/19 | implementavel | 2 | SIM — IO/estado local simples (sandbox/Win32), sem heap do cliente |
| 21 | `clearteleportqueue` | Environment / executor | 0x17d52c | 0/19 | implementavel | 2 | SIM — IO/estado local simples (sandbox/Win32), sem heap do cliente |
| 22 | `getcustomasset` | Environment / executor | 0x173c74 | 0/19 | implementavel | 2 | SIM — IO/estado local simples (sandbox/Win32), sem heap do cliente |
| 23 | `getfflag` | Environment / executor | 0x17d784 | 0/19 | implementavel | 2 | SIM — IO/estado local simples (sandbox/Win32), sem heap do cliente |
| 24 | `gethwid` | Environment / executor | 0x17d8dc | 0/19 | implementavel | 2 | SIM — IO/estado local simples (sandbox/Win32), sem heap do cliente |
| 25 | `getsynasset` | Environment / executor | 0x175d86 | 0/19 | implementavel | 2 | SIM — IO/estado local simples (sandbox/Win32), sem heap do cliente |
| 26 | `getteleportqueue` | Environment / executor | 0x17d570 | 0/19 | implementavel | 2 | SIM — IO/estado local simples (sandbox/Win32), sem heap do cliente |
| 27 | `loadfileasync` | Filesystem | 0x17b22a | 0/19 | implementavel | 2 | SIM — IO/estado local simples (sandbox/Win32), sem heap do cliente |
| 28 | `setfflag` | Environment / executor | 0x175c46 | 0/19 | implementavel | 2 | SIM — IO/estado local simples (sandbox/Win32), sem heap do cliente |
| 29 | `setrbxclipboard` | Environment / executor | 0x17d61a | 0/19 | implementavel | 2 | SIM — IO/estado local simples (sandbox/Win32), sem heap do cliente |
| 30 | `writefileasync` | Filesystem | 0x17b13c | 0/19 | implementavel | 2 | SIM — IO/estado local simples (sandbox/Win32), sem heap do cliente |
| 31 | `cleardrawcache` | Drawing | 0x173672 | 0/19 | implementavel | 3 | SIM — exige leitura nova por offset/walk (mesma tecnica de getscripts) |
| 32 | `dumpstring` | Scripts / reflection | 0x175350 | 0/19 | implementavel | 3 | SIM — exige leitura nova por offset/walk (mesma tecnica de getscripts) |
| 33 | `gethiddenproperty` | Instances / world | 0x174196 | 0/19 | implementavel | 3 | SIM — exige leitura nova por offset/walk (mesma tecnica de getscripts) |
| 34 | `getinstances` | Instances / world | 0x173864 | 0/19 | implementavel | 3 | SIM — exige leitura nova por offset/walk (mesma tecnica de getscripts) |
| 35 | `getloadedmodules` | Scripts / reflection | 0x173aca | 0/19 | implementavel | 3 | SIM — exige leitura nova por offset/walk (mesma tecnica de getscripts) |
| 36 | `getnilinstances` | Instances / world | 0x1739d0 | 0/19 | implementavel | 3 | SIM — exige leitura nova por offset/walk (mesma tecnica de getscripts) |
| 37 | `getproperties` | Instances / world | 0x174082 | 0/19 | implementavel | 3 | SIM — exige leitura nova por offset/walk (mesma tecnica de getscripts) |
| 38 | `getrenderproperty` | Drawing | 0x1738ce | 0/19 | implementavel | 3 | SIM — exige leitura nova por offset/walk (mesma tecnica de getscripts) |
| 39 | `getrunningscripts` | Scripts / reflection | 0x174142 | 0/19 | implementavel | 3 | SIM — exige leitura nova por offset/walk (mesma tecnica de getscripts) |
| 40 | `getscripthash` | Scripts / reflection | 0x1746b0 | 0/19 | implementavel | 3 | SIM — exige leitura nova por offset/walk (mesma tecnica de getscripts) |
| 41 | `getsimulationradius` | Instances / world | 0x17beb8 | 0/19 | implementavel | 3 | SIM — exige leitura nova por offset/walk (mesma tecnica de getscripts) |
| 42 | `getspecialinfo` | Environment / executor | 0x175ef4 | 0/19 | implementavel | 3 | SIM — exige leitura nova por offset/walk (mesma tecnica de getscripts) |
| 43 | `iscorescript` | Scripts / reflection | 0x17cd84 | 0/19 | implementavel | 3 | SIM — exige leitura nova por offset/walk (mesma tecnica de getscripts) |
| 44 | `ismoduleloaded` | Scripts / reflection | 0x17cd1e | 0/19 | implementavel | 3 | SIM — exige leitura nova por offset/walk (mesma tecnica de getscripts) |
| 45 | `isnetworkowner` | Instances / world | 0x174010 | 0/19 | implementavel | 3 | SIM — exige leitura nova por offset/walk (mesma tecnica de getscripts) |
| 46 | `isrenderobj` | Drawing | 0x173966 | 0/19 | implementavel | 3 | SIM — exige leitura nova por offset/walk (mesma tecnica de getscripts) |
| 47 | `isrenderproperty` | Drawing | 0x17ac0c | 0/19 | implementavel | 3 | SIM — exige leitura nova por offset/walk (mesma tecnica de getscripts) |
| 48 | `setrenderproperty` | Drawing | 0x1736d6 | 0/19 | implementavel | 3 | SIM — exige leitura nova por offset/walk (mesma tecnica de getscripts) |
| 49 | `Request` | HTTP / WebSocket | 0x17886e | 0/19 | implementavel | 4 | SIM — engenharia pesada (crypto/algoritmo/decompiler), mas 100% fora de processo |
| 50 | `crypt.decrypt` | Crypt / compression | 0x17971c | 0/19 | implementavel | 4 | SIM — engenharia pesada (crypto/algoritmo/decompiler), mas 100% fora de processo |
| 51 | `crypt.encrypt` | Crypt / compression | 0x17965c | 0/19 | implementavel | 4 | SIM — engenharia pesada (crypto/algoritmo/decompiler), mas 100% fora de processo |
| 52 | `crypt.generatekey` | Crypt / compression | 0x17982c | 0/19 | implementavel | 4 | SIM — engenharia pesada (crypto/algoritmo/decompiler), mas 100% fora de processo |
| 53 | `crypt.hmac` | Crypt / compression | 0x1798f0 | 0/19 | implementavel | 4 | SIM — engenharia pesada (crypto/algoritmo/decompiler), mas 100% fora de processo |
| 54 | `crypt.lz4compress` | Crypt / compression | 0x1799e0 | 0/19 | implementavel | 4 | SIM — engenharia pesada (crypto/algoritmo/decompiler), mas 100% fora de processo |
| 55 | `crypt.lz4decompress` | Crypt / compression | 0x179a42 | 0/19 | implementavel | 4 | SIM — engenharia pesada (crypto/algoritmo/decompiler), mas 100% fora de processo |
| 56 | `crypt.random` | Crypt / compression | 0x179984 | 0/19 | implementavel | 4 | SIM — engenharia pesada (crypto/algoritmo/decompiler), mas 100% fora de processo |
| 57 | `decompile` | Scripts / reflection | 0x1753b8 | 0/19 | implementavel | 4 | SIM — engenharia pesada (crypto/algoritmo/decompiler), mas 100% fora de processo |
| 58 | `lz4compress` | Crypt / compression | 0x174e82 | 0/19 | implementavel | 4 | SIM — engenharia pesada (crypto/algoritmo/decompiler), mas 100% fora de processo |
| 59 | `lz4decompress` | Crypt / compression | 0x174ee6 | 0/19 | implementavel | 4 | SIM — engenharia pesada (crypto/algoritmo/decompiler), mas 100% fora de processo |
| 60 | `require` | Environment / executor | 0x17d844 | 0/19 | implementavel | 4 | SIM — engenharia pesada (crypto/algoritmo/decompiler), mas 100% fora de processo |
| 61 | `saveinstance` | Cache / misc | 0x17600a | 0/19 | implementavel | 4 | SIM — engenharia pesada (crypto/algoritmo/decompiler), mas 100% fora de processo |
| 62 | `actor.createcommchannel` | Thread / actor | 0x17dbb0 | 0/19 | nao | - | nao — identidade de thread e Actors do processo alvo; exigiria injecao (Lei 1) |
| 63 | `actor.getactorfromthread` | Thread / actor | 0x17d912 | 0/19 | nao | - | nao — identidade de thread e Actors do processo alvo; exigiria injecao (Lei 1) |
| 64 | `actor.getactors` | Thread / actor | 0x17d9e4 | 0/19 | nao | - | nao — identidade de thread e Actors do processo alvo; exigiria injecao (Lei 1) |
| 65 | `actor.getactorthreads` | Thread / actor | 0x17da36 | 0/19 | nao | - | nao — identidade de thread e Actors do processo alvo; exigiria injecao (Lei 1) |
| 66 | `actor.getcommchannel` | Thread / actor | 0x17dc1e | 0/19 | nao | - | nao — identidade de thread e Actors do processo alvo; exigiria injecao (Lei 1) |
| 67 | `actor.getcurrentactor` | Thread / actor | 0x17d98c | 0/19 | nao | - | nao — identidade de thread e Actors do processo alvo; exigiria injecao (Lei 1) |
| 68 | `actor.runonactor` | Thread / actor | 0x17da90 | 0/19 | nao | - | nao — identidade de thread e Actors do processo alvo; exigiria injecao (Lei 1) |
| 69 | `actor.runonthread` | Thread / actor | 0x17db20 | 0/19 | nao | - | nao — identidade de thread e Actors do processo alvo; exigiria injecao (Lei 1) |
| 70 | `cache.invalidate` | Cache / misc | 0x178c2a | 0/19 | nao | - | nao — estado interno do cliente; exigiria injecao (Lei 1) |
| 71 | `cache.iscached` | Cache / misc | 0x178c8a | 0/19 | nao | - | nao — estado interno do cliente; exigiria injecao (Lei 1) |
| 72 | `cache.replace` | Cache / misc | 0x178cf0 | 0/19 | nao | - | nao — estado interno do cliente; exigiria injecao (Lei 1) |
| 73 | `cansignalreplicate` | Signals / connections | 0x17bcae | 0/19 | nao | - | nao — heap de sinais/conexoes do cliente; exigiria injecao (Lei 1) |
| 74 | `checkparallel` | Thread / actor | 0x17dc88 | 0/19 | nao | - | nao — identidade de thread e Actors do processo alvo; exigiria injecao (Lei 1) |
| 75 | `clonefunction` | Closure / hooks | 0x175dee | 0/19 | nao | - | nao — closures/hooks vivem na VM do cliente (substituir proto/upvalue); exigiria injecao (Lei 1) |
| 76 | `cloneref` | Environment / executor | 0x17459c | 0/19 | nao | - | nao — GC/thread/registro do cliente; exigiria injecao (Lei 1) |
| 77 | `debug.getconstant` | Debug | 0x17a0a0 | 0/19 | nao | - | nao — protos/stack/TValue do cliente; exigiria injecao (Lei 1) |
| 78 | `debug.getconstants` | Debug | 0x17a156 | 0/19 | nao | - | nao — protos/stack/TValue do cliente; exigiria injecao (Lei 1) |
| 79 | `debug.getinfo` | Debug | 0x17a1f8 | 0/19 | nao | - | nao — protos/stack/TValue do cliente; exigiria injecao (Lei 1) |
| 80 | `debug.getmetatable` | Debug | 0x17a924 | 0/19 | nao | - | nao — protos/stack/TValue do cliente; exigiria injecao (Lei 1) |
| 81 | `debug.getproto` | Debug | 0x17a2a4 | 0/19 | nao | - | nao — protos/stack/TValue do cliente; exigiria injecao (Lei 1) |
| 82 | `debug.getprotos` | Debug | 0x17a3d6 | 0/19 | nao | - | nao — protos/stack/TValue do cliente; exigiria injecao (Lei 1) |
| 83 | `debug.getreg` | Debug | 0x17a896 | 0/19 | nao | - | nao — protos/stack/TValue do cliente; exigiria injecao (Lei 1) |
| 84 | `debug.getregistry` | Debug | 0x17a8d8 | 0/19 | nao | - | nao — protos/stack/TValue do cliente; exigiria injecao (Lei 1) |
| 85 | `debug.getstack` | Debug | 0x17a494 | 0/19 | nao | - | nao — protos/stack/TValue do cliente; exigiria injecao (Lei 1) |
| 86 | `debug.setconstant` | Debug | 0x17a674 | 0/19 | nao | - | nao — protos/stack/TValue do cliente; exigiria injecao (Lei 1) |
| 87 | `debug.setmetatable` | Debug | 0x17a998 | 0/19 | nao | - | nao — protos/stack/TValue do cliente; exigiria injecao (Lei 1) |
| 88 | `debug.setstack` | Debug | 0x17a740 | 0/19 | nao | - | nao — protos/stack/TValue do cliente; exigiria injecao (Lei 1) |
| 89 | `debug.validlevel` | Debug | 0x17a002 | 0/19 | nao | - | nao — protos/stack/TValue do cliente; exigiria injecao (Lei 1) |
| 90 | `defersignal` | Signals / connections | 0x17b93a | 0/19 | nao | - | nao — heap de sinais/conexoes do cliente; exigiria injecao (Lei 1) |
| 91 | `filtergc` | Environment / executor | 0x1743b6 | 0/19 | nao | - | nao — GC/thread/registro do cliente; exigiria injecao (Lei 1) |
| 92 | `fireproximityprompt` | Signals / connections | 0x173f68 | 0/19 | nao | - | nao — heap de sinais/conexoes do cliente; exigiria injecao (Lei 1) |
| 93 | `firetouchinterest` | Signals / connections | 0x17b75a | 0/19 | nao | - | nao — heap de sinais/conexoes do cliente; exigiria injecao (Lei 1) |
| 94 | `getcallbackvalue` | Signals / connections | 0x173e20 | 0/19 | nao | - | nao — heap de sinais/conexoes do cliente; exigiria injecao (Lei 1) |
| 95 | `getcallingscript` | Scripts / reflection | 0x174510 | 0/19 | nao | - | nao — estado interno do cliente; exigiria injecao (Lei 1) |
| 96 | `getfunctionhash` | Closure / hooks | 0x178ed8 | 0/19 | nao | - | nao — closures/hooks vivem na VM do cliente (substituir proto/upvalue); exigiria injecao (Lei 1) |
| 97 | `getgc` | Environment / executor | 0x1737ac | 0/19 | nao | - | nao — GC/thread/registro do cliente; exigiria injecao (Lei 1) |
| 98 | `gethui` | Instances / world | 0x174104 | 0/19 | nao | - | nao — estado interno do cliente; exigiria injecao (Lei 1) |
| 99 | `getscriptclosure` | Scripts / reflection | 0x174610 | 0/19 | nao | - | nao — estado interno do cliente; exigiria injecao (Lei 1) |
| 100 | `getscriptfromthread` | Scripts / reflection | 0x17ce60 | 0/19 | nao | - | nao — estado interno do cliente; exigiria injecao (Lei 1) |
| 101 | `getsenv` | Scripts / reflection | 0x174476 | 0/19 | nao | - | nao — estado interno do cliente; exigiria injecao (Lei 1) |
| 102 | `gettenv` | Environment / executor | 0x17d11e | 0/19 | nao | - | nao — GC/thread/registro do cliente; exigiria injecao (Lei 1) |
| 103 | `getthreadcontext` | Thread / actor | 0x17cb54 | 0/19 | nao | - | nao — GC/thread/registro do cliente; exigiria injecao (Lei 1) |
| 104 | `getthreadidentity` | Thread / actor | 0x174d76 | 0/19 | nao | - | nao — GC/thread/registro do cliente; exigiria injecao (Lei 1) |
| 105 | `isexecutorclosure` | Environment / executor | 0x175266 | 0/19 | nao | - | nao — GC/thread/registro do cliente; exigiria injecao (Lei 1) |
| 106 | `isfunctionhooked` | Closure / hooks | 0x179430 | 0/19 | nao | - | nao — closures/hooks vivem na VM do cliente (substituir proto/upvalue); exigiria injecao (Lei 1) |
| 107 | `islineinfo` | Closure / hooks | 0x17935e | 0/19 | nao | - | nao — closures/hooks vivem na VM do cliente (substituir proto/upvalue); exigiria injecao (Lei 1) |
| 108 | `isreadonly` | Metatable / namecall | 0x174924 | 0/19 | nao | - | nao — metatable/TValue no heap do cliente; exigiria injecao (Lei 1) |
| 109 | `isscriptable` | Instances / world | 0x173cdc | 0/19 | nao | - | nao — estado interno do cliente; exigiria injecao (Lei 1) |
| 110 | `isunhookable` | Closure / hooks | 0x1794ae | 0/19 | nao | - | nao — closures/hooks vivem na VM do cliente (substituir proto/upvalue); exigiria injecao (Lei 1) |
| 111 | `iswriteable` | Metatable / namecall | 0x17c260 | 0/19 | nao | - | nao — metatable/TValue no heap do cliente; exigiria injecao (Lei 1) |
| 112 | `makereadonly` | Metatable / namecall | 0x17c54c | 0/19 | nao | - | nao — metatable/TValue no heap do cliente; exigiria injecao (Lei 1) |
| 113 | `makeunhookable` | Closure / hooks | 0x179524 | 0/19 | nao | - | nao — closures/hooks vivem na VM do cliente (substituir proto/upvalue); exigiria injecao (Lei 1) |
| 114 | `makewriteable` | Metatable / namecall | 0x17c4e8 | 0/19 | nao | - | nao — metatable/TValue no heap do cliente; exigiria injecao (Lei 1) |
| 115 | `newlclosure` | Closure / hooks | 0x1792b2 | 0/19 | nao | - | nao — closures/hooks vivem na VM do cliente (substituir proto/upvalue); exigiria injecao (Lei 1) |
| 116 | `oth.getoriginalthread` | Closure / hooks | 0x17df0a | 0/19 | nao | - | nao — closures/hooks vivem na VM do cliente (substituir proto/upvalue); exigiria injecao (Lei 1) |
| 117 | `oth.getrootcallback` | Closure / hooks | 0x17de54 | 0/19 | nao | - | nao — closures/hooks vivem na VM do cliente (substituir proto/upvalue); exigiria injecao (Lei 1) |
| 118 | `oth.hook` | Closure / hooks | 0x17dccc | 0/19 | nao | - | nao — closures/hooks vivem na VM do cliente (substituir proto/upvalue); exigiria injecao (Lei 1) |
| 119 | `oth.ishookthread` | Closure / hooks | 0x17dec0 | 0/19 | nao | - | nao — closures/hooks vivem na VM do cliente (substituir proto/upvalue); exigiria injecao (Lei 1) |
| 120 | `oth.unhook` | Closure / hooks | 0x17dd90 | 0/19 | nao | - | nao — closures/hooks vivem na VM do cliente (substituir proto/upvalue); exigiria injecao (Lei 1) |
| 121 | `protect_gui` | Environment / executor | 0x178ad2 | 0/19 | nao | - | nao — GC/registro/ambiente do cliente; exigiria injecao (Lei 1) |
| 122 | `replicatesignal` | Signals / connections | 0x17bd2a | 0/19 | nao | - | nao — heap de sinais/conexoes do cliente; exigiria injecao (Lei 1) |
| 123 | `restorefunction` | Closure / hooks | 0x1790b0 | 0/19 | nao | - | nao — closures/hooks vivem na VM do cliente (substituir proto/upvalue); exigiria injecao (Lei 1) |
| 124 | `setcorescript` | Scripts / reflection | 0x17cde6 | 0/19 | nao | - | nao — estado interno do cliente; exigiria injecao (Lei 1) |
| 125 | `sethiddenproperty` | Instances / world | 0x17422e | 0/19 | nao | - | nao — estado interno do cliente; exigiria injecao (Lei 1) |
| 126 | `sethiddenstack` | Closure / hooks | 0x17aa2a | 0/19 | nao | - | nao — closures/hooks vivem na VM do cliente (substituir proto/upvalue); exigiria injecao (Lei 1) |
| 127 | `setnamecallmethod` | Metatable / namecall | 0x175d18 | 0/19 | nao | - | nao — metatable/TValue no heap do cliente; exigiria injecao (Lei 1) |
| 128 | `setrawmetatable` | Metatable / namecall | 0x1747d6 | 0/19 | nao | - | nao — metatable/TValue no heap do cliente; exigiria injecao (Lei 1) |
| 129 | `setscriptable` | Instances / world | 0x173d72 | 0/19 | nao | - | nao — estado interno do cliente; exigiria injecao (Lei 1) |
| 130 | `setsimulationradius` | Instances / world | 0x1742dc | 0/19 | nao | - | nao — estado interno do cliente; exigiria injecao (Lei 1) |
| 131 | `setthreadcontext` | Thread / actor | 0x17cb9c | 0/19 | nao | - | nao — GC/thread/registro do cliente; exigiria injecao (Lei 1) |
| 132 | `setthreadidentity` | Thread / actor | 0x174dca | 0/19 | nao | - | nao — GC/thread/registro do cliente; exigiria injecao (Lei 1) |
| 133 | `setwriteable` | Metatable / namecall | 0x17c44c | 0/19 | nao | - | nao — metatable/TValue no heap do cliente; exigiria injecao (Lei 1) |
| 134 | `unprotect_gui` | Environment / executor | 0x178b34 | 0/19 | nao | - | nao — GC/registro/ambiente do cliente; exigiria injecao (Lei 1) |
| 135 | `isluau` | Environment / executor | 0x17d8a6 | 0/19 | irrelevante | - | nao — irrelevante para o desenho (identificacao de runtime) |

## Top 10 mais baratos de implementar (implementaveis, menor custo; desbloqueiam mais scripts)

| ordem | nome | custo | por que e barato / o que destrava |
|---:|---|---:|---|
| 1 | `loadstring` | 0 | custo 0 — JA funciona no runtime (`mod_env.cpp:105`); so falta declarar. Contrapartida direta de `loadstring` usado por `Hub.lua`. |
| 2 | `write_clipboard` | 0 | custo 0 — JA registrado; so declarar. Alias de `setclipboard` (presente). |
| 3 | `base64.decode` | 1 | alias global de `crypt.base64decode` (presente) — nome que hubs chamam no `_G`. |
| 4 | `base64.encode` | 1 | alias global de `crypt.base64encode` (presente). |
| 5 | `compareinstances` | 1 | compara 2 Instances por identidade (walk ja existe); sem heap. |
| 6 | `crypt.base64.decode` | 1 | forma com ponto de `crypt.base64decode` (presente). |
| 7 | `crypt.base64.encode` | 1 | forma com ponto de `crypt.base64encode` (presente). |
| 8 | `executescript` | 1 | `loadstring(src)()` sobre a VM do host (ja temos `loadstring`). |
| 9 | `getfpscap` | 1 | leitura de estado local do cap de FPS (bookkeeping de `setfpscap`). |
| 10 | `http.Request` | 1 | alias de `request` (presente no modulo http). |

## Notas de metodo
- `implementavel` = viabilidade (i) do Anexo C, verificada nome a nome; `nao` = (ii) exige injeccao (proibida pela Lei 1).
- Custo: 0=so declarar; 1=alias de 1 linha; 2=IO local; 3=leitura nova por offset/walk; 4=engenharia pesada. **Inferencia.**
- Nenhuma leitura de memoria foi feita; so arquivos/texto e `mo-rbx-host.exe --status`.

## Reproduzir
```
C:/hv/mo-rbx-host.exe --status
# diff lsp x manifesto + grep corpus: script em %LOCALAPPDATA%/hermes/cache/scratch/
```

---
_Snapshot de analise de 2026-11-14 (HV-2 2.6.0). Offline/estatico; sem driver/BYOVD; Wave e Roblox nao executados._
