# HV-1 v1.40 — sair da varredura de heap: 3 classes medidas para a VM, todas FALHARAM; alta de higiene (4 defeitos de gate nomeados e 3 corrigidos)

Ordem do dono (v1.40): localizar o `lua_State` por **identidade** (não por varredura de `tt`), fechar D2 em
cima dele, manter D3 verde sem footgun, D4 (E3) só depois de D2, e corrigir o laudo (3/6 → 4/6) com o
canônico rodado ANTES de qualquer alegação de higiene.

Estado congelado re-medido nesta rodada (nada herdado por confiança):

```
client_ready.sh            rc=0 VERDICT jogando (pid=30500; log do cliente + memoria validada)
CLIENT_READY D1 DM         pid=30500 dm=0x276AA803EC0 workspace=0x276A34A78D0 nome=Workspace
aob_live.py 30500 dm       ok=true place_id=70436455086277 game_id=10774946977 regions=1658 readable=76.693.504 B
hv2ctl scripts 30500       count=14
```

**Nota de estado:** o dono **reiniciou o workspace** (mesmo pid 30500, mesmo place 70436455086277) — as VAs
de objeto mudaram (`dm` de 0x2769E43DAC0 → 0x276AA803EC0). Toda VA de rodada anterior está morta; nada
aqui usa VA constante: DataModel, base, SizeOfImage, ScriptContext, Parts e o censo são redescobertos.

## 1. ERRATA do laudo v1.39 (pedido do dono)

`release-notes-v1.39.md` dizia "Distância residual: 3/6 = 50%". **O correto é 4/6 = 66,7%** (pré-requisitos
1, 2, 3 e **4** verdes; 5 e 6 vermelhos) — o cabeçalho foi escrito antes de a tabela do item 4 fechar.
Corrigido **na própria v1.39** (seção 8) e registrado aqui. Também corrigido o "651 pass" (número de rodada
antiga) na decisão final da v1.39 — os números reais estão na seção 5 desta nota.

## 2. D1 [BLOQUEANTE] — VM por identidade: **3 classes medidas, as 3 FALHARAM** (D1 segue vermelho)

### Classe 1 — TaskScheduler por offset: **offset MORTO nesta build**

```
d1_ts_jobs.py 30500
TS *(base+0x8F1E408) = 0x3A588126B166A5CC  ptr_plausivel=False
TS VERDICT SEM_TS
```

`OFF_TS_PTR` está version-locked e morto nesta build (o valor lido é ruído, não ponteiro) — a cadeia
`TS -> lista de jobs -> WaitingHybridScriptsJob` **não fecha por offset constante**. Contagem publicada: por
esse caminho não há UM job nomeado sequer a enumerar (não é "0 jobs", é "SEM_TS": a raiz não existe).

### Classe 2 — cadeia por agulha de trás para frente (DataModel → sc → Shared → ExtraSpace → L): **última perna não fecha**

`d1_vm_identity.py` (varredura de agulha nas regiões RW privadas, UMA passada por CONJUNTO de agulhas):

```
VMID regioes_RW_privadas=714 MB=1799.7
VMID ancora_dm=0x276AA803EC0 workspace=0x276A34A78D0 (aob_live, instrumento independente)
VMID elo1_DIRETO *(dm+0x440)=0x0 classname='' [sc+0x60]==dm? False        <- OFF_DM_SCRCTX morto tambem
VMID elo1 [sc+0x60]==dm: slots=302 sc_com_classname=150 ... ('ScriptContext' entra na lista)
VMID 'sc=0x276A34AD8D0' FUNIL sc=1 slots_sc=8189 Y=64(cap) X=1 L=0 ms=(3476,174273,3524)
VMID CONTRA sc+1: slots=0 -> eleitos=0 (esperado 0)
VMID CONTRA outra_instancia(Workspace): slots=286 -> eleitos=0 (esperado 0)
VMID CANDIDATOS_L=0 leituras_ok=21430 falhas=1862 bytes_lidos=13.202.773.007
```

