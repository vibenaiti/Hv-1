# WAVE-SURFACE — superfície de script do Wave (extraída da instalação local)

Documento único de especificação de compatibilidade para o HV-2. **Tudo aqui foi medido** na
instalação `C:\Users\Administrator\AppData\Local\Wave` (888 MB, não executada, não injetada).
Cada afirmação traz arquivo + offset/linha + comando usado. Onde algo não foi encontrado, está
escrito literalmente.

## 0. Método e ferramentas (reprodutível)

- `strings` **não existe** neste host: `which strings` → *no strings in (...)*. Foi usado um extrator
  próprio em Node (ASCII ≥5 chars e UTF-16LE ≥5 chars, com offset hexadecimal), em
  `%TMPDIR%\strx.js`; saída em `ui.txt`/`loader.txt`/`module.txt`/`boot.txt`/`auth.txt`/`ech.txt`.
  Comando: `node strx.js <arquivo> <saida> 5`.
- Metadados .NET: nomes de tipos/membros aparecem como ASCII no heap `#Strings` do PE (não é preciso
  decompilar). `dotnet-wave-ui.deps.json` lido com `node -e "require(...)"`.
- Layout PE (seções, entropia, diretórios) lido com `pe.js` (parser próprio de cabeçalho PE).
- `grep -a`, `awk -F'\t'` com comparação lexicográfica de offset para janelas de contexto.
- **Não houve descompilação**: `dotnet-wave-ui.dll` (68 MB) não tem IL legível sem decompilador, e
  `bin\Module.dll` / `bin\Loader.exe` estão empacotados com **Themida** (ver §2).

### Códigos de evidência usados nos itens

| código | comando |
|---|---|
| `[UI:<off>]` | string no `dotnet-wave-ui.dll` (offset de arquivo em hex; `A`=ASCII, `U`=UTF-16LE) |
| `[UI:<off>:A]/[UI:<off>:U]` | idem, informando a codificação no heap |
| `[LOADER:<off>]` | string no `bin\Loader.exe` |
| `[DEPS]` | `dotnet-wave-ui.deps.json` |
| `[PE:<arquivo>]` | seção/diretório do cabeçalho PE via `pe.js` |
| `[DSK:<caminho>]` | arquivo em disco na pasta do Wave |

---

## 1. Inventário de arquivos relevantes

### 1.1 Raiz `C:\Users\Administrator\AppData\Local\Wave`

| arquivo | bytes | sha256 (64 hex) | papel |
|---|---:|---|---|
| `dotnet-wave-ui.dll` | 68.543.488 | `ca6d4b05a6ada62f97658728dc620312448f7da6cafd83f5f37584b0dcab34a0` | UI .NET 9 (WPF), todo o gerenciamento/injeção |
| `dotnet-wave-ui.exe` | 362.496 | `521050a036b7948eff80ba1b176ec543acc8f1c427e2b18b36a0aa98429c33c3` | apphost (aponta para o .dll) |
| `dotnet-wave-bootstrapper.exe` | 8.550.163 | `837d1b77abef74e3fc4f1c717a9077daf06f91255be613c9dced03b6a0cbc602` | lançador nativo (`[PE]` sem diretório CLR) |
| `dotnet-wave-ui.deps.json` | 28.446 | `81cd735ad027d7f923ea35dd2127c2105503206b1c6d4aeefb99d89fe2fd1d5a` | dependências |
| `WaveUIAuthNET.dll` | 708.608 | `86f2a1a36969a0bb1f3488e8e13523f51264d70e6f33445e6ec6ab7b609e0a2c` | auth/licença (.NET, `[PE]` CLR) |
| `ECHNet.Tls.dll` | 502.784 | `0383743b391dc5c4627a2d41b6cffbcae8d63f8f2b8ef6cf8b5c85aefd7e4820` | TLS/ECH do transporte de auth (strings próprias: `OfferTls`, `EnabledTlsVersions`) |
| `Newtonsoft.Json.dll` | 723.368 | `a28c251dfe36d881e9e2462e171441b8b0ec156fe3f452602c9149b1b9efe05b` | JSON |
| `System.Management.dll` | 74.024 | `c1cec19fd17153374732f60026d54c28d072f90a4536719ef66db6cbbb02e7f9` | WMI (descoberta de processo) |
| `System.CodeDom.dll` | 184.616 | `f892f461d9358b91e764a037af6a389d69f7f17203a61951e94b108c443cd609` | dependência declarada em `[DEPS]` (geração/compilação interna da UI) |
| `CefSharp.Wpf.dll` | 272.896 | `1a55ef84a1c4b040e00118f1811a59e2e2b2bdbe518cb5fed4105196aedebc4a` | Chromium embutido (editor Monaco + login) |
| `AnimatedImage.dll` | 75.264 | `1f7f4a9c3e592c80db24603dc4835e8584b53a11c9d907fdfb91d298f07c9842` | GIF de fundo |
| `Port` | 5 | `443f019fddd631946b8b33683d57492ef31da7d41e1fd2e1477c5c604344ac6e` | conteúdo: `64920` (`[DSK]`) |

Seções PE: `dotnet-wave-ui.dll` → `.text` vsize 0x412b420 (68.334.624 B, H=7,92) + `.rsrc` 207.752 B;
`dirs clr=[8192,72]` → é assembly .NET.
`dotnet-wave-bootstrapper.exe` → `.rsrc` 208.216 B, `clr=[0,0]` → **nativo**, não .NET.

### 1.2 `bin\`

