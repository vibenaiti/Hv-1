# HV-2 / MCP v1.46 — primitivas forenses no `hv2ctl` e 16 novas tools no MCP (medido contra o cliente vivo)

Escopo desta rodada: transformar em **instrumento** o que antes era probe solto. Tudo abaixo foi medido
nesta sessao (`sid=1DD78A64366A643`, `build=pe-4F25C703-154566656`, `pid=30500`), com o cliente em
**menu** (DataModel NAO resolvido) — e por isso varias primitivas devolvem `sem_premissa` de proposito em
vez de 0 silencioso. Onde a premissa nao existe, o veredito diz qual e'.

Local: `roblox/src/hv2ctl_ops.cpp` (novo, 1 arquivo), `roblox/src/hv2ctl.cpp` (dispatch),
`roblox/src/rbx_core.cpp` (`datamodel_cached`), `roblox/mcp/server.js` (novo, canonical; o deploy e'
`C:\hv\hv2mcp\server.js`).

## 1. Contrato comum (vale para toda primitiva)

| item | medido |
|---|---|
| envelope `sess` em 100% das respostas | `{base, build, sid, pid, dm, ts, age_s, exe}` |
| `build` | PE `TimeDateStamp`+`SizeOfImage` = `pe-4F25C703-154566656` (o Fishstrap **nao** tem `Versions\version-<hash>`: derivar do caminho dava `WindowsPlayer`/`Local`, inutil como id) |
| `sid` | FILETIME de criacao do processo — distingue rejoin (o erro caro: publicar numero de outra sessao) |
| exit code nomeado | `0=ok` `3=sem_premissa` `4=falso_positivo` `5=instrumento_invalido` |
| saida grande | > 48 KiB vai para `C:\hv\hv2out\*.json` e a linha traz `{truncated, bytes, log}` |
| `--json` | todas as primitivas ja' sao JSON de uma linha; `--max`, `--max-bytes`, `--cap` explicitos |

## 2. `hv_needle` — agulha em lote

Varre regioes legitimas em chunks de **1 MiB** (`ReadProcessMemory` grande), conta cobertura e re-le cada hit.

```
hv2ctl needle 0000BCC6F77F0000 --type hex --max 5 --max-bytes 600000000
  hits=123  coverage=573.2/602.8 MB (0.951)  reads_ok=539 reads_fail=200
  chunk=1048576  ms=1219  -> 470 MB/s     (reread_ok=true em todos os 5 slots devolvidos)
```

Mesma varredura com teto de 300 MB: **287 MB em 547 ms = 524 MB/s**. Os slots vem com
`{va, region, protect, type, reread_ok}`; `type=qword|hex|str`, `--prot rw|rx`, `--mem private|image`,
`--align`, `--tick ms` (mantem o cliente em tick durante a varredura).

## 3. `hv_chain` — cadeia declarativa

```
hv2ctl chain 0xA2B5BDA000 +0x18 +0x10      (PEB -> Ldr -> InLoadOrderModuleList)
  hop0 va=0xA2B5BDA018 protect=RW type=private readable=true hex=C0C4D5B9FD7F0000
  hop1 va=0x7FFDB9D5C4D0 protect=RW type=private readable=true hex=E036469175020000
  final=0x275914636E0   verdict=ok   ms=23
```

Sufixos: `+0x78:u32` (le e para), `+0x78:hex32` (bytes). Salto ilegivel → `sem_premissa` com
`failed_hop=N` (exit 3), nunca cadeia meio-lida passando por boa.

## 4. `hv_valid` / `hv_ts` — validador plugavel com controle positivo

```
hv2ctl valid tstring 0xA2B5BDA000 --plant
  accepted=false
  control={plant_va:0x27A049A0000, positive_accepted:true, negative_rejected:true}
  instrument_validated=true   verdict=sem_premissa   (exit 3)
```

Regra embutida: **sem controle positivo nao existe veredito negativo** — sem `--plant` o retorno e'
`instrumento_invalido` (exit 5), que era exatamente o custo da ROTA A (len de TString em `+0x0C`, nao `+0x10`).
O validador `tstring` testa **as duas regras** e diz qual fechou (`len@0x0C,data@0x10` ou
`len@0x10,data@0x14`), alem de exigir NUL em `data+len`.

