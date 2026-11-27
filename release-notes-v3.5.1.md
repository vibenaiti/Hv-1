# HV-2 v3.5.1 — CORRECAO: a lei de encoding de opcode (derivada e provada)

Data: 2026-11-15 · cliente 0.747.0.7471481 / `version-4ea8e85481e34f46` · repo `vibenaiti/Hv-1`

Release **de correcao** da v3.5.0 e sem mudanca de compilacao (nenhum .c/.cpp/.h do painel/CLI
tocado): instrumento novo + lei provada + correcao de um "negativo" publicado errado. Os tres
binarios sao os mesmos.

## O que a v3.5.0 errou

A v3.5.0 afirmou: *"a lei de encoding `finalOpcode = lookup[opcode*227]` NAO descreve esta build"*.
**Errado.** O erro foi de hipotese, nao de medicao: foram testadas as duas **formas ingenuas**

```
L[i] == (i*227) & 0xFF        -> falso   (a multiplicacao NAO esta no valor)
D[L[i]] == i                  -> falso   (por isso as tabelas parecem nao-inversas)
```

e disso se concluiu que a constante nao valia. As duas dao falso porque a multiplicacao esta' no
**indice de L**, nao no valor. Publicar isso foi um erro; a v3.5.1 derruba a afirmacao com a prova
abaixo.

## A lei, provada por `roblox/tool/probes/opcodes_verify.py`

```
L = bytes[256] em RVA 0x7419400   (OpcodeLookupTable)
D = bytes[256] em RVA 0x7419500   (OpcodeDecodeTable = L + 0x100)

L e D sao permutacoes de 0..255                                        true
D[L[(op * 227) & 0xFF]] == op       para TODO op em 0..255             true  <- enc/dec inversos
varredura de TODOS os multiplicadores impares k = 1..255:
    o unico k que satisfaz D[L[(i*k) & 0xFF]] == i e' 227              [227] <- lei UNICA
round-trip pelos 256 opcodes                                          true
```

Medido no pid 20520 (processo novo, mesma build). Lei para o encoder do host:

```c
encoded = L[(op * 227) & 0xFF];   /* bytecode nosso -> bytecode que o cliente executa */
op      = D[encoded];             /* bytecode do cliente -> opcode real do Luau        */
```

`opcodes_verify.py --emit-c` imprime os dois arrays de 256 bytes e os macros prontos para C.

**O que torna isso prova e nao palpite:** a composicao fecha para os 256 opcodes **e** a varredura dos
128 multiplicadores impares mostra que `227` e' o **unico** que fecha. Uma formula que ainda precisa
de "provavelmente e' isso" nao serve para P1.2; esta nao precisa.

## Efeito no plano

P1.2 deixa de ser "derivar a lei" e passa a ser: portar as duas tabelas + aplicar a codificacao no
blob do nosso `Luau::compile`, e achar o endereco de `luau_load` (`loadsafe` RVA `0x2691BD0` caiu em
pagina NAO legivel; tentar `luaVM_load` RVA `0x42C8020` ou rizin sobre o dump) decidindo se o loader
quer o container `RSB1` (RVA `0x68CD6B4`) ou o blob cru. Aceite de P1.2 inalterado: `luau_load`
devolve `0` num chunk de 3 constantes, **sem** executar.

## Arquivos

- `roblox/tool/probes/opcodes_verify.py` (novo; entra no `py_compile` do `verify-all.sh`);
- `roblox/docs/VM-P1-lua_state.md` §6 reescrito (lei + a correcao documentada);
- `release-notes-v3.5.0.md` com a afirmacao marcada como errada e apontando para esta release;
- `roblox/docs/HANDOFF-v5-2026-11-15.md` atualizado (§3.2, §4 P1.2, §7 armadilha 23, §8, §9).

## Hashes (inalterados em relacao a v3.4.2/v3.5.0)

| arquivo | SHA-256 |
|---|---|
| `C:\hv\mo-rbx-host.exe` | `8877ea20aa4f0cadb2bc446163e7641c71ecbf44d7f87596f06f6933501cc210` |
| `C:\hv\mo-rbx-ui.exe` | `f2d36fa4dba4478948b17c2a2d07bcd86902055cf069d052a2e1095eb8ae0a94` |
| `C:\hv\mo-client.dll` (inalterado) | `a46c86d16e1bb3537c65748c3e10e8653584f0e9fff5bdda7a4ee7119cf63bb3` |

Verificacao: `NOTES=release-notes-v3.5.1.md bash roblox/tool/verify-all.sh` (17 PASS / 0 FAIL).