| arquivo | bytes | sha256 | papel |
|---|---:|---|---|
| `bin\Loader.exe` | 65.139.728 | `174cd04999a44d2be2ea17933ca55299ae5f2f215061447e6aeeff1fe6b369eb` | injetor nativo; Themida + `.boot` |
| `bin\Module.dll` | 22.100.992 | `326c80cb4743f413ff923b9f33529709a2435d2327c96db748be803071591b88` | módulo nativo (payload); **Themida** |
| `bin\language-server\server\index.js` | 8.215.219 | `7a4f40a29573a70663e3f337975ea4ecfde4c915b539e7bb93adbcbe071edd04` | language server (Luau) em Node |
| `bin\language-server\shared\bin\globalTypes.d.luau` | 440.540 | `3b6f5251daa89d25fce58cf52f24c00a9cbb9712d3ebcf200fe5ed9e1ff80360` | dump de tipos Roblox (11.591 linhas, `--#METADATA#`) |
| `bin\tools\darklua\darklua.exe` | 8.652.288 | `0c8df78d9d99e21f0a095e975bb7449e49155398d3f7cae46a9b0527fa491bd2` | bundler/transformador Luau |
| `bin\tools\git\2.55.0.5\` | — | — | Git portátil 2.55.0.5 |
| `bin\saved_tabs.json` | 308 | — | abas salvas: 2 abas, ambas `loadstring(game:HttpGet(...))()` |

`MODULE.DLL` — `[PE:bin\Module.dll]`: 9 seções, `.text/.rdata/.data/.pdata` com **tamanho raw 0** e
três seções `.themida` (a maior: `vsize=0x1512dc0`, H=7,80). Consequência medida: `strings`/extrator
sobre o arquivo devolve 185.349 strings, quase todas ruído, e **zero** ocorrências de `getgenv`,
`hookfunction`, `identifyexecutor`, `Luau`, `lua_State`, `Roblox`, `scheduler`, `script`
(`grep -ac` = 0 em todas). **Não é possível enumerar a env a partir do Module.dll com os métodos usados.**

`LOADER.EXE` — `[PE:bin\Loader.exe]`: 14 seções incl. `.boot` (`vsize=0x225a000`, 36 MB, H=7,96) e
`.themida` (`vsize=0x32c8000`). Strings legíveis: `[LOADER:0x345950]` = *"Injection Error"* +
*"An exception occurred during injection. Contact support."*; `[LOADER:0x3458e8..0x345a84]` =
códigos `E1001`…`E1047`; `[LOADER:0x34582c]` = `E1007` + `" - Contact support"`/`"Error "`;
`[LOADER:0x3458c0]` = `NtReadVirtualMemory`; `[LOADER:0x345950]`-vizinhança inclui
`NtWriteVirtualMemory`; `[LOADER:0x3458d8]` = `0.746.0.7461267` (versão interna).
Não existem strings `getgenv|hookfunction|AutoExecute|Module.dll|LoadLibrary|ROBLOX_singletonEvent`
no Loader (`grep -aic` = 0 em todos) — ele é o injetor, não a env.

### 1.3 Pastas de dados do usuário (convenções)

`[DSK]` `ls -la` em 2026-11-13:

| pasta | conteúdo |
|---|---|
| `AutoExecute\` | **vazia** |
| `scripts\` | **vazia** |
| `Tabs\` | **vazia** |
| `Themes\` | **vazia** |
| `favourites\` | **vazia** |
| `Projects\123\` | `wave.project.json` (212 B), `src\*.luau` (9 arquivos), `.wave\build\main.luau` (57.215 B) |
| `workspace\` | 11 MB: `Anka\` (autoload/gameautoload/settings), `Kali Hub`, `Neptune Hub`, `Rayfield`, `Scriptblox`, `Obsidian`, `SH-*.json`, etc. |
| `cef\`, `runtimes\`, `themes` | runtime do CefSharp / .NET (199 MB / 314 MB) |

Nomes dessas pastas aparecem na UI como nós de configuração:
`[UI:0x165198:U]`=`AutoExecute`, `[UI:0x1651b0:U]`=`favourites`, `[UI:0x1651c6:U]`=`scripts`,
`[UI:0x1651e0:U]`=`workspace`; árvores XAML `AutoExecuteTree` `[UI:0x1b4b4ec]`, `ScriptsTree`
`[UI:0x1b4ae7e]` ("Scripts"), `WorkspaceTree` `[UI:0x1b4a579]`, `ProjectTree` `[UI:0x1b4a53f]`
("Project"); cabeçalho de seção **"Auto - Execute"** `[UI:0x1b4b502]`.
Os `.wave\build\main.luau` e `saved_tabs.json` mostram que só o conteúdo dos projetos é gerado; as
pastas `AutoExecute|scripts` estão vazias nesta instalação → **a política de autoexecução não é
observável por arquivo** (nem por string dedicada: `grep -aic "auto-execute|Auto Execute|on inject"` = 0).

---

## 2. Como o Wave executa script (com evidência)

### 2.1 Componentes e papéis

| componente | evidência |
|---|---|
| UI .NET 9 (`dotnet-wave-ui.dll`) orquestra: baixa o módulo, prepara arquivos, injeta, envia código | classe `dotnet_wave_ui.Services.Exploit` com máquinas de estado `Execute d__18`, `EnsureLoadedCore d__20`, `CapturePreparedFilesAsync d__21`, `EnsureInjectionFilesAsync d__22`, `ComputeFileHashAsync d__28`, `DownloadWithDeadline d__31`, `Inject d__32`, `DownloadFileAsync d__33` `[UI:0x1c5fd8..0x1c618a]`; `EnsureLoadedAsync` `[UI:0x1c9d48]` |
| injetor nativo | `[PE]` `bin\Loader.exe` (Themida) + strings de injeção/erros `E1001..E1047` `[LOADER:0x345950]` |
| módulo alvo | `bin\Module.dll` (Themida, sem strings) |
| preparação de injeção | `dotnet_wave_ui.Implementations.InjectionPreparation+<RunAsync>d__0` `[UI:0x1c7b27]`, `+<<RunAsync>g__Check|1>d` `[UI:0x1ca0c9]` |
| descoberta do processo | `dotnet_wave_ui.Implementations.WmiProcessWatcher`; `MainWindow+<<Start_WMIWatcherCore>g__InjectProcess|6>d` `[UI:0x1c9aa0]` |
| editor/painel | `Controls.Editor.Monaco+<ExecuteScriptAsync>d__43` `[UI:0x1c94b2]`, `MainWindow+<ExecuteScriptAsync>d__601` `[UI:0x1c51c0]`, botões XAML `ExecuteButton`/`ExecuteMenuButton`/`ExecuteActionLabel` `[UI:0x1b4d401..]` |
| compilação/transformação | `Services.Darklua*`, `bin\tools\darklua\darklua.exe`; UI: `Build`, `Build & Execute`, `Transform current tab` `[UI:0x164a5a..0x1647d6:U]` |

### 2.2 Cadeia medida (UI → VM)

1. A UI resolve a **versão do Roblox** e cobra o módulo correspondente do serviço de update:
   `[UI:0x1658a6:U]` *"Wave's update service returned an invalid disable flag…"*, `[UI:0x165938:U]`
   `Hashes`, `[UI:0x1659e0:U]` *"Wave hasn't been updated for the latest Roblox version yet. Please
   wait for an update."*, `[UI:0x165a8e:U]` `Module`, `[UI:0x165a9c:U]` *"Wave's update service
   returned a missing or duplicate … field"*; tipos `Services.RobloxVersionQuery`,
   `Services.UpdateStatusQuery`, `Services.Roblox` `[UI grep dotnet_wave_ui.Services.*]`.
   → **o payload é version-locked e verificado por hash** (`ComputeFileHashAsync d__28`).
2. `EnsureInjectionFilesAsync`/`CapturePreparedFilesAsync` copiam/escrevem `bin\Module.dll` e
   `bin\Loader.exe` (`Module.dll` tem mtime 16:14, diferente dos demais arquivos em 15:48 → indício
   de arquivo baixado por versão).
3. `WmiProcessWatcher` observa processos; com o toggle **Auto Inject** ligado o passo é automático:
   `AutoInjectSettings` `[UI:0x1b517ad]`, textos *"Auto Inject"* e *"Automatically injects the
   selected client as soon as a supported Roblox process is detected."* `[UI:0x1b517e7..0x1b517f8]`,
   `MainWindow+…g__InjectProcess|6` `[UI:0x1c9aa0]`.
4. `Inject` (Loader.exe) injeta `Module.dll` no cliente; existe **handshake** e timeout:
   `InjectionHandshakeTimeout` `[UI:0x15ce7d]`, `InjectionAttemptNumber` `[UI:0x155299]`,
   `InjectionState` `[UI:0x14d3fe]`, `InjectionStatus` `[UI:0x15a722]`, `IsInjecting` `[UI:0x14ec44]`.
5. Código do editor vai para o cliente por **WebSocket em loopback**:
   `dotnet_wave_ui.Networking.WebSocketServerBase+<BindListenerAsync>d__29 /
   <HandleClientAsync>d__33 / <StartAsync>d__34` `[UI:0x1c7768..0x1c7800]`;
   porta persistida em `Port` (`[DSK]` = `64920`) com ajuda de
   `ReadPreferredPort`/`IsValidPort`/`BindPort`/`MinimumPort`/`MaximumPort`/`TryGetPort`/
   `IsDefaultPort`/`PersistPort`/`GetPortFilePath`/`PreferredPortBindAttempts`/`PortAttempts`/
   `LastPortConflict` `[UI:0x15c8ab..0x15c907, 0x14f3ff, 0x13d831, 0x13fcf6]`;
   recepção/envio: `ConnectAsync`, `SendAsync`, `SendRequestAsync`, `SendDirectAsync`,
   `ReceiveAsync` `[UI:0x14413d..0x1437c1]`.
6. Dentro do cliente, o `Module.dll` (Luau embutido, in-process) avalia o bytecode/fonte e devolve
   resultado pela mesma conexão. `Services.Exploit+<Execute>d__18` `[UI:0x1c5fd8]`.
   **Não foi possível provar por string que o Module.dll contém a VM Luau** (Themida); a inferência
   vem do papel do arquivo e dos documentos de referência do próprio Wave (abaixo).

O próprio Wave descreve o ambiente, no system prompt do Wave AI `[UI:0x1b864a:U]`:
*"You are Wave AI, a Luau coding assistant built into Wave, a script executor for Roblox."*,
`[UI:0x1b8700:U]` *"Scripts are written for later execution in an already running Roblox client with
executor privileges in a client context, close to a LocalScript."*, e `[UI:0x1b8b44:U]`
*"You may fire and listen to remotes, drive the local player, parent ScreenGuis under gethui() or
PlayerGui, and use the executor globals in the reference."*

### 2.3 Multi-instance (mecanismo, com atribuição)

- `[UI:0x170a4e:U]` = `ROBLOX_singletonEvent` (e `[UI:0x1bc8be:U]` de novo, em blob binário/`#Blob`).
- `[UI:0x1b7d32]` (na verdade UTF-16 dentro de blob) = `Global\WaveMutex`.
- Nomes na UI: `MultiInstanceService`, `ToggleMultiInstance`, `SetMultiInstance`,
  `RefreshMultiInstance`, `MultiInstanceEnabled`, `MultiInstanceNotice/Hint/Error`,
  `KillAllInstancesButton` + texto *"Terminate every running Roblox instance"*
  `[UI:0x14abaf..0x14acf0, 0x13cb4b, 0x1b5007d..0x1b50126]`.