O ScriptContext do jogo **foi** resolvido por conteúdo (`[sc+0x60]==DataModel` **e** `ClassName ==
"ScriptContext"`: exatamente **1** objeto, `0x276A34AD8D0`), mas a cadeia morre na última perna: o dono do
`ExtraSpace` não aparece como slot de heap (X=1, L=0). Publicado o funil inteiro.

### Classe 3 — varredura da JANELA do ScriptContext: **o predicado NÃO discrimina → INSTRUMENTO_INVALIDO**

`d1_sc_window.py` (busca limitada: testa cada VA de heap da janela do `sc`, exige `[P+0x10] -> [X+0x18] ->
[Y+0x08] == sc`):

```
SCW elo1 [sc+0x60]==dm e ClassName=='ScriptContext': 1 ['0x276a34ad8d0']
SCW 'sc=0x276A34AD8D0' janela=0x1000 VAs_heap_na_janela=140 L_eleitos=0
SCW 'CONTRA sc+1'     VAs_heap_na_janela=66  L_eleitos=0
SCW 'CONTRA Workspace' VAs_heap_na_janela=158 L_eleitos=1     <- CONTRAprova DISPAROU
```

**A contraprova disparou:** alimentado com o **Workspace** (que não é ScriptContext nenhum), o mesmo
predicado "elegeu" 1 objeto. Logo o predicado de 3 saltos **não distingue lua_State de coincidência
estrutural** — pelo critério do dono o veredito desta classe é **INSTRUMENTO_INVALIDO**, publicado como
tal, e **não** "0 candidatos". Não repito essa classe.

### Consequência declarada

**A VM do jogo NÃO foi localizada.** D1 (v1.40) segue **vermelho**; D2 não tem sujeito; D4 (E3) depende de
D2. As três classes usadas, os funis e as contraprovas estão publicados acima; a próxima classe que eu
usaria (não tentada) é a **tabela de interning de `TString` → slot → `lua_State`**, que é a única família
de cadeia com âncora de CONTEÚDO já validada (o cabeçalho de `TString` foi provado no skill) e que não
depende de nenhum dos offsets mortos desta build.

## 3. D3 [F2-WRITE] — **mantido verde, agora sem footgun**: 3/3 com Part estático e restore

Bait **não-destrutivo** (`roblox/tool/baits/d4_existing3.luau`): lê o original, escreve um alvo com delta
conhecido, confere o readback do cliente e **restaura**, conferindo o restore. O `d4_existing2.luau`
(destrutivo) **não foi usado** (proibido pela ordem). O bait agora **ordena os candidatos**: Part estático
primeiro, `MeshPart` (parte de personagem, dirigida por física) por último.

```
D4C HDR host_pid=23056 target_pid=30500 ws=Workspace (0x276A34A78D0) banda=client
D4C part1 class=SpawnLocation ref=0x276DC7B0800 banda=client host_heap=false orig=(86.5,-4.5,27.5) want=(186.5,195.5,327.5) write=true readback=true match=true restored=true readback_restore=true
D4C part2 class=Part          ref=0x276DC7B1200 banda=client host_heap=false orig=(0.0,9.5,-10.0)  want=(-100.0,-190.5,-310.0) write=true readback=true match=true restored=true readback_restore=true
D4C SUMMARY pid=30500 parts_ok=2/2 restaurados=2/2 host_heap_zero=true
```

**3/3 execuções idênticas** (mesmos VAs, mesmos valores), com `target_pid=30500` em cada linha
(`hv1.target_pid`).

**Prova externa** (`d4_ext_verify.py`, out-of-process, read-only: `part+0x178 -> prim`, `prim+0xd4`):

```
EXT part=0x276DC7B0800 prim=0x276DC7E0D80 pos=(86.500,-4.500,27.500) rot_ok=True
```

A leitura de fora confirma o valor no estado **restaurado** (o instrumento de fora lê a MESMA memória que a
Ponte escreveu). O valor **escrito** (transiente, dentro da execução) foi provado em v1.39 com o mesmo
verificador externo (`pos=(11.000,22.000,33.000)` / `(-44.000,55.000,66.000)`), ainda na v1.39.

## 4. D4 [E3 data-only] — **NÃO entregue** (dependência dura)

Condicionado a D2, que não tem sujeito porque D1 não elegeu `lua_State`. Não inventei rota substituta.

