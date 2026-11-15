# TASK_SPECIFICATION — TS-003 / P1.2b (escopo de AUX do decoder do cliente)

Origem: Orchestrator, 2026-11-15. Sucessor de TS-002. Este TS **substitui** o §2.B2 do TS-002.
Status: DRAFT pronto para o Executor (nao despachado; o gate B1 depende de autorizacao de escrita
no processo, que este TS trata como pre-requisito medido, nao como suposicao).

## 0. BASELINE MEDIDO (esta sessao, nao herdado)

| grandeza | valor | como foi medido |
|---|---|---|
| repo | `main` = `91b5cf7`, tree limpa, `HEAD == origin/main` | `git log --oneline -3`, `git status --short`, `git branch -vv` |
| verify-all | **17 PASS / 0 FAIL / 0 SKIP** (`NOTES=release-notes-v3.5.7.md`) | `bash roblox/tool/verify-all.sh` |
| cliente vivo | pid `19588`, base `0x7ff7e0950000`, build `version-4ea8e85481e34f46` | `Get-Process ... Path` + `probe_aux_scope.py` |
| caminho do exe do cliente | `%LOCALAPPDATA%\Fishstrap\Versions\version-4ea8e85481e34f46\RobloxPlayerBeta.exe` | idem |
| executor HV-2 | 2.8.0, `attached=true`, place `137629355240872`, 18 jogadores | `hv_status` |
| encoder no host | `imul eax,ecx,0FFFFFFE3h` em `.text`; `L`/`D` em RVA `0x7419400`/`0x7419500` | release v3.5.7 + `audit_encoder_text.py` |

**Premissa do pedido que NAO se confirmou:** "cliente instalado em `%LOCALAPPDATA%\Roblox` na
0.746". O `%LOCALAPPDATA%\Roblox\Versions` tem **uma** versao (`version-f0ea5da9412f4e35`, 0.746,
03/11) e a tabela `L` **nao aparece** nos seus binarios (0 ocorrencias em 17.730.544 B de dll e
144.435.664 B de exe). O cliente medido roda do diretorio **Fishstrap** na build `4ea8e854…`, onde
`L`/`D` foram lidas. Consequencia operacional: `tasklist`/path e' a fonte de verdade da build, nunca
o diretorio padrao da Roblox.

## 1. O QUE JA ESTA PROVADO (esta sessao, com artefato)

`roblox/tool/gen_canary.py` (novo) gera 4 variantes do mesmo chunk e verifica 13 propriedades;
`VEREDITO: PASS` (13/13), JSON em `roblox/tool/canary/out/canary_aux.json`:

```
chunk canary_aux.luau : 3514 B · censo do encoder (C): inst_words=286, aux_words=21
W (palavra inteira)   : 307 bytes alterados = 286 opcode + 21 AUX · 0 sem inverso · decode(W)==raw
O (so opcode)         : 286 bytes alterados · opcode ∩ AUX = 0
a (so AUX, controle)  :  21 bytes alterados · fase mod4 unica (palavras de 32 bits alinhadas)
sombra: cru -> CANARY_OK (rc=0) · a -> CANARY_DIFF (rc=0) · W cru na VM crua -> rc=0x80000003
```

Predicao, portanto, **medida e nao suposta**:

```
cliente devolve CANARY_OK   -> luau_load aplica D em TODAS as palavras  -> variante W esta' correta
cliente devolve CANARY_DIFF -> aplica D so' em posicoes de opcode       -> adotar variante O
cliente nao carrega (erro)  -> o problema e' outro (container/versao/VM), nao o escopo
```

## 2. PREMISSAS DO TS-002 QUE ESTE TS CORRIGE (medidas)

1. **O discriminante "ret == 0 vs ret != 0" nao existe.** O `luau_load` do Luau open-source pinado
   (`C:/hv/luau/VM/src/lvmload.cpp`) **nao valida AUX no load**: `loadsafe` copia as palavras e o
   indice so' e' usado na execucao. Medido na pratica: o chunk com AUX corrompido (variante `a`)
   **carrega com sucesso** e devolve `CANARY_DIFF`. Logo o canario tem de ser **in-range decoy**
   (256 constantes unicas garantem que qualquer byte permutado continua sendo indice valido) e o
   veredito e' o **valor executado**, nunca o codigo de retorno do load.
