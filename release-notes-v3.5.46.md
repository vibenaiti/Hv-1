# v3.5.46 — CI sem versão fixa, debounce adaptativo por place_id e oráculo de dependência de jogador

Data: 2026-11-16. Verificação: `bash scripts/run_tests.sh` (comando canônico) →
**verify-prod: 129 pass / 0 fail / 0 skip** e **verify-all: 15 PASS / 0 FAIL / 3 SKIP**.

## 1. Nota de release dinâmica (`version.json` + `run_tests.sh`)

- `version.json`: `{"version": "3.5.46", "notes_template": "release-notes-v%s.md", "previous": "3.5.45"}`.
- `scripts/run_tests.sh` extrai versão e template por `sed`, monta `NOTES` e **falha** se a nota da
  versão corrente não existir — não cai para a versão anterior (cair seria verificar a release errada
  em silêncio, que é pior que falhar).
- Medido: `run_tests: version.json = 3.5.46 -> NOTAS=.../release-notes-v3.5.46.md`.

## 2. Debounce adaptativo (`hv_dr.cpp` + `production_optimizer.cpp`)

- `po_place_id_from_log()`: lê o **log da sessão do cliente** (última ocorrência de
  `game_join_loadtime: placeid:` nos últimos 256 KB); se houver `Tearing down` depois dela, devolve
  lobby (0). Justificativa: o censo pode não ter `lua_State`, e o log é o único observável válido nos
  dois estados.
- `po_debounce_timeout_for()`: `place_id == 0` → **5000 ms**; `place_id > 0` → **2000 ms**;
  desconhecido → **5000 ms** (conservador). `--debounce-ms` explícito continua vencendo a política.
- JSON/`stdout` publicam `place_id`, `place_id_known`, `applied_timeout_ms`.
- Medido no cliente vivo: `place_id=137629355240872 known=1 timeout_ms=2000`
  (`log 0.746.0.7461267_..._Player_6AFDE_last.log`); log inexistente → `known=0 timeout_ms=5000`.

## 3. Oráculo de dependência (`lx_check_player_dependency` em `lua_executor.cpp`)

Lê o blob como o `BytecodeBuilder` do Luau escreve (fonte pinada em `C:\hv\luau`): string table →
mapa de userdata → por proto: cabeçalho, typeinfo, instruções e **tabela de constantes**. Uma
constante `LBC_CONSTANT_STRING` carrega o índice na string table; é o único lugar onde "LocalPlayer"
pode existir sem ser comentário. Nenhuma comparação com o texto do arquivo.

- `1` = dependência, `0` = sem dependência, `-1` = **PARSE_ERROR** — e o chamador trata `-1` como
  dependência (blob que não se deixa ler não prova ausência).
- Chaves: `Players`, `LocalPlayer`, `Character`, `PlayerGui`.
- `hv_dr --run`: o scanner roda **antes** do gate; com `--no-player-dep` e dependência detectada o
  loader emite `WARNING: Player dependency detected in bytecode; overriding --no-player-dep`, volta ao
  regime estrito (ALLOW_GO obrigatório) e publica `dependency_override`/`dependency_keys`.
- Medido:

```
return 42                                  blob 41 B    dep=0 keys="-"                    2 us  (0 constantes)
game:GetService("Players").LocalPlayer      blob 145 B   dep=1 keys="Players,LocalPlayer"  6 us  (4 strings, 5 consts)
mesmo script em formato RAW                 blob 145 B   dep=1 keys="Players,LocalPlayer"  9 us
"isto nao e Players nem LocalPlayer"        (string)     dep=0   -> comparação EXATA, não substring
wave_player.luau (Players/LocalPlayer/Character/PlayerGui) -> override ALLOW_GO, dependency_override=true
```

## 4. Overhead medido do scanner (7-9 amostras por blob)

```
blob   10.052 B (300 constantes)   mediana   6 us   (6..10)
blob  101.309 B (2.700)            mediana  40 us   (39..43)
blob   14.612 B (420)              mediana   8 us
blob  162.145 B (4.300)            mediana  61 us   (60..83)
```

Linear em ~0,4 µs/KB: 100 KB custa **40 µs**, ou 0,04 % dos ~110 ms de uma chamada ao alvo. Não há
razão para cachear o resultado.

## Pontos fracos declarados

- O `place_id` vem do **log**, não da memória: enquanto a descoberta de VM falhar (`NO_VM`), ler o
  DataModel não é opção. Um cliente cujo log esteja rotacionado/ilegível cai em "desconhecido" e o
  timeout vai a 5000 ms — conservador, mas mais lento num join já iniciado.
- O oráculo vê **constantes de string**, não fluxo: um script que monte o nome dinamicamente
  (`("Players"):sub(1)`) ou pegue o serviço por outro caminho não é detectado. Ele reduz o risco, não
  elimina.
- `dep=-1` (blob ilegível) força o modo estrito: é fail-closed por desenho, mas significa que um blob
  com formato de outra versão do Luau perde o fallback sem explicar por quê além do `parse_error`.
- A suíte gera os blobs de teste em `C:/hv` (`s_dep_*.luac`); ela é auto-contida, mas escreve fora do
  repo — coerente com o resto do harness, não com um CI limpo.

## Arquivos e hashes

`version.json`, `scripts/run_tests.sh`, `roblox/tool/probes/{hv_dr.cpp,lua_executor.{h,cpp},
production_optimizer.{h,cpp},rcm_selftest.cpp}`, `roblox/tool/verify-prod.sh`,
`roblox/tool/baits/wave_player.luau`.

Binários (`sha256`; rebuild muda o timestamp do PE — fonte: `release-notes-v3.5.46.sha256`):
- `hv_dr.exe`         7f8bbba3b1cba5569561b15c8cb3514bcee3122b288186de18cb3c71ef68155b
- `rcm_selftest.exe`  34787444eddb8b713ccae80fa591ee0629ff5de83d763589e3806ddb3768c045
- `state_scanner.exe` eba7115aacedd4e5934da0881f86986d8b24accc6f1e555c2c560e0c7918d56a

Artefatos do produto (inalterados; exigidos pelo `verify-all.sh`):
- `mo-rbx-host.exe`  6c1f33e849078adfe06a0f57778a0a2ede71829f012422c8d932bdfac443486f
- `mo-rbx-ui.exe`    07295a7e39d32ba16d9c0c33f33cfb04aeb34caf9f1325dfa33851c660cf18af
- `mo-client.dll`    a46c86d16e1bb3537c65748c3e10e8653584f0e9fff5bdda7a4ee7119cf63bb3