- Atribuição de licença, `[UI:0x4089c68]`: `MultiBloxy` + `https://github.com/Zgoly/MultiBloxy` +
  `[UI:0x4089c9c]` *"Wave incorporates its named-mutex multi-instance technique, adapted for
  application lifecycle and error reporting."* (MIT, `[UI:0x4089d12]`).
- UI de clientes: `ClientItem`/`ProcessItem` com exemplos `RobloxPlayerBeta+6969`
  `[UI:0x1b4fd77]`, `RobloxPlayerBeta.exe` `[UI:0x1b4feed]`, `v2.734.916` `[UI:0x1b4ff17]`,
  `Maximus`, `Phantom Forces` `[UI:0x1b4fda3..0x1b4fdb5]`.

> Nota de método: os textos desta seção vêm de XAML compilado (BAML) dentro do `.rsrc`; alguns
> valores aparecem concatenados com fragmentos do pool de strings (ex. o sufixo `+6969`, ou `0,10,0,0q`
> que é um `Thickness`). O texto humano é confiável; os fragmentos são tratados como ruído.

### 2.4 Opções que mudam a execução (settings reais, extraídos do XAML embutido)

`[UI:0x1b51xxx..0x1b523be]` — pares `chave + handler + título + descrição`:

| chave | título | efeito declarado |
|---|---|---|
| `AutoInjectSettings` | Auto Inject | injeta ao detectar processo Roblox suportado |
| `PerformanceModeSettings` | Performance Mode | renderização por software p/ estabilidade |
| `FpsBoostSettings` | FPS Boost (~15%) | otimizações de render |
| `CPULimitSettings` | CPU Usage Limit | limita CPU do Roblox |
| `MemoryLimitSettings` | Memory Usage Limit | limita memória do Roblox |
| `PreReplicatedFirstSettings` | **Pre - ReplicatedFirst** | *"Executes the scripting engine before the game fully initializes, allowing earlier script execution."* `[UI:0x1b521f4]` |
| `RakNetSettings` | **RakNet Library** | *"Allows scripts to intercept and modify incoming and outgoing RakNet packets."* `[UI:0x1b52311]` |
| `EditorSettingsButton`/`MinimapSettings`/`InlayHintSettings`/… | Monaco | minimap, inlay hints, diagnósticos, cursor/smooth typing, word wrap, fonte/FPS do editor `[UI:0x1b52481..0x1b52xxx]` |
| `AiMcpSettings`/`AiMcpFullSettings` | MCP | *"Let an AI outside Wave read the project, edit files and build, over MCP."* / *"Loopback only, and the token is in mcp.json next to Wave."* `[UI:0x1b54446..0x1b5457d]` |

### 2.5 Wave MCP (API de controle externa, além da env de script)

`dotnet_wave_ui.Services.WaveMcp+<AcceptAsync>d__31 / <HandleAsync>d__32 / <ReadBoundedAsync>d__33 /
<DispatchAsync>d__35 / <CallAsync>d__37 / <WriteAsync>d__40` `[UI:0x1c723b..0x1c7358]`;
`McpToolHost`, `McpEnabled`, `McpFullAccess` `[UI:0x15cd0a, 0x1464b2, 0x159aeb]`. Token em `mcp.json`.

### 2.6 Não encontrado com os métodos usados

- Bootstrap/env **em texto claro** dentro de `Module.dll` (Themida) — nada de `getgenv`/`Luau`/`lua_*`.
- Uso de `CreateRemoteThread`/`LoadLibrary`/`ManualMap`/`SetWindowsHookEx` como string (nomes de
  APIs só aparecem em `.idata` do Loader; a resolução é dinâmica/hashada): só `NtReadVirtualMemory`
  e `NtWriteVirtualMemory` apareceram como texto `[LOADER:0x3458c0]`.
- Chamadas/semântica de autoexecução (`AutoExecute` só existe como nome de pasta e de árvore de UI).
- Identity/privilege default da thread (existe `getthreadidentity`/`setthreadidentity` declarados,
  §3, mas nenhuma string de nível 2/7/8).
- Nomes de módulo/`Capabilities` do Roblox (`grep -aic 'sUNC'` = 1 ocorrência acidental `[UI:0x15a2761]` = `sUNCe`, ruído).

---

## 3. Superfície de script do Wave (lista de funções/globais, com offset)

### 3.1 Fonte primária e como os offsets foram obtidos

O Wave embute, em `dotnet-wave-ui.dll`, um blob UTF-16 de **21.892 caracteres** começando no offset
de arquivo **`0x173454`**, que é um arquivo de tipos Luau (`declare class … end`, `declare function
…`, `function …`). Prova de que este blob é o `lsp.d.luau` distribuído pelo Wave:
`[UI:0x190536:U]` = *"lsp.d.luau is missing. Repair or rebuild Wave."* e `[UI:0x1b52e94]` =
*"Declare extra globals and types for the language server. Opens lsp.d.luau in a tab. Updating Wave
replaces this file."*. Há **exatamente um** blob desse tipo: `grep -ac "declare function" ui.txt` = 1
(`[UI:0x173454:U]`); nenhum blob UTF-16 > 600 chars além dele.

Contagem medida (`parse.js`):

```
total names=221  blob chars=21893   functions=203  classes=18
```

**Offsets da tabela abaixo** = `0x173454 + 2 × (índice do nome no blob)` (blob é UTF-16LE, logo
2 bytes por caractere). Ex.: `getgenv` → `0x173572`. A coluna "decl. em" diz se o nome aparece em
`declare function NOME(` (bloco 1, assinaturas) ou em `function NOME(` (bloco 2, redeclaração com
tipos, que traz nomes **não** presentes no bloco 1, ex. `getgc`, `filtergc`, `decompile`).

> **Ressalva honesta:** este blob é a *declaração* que o Wave publica para a própria env (usada pelo
> editor/LSP e pela ferramenta `lookup_wave_reference`). A **implementação** vive no `Module.dll`
> (Themida) e não é verificável por string. Portanto: nome presente aqui = "declarado pelo Wave";
> comportamento real não pôde ser observado (o Wave não foi executado).

### 3.2 Funções por categoria (203 funções)


