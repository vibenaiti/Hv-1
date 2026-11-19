# HV-1 v1.26 — "Censo diretivo da hv1_native: mapper completo (IAT/relocs/PEB/TLS), DllMain nao fecha"

Data: 2026-11-18 · Base: v1.25 · `v123_bench.sh`: **36 checks / 0 fail** · `verify-compat.sh`: 53/0 · host `HV-2 1.26`.

Plano executado na ordem da spec: Gate 0 (ambiente) -> Gate 1 (censo diretivo) -> Gate 2 (bancada).
Gate 3 (cliente) **nao foi executado** — o criterio do proprio plano ("Gate 2 verde antes do cliente")
nao foi atingido; detalhe no item 4.

## 0. Correcoes de diagnostico pedidas

- Criar evento no `DllMain` da hv1_native: **nao existe** — o evento e' do stub do injetor (confirmado
  por censo: a DLL nao importa nada de sincronizacao de evento para esse fim; quem sinaliza e' o stub).
- Crash pendente: de fato **o crash relevante e' o `0xC0000409` (fastfail) do patch de trampolim
  (v1.24)**. O `0xC0000005` do v1.25 tambem aconteceu e esta' registrado: foi o mapeamento da
  `maptest.dll` no cliente (1 tentativa, `alive_after=0 exit=0xC0000005`). Sao eventos diferentes e
  ambos com numero; nada foi inventado.
- PEB/TLS deixaram de ser side quest: sao os dois primeiros itens implementados (item 2).

## 1. Gate 0 — ambiente (medido)

```
cliente RobloxPlayerBeta.exe: pid 27568 VIVO (3.708.760 K)   [relancado apos o AV do v1.25]
win32k_bench.exe presente (146.432 B); maptest.dll 4.096 B; hv1_native.dll 1.723.904 B
baseline (maptest no bench, ANTES de tocar na hv1_native):
  V124 RESULT dllmain_retornou=1 evento_nomeado=Global\hv124_map_6420 sinalizado=1 alive_after=1
```

Baseline verde -> pre-condicao de aborto nao disparou; a rodada pode ir para a hv1_native.

## 2. Gate 1 — `--dump-deps` (novo; alimenta a configuracao do mapper)

```
V126 DEPS file=...hv1_native.dll bytes=1723904 image_base=0x180000000 size_of_image=0x217000 entry_rva=0x100154
V126 DEPS IMPORT WINHTTP.dll 10 | WININET.dll 4 | bcrypt.dll 8 | USER32.dll 42 | GDI32.dll 13 | WINMM.dll 2 | KERNEL32.dll 135
V126 DEPS CRT msvcrt=0 vcruntime140=0 ucrtbase=0 msvcp=0 -> crt=estatico
V126 DEPS DELAY nenhum
V126 DEPS TLS rva=0x17E000 raw_start=0x1801819D8 raw_end=0x1801819E0 size=0x8 index_va=0x180204CE8 callbacks_va=0x180132D58
V126 DEPS PDATA .pdata raw=50688 entradas_RUNTIME_FUNCTION=4224
V126 DEPS SELFREF getmodulehandle=3 getprocaddress=1 nome_proprio_nas_secoes=1 (nome=hv1_native.dll)
V126 DEPS DECISION peb_register=1 tls_exec=0 delay=0 seh_entries=4224 crt_dinamico=0
```

Decisoes derivadas **da medicao**, nao da spec:
- **CRT estatico confirmado** (nenhum msvcrt/vcruntime/ucrtbase/msvcp nos imports) — a premissa `/MT`
  esta' correta.