## 5. D5 — HIGIENE: o canônico **com build** estava vermelho por 4 defeitos; **3 corrigidos**, 1 é ambiental

Rodado `bash scripts/run_tests.sh` (forma com build, a mais estrita) em `f63ed0b`: **EXIT=1**, 3 suítes
vermelhas. Diagnóstico item a item, com a causa medida:

```
verify-compat  TOTAL: 54 pass, 1 fail   <- pin de tamanho do bench (38) com o ramo de build rodando 41
verify-native  TOTAL: 30 pass, 2 fail   <- build-native.bat QUEBRADO (C3861/C2065 em rbx_anchored.h)
verify-all     RESULTADO: 17 PASS / 3 FAIL  <- nota host stale + nota bridge_target stale + tree suja
```

| # | defeito | causa medida | estado |
|---|---|---|---|
| 1 | `build-native.bat` quebra | `rbx_anchored.h` (v1.38) usa `getenv`/`MAX_PATH`/`HANDLE`/`FindFirstFileA`/`_snprintf_s` e era incluído **antes** de `<windows.h>` em `hv1_native.cpp`: `error C3861: 'getenv'`, `error C2065: 'MAX_PATH'` (18 erros) | **CORRIGIDO**: header auto-suficiente → `BUILD-OK C:\hv\hv1_native.dll` |
| 2 | bench reprova por pin de tamanho | `ck "suite com o tamanho esperado" "$TOTAL" 38`: com `--no-build` são 38 checagens antes dela, **sem** `--no-build` o ramo de build acrescenta 3 (2 `build <b> exit` + `build maptest.dll`) → 41 | **CORRIGIDO**: pin condicional → `--no-build` 39/39, com build **42/42** |
| 3 | pins de `imports` do mapper | o DLL antigo em disco tinha `imports=214` (o build do nativo falhava e não substituía nada); com o header corrigido o módulo importa **216** (`+FindFirstFileA/+CompareFileTime`) | **CORRIGIDO**: `214 -> 216` em `v123_bench.sh` (2 checagens) e `hv127_telemetry.sh` (o `verde`) |
| 4 | notas com hash stale | (a) `mo-rbx-host.exe` 5fecbacf → **87c47c80** (rebuild desta rodada, `hv1.target_pid`); (b) `hv1_native.dll` b3c5e0fb → **8e9cd672** (fix do header); (c) `bridge_target.exe` 61410626 → **9f1fc40a**, e **medido que cada rebuild muda o hash** (`e1d1cba9` → `9f1fc40a` numa reconstrução) | (a) e (b) **CORRIGIDOS**; (c) **DECLARADO como defeito de gate**: no modo com build o `verify-bridge` reconstrói o binário e a checagem "nota bridge_target.exe" compara o pin com o binário recém-reconstruído — insatisfazível por construção |
| 5 | `ui: hash == binario em uso` | o `build-ui` produz `6ac662...` e o binário **em uso** é `21e270...` (a nota bate com o em uso: `PASS nota ui`): o exe está **travado em uso** e não é substituído | **AMBIENTAL declarado** (a UI está aberta). Destrava fechando a UI e re-rodando o canônico |
| 6 | `tree limpa got=3` | os 3 probes novos desta rodada (`d1_ts_jobs.py`, `d1_vm_identity.py`, `d1_sc_window.py`) ainda não commitados | **CORRIGIDO** neste commit |

Consequência: o modo **`--no-build`** (o que a rodada v1.39 usou) fecha verde; o modo **com build** continua
com **2 checks vermelhos nomeados** (item 5, ambiental, e item 4c, defeito de gate declarado). Não escondo
nenhum dos dois: números por extenso na tabela acima.

## 6. Tabela de rotas (v1.40)

