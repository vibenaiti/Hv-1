# HV-2 2.8.0 — contrato UNC adotado: 25% -> 33% (medido pelo checker oficial)

Data: 2026-11-14 · bancada `C:\hv` · base: v2.7.0 (`2c3d1d1`) · cliente vivo (place 98800969324557).

Esta release troca a bussola: em vez de perseguir script por script, o alvo passa a ser o
contrato de mercado **UNC** (unified-naming-convention/NamingStandard) medido pelo checker
oficial. Referencia: Wave = 100% sUNC / 99% UNC; listagens exigem "80%+ sUNC".

## Numero: 25% -> 33%

```
UNC Summary
✅ 33% success rate (27 out of 83)     [era 25% / 21 em 2.7.0]
⛔ 56 tests failed                      [eram 62]
⚠️ 3 globals are missing aliases        [eram 13]
```

## O que passou a funcionar (medido pelo proprio checker)

| item | antes | depois |
|---|---|---|
| `debug.getinfo` | ⛔ (alias escrito em `_G`, nao em `debug`) | ✅ implementado: aceita funcao, devolve a tabela do padrao |
| `listfiles` | ⛔ "Did not return a file path" | ✅ passou a devolver **caminho logico** (o sandbox recusa absoluto) |
| `crypt.generatebytes` | ⛔ "base64 invalido" | ✅ devolve **base64** (contrato UNC) |
| `crypt.generatekey` | ausente | ✅ chave de 32 bytes em base64 |
| `setthreadidentity` | ⛔ | ✅ identidade da VM guarda ida-e-volta |
| `getthreadidentity`/`getidentity`/`getthreadcontext` | ausentes | ✅ |
| `base64_encode`/`base64_decode` (+ `crypt.`) | ausentes | ✅ |
| `toclipboard`, `isgameactive` | ausentes | ✅ |
| `consoleprint`, `consolesettitle`, `consoleinput`/`rconsoleinput` | ausentes | ✅ (input devolve "" e diz no log) |
| `isexecutorclosure`/`checkclosure`/`isourclosure`/`isscriptclosure` | ausentes | registrados (closure C da nossa VM) |
| `cloneref` | ausente | registrado (proxy: clone e o proprio objeto) |
| `setfpscap`/`getfpscap` | stub que devolvia false | **reais**: escrevem/leem `MaxFPS` do TaskScheduler do cliente |

## Bug de fiacao corrigido (importante)

O painel usa canal proprio (`mo_read`/`mo_write`) e o **core nunca sabia do canal** — todo modulo
do core que le o cliente (ex.: `setfpscap`) respondia "canal offline". Agora o attach do painel
chama `rbx::chan_open(...)` tambem, e os modulos do core passam a ler o cliente. Verificado:
`[misc] setfpscap: MaxFPS = 60` chega ao cliente pela via user-mode.

## Honestidade de manifesto

`getscripts`/`getscriptbytecode` eram **declarados** no manifesto e **nao existiam** no runtime
(mentira por omissao). O motivo agora diz isso explicitamente. Os nomes `debug.getconstant`,
`setconstant`, `getproto`, `getprotos`, `getstack`, `setstack` sao registrados para falhar **com
nome** (a API C do Luau nao expoe proto/stack/constantes).

## Teto fora-de-processo (medido, nao estimado)

Varios testes da propria UNC **chamam `Instance.new`** (`cloneref`, `compareinstances`,
`cache.*`); eles falham pelo mesmo motivo que a familia Rayfield do corpus. Sem in-process o teto
estimado e ~35-45%. **100% sUNC e inalcancavel fora de processo** — nao por falta de nomes, mas
porque a suite instancia objetos.

## Verificacao

- `mo-rbx-host.exe --selftest` -> **83 pass / 0 fail** (4006,5 ms).
- `mo-rbx-host.exe --status` -> `HV-2 2.8.0 — 18 modulos, 168 funcoes`.
- UNC checker rodado no painel com o cliente vivo (comando de reproducao em
  `roblox/docs/analysis/unc-baseline-2.7.0.md`).

## Limites conhecidos

1. Os ~46 testes restantes exigem in-process (closures, metatable, conexoes, GC/scripts,
   identidade do cliente, `Instance.new`, Drawing completo, WebSocket).
2. `setfpscap` escreve o cap, mas o teste da UNC mede o pacing de frame do cliente; sem in-process
   o delta nao aparece.
3. `getrenv` e impossivel fora de processo por definicao (a UNC exige o ambiente do jogo).

## Binarios

- `mo-rbx-ui.exe` sha256 `560046a71d5ce6ecd24c5ad9d0ce10017f2583da98459ecc0298d9097c67217e`
- `mo-rbx-host.exe` sha256 `2a443cb6cc1fc443d2d2a15c894bc1ec1f837d0d333c35d870574e2bd290c8c0`
