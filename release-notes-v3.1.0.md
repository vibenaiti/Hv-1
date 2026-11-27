# HV-2 v3.1.0 — `--attach` do host abre pelo canal user-mode

Data: 2026-11-14 · máquina `SecHex-T0LZZT1` · cliente 0.747.0.7471481 (Fishstrap
`version-4ea8e85481e34f46`) · repo `vibenaiti/Hv-1`

## O que mudou

`mo-rbx-host.exe --attach` abria **`CHAN_HV` (driver) primeiro**. Num host sem driver mapeado isso
devolve `err=1` (`ERROR_INVALID_FUNCTION`) com o cliente vivo — o mesmo defeito que o `hv2ctl` já
tinha corrigido na 3.0.0 e que ficou de fora do host. A ordem agora é **user-mode primeiro**, driver
como fallback, com os **dois erros** no JSON/texto de falha:

```
mo-rbx-host.exe --run <script> --attach            :: UM -> HV (padrao)
mo-rbx-host.exe --run <script> --attach --um       :: so user-mode
mo-rbx-host.exe --run <script> --attach --hv       :: so driver
```

O host imprime a linha `canal=UM pid=<pid>` quando o canal sobe, para o resultado ser auditável.

## Validado (execução real, 2026-11-14)

| comando | resultado medido |
|---|---|
| `--run C:/hv/corpus/2.lua --attach` | `canal=UM pid=13664` · `[log] attach-UM peb=0x3348181000 base=0x7FF6A8AE0000` · saída `test` · exit 0 |
| `--run C:/hv/corpus/2.lua --attach --um` | idêntico ao padrão · exit 0 |
| `--run C:/hv/corpus/2.lua --attach --hv` | `FAIL: nenhum canal abriu (pid=13664) UM="nao tentado" HV="attach falhou (status=0, err=1)"` · exit 1 |
| antes do fix (mesmo script, mesmo host) | `FAIL: canal HV indisponivel: attach falhou (status=0, err=1)` · 2/2 tentativas |

Base do cliente confirmada pela mesma sessão (`0x7FF6A8AE0000`, size `155983872`).

Suíte de regressão (executada depois do fix, cwd do repo):

```
C:/hv/mo-rbx-host.exe --selftest roblox/tests/selftest.luau
selftest: 83 pass, 0 fail, 4014.8 ms          exit 0
```

## Known issues (explícitos)

1. **`game` continua ausente no CLI/`--attach`** — defeito D3 do `docs/COMPAT-HARNESS.md`. Medido
   nesta mesma rodada: `--exec "print(type(game))" --attach` → `game= nil`, `workspace= nil`.
   Ou seja: o canal sobe, mas script externo de hub (que faz `game:HttpGet`) ainda morre em
   `attempt to index nil with 'HttpGet'`. Próxima parte.
2. `--attach` **não** cria thread no alvo nem injeta nada: é canal de leitura/escrita por
   `ReadProcessMemory`. A execução in-process continua separada (`hv_load`).
3. O pid do cliente muda a cada restart — não reusar pid medido.

## Artefatos e hashes

| arquivo | SHA-256 |
|---|---|
| `C:\hv\mo-rbx-host.exe` (novo, 2026-11-14 23:32) | `b1e3d0b83b1d710f0683139c7e50f7cdb9af44673220304534043818809b4950` |
| `C:\hv\mo-client.dll` (payload in-process, inalterado) | `a46c86d16e1bb3537c65748c3e10e8653584f0e9fff5bdda7a4ee7119cf63bb3` |

Código: `roblox/src/mo-rbx-host.cpp` (bloco `--attach`). Build:
`cmd.exe /c "roblox/build/build-host.bat"` → 1.428.480 B.