#### Closure / hooks (17; ausentes no HV-2: 14)

| nome | decl. em | offset DLL | HV-2 |
|---|---|---|---|
| `hookfunction` | declare function | 0x174fd8 | declarado *absent* |
| `hookmetamethod` | declare function | 0x175066 | declarado *absent* |
| `newcclosure` | declare function | 0x175136 | declarado *absent* |
| `newlclosure` | function | 0x1792b2 | **não** |
| `clonefunction` | declare function | 0x175dee | **não** |
| `getfunctionhash` | function | 0x178ed8 | **não** |
| `restorefunction` | function | 0x1790b0 | **não** |
| `isfunctionhooked` | function | 0x179430 | **não** |
| `isunhookable` | function | 0x1794ae | **não** |
| `makeunhookable` | function | 0x179524 | **não** |
| `islineinfo` | function | 0x17935e | **não** |
| `sethiddenstack` | function | 0x17aa2a | **não** |
| `oth.hook` | function | 0x17dccc | **não** |
| `oth.unhook` | function | 0x17dd90 | **não** |
| `oth.getrootcallback` | function | 0x17de54 | **não** |
| `oth.ishookthread` | function | 0x17dec0 | **não** |
| `oth.getoriginalthread` | function | 0x17df0a | **não** |

#### Metatable / namecall (10; ausentes no HV-2: 7)

| nome | decl. em | offset DLL | HV-2 |
|---|---|---|---|
| `getrawmetatable` | declare function | 0x174746 | declarado *absent* |
| `setrawmetatable` | declare function | 0x1747d6 | **não** |
| `setreadonly` | declare function | 0x17488e | declarado *absent* |
| `isreadonly` | declare function | 0x174924 | **não** |
| `iswriteable` | function | 0x17c260 | **não** |
| `setwriteable` | function | 0x17c44c | **não** |
| `makewriteable` | function | 0x17c4e8 | **não** |
| `makereadonly` | function | 0x17c54c | **não** |
| `getnamecallmethod` | declare function | 0x175cbe | declarado *absent* |
| `setnamecallmethod` | declare function | 0x175d18 | **não** |

#### Environment / executor (38; ausentes no HV-2: 25)

| nome | decl. em | offset DLL | HV-2 |
|---|---|---|---|
| `getgenv` | declare function | 0x173572 | sim |
| `getrenv` | declare function | 0x1735c8 | sim |
| `gettenv` | function | 0x17d11e | **não** |
| `getreg` | declare function | 0x17361e | sim |
| `getgc` | declare function | 0x1737ac | **não** |
| `filtergc` | declare function | 0x1743b6 | **não** |
| `cloneref` | declare function | 0x17459c | **não** |
| `compareinstances` | declare function | 0x175f72 | **não** |
| `identifyexecutor` | declare function | 0x174e30 | sim |
| `isluau` | function | 0x17d8a6 | **não** |
| `gethwid` | function | 0x17d8dc | **não** |
| `getcustomasset` | declare function | 0x173c74 | **não** |
| `getsynasset` | declare function | 0x175d86 | **não** |
| `setclipboard` | declare function | 0x175be0 | sim |
| `getclipboard` | function | 0x17d6c0 | sim |
| `setrbxclipboard` | function | 0x17d61a | **não** |
| `write_clipboard` | declare function | 0x1789f4 | **não** |
| `queue_on_teleport` | declare function | 0x178a60 | sim |
| `queueonteleport` | function | 0x17d5c0 | **não** |
| `clearteleportqueue` | function | 0x17d52c | **não** |
| `getteleportqueue` | function | 0x17d570 | **não** |
| `setfpscap` | declare function | 0x174d1e | sim |
| `getfpscap` | function | 0x17d74a | **não** |
| `setfflag` | declare function | 0x175c46 | **não** |
| `getfflag` | function | 0x17d784 | **não** |
| `messagebox` | declare function | 0x17611e | sim |
| `executescript` | function | 0x17d4d6 | **não** |
| `checkcaller` | declare function | 0x1751a4 | sim |
| `iscclosure` | declare function | 0x1751f4 | sim |
| `islclosure` | declare function | 0x1752e6 | sim |
| `isexecutorclosure` | declare function | 0x175266 | **não** |
| `loadstring` | declare function | 0x178b9a | sim |
| `require` | function | 0x17d844 | **não** |
| `isrbxactive` | declare function | 0x17894e | **não** |
| `iswindowactive` | declare function | 0x17499c | **não** |
| `protect_gui` | declare function | 0x178ad2 | **não** |
| `unprotect_gui` | declare function | 0x178b34 | **não** |
| `getspecialinfo` | declare function | 0x175ef4 | **não** |

#### Instances / world (11; ausentes no HV-2: 11)

| nome | decl. em | offset DLL | HV-2 |
|---|---|---|---|
| `getinstances` | declare function | 0x173864 | **não** |
| `getnilinstances` | declare function | 0x1739d0 | **não** |
| `getproperties` | declare function | 0x174082 | **não** |
| `gethiddenproperty` | declare function | 0x174196 | **não** |
| `sethiddenproperty` | declare function | 0x17422e | **não** |
| `isscriptable` | declare function | 0x173cdc | **não** |
| `setscriptable` | declare function | 0x173d72 | **não** |
| `isnetworkowner` | declare function | 0x174010 | **não** |
| `getsimulationradius` | function | 0x17beb8 | **não** |
| `setsimulationradius` | declare function | 0x1742dc | **não** |
| `gethui` | declare function | 0x174104 | **não** |

#### Scripts / reflection (14; ausentes no HV-2: 12)

| nome | decl. em | offset DLL | HV-2 |
|---|---|---|---|
| `getscripts` | declare function | 0x173a40 | sim |
| `getrunningscripts` | declare function | 0x174142 | **não** |
| `getloadedmodules` | declare function | 0x173aca | **não** |
| `ismoduleloaded` | function | 0x17cd1e | **não** |
| `iscorescript` | function | 0x17cd84 | **não** |
| `setcorescript` | function | 0x17cde6 | **não** |
| `getscriptfromthread` | function | 0x17ce60 | **não** |
| `getscriptbytecode` | declare function | 0x175e66 | sim |
| `getscriptclosure` | declare function | 0x174610 | **não** |
| `getscripthash` | declare function | 0x1746b0 | **não** |
| `dumpstring` | declare function | 0x175350 | **não** |
| `decompile` | declare function | 0x1753b8 | **não** |
| `getsenv` | declare function | 0x174476 | **não** |
| `getcallingscript` | declare function | 0x174510 | **não** |

#### Signals / connections (9; ausentes no HV-2: 6)

| nome | decl. em | offset DLL | HV-2 |
|---|---|---|---|
| `getconnections` | declare function | 0x173b44 | declarado *absent* |
| `firesignal` | declare function | 0x173bee | declarado *absent* |
| `defersignal` | function | 0x17b93a | **não** |
| `fireclickdetector` | declare function | 0x173ea8 | declarado *absent* |
| `firetouchinterest` | function | 0x17b75a | **não** |
| `fireproximityprompt` | declare function | 0x173f68 | **não** |
| `replicatesignal` | function | 0x17bd2a | **não** |
| `cansignalreplicate` | function | 0x17bcae | **não** |
| `getcallbackvalue` | declare function | 0x173e20 | **não** |

#### Debug (16; ausentes no HV-2: 16)

