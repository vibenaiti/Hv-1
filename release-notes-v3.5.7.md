# HV-2 v3.5.7 — P1.2a: a lei de encoding de opcode materializada no caminho de compilacao

Data: 2026-11-15 · cliente 0.747.0.7471481 / `version-4ea8e85481e34f46` · repo `vibenaiti/Hv-1`

Release **com mudanca de compilacao** (host e UI recompilados). O encoder do cliente deixa de ser
so' uma lei provada por sonda Python e passa a existir como codigo: tabelas geradas + macro por
palavra + `Luau::BytecodeEncoder` no 4o argumento de `Luau::compile`, com a propriedade provada
**dentro do binario** pelo `--selftest`.

## O que entrou

1. `roblox/include/rbx_bytecode_enc.h` — **gerado** por `roblox/tool/gen_bytecode_enc.py` a partir
   do JSON de `opcodes_verify.py <pid> --emit-c`. Nenhum byte de tabela foi digitado a mao. O
   cabecalho carrega comando, pid, base, RVAs e `sha256(L||D)` =
   `7ff2d7f1067841144bcf88678a8bd15364652419f84d73b4262fd1faec2c4b70`.
   `kOpLookup` e `kOpDecode` sao `static const unsigned char[256]`, e o macro e'
   `RBX_ENC_WORD(w) = ((w) & ~0xFFu) | kOpLookup[(((w) & 0xFFu) * 227) & 0xFFu]`.
2. `roblox/src/rbx_compiler.cpp` — `RbxEncoder : Luau::BytecodeEncoder` (encode palavra a palavra)
   passado no 4o argumento de `Luau::compile`; `rbx_encode_word` com `__declspec(noinline)` (MSVC,
   nao GCC: nada de `__attribute__`); `rbx_decode_word`; `compile_source_client()`; e o selftest
   nativo `enc_selftest()`.
3. `roblox/tool/audit_encoder_text.py` — prova que a lei esta' **no .text** do binario (assinatura
   `6b c1 e3 81 e1 00 ff ff ff 0f b6 d0 48 8d 05` = `imul eax,ecx,0E3h; and ecx,~0FFh; ...`).
4. `roblox/tool/verify-all.sh` — selftest passa a exigir `88 pass / 0 fail` (83 da suite Luau +
   5 testes nativos) e `gen_bytecode_enc.py`/`audit_encoder_text.py` entram no `py_compile`.

## Testes nativos novos (5, contados no total do `--selftest`)

| teste | o que prova | medido |
|---|---|---|
| `test_encoding_law_256_256` | `D[L[(op*227)&0xFF]] == op` pelas funcoes de producao | **256/256** |
| `test_encoding_chunk_roundtrip_aux` | chunk com AUX: `encoded != raw` **e** `decode(encoded)==raw` byte a byte | 31 bytes de opcode, **0 divergencias**, AUX medidos: `LOADK=5 GETIMPORT=2 NEWTABLE=1` |
| `test_encoding_blob_size_preserved` | tamanho preservado | 254 bytes = 254 bytes |
| `test_encoding_identity_materialization` | `return 1` com e sem encoder: `encoded != raw`, tamanho igual, inverso por palavra | 41 bytes, 3 bytes de opcode, **0 divergencias** |
| `test_encoding_mutation_k1_not_inverse` | com `k=1` o decoder **nao** restaura (senao a lei estaria sendo ignorada) | **3/3** bytes alterados sem inverso |

sha256 dos blobs medidos no selftest (chunk com AUX):

```
sha256 cru     = 8c19b704d309c43eb0a510f0afbba224ab2bb134092fb3811d88487e055aa98e
sha256 encoded = ef00e16b32305750ae0e8f95851d91c0d28ca0ee5908fbd760a5039456865c41
```

## Decisao de desenho (e por que)

`compile_source()` continua devolvendo o blob **cru**: e' o que a NOSSA VM (Luau open-source pinado
em `C:/hv/luau`) consome, e ela **nao tem a tabela D**. Codificar nesse caminho quebraria selftest,
`--run`, `--exec`, `loadstring` e `loadfile`. O blob codificado sai por `compile_source_client()`,
que e' o que o `luau_load` do **cliente** espera — consumido em P1.2b.

Decoder de blob inteiro nao existe de proposito: a `encode()` roda **por funcao** sobre a array de
instrucoes; header e string table nao sao codificados. Logo o inverso e' por palavra e so' vale
dentro da regiao de instrucoes.

## MUST-MEASURE herdado para P1.2b

`BytecodeBuilder::finalize()` chama `encoder->encode(insns.data(), insns.size())` sobre a array
**inteira**, o que inclui as palavras **AUX** (constante de `LOADK`/`GETIMPORT`, tamanho de
`NEWTABLE`, ...). Ainda nao medimos se o decoder do cliente aplica `D` tambem as palavras AUX. Se
nao aplicar, codificar AUX corrompe o chunk. Este selftest cobre **round-trip por palavra**, nao a
semantica do `luau_load` do cliente. Registrado no comentario de `rbx_compiler.cpp` e no relatorio.

## Auditoria binaria (premissa falsa descartada)

Procurar o literal 227 no **buffer de bytecode** nao faz sentido: o buffer contem os bytes de
opcode ja' permutados por `L`, nunca o multiplicador. A presenca auditavel e' no **codigo**:

```
roblox/tool/audit_encoder_text.py C:/hv/mo-rbx-host.exe
  ocorrencias = 1 (offset 0x5d40); imul imm 0xE3 no arquivo = 1   -> PASS
controle negativo (mo-rbx-ui.exe, build anterior) = 0 -> FAIL     (a assinatura so' aparece
                                                                   depois desta release)
```

Nota medida: em `mo-rbx-ui.exe` as **tabelas** estao presentes (256 B de `L` e de `D`, achadas por
assinatura), mas a funcao `rbx_encode_word` foi **podada** pelo linker — nada a referencia na UI
ainda (`compile_source_client` so' e' usado em P1.2b). O alvo da auditoria e' o host, que roda o
`--selftest`.

## Hashes (novos — esta release recompila host e UI)

| arquivo | SHA-256 |
|---|---|
| `C:\hv\mo-rbx-host.exe` | `e76e1faedfe9fcc3cc15f5e9b41fc63b8b10699bfc3526832ffce2ea11a6b7ab` |
| `C:\hv\mo-rbx-ui.exe` | `07295a7e39d32ba16d9c0c33f33cfb04aeb34caf9f1325dfa33851c660cf18af` |
| `C:\hv\mo-client.dll` (inalterado) | `a46c86d16e1bb3537c65748c3e10e8653584f0e9fff5bdda7a4ee7119cf63bb3` |

Verificacao: `NOTES=release-notes-v3.5.7.md bash roblox/tool/verify-all.sh`.
Nesta rodada o unico check que fica **PENDENTE-PUSH** e' `HEAD == origin/main`: o commit desta
release e' local por decisao do dono (so' sobe depois do Review_Verdict APPROVED). Os 16 demais
checks passam.

Vault: `HV-2-RESUME-v5.md` §1 e §4 atualizados nesta etapa.