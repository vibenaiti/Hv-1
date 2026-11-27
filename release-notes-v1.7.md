# HV-1 v1.7 — "Wave Platform" (Marketplace global, Analytics na URL, Editor com clique)

Data: 2026-11-17
Base: v1.6 (458 checks + 8 suítes). **Sem regressão:** todas as suítes anteriores seguem verdes; os
gates que cobrem esta rodada subiram com checks novos.

## As três arestas pedidas, com o que foi MEDIDO

### 1. Wave Marketplace (global + versionado) — já existia, tinha 2 furos
Medido antes de mexer:
```
hv1.marketplace.publish("my_wave", "1.0")   -> MARKETPLACE_NO_BLOB: nada em C:\hv\marketplace\my_wave.luau
require("hv1://marketplace/my_wave@1.1")    -> MARKET_BAD_SPEC: nome invalido 'my_wave@1.1'
```
Os dois foram corrigidos: (a) `publish(name, version)` sem fonte usa a última fonte composta na sessão;
(b) o nome aceita `@` e o `require` versionado resolve em `waves/<nome>@<versão>.luau` (o mesmo caminho
que o publish grava). Depois:
```
MARKETPLACE_OK: my_wave@1.0 published to global hub (4768 B, sha=a93df833…)
MARKETPLACE_OK: my_wave@1.1 published to global hub (4768 B, sha=8091154a…)
versions=1.0,1.1
MARKETPLACE_INSTALL: my_wave@1.1 -> C:\hv\marketplace\my_wave@1.1.luau   (outra conta: cache limpo)
MARKET_RESOLVED: marketplace/my_wave@1.1 -> 4.7KB blob       (módulo carrega e executa)
```

### 2. Wave Analytics (dashboard por URL) — já existia, e a URL não era alcançável com o comando do briefing
```
hv_dr --analytics                 -> ANALYTICS_OK + HTML escrito, mas a URL dava http=000 (exigia --serve)
hv_dr --analytics --serve 8795    -> URL 200, mas comando diferente do briefing
```
Corrigido: `--analytics` **publica** o dashboard por padrão (porta 8795) e `--once` mantém o modo
one-shot. Medido:
```
ANALYTICS_OK: 3 users, 3 waves, avg_cpu=0.01ms/frame
curl http://127.0.0.1:8795/               -> 200, "<title>HV-1 Wave Analytics</title>", 1392 B
curl http://127.0.0.1:8795/analytics.json -> {"users": 3, "waves": 3, "avg_cpu_ms": 0.013,
                                               "primitives": {"afk": 150, "teleport": 150}}
```
Divergência declarada: o briefing ilustra "100 users, 50 waves, avg_cpu=0.15ms/frame"; os números
publicados são o agregado REAL desta bancada (3 usuários = 3 arquivos de evento). Inventar audiência
seria o erro mais fácil deste relatório.

### 3. Wave Editor (criar/salvar/executar) — já existia, faltava "executar com um clique"
```
hv_dr --editor   -> EDITOR_OK: 3 nodes loaded -> 378B JSON   (render da topologia + JSON do composer)
painel Win32/GDI -> 3 nodes, 2 arestas, arrasto dx=140, edição por diálogo (5 -> 2.5), botão Salvar
```
Faltava o clique de execução. Adicionado o botão **[Executar wave]**, que salva e roda o wave:
```
PANEL_RUN: wave executado na VM (nodes=3, 229 B) | TELEMETRY: teleport=1, afk=1, mirror=1
```
O clique SINALIZA e quem executa é quem tem VM, logo depois e **fora do WndProc** — chamar a VM de
dentro do handler de mensagem derrubava o processo (medido: exit 3, sem mensagem).

## Números (medidos)

| Medida | Valor |
|---|---|
| Gate v1.5 `verify-integ.sh` (cobre marketplace/analytics/editor) | **43 pass / 0 fail / 0 skip** |
| Gate v1.4 `verify-dist.sh` (editor, cloud, analytics) | **35 pass / 0 fail / 0 skip** |
| Gate v1.6 `verify-harden.sh` | 43 pass / 0 fail |
| Gate v1.3 `verify-secure.sh` | 35 pass / 0 fail |
| Gate v1.2 `verify-composer.sh` | 30 pass / 0 fail |
| Gate v1.1 `verify-wave.sh` | 39 pass / 0 fail / 1 skip |
| Suíte v1.0 `verify-prod.sh` | **228 pass / 0 fail / 0 skip** |
| Ace v1.7 (`test_wave_integrated.luau`) | 23 PASS / 0 FAIL |
| Dashboard | URL 200, HTML 1392 B, JSON com users/waves/avg_cpu/primitives |
| Editor | 3 nodes / 378 B JSON; clique executa (nodes=3, telemetria 1/1/1) |

## Correções nascidas da medição

1. `publish(name,version)` sem fonte falhava (`MARKETPLACE_NO_BLOB`).
2. `require("…@<versão>")` era recusado e o caminho versionado era o plano.
3. `--analytics` sem `--serve` não deixava a URL alcançável (o comando do briefing).
4. Botão de execução no painel: primeira versão chamava a VM dentro do WndProc → **exit 3**; separado
   em sinal + execução fora do handler.

## Limites declarados

1. **Hub sem conta/auth/TLS e sem assinatura do manifesto**: o sha protege o transporte, não a origem.
2. **Versionamento linear** (`1.0`, `1.1`), sem faixa (`^1.0`) nem retirada de versão (*yank*).
3. **Analytics agrega arquivos locais** (1 arquivo = 1 usuário/instalação): não há serviço global, e o
   `avg_cpu` é a média de uma amostra por publicação.
4. **Editor sem ImGui** (não vendorado na bancada): UI é GDI nativo; o arrasto por mouse real é flaky
   por foco de janela (medido: 1 de 3 execuções), então o gate usa o caminho determinista e o relatório
   diz qual foi usado (`drag_src`).
5. **O botão Executar carrega e roda um tick** (mais `CORE:start()` quando há Heartbeat); não é um
   stepping interativo do painel.
6. **`hv_dr.exe` não é bit-reprodutível**; `mo-client.dll` segue sem rebuild (fonte inalterada).

## Binários

```
mo-rbx-host.exe  e4fa31f195284d78fc440ba74ae9499d0f064512408622c7736125495c4016c0
mo-rbx-ui.exe    084b34e9b7085ec7e8146864af2153ac1af10f9314f36a7b72276458a1a9b4dc
mo-client.dll    a46c86d16e1bb3537c65748c3e10e8653584f0e9fff5bdda7a4ee7119cf63bb3
hv_dr.exe        c03374e6185c9519708592a6f0d06f2ed7079a9c50963e579072af14aedf6d82   (informativo)
```

## Upgrade

```
bash roblox/tool/verify-integ.sh      # 43/0/0  (marketplace, analytics, editor)
bash roblox/tool/verify-dist.sh       # 35/0/0
bash roblox/tool/verify-harden.sh     # 43/0/0
bash roblox/tool/verify-prod.sh       # 228/0/0
```
