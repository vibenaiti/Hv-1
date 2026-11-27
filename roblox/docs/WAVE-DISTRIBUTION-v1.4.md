# HV-1 v1.4 — Wave Editor, Wave Cloud, Wave Analytics

Laudo com números medidos. Gate do v1.4: `bash roblox/tool/verify-dist.sh` (29 pass / 0 fail / 0 skip).

---

## 1. Wave Editor (o "IDE")

`roblox/src/rbx_editor.cpp` (núcleo puro, linkado no `hv_dr` **e** no host) + `hv1.editor.*` no VM.

**O que é:** o modelo do editor — nodes (`teleport`/`afk`/`mirror`) com posição (x,y), arestas,
validação e **duas** serializações: o documento do editor (com posições, que o painel reabre) e o JSON
do **composer** (que vira wave executável, na ordem da cadeia de arestas).

```
$ hv_dr --editor --out C:/hv/editor_wave.json
WAVE edited_wave (3 nodes, 2 edges)
  [1] teleport@(40,80) target=[0,100,0], lock=true
      |-> [2]
  [2] afk@(260,80) interval=5, action=jump
      |-> [3]
  [3] mirror@(480,80) players=true, hud=true
EDITOR_OK: 3 nodes loaded -> 378B JSON
EDITOR_GRAPH: C:/hv/editor_wave.json
EDITOR_COMPOSER: C:/hv/editor_wave.json.composer.json (227B)
```

**Validação com erro nomeado** (nada é ignorado): `E_CYCLE` (fecho 4→1 recusado e a aresta não fica),
`E_UNKNOWN_KIND` (`flying`), `E_NO_PARAM` (campo obrigatório por kind), `E_DUP_ID`, `E_DANGLING_EDGE`,
`E_EMPTY`.

**O que NÃO é:** renderização arrastável. Não há janela neste binário; "drag-and-drop" precisa de mouse
e canvas. O que está entregue e medido é o modelo (mesmo código que o painel chama), a topologia
(`editor_render`) e o round-trip editor → composer → execução. Declarar isso é parte da entrega.

**Divergência com o briefing:** o texto cita `1200B JSON`; o medido é **378 B** (3 nodes) / **292 B** no
Ace (4 nodes) — o JSON é compacto por desenho.

---

## 2. Wave Cloud (o "Sync")

`roblox/src/rbx_cloud.cpp`: dois manifestos (`wave → sha256`), local e remoto, e transferência **só do
delta** — nada re-sobe com o mesmo conteúdo, nada re-baixa igual.

```
$ hv_dr --cloud-sync --waves C:/hv/waves --origin http://127.0.0.1:8797/
CLOUD_SYNC: 2 waves uploaded, 0 wave downloaded (unchanged=0 failed=0 manifest_ok=1)   # A, 1a vez
CLOUD_SYNC: 0 waves uploaded, 0 wave downloaded (unchanged=2 ...)                       # A, 2a vez
CLOUD_SYNC: 0 waves uploaded, 2 wave downloaded (unchanged=0 ...)                        # B = "outra maquina"
# altera UMA wave em A:
CLOUD_SYNC: 1 waves uploaded, 0 wave downloaded (unchanged=1 ...)                        # só a alterada
```

Download **verifica o sha do manifesto antes de gravar** (blob divergente = `failed`, não grava).
`manifest_ok=0` + `CLOUD_ERR` quando o origin não responde (fail-closed, não "sincronizou" falso).

**O que NÃO é:** um serviço de nuvem. O origin é definido por quem opera (`--origin` / `hv1.env`), sem
conta, sem auth, sem TLS na bancada — dois diretórios locais fazem o papel de duas máquinas e o teste
mede exatamente isso. O briefing pede "mesmas waves em duas máquinas": medido (A→origin→B, 2 arquivos).

---

## 3. Wave Analytics (o "Insight")

`roblox/src/rbx_analytics.cpp` + `hv1.telemetry.publish()` (v1.3 ganhou o publicador de evento).