Validadores: `tstring`, `classname`, `proto` (inv: `k<sizek`, `code` em pagina executavel, `0<sizecode<8 MiB`,
offsets declarados por `--k/--sizek/--code/--sizecode`), `luatable`, `lua_state`.

## 5. `hv_offsets` — registro de offsets medidos (live|dead + evidencia)

```
hv2ctl offsets check OFF_TS_PTR,OFF_DM_SCRCTX,OFF_DM_PLACEID,OFF_FDM_PTR    (ms=37)
  OFF_TS_PTR    0x8F1E408  *(0x7FF7CFADE408)=0x3A588126B166A5CC  dead  "nao e' ponteiro"
  OFF_DM_SCRCTX 0x440      va=0x0  unknown  "sem base (dm nao resolvido)"
  OFF_DM_PLACEID 0x1A0     va=0x0  unknown  "sem base (dm nao resolvido)"
  OFF_FDM_PTR   0x8F8E968  *(0x7FF7CFB4E968)=0xB158B90A51253D41  dead
  live=0 dead=2 unknown=2  verdict=sem_premissa (exit 3)
```

`offsets record NAME=VA` grava em `C:\hv\hv-offsets.jsonl` com `{base, build, sid, ts}`;
`offsets list` devolve o registro. Tabela embutida: TS_PTR/TS_MAXFPS/TS_JOBS_*/DM_*/FDM_*/VE_PTR/INST_*/SCR_*/PART_PRIM/PRIM_POS/HUM_WALKSPEED.

## 6. `hv_threads` — CONTEXT_FULL com contraprova

```
hv2ctl threads --max 3 --stack-words 128     count=121 returned=3 ms=31
  counterproof={unaligned_err:998, expected:998, ok:true}
  pdata={entries:0, loaded:false, why:"dd3 ... rva=0x0 size=0"}
```

**Achado que muda o que se pode afirmar:** o Hyperion zera o `DataDirectory[3]` (ExceptionTable) **na
imagem mapeada E no arquivo** (`base+0x1F0 = 00000000 00000000`; nenhuma secao chamada `.pdata`); a tabela
`.pdata` nao esta' disponivel por cabeca PE. Por isso o stack scan declara `frame_mode`:
`pdata` quando a tabela existe (validando cada candidato contra um `RUNTIME_FUNCTION`) e `rx_scan`
quando nao existe (candidato = qword da pilha que cai em faixa RX de modulo). Numero de frames sem o
`frame_mode` ao lado e' ambiguo — e era o que a sessao anterior publicava.

## 7. `hv_protmap` / `hv_diff` / `hv_snap` / `hv_restore`

```
hv2ctl protmap --free --min-mb 64   ms=46
  commit/private/RW 1709 MB (812 regioes) | commit/mapped/RW 407 MB | commit/image/RX 115 MB (108)
  commit/image/R 86 MB (328) | reserve/private 60795 MB (543) | free 134153763 MB (199)

hv2ctl snap --file s1.json    regions=5897  ms=85
hv2ctl diff --file s1.json    same_session=true new_rx_regions=0 new_rx_bytes=0
                              gone_pages=0 protect_changes=0   verdict=ok
```

`diff` recusa snapshot de outra sessao (`same_session=false` → exit 3). `snap --parts` guarda
`{name, inst, prim, pos[3], rot[3]}` do personagem e `restore` **confere nome+classe+Primitive VA antes de
escrever** (o footgun do `d4_existing2`, que deslocou 2 Parts, era escrever sem essa conferencia).

## 8. `hv_tick` — cliente em tick durante a medicao

Bait de CFrame no `Primitive` do HumanoidRootPart, 16 ms por iteracao:
```
hv2ctl tick --ms 800  ->  iters=27  ms=828  prim=0x0   (menu: sem Player.Character nao ha' bait)
```

## 9. `hv_canon` — canonico detached (o agregado nao cabe no foreground)

```
hv2ctl canon            -> {pid:28680, log:"C:\hv\hv2out\canon.log", cwd:"C:\Users\Administrator\work\hv-1"}
hv2ctl canon --status   -> {running:true|false, suite_exit:N, progress:[ultimas 4 linhas]}
```

