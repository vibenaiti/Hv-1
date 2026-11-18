# HV-1 v1.16 — "APC + sinais reais + settings + álgebra de CFrame"

Data: 2026-11-18 · Base: v1.15 · Gate `verify-compat.sh`: **42 pass / 0 fail** (23 → 31 → 42).

## 1. Injeção por QueueUserAPC — medida contra o cliente REAL

`roblox/tool/injector_apc.cpp` (+ `roblox/build/build-injector-apc.bat`). Estratégia do pedido: sem
`CreateRemoteThread`; `OpenProcess(PROCESS_ALL_ACCESS)` → `VirtualAllocEx` → `WriteProcessMemory(caminho)`
→ `QueueUserAPC(LoadLibraryA, tid, remote)` → verificação por `Toolhelp32Snapshot`.

Rodado contra o `RobloxPlayerBeta.exe` vivo (pid 19904, version-2c6fd5e09aaf4cfa via Fishstrap):

```
APC alvo pid=19904 dll=C:\hv\hv1_native.dll
APC preparado: remote_path=0x17117670000 (21 B)            <- alloc + write OK
APC threads do alvo visiveis=113                            <- a lista de threads NAO esta oculta
APC thread principal: tid=300
APC QueueUserAPC: enfileirado em tid=300 (LoadLibraryA=...)
APC NtQueueApcThread: NTSTATUS=0x00000000                   <- STATUS_SUCCESS: o SYSCALL nao e' bloqueado
APC broadcast: 113 threads com APC enfileirado, 0 recusadas <- TODAS aceitaram
APC_FAIL: module=hv1_native.dll NAO entrou apos QueueUserAPC
tasklist /FI "PID eq 19904" /M | hv1_native.dll -> AUSENTE
```

**Diagnóstico com o NTSTATUS pedido:** o bloqueio **não** está no enfileiramento — `QueueUserAPC` e o
`NtQueueApcThread` direto devolveram `0x0`, e as 113 threads aceitaram o APC. O que não acontece é a
**entrega/execução**: as threads do cliente protegido nunca despacham APC de usuário (o protetor vigia os
caminhos de espera alertable / limpa a fila de APC). Comparação com o v1.15: `CreateRemoteThread` falhava
na criação (`0xC000071C` = STATUS_INVALID_THREAD); o APC passa na criação e morre na entrega.

Alavancas restantes (nenhuma implementada — declaradas, não fingidas): (a) `SetThreadContext` num thread
suspenso (mesma superfície vigiada), (b) loader de mods do bootstrapper (Fishstrap desta máquina não tem
`Modifications` configurado), (c) cliente sem protetor em ambiente de teste.

## 2. `syn.connect` real — Signal Dispatcher com a VA como chave

- `rbx_bridge.cpp`: `hv1.bridge.sig_connect(nome, va, fn [, once])` + registro `BrEv.va/once` +
  `bridge_fire_keyed(sig, src_va, ...)`; `br_index` e o metamodelo do `mod_instance` devolvem **proxy de
  sinal** (`__type = "RBXScriptSignal"`, `Connect`/`Once`/`Wait`) para as chaves conhecidas
  (`Players.PlayerAdded`, `Players.PlayerRemoving`, `Player.CharacterAdded`, `ChildAdded`/`ChildRemoved`/
  `AncestryChanged`).
- O tick varre filhos por pai (`seen_child_add`) e dispara chaveado pela VA da origem; handlers do
  `hv1.bridge.on` (va=0) seguem recebendo tudo.
- **Medido no alvo acoplado** (`bash /c/hv/sig_live.sh`):
```
SIG players=true proxy=true va=1913660557024
SIG handle=true disconnect=function
[log] EVENT_BRIDGED: signal=PlayerAdded, src=0x1BD8F0EC6E0, payload=instance, handler_invoked=false
PLAYER_JOINED: Jogador1
SIG got=Jogador1
```
- Defeito próprio corrigido no caminho: `lua_pushcclosurek(..., nupvals=1)` **exige o valor do upvalue na
  pilha**; sem ele o handle saía como *função* (`attempt to index function with 'Disconnect'`, medido).
