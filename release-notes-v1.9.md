# HV-1 v1.9 — "Ponte de Execucao In-Process" (Factory, Service Router, CFrame Bridge, Event Bus)

Data: 2026-11-18
Base: v1.8 (Wave Adapter Universal). **Sem regressão:** as nove suítes anteriores seguem verdes;
gate novo `verify-bridge.sh` **33 pass / 0 fail / 0 skip** (37 quando o gate faz o próprio build) e o
comando canônico `bash scripts/run_tests.sh` fecha **539 pass / 0 fail** em 3 SKIP de ambiente.

## Premissas medidas ANTES de implementar (o que o pedido afirmava e o que a medição mostrou)

```
"o hv-1 opera como VM isolada e Instance.new cria um objeto Lua local"
    -> VERDADE, e e' por DESENHO: mod_instance.cpp publica Instance.new como PORTA DE FALHA NOMEADA
       ("[gap] Instance.new(...) indisponivel: requer o heap do cliente (in-process)"). O gate do v1.8
       ASSERE essa falha (run_b.falha_esperada_no_instance). Trocar o global quebraria o gate antigo.

"acoplar a VM ao heap do processo hospedeiro, criar instancia no heap do cliente"
    -> BLOQUEADO por medicao, nao por falta de codigo. docs/analysis/inprocess-primitive.md:
       LoadLibrary       -> 0xC000071C, sem prova escrita
       shellcode (sRDI)  -> 0xC000071C, MESMO codigo
       syscall direta    -> 0xC000071C, MESMO codigo (28 funcoes da ntdll hookadas NAO explicam)
       PE-sieve: RobloxPlayerBeta.exe com 416.455 bytes de code_scan divergentes + 3 funcoes da ntdll
       patchadas + header modificado. Execucao de codigo estrangeiro e' VIGIADA no cliente.
       O caminho que falta e' driver (proibido pela diretriz), nao user-mode.

"A suíte deve permanecer 458 checks pass"
    -> FALSO na data desta release. Baseline MEDIDO antes de mexer: 502 checks
       (prod 228 + wave 39 + composer 30 + secure 35 + dist 38 + integ 49 + harden 43 + compat 25
        + all 15). Com o gate novo (37, incluindo o build do proprio gate) o canônico fecha 539.
```

Consequencia de desenho: a Ponte foi implementada onde ela e' PROVAVEL e VERIFICAVEL — dentro do
runtime hv-1 (o processo dono da VM, dos modulos e do canal de memoria), com o lado "cliente" provado
sobre um ALVO DE BANCADA que usa a MESMA tabela de offsets (`bridge_target.exe`), porque o cliente
real recusa execucao de codigo estrangeiro.

## 1. Memory-Backed Instance Factory

`hv1.bridge.create_instance(classe [, pai])` cria um `BrSlot` no heap DESTE processo e só depois devolve
o proxy Lua — a invariante do pedido ("nenhum objeto na VM sem contraparte no heap") deixa de ser
promessa e passa a ser estrutura: `created == slots` é asserido no gate.

- `remote_ref` = endereço REAL do slot (leitura/escrita de memória, com readback em toda escrita).
- `parent_ref` = endereço do pai (proxy da Ponte) ou VA do objeto no alvo (instância viva).
- `Instance.new` continua a porta de falha do v1.8 **por padrão**; o sequestro é explícito e opt-in:
  `hv1.bridge.install_factory()`. As duas coisas ao mesmo tempo, sem mentir em nenhuma.
- Metamodelo completo no proxy: `Name`, `ClassName`, `Enabled`, `Visible`, `Text`, `Size`,
  `CFrame`, `Position`, `Parent` (escrita = re-parenteio), `FindFirstChild`, `GetChildren`, `IsA`,
  `GetFullName`, `Destroy`, `LocalPlayer`/`Character` nos players.

## 2. Service Router

`hv1.bridge.get_service(nome)` resolve em ordem: (1) cache, (2) DataModel DO ALVO por
`FindFirstChild` + fallback por classe, (3) heap do host. Nunca devolve `nil` silencioso: o log diz
`heap=client` ou `heap=host`.

```
SERVICE_RESOLVED: name=Players, remote_ref=0x193D6629FE0, cached=0 (heap=client)
SERVICE_RESOLVED: name=Players, remote_ref=0x193D6629FE0, cached=1
```

## 3. CFrame Bridge (medido, e com uma correção de layout)

