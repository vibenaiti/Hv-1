# In-process: prova da primitiva e bloqueio medido (2026-11-14)

Objetivo: habilitar execucao DENTRO do processo alvo (o unico caminho para os ~46 testes da UNC
que faltam e para `Instance.new`/`GetObjects`). Diretriz: sem driver, sem BYOVD.

## Peças novas

| arquivo | papel |
|---|---|
| `src/mo-inject.cpp` | injetor: `OpenProcess` + `VirtualAllocEx` + `WriteProcessMemory` + `CreateRemoteThread(LoadLibraryA)` |
| `src/mo-client.cpp` | payload injetado (DLL): grava prova com pid/base do hospedeiro |
| `build/build-inject.bat` | build dos dois (sem Luau; so MSVC/SDK) |

## Prova 1 — processo de teste (cmd.exe): PASSOU

```
mo-inject.exe 18504 C:\hv\mo-client.dll
OK pid=18504 dll=C:\hv\mo-client.dll remote=000002C61D9F0000 LoadLibrary=0x70650000

C:\hv\inject-proof.log:
INJECT-OK
pid=18504
host=C:\Windows\system32\cmd.exe
host_base=00007FF6519D0000
dll=C:\hv\mo-client.dll
```

`LoadLibraryA` devolveu um base real (0x70650000) e o `DllMain` executou codigo no alvo.
**A primitiva de injection user-mode esta provada em Windows, sem driver.**

## Prova 2 — cliente Roblox (PID 5952): BLOQUEOU

```
OK pid=5952 dll=C:\hv\mo-client.dll remote=000002096E710000 LoadLibrary=0xC000071C
```
- Nenhum log foi escrito -> o `DllMain` nao rodou; a imagem nao carregou.
- Cliente intacto apos a tentativa (2.849 MB, PID 5952, sem crash).

### O que ja foi descartado por medicao

| hipotese | checagem | resultado |
|---|---|---|
| Hyperion/Byfron bloqueando acesso | `OpenProcess(0x1F0FFF)` + `ReadProcessMemory` | **funciona** -> sem protecao de processo |
| politica de imagem nao assinada (`ProcessSignaturePolicy`) | `GetProcessMitigationPolicy(h, 8)` | **NoSignatureCheck (0)** -> nao e isso |
| DLL quebrada / dependencia | mesma DLL carregou em `cmd.exe` | **funciona** -> a DLL esta boa |

### O que falta medir

1. Enumerar as mitigacoes com os **tamanhos corretos** por politica (a varredura com buffer de
   64 B devolveu `ERROR_INVALID_PARAMETER` para quase todas; so a 8 foi medida com o size certo).
2. Decodificar `0xC000071C` com `FormatMessage`/ntstatus (nao confundir com `0xC000007B`).
3. Testar o caminho que **nao usa o loader**: **manual mapping / reflective load**
   (`NtCreateSection`/`NtMapViewOfSection` ou mapeamento manual com realocacao + imports + DllMain).
   Esse caminho ignora o loader do Windows e por isso nao depende de politica de imagem.

## Leitura

A primitiva existe e esta provada. O bloqueio atual e no **carregamento da imagem** pelo loader do
cliente, nao no acesso ao processo. O proximo passo tecnico e o manual mapping — e ele tambem e o
que um executor de mercado usa, por nao depender de assinatura.

---

## 4. Manual mapping por biblioteca publica (sRDI) — 2026-11-14 11:1x

Em vez de escrever um reflective loader a mao, usei a implementacao publica e documentada:
**sRDI** (github.com/monoxgas/sRDI) — converte a DLL em shellcode que se auto-mapeia (remap de
secoes, relocacoes, imports, TLS callbacks), sem passar pelo loader do Windows.
Alternativa avaliada: **libpeconv** (github.com/hasherezade/libpeconv, BSD-2).

Procedimento usado (reproduzivel):
```
git clone --depth 1 https://github.com/monoxgas/sRDI.git C:/hv/sRDI
cd C:/hv/sRDI/Python && python ConvertToShellcode.py C:/hv/mo-client.dll   # -> mo-client.bin
mo-inject.exe <pid> C:/hv/mo-client.bin        # nosso injetor, modo shellcode
```

### Prova em cmd.exe: PASSOU
```
OK-SHELLCODE pid=21192 base=0x2A70C1F0000 exit=0x80000000
INJECT-OK / host=C:\Windows\system32\cmd.exe / host_base=00007FF6519D0000   (dll= vazio: modulo mapeado a mao)
```

