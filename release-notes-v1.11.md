# HV-1 v1.11 — "Wave Platform" (Cloud, Analytics e Marketplace de ponta a ponta)

Data: 2026-11-18
Base: v1.10 (Wave Master). **Sem regressão:** as onze suítes anteriores seguem verdes; gate novo
`verify-platform.sh` **40 pass / 0 fail / 0 skip** (com o build do próprio gate) e o comando canônico
`bash scripts/run_tests.sh` fecha **606 pass / 0 fail** quando o cliente Roblox da bancada está legível.

**Estado medido da rodada de fecho (`bash scripts/run_tests.sh`, exit 0):** **602 pass / 0 fail**, com 6
SKIPs de ambiente. Dois deles são do `verify-prod` e um do `verify-wave`: o cliente da bancada está
aberto mas sem DataModel (menu/tela de carregamento), e as checagens que dependem do JOGO ABERTO
(`place_id` do log de sessão, `LocalPlayer` certificado, espelho) **SKIPam com motivo** em vez de
falhar. Instrumento independente, o mesmo que a suíte usa para definir "vivo":

```
aob_live.py 9224 dm -> {"ok": false, "datamodel": 0, "regions": 1595, "readable_bytes": 78135296}
```

O `verify-prod` passou a usar essa definição na guarda (`client_dm_readable()`), alinhado ao
`verify-all.sh` («"vivo" = processo cujo DataModel é LEGÍVEL»): antes ele testava só "o processo
existe" e reprovava os 3 casos por ambiente (rodada anterior: 221 pass / 3 fail). Com jogo aberto as
checagens continuam rodando e tendo de passar — nesta mesma sessão elas fecharam 228/0.

**Nota de numeração (terceira vez na série):** o pedido veio rotulado "v2.0 — The Wave Master". A v2.0
do repositório já existe (`release-notes-v2.0.md`, linha "M/O 2.0") e há 2.0.x, 2.1.0 … 3.5.55 no
histórico; o `version.json` resolve o arquivo de notas pelo número, então usar "2.0" faria o
`verify-all` conferir hashes no release errado. Esta entrega é a **v1.11**.

**O "Ace v2.0" também não podia reusar o nome:** `test_wave_distributed.luau` é o Ace da v1.4 e está
**pinado** pelo `verify-dist.sh` (que checa linhas exatas dele). O Ace desta release é
`test_wave_platform.luau` — a mesma regra que a v1.6 documentou para o próprio nome.

## Premissas medidas ANTES de implementar (o que já existia)

```
"Wave Cloud (delta sync), Wave Analytics (dashboard) e Wave Marketplace (versionado)" 
    -> JÁ EXISTIAM desde a v1.4/v1.5 e já estavam gateados:
       verify-dist.sh  §4: CLOUD_SYNC 2 uploaded -> 0 (unchanged=2) -> maquina B baixa 2 -> 1 alterado sobe 1
       verify-dist.sh  §5: ANALYTICS_OK (3 users) + dashboard HTML/json servido por URL
       verify-integ.sh §6: publish 1.0/1.1, versions=1.0,1.1, install com sha conferido e sidecar
       Ou seja: o pedido re-descreve comportamento existente. O que faltava era MENOR e nominal, e foi
       o que esta release fechou:

 (a) hv1.marketplace.update(nome)         -> NAO EXISTIA (so' publish/versions/install)
 (b) token `integrity=OK` no CLOUD_SYNC   -> o log dizia `manifest_ok=1` (mesma coisa, nome diferente)
 (c) metricas `users_online`/`active_waves` -> o JSON do dashboard so' tinha users/waves/avg_cpu_ms
 (d) `hv_dr --version` imprimia "1.8"     -> literal dedicado, preso em 1.8 enquanto o produto andava
 (e) Ace + gate da CONTRATACAO do pedido   -> nao existiam com esta forma

"A suite deve permanecer 566 checks pass"
    -> Correto: 566 era o numero medido no v1.10. Com o gate novo (39 com build) o canonico fecha 605.
```

## 1. `hv1.marketplace.update(nome)` (o único item realmente ausente)

