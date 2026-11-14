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