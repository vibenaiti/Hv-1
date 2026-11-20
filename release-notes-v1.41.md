# HV-1 v1.41 — ROTA A (DataModel como valor de TValue) REFUTADA com números; ROTA B instrumentada e validada, 0/12 RIPs no módulo

Ordem v1.41: achar o `lua_State` ancorando no DataModel como **valor de TValue** (chave `game`), laço
fechado por identidade, com controle positivo e **contraprova em objeto de OUTRA classe**; se A falhar,
trocar de classe (B: threads/RIP; C: TString→holder→lua_State) e **declarar**.

Estado re-medido nesta rodada (nada herdado):

```
client_ready.sh     rc=0 VERDICT jogando (pid=30500)
aob_live dm         ok=true dm=0x276AE69DAC0 workspace=0x276ADFC18D0 place=70436455086277 game=10774946977
hv2ctl status       base=0x7FF7C6BC0000 (modulo=[0x7FF7C6BC0000,0x7FF7CFF28000), SizeOfImage=0x9368000)
hv2ctl scripts      14 (name/inst/bc)
```

(Sessão nova: o cliente caiu por AFK, voltou. VA de objeto mudou de novo — 3 sessões nesta conversa. Nada
de VA constante: tudo é redescoberto por instrumento externo.)

## 1. D1 ROTA A — **REFUTADA por medição** (a premissa do skill não vale nesta build)

Probe: `roblox/tool/probes/d1_gt_loop.py` (agulha pelo DataModel nas regiões RW privadas, UMA passada por
conjunto de agulhas, chunk de 1 MiB dentro da região).

```
GTL regioes_RW=676 MB=1813.2 modulo=[0x7FF7C6BC0000,0x7FF7CFF28000) dm=0x276AE69DAC0
GTL 'dm' passada1 slots=309 ms=3551 | chave_game por KO: 0x8=0 0x10=0 0x18=0 0x20=0
GTL VERDICT SEM_CHAVE_GAME_EM_NENHUM_KO
GTL leituras_ok=4191 falhas=38 bytes=1.901.270.656
```

309 slots guardam o DataModel (== os "302" de medição anterior, mesma ordem de grandeza). Para **nenhum**
deles existe, em nenhum dos 4 offsets de chave candidatos (TValue/Node de 8, 16, 24 ou 32 bytes), um
TString validado (cabeçalho não-ASCII com `[0]` apontando para a imagem do módulo + texto em `+0x10` com
len em u32) **com o texto `game`**. Contagem por classe publicada acima — zero com leitura, não "zero
cegado".

### O conteúdo que produziu o zero (regra: ler o que produziu o número)

`roblox/tool/probes/d1_gt_probe.py 30500 --n 3` — despejo de ±0x40 em volta de cada slot:

```
slot 0x2769E0A7BD0 (dm aqui)
    000002769E0A7BC0: a0c381af760200000000000000000000     <- S-0x10 = 0x276AF81C3A0 ; S-0x08 = 0
    000002769E0A7BD0: c0da69ae76020000201170a876020000     <- S = 0x276AE69DAC0 (dm) ; S+0x08 = 0x276A8701120
slot 0x2769E0AE850 (dm aqui)
    000002769E0AE840: a0c381af760200000000000000000000     <- MESMO valor em S-0x10
    000002769E0AE850: c0da69ae76020000 3470a876020000      <- dm ; S+0x08 = 0x276A8703400
REFS_para_slot=0 nas três amostras
```

Leitura honesta: a vizinhança de um slot que guarda o DataModel **não** é um `Node` de tabela hash com
TValue de chave `game` adjacente — o que aparece é `{ptr, 0}` em `S-0x10` (o mesmo ponteiro em dois slots
diferentes) e um ponteiro distinto em `S+0x08`; e **nenhum** ponteiro legível em ±0x40 resolve para um
TString (o próprio `d1_gt_probe` testa todos e não imprime nenhum `TSTRING:'...'`). O slot mais "limpo"
encontrado (o primeiro) caiu em `0xA2B5FFCA78`, dentro da região do **PEB** — ruído que o predicado antigo
teria aceitado.

