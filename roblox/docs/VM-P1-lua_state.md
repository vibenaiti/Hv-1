# P1.1 — o `lua_State` do cliente (medido, nao inferido)

Build: `version-4ea8e85481e34f46` / canal `0.747.0.7471481` (Fishstrap). Medicao de 2026-11-15,
cliente pid 13664, base `0x7FF6A8AE0000`, place `137629355240872`.

Este documento e' a fonte para a etapa P1.1 do handoff v4 ("obter o lua_State"). Tudo aqui saiu de
`ReadProcessMemory` no processo vivo; nada foi copiado de dump sem reconferencia.

## 1. Proveniencia dos offsets (o que permite isto existir)

| fonte | o que deu | como foi validada |
|---|---|---|
| `github.com/codexvsberserkerxylo/offsets`, `versions/version-4ea8e85481e34f46/{offsets,structs,encs}.hpp` | RVAs do Luau/engine + layout de struct desta **mesma** hash | dumpara em 2026-11-10, `success rate 100%`; a hash bate byte a byte com a do nosso bootstrapper |
| AOB de 2024 (RbxStu-V2), `luaD_throw` | RVA `0x266A470` | **independente**: os bytes que o dump declara em `0x266A470` e os que a AOB de 2024 acha sao o mesmo `48 83 EC 58 44 8B C2 48 8B D1 48 8D 4C 24 20 E8` |
| string `bytecode version mismatch` | RVA `0x7419604` | o literal esta' exatamente nesse RVA no processo vivo (`match: true`) |
| string `RSB1` | RVA `0x68CD6B4` | idem (`match: true`) |

Comando: `findstate.py <pid> --anchors`. Ele imprime `readable` por RVA.

**A legibilidade de um RVA e' por SESSAO, nao por build** (medido, mesma build e mesma base
`0x7FF6A8AE0000`, dois processos):

```
RVA  simbolo                   pid 13664      pid 20520
0x42C8020  luaVM_load          legivel        PAGE_NOACCESS (Protect=0x1)
0x2691BD0  loadsafe            PAGE_NOACCESS  legivel (prologo real: 48 89 54 24 10 48 89 4C 24 08 55 53 56 57 ...)
0x148E350  GetLuaStateForInstance  NAO legivel  legivel (48 89 5C 24 10 48 89 74 24 20 55 57 ...)
0x266A470  luaD_throw          legivel        legivel
0x7419400  OpcodeLookupTable   legivel        legivel
```

Consequencia pratica: "esta pagina nao e' legivel" **nao** e' propriedade do simbolo — e' do processo.
Releia `--anchors` a cada sessao; nunca marque um simbolo como inexistente por causa de uma leitura
que falhou. E' tambem o argumento a favor da rota do heap (`findstate`): ela varre regioes que
existem, entao funciona nos dois processos.

**Instrumento de xref: `ReadProcessMemory` e' tudo-ou-nada entre paginas.** Um chunk de 0x1000 que
cruza uma pagina NOACCESS devolve **0 bytes** e o varrimento fica cego sem avisar — foi assim que uma
versao inicial deste teste concluiu, errado, que as funcoes "carregam a string por tabela". Leia
respeitando a fronteira de pagina (`step = min(0x1000 - (va & 0xFFF), resto)`), ande com
`VirtualQueryEx` e **sempre inclua um controle positivo**. Com o instrumento corrigido:

```
ScriptContext::Resume 0x4379900 -> "Can't resume script in this context" 0x7584590
    ref 0x4379DBF (delta +0x4BF)   bytes lidos 16384   POSITIVO
lua_newstate 0x2672AA0 -> "Failed to create Lua state" 0x75838C8     0 refs / 10944 B lidos
GetLuaStateForInstance 0x148E350 -> mesma string                      0 refs / 11440 B lidos
loadsafe 0x2691BD0 -> "bytecode version mismatch" 0x7419604 / "%s: bytecode corrupted" 0x7419680
    0 refs / 1072 B lidos  <- negativo FRACO: so' 1072 de 36.864 B da janela sao legiveis
controle negativo: luaD_throw 0x266A470 -> 0x75838C8                 0 refs / 10016 B lidos
```

**Container `RSB1`: a unica ocorrencia medida e' a string em `.rdata` (RVA `0x68CD6B4`).** Afirmacao
externa de que o magic aparece em *codigo* na RVA `0x42C66BF` foi testada e **nao se reproduz**: essa
pagina esta' `PAGE_NOACCESS` (Protect=0x1) e na janela `0x42C0000..0x42D0000` (16 paginas, 12 delas
NOACCESS) nao existe a sequencia `52 53 42 31` nenhuma vez. Se o loader do engine quer o container
`RSB1` ou o blob cru **continua nao decidido** — medir, nao supor.

## 2. Onde o `lua_State` vive (medido — a hipotese do v3 estava errada)

O heap do Luau **nao** esta dentro da imagem do modulo. Varrer so `[base, base+size)` devolve
`0` candidatos legitimos (2.059.966 objetos com byte de tipo 0, nenhum thread real). O heap e'
`MEM_PRIVATE`:

