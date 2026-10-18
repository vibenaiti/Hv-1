# Riot Vanguard — Arquitetura e superfície de ataque

Fontes: Archie's reversing diary (2025), KyTech, UnknownCheats, Matthew Contaldi, splintersfury, Microsoft docs. Marcadores: VERIFICADO (fonte pública com código/offsets), NÃO RE-VERIFICADO (claims de forums), INFERÊNCIA.

## Componentes

| Componente | Tipo | Função |
|------------|------|--------|
| `vgk.sys` | Kernel driver (boot-start) | Monitoramento em ring 0, callbacks, hooks, attestation |
| `vgc.exe` | Windows service (SYSTEM) | Backend communication, telemetry, ban enforcement |
| `VGTray.exe` | User-mode tray helper | UX, status, integração com launcher |
| `vgauth.exe` | Service auxiliar | Comunicação entre vgk e backend Riot (NÃO RE-VERIFICADO) |

## Modelo de boot

- **Pre-2026 / Win10**: `vgk.sys` carrega em `SERVICE_BOOT_START` (grupo "Base"), antes da maioria dos drivers e processos. VERIFICADO (KyTech + registry sample).
- **Vanguard On-Demand (a partir de 24/06/2026)**: driver dormente no boot, carrega sob demanda em Win11 25H2+ com SB+TPM+IOMMU+VBS+HVCI. No Win10 19041 mantém modelo legado. INFERÊNCIA.

## Callbacks e notificações conhecidos

| Mecanismo | Quantidade | RVA exemplo | Função |
|-----------|------------|-------------|--------|
| `PsSetCreateProcessNotifyRoutine` | 2 | `vgk+0xCC98`, `vgk+0xCD40` | Criação/término de processo; tamper/debug detection |
| `PsSetCreateProcessNotifyRoutineEx` | 1 | — | Pode bloquear criação de processo |
| `PsSetLoadImageNotifyRoutine` | 1 | `vgk+0xBEE4` | Hash/assinatura de DLLs/drivers carregados |
| `ObRegisterCallbacks` (thread) | ? | — | Code injection detection |
| Scan thread | ? | — | Hook detection, patch detection, VAD anomaly, module integrity |

## Hooks no kernel

| Hook | Local | Mecanismo | Observação |
|------|-------|-----------|------------|
| `HalPrivateDispatchTable+0x400` | `HalClearLastBranchRecordStack` | Tabela de dispatch `.data` | Chamado de `SwapContext`; toggle via `KiCpuTracingFlags` bit 1. Não protegido por PatchGuard. VERIFICADO (Archie) |
| `HalPrivateDispatchTable+0x248` | `HalCollectPmcCounters` | Tabela de dispatch `.data` | System call hook via `PerfGlobalGroupMask`; PatchGuard-compliant. VERIFICADO (Archie) |
| `KiPageFault` / page-fault handler | — | XD bit em regiões selecionadas | Captura execução de código de drivers manualmente mapeados. VERIFICADO (Contaldi) |
| `KiClearLastBranchRecordStack` | — | HalPrivateDispatchTable | Context switch tracing. VERIFICADO (Archie) |

Vanguard remove hooks antes de checks do Kernel Patch Protection. VERIFICADO (Contaldi stack trace).

## Detecção de VM / hypervisor

| Vetor | Como é lido | Expectativa real |
|-------|-------------|------------------|
| CPUID.1.ECX[31] | Instrução direta | 0 (sem hypervisor) |
| CPUID 0x40000000–0x400000FF | Instrução direta | Sem vendor string / comportamento de CPU real |
| PCI config `IN/OUT 0xCF8/0xCFC` | Port IO direto | VID/DID/classe/topologia coerente |
| SMBIOS/ACPI | Leitura direta de memória física | Strings/UUID/OEM coerentes |
| Timing (RDTSC gap) | Instrução direta | Nenhum gap anômalo após VMEXIT-forçador |

Vanguard usa **apenas instruções de hardware diretas** para detecção de VM; não usa APIs do kernel que possam ser hookadas. VERIFICADO (splintersfury).

## Bitmask de detecção `g_DetectionFlags`

| Bit | Valor | Fonte | Descrição |
|-----|-------|-------|-----------|
| 0 | 0x1 | CreateProcess CB | Tamper detection |
| 1 | 0x2 | CreateProcess CB | Debug detection |
| 2 | 0x4 | Scan thread | Hook detection |
| 3 | 0x8 | Scan thread | Patch detection |
| 5 | 0x20 | Scan thread | Module integrity violation |
| 10 | 0x400 | LoadImage CB | Suspicious image loaded |
| 11 | 0x800 | OB/Thread CB | Return address outside module |
| 12–16 | 0x1000–0x10000 | Scan thread | Scan checks / byte flags |
| 19 | 0x80000 | Scan thread | Module anomaly |
| 20 | 0x100000 | Scan thread | VAD anomaly |
| 24 | 0x1000000 | Scan thread | Scan check D |
| 26 | 0x4000000 | Thread CB | Code injection |

NÃO RE-VERIFICADO (offsets de build específico), mas consistente entre análises públicas.

## Erros / códigos de recusa

| Código | Causa |
|--------|-------|
| VAN 9001 | Secure Boot off (Win11) |
| VAN 9003 | TPM 2.0 off (Win11) |
| VAN 9005 | HVCI/VBS off ou config incompatível |
| VAN 9090 | Attestation/boot integrity falhou |

## Superfície de ataque para M (killer)

1. **Antes do boot**: bootkit EfiGuard/Elysium carrega antes do vgk e desabilita DSE/PatchGuard; carrega HvCore_v2 como boot-start unsigned.
2. **Em runtime (não recomendado contra boot-start vgk)**: como vgk carrega primeiro, qualquer driver carregado depois é inspecionado. Killer precisa nascer antes de vgk (bootkit) ou neutralizar vgk sem crash.
3. **Neutralização via hypervisor**: L0 pode interceptar callbacks, hooks e scan threads de vgk sem modificar `.text` do kernel (data-only).
4. **Blindagem do próprio killer**: esconder processos, memória, registry, arquivos.

## Superfície de ataque para O (cheat engine)

1. **Memory introspection**: L0 lê/escribe GPA do processo do jogo sem agente no guest.
2. **NPT shadow**: spoofar páginas que vgk/jogo leem para esconder modificações.
3. **Write-watch**: detectar quando vgk acessa regiões de memória do jogo.
4. **Input stealth**: injetar input via hypervisor ou user-mode escondido.