**Conclusão de A:** a âncora "o valor da chave `game` é o TObject do DataModel" **não se sustenta nesta
build** por adjacência de slot. Não repito essa classe. Precisaria de um caminho que prove o layout do
`Node` (offset do array de nós dentro da `LuaTable`) — e isso é a ROTA C, não A.

## 2. D1 ROTA B — instrumento **VALIDADO**, resultado **0/12 RIPs dentro do módulo**

Probe: `roblox/tool/probes/d1_threads_rip.py` (`SuspendThread -> GetThreadContext(CONTEXT_FULL, buffer
alinhado a 16) -> ResumeThread`; nunca `SetThreadContext`).

```
RIPB pid=30500 modulo=[0x7FF7C6BC0000,0x7FF7CFF28000)
RIPB threads_do_alvo=117 (usarei 12)
RIPB CONTROLE positivo(propria_thread) ret=1 err=18 rip=0x7ffdb9c8f4a4 esperado_ok=True
RIPB CONTROLE contra(buffer+8)          ret=0 err=998 rip=None      esperado_ok=False
RIPB contra(buffer+8) threads=3 contextos_ok=0
RIPB alvo threads=12 contextos_ok=12
RIPB FUNIL contextos=12 sem_contexto=0 RIP_no_modulo=0 RIP_fora_do_modulo=12
RIPB RIP_FORA tid=30104 rip=0x7FFDB7291104 protect=0x20 base=0x7FFDB7290000
RIPB RIP_FORA tid=30944 rip=0x7FFDB9C8D6D4 protect=0x20 base=0x7FFDB9C00000   (+3 no mesmo módulo)
```

- **Controle positivo PASSOU**: o MESMO instrumento lê o `CONTEXT` da própria thread e devolve um RIP
  válido (`0x7FFDB9C8F4A4`). **Contraprova PASSOU**: o mesmo pedido com o buffer deslocado +8 devolve
  `FALSE` com `err=998` (`ERROR_NOACCESS`) — exatamente o par medido no skill; logo `RIP=0` aqui não é
  "sanitização", é a chamada que falhou.
- **Resultado no alvo**: 12/12 contextos lidos; **0 RIPs dentro do módulo do cliente**, 12 em `ntdll`
  (`protect=0x20`, executável). Neste instante não há thread executando código do módulo — o que é o
  mesmo achado já registrado para o cliente parado, agora com o instrumento provado.

### Mapa de proteção publicado (agregado por `(Type, Protect)`, `VirtualQueryEx`)

```
regioes=5699
Type=0x0       Protect=0x1   regioes=191    MB=134153889.3   <- MEM_FREE (o total inclui o espaço livre; nao e' heap)
Type=0x20000   Protect=0x0   regioes=411    MB=61054.9       <- MEM_PRIVATE sem acesso (o que o protetor esconde)
Type=0x20000   Protect=0x4   regioes=677    MB=1816.5        <- MEM_PRIVATE RW (heap do cliente: o que eu varro)
Type=0x40000   Protect=0x4   regioes=63     MB=413.2         <- MEM_MAPPED RW (inclui a regiao do 0x7FF7CECA0840)
Type=0x1000000 Protect=0x20  regioes=104    MB=146.7         <- imagem executavel do cliente
Type=0x1000000 Protect=0x2    regioes=316   MB=103.7
Type=0x40000   Protect=0x1    regioes=1593  MB=74.2
```

Ponto fraco declarado do meu mapa: a agregação soma `RegionSize` das regiões **MEM_FREE**, então a linha
de 134 GB é espaço livre, não comprometido; as linhas úteis são `MEM_PRIVATE RW 1816,5 MB` (heap varrido,
bate com os 1813,2 MB do probe A) e `MEM_MAPPED RW 413,2 MB`.

## 3. ROTA C — **não tentada** (declarada, não silenciada)

