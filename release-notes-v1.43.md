# HV-1 v1.43 — ROTA D (array de nós) refutada na fase 1; threads por amostra COMPLETA (117 × 3) com 0 RIPs no módulo; as duas formas do canônico medidas

Ordem (v1.42c): ROTA D = assinatura de **array de nós** por conteúdo (bloco com ≥8 chaves `TString`
validadas, chave `game` com `tt==8` e `value_ptr == DataModel`) → dono do bloco → LuaTable → `L+0x78` → `L`.
Se D falhar, ROTA C. D3: rodar as **117** threads (não 12) em 3 instantes.

Estado re-medido: `client_ready rc=0`; `aob_live dm ok=true` (dm=0x276AA809EC0 nesta sessão);
`hv2ctl scripts=14`; sem VA constante (tudo redescoberto no instante do uso).

## 1. D1 ROTA D — **REFUTADA na FASE 1**: não existem `TString` validáveis nesta build

Probe: `roblox/tool/probes/d1_node_array.py` (fase 1 = varredura de deslocamentos do cabeçalho × 2 regras).

Regras testadas, por **base = texto − off** com `off ∈ {0x8, 0x10, 0x18, 0x20}`:
- **R1** (modelo do skill): `[0]` na imagem do módulo + `len` u32 em `+0xC` + texto em `+0x10`;
- **R2** (modelo "data pointer"): `[0]` na imagem do módulo + `len` u32 em `+0x8` + ponteiro de dados em
  `+0x10` apontando para o texto.

```
RAD regioes_RW=799 MB_totais_varridos=1900.9 modulo=[0x7FF7C6BC0000,0x7FF7CFF28000) dm=0x276AA809EC0
RAD F1 hits_por_anchor={ b'game\x00\x00\x00\x00':122, b'workspace':308, b'typeof':966,
                         b'__index':748, b'Players':2136, b'DataModel':1223 } ms=4870
RAD F1 anchor=... off=0x8 R1=0 R2=0 | off=0x10 R1=0 R2=0 | off=0x18 R1=0 R2=0 | off=0x20 R1=0 R2=0     (nos 6 anchors)
RAD F1 TStrings_validados_total=0
RAD VERDICT SEM_TS_NA_BUILD (total=0 < min=8); a assinatura de array de nos NAO e' testavel sem eles.
RAD leituras_ok=24440 falhas=0 bytes_lidos=1.994.719.144 (1902,3 MB)
```

**2 execuções idênticas** (run 2: 122/304/966/748/2141/1233 hits, `TStrings_validados_total=0`, 1903,1 MB,
`24478` ok / `4` falhas). Ou seja: **5.503 ocorrências de texto** e **0** delas é um `TString` com o cabeçalho
documentado, em **8 combinações (4 offsets × 2 regras)**. O bloco de nós (a assinatura da ROTA D) não é
testável sem eles: a fase 2/3/4 nem chega a rodar — e isso é medição, não "0 candidatos".

### A explicação já está lida byte a byte (da nota v1.42 §1.4, aqui reconfirmada pela contagem)

Os nomes vivem em **tabelas de string de bytecode** (`<u8 len><bytes>` concatenados):

```
000002769E33E798: 0853657474696e67730d42696e646162   \x08"Settings" \x0d"Bindab"
000002769E33E7C8: 5f5f696e6465780013f7010802010000   "__index" \x00 ...
```

Não há cabeçalho de 16 B antes do texto e o byte anterior é o **comprimento** (`\x07`/`\x08`/`\x0d`). Um
gate "TString antes do texto" reprova 5.503 hits — e é isso que se mede.

## 2. D3 — amostra COMPLETA de threads: **117/117 × 3 instantes, 0 RIPs no módulo**

Probe: `roblox/tool/probes/d1_threads_rip.py` (`SuspendThread → GetThreadContext(CONTEXT_FULL, buffer
alinhado a 16) → ResumeThread`; nunca `SetThreadContext`).

```
instante 1: threads_do_alvo=117 CONTROLE positivo ret=1 err=18 rip=0x7ffdb9c8f4a4 -> FUNIL contextos=117 sem_contexto=0 RIP_no_modulo=0 RIP_fora_do_modulo=117
instante 2: idem (CONTROLE positivo ret=1) -> RIP_no_modulo=0 RIP_fora_do_modulo=117
instante 3: idem (CONTROLE positivo ret=1) -> RIP_no_modulo=0 RIP_fora_do_modulo=117
```

Leitura honesta: com a amostra completa (não 12) e em 3 instantes distintos, **nenhuma** thread do cliente
está dentro do módulo; o controle positivo passa nas 3 e a contraprova do instrumento (`buffer+8` →
`ret=0 err=998`) segue medida na nota v1.41 §2. A hipótese da ordem ("o VM roda em rajadas") **não se
materializou em 3 amostras** — a rota ortogonal está vazia neste estado, e é o que se publica.

## 3. D5 — as DUAS formas do canônico (medidas)

```
FORMA COM BUILD (commit 7450474, cliente em jogo): **VERDE**
  14 suites, 687 pass, 0 suite com fail
  verify-all: 20 PASS / 0 FAIL / 0 SKIP     EXIT=0   WALL_S=693
FORMA --no-build (commit 8dd7bda):
  14 suites, 651 pass, 0 suite com fail
  verify-all: 14 PASS / 0 FAIL / 0 SKIP     (rodado standalone: rc=0)
```

