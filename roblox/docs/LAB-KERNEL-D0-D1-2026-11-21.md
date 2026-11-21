# D0/D1 — carga assistida por kernel no cliente real (2026-11-21)

Bancada desta rodada: RobloxPlayerBeta **pid 20060** (vivo, 117 threads, ~2,6 GB WS) e RobloxStudioBeta
pid 17008 (não usado). Host: Windows 10.0.19045 x64, SecureBoot **on** (`UEFISecureBootEnabled=1`),
`hypervisorlaunchtype Off`, `testsigning` ausente, 158 drivers em RUNNING.

## D0 — driver existe e fala (FECHADO)

| item | medido |
|---|---|
| imagem carregada | `C:\hv\HvCoreLab.sys` (cópia do build de `C:\hv\work-65e\src\build\out\HvCore_v2.sys`) sha256 `f04135b2e94d77df1cfa7b1bd95e9732708a4ded9f02dafb4b51b9bcd58808b8`, 249 856 B |
| assinatura | **NotSigned** (`Get-AuthenticodeSignature` = NotSigned nos 3 candidatos: v040-normal, v040-probe, new) |
| caminho SCM (NtLoadDriver/serviço) | `sc create HvLabA binPath= C:/hv/HvCoreLab.sys type= kernel` → ImagePath gravado `\??\C:\hv\HvCoreLab.sys`; `sc start` → **FAILED 577 "Windows cannot verify the digital signature for this file"** (DSE enforced) |
| passo que destrava | `kdu.exe -prv 30 -map C:/hv/HvCoreLab.sys` (KDU v1.5.0 build 2609, provider #30 = *AMD Ryzen Master Service Driver*; shellcode v1) → `Shellcode result: NTSTATUS (0x0)`, `Return value: 1`, sem reboot |
| nome de dispositivo abrível | `\\.\NUL` → **OPEN_OK** (canal stealth: hook de `IRP_MJ_DEVICE_CONTROL` em `\Device\Null`), validado por `PING` com marcador `flags=0x80000000`. `\\.\MoVanguard`, `\\.\HvCoreCtl`, `\\.\HvCorePhaseC` → err=2 (não existem no caminho mapeado) |
| IOCTL ida-e-volta (1 leitura de 8 B) | `mo_cli read 20060 0x7FF62C4B0000 8` → `status=0 transferred=8` bytes `4D 5A 90 00 03 00 00 00` ("MZ" do próprio cliente) |
| leitura de VA de kernel (mesmo IOCTL) | `0xFFFFF78000000000` (alias de `KUSER_SHARED_DATA`) → `00 00 00 00 00 00 A0 0F`; `0xFFFFF80000000000` → `status=1` (página não mapeada neste boot) |
| contexto de EPROCESS | `mo_cli attach 20060` → `cr3=0x44F62D000 peb=0x7AC583C000 base=0x7FF62C4B0000 size=0x9368000` (resolvido do EPROCESS do pid) |
| estado do driver | `sc query HvCoreR15` = STOPPED (caminho de boot intocado); o módulo vive **mapeado** (channel-watchdog.log ganhou 1 slot novo nesta carga: `VA=0xFFFFA38A5E10AED0 PA=0x857b0aed0`); `ping` → `driverBase=0x0 hvActive=0` (hypervisor residente NÃO ativo — esperado no caminho stealth) |

Réplica do número antigo, com o detalhe novo: `0xC000071C` = **STATUS_INVALID_THREAD** e o cliente **não** é
PPL (`NtQueryInformationProcess ProcessProtectionInformation` → `rc=0`, `Type=0 Audit=0`). Ou seja, o bloqueio
de injeção user-mode não vem de proteção de processo: o thread remoto **é criado** e morre invalidado.

## D1 — módulo nosso dentro do cliente (PARCIAL)

Números medidos nesta rodada:

```
OpenProcess(0x1F0FFF, 20060)                     -> handle ok (acesso total)
VirtualAllocEx(20060, hint, 4096, COMMIT|RESERVE, RWX) -> ok em 5 hints:
   0x10000000  0x100000000  0x7FF000000000  0x7FF52C4B0000  0x7FF800000000
NtAllocateVirtualMemory(20060, 4096, RWX)        -> rc=0x00000000 base=0x19311820000
   (esta VA especifica NAO e alcancavel pelo walker do driver: read/write = status=1 transferred=0;
    2ª VA do mesmo alloc idem — as 5 VAs com hint sao lidas normalmente)
WRITE do stub pelo DRIVER (kernel) @0x7FF52C4B0000, 16 B:
   write: status=0 transferred=16
   readback (driver): C7 05 16 00 00 00 48 56 43 30 B8 34 12 00 00 C3   <- byte-identico
CreateRemoteThread(20060, start=0x7FF52C4B0000) -> OK tid=21540
   exitCode = 0xC000071C (STATUS_INVALID_THREAD)  <- thread invalidado antes de executar
marcador @0x7FF52C4B0020 (lido pelo driver)      -> 00 00 00 00 00 00 00 00  (nada executou)
processo depois de tudo                          -> ALIVE pid=20060 threads=117
```

Stub (16 B): `mov dword [rip+0x16],0x30435648` (escreve `HVC0` na RVA 0x20) + `mov eax,0x1234` + `ret`
(o valor de retorno do thread seria o `exitCode`). Marcador, RVA e base publicados: **base 0x7FF52C4B0000,
marcador RVA 0x20, len 16 B**.

Conclusão medida do D1 até aqui: **o primitivo de escrita em kernel dentro do cliente funciona** (código nosso
byte-identico na VA do cliente, lido de volta pelo mesmo IOCTL), **execução ainda não**: o caminho de
*thread remoto* é invalidado pelo próprio cliente (0xC000071C), coerente com a refutação do prompt, e agora
com o número completo (a API "dá certo", o thread morre). Próximo passo obrigatório: criação de thread/APC
**de dentro do kernel** (novo IOCTL no módulo mapeado), não por API user-mode.

## Pontos fracos declarados

1. D1 não fechou: nenhum marcador foi escrito *por execução*; só provamos escrita/leitura kernel-side.
2. A leitura de 8 B "na VA do EPROCESS" literal não foi feita: o IOCTL atual lê VA (usuário **ou** kernel) mas
   não expõe `pid -> EPROCESS`; usei o contexto do EPROCESS (`cr3`/`peb` do attach) e a leitura de 8 B no
   base do cliente. O `pid->EPROCESS` entra junto com o IOCTL de execução (o driver novo resolve por
   `PsLookupProcessByProcessId`, sem símbolos).
3. Uma VA alocada (0x19311810000/0x19311820000) não é traduzível pelo walker do engine atual — limitação
   medida, contornada com hint; não investiguei a causa raiz (provável aritmética de índice no walker).
4. `sc start` de serviço próprio devolve 577 (DSE) — sem assinatura válida o caminho SCM está fechado; a
   carga depende do BYOVD (KDU + AMDRyzenMasterDriver). Se o provider for bloqueado por política, para.
5. Deixei 5 páginas RWX alocadas + o stub de 16 B na memória do cliente (estado de bancada, reportado).
6. `hvActive=0`: o hypervisor residente não está de pé; nada aqui depende dele, mas D2 (VM Luau in-client)
   provavelmente vai precisar de mais que o canal de leitura/escrita.


## D1 — 2a rodada: thread criado DE DENTRO DO KERNEL (execucao ainda nao observada)

Modulo one-shot proprio (`roblox/tool/lab/hvlab_exec.c` -> `C:\hv\lab\hvlab_exec.sys`, 7 680 B,
sha256 `740f6f0fd0dd5ab7e5fa8db37cc9eefaf00cc26c448fadcadc4829083cf1d00a`), mapeado com
`kdu -prv 30 -map C:/hv/lab/hvlab_exec.sys` (Shellcode result `0x0`, `Return value: 1`). O proprio
`DriverEntry` e o payload (sem device/IOCTL). Log completo em `roblox/tool/lab/evidencia_hvlab_exec_1.txt`.

```
pid alvo           = 0x4E5C        (20060, por nome)
PsLookupProcess    = 0x0           (STATUS_SUCCESS)
ZwAllocateVirtual  = 0x0  base=0x19311880000   (attached ao alvo, RWX)
readback do stub   = C7 05 16 00 00 00 48 56 43 30 B8 34 12 00 00 89 05 0F 00 00 00 C3  (22 B, byte-identico)
ObOpenObjectByPtr  = 0x0           (handle kernel-mode)
RtlCreateUserThread= 0xFFFFF80379510000
create thread      = 0x0           <- thread de USUARIO criado de dentro do kernel
wait ntstatus      = 0x0           (< 5 s)
marker @+0x20      = 0x0   valor @+0x24 = 0x0
VEREDITO: NAO EXECUTOU
```

Leitura honesta: criar thread de dentro do kernel **passa** (ao contrario de `CreateRemoteThread`
user-mode, que devolvia OK e morria com `0xC000071C`), mas o stub **nao escreveu nada** — a execucao
ainda nao esta provada. Discriminacao que falta (proxima medicao, 1 linha de log): reler os 22 B do
stub *depois* do wait, para separar (a) pagina invalidada/limpada pelo cliente, de (b) thread
invalidado no start (como no caminho user-mode). Primitiva alternativa ja na fila, pela regra das 3
falhas: `KeInitializeApc`+`KeInsertQueueApc` num thread existente do cliente (kernel-side, sem
`CreateThread`).

## Arquivos

- `roblox/tool/lab/HvLabProbe.ps1` — abre os nomes de dispositivo e lê o nível de proteção (PPL) do pid.
- `roblox/tool/lab/HvLabExec.ps1` — modos `alive|alloc|thread|read` (assistência user-mode para o D1).
- Build do modulo one-shot: `roblox/tool/lab/build_lab_exec.sh`.
- Driver mapeado: `C:\hv\HvCoreLab.sys` (binário fora do repo por política: `*.sys` é ignorado).