| nome | decl. em | offset DLL | HV-2 |
|---|---|---|---|
| `debug.validlevel` | function | 0x17a002 | **não** |
| `debug.getconstant` | function | 0x17a0a0 | **não** |
| `debug.getconstants` | function | 0x17a156 | **não** |
| `debug.getinfo` | function | 0x17a1f8 | **não** |
| `debug.getproto` | function | 0x17a2a4 | **não** |
| `debug.getprotos` | function | 0x17a3d6 | **não** |
| `debug.getstack` | function | 0x17a494 | **não** |
| `debug.getupvalue` | function | 0x17a520 | **não** |
| `debug.getupvalues` | function | 0x17a5d4 | **não** |
| `debug.setconstant` | function | 0x17a674 | **não** |
| `debug.setstack` | function | 0x17a740 | **não** |
| `debug.setupvalue` | function | 0x17a7cc | **não** |
| `debug.getreg` | function | 0x17a896 | **não** |
| `debug.getregistry` | function | 0x17a8d8 | **não** |
| `debug.getmetatable` | function | 0x17a924 | **não** |
| `debug.setmetatable` | function | 0x17a998 | **não** |

#### Filesystem (14; ausentes no HV-2: 4)

| nome | decl. em | offset DLL | HV-2 |
|---|---|---|---|
| `readfile` | declare function | 0x1757bc | sim |
| `listfiles` | declare function | 0x17599c | sim |
| `writefile` | declare function | 0x17581c | sim |
| `makefolder` | declare function | 0x175ad4 | sim |
| `appendfile` | declare function | 0x175898 | sim |
| `isfile` | declare function | 0x175a14 | sim |
| `isfolder` | declare function | 0x175a72 | sim |
| `delfile` | declare function | 0x175b8a | sim |
| `delfolder` | declare function | 0x175b30 | sim |
| `loadfile` | declare function | 0x175916 | sim |
| `dofile` | function | 0x17b0f8 | **não** |
| `writefileasync` | function | 0x17b13c | **não** |
| `appendfileasync` | function | 0x17b1b2 | **não** |
| `loadfileasync` | function | 0x17b22a | **não** |

#### Console (13; ausentes no HV-2: 3)

| nome | decl. em | offset DLL | HV-2 |
|---|---|---|---|
| `rconsoleclear` | declare function | 0x175666 | sim |
| `rconsolecreate` | function | 0x179dfa | sim |
| `rconsoledestroy` | function | 0x179e36 | sim |
| `rconsoleinput` | declare function | 0x1756b0 | sim |
| `rconsolehide` | function | 0x179eae | **não** |
| `rconsoleprint` | declare function | 0x17546e | sim |
| `rconsoledebug` | function | 0x179f30 | **não** |
| `rconsolewarn` | declare function | 0x17553c | sim |
| `rconsolesettitle` | function | 0x179fc2 | sim |
| `printconsole` | declare function | 0x175702 | **não** |
| `rconsoleinfo` | declare function | 0x1754d6 | sim |
| `rconsoleerr` | declare function | 0x1755a2 | sim |
| `rconsolename` | declare function | 0x175606 | sim |

#### Input (12; ausentes no HV-2: 4)

| nome | decl. em | offset DLL | HV-2 |
|---|---|---|---|
| `mouse1click` | declare function | 0x174aa2 | sim |
| `mouse1press` | declare function | 0x174ae8 | sim |
| `mouse1release` | declare function | 0x174b2e | sim |
| `mouse2click` | declare function | 0x174b78 | sim |
| `mouse2press` | declare function | 0x174bbe | **não** |
| `mouse2release` | declare function | 0x174c04 | **não** |
| `mousemoveabs` | declare function | 0x174f68 | sim |
| `mousemoverel` | declare function | 0x174cae | sim |
| `mousescroll` | declare function | 0x174c4e | sim |
| `keypress` | declare function | 0x1749f2 | sim |
| `keyrelease` | declare function | 0x174a48 | **não** |
| `keyclick` | function | 0x17b608 | **não** |

#### HTTP / WebSocket (5; ausentes no HV-2: 5)

| nome | decl. em | offset DLL | HV-2 |
|---|---|---|---|
| `Request` | declare function | 0x17886e | **não** |
| `httppost` | function | 0x17c5ae | **não** |
| `httpget` | function | 0x17c662 | **não** |
| `http.Request` | function | 0x17c8e6 | **não** |
| `WebSocket.connect` | function | 0x17cae2 | **não** |

#### Crypt / compression (19; ausentes no HV-2: 19)

| nome | decl. em | offset DLL | HV-2 |
|---|---|---|---|
| `crypt.base64encode` | function | 0x179594 | **não** |
| `crypt.base64decode` | function | 0x1795f8 | **não** |
| `crypt.encrypt` | function | 0x17965c | **não** |
| `crypt.decrypt` | function | 0x17971c | **não** |
| `crypt.generatebytes` | function | 0x1797c6 | **não** |
| `crypt.generatekey` | function | 0x17982c | **não** |
| `crypt.hash` | function | 0x179876 | **não** |
| `crypt.hmac` | function | 0x1798f0 | **não** |
| `crypt.random` | function | 0x179984 | **não** |
| `crypt.lz4compress` | function | 0x1799e0 | **não** |
| `crypt.lz4decompress` | function | 0x179a42 | **não** |
| `crypt.base64.encode` | function | 0x179ac4 | **não** |
| `crypt.base64.decode` | function | 0x179b2a | **não** |
| `base64.encode` | function | 0x179b90 | **não** |
| `base64.decode` | function | 0x179bea | **não** |
| `base64encode` | function | 0x179c44 | **não** |
| `base64decode` | function | 0x179c9c | **não** |
| `lz4compress` | declare function | 0x174e82 | **não** |
| `lz4decompress` | declare function | 0x174ee6 | **não** |

#### Drawing (6; ausentes no HV-2: 6)

| nome | decl. em | offset DLL | HV-2 |
|---|---|---|---|
| `Drawing.new` | function | 0x17aada | **não** |
| `cleardrawcache` | declare function | 0x173672 | **não** |
| `getrenderproperty` | declare function | 0x1738ce | **não** |
| `isrenderproperty` | function | 0x17ac0c | **não** |
| `isrenderobj` | declare function | 0x173966 | **não** |
| `setrenderproperty` | declare function | 0x1736d6 | **não** |

#### Thread / actor (15; ausentes no HV-2: 15)

| nome | decl. em | offset DLL | HV-2 |
|---|---|---|---|
| `getthreadidentity` | declare function | 0x174d76 | **não** |
| `setthreadidentity` | declare function | 0x174dca | **não** |
| `get_thread_identity` | declare function | 0x178996 | **não** |
| `set_thread_identity` | declare function | 0x1788d8 | **não** |
| `getthreadcontext` | function | 0x17cb54 | **não** |
| `setthreadcontext` | function | 0x17cb9c | **não** |
| `actor.getactorfromthread` | function | 0x17d912 | **não** |
| `actor.getcurrentactor` | function | 0x17d98c | **não** |
| `actor.getactors` | function | 0x17d9e4 | **não** |
| `actor.getactorthreads` | function | 0x17da36 | **não** |
| `actor.runonactor` | function | 0x17da90 | **não** |
| `actor.runonthread` | function | 0x17db20 | **não** |
| `actor.createcommchannel` | function | 0x17dbb0 | **não** |
| `actor.getcommchannel` | function | 0x17dc1e | **não** |
| `checkparallel` | function | 0x17dc88 | **não** |

#### Cache / misc (4; ausentes no HV-2: 4)

| nome | decl. em | offset DLL | HV-2 |
|---|---|---|---|
| `cache.invalidate` | function | 0x178c2a | **não** |
| `cache.iscached` | function | 0x178c8a | **não** |
| `cache.replace` | function | 0x178cf0 | **não** |
| `saveinstance` | declare function | 0x17600a | **não** |


### 3.3 Classes/objetos

