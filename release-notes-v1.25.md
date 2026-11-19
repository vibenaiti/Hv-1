# HV-1 v1.25 — "Dispatch hook-aware medido; mapear no cliente vivo ainda derruba o cliente"

Data: 2026-11-18 · Base: v1.24 · `v123_bench.sh`: **25 checks / 0 fail** · host `HV-2 1.25`.

Pedido: (1) dispatch de syscalls hook-aware, (2) mapear a `hv1_native.dll` real com TLS/delay-load,
(3) `--score-only` no cliente vivo, (4) corrigir o bug de RVA, (5) gate v1.25.

Estado: (1) **feito e medido no cliente**, (3) **feito e medido no cliente**, (4) **ja' corrigido no
v1.24 + log por patch agora**, (5) **feito**. (2) **mapeamento da maptest.dll na bancada 6/6 OK; no
cliente vivo a tentativa derrubou o processo com `0xC0000005`** — a `hv1_native.dll` nao foi mapeada.

## 1. Hook-aware: censo e stub local (medido no cliente vivo)

`V125 HOOK_DETECT` roda antes de qualquer injecao, funcao por funcao, e o injetor **nunca** chama a
ntdll do alvo (usa `mov r10,rcx; mov eax,ssn; syscall; ret` local):

```
V125 HOOK_DETECT: NtAllocateVirtualMemory HOOKED (E9) -> Using Local Stub (SSN 0x18) dst=0x7FFDB9BE0D96
V125 HOOK_DETECT: NtWriteVirtualMemory limpo (4C 8B D1 B8) SSN 0x3A (fonte ntdll.dll) -> stub local
V125 HOOK_DETECT: NtProtectVirtualMemory HOOKED (E9) -> Using Local Stub (SSN 0x50) dst=0x7FFDB9BE0CD6
V125 HOOK_DETECT: NtSetContextThread HOOKED (E9) -> Using Local Stub (SSN 0x18D) dst=0x7FFDB9BE0B16
V125 HOOK_DETECT: NtQueueApcThread limpo (4C 8B D1 B8) SSN 0x45 (fonte ntdll.dll) -> stub local
V125 HOOK_DETECT RESUMO hooks=3 limpos=2 (de 5 criticos) ntdll=0x7FFDB9BF0000
```

Na bancada o mesmo codigo ve **0 hooks / 5 limpos** -> o detector discrimina (asserção do gate).

**Validacao de SSN por efeito** (nao por tabela): chama o stub local de `NtSetEvent` e confere que o
evento fica sinalizado — se o numero estivesse errado, o objeto nao mudaria:

```
V125 SSN_CHECK NtSetEvent ssn=0xE stub_nts=0x00000000 evento_sinalizado=1 ok=1
V125 SSN_CHECK KUSER_SHARED_DATA+0x300=0x989680 (TickCountMultiplier medido; NAO ha tabela de SSN aqui)
```

Premissa da spec refutada: a `KUSER_SHARED_DATA` nao publica tabela de SSN; o valor lido no offset
0x300 e' `0x989680` (TickCountMultiplier). Alem disso, **`NtQuerySystemTime` esta' hookado em TODOS os
processos desta maquina** (medido: `notepad.exe` -> `HOOK E9`, e tambem no nosso proprio processo),
entao ele nao serve como referencia de "stub limpo" — a validacao tem de ser por efeito.

## 2. `--score-only`: medido no cliente vivo

```
V125 SCORE modules=113 vt_ok=1
V125 SCORE RESUMO threads=113 com_score=0 score10=0
```

113 threads varridas, **0 com ponteiro de vtable na pilha**: o cliente estava sem frame D3D (menu/
carregando). A heuristica (faixas `.text`/`.rdata` medidas em d3d11/dxgi, validada por
`--selftest-vt`) roda, mas nao ha' o que pontuar nesse estado. `score=10` **nao foi observado**.

## 3. Mapeador (v1.24) + TLS/delay-load (v1.25)

- `V124 RELOC rva=... target_va=... patch=...` por patch (pedido 4): o bug de RVA-como-offset do v1.24
  nao existia mais (corrigido com tradutor por secao), e agora cada patch e' logado.