Na forma `--no-build` o agregado teve **1 flake** num check de `verify-compat`
(`FAIL selftest 89/0 got=[1] want=[0]`), e o MESMO check, rodado sozinho depois:
`C:/hv/mo-rbx-host.exe --selftest roblox/tests/selftest.luau → RESULT: 89 pass / 0 fail (4004,4 ms) rc=0`
e `verify-compat.sh --no-build → TOTAL: 53 pass, 0 fail, 0 skip rc=0`. Flake de contenção, declarado — não
"verde por omissão".

Os dois defeitos de desenho da v1.42 (pin do `bridge_target` e o offset dos filhos no `DM_FUNCIONAL`) ficam
corrigidos; nesta rodada o pin foi re-gravado (`91971d37…`) e a asserção do `--no-build` ganhou o guarda de
ordem (binário mais novo que a nota → **SKIP com o motivo**, em vez de alternar verde/vermelho).

O comando canônico em **um só passo** não cabe no foreground deste shell (teto **419 s** contra wall medido
**422–693 s**, 5 execuções): a evidência vem do processo em background, lido linha a linha.

## 4. Mapa de proteção (re-publicado, agregado por `(Type, Protect)`)

```
regioes=5699
Type=0x0       Protect=0x1    regioes=191   MB=134153889.3  <- MEM_FREE (espaco livre; NAO e' heap)
Type=0x20000   Protect=0x0    regioes=411   MB=61054.9      <- MEM_PRIVATE sem acesso (o que o protetor esconde)
Type=0x20000   Protect=0x4    regioes=677   MB=1816.5       <- MEM_PRIVATE RW (heap do cliente: o que eu varro)
Type=0x40000   Protect=0x4    regioes=63    MB=413.2        <- MEM_MAPPED RW
Type=0x1000000 Protect=0x20   regioes=104   MB=146.7        <- imagem executavel do cliente
Type=0x1000000 Protect=0x2    regioes=316   MB=103.7
Type=0x40000   Protect=0x1    regioes=1593  MB=74.2
```

## 5. Tabela de rotas (v1.43)

| rota | resultado | número | controle positivo |
|---|---|---|---|
| **D1 ROTA D** (array de nós) | **REFUTADA na fase 1** | 6 âncoras, **5.503 hits**, **0 TString validados** em 8 combinações (4 offsets × 2 regras); 1902,3 MB; `24440` ok / `0` falhas; 2 execuções idênticas | **PASSEI** (o validador de TString tem par plantado aceito e `0x1`/`texto-0x10` recusados — nota v1.42 §1.2) |
| **D1 ROTA C** (TString → slot → holder) | **REFUTADA** | idem (mesma família de blobs, hex publicado) | **PASSEI** (idem) |
| **D3** threads (amostra completa) | **0 RIPs no módulo** | **117/117** contextos em **3** instantes; `RIP_no_modulo=0`, `117` fora; controle positivo `ret=1` nas 3 | **PASSEI** |
| **D2** temporal | **NÃO EXECUTÁVEL** (sem L) | — | **PASSEI** (do predicado) |
| **D4** E3 data-only | **NÃO ENTREGUE** (depende de D2) | — | — |
| **D5** higiene | **as duas formas medidas** | com build `20 PASS/0 FAIL` EXIT=0; `--no-build` `14 PASS/0 FAIL` rc=0 | **PASSEI** |

## 6. Pontos fracos numerados

1. **A ROTA D parou na fase 1** e por isso não houve contraprova de outra classe sobre um `L` (não havia `L`
   para contraprovar): o que existe é a tabela cruzada de deslocamentos (8 combinações) e a contagem de
   hits — refutação por medição, declarada como tal.
2. **O validador de `TString` é do modelo do skill** e o seu controle positivo é **construído** (plantado
   por mim, com a minha convenção de `[0]` na imagem do módulo). Se a build usar outro cabeçalho, o
   "0 validados" seria artefato meu — por isso publiquei 4 offsets × 2 regras (8 combinações), todas 0, e o
   **conteúdo** que produziu os zeros (as tabelas de string de bytecode, com o byte de comprimento).
3. **Threads: 3 instantes é amostra, não cobertura.** `0` em 3 × 117 não prova que nenhuma thread entre no
   módulo em nenhum momento; prova que não entrou nos 3 instantes medidos (com o instrumento validado).
4. **1 flake de contenção** no agregado `--no-build` (compat/selftest 89/0), com a re-execução isolada verde
   publicada — não escondido nem convertido em verde.
5. **D2/D4 seguem bloqueados** pelo vermelho central (a VM), que agora acumula **6 classes refutadas**
   neste par de rodadas: `tt==9`; agulha de trás para frente; predicado de 3 saltos; DataModel como valor
   adjacente à chave; threads/RIP; TString interned (ROTA C/D).
6. O comando canônico em um passo **não cabe no foreground** deste shell (419 s × 422–693 s) — a evidência
   do agregado vem de processo em background.

## 7. O que NÃO foi entregue

- `lua_State` localizado (ROTA D refutada na fase 1; C refutada; B/D3 vazias) → **D1 vermelho**.
- D2 (sem sujeito) e D4/E3 (depende de D2).
- A contraprova de outra classe das ROTAS C/D (não houve candidato a contraprovar).
- Bump de versão: **não** (sem aceite).

## 8. Decisão (uma linha)

**(b) manter o skip estreito em `players=1`** — mantida: (a) custa a sua sessão e não move o vermelho (a VM).
