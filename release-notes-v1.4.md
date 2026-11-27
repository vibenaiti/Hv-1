# HV-1 v1.4 — "Wave Platform" (Editor, Cloud, Analytics)

Data: 2026-11-17
Base: v1.3 (228/228 prod + 39/39 wave + 30/30 composer + 35/35 secure). **Sem regressão:** as quatro
suítes anteriores seguem verdes; gate novo `verify-dist.sh` **29 pass / 0 fail / 0 skip**.

## O que entra

### 1. Wave Editor (IDE)
- `hv_dr --editor [--out x.json]` -> `EDITOR_OK: N nodes loaded -> NB JSON` + render da topologia.
- Modelo de grafo (`rbx_editor.cpp`, sem Lua): nodes com posição, arestas, validação nomeada
  (`E_CYCLE`, `E_UNKNOWN_KIND`, `E_NO_PARAM`, `E_DUP_ID`, `E_DANGLING_EDGE`, `E_EMPTY`).
- Duas exportações: documento do editor (com posições) e JSON do **composer** (ordem da cadeia) ->
  editor vira wave executável. Medido: 3 nodes -> 378 B de JSON; 227 B de JSON do composer.
- API no VM: `hv1.editor.default/add_node/connect/validate/render/to_composer_json/nodes`.

### 2. Wave Cloud (Sync)
- `hv_dr --cloud-sync --waves <dir> --origin <url>` -> `CLOUD_SYNC: N waves uploaded, M wave downloaded`.
- Delta real: manifesto `wave -> sha256` local x remoto; nada re-sobe igual, nada re-baixa igual.
  Medido: A envia 2 -> 2a passada 0 (unchanged=2) -> B baixa 2 -> alterar 1 wave em A sobe 1.
- Download verifica o sha do manifesto antes de gravar; origin fora = `CLOUD_ERR` (não finge sync).

### 3. Wave Analytics (Insight)
- `hv1.telemetry.publish(caminho, usuario)` grava um evento por instância; `--analytics --events <dir>`
  agrega e publica dashboard HTTP próprio (`/` e `/analytics.json`).
- Medido: `ANALYTICS_OK: 3 users, 3 waves, avg_cpu=0.01ms/frame`, primitivas afk=150 e teleport=150,
  dashboard HTTP 200 na URL.

## Números (medidos)

| Medida | Valor |
|---|---|
| Gate v1.4 `verify-dist.sh` | **29 pass / 0 fail / 0 skip** (--no-build; 32 com build) |
| Gate v1.3 `verify-secure.sh` | 35 pass / 0 fail |
| Gate v1.2 `verify-composer.sh` | 30 pass / 0 fail |
| Gate v1.1 `verify-wave.sh` | 39 pass / 0 fail / 1 skip |
| Suíte v1.0 `verify-prod.sh` | **228 pass / 0 fail / 0 skip** |
| Editor: 3 nodes | 378 B (editor) / 227 B (composer) |
| Cloud delta | 2 up -> 0 up (unchanged) -> 2 down -> 1 up (só a alterada) |
| Analytics | 3 users, 3 waves, avg_cpu 0.01 ms/frame, dashboard HTTP 200 |
| Ace v1.4 | 16 PASS / 0 FAIL (blob 4286 B) |

## Correções nascidas da medição

1. `memset` sobre `AnAgg` (tem `std::map`) -> **segfault exit 139** antes de agregar; trocado por
   limpeza campo a campo.
2. Parser de primitivas cortava na primeira vírgula e perdia metade dos usos; agora lê o bloco `{...}`
   balanceado.
3. `os.getenv` não existe no Luau -> config por ambiente passa por `hv1.env(name)`.

## Limites declarados

1. Editor **sem GUI arrastável** nesta bancada: modelo, validação e round-trip medidos; o gesto de mouse
   é do painel.
2. Cloud sem conta/auth/TLS: `origin` é confiança operacional.
3. Analytics é agregação local de arquivos de evento (3 "usuários" = 3 arquivos), não serviço global.
4. `avg_cpu` = média de uma amostra por publicação (não é série temporal).
5. `mo-client.dll` não reconstruída (fonte inalterada; header do MinHook ausente na bancada).

## Binários

```
mo-rbx-host.exe  57f92a03a811e7a28b0ad906f0af3ac1747e224952b215dcd24f9dfa82cef95f
mo-rbx-ui.exe    c137f865f7ba5670ccf8ace22b98a2bfda9b78456070eddf4595b5cd5608c548
mo-client.dll    a46c86d16e1bb3537c65748c3e10e8653584f0e9fff5bdda7a4ee7119cf63bb3
hv_dr.exe        4b7feb00db565dff06972eaee49cb1680f4545730b3ef1de9d45448d7ffa96b5   (informativo: build-hvdr não usa /Brepro, hash muda por build)
```

## Arquivos

```
roblox/src/rbx_editor.cpp           (novo)  grafo de nodes + validacao + export editor/composer
roblox/src/rbx_cloud.cpp            (novo)  delta sync (manifesto + sha, GET/PUT WinHTTP)
roblox/src/rbx_analytics.cpp        (novo)  agregacao + dashboard HTTP (WinSock)
roblox/src/rbx_platform_lua.cpp     (novo)  hv1.editor.* / hv1.cloud.* / hv1.analytics.*
roblox/src/rbx_telemetry.cpp                publish() + wave() (evento por instancia)
roblox/src/mod_env.cpp                      hv1.env(name) (Luau nao tem os.getenv)
roblox/src/rbx_composer.cpp                 runtime registra o nome da wave (telemetria)
roblox/src/rbx_modules.cpp                  manifesto: editor, cloud, analytics
roblox/tool/probes/hv_dr.cpp                tres modos novos
roblox/tool/cloud_server.py         (novo)  origin HTTP de bancada (GET/PUT)
roblox/tool/baits/test_wave_distributed.luau (novo) Ace v1.4
roblox/tool/verify-dist.sh          (novo)  gate v1.4
scripts/run_tests.sh                        roda as 6 suites
roblox/docs/WAVE-DISTRIBUTION-v1.4.md (novo) laudo
```

## Upgrade

```
bash roblox/tool/verify-dist.sh       # 29/0/0 (--no-build)
bash roblox/tool/verify-secure.sh     # 35/0/0
bash roblox/tool/verify-composer.sh   # 30/0/0
bash roblox/tool/verify-wave.sh       # 39/0/1
bash roblox/tool/verify-prod.sh       # 228/0/0
```
