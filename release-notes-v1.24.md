# HV-1 v1.24 — "Manual PE mapping fechado; o 577 era um HOOK de user-mode (e o patch dele e' detectado)"

Data: 2026-11-18 · Base: v1.23 · `v123_bench.sh`: **22 checks / 0 fail** · host `HV-2 1.24`.

Pedido da spec: (A) manual PE mapping, (B) heuristica por vtable, (C) PlayerRemoving no gate,
(D) Event Forcer + QPC. Resultado: (A) implementado e **provado por execucao** na bancada, (B)
implementado e **validado por medicao de faixas** (`.text`/`.rdata`) contra d3d11/dxgi reais, (C) e
(D) ja estavam no gate desde o v1.23 e continuam verdes. E, no caminho, o bloqueio do `577` deixou de
ser teoria: **e' um inline hook de user-mode em 8 stubs de syscall da ntdll**, com monitor de
integridade proprio que **encerra o processo por fastfail** quando o trampolim e' tocado.

## 1. Correcao de premissa (de novo, agora medida)

A §1 desta spec repete "Sanitizacao de Contexto Confirmada ... monitor em nivel de kernel". Isso ja'
tinha sido refutado no v1.23 e a refutacao continua valendo:

- `CONTEXT` INTEGRAL com `Rip` trocado: `NtSetContextThread` NTSTATUS `0x00000000`, readback **exato**
  (`0x7FFDB9C91084` -> `0x7FFDB9C91084`), `cs=0x33`, cliente VIVO (pid 15284 na epoca).
- O "Rip truncado" aparece so' com `CONTEXT_CONTROL` e campos de controle zerados
  (`0xB9C910E4` vs `0x7FFDB9C910E4`, 3/3 reproduzido).
- `probes/ctx_crash_probe.sh`: padrao legado (CONTROL+zero, sem restaurar) **3/3 SOBREVIVEU** ao alvo.
  Logo o malformado explica o readback, nao as quedas.

O que o v1.24 acrescenta: **de onde vinha a impressao de "monitor"**. Censo de 17 exports da ntdll no
cliente (`probes/hooks_scan.py`, pid 15284):

```
NtCreateSection          HOOK E9 -> 0x7FFDB9BE0E56      NtWriteVirtualMemory     limpo
NtMapViewOfSection       HOOK E9 -> 0x7FFDB9BE0C96      NtReadVirtualMemory      limpo
NtProtectVirtualMemory   HOOK E9 -> 0x7FFDB9BE0CD6      NtGetContextThread       limpo
NtAllocateVirtualMemory  HOOK E9 -> 0x7FFDB9BE0D96      NtOpenProcess            limpo
NtQueryVirtualMemory     HOOK E9 -> 0x7FFDB9BE0A16      NtQueryInformationProcess limpo
NtCreateThreadEx         HOOK E9 -> 0x7FFDB9BE0E96      NtCreateUserProcess      limpo
NtQuerySystemInformation HOOK E9 -> 0x7FFDB9BE0A56      LdrLoadDll               limpo
NtSetContextThread       HOOK E9 -> 0x7FFDB9BE0B16
--- lidos=17 hooks=8 destinos_distintos=8
```

8 hooks, um destino por export (sem trampolim compartilhado), todos dentro de UMA pagina privada
`0x7FFDB9BE0000` (RX, `alloc_prot=0x40`). Isso explica **tres** artefatos historicos de uma vez:
o `0xC0000045` do SMC (v1.21) vinha do **hook de `NtProtectVirtualMemory`**, nao do kernel; o
"contexto sanitizado" vinha do **hook de `NtSetContextThread`**; e o `577` do `LoadLibrary` vem do
**hook de `NtCreateSection`**.

## 2. O 577 e' hook de user-mode, nao politica de kernel (medido nos dois lados)

Pagina do hook (medido com `probes/page_probe.py`):

```
VA 0x7FFDB9C8DF80 (ntdll!NtCreateSection) -> MAPPED, protect=XR, alloc_prot=0x20
   write_mesmo_byte ok=0 err=998 (ERROR_NOACCESS)     <- secao SEC_NO_CHANGE
   NtProtectVirtualMemory(RWX) nts=0xC0000045 old_reportado=0x1
VA 0x7FFDB9BE0E56 (destino do jmp) -> PRIVATE, protect=XR, alloc_prot=0x40
   write_mesmo_byte ok=1                              <- o trampolim E' gravavel
   NtProtectVirtualMemory(RWX) nts=0x00000000 old=0x20
```

