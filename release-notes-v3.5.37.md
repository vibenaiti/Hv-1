# v3.5.37 — Cliente 0.747 vivo: VM existe no bootstrapping, tabela casou (bug meu corrigido) e aborto de segurança

Data: 2026-11-15. Verificação: `roblox/tool/verify-prod.sh` → **30 pass, 0 fail** (3 SKIP: sem cliente vivo no teste).

## Medido no cliente vivo (pid 20452, Fishstrap `version-4ea8e85481e34f46`, build da tabela)

```
bd:           versao=0.747.0.377 hash=4ea8e85481e34f46  tabela=0
state_auto:   0x27B8A1D40D0            (findstate.py funciona nesta build)
sc_validate:  lua_state=1 gt=1 (ok)    gt=0x27B87E70070   -> a VM EXISTE sem DataModel
ca("typeof"): 977 ocorrencias de bytes, 8 layouts, 0 TStrings validos   (3,93 GB varridos)
.text:        27.897.856 B legiveis de 106.306.588 B (26,2%)            -> calibracao estrutural FAILED
fallback:     f_call=0x7FF7E2FDD6F0 (perfil CallS re-conferido=1; AOB de luaD_throw casa em 0x266A470)
```

## Três defeitos corrigidos (todos expostos pelo cliente vivo)

1. **Hash com prefixo** (`version-4ea8e854…` vs `4ea8e854…` na tabela) → `tabela=-1` numa build que
   estava na tabela. Agora casa por hash: `tabela=0` e o fallback entra.
2. **Atribuição falsa de build**: sem recurso de versão, eu usava o nome do *log do Roblox* — e o alvo
   de controle "casava" a tabela da 0.747. Agora existe `version_trusted` (versão só do próprio módulo;
   hash só do caminho). Medido: alvo de controle volta a `version_source="log"`, `rva_table_loaded=false`.
3. **Segurança**: o isolamento da ABI falhava na linha de base (`0xC0000005 em [rbx-4]`) e o executor
   **ainda chamava** `f_call`. Agora aborta. Medido: `exec_aborted=true`, `test_output=""`, alvo vivo
   (`status=FAILED` com motivo nomeado, 63 ms).

## Quarto veredito de fingerprint (medido)

`VM_SEM_ANCORA` = `lua_State` validado e nenhuma âncora de conteúdo (caso real do bootstrapping do
0.747, onde a VM existe mas o ambiente global ainda não registrou `typeof`). Ordem:
`OK → VM_SEM_ANCORA → NO_VM → GT_LAYOUT → RECONSTRUCTION_ERROR`.

## Sobre a saída do cliente

Após a passada pré-correção o cliente 0.747 não está mais rodando; a passada terminou com
`alive=1` e eu não tinha watcher de exit code — **não atribuo** o encerramento à chamada. O caminho
que chamava sem validar deixou de existir nesta versão.

## Verificação

`verify-prod.sh`: 30 pass / 0 fail, incluindo as novas checagens "alvo não-Roblox não aplica tabela"
e "aborto por segurança quando a CallS não valida". As 3 checagens do cliente vivo ficaram **SKIP**
(nenhum Roblox rodando no momento do teste) — o verde não cobre o caminho vivo nesta execução.

## Pontos fracos

Ver §5 do doc `roblox/docs/P1.13-live-0747-fixes-2026-11-15.md`: `VM_SEM_ANCORA` confia no estado
recebido; nesta build o `f_call` vem da **tabela** (herdada e conferida, não derivada) porque só 26,2%
do `.text` está legível; a saída do cliente ficou sem causa; sem cliente as checagens vivas ficam SKIP;
a rede está bloqueada para o join (`10.110.101.222:5052` timeout), então o log de execução do snippet
no cliente vivo continua pendente do ambiente.

## Hashes dos binários

| binário | sha256 |
|---|---|
| `C:/hv/mo-rbx-host.exe` | `6c1f33e849078adfe06a0f57778a0a2ede71829f012422c8d932bdfac443486f` |
| `C:/hv/mo-rbx-ui.exe` | `07295a7e39d32ba16d9c0c33f33cfb04aeb34caf9f1325dfa33851c660cf18af` |
| `C:/hv/mo-client.dll` | `a46c86d16e1bb3537c65748c3e10e8653584f0e9fff5bdda7a4ee7119cf63bb3` |

`hv_dr.exe`, `rcm_selftest.exe` e `state_scanner.exe` desta rodada em `release-notes-v3.5.37.sha256`.

## Artefatos

`roblox/tool/probes/build_detector.{h,cpp}` (`version_trusted`, hash sem prefixo),
`state_fingerprinter.{h,cpp}` (`VM_SEM_ANCORA`), `lua_executor.{h,cpp}` (aborto por isolamento não
validado), `production_runner.{h,cpp}` (expõe `exec_aborted`, fingerprint informativo com estado),
`state_scanner.cpp` (`--discover-tstring`, `--regions`), `roblox/tool/verify-prod.sh`,
`roblox/docs/P1.13-live-0747-fixes-2026-11-15.md`.