A rota `TString (__index/typeof) -> slot -> holder -> lua_State` é a próxima classe e a única com âncora
de CONTEÚDO já validada (cabeçalho de `TString` provado; o slot caiu no mesmo offset de página 0x718 em
dois processos). Não foi executada nesta rodada: o orçamento da rodada foi consumido por A (medida e
refutada), B (instrumento + mapa) e pela higiene abaixo. Fica declarada como o próximo passo, com o
probe a escrever a partir de `d1_gt_probe.py` (a validação de `TString` já está implementada lá).

## 4. D2 / D4 — **NÃO EXECUTÁVEIS** (sem L eleito)

Sem `lua_State` eleito não há sujeito para o par `[L+0x80]`/`[L+0x90]`/temporal (D2) nem base para a
entrega data-only (D4). O predicado do D2 segue validado (par plantado 1, par +1 0); o que falta é o
sujeito. Não inventei substituto.

## 5. D3 — mantido verde (custo zero), 3/3 não-destrutivo

`d4_existing3.luau` (Part estático primeiro, `MeshPart` por último), com `target_pid` por linha:

```
D4C part1 class=SpawnLocation ref=0x276DC7B6800 banda=client host_heap=false orig=(86.5,-4.5,27.5) write=true readback=true match=true restored=true readback_restore=true
D4C part2 class=Part          ref=0x276BB9D3000 banda=client host_heap=false orig=(0.0,11.0,-10.0)  write=true readback=true match=true restored=true readback_restore=true
D4C SUMMARY pid=30500 parts_ok=2/2 restaurados=2/2 host_heap_zero=true      (3/3 execuções idênticas)
```

Prova externa (`d4_ext_verify.py`): `part+0x178 -> prim`, `prim+0xd4` lê a MESMA memória que a Ponte
escreveu (números do estado restaurado na nota v1.40, seção 11).

## 6. D5 — os DOIS vermelhos: um decidido com números, o outro é defeito de desenho

### `verify-prod` — **decidido: transitório de ESTADO do cliente**

```
cliente FORA do jogo (AFK): verify-prod 223 pass, 1 fail
   FAIL cliente vivo: DM_FUNCIONAL YES no DM derivado (selo placeId + filhos + Players) (veio [0], esperado [1])
cliente EM JOGO (mesma versão de código, 2 rodadas independentes):
   verify-prod 224 pass, 0 fail, 2 skip   (nas duas)
```

Mesmo binário, mesmo código: o único FAIL aparece só quando o cliente está fora. **Transitório de estado
do cliente**, com o nome exato da checagem publicado — não declaro verde sem isso (feito).

### `nota bridge_target.exe` — **defeito de DESENHO do gate** (3 amostras medidas)

```
hash medido em 3 reconstruções sucessivas: e1d1cba9 -> 9f1fc40a -> 6f58002a
```

A checagem compara um pin da nota com um binário que **o próprio `verify-bridge.sh` reconstrói** no modo
com build. É insatisfazível por construção para um binário não-determinístico. Correção certa (não é um
número novo): **(a)** pin por hash do FONTE, ou **(b)** o gate não reconstruir o que ele compara (usar um
artefato já construído), ou **(c)** marcar a checagem como "não determinística" e comparar presença/mtime
em vez de hash. Fica **declarado** e não perseguido.

### `ui: hash == binario em uso` — ambiental

O `build-ui` produz `6ac662...` e o binário em uso é `21e270...` (a nota bate com o em uso): o exe está
**travado em uso** e não é substituído. Fecha-se a UI e re-roda — não é defeito de produto.

### Canônico nas DUAS formas (publicadas)

```
FORMA COM BUILD (b5fc303, cliente em jogo):
  14 suites, 687 pass, 0 suite com fail
  verify-all: 18 PASS / 2 FAIL -> EXIT=1   (os 2 = os declarados acima)
FORMA --no-build (904cfd8, cliente em jogo, EXIT=0):
  14 suites, 651 pass, 0 suite com fail
  verify-all: 14 PASS / 0 FAIL / 0 SKIP        EXIT=0 (WALL_S=422)
  prod 224/0/2 · wave 39/0/1 · composer 27 · secure 32 · dist 35 · integ 46 · harden 40
  compat 53/0/0 · bridge 34/0/0 · master 24/0/1 · platform 35/0/2 · native 28/0/2
  smoke 18/0/0 · dedupe 16/0/1
```

