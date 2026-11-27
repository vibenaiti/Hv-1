# v3.5.47 — place_id por memória, oráculo de concatenação e erro de sintaxe localizado

Data: 2026-11-16. Verificação: `bash scripts/run_tests.sh` → **verify-prod 140 pass / 0 fail / 0 skip**
e **verify-all 15 PASS / 0 FAIL / 3 SKIP** (nota lida de `version.json`).

## 1. place_id da MEMÓRIA do DataModel

`po_place_id_from_memory(pid, modulo, dm, hint, ...)`:
- **offset derivado, nunca constante por build**: mede o offset por igualdade com uma referência
  (log ou `--place-id`) dentro dos primeiros 0x400 B do DataModel, e grava **só o offset** em
  `C:\hv\place_off.json` (chave = módulo; valor de sessão anterior nunca é cacheado);
- valida o que leu (0 < v < 2^53); valor implausível = offset errado → refuta;
- `hv_dr --run` publica `mem_place_id`, `place_id_off`, `place_id_source` (`memory|log|explicit|none`),
  `place_id_hint` e `place_id_divergence`. **A memória vence o log**; divergência é publicada.

Medido (fixture, placeId=987654321 em DM+0x1A0):

```
descoberta   CENSUS place_mem ok=1 value=987654321 off=0x1A0 hint=987654321 -> timeout_ms=2000
cache        place_off.json = {"module":"rcm_selftest.exe","place_off":416}
divergência  RUN place_id=987654321 fonte=memoria hint=111 div=1 timeout=2000
JSON         place_id=987654321 mem=987654321 src=memory div=true off=0x1A0
```

## 2. Oráculo de CONCATENAÇÃO

`lx_check_concat_dependency`: parser de bytecode com **rastreador de registradores por proto**
(`LOADK`/`MOVE` alimentam, qualquer outra escrita invalida) e resolução no `LOP_CONCAT`
(`regs[B..B+C-1]`). Duas correções que a medição exigiu:

- **o blob do cliente tem opcode CODIFICADO** (`RBX_ENCODE_OP = kOpLookup[op*227]`): comparar o byte
  cru nunca acha `CONCAT`. A rotina detecta por domínio (opcode > 95 só pode ser codificado) e aplica
  `RBX_DECODE_OP` — a mesma rotina serve o blob cru e o do cliente;
- roda **só quando o scanner de constantes devolveu 0** (custo maior), como pedido.

Medido — e uma refutação importante:

```
blob sintético (LOADK R1 "Lo"; LOADK R2 "calPlayer"; CONCAT R0 R1 2)
   CONCAT-UNIT dep=1 sites=1 matched=1 keys="concat:LocalPlayer"   (57 B)
   controle negativo (mesmo blob, CONCAT trocado por RETURN): dep=0 sites=0
compilador real: 5 variantes de fonte com "Lo".."calPlayer"
   TODAS dobradas: dep=1 pela STRING TABLE ("LocalPlayer") e sites=0 (nenhum LOP_CONCAT)
```

Ou seja: **concatenação de literais não sobrevive como bytecode** neste Luau (optLevel=1) — o
compilador a dobra em constante, e o scanner de constantes já a pega. O oráculo de concatenação cobre
o caso em que o folder não atua (operandos vindos de registradores carregados por `LOADK`/`MOVE`),
provado com o blob sintético.

## 3. Erro de sintaxe localizado (dep=-1 nunca cego)

`rbx::compile_source_client_ex` faz **pré-parse com o Parser do Luau** e devolve
`ParseError.getLocation()`; `hv_compile` imprime `line=/col=/msg=`; `hv_dr` captura o stdout via
`STARTFUNC_USESTDHANDLES` e publica no JSON. Medido:

```
fonte "local a = 1\nlocal b = = a\nreturn b\n"
   RUN=FAIL compilacao (line=2 col=10): ... msg='Expected identifier when parsing expression, got '='
   JSON: error=ERROR_COMPILE, parse_error_line=2, parse_error_col=10, exit 1
```

