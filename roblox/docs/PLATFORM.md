# PLATFORM.md — Cloud, Analytics e Marketplace (hv-1 v1.11)

Complemento de `BRIDGE.md` (v1.9) e `ORCHESTRATOR.md` (v1.10). As três arestas de DISTRIBUIÇÃO.

## 0. O que já existia e o que esta release fechou

| aresta | estado antes | o que mudou |
|---|---|---|
| Wave Cloud (delta sync) | **existia** (v1.4) com manifesto sha256 e máquina A/B | token `integrity=OK` no log; Ace + gate provam as duas pontas |
| Wave Analytics (dashboard) | **existia** (v1.4) com HTML + `/analytics.json` | métricas `users_online`/`active_waves` no JSON e no HTML |
| Wave Marketplace | **existia** (v1.5) publish/versions/install com sha | **`update()`** (não existia), log `installed, sha=` |
| driver `hv_dr --version` | literal "1.8" preso | `rbx_version.h` — versão única com o host |

## 1. Wave Cloud

`hv1.cloud.sync(root, origin)` → `{uploaded, downloaded, unchanged, failed, log, ok}`;
`sync_async` + `status()` para o caminho que não bloqueia a game thread (v1.5).

```
CLI:  CLOUD_SYNC: 2 waves uploaded, 0 wave downloaded, integrity=OK (unchanged=0 failed=0 manifest_ok=1)
      CLOUD_SYNC: 0 waves uploaded, 2 wave downloaded, integrity=OK     <- outra maquina, cache vazio
      CLOUD_SYNC: 0 waves uploaded, 0 wave downloaded (unchanged=2)     <- 2a passada = delta 0
```

- Antes de baixar qualquer wave o sync confere o **manifesto** do origin (`manifest_ok`), e só publica
  o manifesto consolidado no fim; `integrity=OK` só aparece com `manifest_ok=1`.
- "Mesmas waves em duas máquinas" é provado byte a byte pelo Ace (`cloud.mesmas_waves_nas_2_maquinas`).
- Máquina = diretório. Um `origin` = servidor HTTP estático/com PUT (bancada: `roblox/tool/cloud_server.py`).

## 2. Wave Analytics

```
ANALYTICS_OK: 3 users, 3 waves, avg_cpu=0.01ms/frame
GET /                -> 200, "HV-1 Wave Analytics", blocos users_online / active_waves / avg_cpu
GET /analytics.json  -> {"users":3,"waves":3,"users_online":3,"active_waves":3,"avg_cpu_ms":0.01,...}
```

- `hv_dr --analytics` agrega os JSONs de telemetria publicados (`hv1.telemetry.publish`) e **sobe o
  dashboard por URL** (porta 8795 por padrão; `--serve` troca).
- `hv1.analytics.aggregate(dir)` + `hv1.analytics.hud()` dão os mesmos números ao script (HUD da Ponte).
- `users_online`/`active_waves` são **aliases medidos** de `users`/`waves` — mesmos números, nome do
  contrato. Não há contagem nova (nem inventada).

## 3. Wave Marketplace

```
publish("top_wave","1.0",src) -> MARKETPLACE_OK: top_wave@1.0 published to global hub (45 B, sha=2f868ab2…)
install("top_wave","1.0")     -> MARKETPLACE_OK: top_wave@1.0 installed, sha=2f868ab2… (>…@1.0.luau)
update("top_wave")            -> MARKETPLACE_UP_TO_DATE: top_wave@1.0 (hub tem 1.0, 1 versoes)
publish("top_wave","1.1",src) -> MARKETPLACE_OK: top_wave@1.1 published (sha=32078a32…)
update("top_wave")            -> MARKETPLACE_UPDATE: top_wave 1.0 -> 1.1 (hub tem 2 versoes)
```

- `update` escolhe a MAIOR versão do `<nome>.index` por comparação numérica (MAJOR.MINOR) e só instala
  se for maior que a maior **instalada** em disco — não rebaixa, não reescreve igual.
- `install`/`update` usam o MESMO caminho verificado: sha do `.sha256` publicado conferido antes de
  gravar blob + sidecar (fail-closed; o sidecar é obrigatório para leitura offline).

## 4. Causa raiz corrigida (v1.11)

`http_fetch_ex` alocava `malloc(n)` **sem terminador** e os parsers de `.index` escreviam `buf[len]=0`:
overflow de 1 byte no heap, que só aparecia na alocação seguinte (o download) — `rc=127` intermitente
dentro de `marketplace.update`. Conserto: `malloc(n+1)` + `index_next_line()` lendo para buffer local
(mesmo defeito latente corrigido no `versions`, que existia desde o v1.5).

## 5. Onde isto é provado

```
bash roblox/tool/verify-platform.sh       -> 37 pass / 0 fail (39 com build)
roblox/tool/baits/test_wave_platform.luau -> 21 pass / 0 fail
bash scripts/run_tests.sh                 -> 605 pass / 0 fail (12 suites)
```