O pedido fala em "16 floats". O container REAL do engine guarda **12** (R00..R22 em `OFF_PRIM_ROT=0xb0`
+ X,Y,Z em `OFF_PRIM_POS=0xd4`); os 4 restantes são a 4ª coluna da matriz, que o primitivo NÃO
persiste — escrever 16 sobrescreveria o campo vizinho. A Ponte escreve 48 bytes (12 floats) e faz
READBACK de 48 bytes comparando float a float: `write_ok=true` só existe com readback idêntico
(`readback_fail` conta as divergências e é asserido = 0).

Prova independente (não o log do escritor): o ALVO relata a posição da memória dele.

```
[log] CFRAME_BRIDGE: target=0,100,0, remote_ref=0x2886D07D320, write_ok=true (mode=client, 12 floats, readback=ok)
TARGET BEFORE pos=12.00,3.00,-7.00
TARGET NOW pos=0.00,100.00,0.00        (8 leituras no gate)
```
Obs.: rotação não é modelada como objeto (CFrame parcial = 3 floats, como no mod_instance) — a escrita
usa rotação identidade. **Ponto fraco declarado.**

## 4. Event Bus

`hv1.bridge.on(sinal, fn)` + `hv1.bridge.fire(sinal [, instancia])` + `hv1.bridge.pump([wait_ms])`.
No caminho vivo o pump varre os filhos de `Players` na memória do alvo e um `Player` NUNCA visto vira
`PlayerAdded` para o handler Luau. O gate compara a VA:

```
alvo:      TARGET PLAYER_ADDED name=Jogador2 ref=0x228AEFCC0D0
handler:   ACE EVENT got=1 mode=live payload=Jogador2 (0x228AEFCC0D0)   <- mesma VA
[log]      EVENT_BRIDGED: signal=PlayerAdded, payload=instance, handler_invoked=true
```

## 5. Bridge API (Luau)

`hv1.bridge.{create_instance, install_factory, get_service, set_cframe, get_cframe, set_target,
bind_target, lock, pump, on, fire, stats}` — 12 funções, declaradas no manifesto (`--status`).

## 6. Artefatos

| caminho | papel |
|---|---|
| `roblox/src/rbx_bridge.cpp` (+`include/rbx_bridge.h`) | a Ponte (4 arestas) |
| `roblox/src/rbx_task.cpp` | `add_tick_hook` (2º tick hook; um slot só matava o `instance_pump`) |
| `roblox/tool/probes/bridge_target.cpp` (+`build/build-bridge-target.bat`) | alvo de bancada com a tabela de offsets real |
| `roblox/tool/baits/test_wave_inprocess.luau` | Ace v1.9 (24 checagens nas duas posturas) |
| `roblox/tool/verify-bridge.sh` | gate (33 checagens) |
| `roblox/docs/BRIDGE.md` | desenho + números medidos + limites |

Regressão coberta pelo próprio gate: `selftest 89/0`, manifesto do adapter intacto, `Instance.new`
ainda levanta por padrão, `set_cframe` fail-closed com alvo inválido, e o Ace v1.8 (`verify-compat`
25/0) segue verde.

## Hashes desta release (build reproduzível, /Brepro)

```
mo-rbx-host.exe  7def788cbf80ce3dfdc81e33dc4dbf116026f17925bef228ef946368076ae284
mo-rbx-ui.exe    c84c0aac5f47c853991316bd76fb2dc01154d99d1dc66a66d8e15ca081a602e9
mo-client.dll    a46c86d16e1bb3537c65748c3e10e8653584f0e9fff5bdda7a4ee7119cf63bb3   (sem rebuild)
```

## Pontos fracos auto-declarados

1. O lado "heap do cliente" da Factory NÃO existe: não há como criar instância no RobloxPlayerBeta
   (bloqueio medido). Todo `create_instance` é `heap=host` — declarado no log de cada criação.
2. O alvo de bancada prova o caminho de memória com a tabela de offsets, mas ele é uma árvore FALSA:
   prova o mecanismo (walk do DataModel, service, primitivo, CFrame, sinal), não o jogo real.
3. `CFrame` é parcial (posição); rotação lida é sintética `[0,0,-1]` (limite herdado do mod_instance).
4. `set_parent`/`Parent` só vale para objetos da Ponte; re-parenteio de instância viva não escreve na
   hierarquia do cliente (o cache de filhos do engine não é reconstruído daqui).
5. `pump()` é POLL (Sleep 20 ms), não hook de sinal do engine — latência pior que a de um sinal real.
   O `bridge_pump` também roda no tick hook quando existe laço (`ontick`).