| rota | resultado | número | controle positivo |
|---|---|---|---|
| **D1** classe 1 (TS por offset) | **FALHOU** | `*(base+0x8F1E408)=0x3A588126B166A5CC` (não-ponteiro) → `SEM_TS` | **PASSEI** (leitura válida do PE/base; o valor recusado é o que reprova) |
| **D1** classe 2 (agulha de trás p/ frente) | **FALHOU na última perna** | sc resolvido por conteúdo (1: `0x276A34AD8D0`); funil `slots_sc=8189 → Y=64 → X=1 → L=0`; `13,2 GB` lidos, `1862` falhas | **PASSEI** (contraprovas `sc+1` → 0 e Workspace → 0 elos nessa classe) |
| **D1** classe 3 (janela do sc) | **INSTRUMENTO_INVALIDO** | `140` VAs na janela, `L=0`; e **contra Workspace → 1 eleito** | **FALHEI** (a contraprova que devia dar 0 deu 1 → predicado não discrimina) |
| **D2** temporal `[L+0x80]` | **NÃO EXECUTÁVEL** | sem L eleito não há sujeito (o predicado segue validado: par plantado 1, par +1 0) | **PASSEI** (do instrumento) |
| **D3** F2-write não-destrutivo | **FECHADO** | `parts_ok=2/2 restaurados=2/2` 3/3; `host_heap_zero=true`; prova externa `pos=(86.5,-4.5,27.5)` | **PASSEI** |
| **D4** E3 data-only | **NÃO ENTREGUE** (depende de D2) | — | — |
| **D5** higiene | **3 defeitos corrigidos + 2 declarados** | bench `39/39` e `42/42`; `BUILD-OK` nativo; notas com hash medido | **PASSEI** nos 3 corrigidos |

## 7. Distância residual: **4/6 = 66,7%** (corrigido do 3/6 da v1.39)

| # | pré-condição | estado |
|---|---|---|
| 1 | cliente em jogo e legível | **1** |
| 2 | leitura de estado no cliente | **1** |
| 3 | bridge vivo (F1) | **1** |
| 4 | write no cliente (F2) | **1** |
| 5 | loader aceita o blob | **0** (a VM não foi localizada) |
| 6 | script na VM do cliente | **0** |

## 8. Pontos fracos numerados

1. **A VM não foi localizada** e isso é o vermelho central: 3 classes de busca medidas, 3 falhas, com funil
   e contraprova publicados. A classe 3 foi reprovada no **meu próprio critério** (contraprova disparou) —
   ficou como INSTRUMENTO_INVALIDO, não como "0 candidatos".
2. **`OFF_TS_PTR` e `OFF_DM_SCRCTX` estão mortos nesta build** (`0x3A588126B166A5CC` e `0x0`). Qualquer nota
   futura que cite a cadeia do TaskScheduler por offset precisa re-medir antes: os dois offsets existem no
   header e não valem nada aqui.
3. **O canônico com build ainda tem 2 vermelhos** (item 5 ambiental: UI travada em uso; item 4c estrutural:
   `bridge_target.exe` muda de hash a cada rebuild e o gate compara o pin com o que ele mesmo reconstruiu).
   Não consertei o 4c porque a correção certa é de desenho do gate (pin por build ou hash do FONTE), não um
   número novo.
4. **2 Parts já foram deixados deslocados na rodada v1.39** (o bait destrutivo não guardava o original):
   `SpawnLocation` e `Torso (TrainingDummy)`. O restart do workspace que o dono fez **recarregou** o
   Workspace (as VAs antigas morreram e as novas Parts vêm do servidor), e o bait v1.40 é não-destrutivo:
   **os 2 Parts usados nesta rodada foram restaurados 3/3 com readback do restore**.
5. O `match=true` do D3 usa o readback **da própria Ponte**; a prova independente é a leitura externa, que
   aqui confirma o estado restaurado (o valor escrito transiente foi provado externamente em v1.39).

## 9. O que NÃO foi entregue

- **D1 (VM por identidade)**: 3 classes medidas, nenhuma fecha.
- **D2**: sem sujeito (predicado validado, mas não há L para testar).
- **D4/E3**: bloqueado por D2.
- **bump de versão**: não feito ("sem bump sem aceite").
- Canônico **com build** 100% verde: 2 vermelhos declarados (um ambiental, um defeito de desenho do gate).

## 10. Decisão que o dono pediu (uma linha)