Cadeia real: wave roda → `hv1.telemetry` conta uso → `publish()` grava **um JSON por instância/usuário**
→ `--analytics` agrega → dashboard HTTP.

```
$ hv_dr --analytics --events C:/hv/v14_events --serve 8795
ANALYTICS_OK: 3 users, 3 waves, avg_cpu=0.01ms/frame
ANALYTICS_URL: http://127.0.0.1:8795/
$ curl -s http://127.0.0.1:8795/analytics.json
{"users": 3, "waves": 3, "avg_cpu_ms": 0.0121, "cpu_samples": 3,
 "primitives": {"afk": 150, "teleport": 150},
 "top_waves": [{"name": "w_m1", "users": 1}, ...]}
```

Dashboard HTML servido pelo próprio binário (WinSock, GET em `/` e `/analytics.json`), sem CDN.

**Divergência com o briefing:** `100 users, 50 waves` é estimativa de implantação; o medido é **3
usuários / 3 waves** — o número de arquivos de evento que existem. Inventar audiência seria o erro
mais fácil deste relatório.

---

## 4. Ace v1.4 — `roblox/tool/baits/test_wave_distributed.luau`

16 checks, `ACE DONE pass=16 fail=0`, compila pelo encoder do cliente (blob 4286 B):

```
ACE PASS editor.default (3) / add_node (4) / connect / validate (OK) / ciclo_recusado (E_CYCLE node=4->1)
ACE PASS editor.json (292 B) / wave_executa / primitivas (4)
ACE PASS cloud.primeiro_sync (CLOUD_SYNC: 2 waves uploaded, 2 wave downloaded ...)
ACE PASS cloud.delta_zero (up=0 unchanged=4)
ACE PASS cloud.maquina_b_baixa (down=4)
ACE PASS analytics.aggregate (3 users) / tem_usuarios / tem_waves / cpu_numerico / hud_formato
HUD ANALYTICS: users=3 waves=3 avg_cpu=0.01ms/frame
```

---

## 5. Evidência

| Artefato | Caminho |
|---|---|
| Gate v1.4 (29 PASS / 0 FAIL / 0 SKIP) | `C:/hv/v14-dist-gate.log` |
| Suíte canônica (6 gates) | `C:/hv/run_tests_*.txt` |
| Wave montado pelo editor | `C:/hv/editor_wave.json` (+ `.composer.json`, `.luau`, `.luac`) |
| Origin do cloud (log) | `C:/hv/v14-cloud.log` |
| Dashboard servido | `C:/hv/analytics/dashboard.html` + `/analytics.json` |
| Eventos publicados | `C:/hv/v14_events/*.json` |

**Sobre "MCP":** continua sem MCP, medido: `mcp__hv2__hv_status` → `hv2ctl falhou` (direto:
`pipe hv2-ctl indisponivel`); MCP de Studio exige Studio aberto e não há `RobloxStudioBeta.exe`.
Instrumento: CLI do produto (`hv_dr` / `mo-rbx-host`).

---

## 6. Pontos fracos auto-declarados

1. **Editor sem GUI arrastável**: o modelo e o round-trip são reais e medidos; o gesto de mouse é do
   painel e não foi exercitado aqui.
2. **Cloud sem conta/auth/TLS**: é sync por HTTP com manifesto + sha. `origin` é confiança operacional;
   um origin hostil pode servir qualquer blob cujo sha ele mesmo publicou.
3. **Analytics de bancada**: 3 "usuários" = 3 arquivos. Não há serviço global; agregação é local por
   diretório de eventos.
4. **`avg_cpu` vem de uma amostra por publicação** (a última do profiler), não de uma série.
5. **Bug próprio corrigido nesta versão**: `memset` sobre `AnAgg` (que tem `std::map`) derrubava o
   processo com exit 139 antes de agregar — trocado por limpeza campo a campo.
6. **`os.getenv` não existe no Luau**: a config por ambiente entra por `hv1.env(name)` (novo, exposto
   só no host; o sandbox continua negando `os`).
7. **`mo-client.dll` não foi reconstruída** (fonte inalterada; header do MinHook ausente na bancada).