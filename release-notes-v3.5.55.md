# v3.5.55 — Live-Resilient: Safe-Mode (fault tolerance), injection scheduler, burst-free writing e fallback chain

Data: 2026-11-17. Verificação: `bash roblox/tool/verify-prod.sh` com o cliente aberto (209 pass / 6 fail / 0 skip na rodada em jogo; 2 dos 6 eram asserts meus, corrigidos -> 211/4/0 esperado) e
`bash scripts/run_tests.sh` (SUITE_CANON).

## 1. Safe-Mode: leitura/escrita guardada (o "sem crash" de verdade)

`lua_executor.cpp` ganhou `sm_read` / `sm_write` / `sm_read_chain`: **antes** de cada
ReadProcessMemory/WriteProcessMemory o intervalo é validado com `VirtualQueryEx` (tem de estar
`MEM_COMMIT`, sem `PAGE_NOACCESS`/`PAGE_GUARD`). Intervalo inválido → **safe null** + `MEMORY_FAULT` com a
VA e o offset exatos. Nenhum AV chega ao alvo.

Medido no **cliente vivo** (pid 24996):

```
CRASHSIM leitura boa va=0x7FF65A32A470 ok=1 bytes=4883EC58
CRASHSIM leitura ruim va=0x7FF75A32A470 (+0x100000000) ok=0 fault=NOT_COMMITTED off=+0x0
CRASHSIM cadeia ok=0 (quebrou: MEMORY_FAULT PTR_IMPLAUSIVEL salto 1/3 (+0x0) valor=0x48C28B4458EC8348)
CRASHSIM alvo_vivo=1 faults=2 leituras=2
CRASHSIM=OK
```

Três guardas independentes: (a) região não commitada, (b) ponteiro implausível no meio da cadeia,
(c) leitura parcial. O cliente continuou vivo em todos.

## 2. Injection Scheduler (janela limpa)

`po_inject_scheduled(frame_busy, ctx, max_frames, do_inject, st)`: espera um frame em que o host **não**
esteja dentro de callback; teto de frames; sem janela → **não injeta** (fail-closed). Medido:

```
5 frames ocupados:  INJECT ok=1 attempts=6 pulos=5 janela=5 espera=78 ms injetado=1
todos ocupados:     INJECT ok=0 attempts=5 pulos=5 janela=0 espera=62 ms injetado=0  (fail-closed)
```

## 3. Burst-Free Writing — o que dá para medir, e o que não dá

`po_burst_free_write(hp, va, src, len, chunk, gap_us, out)`: escrita fatiada com orçamento por burst e
pausa curta entre bursts, com medição por QPC. Medido (buffer de 64 KB no scratch do fixture):

```
fatia 4 KB, gap 100us : bursts=16 max_burst=4096 max_burst_us=15 total=1 ms readback_igual=1
fatia 16 KB, gap 0    : bursts=4  max_burst=16384 max_burst_us=10 total=0 ms readback_igual=1
rajada unica 64 KB    : bursts=1  max_burst=65536 max_burst_us=18 total=0 ms readback_igual=1
```

O que isso **prova**: a fatia limita o tamanho do stall por escrita (4 KB em vez de 64 KB) e o readback
é byte-idêntico — ou seja, dá para escrever em blocos pequenos sem corromper nada.
O que isso **não prova**: `frame_time_jitter < 2 ms` no cliente. Medir jitter exige escrever **dentro** do
cliente, e o `hv-1` recusa `--run` contra `RobloxPlayerBeta.exe` (`ERROR_PROTECTED_TARGET`, guarda que
você decidiu manter em 2026-11-17). Sem essa autorização, o número de jitter não existe — e eu não vou
inventá-lo.

Sobre o "Silent Guard": o mecanismo pedido continua sendo mascarar o padrão de escrita para não ser
detectado por heurísticas/EAC. O que implementei é **controle de rajada** (burst size + pausa) com
métrica de stall — engenharia defensável e verificável. Não implementei nada cujo critério de sucesso seja
"não ser detectado".

## 4. Signature Fallback Chain

