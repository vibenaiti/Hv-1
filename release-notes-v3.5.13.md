# HV-2 v3.5.13 — LIVE-FLASH no cliente: primitiva validada com numero PREVISTO (veredito do load segue aberto)

Data: 2026-11-15 · cliente `version-4ea8e85481e34f46` (pid 25540) · repo `vibenaiti/Hv-1` · **sem
mudanca de compilacao dos tres binarios publicados**.

| binario | sha256 |
|---|---|
| `mo-rbx-host.exe` | 6c1f33e849078adfe06a0f57778a0a2ede71829f012422c8d932bdfac443486f |
| `mo-rbx-ui.exe` | 07295a7e39d32ba16d9c0c33f33cfb04aeb34caf9f1325dfa33851c660cf18af |
| `mo-client.dll` | a46c86d16e1bb3537c65748c3e10e8653584f0e9fff5bdda7a4ee7119cf63bb3 |

## 1. Disparo real (--inject-flash) no cliente protegido

Alvo escolhido por LEITURA de codigo, nao por chute de RVA: `0x26904E0` e' `lea rax,[rdx+rcx]; ret`,
logo o retorno e' aritmetica exata dos dois primeiros argumentos.

```
execucao 1: esperado 0x88E0A110 · medido 0x88E0A110 · poll 0 ms  · dispatch 12 · alvo vivo
execucao 2: esperado 0x1BAEA110 · medido 0x1BAEA110 · poll 15 ms · dispatch 8  · alvo vivo
            aux_status=PREDICT_EQ · cenario=A · FLASH=PASS · exit 0
```

`--expect-arith` calcula o esperado em tempo de execucao (a pagina do chunk so' existe na hora):
`expect = (chunkname_va + state_va) & 0xFFFFFFFF`.

Artefato: `C:\hv\flash_result.json` (pid, timestamp, eax_value, expect_eax, target_kind,
aux_status, cenario, dispatch_count, poll_elapsed_ms, process_alive_at_read).

## 2. O que ficou provado

- O detour de 311 B entra em `user32!PeekMessageW` do cliente protegido e volta.
- Os 5 argumentos chegam na ordem da ABI x64: `rcx` (lua_State de `findstate.py`) e `rdx`
  (chunkname) confirmados individualmente — os dois estagios trocam apenas `r8`/`r9` e devolvem o
  mesmo numero, o que `lea rax,[rdx+rcx]` explica e mais nada explica.
- Resultado publicado em secao compartilhada (`NtMapViewOfSection` status `0x0`) e lido em 0-15 ms.
- O alvo sobrevive as duas chamadas: a cascata (`ran=2`) nao mata o cliente.

## 3. Achado novo (decoder)

16 referencias RIP-relativas a `OpcodeLookupTable` (`0x7419400`), em dois clusters identicos
(`0x26A9C0B..0x26A9FBC` e `0x26B678B..0x26B6CB4`). O site de decodificacao troca **so' o byte baixo**
da palavra de 32 bits (`and ecx,0xFFFFFF00` + `or ecx,eax` + `mov [r15-8],ecx`), usando
`D_table[opcode]` via `0x26904E0`. O nosso encoder tambem so' toca o byte baixo de palavras de 32 bits
(invariante 2 de `gen_canary.py`) — fase compativel. O ESCOPO do laco (todas as palavras x so'
opcodes) ainda nao foi medido ate' o fim.

## 4. Nao fechado

Veredito do `luau_load` (eax). O RVA continua desconhecido: `0x2691BD0` esta' refutado (v3.5.11) e
nao existe "RVA correto medido" para substitui-lo. Proximo passo real: medir o escopo do laco do
decoder (fecha a pergunta de AUX por mecanismo) e identificar o `luau_load` pela cadeia do container
(`0x2691BD0` recebe struct com `+0x18/+0x30/+0x38=data/+0x40=tamanho/+0x48`).