| objeto | membros declarados | offset na DLL |
|---|---|---|
| `Connection` | `State` (Enum.ConnectionState), `Enable()`, `Disable()`, `Fire(...)` | 0x173454 |
| `cache` (classe `cacheF`) | `replace(a,b)`, `iscached(a)`, `invalidate(a)` | 0x1761c2 |
| `bit` | `bdiv badd bsub bmul band bor bxor bnot bswap ror rol tohex tobit lshift rshift arshift` | 0x1762f8 |
| `base64` | `encode(data)`, `decode(data)` | 0x17696e |
| `custom` | `encrypt(cipher,data,Key,iv ou nonce)`, `decrypt(...)`, `hash(algorithm,data)` | 0x176a24 |
| `crypt` | `base64encode base64decode encrypt decrypt hash derive random generatekey base64 custom generatebytes` | 0x176d24 |
| `debug` | `getconstants getconstant setconstant getupvalues getupvalue setupvalue getprotos getproto setproto getstack setstack setmetatable getregistry getinfo` | 0x177136 |
| `DrawingObject` | `Visible ZIndex Transparency Color remove()` | 0x1778e4 |
| `DrawingLine` | `Thickness From To` | 0x1779f2 |
| `DrawingText` | `Text Size Center Outline OutlineColor Position TextBounds Font` | 0x177ab2 |
| `DrawingImage` | `Data Size Position Rounding` | 0x177c20 |
| `DrawingCircle` | `Thickness NumSides Radius Filled Position` | 0x177d06 |
| `DrawingSquare` | `Thickness Filled Size Position` | 0x177e1a |
| `DrawingQuad` | `Thickness Filled PointA PointB PointC PointD` | 0x177f0a |
| `DrawingTriangle` | `Thickness Filled PointA PointB PointC` | 0x178036 |
| `Drawing` | `new(type)` -> Line/Text/Image/Circle/Square/Quad/Triangle, `Fonts` | 0x17814a |
| `Socket` | `Send(self,message)`, `Close(self)`, `OnMessage` (RBXScriptSignal), `OnClose` | 0x1783d4 |
| `WebSocket` | `connect(url)`, `Connect(url)` | 0x1784fe |
| type `Algorithm` | ver seção acima | 0x17687e |
| type `Request/Response` | ver seção acima | 0x17862e |


### 3.4 Observações sobre a lista

- Nomes **declarados duas vezes** (bloco 1 + bloco 2) são normais (`loadstring`, `rconsole*`,
  `debug.*`, `crypt.*`, `base64*`, `lz4*`); a tabela mostra a primeira ocorrência.
- Dialetos **acumulados** (aliases de outros executores) convivem no mesmo blob:
  `queue_on_teleport` **e** `queueonteleport`; `setclipboard` **e** `setrbxclipboard` **e**
  `write_clipboard`; `getthreadidentity`/`setthreadidentity` **e** `get_thread_identity`/
  `set_thread_identity`; `Request` **e** `http.Request` **e** `httpget`/`httppost`;
  `getrawmetatable` vs `getwriteable/setwriteable/makewriteable`.
- Prefixo `oth.*` (`oth.hook`, `oth.unhook`, `oth.getrootcallback`, `oth.ishookthread`,
  `oth.getoriginalthread`) é um conjunto alternativo de hooks; `actor.*` cobre Actors do Roblox.
- O nosso `MODULES.md` afirma "Wave declara 184 funções / 15 categorias". **Não reproduzi 184 com os
  métodos usados**: medi 221 identificadores (203 funções + 18 classes). A discrepância deve-se
  provavelmente a (a) contagem "por símbolo único" sem aliases/classes, ou (b) número vindo do site.
  O número verificável na instalação é o da §3.1.

### 3.5 Uso da lista pelos próprios componentes do Wave

`lookup_wave_reference` é uma ferramenta do Wave AI cuja descrição diz
*"Search the COMPLETE original Wave API reference by symbol or topic. Use * to browse."*
`[UI:0x169780:U]`, e a lista de tópicos indexados inclui
`filesystem` `[UI:0x169142:U]`, `files` `[UI:0x169158:U]`, `folder`, `input`,
`mouse` `[UI:0x169188:U]`, `network`, `request`, `socket` `[UI:0x1691c6:U]`,
`cryptography`, `crypt`, `base64`, `algorithm` `[UI:0x169208:U]`. No system prompt:
*"Topics include Drawing, filesystem, cryptography, sockets, scripts, instances, input, debug,
cache, actors, environment and metatables."* `[UI:0x1ba246:U]` — **é a lista de categorias oficial
do Wave**, e casa 1:1 com os grupos da §3.2.

### 3.6 Ferramentas de execução do Wave AI (nomes reais, para referência de protocolo)

`execute_script` `[UI:0x1ba9b2:U]` (schema `{"code":…,"reason":…}` `[UI:0x16beaa:U]`, confirmação de
UI *"Wave AI wants to run a script"*), `read_project_file`, `list_open_tabs`, `get_diagnostics`,
`delete_project_file`, `check_subagents`, `fetch_web_page`, `forget`, `git_diff`, `git_branches`,
`git_commit`, `git_sync`, `list_accounts`, `search_script_hub` `[UI:0x1ba8ac..0x1bab3e:U]`,
`create_editor_tab` `[UI:0x339655:U]`, `lookup_wave_reference`/`read_attached_file`
`[UI:0x169780/0x169a12:U]`. Endpoint do serviço de IA: `https://auth.rewify.xyz/ai/v1` `[UI:0x169c6e:U]`.

---

## 4. O que o Wave tem e o HV-2 não tem — e o que é viável no nosso desenho

Legenda: **(i)** implementável fora de processo (no nosso desenho, com memória/IO externos);
**(ii)** só in-process (exige injeção → proibido pela Lei 1); **(iii)** irrelevante para nós.

### 4.1 Categorias