2. **`LOADK` nao tem palavra AUX.** `Luau::getOpLength` (`Common/include/Luau/BytecodeUtils.h`)
   devolve 2 so' para GETGLOBAL/SETGLOBAL/GETIMPORT/GETTABLEKS/SETTABLEKS/NAMECALL/JUMP*/NEWTABLE/
   SETLIST/FORGLOOP/LOADKX/FASTCALL2*/FASTCALL3/JUMPXEQK*/... . O indice de constante de `LOADK`
   vive nos **24 bits altos** da propria palavra (`D`), que a lei nunca toca. O rotulo
   `AUX presentes: LOADK=5` do selftest de P1.2a conta **bytes de opcode iguais a LOP_LOADK**, nao
   palavras AUX: e' censo de opcode com nome errado, e sera' renomeado em B0.
3. **`encode()` cobre a array inteira** (`Bytecode/…/BytecodeBuilder.cpp:265`,
   `encoder->encode(insns.data(), insns.size())`): o R5 e' real do lado do encoder. O que falta e'
   o lado do decoder do cliente — e o unico instrumento honesto para isso e' executar (B1/B2), ou
   ler o laco no binario, que esta' bloqueado por pagina (ver §4).

## 3. ESCOPO (ordem obrigatoria)

### B0 — higiene de rotulos (sem cliente, 30 min)
- Renomear no `enc_selftest` os campos `aux_loadk`/`aux_getimport`/`aux_newtable` para
  `op_loadk`/`op_getimport`/`op_newtable` (sao censo de **opcode**), mantendo os numeros.
- Adicionar ao `enc_selftest` um teste que use `Luau::getOpLength` para contar palavras AUX reais do
  chunk e exigir `aux_words == 21` no chunk do canario (o mesmo numero que o `gen_canary.py` mede).
- Aceite: `--selftest` continua **88 pass / 0 fail** ou aumenta em N com o teste novo, e o
  `verify-all` passa a exigir o total novo (com a linha antes/depois no commit).

### B1 — provar escrita+execucao NO PROCESSO antes de qualquer conclusao (binario)
Direito medido (`OpenProcess 0x1F0FFF` OK via canal UM) **nao e' prova**. Fazer, e imprimir o codigo
de erro de cada chamada:
1. `VirtualAllocEx` de 1 pagina `PAGE_READWRITE` + `WriteProcessMemory` de 16 bytes conhecidos +
   `ReadProcessMemory` de volta (igualdade byte a byte);