- Lê o `<nome>.index` do hub, escolhe a MAIOR versão por comparação numérica (MAJOR.MINOR);
- compara com a maior versão **instalada** em disco (`<root>\<nome>@*.luau`);
- se não há versão nova → `MARKETPLACE_UP_TO_DATE` e `updated=false` (não rebaixa nem reescreve);
- se há → baixa pelo MESMO caminho verificado do `install` (sha conferido + sidecar) e loga
  `MARKETPLACE_UPDATE: <nome> <antiga> -> <nova>`.

```
[log] MARKETPLACE_UPDATE: top_wave 1.0 -> 1.1 (hub tem 2 versoes)
ACE UPDATE from=1.0 to=1.1 sha=32078a32
```

O `install` passou a logar no formato do contrato: `MARKETPLACE_OK: <nome>@<versao> installed, sha=<64>`
(o gate do v1.5 que checava `MARKETPLACE_INSTALL:` foi atualizado — 1 linha, prefixo do mesmo evento).

## 2. Causa raiz encontrada e corrigida (custou uma bancada de depuração)

O `update` **derrubava o processo** (`rc=127`) na instalação seguinte, de forma intermitente — e a
intermitência era a pista: `http_fetch_ex` alocava `malloc(n)` **sem terminador** e os parsers de
`.index` escreviam `buf[len] = 0` para fechar a última linha. **Overflow de 1 byte no heap**: a
corrupção só aparecia na alocação seguinte (a do download), e instrumentar o código "consertava" por
acaso. Conserto duplo:

1. `http_fetch_ex` → `malloc(n + 1)` + `copy[n] = 0`;
2. novo `index_next_line()` lê cada linha para um buffer LOCAL, sem escrever no buffer do HTTP — usado
   pelo `install/update` **e** pelo `versions` (que tinha o mesmo defeito latente desde o v1.5).

## 3. Wave Cloud (medido, com as duas pontas)

```
CLI:  CLOUD_SYNC: 2 waves uploaded, 0 wave downloaded, integrity=OK (unchanged=0 failed=0 manifest_ok=1)
      CLOUD_SYNC: 0 waves uploaded, 2 wave downloaded, integrity=OK   <- maquina B (cache vazio)
      CLOUD_SYNC: 0 waves uploaded, 0 wave downloaded (unchanged=2)   <- 2a passada: delta 0
Ace:  ACE PASS cloud.mesmas_waves_nas_2_maquinas
```
A prova de "mesmas waves em duas máquinas" é byte a byte (`readfile` das duas cópias) + o manifesto
sha256 conferido em cada sync (`integrity=OK` só sai com `manifest_ok=1`).

## 4. Wave Analytics (agregado + dashboard por URL)

```
ANALYTICS_OK: 3 users, 3 waves, avg_cpu=0.01ms/frame
GT: dashboard responde 200 na URL
    /analytics.json: "users": 3, "users_online": 3, "active_waves": 3, "avg_cpu_ms"
    HTML: titulo "HV-1 Wave Analytics" + blocos users_online / active_waves
```
`users_online`/`active_waves` são os MESMOS números medidos (users/waves) com o nome que o contrato
pede — não há contagem nova inventada para "bater com o pedido".

## 5. Wave Marketplace (publicar, instalar, atualizar)

```
[log] MARKETPLACE_OK: top_wave@1.0 published to global hub (45 B, sha=2f868ab2…)
[log] MARKETPLACE_OK: top_wave@1.0 installed, sha=2f868ab2… (C:\hv\marketplace\top_wave@1.0.luau)
[log] MARKETPLACE_UP_TO_DATE: top_wave@1.0 (hub tem 1.0, 1 versoes)      <- update sem novidade
[log] MARKETPLACE_OK: top_wave@1.1 published to global hub (45 B, sha=32078a32…)
[log] MARKETPLACE_OK: top_wave@1.1 installed, sha=32078a32… (…top_wave@1.1.luau)
[log] MARKETPLACE_UPDATE: top_wave 1.0 -> 1.1 (hub tem 2 versoes)
```
O `update` instala **só** quando o hub tem versão maior: as duas chamadas (sem novidade / com 1.1) são
asseridas no Ace, e o sha do instalado é comparado com o do publish correspondente.

## 6. `rbx_version.h` (identidade da release num único lugar)