| grupo do Wave | itens que o HV-2 não tem (§3.2) | v | justificativa |
|---|---|---|---|
| Closure / hooks | `newlclosure clonefunction getfunctionhash restorefunction isfunctionhooked isunhookable makeunhookable islineinfo sethiddenstack oth.*` (+ `hookfunction/newcclosure/hookmetamethod` declarados `absent` no HV-2) | **(ii)** | exige substituir closures/hooks no VM do cliente |
| Metatable / namecall | `setrawmetatable isreadonly iswriteable setwriteable makewriteable makereadonly setnamecallmethod` (+ `getrawmetatable/setreadonly/getnamecallmethod` absent) | **(ii)** | TValue/metatable vivem no heap do cliente |
| Environment / executor | `gettenv getgc filtergc cloneref compareinstances isluau gethwid getcustomasset getsynasset setrbxclipboard write_clipboard queueonteleport clearteleportqueue getteleportqueue getfpscap setfflag getfflag executescript require isrbxactive iswindowactive protect_gui unprotect_gui getspecialinfo isexecutorclosure` | **(i)** para `gethwid`, `getfflag`, `getfpscap`, `setfflag`, `getcustomasset`, `isrbxactive`, `setrbxclipboard`, `getteleportqueue/clearteleportqueue`, `isluau`, `require`(by path) | são IO/estado local ou leitura de properties conhecidas; **`getgc`/`filtergc`/`gettenv`/`isexe` são (ii)** (precisam do GC/thread do cliente) |
| Instances / world | `getinstances getnilinstances getproperties gethiddenproperty sethiddenproperty isscriptable setscriptable isnetworkowner getsimulationradius setsimulationradius gethui` | **(i)** para leitura por offset — **(ii)**: `gethui`, `isscriptable`/`setscriptable`, `setsimulationradius` | `getinstances`/`getnilinstances` = walk; `getproperties` = description dump já usado; `set*` exige escrever flags do cliente |
| Scripts / reflection | `getrunningscripts getloadedmodules ismoduleloaded iscorescript setcorescript getscriptfromthread getscriptclosure getscripthash dumpstring decompile getsenv getcallingscript` | **(i)** parcial: `getscriptbytecode/getscripthash/dumpstring` (bytes) — **(ii)**: `getscriptclosure`, `getsenv`, `decompile` real (precisa dos protos/VM) | `decompile` do Wave é in-process; no nosso caso um decompiler offline sobre o bytecode é (i) |
| Signals / connections | `defersignal firetouchinterest fireproximityprompt replicatesignal cansignalreplicate getcallbackvalue` (+ `getconnections/firesignal/fireclickdetector` absent) | **(ii)** | `getconnections`/`firesignal` = heap de sinais; `firetouchinterest`/`replicatesignal` exigem o client |
| Debug | todo o módulo (`getconstants getconstant setconstant getproto(s) getstack setstack getregistry getmetatable setmetatable validlevel`) | **(ii)** | exige TValue/protos in-process |
| Filesystem | `dofile writefileasync appendfileasync loadfileasync` | **(i)** | trivial: são wrappers do mesmo sandbox |
| Console | `rconsolehide rconsoledebug printconsole` | **(i)** | `printconsole(msg,r,g,b)` é só cor na saída — fácil |
| Input | `mouse2press mouse2release keyrelease keyclick` | **(i)** | `SendInput` já usado |
| HTTP / WebSocket | `Request http.Request httpget httppost WebSocket.connect` | **(i)** | WebSocket client em C++ é viável; hoje só temos `request` |
| Crypt | `crypt.encrypt/decrypt/hmac/derive/generatekey/random/generatebytes/base64.*/lz4*` | **(i)** | BCrypt/CNG + lz4 (biblioteca) — hoje só base64/sha256/md5 |
| Drawing | `Drawing.new/…/Image/Circle/Quad/Triangle`, `cleardrawcache getrenderproperty isrenderproperty isrenderobj setrenderproperty` | **(i)** | overlay GDI/Canvas nosso: falta Image/Circle/Quad/Triangle e as props |
| Thread / actor | `getthreadidentity setthreadidentity get_thread_identity set_thread_identity getthreadcontext setthreadcontext actor.* checkparallel` | **(ii)** | identidade/contexto de thread e Actors são do processo alvo |
| Cache / misc | `saveinstance` | **(i)** | serializar o DataModel para arquivo; `cache.replace/iscached/invalidate` são (ii) |

Contagem: dos 203 nomes declarados, **151 não existem no HV-2** (cálculo em `diff.js`, arquivo
`gaps.txt`). Distribuição por viabilidade, verificada nome a nome por `viab.js` (listas explícitas,
soma conferida = 151): **72 (i)**, **78 (ii)**, **1 (iii)**. A lista nominal completa está no
**Anexo C**.

### 4.2 Alias que valem por compatibilidade imediata (custo baixo)

Para scripts comerciais, o custo/benefício da compatibilidade está nos **aliases de nomes já expostos**:
`queueonteleport` (= `queue_on_teleport`), `get_thread_identity`/`set_thread_identity`,
`httpget`/`httppost`/`http.Request` (= `request`), `keyrelease`/`keyclick`, `rconsolehide`/
`rconsoledebug`, `dofile`, `printconsole`, `base64encode`/`base64decode` no topo do `_G`
(hoje esses nomes vivem dentro do módulo `crypt`, sem alias global — conferir no manifesto antes de
duplicar). Adicionar esses nomes como **alias de superfície** não custa engenharia
e derruba falhas do tipo "attempt to call a nil value" em hubs. (Verificar quais desses já existem
no manifesto HV-2 antes de implementar.)

---

## 5. Comportamentos úteis e pistas de implementação (desenho, não código)

| comportamento | evidência no Wave | pista de implementação para nós |
|---|---|---|
| **Autoexecução** | pasta `AutoExecute\` `[DSK]` + nó XAML `AutoExecuteTree` `[UI:0x1b4b4ec]` + seção "Auto - Execute" `[UI:0x1b4b502]` (não há string de política) | diretório com N `.luau`; executar na confirmação do attach/handshake (temos `executor_status`; encaixar no evento de attach) |
| **Pre-ReplicatedFirst** | `PreReplicatedFirstSettings` `[UI:0x1b5218f]` | injetar o executor **antes** de o jogo inicializar (nosso caso: ligar a leitura de memória antes do 1º tick de VM) |
| **`queue_on_teleport` / teleporte** | `queue_on_teleport` `[UI:0x178a60]`, `queueonteleport`, `getteleportqueue` `[UI:0x17d570]`, `clearteleportqueue` `[UI:0x17d52c]` | fila de chunks em disco + detecção de `TeleportService`/mudança de `placeId` para reexecutar; hoje devolvemos `false` — dá para fazer (i) |
| **`saveinstance`** | `saveinstance` `[UI:0x17600a]` com opções `mode` = `"optimized"` / `"full"` / `"scripts"`, mais `noscript`, `scriptcache`, `timeout` | serializar a árvore lida por offset para `.rbxmx`/JSON em disco; 100% fora de processo |
| **`decompile`** | `decompile` `[UI:0x1753b8]`, `dumpstring` `[UI:0x175350]`, `getscriptbytecode` `[UI:0x175e66]`, `getscripthash`, `getscriptclosure` | decompilador **offline** sobre o bytecode que já lemos (i); o Wave só faz in-process |
| **Assets locais** | `getcustomasset`/`getsynasset` `[UI:0x173c74/0x175d86]` | mapear arquivo local → `rbxasset://` (i) |
| **Drawing completo** | `Drawing` classes `[UI:0x1778e4..0x17814a]` com Image/Circle/Quad/Triangle e `Drawing.Fonts` | overlay GDI+/D3D nosso; falta 4 formas e props |
| **RakNet** | toggle `RakNetSettings` `[UI:0x1b522cb]`: *"intercept and modify incoming and outgoing RakNet packets"* | **(ii)** para nós (precisa do processo); anotar como gap permanente |
| **Console próprio** | `rconsolecreate/destroy/hide/settitle/debug`, `printconsole(msg,r,g,b)` `[UI:0x175702]` | janela/log próprio com cor — (i) |
| **Multi-instance** | `ROBLOX_singletonEvent` + `Global\WaveMutex` + crédito MultiBloxy `[UI:0x4089c68]` | reproduzível por fora (mutar/duplicar o objeto nomeado e clonar o processo com a mesma conta) — útil como feature de produto, não de env |
| **MCP control plane** | `Services.WaveMcp` `[UI:0x1c723b..]`, `mcp.json`, loopback + token `[UI:0x1b54495]` | já temos MCP (`mcp__hv2__*`); o desenho do Wave (loopback + token em arquivo ao lado) é um bom padrão a copiar |
| **Script Hub** | `ScriptBloxProvider` (FetchAsync/SearchAsync/GetScriptImage) `[UI:0x1c75c2..]`, `wave-diff://` `[UI:0x164b68:U]` | catálogo externo (ScriptBlox) — copy de produto |
| **Multi-conta** | `AccountLoginWindow` + `CefSessionTransport` (CaptureAsync/RestoreAsync/SendAsync) + JS de login em `www.roblox.com` `[UI:0x1bbf32:U]` + `apis.roblox.com/sharelinks/v1/resolve-link` `[UI:0x1bbb6e]` | fora do nosso escopo, mas mostra o uso de WebView para sessão |

---

## 6. Lições de DESENHO para o HV-2 (o que copiar, sem copiar código)

1. **Publicar a superfície como artefato versionado.** O Wave embute um `lsp.d.luau` e o usa para
   autocomplete **e** como base da `lookup_wave_reference`. Nós temos `MODULES.md` + `executor_status()`;
   falta um **`.d.luau` de tipos** distribuído ao usuário/LSP, gerado do manifesto. Isso dá
   compatibilidade de editor e documentação executável de graça. `[UI:0x1b52e94]`, `[UI:0x169780]`