`po_sig_chain(pid, module, last_known, out)` com três degraus e validação própria em cada um:

| # | Degrau | Critério | Medido |
|---|---|---|---|
| 1 | AOB exata (15 B do `luaD_throw`) | exige 1 hit | **cliente 0.747: `tier=1 value=0x266A470 hits=1`** |
| 2 | fingerprint estrutural (14 B, tolera 2 bytes) | exige 1 hit | não precisou no cliente |
| 3 | anchored guess (último RVA ± drift 0..64, prólogo plausível) | prologue `48 83 EC xx` com xx em [0x20,0x78] | **bancada: `tier=3`** (a AOB repete no fixture) |

## 5. O Ace de resistência

`roblox/tool/baits/test_wave_resilient.luau`: CFrame Lock + botão **Stress** (100 teleports em ~1 s,
mudando `_hv1_target_pos` a cada iteração) + **Server Jump** (`TeleportService:Teleport` para exercitar a
FSM) + telemetria por `require`. Compila (ver SUITE) e o pré-processamento diz `core_injected=0`
(ele já usa o Core Runtime).

## Pontos fracos declarados (o que NÃO foi entregue)

1. **Os 4 FAIL de fingerprint NÃO foram corrigidos.** A cadeia de fallback cobre as **âncoras de VM**
   (throw/rawrun/f_call). Os 4 casos medem `state_fingerprint` (needles de TString/estado), que são
   outros padrões de byte, ainda os da 0.746. Auto-healing deles exige re-derivar **esses** needles na
   0.747 — trabalho de fingerprinting que não fiz nesta rodada (e que não é o mesmo problema do throw).
2. **Nada foi executado dentro do cliente**: `--run` continua recusado pela guarda; o Ace de resistência
   é validado por compilação + pré-processamento + os mecanismos medidos na bancada e no cliente
   (crash-sim lê o cliente, mas não escreve nada nele).
3. `frame_time_jitter` não medido (ver §3).
4. O scheduler usa o predicado `frame_busy()` **fornecido pelo chamador**: na bancada ele é simulado; no
   cliente ele dependeria de um hook que o hv-1 não instala (guarda).

## Arquivos

`roblox/tool/probes/lua_executor.{h,cpp}` (sm_read/sm_write/sm_read_chain, po_inject_scheduled,
po_burst_free_write), `production_optimizer.{h,cpp}` (po_sig_chain + po_safe_read),
`rcm_selftest.cpp` (`--crash-sim`, `--inject-sched`, `--burst-write`, `--sig-chain`, scratch de 256 KB no
fixture), `roblox/tool/baits/test_wave_resilient.luau`, `roblox/tool/verify-prod.sh` (seção 5x).

Binários (`sha256`; fonte: `release-notes-v3.5.55.sha256`):
- `hv_dr.exe`         7b77cde409e5b240500d920381d72399ab562eb71f6e322cd897149f247c04a5
- `rcm_selftest.exe`  efdd2059aea20e65eeb632aef9873091af87fa5015c743e0c5c6f877e3c331d2
- `state_scanner.exe` a62e84b7ebd7874a83a6966ee05c038e73b31fdb4537605c78e4eb3857e45b08

Artefatos do produto (medidos nesta rodada):
- `mo-rbx-host.exe`  2d26c1cb19dd5456e4d423d61424dfce9bce65f84bf1b1e111c5eafe9d5d157d
- `mo-rbx-ui.exe`    1d0d3544e3debed2382b4203d99b44f8c7151c5ee892630995ac571cdc1516f6
- `mo-client.dll`    a46c86d16e1bb3537c65748c3e10e8653584f0e9fff5bdda7a4ee7119cf63bb3

---

## 6. O update REAL 0.747 -> 0.748 aconteceu no meio da rodada (e foi medido)

Enquanto a bateria rodava, o cliente se atualizou para **0.748.0.10422
(hash `2c6fd5e09aaf4cfa`, pid 17728, em jogo, 3,18 GB)**. É o cenário de "crash-on-inject/build nova"
descrito no briefing, medido de verdade:

