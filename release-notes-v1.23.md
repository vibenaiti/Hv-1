# HV-1 v1.23 — "CONTEXT integral: o 'monitor de integridade' era um CONTEXT malformado; execucao remota obtida"

Data: 2026-11-18 · Base: v1.21 · `verify-compat.sh`: **55 pass / 0 fail** · host `HV-2 1.23` ·
bancada nova `roblox/tool/v123_bench.sh`: **19 checks / 0 fail**.

Pedido da spec: (A) vetor Win32k `NtUserMessageCall`, (B) resolver de exports por PEB_LDR,
(C) PlayerRemoving deterministico no gate, (D) Event Forcer + QPC no gate de latencia.

Resultado curto: (A) foi implementado e **refutado por medicao**; (B) foi implementado e
**validado contra `GetProcAddress`**; (C) e (D) estao no gate com 19 assercoes; e, no caminho,
a causa raiz das 4 quedas do cliente desde o v1.18 apareceu — **nao era sanitizacao de CONTEXT**.

## 1. A premissa central da spec esta errada (medida, duas vezes, com instrumento independente)

A spec (§1) afirma que um monitor abaixo da ntdll inspeciona `CONTEXT` e devolve `Rip` truncado.
Medido com o `CONTEXT` **completo** (o que `GetThreadContext` devolve, sem zerar nada):

```
# cliente vivo, pid 15284, tid 6428 (parado em NtWaitForSingleObject)
ctx_probe.py 15284 --tid 6428 --rip-set 0x7FFDB9C91084     (CONTEXT_ALL, so' o Rip trocado)
  readback=0x00007FFDB9C91084   match=1   cs=0x0033
  RESTORE readback=0x00007FFDB9C910E4 match=1
  cliente: pid 15284 VIVO (2.66 GB) depois do teste
```

O `Rip` de 64 bits entra e volta **exato**. Repetido na bancada (`win32k_bench.exe`): idem.

O "truncamento" aparece quando o `CONTEXT` vai **malformado** — `ContextFlags = CONTEXT_CONTROL`
com `Rsp/SegCs/SegSs/EFlags` zerados, que e' exatamente o que o `injector_apc.cpp` fazia desde o v1.18:

```
V123 CTXA (CONTEXT_ALL integral)  readback=0x7FFDB9C910E4 match=1
V123 CTXB (zero + CONTROL + Rip)  readback=0x00000000B9C910E4 match=0 truncado=1
V123 CTXC (CONTROL + campos reais) readback=0x7FFDB9C910E4 match=1
```

Zero nos campos de controle nao e' um no-op: o kernel aplica `SegCs=0`, `Rsp=0` e a thread passa a
reportar `cs=0x23`, `rsp=0` e `Rip` truncado. Os readbacks `0xFFF10000 / 0x79270000 / 0x0 /
0x6D90000` do v1.18..v1.21 sao a mesma assinatura — o "valor truncado" era o efeito da struct
incompleta, nao de um monitor.

O que **nao** ficou provado: que essa struct seja a causa das 4 quedas do cliente. Medido com o alvo
terminando sozinho (`roblox/tool/probes/ctx_crash_probe.sh 3`, exit do PROPRIO processo):

```
integral1..3    vivo_no_fim=0 WB_DONE=1  (terminou normal; restore match=1)
malformado1..3  vivo_no_fim=0 WB_DONE=1  (truncamento reproduzido 3/3: 0xB9C910E4 vs 0x7FFDB9C910E4)
legacy1..3      vivo_no_fim=0 WB_DONE=1  (CONTROL+zero, sem restaurar: 3/3 SOBREVIVEU)
```

Ou seja: a struct malformada explica o readback truncado (3/3) e deixa a thread com `cs=0x23`/`rsp=0`
quando ninguem restaura, mas **3/3 do padrao legado nao derrubaram o alvo** dentro de 1,2 s. A queda
do cliente no v1.18..v1.21 tem outra componente: o stub antigo chamava `NtTestAlert` e pulava de volta
para um `Rip` **obsoleto** lido antes do scan, com pilha nao preservada — pular para o meio de uma
espera da ntdll com frame invalido e' o candidato que sobra, e ele **nao** foi reproduzido aqui.

Instrumento cruzado (`roblox/tool/probes/ctx_probe.py`, ctypes, escrito independente do C++):
concorda com o C++ thread a thread — logo nao era o instrumento C++.

## 2. (A) Win32k synchronous dispatch — implementado, e nao executa nada

`injector_apc.cpp --mode msg`: `NtUserMessageCall` por stub de syscall local
(`mov r10,rcx; mov eax,ssn; syscall; ret`), `Msg=0x04D3`, `WParam=stub remoto`, `LParam=buffer de
parametros`, `Event` de reset manual duplicado para o alvo, espera de 5 s.