2. **Declarar o que não existe, com o mesmo nome.** O Wave declara `hookfunction`, `decompile`,
   `saveinstance` mesmo quando o script pode falhar em contexto; nós marcamos `absent`, o que é
   melhor: é *fail-closed* e diagnosticável. Manter e **ampliar o erro**: devolver `false, "requires
   in-process VM"` em vez de `nil`.
3. **Alias baratos primeiro.** §4.2: ganho de compatibilidade por custo quase zero.
4. **Version-lock + hash do payload.** O Wave baixa `Module` + `Hashes` por versão do Roblox
   `[UI:0x165938/0x1659e0]`. Nosso equivalente é o par `offsets-version-*.json` (já existe em
   `docs/`): vale formalizar (nome do arquivo = versão do cliente, hash conferido em runtime).
5. **Handshake explícito com timeout.** `InjectionHandshakeTimeout`, `InjectionAttemptNumber`,
   `InjectionState` `[UI:0x15ce7d..]` — nosso attach/VM deveria reportar estado e timeout de forma
   estruturada (`executor_status` já é o lugar).
6. **Porta/transporte persistidos e descobríveis.** `Port` + `PersistPort`/`TryGetPort`/
   `LastPortConflict` `[UI:0x15c907..]`: se algum dia expusermos canal local, copiar esse desenho
   (arquivo de porta ao lado, faixa, retry, detecção de conflito) evita "porta fixa quebrada".
7. **Separar "capacidade de produto" de "capacidade de script".** FPS Boost / CPU / Memory limit /
   RakNet / multi-instance são produto; empacotá-los como **toggles** (como o Wave faz) deixa claro
   ao usuário o que é env e o que é conveniência — e o que depende de injeção.
8. **Contabilidade honesta.** O `MODULES.md` cita "184 funções" para o Wave; a instalação diz 203+18.
   Nosso doc deve citar **como** medimos. Recomendo corrigir a linha para "≥203 funções declaradas
   (medido em `dotnet-wave-ui.dll @0x173454`)". (Se o número 184 vier do site do Wave, indicar a fonte.)

---

## Anexo A — comandos para reproduzir

```bash
# extração de strings (não existe `strings` neste host)
node strx.js "C:/Users/Administrator/AppData/Local/Wave/dotnet-wave-ui.dll" ui.txt 5
node strx.js "C:/Users/Administrator/AppData/Local/Wave/bin/Module.dll"      module.txt 4

# o blob de declaração (lsp.d.luau embutido)
grep -an "declare function" ui.txt          # -> 1 linha, [UI:0x173454:U]
sed -n '339614p' ui.txt > decl.txt          # recorta o blob
node parse.js                               # 221 nomes / 203 funções / 18 classes -> surface.tsv
node diff.js                                # tabelas por categoria + gaps.txt (151 nomes ausentes no HV-2)

# layout PE / Themida
node pe.js "C:/Users/Administrator/AppData/Local/Wave/bin/Module.dll"
```

Artefatos intermediários desta análise ficaram em `C:\Users\Administrator\AppData\Local\hermes\cache\scratch\`
(scratch): `strx.js`, `pe.js`,
`parse.js`, `diff.js`, `classes.js`, `ui.txt`, `loader.txt`, `module.txt`, `decl.txt`, `surface.tsv`,
`tables.md`, `classes.md`, `gaps.txt`, `viab.js` (classificação (i)/(ii)/(iii)), `viab.md`.

## Anexo B — ressalvas

- O Wave **não foi executado** (ordem explícita): nada aqui é observação de runtime; tudo é estático.
- `bin\Module.dll` e `bin\Loader.exe` estão com **Themida**; a env real é opaca a `strings`.
  Por isso a especificação de compatibilidade da §3 é a **declaração publicada pelo Wave**, não a
  implementação observada. Onde a diferença importa, está dito.
- Nenhum código proprietário foi copiado; offsets servem apenas como prova de existência da string.

---

## Anexo C — os 151 nomes que o Wave declara e o HV-2 não tem, por viabilidade
Classificação gerada por `viab.js` (listas explícitas de nomes) sobre `gaps.txt`, que é produzido por
`diff.js` a partir de `surface.tsv`.

**(i) implementável fora de processo — 72 nomes**

`Drawing.new`, `Request`, `WebSocket.connect`, `appendfileasync`, `base64.decode`, `base64.encode`, `base64decode`, `base64encode`, `cleardrawcache`, `clearteleportqueue`, `compareinstances`, `crypt.base64.decode`, `crypt.base64.encode`, `crypt.base64decode`, `crypt.base64encode`, `crypt.decrypt`, `crypt.encrypt`, `crypt.generatebytes`, `crypt.generatekey`, `crypt.hash`, `crypt.hmac`, `crypt.lz4compress`, `crypt.lz4decompress`, `crypt.random`, `decompile`, `dofile`, `dumpstring`, `executescript`, `getcustomasset`, `getfflag`, `getfpscap`, `gethiddenproperty`, `gethwid`, `getinstances`, `getloadedmodules`, `getnilinstances`, `getproperties`, `getrenderproperty`, `getrunningscripts`, `getscripthash`, `getsimulationradius`, `getspecialinfo`, `getsynasset`, `getteleportqueue`, `http.Request`, `httpget`, `httppost`, `iscorescript`, `ismoduleloaded`, `isnetworkowner`, `isrbxactive`, `isrenderobj`, `isrenderproperty`, `iswindowactive`, `keyclick`, `keyrelease`, `loadfileasync`, `lz4compress`, `lz4decompress`, `mouse2press`, `mouse2release`, `printconsole`, `queueonteleport`, `rconsoledebug`, `rconsolehide`, `require`, `saveinstance`, `setfflag`, `setrbxclipboard`, `setrenderproperty`, `write_clipboard`, `writefileasync`

**(ii) só in-process (exige injeção) — 78 nomes**

`actor.createcommchannel`, `actor.getactorfromthread`, `actor.getactors`, `actor.getactorthreads`, `actor.getcommchannel`, `actor.getcurrentactor`, `actor.runonactor`, `actor.runonthread`, `cache.invalidate`, `cache.iscached`, `cache.replace`, `cansignalreplicate`, `checkparallel`, `clonefunction`, `cloneref`, `debug.getconstant`, `debug.getconstants`, `debug.getinfo`, `debug.getmetatable`, `debug.getproto`, `debug.getprotos`, `debug.getreg`, `debug.getregistry`, `debug.getstack`, `debug.getupvalue`, `debug.getupvalues`, `debug.setconstant`, `debug.setmetatable`, `debug.setstack`, `debug.setupvalue`, `debug.validlevel`, `defersignal`, `filtergc`, `fireproximityprompt`, `firetouchinterest`, `get_thread_identity`, `getcallbackvalue`, `getcallingscript`, `getfunctionhash`, `getgc`, `gethui`, `getscriptclosure`, `getscriptfromthread`, `getsenv`, `gettenv`, `getthreadcontext`, `getthreadidentity`, `isexecutorclosure`, `isfunctionhooked`, `islineinfo`, `isreadonly`, `isscriptable`, `isunhookable`, `iswriteable`, `makereadonly`, `makeunhookable`, `makewriteable`, `newlclosure`, `oth.getoriginalthread`, `oth.getrootcallback`, `oth.hook`, `oth.ishookthread`, `oth.unhook`, `protect_gui`, `replicatesignal`, `restorefunction`, `set_thread_identity`, `setcorescript`, `sethiddenproperty`, `sethiddenstack`, `setnamecallmethod`, `setrawmetatable`, `setscriptable`, `setsimulationradius`, `setthreadcontext`, `setthreadidentity`, `setwriteable`, `unprotect_gui`

**(iii) irrelevante — 1 nome**

`isluau`