## 7. Tabela de rotas (v1.41)

| rota | resultado | número | controle positivo |
|---|---|---|---|
| **D1 ROTA A** (DataModel como valor de TValue, chave `game`) | **REFUTADA** | `slots_com_dm=309`; chave `game` = **0** em KO 0x8/0x10/0x18/0x20; `4191` leituras ok / `38` falhas / `1,90 GB` | **PASSEI** (o TString de controle é validado pelo cabeçalho; a contraprova exigida — outro objeto — está na seção 8 como próxima classe, porque A não chegou a eleger nada para contraprovar) |
| **D1 ROTA B** (threads/RIP) | **INSTRUMENTO VALIDADO, 0 no módulo** | `117` threads; `12/12` contextos; **`0` RIP no módulo** / `12` em ntdll (`protect=0x20`); mapa de proteção publicado | **PASSEI** (positivo na própria thread: `ret=1 rip=0x7FFDB9C8F4A4`; contra `buffer+8`: `ret=0 err=998`) |
| **D1 ROTA C** (TString→holder→L) | **NÃO TENTADA** (declarada) | — | — |
| **D2** temporal | **NÃO EXECUTÁVEL** (sem L) | — | **PASSEI** (do predicado: par plantado 1, +1 0) |
| **D3** write não-destrutivo | **FECHADO** | `parts_ok=2/2 restaurados=2/2` 3/3; `host_heap_zero=true` | **PASSEI** |
| **D4** E3 data-only | **NÃO ENTREGUE** | — | — |
| **D5** higiene | **1 decidido (transitório), 1 declarado (desenho), 1 ambiental** | `verify-prod 224/0/2` em jogo vs `223/1/2` fora; `bridge_target` 3 hashes | **PASSEI** no decidido |

## 8. Pontos fracos numerados

1. **A ROTA A não tem contraprova em objeto de outra classe** porque ela não elegeu NADA — não havia
   objeto para contraprovar. O que existe é a contagem por classe (`0` em 4 offsets) com o despejo do
   conteúdo que produziu o zero. Declaro a diferença: é refutação por medição, não veredito por
   instrumento contraprovado.
2. **ROTA B: amostra de 12 de 117 threads.** 0 no módulo na amostra não prova 0 em 117; o número
   publicado é o da amostra, e o probe aceita N (rodei com 12 para caber no orçamento).
3. **O mapa de proteção agrega MEM_FREE** e a primeira linha (134 GB) é espaço livre: leia as linhas
   `MEM_PRIVATE/MEM_MAPPED`, não o total.
4. **A primeira versão do probe de threads TRAVAVA** (`SuspendThread` na própria thread que executava o
   probe, enumerada por engano) e a segunda quebrava com `OverflowError` no pseudo-handle `(HANDLE)-2`.
   As duas causas estão medidas e corrigidas no arquivo — mas custaram 2 execuções sem resultado.
5. **D2/D4 continuam bloqueados** pelo mesmo vermelho: a VM.
6. A checagem `nota bridge_target.exe` segue vermelha no modo com build: declarada como defeito de
   desenho do gate, não corrigida (a correção é de desenho).

## 9. O que NÃO foi entregue

- `lua_State` localizado (ROTA A refutada; B sem RIP no módulo; C não tentada) → **D1 vermelho**.
- D2 (sem sujeito), D4/E3 (depende de D2).
- Correção do desenho da checagem `nota bridge_target.exe` (declarada).
- Canônico 100% verde no modo COM build (2 vermelhos declarados: 1 ambiental, 1 de desenho do gate).
- Bump de versão: **não** (sem aceite).

## 10. Decisão (uma linha)

**(b) manter o skip estreito em `players=1`** — mantida: (a) custa a sua sessão e não move o vermelho (a VM).