2. thread remota que grava um valor num buffer nosso e sinaliza (escrita observavel por leitura);
3. segunda thread que executa `mov eax, imm; ret` alocado por nos e devolve o valor (prova DEP/CFG
   do alvo, nao so' escrita).
- Aceite: readback identico **e** sinal da thread observado **e** `ret` do codigo executado igual ao
  imediato, com todos os `GetLastError()` impressos (0 = sucesso).
- Nota de arquitetura: se a thread remota for bloqueada por CFG/Hyperion, o veredito e'
  `B1-BLOQUEADO` com o `NTSTATUS`/codigo exato — e B2 passa a depender de ler o laco (B2-alt).

### B2 — decidir o escopo por execucao do canario (o coracao)
Duas variantes do MESMO chunk (ja' geradas por `gen_canary.py`), carregadas **no VM do cliente**:
- W = `canary_aux.w.luac`; O = `canary_aux.o.luac`; controle = `canary_aux.raw.luac`.
Para cada uma: `luau_load` no `lua_State` alvo e leitura do valor devolvido.
Tabela de decisao (as tres saidas sao discriminantes):

```
W -> CANARY_OK   e  O -> CANARY_DIFF   => decoder aplica D em TODAS as palavras -> adotar W
W -> CANARY_DIFF e  O -> CANARY_OK     => decoder aplica D so' em posicao de opcode -> adotar O
raw -> CANARY_OK                        => este lua_State nao decodifica nada -> o caminho de load
                                           e' OUTRO (nao o do cliente): registrar e re-medir o alvo
qualquer outra combinacao                => o problema e' container/versao de bytecode, nao escopo
```
- Aceite: as **tres** saidas numerais/strings registradas, com o `lua_State` (VA), os 3 sha256 dos
  blobs e o `luau_load` ret usados. A variante vencedora entra em `compile_source_client()` com um
  teste no `--selftest` que reproduza a escolha; a perdedora fica no codigo como controle negativo.
- B2-alt (se B1 falhar): `roblox/tool/probes/probe_aux_scope.py <pid>` — le por pagina e desmonta o
  loader; o veredito sai do par (mascara de byte baixo **e** passo do laco), nao de heuristica
  isolada. Medido nesta sessao: `luaVM_load`/`loadsafe` **1024/1024 B legiveis, 0 paginas com erro**
  (CP-2 media 299 em `GetLuaStateForInstance` na MESMA sessao: legibilidade e' por pagina).

### B3 — `luau_load` com retorno 0 e execucao viva (`Instance.new`)
Receita do RESUME v5 §4: `lua_newthread` -> elevar identity/caps (par medido 3 /
`0x303FFFFFFFFFFF0B` primeiro) -> `luau_load` -> `Task::defer` (RVA `0x43BAAD0`); **nao** `lua_pcall`
de fora. Aceite: `Instance.new("Part")` cria o Part, achado pelo walk de ponteiro, alvo vivo > 5 min.

### B4 — projeto do dono (`P1.5`), so' se B3 fechar.

## 4. POR QUE O CAMINHO ESTATICO NAO FECHA (medido, nao opiniao)

Varredura do modulo inteiro por referencias RIP-relativas as tabelas (`lea reg,[rip+disp]` com
alvo == `base+0x7419400`/`0x7419500`, 16 formas de prefixo/ModRM):

```
lidos = 47.980.544 de 155.983.872 bytes (30,8%) · 103 blocos com erro de leitura · 0 referencias
```

O `.text` do cliente tem ~69% das paginas ilegiveis nesta sessao (page guard finer-than-VAD, CP-2).
Conclusao: "0 hits" **nao** significa "o decoder nao usa D" — significa que a varredura estatica nao
alcanca o sitio. Nao repetir essa varredura esperando outro resultado; ir para B1/B2.

## 5. FORA DE ESCOPO
- Reabrir a lei de encoding (provada; ver RESUME v5 §3.2).
- Re-testar as formas ingenuas `L[i]==(i*227)&0xFF` / `D[L[i]]==i`.
- Ligar `compile_source_client()` em producao **antes** de B2 fechar.
- Tocar `mod_instance.cpp`, painel ou semantica de `Instance.new`.

## 6. ARMADILHAS
- **Descartar `--attach --exec` como prova de execucao no cliente**: o modo `exec` roda no
  `lua_State` local do host (`luaL_newstate`), o canal so' serve aos modulos de leitura. Medido:
  `--attach --exec "return 'PROBE_'..."` imprime `OK` sem tocar no VM do jogo.
- **Nao atribuir o `hv_exec` a VM do cliente sem medir**: o executor HV-2 2.8.0 executa Luau no pid
  19588 (medido: `CANARY_EXEC_SUM=30` para `sum(i*i, i=1..4)` e `PLACE=137629355240872`), mas qual
  `lua_State` ele usa (o do ScriptContext ou um estado proprio com shims) **nao** foi estabelecido.
  B1 responde isso ao chamar `loadsafe` (RVA `0x2691BD0`) por VA.
- `pid` guardado mente; re-attachar por NOME. RVA e' por build; ponteiro e' por processo.
- Toda leitura/escrita imprime o codigo de erro; "0 hits" sem bytes lidos nao e' negativo.

## 7. ACEITE FINAL DO TS-003
Uma das tres linhas da tabela de B2 fica registrada com numeros e a variante vencedora implementada
com teste no `--selftest`; `verify-all` verde com as notas novas; nenhum chamador de
`compile_source_client()` em producao sem essa linha documentada.