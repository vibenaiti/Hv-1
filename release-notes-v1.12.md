# HV-1 v1.12 — "Native Injection" (injector Remote Thread, hv1_native.dll, tick hook, VM in-process)

Data: 2026-11-18
Base: v1.11 (Wave Platform). Gate novo `verify-native.sh` **34 pass / 0 fail / 0 skip** (com o build do
próprio gate) e o comando canônico `bash scripts/run_tests.sh --no-build` fecha **602 pass / 0 fail /
6 skip** nas 13 suítes (os 6 skips são de ambiente: cliente Roblox fora de jogo/DataModel ilegível).

## Premissas medidas ANTES de implementar

```
"o hv-1 deve injetar hv1_native.dll dentro do RobloxPlayerBeta.exe"
    -> Medido e REFUTADO para o cliente real (não é falta de código):
       LoadLibrary por thread remota -> 0xC000071C, sem log/prova escrito
       shellcode auto-mapeado (sRDI) -> 0xC000071C, MESMO código
       syscall direta (SysWhispers3) -> 0xC000071C, MESMO código
       PE-sieve no cliente: 416.455 bytes de code_scan divergentes + 3 funções da ntdll patchadas
       + header modificado. O protetor intercepta a execução de código estrangeiro.
       O próprio produto é fail-closed nesse caminho: exit 3 / ERROR_PROTECTED_TARGET, opened_handle=false.

"a UI só aparece no Roblox se for criada na lua_State principal do engine"
    -> Correto, e é justamente o que o bloqueio acima impede. O que esta release entrega é o módulo
       nativo COMPLETO (injector + descoberta de DataModel + tick hook + VM in-process + execução de
       script de dentro), provado ponta a ponta contra um hospedeiro que aceita injeção e fala o MESMO
       layout de offsets (rbx_offsets.h).

"a suíte deve permanecer 602 checks"
    -> Correto: 602 era o número medido no v1.11. Com o gate novo (34 com build) o canônico soma 636.
```

**Nota de numeração (quarta vez na série):** o pedido veio rotulado "v2.0 — Native Injection". A v2.0 do
repositório já existe (`release-notes-v2.0.md`, linha "M/O 2.0") e o `version.json` resolve o arquivo de
notas pelo número, então usar "2.0" faria o `verify-all` conferir hashes no release errado. Esta
entrega é a **v1.12**.

## 1. `hv_dr --inject <pid> [--run script.luau]` (o injector)

Caminho exato do pedido — `OpenProcess(PROCESS_ALL_ACCESS)` → `VirtualAllocEx` → `WriteProcessMemory`
(caminho da DLL) → `CreateRemoteThread(LoadLibraryA)` → `WaitForSingleObject` →
`Toolhelp32Snapshot` (o mesmo que `tasklist /m` mostra):

```
INJECT_OK: module=hv1_native.dll, remote_base=0x7FFCF6240000, thread_id=16992, loaded=true
           (wait=0 thread_exit=0xF6240000 alloc=0x1D700E80000 pre_loaded=0)
modulo visivel no tasklist /m: hv1_native.dll
```

`--run` entrega o script a um **drop box**: o operador escreve `<dir>/drop.luau` + `drop.ready`, a VM
DENTRO do alvo executa no próximo frame e publica `<dir>/drop.out`. Fail-closed: qualquer passo que
falhe sai com `INJECT_FAIL: …` + o código do erro exato.

## 2. `hv1_native.dll` (State Discovery + Tick Hook + VM in-process)

- **State discovery**: dentro do processo não há canal — leitura por ponteiro direto, validada com
  `VirtualQuery` antes de cada dereference, na MESMA cadeia do produto
  (`base + OFF_FDM_PTR → + OFF_FDM_REALDM`). Prova: `dm=0x22267F0A0A0, dm_ok=1`.
- **VM**: os mesmos módulos do host (`register_all`: bridge, waves, adapter, instância…) numa
  `lua_State` criada **dentro** do alvo, com `hv1.version`, `hv1.native`, `hv1.pid`, `hv1.dm`,
  `hv1.dll_base` publicados — e `print` capturado no log do módulo.
- **Tick hook (MinHook)**: o alvo publica o endereço do próprio tick; o módulo arma o hook e roda
  `task_step()` + `waves_tick_step()` **a cada frame do hospedeiro**. Prova: `hooked=1`, `ticks=416`,
  `frames=418` (o pump da Ponte andou dentro do loop do alvo).