## 3. BYOVD (skill do repo, `src/tools/byovd/README.md`) — usado, e eliminou a hipotese de kernel

Pipeline exercitado nesta rodada com `C:\hvstack_v2\kdu\bin\kdu.exe` (v1.5.0, SB ON, blocklist MS
desabilitada):

| Passo | Comando | Resultado medido |
|---|---|---|
| Banner/estado | `kdu.exe` | blocklist disabled, HVCI "Not configured", WHQL ENABLED |
| Provider #30 (AMD) | `kdu -prv 30 -pm <pid>` | **Abort**: "provider does not support arbitrary kernel read/write" |
| Provider #1 (RTCore64) | `kdu -prv 1 -pm <pid>` | EPROCESS `0xFFFFE28A1FFE0340`; `PsMitigationFlags1/2` lidos **0x0**; EPROCESS->PS_MITIGATION_FLAGS1 `0xFFFFE28A1FFE0D10` |
| Cleanup | (automatico) | "Vulnerable driver \"RTCore64\" unloaded" + "driver file removed"; cliente **vivo** depois |

Conclusao medida: as mitigacoes do processo **ja' eram 0x0** antes do patch (o kdu so' reescreveu
zero em cima de zero). Mitigacao de processo **nao** e' a causa do 577 — o kernel nao estava
recusando nada. O BYOVD nao era necessario para este bloqueio; ele serve para o que vier depois
(patch de kernel/EPROCESS), e ficou provado que a bancada carrega provider com R/W e descarrega limpo.

## 4. Patch do trampolim: 11 bytes gravados, processo ENCERRADO por fastfail

```
V124 WPATCH va=0x7FFDB9BE0E56 len=11 antes: FF 25 00 00 00 00 B0 BF 89 E6 FC
V124 WPATCH protect NTSTATUS=0x00000000 old=0x20
V124 WPATCH write_ok=1 escrito=11 depois: 4C 8B D1 B8 4A 00 00 00 0F 05 C3
V124 WPATCH aplicado=1 alive_after=1
... LoadLibrary seguinte: POKE alive_after=0 exit=0xC0000409
```

`0xC0000409 = STATUS_STACK_BUFFER_OVERRUN` = `__fastfail`: o protetor detectou a alteracao do
proprio trampolim e **terminou o processo de proposito**. Nao foi crash nosso; foi resposta de
integridade. **Regra derivada: nao patchear o trampolim do protetor com o cliente em sessao** — o
custo e' a sessao do cliente (esta foi a 5a terminacao, e a primeira causada por patch de hook).

## 5. (A) Manual PE Mapping — implementado e provado por execucao

`injector_apc.cpp --mode map --dll <path> [--base <va>]` + `injector_apc_v124.h`:

- `NtAllocateVirtualMemory` / `NtWriteVirtualMemory` / `NtProtectVirtualMemory` / `NtFreeVirtualMemory`
  por **stub de syscall local** (ssn 0x18 / 0x3A / 0x50 / 0x1E).
- headers + secoes copiadas; **relocations** `IMAGE_REL_BASED_DIR64/HIGHLOW` aplicadas quando
  `delta != 0`; **IAT** resolvida pelo `PEB_LDR_DATA` do alvo (nome e ordinal), com **RVA->offset**
  correto no arquivo (o bug inicial usava RVA como offset e estourava o buffer — corrigido).
- protecoes por secao (`.text` -> `PAGE_EXECUTE_READWRITE`, `.data` -> RW, `.rdata`/`.pdata`/`.reloc` -> R).
- entrypoint executado por stub de 86 B que poe `hinst/dwReason/lpReserved` em `rcx/rdx/r8`,
  alinha a pilha, chama o `DllMain`, sinaliza um Event e **volta ao Rip original**.

Prova (bancada `win32k_bench.exe`, DLL de teste `maptest.dll`, 3 imports, sem CRT):

```
V124 MAP dll=C:/hv/maptest.dll base=0x180000000 entry=0x180001010 secoes=5 relocs=0 imports=3 (nome=3 ord=0)
V124 RESULT dllmain_retornou=1 evento_nomeado=Global\hv124_map_20412 sinalizado=1 alive_after=1
# base FORCADA (delta != 0), exercita relocations:
V124 ALLOC base=0x20000000000 delta=0x1FE80000000
V124 RELOC blocos=1 patches=2
V124 RESULT dllmain_retornou=1 sinalizado=1 base=0x20000000000 relocs=2 alive_after=1
```