```
regioes legiveis no espaco de endereco   : 3660   (private 1109 / image 664 / mapped 1890)
bytes MEM_PRIVATE legiveis (escopo real) : 2.845.442.048  (2,65 GiB)
tempo de varredura de uma passada        : 3,6-3,7 s   (1651 RPM de 4 MiB, 0 falhas na varredura)
```

## 3. A cadeia medida (struct `lua_State` e vizinhos)

Deslocamentos **confirmados por medicao**, nao por copia:

```
lua_State (L)                tt u8 @0x00    memcat @0x01   marked @0x02
                             userdata (RobloxExtraSpace*) @0x10
                             global (global_State*)        @0x60
                             gt (LuaTable*)                @0x78
global_State                 mainthread (lua_State*)       @0x1E0
global - L                   == 0x90  (assinatura de LG{lua_State; global_State} de lua_newstate;
                                       4/4 candidatos reproduzem)
RobloxExtraSpace (ES = *(L+0x10))
                             next @0x00  _container @0x08  prev @0x10
                             shared_ptr<Shared> @0x18 (ptr), ctrl @0x20
                             scriptContext @0x28
                             identity.type u32 @0x48   identity.assetid u64 @0x50
                             capabilities u64 @0x98
Shared (S = *(ES+0x18))
                             scriptContext @0x08   scriptVmState @0x10
                             engineContext @0x18   threadCount i32 @0x30
LuaTable                     tt @0x00  lsizenode @0x05  sizearray @0x08  node @0x28
TValue                       value @0x00 extra @0x08 tt @0x0C          LuaNode = 0x20 B
TString                      len @0x14  data @0x18   (hash @0x10 cifrado: nao usar)
luaT_typenames (RVA 0x69919E0) e' `const char*[]` -- NAO TString*
                             indice: 0 nil,1 boolean,2 userdata,3 number,4 vector,5 string,
                                     6 table,7 function,8 userdata,9 thread,10 buffer,11 class,
                                     12 object,13 ...
```

## 4. Bateria de aceitacao (o que o handoff exigia: 3 testes independentes)

`python findstate.py <pid>` — uma invocacao, JSON. Contagem de sobreviventes por etapa:

```
T1  byte de tipo == o valor que o PROPRIO processo chama de "thread"       260.841 candidatos
    (calibrado lendo luaT_typenames; valor medido = 9; (memcat,marked)<32 filtra ruido)
T2  *(*(L+0x60)+0x1E0) == L          (global_State.mainthread volta para L)          4
T3  *(L+0x78) e' LuaTable(tt==6) e resolve nomes conhecidos para valor nao-nil        4
T4  ES->shared->scriptContext == ScriptContext do WaitingHybridScriptsJob (job+0x1C0) 4
T5  global - L == 0x90                                                                4
```

**5/5 PASS**, reproduzido em 3 execucoes independentes (mesmo `state_va`, mesmas chaves de `gt`).

`gt` do estado selecionado (256 nos inspecionados, `lsizenode=8`) resolveu:
`game, workspace, Instance, task, script, Enum, CFrame, Vector3, Color3, require, typeof, print`.
Valor de `state_va` desta sessao: `0x1D8B91300D0` (global `0x1D8B9130160`) — **ponteiro e' por
processo**; os RVAs acima sao por build.

### As 4 VMs encontradas (nao e' 1)

| L | Shared.scriptContext | threadCount | leitura |
|---|---|---|---|
| `0x1D19EC960D0` | `0x1D197FF00D0` | 1 | VM do **menu** |
| `0x1D19EC9C0D0` | `0x1D197FF00D0` | 1.706→4.168 | menu (2a VM do mesmo ScriptContext) |
| `0x1D8B91300D0` | `0x1D1C91118D0` | 5.187→7.394 | **VM do jogo** (escolhida) |
| `0x1D8B91660D0` | `0x1D1C91118D0` | 2.239→2.730 | jogo (2a VM do mesmo ScriptContext) |

`ScriptContext` do jogo = `0x1D1C91118D0` (o do `WaitingHybridScriptsJob` cujo `+0x60` e' o DataModel
`0x1D1B61BE8C0`, o mesmo da cadeia `base+0x8F8E968 -> +0x1F8`).

**Ponto fraco declarado:** ha DUAS `lua_State` legitimas ligadas ao ScriptContext do jogo e este
instrumento nao decide qual delas o engine resume. O handoff herda isso: em P1.4 nao escolha no
escuro — deixe o ENGINE escolher (hook em `whjs_step` RVA `0x43B00A0` / `ScriptContext::Resume`
RVA `0x4379900` e leia o thread que ele passa) ou teste as duas com um chunk de 3 linhas e meca
qual cria instancia.

## 4b. Reprocessamento em processo novo (mesma build, heap diferente)

