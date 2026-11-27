# v3.5.40 — Cache de layout da ABI (94 ms quente), cache de RVA em build real (refutado) e resolvedor de `luau_load`

Data: 2026-11-15. Verificação: `roblox/tool/verify-prod.sh` → **56 pass, 0 fail**.

## Escopo

- **Cache do layout da ABI** (`C:\hv\abi_cache.json`): a sonda grava o layout derivado e as execuções
  seguintes o **re-validam por classe** (ponteiro mapeado / inteiro pequeno / igualdade) contra a
  struct viva; valendo, a sonda é dispensada.
- **Cache de RVAs**: campos novos (`build_version`, `base_address`, `luau_load_rva`) e regras de
  validação novas (prólogo de 4 bytes, base do módulo, além da AOB da âncora e do perfil CallS).
- **Resolvedor de `luau_load`** (`po_resolve_luau_load`): global `loadstring` → `CClosure` → ponteiro
  na imagem → `call rel32` dessa função → candidato; `luau_load_resolution` no JSON.
- **JSON**: `luau_load_resolution`, `rva_cache_validation`, `abi_cache_validation`, `telemetry`
  (com `cal_ms`, `gt_ms`, `abi_ms`, `exec_ms`, `total_ms`).
- **`rcm_selftest`**: `HV_ABI_CACHE` (caminho do cache de layout nos testes).

## Medido — meta de performance batida com o cache de layout

| | frio | quente |
|---|---|---|
| `abi_derivation_ms` | 78–94 | **0** |
| layout | gravado (`{"offset":0,"kind":1}`) | validado por classe, sonda dispensada |
| `total_ms` | 203 | **94** |
| saída | `chunk retornou numero 1` | idem |

94 ms fica **abaixo do teto de 100 ms** pedido; o que sobra é `exec_ms` (63–94), duas chamadas reais
em `f_call` que cache não acelera.

Duas correções que a medição forçou: (a) validação por **valor** nunca funciona — `CallS.func` é um
endereço de pilha por execução; passou a ser por **classe** medida no save; (b) `PROD_MAX_STAGE=8`
trunca a lista de estágios no JSON (declarado nos pontos fracos).

## Medido — cache de RVA numa build REAL: gerado e rejeitado (premissa refutada)

```
geração (0.746 vivo, pid 23736): CALIBRATED 297 ms  throw=0x26360E0 rawrun=0xC6F0 f_call=0x46D1E60
                                 rva_cache.json gravado
validação (execução seguinte, mesma build): validado=0 anchor=1 perfil=0 prologo=0 base=1 → rejeitado
```

Causa medida: **a calibração estrutural não é estável entre execuções da mesma build** — ela escolheu
`f_call=0x96D4D0/rawrun=0x96DD70` às 09h e `f_call=0x46D1E60/rawrun=0xC6F0` às 09h20, porque o
`.text` é decifrado por página sob demanda (23,8%–26,2% legível em execuções diferentes). Logo um cache
escrito numa execução não descreve a outra — e o instrumento rejeita em vez de chamar a RVA errada.
No alvo de controle as regras novas aceitam um cache correto (fixtures) e rejeitam o adulterado.

## Medido — `luau_load`: implementado, e o motivo de não resolver

Cliente vivo em bootstrapping não tem `gt` → `luau_load_resolution.status=FAILED`
(`gt nao reconstruido: sem ambiente global para achar loadstring`). No alvo de controle o global
`loadstring` é closure **Lua** (não `CClosure`) → o resolvedor recusa explicitamente
(`nenhum ponteiro para a imagem em CClosure(...)`). `bytecode_available` segue **false**: só vira true
depois de validado por execução (chunk → `LUA_OK` + `Proto`), o que exige VM viva com `loadstring`.

## Pontos fracos

Ver §5 do doc `roblox/docs/P1.16-abi-cache-luau-load-2026-11-15.md`: lista de estágios truncada em 8;
cache de RVA inútil enquanto a calibração não for determinística; cache de layout nunca exercitado em
build Roblox real; `luau_load` sem validação por execução; validação por classe prova forma e não
semântica; margem de 6% para os 100 ms.

## Hashes dos binários

| binário | sha256 |
|---|---|
| `C:/hv/mo-rbx-host.exe` | `6c1f33e849078adfe06a0f57778a0a2ede71829f012422c8d932bdfac443486f` |
| `C:/hv/mo-rbx-ui.exe` | `07295a7e39d32ba16d9c0c33f33cfb04aeb34caf9f1325dfa33851c660cf18af` |
| `C:/hv/mo-client.dll` | `a46c86d16e1bb3537c65748c3e10e8653584f0e9fff5bdda7a4ee7119cf63bb3` |

`hv_dr.exe`, `rcm_selftest.exe` e `state_scanner.exe` desta rodada em `release-notes-v3.5.40.sha256`.

## Artefatos

`roblox/tool/probes/production_optimizer.{h,cpp}` (cache de layout + resolvedor de `luau_load`),
`lua_executor.{h,cpp}` (`lx_execute_abi_cached`), `production_runner.{h,cpp}` (3 blocos JSON novos),
`rcm_selftest.cpp` (`HV_ABI_CACHE`), `roblox/tool/verify-prod.sh`,
`roblox/docs/P1.16-abi-cache-luau-load-2026-11-15.md`.