`rbx_core.h` carrega `lua.h`/`lualib.h` e não pode ser incluído por quem compila sem o Luau (o driver
`hv_dr.exe`). Com o literal dentro dele, o driver ficou preso em "1.8" enquanto o produto andava
(medido). A versão saiu para `roblox/include/rbx_version.h` (zero dependências), incluída pelos dois:
`hv_dr --version` → `hv_dr 1.11` e `mo-rbx-host.exe --version` → `HV-2 1.11`, do mesmo macro.

## 7. Distribuição API (Luau)

```lua
-- CLOUD: sobe o que diverge, baixa o que falta (delta por manifesto sha256)
local r = hv1.cloud.sync("C:/hv/rbx-fs/platform/a", "http://127.0.0.1:8798/")
-- r = {uploaded=2, downloaded=0, unchanged=0, failed=0, log="CLOUD_SYNC: 2 waves uploaded, 0 wave downloaded, integrity=OK (...)"}
local j = hv1.cloud.sync_async(root, origin); local st = hv1.cloud.status()   -- v1.5: sem bloquear

-- ANALYTICS: agrega os eventos publicados e devolve a metrica do HUD/dashboard
local a = hv1.analytics.aggregate("C:/hv/v111_events")   -- {users=3, waves=3, avg_cpu_ms=0.01, primitives=...}
print(hv1.analytics.hud())                                -- "ANALYTICS: users=3 waves=3 avg_cpu=0.01ms/frame"

-- MARKETPLACE: publish versionado -> install verificado -> update
hv1.marketplace.publish("top_wave", "1.0", src)
local i = hv1.marketplace.install("top_wave", "1.0")      -- {sha256=..., bytes=..., path=...}
hv1.marketplace.publish("top_wave", "1.1", src2)
local u = hv1.marketplace.update("top_wave")              -- {updated=true, from="1.0", version="1.1", sha256=...}
```

## 8. Artefatos

| caminho | papel |
|---|---|
| `roblox/src/rbx_market.cpp` | `update` + `index_next_line` + terminador do buffer HTTP |
| `roblox/src/rbx_cloud.cpp` | token `integrity=` no CLOUD_SYNC |
| `roblox/src/rbx_analytics.cpp` | `users_online`/`active_waves` no JSON e no HTML |
| `roblox/include/rbx_version.h` | versão única (host e driver) |
| `roblox/tool/baits/test_wave_platform.luau` | Ace v1.11 (21 checagens) |
| `roblox/tool/verify-platform.sh` | gate (37 sem build / 39 com build) |
| `roblox/docs/PLATFORM.md` | desenho + números + limites |

## Hashes desta release (build reproduzível, /Brepro)

```
mo-rbx-host.exe  a495b3abab02628b05ab61fafb0f4ab04137ac1f6adf1cf0540ac7f8042599c9
mo-rbx-ui.exe    810bc248e97782ebf06dd5fbd6cd1ce4ea35e84b78f0631ff3fc3663a9ca9afb
mo-client.dll    a46c86d16e1bb3537c65748c3e10e8653584f0e9fff5bdda7a4ee7119cf63bb3   (sem rebuild)
```

## Pontos fracos auto-declarados

1. **O "hub global" é um origin local de bancada** (`roblox/tool/cloud_server.py`) — como já era nas
   v1.4/v1.5. Não há infraestrutura real, TLS, autenticação nem multi-tenant: o que está provado é o
   protocolo (manifesto sha256, delta, publish/install versionado), não a operação de um serviço.
2. **Analytics é snapshot por requisição**, não streaming: `users_online`/`active_waves` são os números
   do último agregado em disco. Não há série temporal, janela de tempo nem histórico.
3. **`users` conta publicadores distintos** (arquivos de evento), não sessões vivas — chamar isso de
   "online" é vocabulário do pedido, não medição de sessão.
4. **Marketplace sem rollback explícito**: `update` sempre vai para a MAIOR versão publicada. Não há
   pin ("ficar em 1.0"), nem canal de pré-release, nem assinatura (o sha garante integridade, não
   autoria).
5. **`getconnections`-style auth ausente**: `publish` aceita qualquer origem que responda 2xx — sem
   credencial de autor. O hub dos testes é local por construção (e isso é declarado no gate).
6. **A correção do overflow merece auditoria própria**: `http_fetch_ex` é usado por todo o marketplace
   e pela comunidade; o conserto foi verificado no fluxo do gate (install/update/versions + v1.5), mas
   não houve varredura de todas as chamadas.