Depois do fechamento, o cliente reiniciou (pid **20520**, base reutilizada `0x7FF6A8AE0000`,
`PlaceId=0` — tela inicial). O MESMO `findstate.py` fechou **5/5** outra vez, em **2,56 s**
(2.317.533.184 B varridos, 197.975 candidatos T1, **4** sobreviventes), achando esta vez:

| L | gt keys (n) | Shared.threadCount |
|---|---|---|
| `0x244480E60D0` | 8 | 1 |
| `0x244480EC0D0` | 7 | 621 |
| `0x244552CC0D0` | 8 | 517 |
| `0x244552D20D0` | 8 | 1.558 |

Confirma a regra: **RVA e' por build, ponteiro e' por processo** — nao reuse `state_va` de medicao
anterior, e nao re-varra simbolo so porque o processo mudou. A varredura escala pelo heap, nao pelo
jogo (2,56 s na tela inicial vs 3,6 s em partida cheia).

## 5. Dados de P1.3 ja medidos (identity / capabilities)

Andando a lista intrusiva a partir do ExtraSpace do estado escolhido (`_container` = `0x1D8B0564A20`,
campo de contagem = **5187**, igual ao `threadCount` do `Shared`):

```
64/64 membros amostrados: identity.type == 3        (nenhum outro valor em 64 amostras)
64/64 membros amostrados: capabilities == 0x303FFFFFFFFFFF0B
```

**Dois candidatos para P1.3, e nenhum dos dois e' constante no binario.** Um relatorio de execucao
(anexo, `roblox/docs/analysis/agent-exec-report.md`) propoe o par derivado de um enum de capabilities
`identity = 7` / `capabilities = 0x7800000FFFFFFF3F` (+ `EXECUTOR_MARK 0x7800000FFFFFFF7F`).
Varredura da memoria legivel do modulo pelas DUAS constantes de 8 bytes: **0 ocorrencias de
qualquer uma** — os dois valores sao construidos em runtime, entao nao ha' como decidir por busca de
constante. O que os threads do jogo realmente carregam e' o par medido acima; teste esse primeiro, o
do relatorio depois, e registre qual faz `Instance.new` criar.

Ou seja: **os valores-alvo de P1.3 nao sao mais chute** — identidade 3 e a mascara
`0x303FFFFFFFFFFF0B` sao o que o proprio cliente usa nos threads do jogo. A thread principal
(`state_va` selecionado) tem `identity.type = 0` e `capabilities = 0`, coerente com "a main thread
nao e' um script".

## 6. A lei de encoding de opcode — DERIVADA e PROVADA (P1.2 meio caminho)

`python roblox/tool/probes/opcodes_verify.py <pid>` (read-only) le as duas janelas de 256 B
(`OpcodeLookupTable` RVA `0x7419400` = **L**, `OpcodeDecodeTable` RVA `0x7419500` = **D**) e prova:

```
L e D sao permutacoes de 0..255                                     true
D[L[(op*227) & 0xFF]] == op    para TODO op em 0..255               true   <- sao inversos
varredura de TODOS os multiplicadores impares k=1..255:
    o unico k que satisfaz D[L[(i*k)&0xFF]] == i e' 227             [227]  <- lei UNICA
round-trip pelos 256 opcodes                                        true
```

Lei, para o encoder do host:

```c
encoded = L[(op * 227) & 0xFF];   /* bytecode nosso -> bytecode que o cliente executa */
op      = D[encoded];             /* bytecode do cliente -> opcode real do Luau        */
```

`opcodes_verify.py --emit-c` imprime as duas tabelas e os macros prontos.

### Correcao de um erro desta sessao (fica registrado)

A primeira conclusao desta sessao foi "a lei `op*227` NAO vale nesta build", e ela foi para a
v3.5.0. Estava **errada**, e o erro foi de hipotese: testei `L[i] == (i*227)&0xFF` e
`D[L[i]] == i` — as duas formas ingenuas — e as duas dao falso, porque a multiplicacao esta' no
**indice de L**, nao no valor. Quem testar so essas formas reproduz o erro. O que decide e' a
composicao mais a unicidade de k sobre todos os impares, e isso esta' no instrumento.

Repetido no processo seguinte (pid 20520): `composite_identity=true`,
`odd_multipliers_that_work=[227]`, `verify_roundtrip_all_256=true`.

P1.2 fica reduzido a: **implementar o encoder no host** e **achar o endereco de `luau_load`**.

## 7. Comandos

```bash
PY="C:/Program Files/Blender Foundation/Blender 5.3/5.3/python/bin/python.exe"
P="C:/Users/Administrator/work/hv-1/roblox/tool/probes/findstate.py"
"$PY" "$P" <pid> --anchors          # RVAs + strings desta build (nao varre heap)
"$PY" "$P" <pid> --tt-names         # calibracao luaT_typenames (thread == 9 aqui)
"$PY" "$P" <pid>                    # bateria T1..T5 + extraspaces; JSON unico
"$PY" "$P" <pid> --scope all        # inclui image/mapped (mais lento, ~+1 s)
```

Escopo padrao `private`. Ponteiro muda a cada restart do cliente; RVA nao. Releia o pid.