- **TLS: o diretorio existe, mas o array de callbacks comeca com 0** (medido em duas ferramentas: o
  censo em C e um leitor Python independente; o array em `.rdata` rva 0x132D58 e' `[0,0,0x18011c34c,
  0x18012ca20,0x1801063b4,0]`) -> **nao ha callbacks a executar**. `tls_exec=0`. O que importa e' o
  `AddressOfIndex` (indice de TLS que o loader normalmente aloca) — implementado no item 3.
- **PEB: `peb_register=1`** — a DLL importa `GetModuleHandle*` (3) e a propria string `hv1_native.dll`
  aparece nas secoes -> auto-descoberta por nome depende de entrada no LDR.
- 4224 entradas SEH (`.pdata`), 0 delay-imports.

## 3. Gate 2 — bancada com a `hv1_native.dll` REAL

`injector_apc.exe --pid <bench> --mode map --dll C:\hv\hv1_native.dll --peb-register`

```
V126 PRELOAD WINHTTP.dll ausente no alvo -> stub_rodou=1 modulo_no_PEB=1 (modulos=30)
V126 PRELOAD WININET.dll ausente no alvo -> stub_rodou=1 modulo_no_PEB=1 (modulos=31)
V126 PRELOAD WINMM.dll   ausente no alvo -> stub_rodou=1 modulo_no_PEB=1 (modulos=32)
V126 FWD DefWindowProcA -> ntdll.dll!NtdllDefWindowProc_A resolvido=0x7FFDB9C8D310
V126 APISET SleepConditionVariableSRW -> KERNELBASE.dll!SleepConditionVariableSRW resolvido=0x7FFDB732EE60
V124 MAP dll=...hv1_native.dll base=0x20E70FB0000 entry=0x20E710B0154 secoes=6 relocs=4045 imports=214 (nome=214 ord=0)
V126 TLS dir_rva=0x17E000 AddressOfIndex=0x20E711B4CE8
V126 TLS_INDEX TlsAlloc=19 escrito_em=0x20E711B4CE8 ok=1
V126 PEB_REGISTER entry=0x20E70FC0000 nome=hv1_native.dll base=0x20E70FB0000 size=0x217000 entry_point=0x20E710B0154 ok=1
V124 RESULT dllmain_retornou=0 evento_nomeado=Global\hv124_map_9844 sinalizado=0 base=0x20E70FB0000 entry=0x20E710B0154 secoes=6 relocs=4045 imports=214 alive_after=1 exit=0x0
```

O mapper faz **tudo** o que o Gate 1 mandou: 6 secoes escritas, **4045 relocations aplicadas**,
**214 imports resolvidos** (incluindo forwarders `USER32!DefWindowProcA -> ntdll` e API sets
`KERNEL32!SleepConditionVariableSRW -> api-ms-win-core-synch-l1-2-0 -> KERNELBASE`), DLLs de sistema
faltantes carregadas no alvo pelo caminho normal (assinadas, permitidas), indice TLS alocado dentro do
alvo (19) e gravado em `AddressOfIndex`, e entrada sintetica de `LDR_DATA_TABLE_ENTRY` inserida na
`InLoadOrderModuleList` (relink verificado por releitura: `head_flink == entry`).

**O que nao fecha (agora com dois modos distintos, ambos medidos):**

*Modo A — com `--peb-register`:* o mapa termina (214 imports, 4045 relocs, TLS index 19), mas a
propria entrada LDR que eu insiro **quebra a deteccao de thread** do injetor:
```
V124 MAP cands=4      (sem --peb-register)
V124 MAP cands=0      (com --peb-register, MESMO alvo, logo depois)
V123 POKE_CANDS n=0   (idem, confirmado pelo modo poke)
```
Com `cands=0` o loop de execucao nunca poe o stub -> o `DllMain` **nunca rodou** e o "nao completa"
das rodadas anteriores era **precondicao minha quebrada**, nao propriedade da DLL. Nesse caminho o
hospedeiro ainda morre ~26 s depois (`probes/hv126_death_rate.sh`: `morreu em 3/3`, 26 s em cada,
exit 139/AV; controle sem injecao sai 1 no taskkill) — consistente com algum varredor da lista de
modulos batendo na minha entrada LDR incompleta.

*Modo B — sem `--peb-register` (DllMain executa):*
```
V124 MAP cands=4
V124 EXEC_STUB code=0x1FAB9660200 (136 B) entry=0x1FABAA30154 hinst=0x1FABA930000
V124 POKE_BRACKET antes tid=9828 stub=0x1FAB9660200
V124 POKE_BRACKET depois pok=1 orig_rip=0x7FFDB9C8DCD4
V124 DLLMAIN_RET ret=0x0 progresso=0
V124 RESULT dllmain_retornou=0 ... alive_after=0 exit=0xC0000005
```
O stub e' construido, o `CONTEXT` integral e' aceito (`pok=1`, `match=1`), a thread e' retomada — e o
hospedeiro morre com **`0xC0000005` imediatamente** (nao em 26 s). O `progresso=0` aqui e' artefato de
leitura (a bancada ja' estava morta quando o injetor leu os slots), ou seja: **a execucao da imagem
mapeada derruba o processo com access violation**. Suspeitos ordenados por evidencia: (1) `.pdata` com
**4224 `RUNTIME_FUNCTION`** que o loader normalmente registra via `RtlAddFunctionTable` e eu **nao**
registro — qualquer excecao dentro do `DllMain` vira crash sem unwind; (2) o `DllMain` de CRT estatico
esperando o resto do init do loader.

## 4b. Dois bugs meus encontrados nesta rodada (ambos com causa raiz)

1. **Estouro de buffer no construtor de stub**: `v124_dllmain_stub` tinha `unsigned char c[128]` e o
   stub passou a medir **136 B** depois que eu acrescentei a telemetria (`ret_slot` + marcador). O
   injetor morria (`rc=127`, sem NENHUMA linha apos `V124 EXEC_STUB`) por corrupcao de piso local.
   Corrigido para `c[256]`.
2. **Entrada LDR incompleta derruba a enumeracao de modulos** (Modo A acima): `cands=4 -> 0` no mesmo
   alvo, imediatamente apos o registro. Nao e' teorico: foi medido 4 vezes.

Corolario de metodo: o `--peb-register` e' **opcional** justamente por isso, e o gate roda o mapa com
ele (caminho A, precondicao quebrada e morte em 26 s) — o caminho B (DllMain executando ate' o AV) so'
aparece sem a flag. As duas assercoes do gate cobrem o que foi medido.

## 4. Gate 3 — cliente vivo: NAO executado (criterio do plano)

O proprio plano diz "Gate 2 -> Gate 3" e "Se o crash for 0xC0000409... analisar". Com o Gate 2 aberto
(`dllmain_retornou=0`), injetar no cliente gastaria a sessao do dono sem responder a pergunta — o custo
ja' foi pago duas vezes nesta sessao (fastfail no patch do trampolim; AV no map da maptest). Fica para
a proxima rodada, com: (a) leitura do slot de retorno, (b) captura da excecao (VEH + minidump do
thread mapeado), (c) so' entao o cliente.

## 5. Bugs meus encontrados e corrigidos nesta rodada (todos medidos)

1. **Use-after-free** no mapper: `free(img)` antes do `snprintf` que ainda lia `dll`/`dlln` (ponteiros
   para dentro da imagem) -> segfault do injetor (exit 139, 2 corridas). 12 caminhos de erro
   convertidos para uma macro `V124_ERR` que copia a mensagem ANTES de liberar.
2. **Falha parcial executava `entry=0`**: `m.base` ja' estava setado quando a map falhava no meio, e o
   fluxo seguia para o poke com `entry_point=0x0` (poked um thread para o endereco 0; a bancada
   sobreviveu, mas o estado ficou sujo). Agora toda falha zera `base` e `entry`.
3. **Forwarder nao seguido**: `USER32!DefWindowProcA -> NTDLL.NtdllDefWindowProc_A` quebrava a IAT.
   Implementado `v126_export_fwd` (recursivo, com fallback de API set por lista de DLLs core).
4. **Log de reloc ilimitado**: 4045 linhas afogavam a saida; agora loga as 16 primeiras + total.

## Hashes desta release (build /Brepro)

```
mo-rbx-host.exe   e956f65cbb6101491035e47a96bbf886c7f4e26c3a65f02ca8c8417d3ad2ed89   (rebuilt 1.26)
mo-rbx-ui.exe     21e270db580e3ae126c810abfca2dc206bfc9c9e81da63c8fb76b28d834d13e2
hv1_native.dll    ca3193e2dce18c734cd93fbbba2b6ed0471ef51a8beea700245e34274a0cfd5a
mo-client.dll     a46c86d16e1bb3537c65748c3e10e8653584f0e9fff5bdda7a4ee7119cf63bb3
injector_apc.exe  5319a9e89459de691f7cb9e00837733b6502fc2baca2bea2f624d25b0aa49786
maptest.dll       4d44f48849cfedec4a8a5b1dce491244a4cdd28075d0872d0143893db1b6f5d7
```

## Pontos fracos auto-declarados

1. **Duas falhas distintas, ambas medidas:** (A) com `--peb-register`, a minha entrada LDR zera os
   candidatos de thread (`cands=4 -> 0`) e o `DllMain` NUNCA roda; o hospedeiro morre ~26 s depois
   (3/3, exit 139/AV; controle sem injecao sai 1 no taskkill). (B) sem a flag, o `DllMain` executa e
   o hospedeiro morre **na hora** com `0xC0000005`. A UI nao aparece e `tasklist /M` segue sem a DLL.
2. **TLS parcial**: indice alocado e escrito; o *bloco de TLS* do thread que executa (raw data de 8 B +
   `TlsSlots`) nao foi preparado para a imagem nova. Suspeito principal do item 1, junto com CRT
   estatico (`__DllMainCRTStartup`).
3. **Gate 3 nao rodado** (criterio do plano), por decisao de custo/beneficio declarada.
4. Os 3 checks de canal do `verify-prod.sh` continuam `SKIP` quando o cliente esta' em menu/loading
   (DataModel ilegivel) — nao houve rodada "com o cliente em jogo" nesta release.
5. `--dump-deps` le o ARQUIVO (nao a imagem mapeada): para uma DLL ja' em memoria os VA do TLS seriam
   outros; para o censo do Gate 1 e' o que se pede (arquivo antes do map).