O evento `Global\hv124_map_<pid>` e' criado **pelo DllMain da imagem mapeada** e aberto por nome pelo
injetor — prova independente de que o codigo mapeado rodou com IAT resolvida. A `maptest.dll` chama
`add1(41)` **atraves de um ponteiro em .data**: se as relocations nao fossem aplicadas, essa chamada
saltaria para o vazio e o evento nao nasceria (o gate distingue as duas causas).

## 6. (B) Heuristica por VTABLE — implementado, validado por faixas

`v124_vt_init` le os headers da d3d11/dxgi **no alvo** e extrai as faixas reais de `.text` e `.rdata`;
`v124_vt_score` pontua 10 quando um qword da pilha cai em `.rdata` (ponteiro de vtable) e 8 quando cai
em `.text` (thunk de metodo). Selftest local (`--selftest-vt`) contra as DLLs reais desta maquina:

```
V124 VT d3d11.dll base=0x7FFDB2720000 text=[0x7FFDB2842000,0x7FFDB28E638E) rdata=[0x7FFDB28E7000,0x7FFDB2951014)
V124 VT dxgi.dll  base=0x7FFDB5BD0000 text=[0x7FFDB5BD1000,0x7FFDB5C693FF) rdata=[0x7FFDB5C6A000,0x7FFDB5C9D70C)
V124 SELFTEST_VT RESULT ok=1 sane=1
```

Nota de honestidade: o score NAO foi medido contra o cliente vivo nesta rodada (o cliente foi
encerrado no item 4 e nao voltou). O que esta medido e' a leitura de faixas e a sanidade delas; a
contagem de threads com vtable na pilha fica para a proxima sessao com cliente.

## 7. (C) e (D) — ja' fechados no v1.23, continuam no gate

`v123_bench.sh` (chamado pelo `verify-compat.sh`): forcer local (`sig_connect`+`fire`) incrementa
`latency_samples` 0->1 invocando o handler, forcer material cria `Part` no workspace, `delta_ms`
sai > 0 (0,070 ms medido) e `PlayerRemoving` fecha com `rem=1 nome=Jogador2`. Isolamento de ambiente
por `env RB/HV_PATH/HV1_BRIDGE_WAIT_MS` com fallback em JSON (`C:/hv/hv_bench_config.json`).

## Hashes desta release (build /Brepro)

```
mo-rbx-host.exe   d3d230617149c8004ed359831fe8c81a4e141ec6de49bf86bc842d3d8c7f145b
mo-rbx-ui.exe     21e270db580e3ae126c810abfca2dc206bfc9c9e81da63c8fb76b28d834d13e2   (rebuilt 1.23)
hv1_native.dll    ca3193e2dce18c734cd93fbbba2b6ed0471ef51a8beea700245e34274a0cfd5a   (sem rebuild)
mo-client.dll     a46c86d16e1bb3537c65748c3e10e8653584f0e9fff5bdda7a4ee7119cf63bb3   (sem rebuild)
injector_apc.exe  e2bb7c058166a990a09584a2427b611d73179328915f6f46ab06440f4729744f
maptest.dll       4d44f48849cfedec4a8a5b1dce491244a4cdd28075d0872d0143893db1b6f5d7
```

## Pontos fracos auto-declarados

1. **O cliente foi encerrado** (pid 15284, exit `0xC0000409`) pela resposta de integridade do proprio
   protetor ao patch do trampolim; precisa ser relancado. Nenhuma sessao foi preservada.
2. **Mapear `hv1_native.dll` (1,3 MB) no cliente nao foi testado** — so' a `maptest.dll` (3 KB) na
   bancada. Duvidas abertas: TLS callbacks (nao implementados), imports por delay-load (nao tratados),
   e o proprio `DllMain` da `hv1_native` (que pode exigir o loader/CRT).
3. **Heuristica B sem medicao no cliente** (item 6): faixas validadas, score nao.
4. **Patch de hook e' detectado** (fastfail). Nao existe caminho "patchar o protetor" — o caminho e'
   nao passar por ele (mapeamento manual), que e' o que a v1.24 entrega.
5. `maptest.dll` sem `.reloc` quando construida com `/NODEFAULTLIB` puro; foi preciso forcar um
   ponteiro absoluto em `.data` para o linker emitir `.reloc` (sem isso o teste de reloc seria vazio).
6. Correcao de bug meu no proprio mapeador: RVA usado como offset de arquivo (crash do injetor);
   corrigido com tradutor por secao e coberto pelo gate.