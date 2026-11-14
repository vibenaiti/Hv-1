# Baseline UNC — HV-2 2.7.0 (2026-11-14)

Contrato de compatibilidade adotado: **UNC** (unified-naming-convention/NamingStandard) e sua
medicao **sUNC**. Motivo: os scripts do mercado sao escritos contra esse contrato e as listagens
exigem nota ("80%+ sUNC"); o Wave esta em 100% sUNC / 99% UNC. Script-por-script nao escala.

## Como reproduzir (nao versionamos o script de terceiro)

```
curl -sL https://raw.githubusercontent.com/unified-naming-convention/NamingStandard/main/UNCCheckEnv.lua \
     -o C:/hv/rbx-fs/unccheck.lua
# painel ativo + Roblox anexado; depois:
hv2ctl.exe uis '{"cmd":"execfile","path":"C:/hv/rbx-fs/unccheck.lua"}'
hv2ctl.exe uis '{"cmd":"log","n":9000}'
```

## Resultado (cliente vivo, place 98800969324557)

```
UNC Summary
✅ Tested with a 25% success rate (21 out of 83)
⛔ 62 tests failed
⚠️ 13 globals are missing aliases
```

Referencia de mercado: Wave = 100% sUNC / 99% UNC.

## Classificacao das 62 falhas

### A. Implementavel fora de processo (23) — o caminho curto

`cache.invalidate`, `cache.iscached`, `cache.replace`, `cloneref`, `compareinstances`,
`crypt.encrypt`, `crypt.decrypt`, `crypt.generatebytes`, `crypt.generatekey`,
`debug.getinfo`, `listfiles`, `lz4compress`, `lz4decompress`, `request` (+ `HttpService:JSONDecode`),
`setfpscap`, `loadstring` (a callback falha em algo adjacente), `debug.getconstant(s)`,
`debug.getproto(s)`, `debug.getstack`, `debug.setconstant`, `debug.setstack`.

Notas de causa medida na propria saida do checker:
- `crypt.generatebytes` falhou com **"base64 invalido"** -> a UNC espera **string base64**, nao bytes crus.
- `listfiles` falhou com **"Did not return a file path"** -> precisa devolver **caminho completo**.
- `request` falhou com **"missing method 'JSONDecode' of Instance"** -> falta
  `HttpService:JSONDecode/JSONEncode`.
- `setfpscap` falhou com **"arithmetic (div) on number and nil"** -> falta `getfpscap()` de par.
- `debug.getconstant(s)/getproto(s)/getstack/setstack` -> o Luau nao expoe esses na API C
  (declarar `absent` com motivo, nao fingir).

### B. Exige in-process (39) — a decisao de arquitetura

closures (`hookfunction`, `newcclosure`, `clonefunction`, `replaceclosure`, `getscriptclosure`),
metatable (`getrawmetatable`, `setrawmetatable`, `hookmetamethod`, `setreadonly`, `isreadonly`,
`getnamecallmethod`), conexoes (`getconnections`, `fireclickdetector`, `getcallbackvalue`),
GC/scripts (`getgc`, `getscripts`, `getscriptbytecode`, `getscripthash`, `getsenv`,
`getloadedmodules`, `getrunningscripts`, `getrenv`), identidade de thread, `gethui`,
`getinstances`/`getnilinstances`, `gethiddenproperty`, `isscriptable`/`setscriptable`,
`getcustomasset`, Drawing completo, `WebSocket.connect`.

`getrenv` falhou com **"The variable _G in the executor is identical to _G in the game"** —
a UNC exige que `getrenv()` seja o ambiente DO JOGO; fora de processo isso nao existe.

### C. Aliases faltando (18 nomes)

`base64_encode`/`base64_decode` (+ prefixo `crypt.`), `toclipboard`, `getscriptfunction`,
`replaceclosure`, `checkclosure`, `isourclosure`, `consoleinput`, `consoleprint`,
`consolesettitle`, `isgameactive`, `dumpstring`, `getidentity`/`getthreadcontext`,
`setidentity`/`setthreadcontext`.

## Leitura estrategica

- 25% -> ~50% sai de trabalho **user-mode, sem driver**: aliases + A (23 itens).
- Os 39 itens de B sao exatamente o conjunto que a fronteira out-of-process bloqueia — e a
  medicao da decisao sobre injection (que o cliente sem protecao agora permite sem BYOVD).
- Substitui, como bussola, o corpus de 24 scripts: aqui a nota e unica, publica e comparavel.