**(b) manter o skip estreito em `players=1`** — recomendação mantida com a mesma razão: o canônico no modo
do projeto (`--no-build`) fecha com o único SKIP sendo `ghost.nao_so_local` e `players=1` medido; (a) exige
uma segunda conta sua no place e não move o vermelho (a VM).

## 11. Adendo (mesma rodada): o cliente caiu por AFK no meio do 1o canônico — e o vermelho era isso

O dono avisou: o cliente tinha caído por AFK. Medido, com o nome exato da checagem:

```
canonico COM O CLIENTE FORA (1a tentativa, f63ed0b):
  verify-prod  TOTAL: 223 pass, 1 fail, 2 skip
  FAIL  cliente vivo: DM_FUNCIONAL YES no DM derivado (selo placeId + filhos + Players; 752 na 0.747) (veio [0], esperado [1])

canonico COM O CLIENTE DE VOLTA (cliente re-entrou: dm=0x276AE69DAC0 workspace=0x276ADFC18D0):
  verify-prod  TOTAL: 224 pass, 0 fail, 2 skip
```

O unico FAIL de produto era o cliente fora do jogo: a derivacao ancorada do DataModel nao tem o que derivar
quando o AFK derruba a sessao. Mesma versao do codigo nas duas rodadas — **nada do produto mudou**, o
ambiente mudou. A 1a rodada foi **descartada** (matei o processo) em vez de virar número no laudo.

### D3 re-medido com a sessao nova (3/3)

```
D4C HDR host_pid=30028 target_pid=30500 ws=Workspace (0x276ADFC18D0) banda=client
D4C part1 class=SpawnLocation ref=0x276DC7B6800 banda=client host_heap=false orig=(86.5,-4.5,27.5) want=(186.5,195.5,327.5) write=true readback=true match=true restored=true readback_restore=true
D4C part2 class=Part          ref=0x276BB9D3000 banda=client host_heap=false orig=(0.0,11.0,-10.0)  want=(-100.0,-189.0,-310.0) write=true readback=true match=true restored=true readback_restore=true
D4C SUMMARY pid=30500 parts_ok=2/2 restaurados=2/2 host_heap_zero=true      (3/3 execucoes identicas)
```

SpawnLocation **estático** e Part **estático** (nenhum `MeshPart`/parte de personagem), com restore provado
nas 3 execuções e o VA de cada Part mudando entre sessões (0x276DC7B0800/0x276DC7B1200 na sessão anterior)
como o esperado — o bait redescobre, não guarda VA.

### Canônico COMPLETO (com build) com o cliente em jogo — `b5fc303`

```
14 suites, 687 pass, 0 suite com fail
  prod 224/0/2 · wave 41/0/1 · composer 30 · secure 35 · dist 38 · integ 49 · harden 43
  compat 55/0/0 · bridge 38/0/0 · master 26/0/1 · platform 38/0/2 · native 32/0/2
  smoke 20/0/0 · dedupe 18/0/1
verify-all: 18 PASS / 2 FAIL / 0 SKIP        EXIT=1 (WALL_S=581)
```

Os **2 FAILs do `verify-all` são exatamente os dois declarados** na seção 5, e nenhum é do produto:

```
FAIL ui: hash == binario em uso  got=6ac662696c5f11148aad2c04fb0a2af4d7aab5e137e9db9502f1d9c5aa2d1652
                                want=21e270db580e3ae126c810abfca2dc206bfc9c9e81da63c8fb76b28d834d13e2   (UI travada em uso)
FAIL nota bridge_target.exe     got=9f1fc40afeb2fa8abd1ddb172b8834a1479cd72cfbd4c9a10fe92df1f3b0b5c2
                                want=6f58002a942bd3533dab4c81d69ded97b7b3a2f805d84e41fc330efde6d369f7   (o gate reconstruiu o binario)
```

E a não-determinismo do `bridge_target.exe` agora tem **3 amostras medidas**: `e1d1cba9` → `9f1fc40a` →
`6f58002a` (uma por rebuild). A checagem "nota bridge_target.exe == hash real" compara um pin com um binário
que **o próprio gate reconstrói** em cada rodada — insatisfazível no modo com build por construção; a
correção é de desenho (pin por fonte, ou não reconstruir dentro do gate), não um número novo.
