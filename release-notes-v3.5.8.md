# HV-2 v3.5.8 — P1.2b: canario de escopo de AUX, A/B de encoder e o que o cliente realmente aceita

Data: 2026-11-15 · cliente vivo pid 19588 (`version-4ea8e85481e34f46`, canal 0.747.0.7471481) ·
repo `vibenaiti/Hv-1` · release **com mudanca de compilacao** (host recompilado; UI reproduz o
mesmo hash, ver §4).

Objetivo desta etapa nao era "fazer o chunk rodar", e sim **tornar medivel** a pergunta que o TS-002
deixou aberta: a que palavras o decoder `D` do cliente aplica a permutacao. Entrega: infraestrutura
de A/B no compilador, canario auto-verificavel, execucao-sombra e um instrumento de leitura no
processo vivo — mais duas premissas do TS-002 refutadas por medicao.

## 1. O que entrou

1. `roblox/src/rbx_compiler.cpp` — `compile_source_variant(src, len, variant, ...)` com quatro
   encoders e **censo medido dentro do encoder** (`inst_words`, `aux_words`), usando
   `Luau::getOpLength` (a tabela do proprio Luau, nao uma copia nossa):

   | variante | o que codifica | para que serve |
   |---|---|---|
   | `raw` (0) | nada | o blob que a nossa VM consome |
   | `w` (1) | toda palavra (byte baixo) | producao atual (`compile_source_client`) |
   | `o` (2) | so a palavra de opcode; AUX intacta | hipotese "decoder ignora AUX" |
   | `a` (3) | **so** as palavras AUX; opcode cru | **controle negativo**: isomorfo ao mundo "decoder ignora AUX", mas carregavel pela nossa VM (opcodes validos) |

2. `mo-rbx-host.exe` — dois modos novos de CLI: `--emit-bytecode <arquivo> --enc raw|w|o|a --out
   <destino>` (imprime `EMIT bytes=… inst_words=… aux_words=…`) e `--run-bc <arquivo>` (carrega
   bytecode cru via `luau_load` e imprime `BC-RESULT type=… value=…`).