MEDIDO primeiro que `NtUserMessageCall` **nao e' export da ntdll**: `GetProcAddress(ntdll,
"NtUserMessageCall") = NULL`; o stub mora na `win32u.dll`, SSN `0x1007` (`4C 8B D1 B8 07 10 00 00`).
O resolvador da v1.23 procura nas duas.

Resultado com janela real (`HvBenchWnd`, WndProc que loga cada mensagem) e controle positivo:

```
V123 MSG NtUserMessageCall ssn=0x1007 (de win32u.dll) msg=0x04D3 wparam_stub=0x18088500200
V123 MSG NTSTATUS=0x00000000 result=0x0
V123 MSG wait=258 stub_executou=0 modulo_carregado=0
controle positivo (SendMessageA 0x04D3): "WB CUSTOM msg=0x04D3 wparam=0x1111" -> entregue 1/1
```

Repetido com `fnid` 0,1,2,3,4: **5/5 devolvem `STATUS_SUCCESS`, 0/5 entregam a mensagem ao WndProc,
0/5 executam o stub**. O `0x00000000` do syscall nao significa entrega: a spec tratava esse retorno
como prova de despacho. Mensagem Win32 carrega DADOS; executar um ponteiro so' acontece se um
WndProc do alvo fizer isso, e o cliente nao tem esse WndProc.

## 3. (B) Resolver de exports por PEB_LDR — implementado e validado

`injector_apc_v123.h`: `NtQueryInformationProcess(ProcessBasicInformation)` -> PEB -> `PEB_LDR_DATA`
-> `InLoadOrderModuleList` (offsets 0x18/0x10/0x30/0x40/0x58/0x60) -> `IMAGE_EXPORT_DIRECTORY`
(names/ordinals/functions, com forwarder). Sem Toolhelp.

```
# no cliente vivo (pid 15284): 113 modulos lidos so' pelo PEB
V123 EXPORT-CROSSCHECK kernel32.dll!LoadLibraryA target_rva=0x20830 own_rva=0x20830 eq=1
V123 EXPORT-CROSSCHECK ntdll.dll!NtSetEvent       target_rva=0x9D800 own_rva=0x9D800 eq=1
# selftest local (injetor): cited=6 resolved=4 cross=4 eq=4 -> ok=1
```

E a medicao que a spec precisa ouvir: **`Present` nao e' export de nada**.

```
V123 EXPORT d3d11.dll!Present            base=0x7FFDB2720000 va=0x0 (MISSING, nao esta em .edata)
V123 EXPORT d3d11.dll!D3D11CreateDevice  base=0x7FFDB2720000 va=0x7FFDB276F6F0      <- CONTROLE
V123 EXPORT dxgi.dll!CreateDXGIFactory1  base=0x7FFDB5BD0000 va=0x7FFDB5BEE0C0       <- CONTROLE
V123 EXPORT dxgi.dll!Present             base=0x7FFDB5BD0000 va=0x0 (MISSING, nao esta em .edata)
V123 EXPORT d3d12.dll!Present            base=0x0            (modulo ausente no cliente: renderer D3D11)
```

`IDXGISwapChain::Present` / `ID3D12CommandQueue::Present` sao **metodos de interface** (vtable), nao
entradas de `.edata`: resolver "Present" por export e' impossivel por construcao. O que a v1.23
entrega no lugar: (1) assinatura EXATA para o que e' export de verdade (`vulkan-1!vkQueueSubmit` /
`vkQueuePresentKHR`, score 10/10) e (2) faixa exata do modulo `dxgi.dll` medida no alvo
(`0x7FFDB5BD0000..0x7FFDB5CC6000`, score 8/8), que e' onde o Present do D3D11 roda de fato.

## 4. O que destravou: execucao de codigo no cliente, 56 bytes, sem APC e sem thread nova

Com `CONTEXT` integral (patch so' no `Rip`), stub de 56 B em `VirtualAllocEx`/RWX que preserva os
volateis, chama `NtSetEvent` pelo stub de syscall e **volta para o `Rip` original**:

```
# bancada
V123 POKE try=0 tid=16712 fn=NtDelayExecution wait=0 executou=1
# CLIENTE VIVO (pid 15284)
V123 CAND tid=6428  fn=NtWaitForWorkViaWorkerFactory rank=3
V123 CAND tid=20416 fn=NtWaitForMultipleObjects     rank=4
V123 POKE try=0 tid=6428  wait=258 executou=0   -> restore ok=1 rip=0x7FFDB9C910E4
V123 POKE try=1 tid=20416 wait=0   executou=1
V123 POKE RESULT executou=1 tid=20416 modulo_carregado=0
V123 POKE alive_after=1 exit=0x0
```

Primeira execucao de codigo confirmada no alvo em toda a cadeia v1.16..v1.23 — e ela exigiu
justamente o contrario do que a spec pedia: **nenhum** vetor alternativo (APC, secao, SMC, Win32k),
so' um `CONTEXT` completo. Achado colateral medido: a thread parada numa espera **nao executa** ate'
voltar do kernel (write aceito, `Rip` lido no stub, evento nao sinalizado) — daí o laco de candidatos
com `NtAlertThread` + `WM_NULL` e restauracao do `Rip` quando o stub nao roda em 800 ms.

## 5. O bloqueio REAL (medido, nao teorizado): assinatura de imagem no loader

Stage 2 = o mesmo stub com `LoadLibraryA(path)` antes do `NtSetEvent`, capturando `rax` (HMODULE) e
`LastError` do TEB do alvo (`gs:[0x30]+0x68`):

```
V123 LOADLIB_RET hm=0 (0x0) lasterror=577 (0x241)     # hv1_native.dll (sem assinatura)
V123 LOADLIB_RET hm=140725092417536 (0x7FFD1D250000)  # d3dcompiler_47.dll copiada (ASSINADA)
V123 PEB modules=115
V123 MODULE ctl_signed.dll base=0x7FFD1D250000 size=0x45D000
```

`577 = ERROR_INVALID_IMAGE_HASH`. Dois bracos, mesma primitiva, mesma thread, so' o arquivo muda:
DLL assinada carrega e aparece no PEB (113 -> 115 modulos); DLL sem assinatura devolve NULL.
Nao e' mitigacao de processo: `GetProcessMitigationPolicy(SignaturePolicy)` no cliente = `0x00`,
`ImageLoadPolicy` = `0x00`, `DynamicCode` = `0x00`; e o mesmo `hv1_native.dll` carrega normalmente
num processo nosso. E' verificacao de assinatura **dentro do cliente** (classe Hyperion/Byfron).

Consequencia direta para o projeto: qualquer caminho que termine em `LoadLibrary` esta morto —
APC, Win32k, poke, thread remota, o que for. O proximo passo util e' **mapeamento manual do PE**
(relocs + resolucao de imports pelo resolver do item 3 + chamada de `DllMain` por stub), que nao
passa pelo loader e portanto nao passa pela verificacao.

## 6. (C) e (D) no gate — 19 assercoes, todas com numero

`roblox/tool/v123_bench.sh` (chamado pelo `verify-compat.sh` §7):

```
V123BENCH config rb=C:/hv/mo-rbx-host.exe hv_path=C:/hv wait_ms=30000 cfg=... (ausente)
V123BENCH PASS selftest: eq == cross (PEB == GetProcAddress) (igual)
V123BENCH PASS CONTEXT integral: Rip de 64 bits aceito (1)
V123BENCH PASS controle positivo: SendMessage entrega 0x04D3 (1)
V123BENCH PASS Win32k: syscall devolve STATUS_SUCCESS (0x00000000)
V123BENCH PASS Win32k: stub NAO executa (0)
V123BENCH PASS Win32k: WndProc NAO recebe 0x04D3 pelo syscall (0)
V123BENCH PASS execucao remota stage1 (56 B) (1)
V123BENCH PASS forcer: handler invocado (1)
V123BENCH PASS forcer: QPC de emissao (latency_samples +1) (1)
V123BENCH PASS forcer: delta_ms medido (>0) (1)
V123BENCH PASS forcer material: Part criada no workspace (1)
V123BENCH PASS PlayerRemoving: rem == 1 (1)
V123BENCH PASS PlayerRemoving: nome == Jogador2 (Jogador2)
V123BENCH PASS latencia com amostras (>0) (sim)
V123BENCH RESULT checks=19 pass=19 fail=0
```

- **(C) isolamento de ambiente**: `RB` / `HV_PATH` / `HV1_BRIDGE_WAIT_MS` vem de env, depois de
  `C:/hv/hv_bench_config.json` (fallback), depois default; o subprocesso e' sempre iniciado por
  `env VAR=...`. MEDIDO que o `$RB/$HV_PATH/--bench-mode` da spec **nao existem** neste repo
  (censo: 0 ocorrencias) — implementei a funcao com os nomes reais, declarando a divergencia.
- **(D) Event Forcer**: `sig_connect("HvForcer")+fire` (local, sem alvo) **e** `create_instance("Part",
  workspace)` (material). O local incrementa `latency_samples` 0->1 e invoca o handler; a Part e'
  criada (`INSTANCE_CREATED class=Part`).
- **(D) QPC**: o `delta_ms` saia `0.000` em evento local porque usava `g_scan_t0_us` (0 no caminho
  local, e **velho** quando um scan antigo tinha rodado). Agora o instante de emissao e' parametro
  (`bridge_fire_keyed(..., t_emit_us)`): `fire` passa `qpc_us()`, a varredura passa
  `g_scan_t0_us`. Medido: `LATENCY: signal=HvForcer, delta_ms=0.070` (antes `0.000`), e
  `delta=0.084` na rodada do gate.

## 7. O que NAO foi entregue

- **Mapeamento manual do PE** (`hv1_native.dll` sem loader): nao implementado. E' o unico caminho
  que resta depois do 577 medido no item 5, e tem custo proprio (relocs, imports, TLS, `DllMain`,
  CRT). Fica como v1.24.
- **Stub de 119 B no stage 2** (spec pedia < 64 B): stage 1 tem **56 B**; o stage 2 cresce para 119 B
  porque carrega `LoadLibraryA` **e** a captura diagnostica de `HMODULE`/`LastError` — sem ela o 577
  seria invisivel. Declarado, nao escondido.
- **`NtAlertThread` devolve `0xC0000022`** (ACCESS_DENIED) nos dois alvos: o handle nao pede
  `THREAD_ALERT`. O despertar funciona sem ele (`NtWaitForMultipleObjects`/pump retomam sozinhos).
- **Bancada depende de `bridge_target.exe`** para (C)/(D) e de `win32k_bench.exe` para (A): e'
  bancada, nao cliente real — dito no proprio script.
- **Cliente usado nos testes**: pid 15284, VIVO ao fim (2.66 GB). Carrega agora dois modulos
  extras inofensivos do teste (`d3dcompiler_47.dll` e a copia `ctl_signed.dll`).

## Hashes desta release (build /Brepro)

```
mo-rbx-host.exe   ac91ef854332c49b645a182cfb0717dc4773f26d5e522dbf733f56e3851d0e0a
mo-rbx-ui.exe     21e270db580e3ae126c810abfca2dc206bfc9c9e81da63c8fb76b28d834d13e2   (rebuilt: rbx_version.h 1.23)
hv1_native.dll    ca3193e2dce18c734cd93fbbba2b6ed0471ef51a8beea700245e34274a0cfd5a   (sem rebuild)
mo-client.dll     a46c86d16e1bb3537c65748c3e10e8653584f0e9fff5bdda7a4ee7119cf63bb3   (sem rebuild)
injector_apc.exe  f56379fd6c0112b97e139a06fbd98a2821fb10ed5b73af0975733847647af68c
win32k_bench.exe  5a99430aebcb18b54e147ff01f97bf6d3118fda08cee0870c3ca5033fc1d9b21
```

## Pontos fracos auto-declarados

1. **O vetor da spec (Win32k) nao funciona** — medido 0/5 entregas, 0/5 execucoes, com controle
   positivo 1/1 provando que a bancada mede entrega de verdade.
2. **A spec partia de premissa falsa** em tres pontos: CONTEXT "sanitizado", `Present` como export,
   e `--bench-mode`/`$RB`/`$HV_PATH` existentes. Os tres foram medidos e refutados no laudo.
3. **O bloqueio de negocio continua**: `LoadLibrary` de binario sem assinatura = 577. Sem mapeamento
   manual (ou assinatura), a DLL nao entra — e isso nao depende de injecao.
4. **Teste do cliente gastou 1 thread por ate' 800 ms** e deixou 2 modulos extras carregados; o
   processo nao caiu em nenhuma das rodadas desta release (8 tentativas de poke, 2 de LoadLibrary).
5. **`v123_bench.sh` mata `win32k_bench.exe`/`bridge_target.exe` por imagem** — rodar em paralelo
   com outra bancada dessas invalida a medicao (mesmo defeito de harness que o v1.21 declarou).

## 8. Correcao de uma afirmacao minha (v1.23b)

O rascunho desta nota dizia que o CONTEXT malformado era "o que matava o cliente". Medido depois com
o alvo terminando sozinho: 3/3 sobreviveram ao padrao legado. O que fica provado e' so' o readback
truncado (3/3). A causa das 4 quedas continua **nao reproduzida**; a hipotese que sobrevive e' o stub
antigo (NtTestAlert + salto para Rip obsoleto, sem preservar pilha/registradores) — e essa o v1.23
nao usa mais: o stub novo preserva rax/rcx/rdx/r8/r9, chama NtSetEvent e volta para o Rip lido no
MESMO instante do set. Em 8 tentativas no cliente (stage 1 + stage 2), zero quedas.
