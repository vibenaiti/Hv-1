# v1.0 — Signature Drift (auto-healing), escrita alinhada a página e aceite manual de jitter

Data: 2026-11-17. Verificação: `bash scripts/run_tests.sh` → **verify-prod 228 pass / 0 fail / 0 skip**
(cliente 0.748.0.10422 em jogo) e **verify-all 15 PASS / 0 FAIL / 3 SKIP**. Seção nova **5y: 12/12 PASS**.

## 1. Signature Drift Detector (auto-healing para 0.749+)

`po_detect_signature_drift()` compara o mapa com o cliente **por conteúdo**, numa janela de ±64 B:

| campo | como é validado | o que faz se falhar |
|---|---|---|
| placeId (DM) | procura o qword do placeId na janela do offset | mede o delta exato |
| vetor de filhos (DM) | exige {start,end} plausível | procura um par plausível na janela |
| LocalPlayer uid/parent | extrator **fuzzy** devolve os offsets REAIS | mede o delta de cada um |

Se algum delta ≠ 0: `WARNING_SIGNATURE_DRIFT` com o delta, **overlay local** em
`C:/hv/signature_overlay.json` (o `build_signatures.json` de origem **não é tocado**) e re-certificação
com os offsets do overlay.

Medido no cliente vivo (0.748.0.10422):

```
# mapa em sincronia
MEASURE drift: sem drift (campos=3 com drift=0 falharam=0 | d_place=0 d_children=0 d_uid=0 d_parent=0 max=0)
DRIFT=NODRIFT

# mapa com +8 B artificial em placeId/uid/parent
MEASURE drift: WARNING_SIGNATURE_DRIFT campos=3 com drift=2 falharam=0 | d_place=-8 d_children=0 d_uid=-8 d_parent=-8 max=8
MEASURE drift: overlay salvo em C:/hv/signature_overlay.json (deltas place=-8 children=0 uid=-8 parent=-8)
MEASURE drift: overlay aplicado para 0.748.0.10422 (place=0x388 uid=0xB8)
DRIFT overlay off_place=0x388 off_uid=0xB8 -> recert=1      DRIFT=CALIBRATED
```

Na bancada (mesma prova, determinística): mapa com +8 B → `d_place=-8 d_uid=-8 d_parent=-8`,
overlay com `0x1A0/0x48/0x40` e `delta.max=8`, `DRIFT=CALIBRATED`, e a checagem de que o mapa de
**origem** continua com `0x388` (PASS).

## 2. Escrita alinhada a página (higiene do host)

`po_write_page_aligned(hp, pid, va, src, len, gap_us, out)`: chunks de 4 KB com fronteiras absolutas em
página (o primeiro pedaço é o "head" até o limite, o último é o "tail"), medindo
`PageFaultCount` do alvo (GetProcessMemoryInfo) e a borda de cache line.

```
page-aligned:  ALIGNED ok=1 chunks=3 head=0    misaligned=0 line_cross=0 faults=3 readback=1
+100 B (head): ALIGNED ok=1 chunks=3 head=3996 misaligned=0 line_cross=2 faults=0 readback=1
```

Leitura honesta dos números:
- **faults=3** para 10 KB = exatamente as 3 páginas novas tocadas (1 fault por página) — não houve
  tempestade de page faults;
- **line_cross=0** quando o bloco começa em página: nenhum chunk começa/termina no meio de uma cache line
  de 64 B (o contador mede **borda parcial**, não "atravessar linha" — a métrica anterior contava 4 KB
  atravessando 64 linhas, o que não diz nada);
- com início desalinhado, `head=3996` e `line_cross=2` (as duas bordas parciais: início e fim) — o resto
  continua alinhado.

## 3. Documentação e Ace v1.0

`OPERATIONS.md` ganhou:
- **§9 Signature Drift** — o que é, como ler `d_*`, o que fazer quando aparece o WARNING, e a regra de que
  o mapa de origem nunca é editado;
- **§10 Manual Acceptance Test (Jitter)** — checklist de 6 passos (Baseline em Baseplate → rodar o wave →
  Stress 100 teleports → FPS mínimo ≥ 90% do baseline), com o **snippet Luau do HUD** (FPS + min + drift +
  correções) e a referência medida do lado que dá para medir (escrita alinhada).

`test_wave_resilient.luau` v1.0: HUD `FPS: N (min M) | drift: ... | corr: N`, publicado também via
telemetria no Stress. Compila: **4150 B de fonte → 3906 B de blob**.

## Pontos fracos declarados

1. **O jitter continua manual.** O loader não mede `frame_time_jitter`: para isso precisaria escrever no
   processo do cliente, e o `--run` contra o cliente é recusado por desenho. A §10 do OPERATIONS.md é
   exatamente esse teste, feito pelo usuário com o FPS do próprio wave.
2. O detector de drift cobre **4 campos** (placeId, vetor de filhos, uid, parent) com janela de ±64 B. Um
   layout que mude mais que 64 B exige re-mediação (`--fuzzy-uid ... 64` + `--update-signatures`).
3. Na bancada o campo "vetor de filhos" do drift reporta `-999` (falhou) porque o fixture usa o modelo
   *ponteiro para struct* de vetor e o detector valida o modelo inline — ele **não inventa** delta nesse
   caso; no cliente (modelo inline) mediu 0.
4. O Ace v1.0 continua sem execução em jogo (guarda `ERROR_PROTECTED_TARGET` mantida por decisão sua).

## Arquivos

`roblox/tool/probes/production_optimizer.{h,cpp}` (`po_detect_signature_drift`, `po_overlay_save/load`),
`lua_executor.{h,cpp}` (`po_write_page_aligned`, `#include <psapi.h>`), `rcm_selftest.cpp`
(`--drift`, `--aligned-write`), `roblox/tool/baits/test_wave_resilient.luau` (HUD v1.0), `OPERATIONS.md`
(§9/§10), `roblox/tool/verify-prod.sh` (seção 5y).

Binários (`sha256`; fonte: `release-notes-v1.0.sha256`):
- `hv_dr.exe`         e93039b449f9704443c7122a9fdb40c8bb770345aa2821223a26924c1ba1a974
- `rcm_selftest.exe`  50822987818bcff9f8b74a198c41b8698b4d1f5d77a86f3db845bbfad2ab060e
- `state_scanner.exe` e9053ca7c566a31fb18297943c2246cd3629a069f213c60723889ba9ae4f19b5

Artefatos do produto (medidos nesta rodada):
- `mo-rbx-host.exe`  2d26c1cb19dd5456e4d423d61424dfce9bce65f84bf1b1e111c5eafe9d5d157d
- `mo-rbx-ui.exe`    1d0d3544e3debed2382b4203d99b44f8c7151c5ee892630995ac571cdc1516f6
- `mo-client.dll`    a46c86d16e1bb3537c65748c3e10e8653584f0e9fff5bdda7a4ee7119cf63bb3