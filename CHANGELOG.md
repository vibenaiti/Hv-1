# CHANGELOG — HV-2 (executor nativo para o cliente Roblox)

Formato: versao, escopo, hashes medidos. Cada tag e' anotada; as notas longas vivem em
`release-notes-vX.Y.Z.md`. Hashes: `mo-rbx-host.exe` / `mo-rbx-ui.exe` / `mo-client.dll`.

## v3.5.7 — 2026-11-15 — P1.2a: lei de encoding materializada no caminho de compilacao
- `rbx_bytecode_enc.h` (gerado por `gen_bytecode_enc.py`): tabelas `kOpLookup`/`kOpDecode` (sha256
  do par `7ff2d7f1…c4b70`) + `RBX_ENC_WORD`.
- `rbx_compiler.cpp`: `RbxEncoder : Luau::BytecodeEncoder` e `compile_source_client()` (blob
  codificado) separado de `compile_source()` (blob cru da nossa VM); `__declspec(noinline)` na lei.
- `--selftest`: 88 pass / 0 fail (83 Luau + 5 encoder: lei 256/256, round-trip com AUX, tamanho,
  identidade materializada, mutacao k=1).
- Build: host `e76e1fae…b7ab` / ui `07295a7e…18af` / mo-client.dll `a46c86d1…6bb3`.
- Risco aberto: assimetria AUX (o teste decodifica todas as palavras; se o decoder do cliente tocar
  so' posicoes de instrucao, AUX corrompe) — MUST-MEASURE em P1.2b.

## v3.5.6 — recover_client so' lanca o cliente com `--launch` explicito (sem compilacao)
## v3.5.5 — recover_client.py + RECOVER-CLIENT.md versionados, guarda de 1 instancia (sem compilacao)
## v3.5.4 — gate do verify-all reentrante (temp por pid), lock de .obj/.exe vira SKIP (sem compilacao)
## v3.5.3 — verify-all distingue precondicao de ambiente (SKIP) de regressao (FAIL) (sem compilacao)
## v3.5.2 — findstate elege a lua_State pelas globais do engine, nao so' pelo threadCount (sem compilacao)
## v3.5.1 — correcao: lei de encoding derivada e provada (`D[L[(op*227)&0xFF]]==op`, 227 unico k)
## v3.5.0 — P1.1: lua_State do cliente por leitura, 5/5 testes independentes

Todas as versoes v3.5.2..v3.5.6 tem binarios identicos aos da v3.5.1
(`8877ea20…c210` / `f2d36fa4…0a94` / `a46c86d1…6bb3`).