**Defeito encontrado e corrigido durante a rodada:** com `bInheritHandles=TRUE` o filho herdava tambem o
pipe de stdout do chamador, e `hv2ctl canon | tail -1` (e o MCP) ficavam presos ate' a suite terminar
(medido: 120 s de travamento com o log ja escrito). Correcao: `STARTUPINFOEX` +
`PROC_THREAD_ATTRIBUTE_HANDLE_LIST` com **apenas** o handle do log.

## 10. MCP (`server.js` v2.4)

| item | medido |
|---|---|
| tools | **45** (`tools/list`) |
| novas | `hv_smap hv_dm hv_needle hv_chain hv_valid hv_ts hv_offsets hv_threads hv_protmap hv_tick hv_snap hv_diff hv_restore hv_batch hv_canon hv_probes` |
| bateria de 15 chamadas numa conexao | **2,3 s** total (`hv_smap` 106 ms, `hv_needle` 570 ms, `hv_threads` 62 ms, `hv_diff` 68 ms, `hv_batch` 204 ms, ...) |
| exit code | propagado como veio (3/4/5 nao viram "erro de transporte") |
| saida grande | `{truncated, bytes, log, preview}` em vez de centenas de KB no contexto |
| `hv_batch` | ate 32 comandos por chamada, `budget_ms`, veta `exec/write/inject/canon` |

`hv_probes` promove os 7 instrumentos reaproveitados em 6 rodadas: `aob_info`, `aob_dm`, `aob_scan`,
`aob_strings`, `client_ready`, `d2_l80`, `d4_ext_verify` (rodam com o python do Blender e devolvem
`stdout_tail` + caminho do log). Medido: `aob_info` → `{ok:true, pid:30500, modules:118}` em 57 ms.

## 11. Pontos fracos declarados

1. **DataModel morto nesta sessao** (cliente em menu): `dm_cheap=0x0`. Tudo que depende de DM
   (`hv_dm`, `snap --parts`, `offsets check` das linhas `dm`, bait do `tick`) devolve `sem_premissa`, nao 0.
2. **`.pdata` ausente** (Hyperion) → `frame_mode=rx_scan` e' heuristica; nao e' unwinding tabela-a-tabela e
   nao prova ausencia de frame por si so'.
3. `hv_needle` respeita `--align` (default 8 para qword): agulha desalinhada exige `--align 1` (6x mais lento).
4. `proto`/`luatable`/`lua_state` usam offsets **declarados** (defaults) — a invariante e' falsificavel, mas o
   offset em si ainda nao foi medido nesta build; o controle plantado cobre `tstring` e `classname`.
5. `hv_restore` restaura apenas Parts do personagem local (nao o DataModel inteiro).
6. `hv_needle` corta a regiao no primeiro chunk parcialmente ilegivel (conta `reads_fail`) em vez de
   re-tentar pagina a pagina: cobertura fica registrada (`ratio`) em vez de silenciosamente menor.
7. `hv_probe` (cadeia completa) continua podendo levar ~200 s na primeira vez (varredura ancorada) — por
   isso `hv_smap`/`hv_dm` existem separados.

## 12. Pins desta build (hashes medidos, para o gate `verify-all`)

sha256 dos binarios instalados em `C:\hv` **reconstruidos nesta entrega** (a mudanca de versao para 1.46
muda as strings embutidas, entao os binarios tem de ser recompilados — foi o que reprovou
`ui: hash == binario em uso` na primeira rodada):

