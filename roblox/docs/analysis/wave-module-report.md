# MODULE-REPORT — caracterização estática do runtime cliente do Wave

Análise **exclusivamente estática** (parsing de PE, metadados .NET, extração de strings, decompilação
de IL). O Wave **não foi executado**; nada foi injetado; nenhum diagrama de kernel foi tocado
(sem KDU/BYOVD/driver/DeviceIoControl/hypervisor). Todos os offsets são de **arquivo**, em hexadecimal.

Alvos medidos (build local única, 2026-11-02/08):

| # | arquivo | bytes | sha256 (prefixo) |
|---|---|---:|---|
| 1 | `bin\Module.dll` | 22.100.992 | `326c80cb…` |
| 2 | `bin\Loader.exe` | 65.139.728 | `174cd049…` |
| 3 | `dotnet-wave-ui.dll` | 68.543.488 | `ca6d4b05…` |
| 4 | `bin\AutoExecute\` | pasta, **0 arquivos** | — |
| 5 | `bin\tools\darklua\darklua.exe` | 8.652.288 | `0c8df78d…` |
| 6 | `bin\language-server\server\index.js` | 8.215.219 | `7a4f40a2…` |
| 7 | `dotnet-wave-ui.dll @0x173454` (blob `lsp.d.luau`) | 21.893 chars UTF-16 | — |
| 7b | `C:\hv\decode\out\wave-lsp.d.luau` (decodificado) | 21.895 bytes | — |

Ferramentas usadas: `pe.js` e `strx.js` (Node, em `%LOCALAPPDATA%\hermes\cache\scratch\`),
`rizin.exe` (0.9.1 static), `ilspycmd` (8.2.0.7535), Python do Blender 5.3, `<target> --status`.

---

## 1. Layout PE, entropia por seção, diretório CLR

Comando: `node pe.js <arquivo>` (parser PE próprio; entropia de Shannon por seção sobre o raw data).

### 1.1 `bin\Module.dll` — 9 seções, subsystem=2 (GUI), checksum=0x0

```
.text      vaddr=0x1000     vsize=0x79abc7   raw=0x0        H=0.00
.rdata     vaddr=0x79c000   vsize=0x2407b8   raw=0x0        H=0.00
.data      vaddr=0x9dd000   vsize=0x33670    raw=0x0        H=0.00
.pdata     vaddr=0xa11000   vsize=0x4a2d4    raw=0x0        H=0.00
.themida   vaddr=0xa5c000   vsize=0xb1e25f   raw=0x0        H=0.00
.themida   vaddr=0x157b000  vsize=0x500      raw=0x600@0x400    H=0.82
.themida   vaddr=0x157c000  vsize=0x1512dc0  raw=0x1512e00@0xa00 H=7.80   <-- carga útil (Themida)
.rsrc      vaddr=0x2a8f000  vsize=0x1d5      raw=0x200@0x1513800 H=4.74
.reloc     vaddr=0x2a90000  vsize=0xbc       raw=0x200@0x1513a00 H=2.26
dirs=16  export=[0,0]  import=[44101488,580]  resource=[44625920,469]  clr=[0,0]
```
- `.text/.rdata/.data/.pdata` com `raw size = 0` → **nada em disco fora de `.themida`** (packer).
- Três seções **`.themida`**; a maior tem 21.7 MB com **H=7.80** (≈ aleatório → criptografada/comprimida).
- `clr=[0,0]` → **não é .NET**.

Comando: `rizin -q -c "iI;iH;iS" bin\Module.dll`
```
arch x86  class PE32+  baddr 0x180000000  compiler "Linker 14.50"
compiled Thu Feb 26 09:39:40 2026 UTC-3   subsys Windows GUI
AddressOfEntryPoint 0x25faa9b → (rizin "ie") vaddr 0x1825faa9b  paddr 0x0107f49b
```
- O **entry point cai dentro da faixa `.themida`** (`paddr 0x107f49b` está entre `0xa00` e `0x1513800`).
- Bloco `iH` adicional: `NumberOfSections 9`, `SizeOfCode 7973888`, `Characteristics 0x2022`.

### 1.2 `bin\Loader.exe` — 14 seções, subsystem=2, checksum=0x3e1f411

```
.text      vsize=0x340f98    raw=0x341000@0x600      H=6.82
.rdata     vsize=0x11900c    raw=0x119200@0x341600   H=6.57
.data      vsize=0x174c3e0   raw=0x1746400@0x45a800  H=8.00
.pdata     vsize=0x1efcc     raw=0x1f000@0x1ba0c00   H=6.31
.text      vsize=0xd         raw=0x200@0x1bbfc00     H=0.18
.fptable   vsize=0x100       raw=0x200@0x1bbfe00     H=0.00
(unnamed)  vsize=0x1e0       raw=0x200@0x1bc0000     H=4.71
.reloc     vsize=0x49b0      raw=0x4a00@0x1bc0200    H=5.46
.idata     vsize=0x1000      raw=0x400@0x1bc4c00     H=3.10
.tls       vsize=0x1000      raw=0x200@0x1bc5000     H=0.36
.rsrc      vsize=0x1000      raw=0x200@0x1bc5200     H=4.71
.themida   vaddr=0x1bd3000   vsize=0x32c8000  raw=0x0     H=0.00   chars=0xe0000060
.boot      vaddr=0x4e9b000   vsize=0x225a000  raw=0x225a000@0x1bc5400  H=7.96  <-- 36 MB
.reloc     vsize=0x1000      raw=0x10@0x3e1f400      H=2.88
dirs=16  export=[0,0]  import=[29163848,460]  resource=[29171712,472]  clr=[0,0]
```
- **`.boot`** (36 MB, H=7.96) e **`.themida`** (52.6 MB de vsize, H=0.00, raw=0): assinatura clássica
  do loader Themida (`.boot` + `.themida`). `.data` H=8.00.
- `clr=[0,0]` → **não é .NET**. `.tls` + `.idata` presentes.

### 1.3 `dotnet-wave-ui.dll` — 2 seções, `clr=[8192,72]`

```
.text   vaddr=0x2000     vsize=0x412b420  raw=0x412b600@0x200     H=7.92
.rsrc   vaddr=0x412e000  vsize=0x32b88    raw=0x32c00@0x412b800   H=6.50
dirs=16 export=[0,0] import=[0,0] resource=[68345856,207752] clr=[8192,72]
```
- `clr=[8192,72]` presente → **assembly .NET**. Sem imports nativos (gerenciado). `.rsrc` grande
  (207.752 B) contém o XAML/BAML e demais recursos embarcados.

**Conclusão de proteção (fato):** `Module.dll` e `Loader.exe` estão empacotados com **Themida**
(seções nomeadas `.themida`; no Loader também `.boot`), com a carga útil em seção de entropia ≈7.8–8.0
e nenhuma seção de código em claro. `dotnet-wave-ui.dll` **não** está empacotada — é IL gerenciada
legível.

---

## 2. Recursos de versão e de aplicação

Comando: `rizin -q -c "iR" <arquivo>`

```
== bin\Module.dll ==
Resource 0  name: 2  type: MANIFEST  lang: LANG_ENGLISH  paddr: 0x01513858  size: 381