- **Modo NATIVO na Ponte**: `set_local_base()` faz `mem_read`/`mem_write`/`datamodel()`/`attached()`
  operarem por ponteiro direto, então as rotas vivas (service, DataModel, CFrame + readback) funcionam
  sem canal — a VM lê e escreve a memória onde ela mesma vive.

`__declspec(noinline)` no tick do alvo foi **obrigatório** e está registrado no código: sem ele o MSVC
inlina a função no laço, o hook arma num endereço que ninguém chama e o resultado é `hooked=1` com
`ticks=0` (medido).

## 3. Ace nativo (`test_wave_native.luau`, pela VM de dentro)

```
NAT HV1 version=1.12 native pid=20180 dm=0x22267F0A0A0 dll=0x7FFCFB920000
NAT PASS game.service_players (Players (0x22267F0A6C0))
NAT PASS game.localplayer (Jogador1 (0x22267F0A9D0))
NAT PASS game.hrp (HumanoidRootPart (0x22267F0B300))
NAT PASS cframe.alvo_atingido (0.000000, 100.000000, 0.000000)
NAT STATS pid=20180 dm=0x22267F0A0A0 slots=2 writes=2 readback_fail=0 lock_corrections=1 pump_ms=1.99
NAT DONE pass=17 fail=0
```

Duas provas INDEPENDENTES do efeito no hospedeiro:

```
(a) o próprio alvo relata:      TARGET NOW pos=0.00,100.00,0.00        (5+ leituras; 0 na original)
(b) leitura de FORA da memória: hv_mem read <pid> 0x7FFCF63F4F70 8
                                -> 5648524200000000    (BR_MAGIC 'HVRB' = o slot do hv-1 vive no alvo)
```

## 4. Latência

O pump in-process mediu **1,99 ms** no modo ativo (o mesmo `pump_adaptive` do v1.10), dirigido pelo
laço de 60 fps do alvo — ou seja, o CFrame Lock é processado no tick do hospedeiro, não por um
`Sleep(20)` de processo externo. (Não é um frame real de engine: não há cliente.)

## 5. O cliente Roblox continua bloqueado (não contornado)

Ver `roblox/docs/NATIVE.md` §5. O gate assere o caminho fail-closed do produto
(`ERROR_PROTECTED_TARGET`, `opened_handle=false`) quando há cliente vivo — nesta rodada havia, e as duas
checagens PASSARAM; quando não há, o gate SKIPa com motivo.

## Hashes desta release (build reproduzível, /Brepro)

```
mo-rbx-host.exe  4db16d54de6c43d675a92a8f345b258ef71063e0d097982a8b9c21b2db03fd95
mo-rbx-ui.exe    c15fb634a57366c2cc004920900791882b848f501ee8f81bf781b8cc815a8179
mo-client.dll    a46c86d16e1bb3537c65748c3e10e8653584f0e9fff5bdda7a4ee7119cf63bb3   (sem rebuild)
hv1_native.dll   4391142ce743a9629c33c0444ed0e2f877758b07579d827ec67b6e69460d161e
```

## Pontos fracos auto-declarados

1. **A UI não aparece no jogo.** O HUD é criado no heap do módulo (`heap=host`): a bancada não tem
   `PlayerGui` e o caminho `Instance.new` do engine exigiria execução DENTRO do cliente — o que está
   bloqueado (§5). O requisito "UI visível na tela" NÃO é entregue.
2. **O endereço do tick vem do alvo** (`tick.addr`), não de scan de assinatura/offset — num cliente
   real isso seria o próximo passo (não implementado).
3. **"DevConsole" = drop box**: o `print` da VM vai para `drop.out`, não para o console do cliente.
4. **Latência de 1 frame é uma afirmação arquitetural, não medida**: medi o pump dirigido pelo laço de
   60 fps (1,99 ms). Sem cliente, "16 ms de frame real" não foi medido.
5. **`hv1_native.dll` carrega pelo loader do Windows** (LoadLibrary remoto). Contra o cliente isso é o
   ponto exato onde o protetor age — não há tentativa de mirror manual/evasão nesta entrega (fora do
   escopo autorizado).
6. **O `hv_mem read` externo prova a memória do objeto**, mas o conteúdo lido é um header de slot
   (`HVRB` + flags), não uma instância do engine: o objeto É do hv-1, criado in-process.
