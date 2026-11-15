# HV-2 v3.5.16 — DR interceptor (VEH in-process): controle PASS, cliente bloqueado por LoadLibraryA

Data: 2026-11-15 · repo `vibenaiti/Hv-1` · **sem mudança de compilação dos três binários publicados**.

| binario | sha256 |
|---|---|
| `mo-rbx-host.exe` | 6c1f33e849078adfe06a0f57778a0a2ede71829f012422c8d932bdfac443486f |
| `mo-rbx-ui.exe` | 07295a7e39d32ba16d9c0c33f33cfb04aeb34caf9f1325dfa33851c660cf18af |
| `mo-client.dll` | a46c86d16e1bb3537c65748c3e10e8653584f0e9fff5bdda7a4ee7119cf63bb3 |

## 1. Artefatos novos

- `roblox/tool/probes/dr_interceptor.cpp` — DLL in-process: VEH (`RtlAddVectoredExceptionHandler`),
  copia `rcx/rdx/r8/r9/rip` para a seção, desarma o DR no contexto (one-shot). Export novo
  `DrHandlerInitAt(void*)` para receber vista JÁ mapeada pelo controlador.
- `roblox/tool/probes/dr_manager.cpp/.h` — `DrdCreateShm`, `DrdArmThread`, `DrdDisarmThread`,
  `DrdListThreads`. Dr7 = `(1<<(i*2))` por alvo (LE, exec, byte).
- `roblox/tool/probes/hv_dr.cpp` — controlador: mapeia a seção no alvo (`NtMapViewOfSection`),
  injeta a DLL pelo hook em `user32!PeekMessageW` + `LoadLibraryA` + `GetProcAddress` +
  `DrHandlerInitAt`, arma em todas as threads, espera, colhe e emite JSON.
- `roblox/tool/probes/drvictim.cpp` + `build-hvdr.bat`/`build-dri2.bat` (iteração sem matar alvo).

## 2. Controle local — PASS com números exatos

```
shm no alvo status=0x0 · stage=2 · veh_token=0x1CC5F67B900
threads=4 armadas=4 · observado_ms=0 · hits=1 · alvo_vivo=sim
veh: code=0x80000004 npar=0 info0=0x0 info1=0x0
slot[0] dr=0 addr=0x…1030 rcx=0xA1A1A1A1 rdx=0x…2B50 r8=0xC3C3 r9=0xD4D4 rip=0x…1030
slot[0] head@rdx=5A5A…5A (ok=1) · desarmadas=4/4
DR=PASS
```

## 3. Premissa refutada

`EXCEPTION_SINGLE_STEP` de breakpoint de execução chega com **`NumberParameters = 0`** e
`ExceptionInformation` zerado. O índice do DR sai de `ContextRecord->Dr6` (bits 0..3). Filtrar por
`NumberParameters >= 2` matava o alvo em 15-31 ms (medido 3×).

## 4. Bloqueio medido no cliente

`LoadLibraryA` devolve **NULL** (`hmodule=0x0`, `stage=0`) no cliente, com o mesmo caminho que dá
`stage=2` no controle. E antes disso a seção nomeada não abre de IL menor — resolvido mapeando a seção
nós mesmos (`NtMapViewOfSection`) e passando a vista por `DrHandlerInitAt`. Nenhum DR foi armado no
cliente: sem VEH in-process, armar derrubaria o processo.

Próximo passo (declarado): emitir o handler como **código cru** na página que já alocamos no alvo
(`VirtualAllocEx` funciona lá) e registrar via `RtlAddVectoredExceptionHandler` chamado do detour —
sem DLL, sem `LoadLibraryA`.