- **TLS callbacks**: `IMAGE_DIRECTORY_ENTRY_TLS` parseado, callbacks lidos do alvo (ja' com relocs) e
  chamados ANTES do `DllMain` por um stub proprio (`V125 EXEC_STUB tls=N`). `maptest.dll` nao tem TLS
  (`V124 TLS ... callbacks=0`), entao o caminho nao foi exercitado por execucao — so' o parse.
- **Delay-load**: `IMAGE_DIRECTORY_ENTRY_DELAY_IMPORT` implementado (RVA-based e VA-based). A
  `hv1_native.dll` **nao tem** delay import (dumpbin: `0 [0] RVA of Delay Import Directory`), logo o
  caminho nao foi exercitado por execucao.
- `hv1_native.dll`: **sem TLS**, 4 exports (`HvNativeDm`, `HvNativeExec`, `HvNativeHookOk`, ...), 1,3 MB,
  imports so' de DLLs de sistema. Ela **nao** cria `Global\hv125_native_init_<pid>` — a premissa da
  spec sobre o DllMain dela e' falsa (o DllMain dela faz o init da ponte, nao um evento de prova).

## 4. O que quebrou: mapear no CLIENTE VIVO

```
V124 MAP dll=C:/hv/maptest.dll base=0x180000000 entry=0x180001010 secoes=5 relocs=0 imports=3
V124 RESULT dllmain_retornou=0 evento_nomeado=Global\hv124_map_19156 sinalizado=0 alive_after=0 exit=0xC0000005
```

`0xC0000005` (access violation) — o cliente morreu **durante** a execucao do entry mapeado. Na bancada
o MESMO binario e o MESMO codigo passaram **6/6** (duas bases, com e sem relocs). Diferencas que
explicam o cliente e nao a bancada (nao isoladas nesta rodada):

1. a thread escolhida no cliente estava em `NtWaitForMultipleObjects` (worker do render/login), nao num
   pump de mensagens como na bancada — DllMain chamando `CreateEventA` nesse contexto pode tocar o
   loader lock de um worker que ja' o detem;
2. a imagem mapeada e' executada com a ntdll do cliente **hookada em 8 stubs**; qualquer chamada
   nossa que entre por um caminho hookado (kernel32 -> kernelbase -> ntdll) passa pelo trampolim do
   protetor, e o protetor pode nao gostar de um chamador fora de modulo registrado;
3. `TEB->ThreadLocalStoragePointer` nao foi preparado para a imagem nova (nao ha' TLS nela, mas o
   `DllMain` recebe `hinst` de uma imagem que o loader nao conhece).

Nao vou repetir a tentativa no cliente sem um destes dois: (a) mapear num **segundo** cliente/place
descartavel, ou (b) preparar o contexto (thread de pump + `TlsAlloc`/loader entry minimo).

## 5. Gate v1.25 (25 assercoes, todas com numero)

```
== 7. v1.24: manual PE mapping (DLL sem assinatura, sem loader) ==
V123BENCH PASS map: DllMain executou (1)
V123BENCH PASS map: evento criado pela DLL mapeada (1)
V123BENCH PASS map: IAT resolvida pelo PEB do alvo (3)
V123BENCH PASS map: relocations aplicadas (delta != 0) (sim)
V123BENCH PASS map: DllMain via ponteiro realocado (1)
== 8. v1.25: hook-aware dispatch + SSN validada + score-only (bancada) ==
V125 HOOK_DETECT RESUMO hooks=0 limpos=5 (de 5 criticos)
V125 SSN_CHECK NtSetEvent ssn=0xE evento_sinalizado=1 ok=1
V123BENCH PASS hook-aware: censo roda e conta os 5 criticos (sim)
V123BENCH PASS SSN validada por efeito (NtSetEvent) (1)
V123BENCH PASS score-only percorre as threads (sim)
V123BENCH RESULT checks=25 pass=25 fail=0
```

## Hashes desta release (build /Brepro)

```
mo-rbx-host.exe   cff9e94c90c12b9bfe662b5441fb603f2e9149dec97e9a9e9182ecd451012ae6
mo-rbx-ui.exe     21e270db580e3ae126c810abfca2dc206bfc9c9e81da63c8fb76b28d834d13e2   (sem rebuild)
hv1_native.dll    ca3193e2dce18c734cd93fbbba2b6ed0471ef51a8beea700245e34274a0cfd5a   (sem rebuild)
mo-client.dll     a46c86d16e1bb3537c65748c3e10e8653584f0e9fff5bdda7a4ee7119cf63bb3   (sem rebuild)
injector_apc.exe  64fe073d8f90291dacc0b4d7bc0fc1f9c35c7adc5ea7ae22c9dc5c217d2d02f3
maptest.dll       4d44f48849cfedec4a8a5b1dce491244a4cdd28075d0872d0143893db1b6f5d7
```

## Pontos fracos auto-declarados

1. **hv1_native.dll NAO foi mapeada**: a tentativa no cliente (com a maptest, nao com ela) derrubou o
   processo; a maptest no cliente e' o pre-requisito e falhou 1/1. Bancada: 6/6.
2. **Duas terminacoes de cliente nesta sessao**: `0xC0000409` (patch de hook, v1.24) e `0xC0000005`
   (mapeamento, v1.25). A UI nao apareceu; `tasklist /M` nao mostra `hv1_native.dll` em cliente algum.
3. **TLS e delay-load implementados mas nao exercitados por execucao** (maptest nao tem TLS/delay;
   hv1_native nao tem delay-load e nao foi mapeada).
4. **score 10/10 nao observado** (cliente sem frame D3D: 0/113 threads com vtable na pilha).
5. **`--score-only` no cliente exige cliente vivo**: o gate cobre a bancada (0 hooks); a medicao no
   cliente e' manual e morre junto com ele.
6. Premissas da spec refutadas por medicao: (a) KUSER_SHARED_DATA como fonte de SSN; (b) DllMain da
   hv1_native criando `Global\hv125_native_init_<pid>`; (c) `verify-prod.sh` "com o cliente em jogo" —
   o gate continua skipando os 3 checks de canal quando o DataModel nao esta' legivel (menu/loading).