3. `roblox/tool/canary/canary_aux.luau` — canario: 256 constantes de string **unicas** (qualquer
   byte permutado continua sendo indice valido de 0..255: o canario nao pode falhar por out-of-range,
   so' por semantica), tabela construida por `SETLIST` (AUX = indice inicial do lote) e quatro pontos
   de sonda `T[8]`, `T[72]`, `T[136]`, `T[200]`. Devolve `CANARY_OK` ou `CANARY_DIFF`.
4. `roblox/tool/gen_canary.py` — gera as 4 variantes e verifica 14 propriedades (lei 256/256,
   unicidade de k, tamanho preservado, `decode(W) == raw` sem byte sem inverso, alinhamento de
   palavra unico, disjuncao opcode/AUX, censo cruzado C×Python e os dois mundos da execucao-sombra).
5. `roblox/tool/probes/probe_aux_scope.py` — le o loader do cliente **pagina a pagina** com o codigo
   de erro de cada pagina (`ReadProcessMemory` e' tudo-ou-nada entre paginas) e desmonta com capstone.
6. `verify-all.sh` — `gen_canary.py` e `probe_aux_scope.py` no `py_compile` e uma checagem nova:
   `canario AUX discrimina (13 checagens, execucao-sombra)`. Total passa de 17 para **18**.

## 2. Medido (nao afirmado)

```
canary_aux.luau          3514 B · inst_words=286 · aux_words=21
W altera                307 bytes = 286 opcode + 21 AUX · 0 sem inverso · decode(W) == raw
O altera                286 bytes · opcode ∩ AUX = 0 · fase mod4 unica (2)
a altera                 21 bytes
sombra  cru ->          CANARY_OK   (rc=0)
sombra  a   ->          CANARY_DIFF (rc=0)      <- AUX corrompido NAO falha no load: executa e diverge
sombra  W cru ->        rc=0x80000003 (assert da VM sem decoder)
```

`gen_canary.py` → `VEREDITO: PASS` (14/14). JSON: `roblox/tool/canary/out/canary_aux.json`
(ignorado pelo git: regeneravel).

## 3. Duas premissas do TS-002 refutadas

1. **"ret != 0 discrimina" — falso.** O `luau_load` pinado (`C:/hv/luau/VM/src/lvmload.cpp`) nao
   valida AUX no load; o indice so' e' usado na execucao. Medido: a variante `a` **carrega com
   sucesso** e devolve `CANARY_DIFF`. O veredito tem de ser o valor executado, e o canario tem de ser
   in-range decoy — o que ele e'.
2. **"LOADK carrega AUX" — falso.** `Luau::getOpLength` da 2 palavras para GETGLOBAL/SETGLOBAL/
   GETIMPORT/GETTABLEKS/SETTABLEKS/NAMECALL/JUMP*/NEWTABLE/SETLIST/FORGLOOP/LOADKX/FASTCALL2*/
   FASTCALL3/JUMPXEQK*/…; `LOADK` **nao** esta' na lista (o indice de constante vive nos 24 bits
   altos da propria palavra). O rotulo `AUX presentes: LOADK=5` do selftest de P1.2a conta bytes de
   **opcode**, nao palavras AUX. Numeros mantidos; rotulo a corrigir (TS-003 §B0).

## 4. Estado do caminho estatico (medido, e por isso descartado como decisor)

Varredura do modulo inteiro do cliente por referencias RIP-relativas a `L`/`D` (16 formas de
prefixo+ModRM, alvo calculado por `insn.address + insn.size + disp`):

```
lidos 47.980.544 de 155.983.872 B (30,8%) · 103 blocos com erro · 0 referencias
luaVM_load (RVA 0x42C8020): 1024/1024 B legiveis, 0 paginas com erro
loadsafe   (RVA 0x2691BD0): 1024/1024 B legiveis, 0 paginas com erro
```

Nao e' "o decoder nao usa D": e' que ~69% das paginas do `.text` estao ilegiveis nesta sessao
(page guard finer-than-VAD, CP-2). Estatico nao decide; a decisao e' o A/B do TS-003 §B2.

Tambem medido, para nao confundir canal com VM: `mo-rbx-host.exe --attach --exec` roda no
`lua_State` **local** do host (`luaL_newstate`); o canal UM so' serve aos modulos de leitura. O
executor HV-2 2.8.0 executa Luau no pid 19588 (`CANARY_EXEC_SUM=30`, `PLACE=137629355240872`), mas
qual `lua_State` ele usa ainda nao foi estabelecido — e' o primeiro item de B1 no TS-003.

## 5. Hashes

- `mo-rbx-host.exe` `6c1f33e849078adfe06a0f57778a0a2ede71829f012422c8d932bdfac443486f`
- `mo-rbx-ui.exe` `07295a7e39d32ba16d9c0c33f33cfb04aeb34caf9f1325dfa33851c660cf18af` (recompilado
  com `OUT` temporario: hash **identico** ao binario em uso — o codigo novo do encoder seletivo e'
  dead code na UI, e o link reproduzivel elimina)
- `mo-client.dll` `a46c86d16e1bb3537c65748c3e10e8653584f0e9fff5bdda7a4ee7119cf63bb3` (inalterado)

## 6. Ponto fraco declarado

O canario prova que a diferenca de escopo **e' observavel e nao-crashing** dentro da nossa VM; ele
**nao** prova o que o cliente faz. Ate' B1/B2 fecharem, `compile_source_client()` continua **sem
chamador em producao** — de proposito.

## 7. Revisao adversarial (Review_Verdict: APPROVE, 0 blockers / 6 should-fix / 8 nits)

Os should-fix foram aplicados antes do commit, com o numero remedido:

1. `probe_aux_scope.py` dava veredito de escopo com **um** dos dois lados da assinatura (medido:
   `byte_insert=4`, `and_ffff_ff00=0`). Agora exige mascara **e** passo de laco; senao
   `INSUFICIENTE` (exit 3). Na mesma sessao: `LADOS: mascara/insercao=True · passo de laco=True` →
   veredito com os dois lados presentes.
2. `--run-bc` mandava arquivo arbitrario para `luau_load` (que nao valida container): truncamento
   media rc=3 (abort) e SIGSEGV. Guarda de sanidade (>=32 B, primeiro byte 1..64) recusa antes.
3. `compile_source_client()` passou a usar `WordScopeEncoder` sem cobertura: novo teste nativo
   `test_encoding_client_path_equals_blind_encoder` compara byte a byte com `RbxEncoder` —
   `--selftest` vai a **89 pass / 0 fail** (83 Luau + 6 encoder) e o verify-all passa a exigir 89.
4. `aux_tocado_dentro_do_censo` era desigualdade de contagem: substituida por
   `w_palavras_contiguas_e_completas` (307 palavras contiguas, passo 4, == inst+aux).
5. `alinhamento_de_palavra_unico` documentada como propriedade de chunk de **um** proto.
6. `gen_canary.py` passou a exigir `len(checks) == 14` por `assert` — um check removido nao deixa o
   rotulo do gate mentir.