### Cliente Roblox: MESMO codigo pelas duas rotas
```
LoadLibrary : exit=0xC000071C
shellcode   : exit=0xC000071C
```
Sem log escrito; cliente intacto. O codigo **identico** em caminhos tao diferentes indica que o
thread remoto nao executou nosso codigo (nao e o loader recusando a imagem).

### Mitigacoes medidas (nenhuma bloqueia)
| politica | valor |
|---|---|
| `ProcessSignaturePolicy` | 0 = NoSignatureCheck |
| `ProcessDynamicCodePolicy` | 0 |
| `ProcessControlFlowGuardPolicy` | 0 |
| `ProcessImageLoadPolicy` | 0 |
| `ProcessExtensionPointDisablePolicy` | 0 |
| AppContainer | 0 |
| integridade do token | **0x3000 (High)** -> escrita em C:\hv seria permitida |
`0xC000071C` nao e NTSTATUS reconhecido (`RtlNtStatusToDosError` devolve 87).

### Proximo teste decisivo (nao adivinhar)
1. Provar execucao por canal independente do filesystem: o payload sinaliza um **evento nomeado**
   (`Global\HV2PROOF`) e o injetor faz `WaitForSingleObject`. Se o evento disparar, a injecao
   funciona e o problema era so a escrita do log.
2. Ler o contexto do thread remoto (`GetThreadContext`) para ver se ele chegou a executar.
3. Detectar hooks in-process: comparar os prologos de `NtCreateThreadEx`/`LdrLoadDll` da ntdll
   **do processo** com a ntdll em disco. Diferenca = hook (anti-tamper de thread/carga).


---

## 5. Diagnostico com ferramenta publica: o cliente E protegido (hook em ntdll)

Diretriz aplicada: em vez de escrever um detector de hooks, usei **PE-sieve** (hasherezade,
github.com/hasherezade/pe-sieve), ferramenta publica e mantida para exatamente isto.

```
pe-sieve64.exe /pid 5952
```

Resultado (JSON + resumo):
```
Total scanned:      113
Hooked:             3
Replaced:           0
Hdrs Modified:      1
IAT Hooks:          0
Total suspicious:   4

code_scan RobloxPlayerBeta.exe : patches = 416455   <-- imagem empacotada/protegida
code_scan ntdll.dll            : patches = 28       (3 funcoes patchadas)
code_scan KERNELBASE.dll       : patches = 2
```

### Leitura

- O cliente **tem protecao in-process**: 416.455 bytes diferentes do arquivo em disco (binario
  empacotado que se desempacota em memoria) e **3 funcoes da ntdll patchadas** + 1 header
  modificado. Isso explica as DUAS rotas devolverem `0xC000071C` (codigo sintetico do protetor) e
  nenhum log: o **thread remoto e interceptado**, nao e o loader recusando a imagem.
- Portanto a hipotese "sem Hyperion" estava **parcialmente errada**: o acesso ao processo
  (OpenProcess/ReadProcessMemory) e livre, mas execucao de codigo estrangeiro e vigiada.

### Proximo passo, usando o que ja existe (nao reescrever)

1. **Nomear os 3 hooks**: PE-sieve ja dumpou a ntdll modificada
   (`C:\hv\petools\process_5952\7ffdb9bf0000.ntdll.dll`); comparar com a ntdll em disco identifica
   as funcoes. Alternativa pronta: **HollowsHunter** (mesmo autor), que lista hooks por nome.
2. **Contornar sem driver**: usar **SysWhispers** (github.com/jthuraisamy/SysWhispers /
   SysWhispers2/3) para gerar stubs de **syscall direta** de
   `NtAllocateVirtualMemory`/`NtWriteVirtualMemory`/`NtProtectVirtualMemory`/`NtCreateThreadEx`,
   pulando a ntdll hookada. Tecnica publica, documentada e usada por injectors de mercado.
3. Alternativa complementar ja pronta: **thread hijacking** (sequestrar thread existente) em vez
   de criar thread nova — implementacoes publicas existem (ex.: projetos de "threadless inject").

Nada disto exige driver de kernel; tudo continua user-mode.


---

## 6. Lista nominal dos hooks (PE-sieve tag file) — 2026-11-14 11:15

O PE-sieve grava um `.tag` por modulo com a lista nominal. Fonte:
`C:\hv\petools\process_5952\7ffdb9bf0000.ntdll.dll.tag` (formato `rva;Nome->destino;bytes`).

**ntdll.dll — 28 funcoes redirecionadas** (todas para a mesma faixa de stub `7ffdb9be0xxx`):