Achado de calibração: `Location.line` do Luau é **0-based** (erro na 3ª linha vinha como `line=2`);
o loader publica 1-based, como o editor do usuário conta.

## 4. Overhead medido do scanner de concatenação (7 amostras, mediana)

```
blob   7.952 B   concat   66 us   const   6 us
blob  82.409 B   concat  100 us   const  38 us     (+62 us = 2,6x)
blob 166.173 B   concat  131 us   const  61 us     (2,1x)
suíte (100 KB)   concat_us=154  const_us=72
```

Linear e irrisório: **+62 µs em 100 KB** contra ~110 ms de uma chamada ao alvo (0,06 %).

## 5. Defeitos encontrados pela própria medição (corrigidos)

- **Literal de caminho com escape**: `"C:\hv\place_off.json"` no fonte C++ — `\h` não é escape válido e
  o MSVC grava sem as barras, então o cache ia para `C:hvplace_off.json` (relativo ao drive) e o
  arquivo “não existia”. Trocado por barras normais (`C:/hv/...`).
- **JSON vazio por desalinhamento de `printf`**: ao inserir `%s`/`%llu` novos, a lista de argumentos
  ficou fora de ordem e o `fprintf` falhou silenciosamente (arquivo de 0 byte, `json.load` estourando
  "Expecting value"). Os campos novos passaram a ser montados num único `%s` (`extra`), e o
  `verify-prod` agora reprova JSON inválido de qualquer bloco.

## Pontos fracos declarados

- O offset +0x1A0 é o da **fixture**; no cliente o DataModel continua inalcançável (`NO_VM`), então a
  leitura de memória nunca rodou contra um DataModel real — o que está provado é o método
  (descoberta por igualdade, validação de plausibilidade, cache por módulo).
- O cache de offset não tem chave de build (só o nome do módulo); se o layout mudar numa atualização,
  o valor lido tende a ser implausível (0 ou > 2^53) e o cache é refutado — mas não há prova de que
  sempre será.
- O rastreador não segue `LOADKX` (índice em AUX) nem fluxo entre protos: concatenação com operando
  vindo de outra função/table fica sem resolução (por isso o unit test é sintético).
- `hv_compile` agora faz pré-parse + compile (duas passadas): custo extra não medido em blobs grandes.

## Arquivos e hashes

`roblox/tool/probes/{lua_executor.{h,cpp},production_optimizer.{h,cpp},hv_dr.cpp,rcm_selftest.cpp}`,
`roblox/src/rbx_compiler.cpp`, `roblox/tool/probes/hv_compile.cpp`, `roblox/build/build-hvdr.bat`,
`roblox/tool/verify-prod.sh`, `version.json`.

Binários (`sha256`; rebuild muda o timestamp do PE — fonte: `release-notes-v3.5.47.sha256`):
- `hv_dr.exe`         79e8fe12c1949a0b06e1689627422ccee0b0651ae3382bdcecae6c46ee491a6c
- `rcm_selftest.exe`  5f0e39b89ec302f5521111b1bcd60a50292b99d49a780fc3a839a7b1fda6e6e1
- `state_scanner.exe` 8da0b7cd52a2040611687fd94438ece82fad13223707b4340570188aa6cde790
- `hv_compile.exe`    963d3fcada5e2611a23033addf3e82cfd6eb41775afb8ccfff6d2b4b9276ba28

Artefatos do produto (inalterados; exigidos pelo `verify-all.sh`):
- `mo-rbx-host.exe`  2d26c1cb19dd5456e4d423d61424dfce9bce65f84bf1b1e111c5eafe9d5d157d
- `mo-rbx-ui.exe`    1d0d3544e3debed2382b4203d99b44f8c7151c5ee892630995ac571cdc1516f6
- `mo-client.dll`    a46c86d16e1bb3537c65748c3e10e8653584f0e9fff5bdda7a4ee7119cf63bb3