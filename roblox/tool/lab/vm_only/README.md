# vm-only — runtime Luau nocrt rodando DENTRO do cliente (estado 2026-11-22)

Modulo Luau embarcado, sem CRT, injetado por manual-map (hv_load) no RobloxPlayerBeta.
Carrega scripts .lua externos e roda na VM NO PROCESSO DO CLIENTE; efeitos lidos de fora (vm-proof.log).

## Numeros (todos medidos)

- smoke: bytecode 177 / lua_num 5296 / prints 13 (victim e cliente).
- CORPUS (21 scripts reais): **12 RUNS / 9 PCALL_ERR / 0 MORTO / 0 INJECT_FALHOU** (results_nocrt_fix16.json).
  - baseline host-VM v1.58 da mesma lista: 11/22 RUNS (6 INSTANCE / 2 TIMEOUT / 2 MISSING / 1 OTHER).
  - deltas v8 -> fix16: MORREU 11 -> 0.
- CLIENTE pid 11256: script de 17 KB (ex-MORREU) roda inteiro, pcall_ret=0, prints=24, cliente VIVO, 0 dump.

## Corrida no cliente vivo pid 22128 (2026-11-22 21:49, re-prova)

Mesmo comando: `cd C:/hv && ./hv_load.exe 22128 C:/hv/vm-only.dll "user32.dll!PeekMessageW" --stage 3`

- A: script de prova 345 B -> bytecode 470, `load_ret=0/pcall_ret=0`, `lua_num=4242`, prints=73 B.
- B: script externo real de 17 451 B -> `pcall_ret=0`, prints=24 B ("on fait un test de plus").
- Cliente VIVO e in_place (uptime 4h20m), entry restaurado ao prologo original, 0 dump novo.
- Evidencia: `roblox/tool/lab/evidencia_vm_incleint_20261122.txt` (VM: img 1 134 592 B, 79 imports 0 faltando, .pdata 2678 entradas).

## Build (nocrt)

- Luau recompilado (build_luau_nocrt.sh): `/O2 /GS- /EHs-c- /D_USE_STD_VECTOR_ALGORITHMS=0
  /DLUA_USE_LONGJMP=1 /DLUAU_NOCRT_OWNJMP /DLUAU_NOCRT_CLOCK0` + patches em ldo.cpp/lperf.cpp (ldo_lperf.patch).
- Imports reais da ucrtbase (ucrt_extra.def) e da ntdll (ntdll_csh.def: __C_specific_handler + Rtl*FunctionTable);
  chkstk REAL do libcmt (`/INCLUDE:__chkstk`, libcmt por ultimo na linha).
- Par hv_setjmp/hv_longjmp em ASM (hv_jmp.asm): sem unwind do CRT — obrigatorio em imagem manual-mapped
  (o longjmp do UCRT faz RtlUnwindEx e quebra sem registros do loader).
- Relink: `link /DLL /NODEFAULTLIB /ENTRY:HvBoot` com vm_only + shims + hv_jmp + objs.

## Armadilhas pagas (nao repetir)

1. Stub `__chkstk {}` mata frames >4KB (parser).  2. mini-printf com va_list como array = quebrado no x64.
3. `.def` de import-lib nao renomeia (`_setjmp=setjmp` importa `_setjmp` inexistente; injetor aborta nomeado).
4. libcmt antes de import-libs envenena simbolos (clock).  5. O linker APAGA o .dll quando o link falha.
6. WER LocalDumps nao dispara p/ victim: usar `cdb -c "g; .dump /ma f; .kill; q" <img> <args>`.