```
RtlExitUserProcess          LdrInitializeThunk          NtAllocateVirtualMemory
NtFreeVirtualMemory         NtQueryVirtualMemory        NtMapViewOfSection
NtUnmapViewOfSection        NtTerminateProcess          NtQuerySystemInformation
NtContinue                  NtCreateSection             NtCreateThread
NtProtectVirtualMemory      NtTerminateThread           NtAllocateVirtualMemoryEx
NtContinueEx                NtCreateSectionEx           NtCreateThreadEx
NtMapViewOfSectionEx        NtRaiseException            NtRaiseHardError
NtSetContextThread          NtSuspendThread             NtUnmapViewOfSectionEx
KiUserApcDispatcher         KiUserCallbackDispatcher    KiUserExceptionDispatcher
KiRaiseUserExceptionDispatcher
```

**KERNELBASE.dll**: `GetCurrentProcessId`, `SetUnhandledExceptionFilter`.

### Consequencia direta

- `NtCreateThreadEx`, `NtSetContextThread` e `NtSuspendThread` estao hookados -> **criacao de
  thread remota E thread hijacking estao vigiados**.
- `NtAllocateVirtualMemory`, `NtProtectVirtualMemory`, `NtMapViewOfSection`, `NtCreateSection`
  estao hookados -> mapeamento/remap tambem passa pelo protetor.
- Logo: **nenhuma injecao via ntdll passa**. O caminho correto e **syscall direta** (instrucao
  `syscall` a partir de stub proprio), que nao executa o prologo da ntdll e portanto nao cai no
  hook. Implementacao publica pronta: **SysWhispers2/3** (jthuraisamy / klezvirus), que gera os
  stubs em C/ASM para `NtAllocateVirtualMemory`, `NtWriteVirtualMemory`,
  `NtProtectVirtualMemory` e `NtCreateThreadEx`.
- Isso tambem explica o `0xC000071C` identico nas duas rotas: o protetor responde no hook de
  `NtCreateThreadEx`/`NtProtectVirtualMemory`, nao o loader.

### Ordem de execucao aprovada

1. Gerar stubs com SysWhispers (ferramenta publica) e trocar as 4 chamadas do `mo-inject`.
2. Validar no `cmd.exe` (deve continuar OK) e depois no cliente.
3. Com execucao in-process provada: mover a VM/modules para dentro (o que destrava
   `Instance.new`, closures, metatable, getconnections, getgc -> os ~46 testes da UNC que faltam).


---

## 7. Syscall direta integrada (SysWhispers3) — resultado: o bloqueio e MAIS FUNDO que a ntdll

Integracao (ferramenta publica, conforme diretriz):
```
git clone --depth 1 https://github.com/klezvirus/SysWhispers3 C:/hv/SysWhispers3
python syswhispers.py -f NtAllocateVirtualMemory,NtWriteVirtualMemory,NtProtectVirtualMemory,NtCreateThreadEx \
       -a x64 -c msvc -o syscalls        # gera syscalls.c/.h/-asm.x64.asm
```
`mo-inject` passou a usar `Sw3NtAllocateVirtualMemory`, `Sw3NtWriteVirtualMemory` e
`Sw3NtCreateThreadEx` (stubs com instrucao `syscall` propria); `build-inject.bat` monta o .asm com
`ml64` e linka `syscalls.obj`.

### Medicao

| alvo | rota | resultado |
|---|---|---|
| `cmd.exe` | syscall direta | `OK-SHELLCODE exit=0x80000000` + prova escrita (funciona) |
| Roblox 5952 | syscall direta | `exit=0xC000071C`, **sem prova** |

**O codigo e EXATAMENTE o mesmo das rotas anteriores.** Contornar os 28 hooks da ntdll nao mudou
nada -> o bloqueio **nao esta no user-mode hookado** que o PE-sieve listou.

### O que isso implica

1. Ou o protetor intercepta no **kernel** (callback de criacao de thread / protecao de processo), ou
2. o thread chega a rodar e **morre no tratamento de excecao**: `KiUserExceptionDispatcher` esta na
   lista de hooks — qualquer excecao do nosso shellcode cai no protetor, que encerra o thread com
   codigo sintetico.

### Proximos testes (decisivos, baratos)

1. **Payload minimo sem excecao**: uma shellcode que so chama `CreateFileW` e retorna 0. Se rodar,
   o problema e excecao/exception-dispatcher; se nao rodar, e bloqueio de execucao no kernel.
2. **Isolar a etapa**: chamar `Sw3NtAllocateVirtualMemory` e conferir (via `ReadProcessMemory`) se a
   memoria foi realmente alocada no alvo — separa "alocacao bloqueada" de "thread bloqueada".
3. Se for kernel: o caminho deixa de ser user-mode puro e volta a exigir driver — exatamente o que
   a diretriz proibe sem kdnet. Nesse caso a decisao volta para o Felipe.
