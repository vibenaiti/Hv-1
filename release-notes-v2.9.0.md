# HV-2 2.9.0 — execucao IN-PROCESS destravada sem driver e sem thread

Data: 2026-11-14 · bancada `C:\hv` · base: v2.8.0 (`c6d0bd6`) · cliente vivo (`RobloxPlayerBeta.exe`,
build Fishstrap `version-4ea8e85481e34f46`).

Esta release nao move o numero do UNC (segue **33% — 27 de 83**). Ela remove o bloqueio estrutural
que impedia 75%+: **o HV-2 agora executa codigo proprio dentro do cliente vivo**, sem driver, sem
BYOVD, sem criar thread, sem carregar modulo e sem tocar em contexto de thread.

## Numero medido (nao inferido)

```
alvo        RobloxPlayerBeta.exe pid=15840  base=0x7FF6A8AE0000
mapa        imagem 0x26000 bytes, 6 secoes, 1664 relocations, 78 imports resolvidos / 0 faltando
detour      user32!PeekMessageW (14 bytes, FF 25 absoluto + trampolim com 15 bytes roubados)
TICKS       400 ms = 295   1600 ms = 941   -> delta 646 ticks/s
DllMain     rodou 1x (flag em memoria do alvo: dllmain_rodou=1)
thread      6400 (thread do PROPRIO cliente que bombeia mensagem)
prova       C:\hv\inject-proof.log escrito de dentro do processo:
            host=...\Fishstrap\Versions\version-4ea8e85481e34f46\RobloxPlayerBeta.exe
patch       removido ao fim; processo sobreviveu (mem 2.702 MB)
```

Controle (alvo descartavel `victim.exe`, mesmo binario): 78 imports, DllMain 1x, 77 ticks/s.

## Por que este caminho e o caminho

Tres rotas foram medidas e **descartadas por status exato**, nao por intuicao:

| rota | medicao |
|---|---|
| `NtCreateThreadEx` / `RtlCreateUserThread` remoto | status OK, porem a thread termina **instantaneamente** com `0xC000071C` = `STATUS_INVALID_THREAD`; nunca executa o stub |
| hijack por `NtSetContextThread` cross-process | a escrita do RIP e **truncada para 32 bits** (pedido `0x26D28EC0000` -> lido `0x28EC0000`); em processo proprio o mesmo codigo funciona, logo nao e bug de struct/alinhamento |
| `SetWindowsHookEx` (rota da 2.8.0) | hook instala, mas o loader do alvo nunca carrega a DLL (mapa de modulo bloqueado no processo) |
| **hot-patch de funcao quente** | **funciona**: o codigo roda na thread existente |

Todas as primitivas cross-process foram medidas e **funcionam**: `OpenProcess(PROCESS_ALL_ACCESS)`,
`NtAllocateVirtualMemory` remoto, `NtWriteVirtualMemory`, `NtReadVirtualMemory`,
`NtProtectVirtualMemory`, `NtSuspendThread/ResumeThread`. O processo **nao** e PPL
(`ProtectionLevel level=0 type=0`).

## Novos artefatos

| arquivo | papel |
|---|---|
| `roblox/tool/probes/hv_probe.cpp` | mede cada primitiva cross-process com NTSTATUS e o nivel de protecao real |
| `roblox/tool/probes/hv_ctxtest.cpp` | isola a API de contexto em processo proprio |
| `roblox/tool/probes/hv_hijack.cpp` | hijack com stub de retomada (contexto salvo) |
| `roblox/tool/probes/hv_patch.cpp` | hot-patch generico + medidor de disparos |
| `roblox/tool/probes/hv_load.cpp` | **mapper manual + detour que inicializa DllMain e chama `HvTick()`** |
| `roblox/tool/probes/victim.cpp` | alvo de controle (gui/sleep/spin) |
| `roblox/build/build-probe.bat` | compila tudo acima; nao depende de Luau nem de SysWhispers |
| `hde64` (publico, Vyacheslav Patkov) | decodificador de instrucoes para achar fronteira segura do prologo |

`roblox/src/mo-client.cpp` mudou: **nao cria mais thread** (medido que thread nova morre); passou a
expor `HvTick()` / `HvTicks()`, chamado pelo detour.

## Known issues (explicitos)

1. `mo-client.dll` mapeada a mao: `GetModuleFileNameA(handle)` devolve vazio no log (`dll=`). O
   registro do modulo nao existe no PEB — a prova usa `host` e as ticks.
2. A imagem mapeada fica em RWX e nao e liberada (`--keep`/fim) — endurecer protecao e limpeza.
3. O detour e instalado e removido por execao; nao ha desinstalacao automatica se o processo morrer.
4. `PeekMessageW` depende do alvo bombear mensagem: com a janela em primeiro plano a taxa sobe.
5. Ainda **nao** ha VM Luau in-process: `HvTick` so prova o canal. O executor segue out-of-process
   (canal user-mode) e o UNC segue 33%.

## Proximo passo (ordem)

1. Subir a VM Luau **dentro** do processo (usar `luau_load`/`lua_pcall` do proprio cliente, offsets
   version-locked) e expor `execute(chunk)` no `HvTick`.
2. Corpus dourado hasheado + taxonomia de falha + darklua antes de shim (plano adotado).
3. Re-medir UNC com execucao in-process; meta 75%+.

SHA-256 dos binarios desta release: ver `release-notes-v2.9.0.sha256`.
---

## Adendo 2026-11-14 — rota de carga por proxy: TESTADA e REJEITADA (medicao)

Hipotese: carregar a DLL pelo loader do Windows (proxy de uma DLL que o cliente ja importa), em vez
de patch em tempo de execucao.

- Proxy `WebView2Loader.dll` com os 5 exports, forward para `WebView2Loader_orig.dll`.
  Sandbox (`C:\hv\testproxy`): DllMain roda no attach, 5/5 exports, `CompareBrowserVersions(120,121)`
  devolve `-1` pela original.
- Cliente real: **exit `0xC0000005` no start, e o log do proxy nem e criado** -> `DllMain` nunca roda.
  Com a DLL original restaurada o cliente sobe normal (pid 21104, 1,45 GB).
- Causa coerente: o anti-tamper intercepta `NtMapViewOfSection`/`NtProtectVirtualMemory` dentro do
  processo e recusa imagem nao assinada. E a mesma raiz do `SetWindowsHookEx` falhar na 2.8.0. O
  mapa manual nao sofre disso porque escreve as paginas e nunca chama `NtMapViewOfSection`.
- Estado: mods do Fishstrap removidos, pasta do cliente com a DLL original (sha `a8a6cd8d...`),
  artefatos guardados em `C:\hv\WebView2Loader.proxy.dll` e `C:\hv\backup\`.
- Revalidacao apos o teste: hot-patch no cliente novo (pid 21104) -> `INJECT-OK`, `dllmain_rodou=1`,
  `thread=20340` (20 ticks/s com o cliente ocioso na tela inicial).