- `mo-rbx-host.exe` — `944181a1300ffea1629bf66cf41d05ab9b6a131901f98e52cc077873851962d8` (build reprodutivel: 3 reconstrucoes -> hash identico)
- `mo-rbx-ui.exe` — `a6397efadcd731bf7588d308ce2374e6e52b0f6ce9c3891c094eb32732d4a6c0` (build deterministica: 2 builds -> identico)
- `mo-client.dll` — `a46c86d16e1bb3537c65748c3e10e8653584f0e9fff5bdda7a4ee7119cf63bb3`
- `hv1_native.dll` — `1b9630707ac70761d9372bd218bb348daa495e3625b97f78f9b9e04015ee88c6`
- `bridge_target.exe` — `b03e473abe78525322680710c8ddbd2aada371e68364a5eca1b39c3f625ed001` (reconstruido pelo canoneo de 14:13; reconstrucao NAO deterministica — ja' documentado em v1.42: no modo com build o gate compara presenca + pin documentado, e este pin so' vale ate' a proxima reconstrucao)
- `hv_dr.exe` — `16688226fbae254c1c1e1f29472a955d23db521f8cac1aa2a88407ae930ef816`
- `rcm_selftest.exe` — `c5f6940ccfc0756b11e726f38120303f3e532dad99c8f296dd92af32030281e0`
- `state_scanner.exe` — `f29c6eae179232e2618d38522d9eeaa0694a6b50ed5a8788aa11c63f96594e96`

### Defeitos de gate encontrados e corrigidos nesta rodada

1. **Ambiente do canon**: o filho herdava o `PATH` de um processo nativo, sem o `/usr/bin` do Git/MSYS.
   Resultado medido: `sha256sum` vazio → `verify-all` **12 PASS / 8 FAIL** e `wave`/`composer`/`secure`
   reprovando com `want=[]`. Correcao: bloco de ambiente explicito com
   `C:\Program Files\Git\usr\bin;C:\Program Files\Git\mingw64\bin` na frente do `PATH`.
2. **Handle de stdout do filho**: passar o arquivo de log como `hStdOutput` fazia todo `sha256sum` da
   suite falhar com `failed to set file descriptor text/binary mode: Bad file descriptor` (o msys nao
   consegue trocar text/binary num handle aberto pelo Win32). Correcao: o wrapper (gerado em
   `C:\hv\hv2out\canon-wrapper.sh`) abre o log por conta propria; stdout/stderr do filho vao para `NUL`.
3. **Progresso em voo**: `--status` devolvia `progress:[]` durante a rodada porque o stdout de um bash
   redirecionado para arquivo e' block-buffered (medido: 40 linhas de `echo`, arquivo com 0 bytes) e
   porque `fopen/fgets` nao liam o arquivo em escrita. Correcao: leitura por `CreateFileA` com
   `FILE_SHARE_*` completo + batimento `[canon] vivo HH:MM:SS` a cada 20 s escrito linha a linha.

## 13. Canonico verde (medido, commit `d1c7397`)

`hv2ctl canon` (detached, log em `C:\hv\hv2out\canon.log`), **EXIT=0**, WALL_S=581:

| suite | resultado |
|---|---|
| prod | 224 pass / 0 fail / 2 skip |
| wave | 41 / 0 / 1 |
| composer | 30 / 0 / 0 |
| secure | 35 / 0 / 0 |
| dist | 38 / 0 / 0 |
| integ | 49 / 0 / 0 |
| harden | 43 / 0 / 0 |
| compat | 55 / 0 / 0 |
| bridge | 38 / 0 / 0 |
| master | 26 / 0 / 1 |
| platform | 38 / 0 / 2 |
| native | 32 / 0 / 2 |
| smoke | 20 / 0 / 0 |
| dedupe | 18 / 0 / 1 |
| **verify-all (canonica)** | **20 PASS / 0 FAIL / 0 SKIP** |

Total: **687 checks de suite + 20 do verify-all = 707**, 0 fail, 9 skip (todos com motivo nomeado).
Progresso transmitido em voo: `hv2ctl canon --status` devolveu
`[canon] inicio 14:04:33`, `[canon] vivo 14:14:14`, `RESULTADO: 20 PASS / 0 FAIL / 0 SKIP`,
`run_tests: version=1.46 prod=0 wave=0 ... all=0`, `EXIT=0` — sem esperar o fim da rodada.

### Historico da rodada (o que mudou de numero)

| rodada | verify-all | causa |
|---|---|---|
| 1a (arvore suja, versao trocada no meio) | 12 PASS / 8 FAIL | artefato: tree/HEAD + versao |
| 2a (PATH herdado, handle de log) | 12 PASS / 8 FAIL | `sha256sum` vazio, `gen_canary.py` exit 1 |
| 3a (env corrigido, binarios da 1.27) | 19 PASS / 1 FAIL | `ui: hash == binario em uso` (UI nao recompilada para 1.46) |
| **4a (env + wrapper + 8 binarios reconstruidos)** | **20 PASS / 0 FAIL** | — |