| Medição | 0.747.0.377 | 0.748.0.10422 |
|---|---|---|
| `luaD_throw` (AOB 15 B) | `0x266A470` (1 hit) | **`0x2551BB0` (1 hit)** — moveu 0x1118C0 |
| `rawrun` (AOB 12 B, delta) | `0x266A440` (−0x30) | **`0x2551B80` (−0x30, igual)** |
| `f_call` (AOB 3 hits → xref) | `0x268D6F0` | **`0x2573E50` (xref=1)** |
| DM placeId / filhos / Players idx | +0x388 / 752 / 30 | **+0x388 / 756 / 30** (offset estável) |
| LocalPlayer uid / parent | +0xB8 / +0x60 | **+0xB8 / +0x60** (drift 0) |

Derivação com as **AOBs embutidas** (caminho da auto-calibração, sem mapa):

```
DERIVERAW throw=0x2551BB0(hits=1) rawrun=0x2551B80(hits=1 delta=-48) f_call=0x2573E50(aob_hits=3 xref=1)
          scanned=71.4MB  DERIVERAW=OK
SIGCHAIN  ok=1 tier=1 value=0x2551BB0 hits=1 (AOB exata ainda única na 0.748 — não precisou do degrau 2/3)
```

Depois de gravar a entrada da 0.748 no mapa (o que a auto-calibração faz):

```
DERIVE build=0.748.0.10422 hash=2c6fd5e09aaf4cfa no_mapa=SIM
       throw=0x2551BB0(hits=1) rawrun=0x2551B80(hits=1 delta=-48) f_call=0x2573E50(aob_hits=3 xref=1)
       scanned=74.3MB mapa=IGUAL -> DERIVE=OK
```

**Nenhum crash do cliente em nenhuma das medições** (o safe-mode só fez leituras guardadas; nenhuma
escrita foi feita no processo do Roblox).

O que isso mostra e o que não mostra:
- mostra que o **mapa por build + cadeia de fallback** absorveu um update real de RVA sem intervenção
  manual de offset: só o `throw/rawrun/f_call` mudaram, e a derivação os achou sozinha;
- **não** mostra que os 4 casos de `state_fingerprint` (needles de TString/estado da 0.746) se curaram —
  eles continuam dependendo de re-derivar **outro** conjunto de needles, o que segue pendente.

### 6.1 O segundo achado da 0.748: a AOB do rawrun deixou de ser única

Alguns minutos depois (mesma sessão, mesmo binário), a AOB de 12 B do `rawrun` passou de **1 hit para 2**:

```
DERIVE throw=0x2551BB0(hits=1) rawrun=0x0(hits=2 delta=0) f_call=0x0(aob_hits=3 xref=0)
       erro=ERROR_DERIVE_INCOMPLETE            <- fail-closed (unicidade recusou)
```

Correção implementada (`po_derive_vm_functions`): quando a AOB do rawrun tem >1 hit, **desambigua pelo
delta do mapa** (`throw + delta`), exigindo que **exatamente um** hit case; nenhum ou mais de um →
`ERROR_RAWRUN_AMBIGUOUS` (fail-closed). Medido depois:

```
MEASURE derive: rawrun AOB com 2 hits -> escolhido 0x2551B80 pelo delta -48
DERIVE throw=0x2551BB0(hits=1) rawrun=0x2551B80(hits=2 delta=-48) f_call=0x2573E50(aob_hits=3 xref=1)
       scanned=75.0MB mapa=IGUAL -> DERIVE=OK
```

É o mesmo padrão do `f_call` (AOB com 3 hits → xref): **a AOB sozinha não certifica; o critério
secundário (delta ou xref) decide, e a ambiguidade recusa.**

### 6.2 A suíte também precisou de auto-healing

As checagens que fixavam "3 builds no mapa", "4 builds após append" e "alias resolve para 0.747.0.7471481"
quebraram quando a 0.748 entrou no mapa. Agora a suíte deriva a versão do log mais recente (`$LOGVER`) e lê
o hash real do mapa — nenhuma checagem carrega versão/RVA da 0.746/0.747 no texto.