- Pontos fracos: `Wait` não é implementado (devolve erro explícito — a Ponte não bloqueia o tick);
  `PlayerRemoving` ainda não é disparado (só o proxy existe); o teto é 32 handlers.

## 3. `hv1.save_settings` / `hv1.load_settings` (JSON plano)

Fonte única: `roblox/tool/prelude/json_settings.luau`, embutido como `kPreludeJson` (build gera o C string)
e aplicado no ambiente por `mod_env` — junto do `syn.*`, em **todo** run. Encoder e decoder próprios.

Medido:
```
V16 saved_bytes=41                       (C:\hv\rbx-fs\settings.json)
V16 roundtrip speed=1.50 esp=true nested.a=1
V16 merge novo=1 speed=1.5               (deep merge: sobrescreve o que veio, preserva o resto)
V16 recusa_funcao=true recusa_metatable=true
V16 decode_plano=true                    (tabelas puras: getmetatable == nil)
```
**Segurança:** o decoder nunca chama `setmetatable`/`load`/`loadstring` — constrói tabelas novas, chaves só
string, valores só `number|string|boolean|table`; o encoder **recusa** função/userdata/thread, número não
finito e tabela **com metatable** (payload plano). Chaves `nil` não são usadas (não compila em Lua — foi um
erro real durante a implementação).

## 4. Álgebra de CFrame (aim/camera lock)

No shim do `mod_instance` (mesma representação do primitivo: 9 floats de rotação row-major + 3 de posição):
`CFrame.lookAt(pos, alvo [, up])`, `cf:ToWorldSpace(v)`, `cf:ToObjectSpace(v)`, `cf:Inverse()`/`CFrame.inverse`,
além de `Angles`/`new(12 args)`/`__mul` do v1.15.

Medido (gate):
```
V16 lookAt look=(1.000000,0.000000,0.000000)                       (de (0,10,0) para (10,10,0))
V16 tospace world=(1.000,10.000,0.000) objeto=(0.000000,0.000000,-1.000000)   (round trip exato)
V16 inverse_identidade p=(0.000000,0.000000,0.000000)              (inv(cf) * cf = identidade)
```

## 5. Verificação canônica

`verify-smoke.sh` aceita o log novo (`rot=[...]` no `CFRAME_BRIDGE`) — ajustado no v1.15 e mantido.
`verify-compat.sh` ganhou as 11 checagens do v1.16 (sinal, settings, álgebra) → **42 pass / 0 fail**.

```
mo-rbx-host.exe  bf1ab0f737e5196fee2dae708217b0b83bd38068a7d2f18f47f85f30f9b0a74f
mo-rbx-ui.exe    af8137405df83e9da790ad674b50d7c15b4c5a53be9348cc9426eca58bbeeaa7
hv1_native.dll   b419d216888b8d182df76f973a7898da9f12624706b4ff9828c46f9a9a326fe8
mo-client.dll    a46c86d16e1bb3537c65748c3e10e8653584f0e9fff5bdda7a4ee7119cf63bb3   (sem rebuild)
injector_apc.exe c3e431b13603f5dca2dd1553364f8dde68826fa4f124b544f33a7659a03d1bb7
```

## Pontos fracos auto-declarados

1. **A UI na tela continua não aparecendo**: o APC é aceito e não entregue; nada nesta release mudou o
   fato de que a Ponte externa não tem heap de instâncias do cliente.
2. **`syn.connect` não escuta sinais NATIVOS do engine**: o disparo é do *tick* da Ponte lendo a árvore
   (Player/Child/Character), chaveado por VA — não há hook no `FireSignal` do motor.
3. **`PlayerRemoving`** devolve proxy mas não dispara (o tick só detecta adição).
4. **`Wait`** não existe (erro explícito em vez de bloqueio falso).
5. **Settings**: sem escrita atômica (não há rename temp→final) e sem controle de concorrência entre
   processos; o diretório é o sandbox `C:\hv\rbx-fs`.
6. **`lookAt`** assume `up` mundial e trata o caso degenerado (view paralelo ao up) com um `right` fixo —
   não é a mesma política do engine para esse caso extremo.
7. A heurística de "thread principal" é o **menor TID** (THREADENTRY32 não tem timestamp); irrelevante para
   o resultado medido porque o APC foi enfileirado nas 113 threads.
