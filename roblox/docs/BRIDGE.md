# BRIDGE.md — a Ponte de Execucao In-Process do hv-1 (v1.9)

## O que "in-process" significa NESTE produto (medido, nao retorico)

O hv-1 nao injeta codigo no `RobloxPlayerBeta.exe`. Isso esta' provado como BLOQUEADO por medicao, nao
por falta de implementacao (`docs/analysis/inprocess-primitive.md`):

| rota | resultado |
|---|---|
| `LoadLibraryA` por thread remota | `0xC000071C`, **sem log escrito** |
| shellcode auto-mapeado (sRDI) | `0xC000071C`, **codigo identico** |
| syscall direta (SysWhispers3, sem prologo da ntdll) | `0xC000071C`, **codigo identico** |
| PE-sieve no cliente | 416.455 bytes de `code_scan` divergentes, 3 funcoes da ntdll patchadas, header modificado |

Conclusao: o acesso (OpenProcess/RPM/WPM) e' livre; a **execucao de codigo estrangeiro** e' vigiada.
O caminho que falta e' driver — proibido pela diretriz do projeto.

Logo, "in-process" aqui = **dentro do runtime hv-1** (o processo dono da VM, dos modulos e do canal de
memoria para o cliente). O lado "heap do cliente" da Ponte existe para os objetos que **ja' estao la**
(leitura/escrita por offset + readback); a contraparte dos objetos que a Ponte cria e' o heap deste
processo, o que e' justamente o que torna a invariante do briefing verificavel.

## As quatro arestas

| aresta | API Luau | contraparte | log |
|---|---|---|---|
| Instance Factory | `hv1.bridge.create_instance` / `install_factory` | `BrSlot` no heap do host (endereco real) | `INSTANCE_CREATED: class=..., remote_ref=0x..., parent_ref=0x..., heap=host` |
| Service Router | `hv1.bridge.get_service` | cache -> DataModel do alvo -> heap do host | `SERVICE_RESOLVED: name=..., remote_ref=0x..., cached=0\|1 (heap=client\|host)` |
| CFrame Bridge | `hv1.bridge.set_cframe\|get_cframe\|set_target\|bind_target\|lock` | primitivo do BasePart (12 floats) ou slot | `CFRAME_BRIDGE: target=..., remote_ref=0x..., write_ok=... (mode=..., 12 floats, readback=ok)` |
| Event Bus | `hv1.bridge.on\|fire\|pump` | varredura dos filhos de `Players` no alvo | `EVENT_BRIDGED: signal=..., payload=..., handler_invoked=...` |

Toda escrita e' **memoria + readback float a float**; divergencia incrementa `readback_fail` e o gate
assere `readback_fail == 0`.

## Numeros medidos (rodada de 2026-11-18)

```
bash roblox/tool/verify-bridge.sh          -> 33 pass / 0 fail / 0 skip
Ace test_wave_inprocess.luau (sem canal)   -> 24 pass / 0 fail   (heap do host)
Ace test_wave_inprocess.luau (--attach)    -> 24 pass / 0 fail   (heap do cliente, outro processo)
baseline da suite antes do v1.9            -> 502 checks (prod 228 + wave 39 + composer 30 + secure 35
                                              + dist 38 + integ 49 + harden 43 + compat 25 + all 15)
suite canonica com o gate novo             -> 535 checks
alvo de bancada: leituras na posicao escrita -> 8 (e 0 na posicao original)
```

Prova independente do CFrame (nao o log do escritor):

```
TARGET BEFORE pos=12.00,3.00,-7.00
[log] CFRAME_BRIDGE: target=0,100,0, remote_ref=0x2886D07D320, write_ok=true (mode=client, 12 floats, readback=ok)
TARGET NOW pos=0.00,100.00,0.00
```

## Banco de prova: `bridge_target.exe`

`roblox/tool/probes/bridge_target.cpp` monta uma arvore FALSA com a tabela de offsets REAL
(`rbx_offsets.h`): cadeia `base+OFF_FDM_PTR -> +OFF_FDM_REALDM`, `Players` com `LocalPlayer` em
`+0x118`, `Player.Character` em `+0x2a0`, `HumanoidRootPart` como BasePart com primitivo em `+0x178`
(`rot` em `+0xb0`, `pos` em `+0xd4`). Ele imprime a propria posicao antes e depois, e acrescenta um
segundo `Player` 8 s apos o start (fonte do evento do Event Bus).

Dois achados de bancada, ja' corrigidos no proprio alvo (ficam registrados porque custaram tempo):

1. `VirtualAlloc` arredonda o endereco pedido para BAIXO ate' a granularidade de 64 KiB: reservar
   `0x1000` em `base+OFF_FDM_PTR` e escrever no endereco DEVOLVIDO nao ancora a cadeia (o DataModel
   lia 0). Correcao: reservar 64 KiB + 1 pagina e escrever no endereco EXATO.
2. `os.getenv` NAO existe no `os` deste Luau: espera configuravel por variavel de ambiente no lado Lua
   nao funciona. O `pump(wait_ms)` tem teto fixo no Ace (25 s, e volta assim que o evento chega).

## Limites declarados (nao maquiar)

1. O lado "cliente" da Factory nao existe: `create_instance` e' sempre `heap=host`.
2. O alvo de bancada prova o MECANISMO de memoria (walk, service, primitivo, CFrame, sinal) — nao o
   jogo real, que e' protegido.
3. `CFrame` e' parcial (posicao); a escrita usa rotacao identidade. Limite herdado do `mod_instance`.
4. `Parent` escrito so' vale para objetos da Ponte (re-parenteio de instancia viva nao reconstroi o
   cache de filhos do engine).
5. `pump()` e' POLL (`Sleep 20 ms`), sem hook do sinal do engine: latencia maior que um sinal real.