== bin\Loader.exe ==
Resource 0  name: 1  type: MANIFEST  lang: LANG_ENGLISH  paddr: 0x01bc5258  size: 381
```
- **Só existe RT_MANIFEST** em cada arquivo. **Não há `VS_VERSIONINFO`** (recurso de versão ausente):
  típico de binário Themida (o packer remove o recurso de versão). Conteúdo do manifesto (381 B, lido
  com Python seek em `0x1513858` / `0x1bc5258`):

```xml
<assembly xmlns='urn:schemas-microsoft-com:asm.v1' manifestVersion='1.0'>
  <trustInfo xmlns="urn:schemas-microsoft-com:asm.v3"><security>
    <requestedPrivileges><requestedExecutionLevel level='asInvoker' uiAccess='false'/>
  </requestedPrivileges></security></trustInfo>
</assembly>
```
- `asInvoker`/`uiAccess='false'` → sem pedido de elevação. O **único** dado de "versão" recuperável é a
  string interna no Loader `0.746.0.7461267` (medida antes em `[LOADER:0x3458d8]`, ver WAVE-SURFACE §1.2),
  não um recurso VS_VERSIONINFO.

---

## 3. Funções importadas

Comando: `rizin -q -c "ii" <arquivo>`.

### 3.1 `bin\Module.dll` — 30 imports (tabela mínima de stub; a resolução real é da Themida)

Notáveis: `WS2_32.dll!WSAResetEvent`, `bcryptprimitives.dll!ProcessPrng`, `ntdll.dll!RtlLookupFunctionEntry`,
`KERNEL32.dll!LeaveCriticalSection`, `USER32.dll!MessageBoxW`, `GDI32.dll!GetDeviceCaps`,
`ADVAPI32.dll!GetCurrentHwProfileA`, `SHELL32.dll!SHGetFolderPathA`, `bcrypt.dll!BCryptGenRandom`,
`IMM32.dll!ImmSetCandidateWindow`, `CRYPT32.dll!CertFreeCertificateChain`, runtime `MSVCP140.dll` /
`VCRUNTIME140*.dll`, e o bloco `api-ms-win-crt-*`.
- **Fato:** há **imports de UI** (`MessageBoxW`, `GetDeviceCaps`, `ImmSetCandidateWindow`) → o módulo
  carrega código de interface (overlay/console próprio) **in-process**, dentro do cliente.
- **Fato:** `WS2_32` e `BCryptGenRandom` presentes → transporte de rede e RNG próprios no módulo.

### 3.2 `bin\Loader.exe` — tabela de imports de rede/TLS

Notáveis: `kernel32.dll!GetModuleHandleA`, `WS2_32.dll!ntohs`, `ntdll.dll!RtlUnwindEx`,
`USER32.dll!FindWindowExA`, `ADVAPI32.dll!GetUserNameW`, `SHELL32.dll!SHGetFolderPathW`,
`bcrypt.dll!BCryptGenRandom`, `WTSAPI32.dll!WTSQuerySessionInformationW`, `WLDAP32.dll!Ordinal_117`,
`IPHLPAPI.DLL!if_nametoindex`, `Normaliz.dll!IdnToAscii`, `CRYPT32.dll!CertOpenSystemStoreA`.
- **Fato:** o injetor traz pilha de **rede + TLS/cripto** (`WS2_32`, `WLDAP32`, `Normaliz`, `CRYPT32`,
  `WTSAPI32`) — é um injetor com canal de rede próprio, não só `WriteProcessMemory`.
- **Não observado** por import: `LoadLibrary`, `CreateRemoteThread`, `ManualMap` como símbolos
  importados (resolução dinâmica/hashada pela Themida). WAVE-SURFACE já registra que só
  `NtReadVirtualMemory`/`NtWriteVirtualMemory` aparecem como texto `[LOADER:0x3458c0]`.

### 3.3 `dotnet-wave-ui.dll`

Sem imports nativos (`import=[0,0]`); dependências são assemblies .NET (ver `deps.json`).

---

## 4. Metadados .NET (`dotnet-wave-ui.dll`)

Comando: `ilspycmd -l c dotnet-wave-ui.dll > types_fresh.txt` → **760 tipos** (0 erro).

Tipos que importam ao runtime/execução (todos **medidos** na listagem):

```
Services.Exploit                 Services.Exploit.PreparedFile / PreparedFiles / PendingDownload
Services.Darklua                 Services.DarkluaConfig / DarkluaOptions / DarkluaProject
Services.RobloxVersionQuery      Services.RobloxVersionQuery.VersionReply
Services.UpdateStatusQuery       Services.UpdateStatusQuery.StatusReply
Implementations.InjectionPreparation (+ CallbackProgress)
Networking.WebSocketServerBase
Services.WaveMcp
```

### 4.1 `Services.Exploit.Execute(int PID, string Content)` — CANAL REAL DE ENTREGA DE CÓDIGO

Comando: `ilspycmd -t dotnet_wave_ui.Services.Exploit dotnet-wave-ui.dll`. O corpo mostra:

```
Mutex Mutex = new Mutex(initiallyOwned:false, $"Local\\WaveM_{PID}");
MemoryMappedViewAccessor Accessor = MappedFile.CreateViewAccessor();
...
await Task.Run(() => {
    Mutex.WaitOne();
    while (Accessor.ReadInt32(0L) != 0) { Mutex.ReleaseMutex(); Thread.Sleep(1); Mutex.WaitOne(); }
    Accessor.Write(8L, Bytes.Length);           // int32 length
    Accessor.WriteArray(16L, Bytes, 0, Bytes.Length); // payload UTF-8
    Accessor.Write(0L, 1);                      // flag = pronto
    Mutex.ReleaseMutex();
});
byte[] Bytes = Encoding.UTF8.GetBytes(Content);
```
- **Fato (novo, medido):** o código-fonte do editor é entregue ao módulo por **Memory-Mapped File** +
  **Mutex nomeado `Local\WaveM_{PID}`** (PID do cliente). Protocolo: `[0]=flag int32`, `[8]=len int32`,
  `[16..]=bytes UTF-8`. **Isto NÃO é WebSocket** — corrige/refina a hipótese da §2.2 do WAVE-SURFACE.
- Confirmação em strings da UI: `<MappedFile>5__2` `[UI:0x13d5a7]`, `MemoryMappedFile` `[UI:0x14be0f]`,
  `MemoryMappedViewAccessor` `[UI:0x156ab4]`, `CreateViewAccessor` `[UI:0x156acd]`,
  `System.IO.MemoryMappedFiles` `[UI:0x157896]` (grep em `ui.txt`).
- `PendingDownload` chama `WaveUIAuth.Download(Type, …)` → o payload é **baixado** pelo assembly de auth.
- Timeouts/estado: `EnsureLoadedCacheDuration = 30s`, `DownloadRequestTimeout = 120s`,
  geração de preparação/sessão (`PreparationGeneration`, `SessionGeneration`).

### 4.2 `Services.Darklua` — compilador embutido

Comando: `ilspycmd -t dotnet_wave_ui.Services.Darklua dotnet-wave-ui.dll`.
- `ExecutablePath = Path.Combine(AppContext.BaseDirectory, "bin","tools","darklua","darklua.exe")`.
- Guarda: fonte > `16777216` bytes → `"Darklua accepts up to 16 MB per editor tab."`.
- Dir temporário `wave-darklua-`; arquivos `input.luau` / `output.luau` / `config.json`; timeout **30s**.
- Config montada (fato): `generator = Dense ? "dense" : "retain_lines"`;
  regras conforme opções → `"remove_comments"`, `"remove_types"`, e
  `{ rule="rename_variables", globals=["$default","$roblox"], detect_globals=true }`.

### 4.3 `Networking.WebSocketServerBase` — canal editor↔UI (loopback)

Comando: `ilspycmd -t dotnet_wave_ui.Networking.WebSocketServerBase dotnet-wave-ui.dll`.
- `MinimumPort 49152` / `MaximumPort 65535`; `PortBindAttempts 16`; `PreferredPortBindAttempts 6`;
  `PreferredPortRetryDelayMilliseconds 200`; `MaximumClientMessageBytes 65536`.
- Arquivo de porta: `Path.Combine(User.LocalAppData, "Wave", "Port")`; transporte = `HttpListener`.
- **Inferência (não medida):** este WebSocket serve o editor/painel; a entrega de script ao cliente
  vai pelo MappedFile da §4.1 (dois canais distintos).

### 4.4 Strings de capacidade Lua/Luau na UI

Comando: `grep -aiE "luau|lua_" ui.txt` (extraído por `strx.js`).
```
[UI:0x142ff6]  IsLuauTab
[UI:0x14ead1]  OpenLoadstring
[UI:0x14eac1]  CloseLoadstring
[UI:0x190536]  lsp.d.luau is missing. Repair or rebuild Wave.
[UI:0x1b52e94] "Declare extra globals and types for the language server. Opens lsp.d.luau in a tab…"
[UI:0x1b864a]  "You are Wave AI, a Luau coding assistant built into Wave, a script executor for Roblox."
[UI:0x1849e0]  local f=loadstring(game:HttpGet('https://cdn.robloxscripts.gg/public/  (aba salva)
```

---

## 5. Strings de runtime Lua/Luau no `Module.dll` (capacidade exposta ao script)

Comando: `node strx.js bin\Module.dll module.txt 4` e depois
`grep -aicE "getgenv|hookfunction|identifyexecutor|Luau|lua_State|scheduler|getrenv|loadstring|getscriptbytecode" module.txt` → **0**.

- **Fato:** o `Module.dll` tem 185.349 strings mas **nenhuma** ocorrência dos símbolos de ambiente Lua
  (`getgenv`, `hookfunction`, `identifyexecutor`, `Luau`, `lua_State`, `scheduler`, …). A superfície
  executável **não é recuperável** do `Module.dll` por string (Themida).
- **Fato:** a superfície **declarada** pelo Wave está no `dotnet-wave-ui.dll` (blob UTF-16 em `0x173454`),
  detalhada na §6. O `Module.dll` é a *implementação* opaca dessa superfície.

---

## 6. Especificação de superfície (`lsp.d.luau`) — 221 identificadores

### 6.1 Onde está

| local | offset / caminho | bytes | conteúdo |
|---|---|---|---|
| `dotnet-wave-ui.dll` | file-offset **`0x173454`** (UTF-16LE) | 21.893 chars | blob completo (minificado) |
| `C:\hv\decode\out\wave-lsp.d.luau` | decodificado deste blob | 21.895 | 102 `declare function` + 184 `function` + 18 classes |
| `bin\language-server\shared\bin\lsp.d.luau` | na pasta do LSP | 12.251 | só o bloco `declare function` (102 + 18 classes = 120) |

Comando: `grep -an "declare function" ui.txt` → 1 linha, `[UI:0x173454:U]`.
Contagem (Python, `re` sobre o arquivo decodificado):
```
DECODED (embedded blob): bytes=21895  df(declare function)=102  fn(plain function)=184  classes=18  UNIQUE=221
ON-DISK lsp.d.luau:      bytes=12251  df=102  fn=0  classes=18  UNIQUE=120
```
- **Fato:** a instalação declara **221 identificadores** (203 funções + 18 classes). Bate com o
  `C:\hv\decode\out\wave-lsp.d.luau` (221). O arquivo em `bin\language-server` tem só o primeiro bloco
  (120) — é a cópia mínima usada pelo `luau-lsp.exe`; a cópia completa (221) é a que a UI distribui
  (“Updating Wave replaces this file”, `[UI:0x1b52e94]`).
- O LSP real é `bin\language-server\shared\bin\luau-lsp.exe` (3.569.152 B); tipos Roblox em
  `globalTypes.d.luau` (440.540 B, 11.591 linhas).

### 6.2 Grupos (contagem medida, `re` sobre o arquivo decodificado)

`debug`(17) · `crypt`(14) · `actor`(8) · `oth`(5) · `base64`(3) · `cache`(3) · `Drawing`(2) ·
`WebSocket`(2) · classes de Drawing (Line/Text/Image/Circle/Square/Quad/Triangle/Object) · `Socket` ·
`Request` · `bit` · `custom` · e ~130 funções globais de topo (filesystem, input, console, env,
instances, scripts, signals, http, thread, teleport, clipboard, misc).

Particularidades registradas por WAVE-SURFACE §3.4 que seguem válidas: aliases acumulados
(`queue_on_teleport` **e** `queueonteleport`; `setclipboard` **e** `setrbxclipboard` **e**
`write_clipboard`; `getthreadidentity`/`setthreadidentity` **e** `get_thread_identity`/
`set_thread_identity`; `Request`/`http.Request`/`httpget`/`httppost`), prefixo de hook alternativo
`oth.*`, e `actor.*`.

---

## 7. `bin\AutoExecute`, `bin\tools\darklua`, `bin\language-server`

- `bin\AutoExecute\` — **pasta vazia** (`ls -la` → só `.`/`..`, 0 arquivos). A política de autoexecução
  **não é observável por arquivo** nesta instalação. A UI expõe o nó `AutoExecuteTree` `[UI:0x1b4b4ec]`
  e o cabeçalho "Auto - Execute" `[UI:0x1b4b502]`.
- `bin\tools\darklua\darklua.exe` — 8.652.288 B; é o transformador/bundler invocado pela §4.2
  (`darklua process`). Config e bounds em §4.2.
- `bin\language-server\` — `node.exe` (92.5 MB — runtime Node embarcado), `server\index.js` (8.215.219 B),
  `client\index.html` + `codicon.ttf`, e `shared\bin\{luau-lsp.exe, globalTypes.d.luau, lsp.d.luau,
  en-us.json}`. `shared\configuration\default.json` = `{"monaco":{"theme":"default.json"}}`.

---

## 8. FATO vs INFERÊNCIA

### Fato (medido, com arquivo + offset + comando)
1. `Module.dll` e `Loader.exe` são **Themida** (seções `.themida`; Loader com `.boot`); carga útil em
   seção de entropia 7.80/7.96; `.text/.data` do Module com `raw=0`. `[pe.js]`
2. Ambos têm `clr=[0,0]` (**não .NET**); `dotnet-wave-ui.dll` tem `clr=[8192,72]` (**.NET**). `[pe.js]`
3. Entry point do `Module.dll` (`paddr 0x0107f49b`) cai dentro da faixa `.themida`. `[rizin ie]`
4. Nenhum dos dois tem `VS_VERSIONINFO`; só `RT_MANIFEST` (381 B, `asInvoker`). `[rizin iR]`
5. `Module.dll` importa `MessageBoxW`, `GetDeviceCaps`, `ImmSetCandidateWindow`, `WS2_32`,
   `BCryptGenRandom` (30 imports). `Loader.exe` importa pilha de rede/TLS
   (`WS2_32/WLDAP32/Normaliz/CRYPT32/WTSAPI32/IPHLPAPI`). `[rizin ii]`
6. `Services.Exploit.Execute` entrega código por **MemoryMappedFile + Mutex `Local\WaveM_{PID}`**
   (`[0]=flag,[8]=len,[16]=UTF-8`); payload baixado por `WaveUIAuth.Download`. `[ilspycmd -t]`
7. `Services.Darklua` → `bin\tools\darklua\darklua.exe`; config `dense`/`retain_lines` +
   `remove_comments`/`remove_types`/`rename_variables(globals=$default,$roblox,detect_globals)`; cap 16 MB;
   timeout 30s. `[ilspycmd -t]`
8. `WebSocketServerBase` usa portas 49152–65535, arquivo `LocalAppData\Wave\Port`, `HttpListener`,
   msg máx 65536 B. `[ilspycmd -t]`
9. `Module.dll` tem **0** strings de ambiente Lua (185.349 strings extraídas). `[strx.js + grep -c]`
10. A UI embute o blob `lsp.d.luau` completo em `0x173454` (21.893 chars); decodificado = **221
    identificadores**. `[grep + Python]`
11. `bin\AutoExecute\` está **vazia**. `[ls]`
12. `ilspycmd -l c` lista **760 tipos**. `[ilspycmd]`

### Inferência (declarada como tal, não observada)
- **i1.** O `Module.dll` contém a **VM Luau in-process** e implementa os 221 símbolos: o papel do arquivo,
  o host Themida e o texto do próprio Wave (“executor privileges in a client context”) sustentam isto, mas
  **não foi provado por string nem executado** o Wave.
- **i2.** O `.boot`/`.themida` do `Loader.exe` é o injetor Themida; os métodos de injeção
  (`CreateRemoteThread`/`ManualMap`/`NtReadVirtualMemory`) **não aparecem como imports** (resolução
  dinâmica) — atribuição por papel + strings `E1001..E1047`.
- **i3.** O WebSocket serve o editor/painel; a execução vai pelo MappedFile. Dois canais distintos.
- **i4.** `bin\language-server\shared\bin\lsp.d.luau` (120 ids) é um subconjunto; o 221 é a superfície
  completa distribuída.
- **i5.** O packer removeu o recurso de versão e as seções de código em claro — daí o `checksum=0x0` do
  Module e a ausência de VS_VERSIONINFO.

---

## 9. O que o Wave expõe que o nosso HV-2 não tem

Fonte do HV-2: `C:\hv\mo-rbx-host.exe --status` →
`HV-2 2.5.0 — 18 módulos, 120 funções`. Abaixo o confronto por categoria (Wave = 203 funções + 18 classes
declaradas em §6; HV-2 = módulos/funções do `--status`), mantendo a viabilidade já classificada em
WAVE-SURFACE §4.1 — **(i)** = implementável fora de processo, **(ii)** = só in-process (exige injeção).

| categoria Wave | HV-2 (`--status`) | gap principal | viav. |
|---|---|---|---|
| **closure / hooks** (17) | `closure absent 4` (hookfunction/newcclosure declarados absent) | `hookmetamethod, newlclosure, clonefunction, restorefunction, getfunctionhash, isfunctionhooked, isunhookable, makeunhookable, islineinfo, sethiddenstack, oth.*` | (ii) |
| **metatable / namecall** (10) | `metatable absent 3` | `setrawmetatable, isreadonly, iswriteable, setwriteable, makewriteable, makereadonly, setnamecallmethod` | (ii) |
| **environment / executor** (38) | `environment partial 9`; `misc partial 11` | `gettenv, getgc, filtergc, cloneref, compareinstances, isluau, gethwid, getcustomasset, getsynasset, setrbxclipboard, write_clipboard, clearteleportqueue, getteleportqueue, getfpscap, setfflag, getfflag, executescript, require, isrbxactive, iswindowactive, protect_gui, unprotect_gui, getspecialinfo, isexecutorclosure` | (i)/(ii) |
| **instances / world** (11) | `instances partial 11` | `getinstances, getnilinstances, getproperties, gethiddenproperty, sethiddenproperty, isscriptable, setscriptable, isnetworkowner, getsimulationradius, setsimulationradius, gethui` | (i)/(ii) |
| **scripts / reflection** (14) | `scripts partial 2` (`decompile` ausente) | `getrunningscripts, getloadedmodules, ismoduleloaded, iscorescript, setcorescript, getscriptfromthread, getscriptclosure, getscripthash, dumpstring, decompile, getsenv, getcallingscript` | (i)/(ii) |
| **signals / connections** (9) | `connections absent 3` | `defersignal, firetouchinterest, fireproximityprompt, replicatesignal, cansignalreplicate, getcallbackvalue` (+ getconnections/firesignal absent) | (ii) |
| **debug** (16) | `debug partial 3` | `getconstants/getconstant/setconstant, getproto(s), getstack/setstack, getupvalue(s)/setupvalue, getreg/getregistry, getmetatable/setmetatable, validlevel` | (ii) |
| **filesystem** (14) | `filesystem full 11` | `dofile, writefileasync, appendfileasync, loadfileasync` | (i) |
| **console** (13) | `console full 13` | `rconsolehide, rconsoledebug, printconsole(msg,r,g,b)` | (i) |
| **input** (12) | `input full 13` | `mouse2press, mouse2release, keyrelease, keyclick` | (i) |
| **http / websocket** (5 + 1) | `http full 4`; `websocket absent 1` | `WebSocket.connect, Request/http.Request/httpget/httppost` | (i) |
| **crypt** (19) | `crypt full 8` (só base64/sha256/md5) | `encrypt/decrypt, hmac, derive, generatekey, generatebytes, random, base64.*, lz4*` (o HV-2 recomputaria base64 mas **não** expõe hmac/AES/LZ4) | (i) |
| **Drawing** (6 + 10 classes) | `drawing partial 4` (Text/Square/Line) | `Drawing.new, Image/Circle/Quad/Triangle, cleardrawcache, getrenderproperty, isrenderproperty, isrenderobj, setrenderproperty, Drawing.Fonts` | (i) |
| **thread / actor** (15) | *inexistente* | `getthreadidentity/set, get_thread_identity/set, getthreadcontext/set, actor.*, checkparallel` | (ii) |
| **cache / misc** (4) | *inexistente* | `cache.replace/iscached/invalidate, saveinstance` | (i)/(ii) |
| **bit** (16) | `bit full 12` | **já coberto** — o HV-2 tem biblioteca `bit` estilo LuaJIT | — |
| **task** | `task full 5` | **coberto** | — |

**Leitura (fato + viabilidade):** dos 203 nomes do Wave, a maior parte **não existe** no HV-2. Pelo
recorte de WAVE-SURFACE §4.1 (verificado nome a nome), **151 estão ausentes**, dos quais
**72 são (i)** (implementáveis fora de processo: crypt completo, Drawing restante, WebSocket,
`saveinstance`, `decompile` offline, `getfflag/getfpscap/setfflag`, `gethwid`, `dofile`/async, etc.) e
**78 são (ii)** (exigem VM/heap in-process: hooks, metatable, debug, thread/actor, connections,
`getgc/filtergc/getenv`). Os **1-categoria (iii)** = `isluau`.

**Observações de compatibilidade de custo baixo** (nomes já parcialmente cobertos, faltando só alias):
`queueonteleport` (= `queue_on_teleport`), `get_thread_identity`/`set_thread_identity`,
`httpget`/`httppost`/`http.Request`, `keyrelease`/`keyclick`, `dofile`, `printfconsole`→`printconsole`,
`base64encode`/`base64decode` no topo do `_G`. Conferir no manifesto HV-2 antes de duplicar.

---

## Anexo — comandos para reproduzir

```bash
# 1. layout PE / entropia / CLR
node "%SCRATCH%/pe.js" "C:/Users/Administrator/AppData/Local/Wave/bin/Module.dll" \
                       "C:/Users/Administrator/AppData/Local/Wave/bin/Loader.exe" \
                       "C:/Users/Administrator/AppData/Local/Wave/dotnet-wave-ui.dll"
# 2. imports / recursos / entrypoint
RZ="C:/hv/tools/rizin/rizin-win-installer-vs2019_static-64/bin/rizin.exe"
"$RZ" -q -c "ii" "…/bin/Module.dll" ;  "$RZ" -q -c "iR" "…/bin/Loader.exe"; "$RZ" -q -c "ie" "…/bin/Module.dll"
# 3. metadados .NET
export PATH="$PATH:/c/Users/Administrator/.dotnet/tools"
ilspycmd -l c "…/dotnet-wave-ui.dll" > types_fresh.txt
ilspycmd -t dotnet_wave_ui.Services.Exploit "…/dotnet-wave-ui.dll"
ilspycmd -t dotnet_wave_ui.Services.Darklua "…/dotnet-wave-ui.dll"
ilspycmd -t dotnet_wave_ui.Networking.WebSocketServerBase "…/dotnet-wave-ui.dll"
# 4. strings de runtime no Module (Themida)
node "%SCRATCH%/strx.js" "…/bin/Module.dll" module.txt 4
grep -aicE "getgenv|hookfunction|identifyexecutor|Luau|lua_State|scheduler" module.txt   # = 0
# 5. blob de superfície
grep -an "declare function" "%SCRATCH%/ui.txt"          # -> 1 linha, [UI:0x173454:U]
#    decodificado -> C:\hv\decode\out\wave-lsp.d.luau (221 ids)
# 6. manifesto HV-2
"C:/hv/mo-rbx-host.exe" --status
```

## Ressalvas

- Wave **não executado**; toda conclusão é estática. Onde não houve prova (VM Luau no Module.dll, método
  de injeção), está marcado como **inferência** (§8).
- Nenhum código proprietário foi copiado; offsets servem só de prova de existência.
- Artefatos intermediários em `%LOCALAPPDATA%\hermes\cache\scratch\` (`pe.js`, `strx.js`, `ui.txt`,
  `module.txt`) e `C:\hv\wave-analise\types_fresh.txt`, `C:\hv\decode\out\wave-lsp.d.luau`.


---
_Snapshot de analise de 2026-11-14 (HV-2 2.6.0). Offline/estatico; sem driver/BYOVD; Wave e Roblox nao executados._
