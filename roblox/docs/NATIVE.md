# NATIVE.md — Injeção Nativa: injector, hv1_native.dll e tick hook (hv-1 v1.12)

## TL;DR medido

| o que | resultado |
|---|---|
| `hv_dr --inject <pid>` (Remote Thread) | **INJECT_OK**: `module=hv1_native.dll, remote_base=0x…, thread_id=…, loaded=true` |
| módulo visível no processo | `tasklist /m` lista `hv1_native.dll` |
| VM do hv-1 dentro do processo | `vm=1`, `dm_ok=1` (DataModel descoberto in-process), `hv1_version=1.12 native` |
| tick hook no loop do hospedeiro | `hooked=1`, `ticks=416`, `frames=418` (o pump da Ponte rodou no loop do alvo) |
| script rodando de dentro (drop box) | `NATIVE_RUN_OK … DROP-RESULT rc=0`, ace nativo **17 pass / 0 fail** |
| CFrame Lock in-process | `cframe.alvo_atingido (0,100,0)` + o próprio alvo relata `TARGET NOW pos=0.00,100.00,0.00` |
| objeto criado pela VM vive na memória do alvo | leitura de FORA: `hv_mem read <pid> 0x… 8` → `56485242…` (**BR_MAGIC 'HVRB'**) |
| cliente Roblox real | **BLOQUEADO** (ver §5) |

## 1. Injector (`hv_dr --inject <pid> [--run <script>] [--inject-dll <path>]`)

Passos exatos do pedido, na ordem: `OpenProcess(PROCESS_ALL_ACCESS)` → `VirtualAllocEx` →
`WriteProcessMemory` (caminho da DLL) → `CreateRemoteThread(LoadLibraryA)` → `WaitForSingleObject` →
`Toolhelp32Snapshot` para confirmar o módulo (o mesmo que `tasklist /m` mostra). Fail-closed: se
qualquer passo falhar, sai com o erro EXATO do sistema em `INJECT_FAIL: …` e o código correspondente
(nenhuma troca de rota por conta própria).

## 2. State Discovery (`hv1_native.dll`)

Dentro do processo não existe canal: a leitura é ponteiro direto (validado com `VirtualQuery` antes de
cada dereference). A cadeia é a mesma do produto — `base + OFF_FDM_PTR → + OFF_FDM_REALDM` — e o
resultado vai para a prova (`dm=0x…, dm_ok=1`) e para o Luau (`hv1.dm`).

## 3. Tick Hook (o "RenderLoop" do hospedeiro)

O alvo de bancada publica o endereço do próprio tick em `<dir>/tick.addr`; o módulo arma o hook com
MinHook e, **a cada frame do alvo**, roda `task_step()` (instância/jogo + Ponte) e
`waves_tick_step()` (orquestrador). O contador `ticks` na prova é a evidência de que o pump andou
DENTRO do loop.

`__declspec(noinline)` no tick do alvo é obrigatório: medido — sem ele o MSVC inlina a função no laço,
o hook arma num endereço que ninguém chama e `ticks` fica 0 com `hooked=1`.

## 4. Modo NATIVO na Ponte (`set_local_base`)

`mem_read`/`mem_write` passam a operar por ponteiro direto quando não há canal e `set_local_base()` foi
chamado; `base()`/`attached()`/`datamodel()` usam essa base. Com isso as rotas "vivas" da Ponte
(`get_service`, DataModel, CFrame por offset + readback) funcionam sem canal nenhum — que é o ponto do
módulo nativo: a VM lê e escreve a memória do hospedeiro onde ela mesma vive.

## 5. O cliente Roblox real: bloqueio medido (não contornado)

O protetor do cliente intercepta a execução de código estrangeiro. Medições registradas em
`docs/analysis/inprocess-primitive.md` e reconfirmadas no gate (`ERROR_PROTECTED_TARGET`):

```
LoadLibrary (thread remota)   -> 0xC000071C, sem log/prova escrito
shellcode auto-mapeado (sRDI) -> 0xC000071C, MESMO código
syscall direta (SysWhispers3) -> 0xC000071C, MESMO código
PE-sieve: 416.455 bytes de code_scan divergentes + 3 funções da ntdll patchadas + header modificado
```

Consequência prática: **a injeção no RobloxPlayerBeta continua fora de alcance em user-mode**; o que
esta release entrega é o módulo nativo completo (injector + state discovery + tick hook + VM in-process
+ execução de script de dentro), provado ponta a ponta contra um hospedeiro que aceita injeção e fala o
mesmo layout de offsets. O que destravaria o cliente: driver (kernel) ou executá-lo sem o protetor —
ambos fora do escopo autorizado deste projeto.

## 6. Ace nativo (`test_wave_native.luau`)

Roda pela VM de DENTRO (drop box): confere `hv1.version`/`hv1.native`/`hv1.pid`/`hv1.dm`, resolve
`Players`/`LocalPlayer`/`HumanoidRootPart` do hospedeiro, cria a HUD (ScreenGui + TextLabel no heap do
módulo), ativa o CFrame Lock e escreve a telemetria (latência do pump) no texto da HUD.

```
NAT HV1 version=1.12 native pid=20180 dm=0x22267F0A0A0 dll=0x7FFCFB920000
NAT PASS game.service_players (Players (0x22267F0A6C0))
NAT PASS cframe.alvo_atingido (0.000000, 100.000000, 0.000000)
NAT DONE pass=17 fail=0
```

## 7. Limites declarados

1. **O cliente real não é injetável** (§5). "UI visível na tela do jogo" não é entregue: o HUD é criado
   no heap do módulo (`heap=host`) porque a bancada não tem `PlayerGui` e o caminho `Instance.new` do
   engine exigiria execução dentro do cliente — exatamente o que está bloqueado.
2. O endereço do tick vem do próprio alvo (`tick.addr`); num cliente real isso exigiria scan de
   assinatura/offset (não implementado nesta rodada).
3. O "DevConsole" do pedido é, aqui, o **drop box** (`drop.out`): o `print` da VM é capturado no log.
4. A latência do lock foi medida como a latência do pump in-process (1,99 ms) dirigida pelo laço de
   60 fps do alvo — não como frame real de engine (não há cliente).
5. `hv1_native.dll` compila o Core Runtime inteiro (Luau + módulos): ~2 MB e carga no `LoadLibrary`;
   não há mirror manual nem evasão de loader (fora do escopo autorizado).
