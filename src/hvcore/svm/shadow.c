// ============================================================================
// svm/shadow.c — Stage C: motor de shadowing SVM dirigido por MANIFESTO.
//
// Fonte única de verdade: HV_SHADOW_PROFILE (hv_types.h), carregado via
// IOCTL_HV_SHADOW_LOAD_PROFILE (PASSIVE). ApplyProfile projeta o manifesto
// no registry lock-free abaixo; o root NUNCA derefere o profile — decide
// por (a) g_ProfileActive e (b) lookup no registry:
//   - sem profile ou GPA não listado          => #NPF = ERRO DE SISTEMA
//   - listado, StealthLevel=ACTIVE, fetch      => SHADOW SWAP (exec original)
//   - listado, ShadowType=DATA, fetch          => ERRO (manifesto proíbe exec)
//   - read/write em qualquer página listada    => cai no decoy sem fault
//
// Semântica por página: PTE do GPA aponta p/ página SOMBRA (decoy, NX=1).
//   - leitura/escrita  => atinge a sombra; conteúdo real invisível a scans

//   - fetch de instrução (só EXEC/CODE) => #NPF(ID) => swap p/ original +
//     arma TF => executa 1 instrução => #DB => restaura sombra e limpa TF.
//   SVM não tem MTF: RFLAGS.TF + intercept de #DB é o substituto. Se uma
//   interrupção do guest cair entre swap e #DB, o #DB sai dentro da ISR —
//   restauramos do mesmo jeito (ShadowResumeGpa diz QUAL página) e o fluxo
//   segue correto: a instrução escondida executou exatamente 1 vez.
//
// Concorrência: PTE swaps são por-vCPU (1 vCPU = 1 NPT) — nunca há corrida
// cross-CPU em PTE. Registry = slots com tombstone (Gpa=0); publicação
// escreve Gpa POR ÚLTIMO (InterlockedExchange64); root não toma lock.
//   Hide:   publica slot -> split + swap PTE de cada vCPU lançado.
//   Unhide: restaura OrigEntry em cada vCPU -> quiesce (ShadowResumeGpa==0
//           em todos os lançados) -> limpa slot -> libera sombra.
//   #NPF concorrente com Unhide só pode escrever OrigEntry (mesmo valor) —
//   benigno. #DB concorrente é coberto pelo quiesce.
//
// Invariante por vCPU: ShadowSwaps == ShadowRestores (cada fetch = 1 ciclo).
// PASSIVE only: ApplyProfile/ResetProfile/SelfTest. Root: HandleNpf/HandleDb
// — sem lock, sem alocação, sem espera.
// ============================================================================
#include <ntddk.h>
#include "svm/shadow.h"
#include "hv_svm.h"
#include "hvcore.h"  // para SVM_MMIO_MODE_* e SMBIOS constants

#define HV_TAG_SHADOW        'WDHS'    // poolmon: "SHDW"
#define HV_TAG_PROFILE       'FDHS'    // poolmon: "HDFP"
#define RFLAGS_TF            0x100ULL
#define NPT_NX               (1ULL << 63)
#define SVM_NPF_ID           (1ULL << 4)   // EXITINFO1: fault em instruction fetch
#define SVM_NPF_W            (1ULL << 1)   // EXITINFO1: fault em escrita

#define SVM_SHADOW_MAX_PAGES 64
#define SVM_SHADOW_REGION_MAX_BYTES (64 * 1024)   // cap por região (16 páginas)

typedef struct _SVM_SHADOW_PAGE {
    volatile UINT64 Gpa;      // 0 = slot livre (tombstone) — publicado por último
    UINT64 OrigEntry;         // PTE original (template; idêntica em todo vCPU)
    PVOID  ShadowVa;
    UINT64 ShadowEntry;       // shadowPa | perms | NX
    UINT32 AllowExec;         // manifesto: ShadowType EXEC/CODE=1, DATA=0
} SVM_SHADOW_PAGE;

static SVM_SHADOW_PAGE g_ShadowPages[SVM_SHADOW_MAX_PAGES];

// Manifesto instalado (cópia própria). Root só lê g_ProfileActive.
static HV_SHADOW_PROFILE* g_Profile = NULL;
static volatile LONG      g_ProfileActive = 0;

// ----------------------------------------------------------------------------

// array ESTÁTICO (sem free => sem lifetime issue em root), Msr publicado por
// último. Root faz lookup lock-free aqui — NUNCA no struct do profile.
// Valor mascarado = primeiros 8 bytes de MaskedData da entrada.
// ----------------------------------------------------------------------------
#define SVM_SPOOF_MAX_MSR 16
typedef struct _SVM_SPOOF_MSR {
    volatile UINT64 Msr;      // 0 = slot livre
    UINT64 Value;             // valor devolvido ao guest no RDMSR
} SVM_SPOOF_MSR;
static SVM_SPOOF_MSR g_SpoofMsrs[SVM_SPOOF_MAX_MSR];

// ----------------------------------------------------------------------------
// B3-CPUID: tabela de regras CPUID. Mesmo padrão tombstone dos MSRs, mas com
// flag separado (Leaf=0 é leaf válido): Reset zera o flag PRIMEIRO, Apply o
// publica por ÚLTIMO. Root lê lock-free — regra rasgada na janela de reset =
// "regra ausente" (CPUID passa nativo), nunca valor corrompido.
// Lookup: primeiro slot que casa vence (Leaf igual; Subleaf igual ou ANY).
// ----------------------------------------------------------------------------
static volatile HV_CPUID_RULE g_CpuidRules[HV_SHADOW_MAX_CPUID_RULES];
static volatile LONG          g_CpuidRuleOn[HV_SHADOW_MAX_CPUID_RULES];

// Root: aplica regras CPUID do profile sobre info[0..3] (EAX..EDX nativos).
// Roda no dispatcher. Conta ExitCounts[22] (lookup c/ profile) e [23] (hit).
BOOLEAN SvmShadowApplyCpuidRules(PVCPU vcpu, UINT32 leaf, UINT32 subleaf,
                                 UINT32 info[4])
{
    if (!g_ProfileActive)
        return FALSE;
    vcpu->ExitCounts[22]++;
    for (ULONG i = 0; i < HV_SHADOW_MAX_CPUID_RULES; i++) {
        if (!g_CpuidRuleOn[i])
            continue;
        if (g_CpuidRules[i].Leaf != leaf)
            continue;
        if (g_CpuidRules[i].Subleaf != HV_CPUID_ANY_SUBLEAF &&
            g_CpuidRules[i].Subleaf != subleaf)
            continue;
        info[0] = (info[0] & ~g_CpuidRules[i].EaxClear) | g_CpuidRules[i].EaxSet;
        info[1] = (info[1] & ~g_CpuidRules[i].EbxClear) | g_CpuidRules[i].EbxSet;
        info[2] = (info[2] & ~g_CpuidRules[i].EcxClear) | g_CpuidRules[i].EcxSet;
        info[3] = (info[3] & ~g_CpuidRules[i].EdxClear) | g_CpuidRules[i].EdxSet;
        vcpu->ExitCounts[23]++;
        return TRUE;
    }
    return FALSE;
}

// MSRPM: 8KB, 4 ranges de 2KB (bit_nr = range*2048*8 + (msr&0x1FFF)*2;
// read = bit_nr+0, write = bit_nr+1; '1' = intercepta). Fonte: KVM
// svm_msrpm_bit_nr() — pares de 2 bits INTERCALADOS (byte = (msr&0x1FFF)/4,
// par (msr%4)*2). MSR_PROT (Misc1 bit 28) é obrigatório p/ o mapa ter efeito.
static LONG SvmMsrpmByteOffset(UINT32 msr)
{
    if (msr <= 0x1FFF)                         return (LONG)(msr / 4);
    if (msr >= 0xC0000000 && msr <= 0xC0001FFF) return (LONG)(0x800  + (msr - 0xC0000000) / 4);
    if (msr >= 0xC0010000 && msr <= 0xC0011FFF) return (LONG)(0x1000 + (msr - 0xC0010000) / 4);
    if (msr >= 0xC0020000 && msr <= 0xC0021FFF) return (LONG)(0x1800 + (msr - 0xC0020000) / 4);
    return -1;
}

// PASSIVE: (des)programa o bit de READ de um MSR no MSRPM de todos os vCPUs
// lançados. Writes nunca são interceptados (risco de quebrar o OS > ganho).
static VOID SvmShadowMsrpmSetRead(UINT32 msr, BOOLEAN enable)
{
    LONG byteOff = SvmMsrpmByteOffset(msr);
    if (byteOff < 0)
        return;
    UINT32 bit = (msr % 4) * 2;          // par: +0 = read, +1 = write
    for (ULONG i = 0; i < g_Hv.CpuCount; i++) {
        PVCPU vcpu = g_Hv.Vcpus[i];
        if (!vcpu || !vcpu->Launched)
            continue;
        PUCHAR bm = (PUCHAR)SVM_PRIV(vcpu)->Msrpm;
        if (enable) bm[byteOff] |=  (UCHAR)(1u << bit);
        else        bm[byteOff] &= (UCHAR)~(1u << bit);
    }
}

// P3 self-protect: arma READ+WRITE de VM_CR/VM_HSAVE_PA num bitmap MSRPM.
// Chamado no init do vCPU (logo após o zero do bitmap). Estes bits NUNCA
// são limpos pelo republish de profile (que só toca MSRs do manifesto) —
// edge: se um manifesto futuro incluir esses MSRs, o unload dele limpa os
// bits (rearmar chamando de novo).
VOID SvmShadowArmSelfProtectMsrpm(PVOID msrpm)
{
    static const UINT32 kProt[2] = { MSR_AMD_VM_CR, MSR_AMD_VM_HSAVE_PA };
    for (ULONG i = 0; i < 2; i++) {
        LONG byteOff = SvmMsrpmByteOffset(kProt[i]);
        if (byteOff < 0)
            continue;
        UINT32 bit = (kProt[i] % 4) * 2;          // +0 read, +1 write
        ((PUCHAR)msrpm)[byteOff] |= (UCHAR)(3u << bit);
    }
}

// P3: verificação root-side — os bits read+write dos 2 MSRs sensíveis estão
// armados em todos os vCPUs lançados? (Não testa o valor devolvido ao guest;

VOID HvP3Check(PHV_P3_CHECK r)
{
    RtlZeroMemory(r, sizeof(*r));
    static const UINT32 kProt[2] = { MSR_AMD_VM_CR, MSR_AMD_VM_HSAVE_PA };
    for (ULONG i = 0; i < g_Hv.CpuCount; i++) {
        PVCPU vcpu = g_Hv.Vcpus[i];
        if (!vcpu || !vcpu->Launched)
            continue;
        r->CpuCount++;
        PUCHAR bm = (PUCHAR)SVM_PRIV(vcpu)->Msrpm;
        for (ULONG k = 0; k < 2; k++) {
            LONG byteOff = SvmMsrpmByteOffset(kProt[k]);
            if (byteOff < 0)
                continue;
            UINT32 bit = (kProt[k] % 4) * 2;
            UCHAR expected = (UCHAR)(3u << bit);
            if ((bm[byteOff] & expected) == expected) {
                if (k == 0) r->VmCrArmed++;
                else        r->HsaveArmed++;
            }
            if (r->CpuCount == 1) {   // evidência do cpu0
                if (k == 0) r->VmCrByte0  = bm[byteOff];
                else        r->HsaveByte0 = bm[byteOff];
            }
        }
    }
}


// FALSE = MSR não listado (caller executa o acesso real).
// P3-T: CPUID intercept sob demanda. OFF por default (latencia nativa de
// CPUID — o tell de timing #1); ON quando ha regra CPUID no profile.
VOID SvmShadowSetCpuidIntercept(BOOLEAN on)
{
#if defined(HV_BISECT_NO_CPUID)
    // BISECT: CPUID intercept nunca pode ser (re)armado sob esta flag.
    on = FALSE;
#endif
    for (ULONG i = 0; i < g_Hv.CpuCount; i++) {
        PVCPU v = g_Hv.Vcpus[i];
        if (!v || !v->Launched)
            continue;
        if (on) SVM_PRIV(v)->Vmcb->Control.InterceptMisc1 |=  SVM_INTERCEPT1_CPUID;
        else    SVM_PRIV(v)->Vmcb->Control.InterceptMisc1 &= ~SVM_INTERCEPT1_CPUID;
    }
}

BOOLEAN SvmShadowHandleMsr(PVCPU vcpu, PGUEST_REGS regs)
{
    UINT32 msr = (UINT32)regs->Rcx;
    // P3 self-protect (INDEPENDE de profile): esconder o estado SVM real.
    // Read  => 0 ("SVM nunca foi habilitado nesta máquina").
    // Write => swallow: protege o HV de SVMDIS hostil (anti-VM clássico) e
    //          mantém a ilusão. VM_HSAVE_PA real segue nosso (re-checado a
    //          cada VMRUN em svm.c).
    if (msr == MSR_AMD_VM_CR || msr == MSR_AMD_VM_HSAVE_PA) {
        if (!SVM_PRIV(vcpu)->Vmcb->Control.ExitInfo1) {   // RDMSR
            regs->Rax = 0;
            regs->Rdx = 0;
            SVM_PRIV(vcpu)->Vmcb->State.Rax = 0;
        }
        KdPrint(("HvCore/P3: MSR %08X %s mascarado\n",
                 msr, SVM_PRIV(vcpu)->Vmcb->Control.ExitInfo1 ? "wr" : "rd"));
        return TRUE;
    }
    if (!g_ProfileActive)
        return FALSE;
    for (ULONG i = 0; i < SVM_SPOOF_MAX_MSR; i++) {
        if (g_SpoofMsrs[i].Msr == msr) {
            UINT64 v = g_SpoofMsrs[i].Value;
            regs->Rax = (UINT32)v;
            regs->Rdx = (UINT32)(v >> 32);
            SVM_PRIV(vcpu)->Vmcb->State.Rax = regs->Rax;
            return TRUE;
        }
    }
    return FALSE;
}

// ----------------------------------------------------------------------------
static const SVM_SHADOW_PAGE* SvmShadowFind(UINT64 gpa)
{
    gpa &= ~0xFFFULL;
    for (ULONG i = 0; i < SVM_SHADOW_MAX_PAGES; i++)
        if (g_ShadowPages[i].Gpa == gpa)
            return &g_ShadowPages[i];
    return NULL;
}

// ----------------------------------------------------------------------------
// Root: #NPF. Só tratamos fetch (ID); read/write já cai na sombra sem fault.
// TRUE = Shadow Swap autorizado pelo manifesto. FALSE = erro de sistema
// (caller bugchecka com evidência).
// ----------------------------------------------------------------------------
BOOLEAN SvmShadowHandleNpf(PVCPU vcpu, UINT64 gpa, UINT64 info1)
{
    if (!g_ProfileActive)
        return FALSE;                    // sem manifesto: todo #NPF é erro
    if (!(info1 & SVM_NPF_ID))
        return FALSE;
    const SVM_SHADOW_PAGE* sp = SvmShadowFind(gpa);
    if (!sp)
        return FALSE;                    // GPA não listado: erro de sistema
    if (!sp->AllowExec)
        return FALSE;                    // página DATA: fetch proibido = erro
    PSVM_VCPU p = SVM_PRIV(vcpu);
    UINT64* pte = NptGetPte(p->Npt, gpa & ~0xFFFULL);
    if (!pte)
        return FALSE;
    *pte = sp->OrigEntry;
    p->ShadowResumeGpa = gpa & ~0xFFFULL;
    p->ShadowSwaps++;
    p->Vmcb->State.Rflags |= RFLAGS_TF;
    return TRUE;
}

// ----------------------------------------------------------------------------
// Estágio 1: MMIO trap passthrough (BAR PCIe) via NPT.
// Filosofia lazy: a página trapada fica PRESENT=0; no #NPF a página é
// liberada (PTE original) e o acesso executa NATIVO sob TF single-step;
// no #DB o trap é re-armado. Zero emulação/decode — custo = 2 exits/acesso.
// Telemetria: Hits + ciclos (#NPF->#DB) por região (hvctl mmiostat).
// Segurança anti-lockout: MaxHits>0 desarma a região sozinha.
// ----------------------------------------------------------------------------
// Estado da região (Active): 0=livre, 1=armada, 2=draining (auto-desarme).
// DRAIN (fix do hang 2026-09-16): o auto-desarme NUNCA toca NPT de outro vCPU
// em root. Quem atinge MaxHits faz CAS 1->2 e passa a dar bypass só do PRÓPRIO
// PTE; os demais vCPUs convergem ao faultar. Restore global + unmap só no
// IOCTL PASSIVE (HvMmioTrapClear).
#define SVM_NPT_PRESENT         (1ULL << 0)   // bit0 da nested PTE (npt.c)
#define SVM_MMIO_MAX_REGIONS    4
#define SVM_MMIO_MAX_PAGES      16
#define SVM_MMIO_MAX_RANGES     8

typedef struct _SVM_MMIO_RANGE {
    UINT16 Off;                         // offset dentro da região
    UINT16 Len;                         // 1..8
    UINT8  Value[8];                    // bytes emulados
} SVM_MMIO_RANGE;

typedef struct _SVM_MMIO_REGION {
    UINT64 GpaBase;                     // page-aligned
    UINT32 Pages;
    volatile LONG Active;
    UINT32 Mode;                        // PASSTHRU | EMULATE
    UINT64 MaxHits;
    UINT64 Hits;
    UINT64 EmulatedHits;                // acessos respondidos sem liberar a página
    UINT64 TotalCycles;                 // soma dos ciclos (#NPF->#DB)
    UINT64 MaxCycles;
    UINT64 LastRip;                     // observação: RIP do último acesso trapado
    UINT64 LastGpa;
    PVOID  MappedVa;                    // EMULATE: MmMapIoSpace do range (root lê o real)
    UINT32 RangeCount;
    SVM_MMIO_RANGE Ranges[SVM_MMIO_MAX_RANGES];
    UINT64 SavedPte[SVM_MMIO_MAX_PAGES];
} SVM_MMIO_REGION;

static SVM_MMIO_REGION g_MmioRegions[SVM_MMIO_MAX_REGIONS];

static SVM_MMIO_REGION* SvmMmioFind(UINT64 gpa)
{
    for (ULONG i = 0; i < SVM_MMIO_MAX_REGIONS; i++)
        if (g_MmioRegions[i].Active &&
            gpa >= g_MmioRegions[i].GpaBase &&
            gpa <  g_MmioRegions[i].GpaBase + (UINT64)g_MmioRegions[i].Pages * PAGE_SIZE)
            return &g_MmioRegions[i];
    return NULL;
}

// Restaura TODAS as páginas da região em TODOS os NPTs (root-safe: só escreve
// PTEs de páginas já splittadas; usada no auto-desarme e no TRAP_CLEAR).
static VOID SvmMmioRestoreAll(SVM_MMIO_REGION* r)
{
    for (ULONG i = 0; i < g_Hv.CpuCount; i++) {
        PVCPU v = g_Hv.Vcpus[i];
        if (!v || !v->Launched)
            continue;
        PEPT_STATE npt = SVM_PRIV(v)->Npt;
        for (UINT32 pg = 0; pg < r->Pages; pg++) {
            UINT64* pte = NptGetPte(npt, r->GpaBase + (UINT64)pg * PAGE_SIZE);
            if (pte)
                *pte = r->SavedPte[pg];
        }
    }
}

// PASSIVE: arma trap (PRESENT=0) em [Gpa, Gpa+Pages*4K). Idempotente-negativo:
// região sobreposta já ativa = erro. NPTs são identity idênticos; SavedPte
// vem do primeiro vCPU. Mode=EMULATE: mapeia o range p/ leitura root.
NTSTATUS HvMmioTrapSet(UINT64 gpa, UINT32 pages, UINT64 maxHits, UINT32 mode)
{
    KdPrint(("HvCore/MMIO: TrapSet entry gpa=0x%llX pages=%u mode=%u maxHits=%llu\n", gpa, pages, mode, maxHits));
    if (!gpa || (gpa & (PAGE_SIZE - 1))) {
        KdPrint(("HvCore/MMIO: FAIL - invalid gpa alignment gpa=0x%llX\n", gpa));
        return STATUS_INVALID_PARAMETER;
    }
    if (!pages || pages > SVM_MMIO_MAX_PAGES) {
        KdPrint(("HvCore/MMIO: FAIL - invalid pages=%u (max=%u)\n", pages, SVM_MMIO_MAX_PAGES));
        return STATUS_INVALID_PARAMETER;
    }
    KdPrint(("HvCore/MMIO: mode check: mode=%u max=%u\n", mode, SVM_MMIO_MODE_SMBIOS_READ_INTERCEPT));
    if (mode > SVM_MMIO_MODE_SMBIOS_READ_INTERCEPT) {
        KdPrint(("HvCore/MMIO: FAIL - invalid mode=%u (max=%u)\n", mode, SVM_MMIO_MODE_SMBIOS_READ_INTERCEPT));
        return STATUS_INVALID_PARAMETER;
    }
    KdPrint(("HvCore/MMIO: checking for existing trap\n"));
    if (SvmMmioFind(gpa)) {
        KdPrint(("HvCore/MMIO: FAIL - gpa=0x%llX already trapped\n", gpa));
        return STATUS_OBJECTID_EXISTS;
    }
    SVM_MMIO_REGION* r = NULL;
    for (ULONG i = 0; i < SVM_MMIO_MAX_REGIONS; i++)
        if (!g_MmioRegions[i].Active) { r = &g_MmioRegions[i]; break; }
    if (!r) {
        KdPrint(("HvCore/MMIO: FAIL - no free region slots\n"));
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    KdPrint(("HvCore/MMIO: found free region slot\n"));

    BOOLEAN firstVcpu = TRUE;
    for (ULONG i = 0; i < g_Hv.CpuCount; i++) {
        PVCPU v = g_Hv.Vcpus[i];
        if (!v || !v->Launched)
            continue;
        KdPrint(("HvCore/MMIO: vCPU %lu launched, splitting NPT\n", i));
        PEPT_STATE npt = SVM_PRIV(v)->Npt;
        for (UINT32 pg = 0; pg < pages; pg++) {
            UINT64 page = gpa + (UINT64)pg * PAGE_SIZE;
            if (!NptSplit2Mb(npt, page)) {
                KdPrint(("HvCore/MMIO: NptSplit2Mb FAILED for page %llu\n", page));
                goto fail;
            }
            UINT64* pte = NptGetPte(npt, page);
            if (!pte) {
                KdPrint(("HvCore/MMIO: NptGetPte FAILED for page %llu\n", page));
                goto fail;
            }
            if (firstVcpu)
                r->SavedPte[pg] = *pte;
            *pte &= ~SVM_NPT_PRESENT;
        }
        firstVcpu = FALSE;
    }
    if (firstVcpu)                      // nenhum vCPU lançado
    {
        KdPrint(("HvCore/MMIO: FAIL - firstVcpu still TRUE (no launched vCPUs)\n"));
        return STATUS_INVALID_DEVICE_STATE;
    }
    if (mode == SVM_MMIO_MODE_EMULATE) {
        PHYSICAL_ADDRESS pa;
        pa.QuadPart = (LONGLONG)gpa;
        r->MappedVa = MmMapIoSpace(pa, (SIZE_T)pages * PAGE_SIZE, MmNonCached);
        if (!r->MappedVa)
            goto fail;
    } else if (mode == SVM_MMIO_MODE_SMBIOS_READ_INTERCEPT) {
        // SMBIOS está em RAM física - não usamos MmMapIoSpace (só funciona para MMIO).

        // sem precisar ler a memória original (conhecemos o offset exato no UUID).
        r->MappedVa = NULL;
    }
    r->GpaBase = gpa;
    r->Pages = pages;
    r->Mode = mode;
    r->MaxHits = maxHits;
    r->Hits = r->EmulatedHits = r->TotalCycles = r->MaxCycles = 0;
    r->LastRip = r->LastGpa = 0;
    r->RangeCount = 0;
    InterlockedExchange(&r->Active, 1); // publica por último
    SvmAsmHypercallFlush();             // TLB deste vCPU; demais: próximo VMRUN
    KdPrint(("HvCore/MMIO: trap gpa=%llx pages=%lu mode=%lu maxHits=%llu\n", gpa, pages, mode, maxHits));
    return STATUS_SUCCESS;

fail:
    // unwind: restaura o que já foi alterado neste vCPU e nos anteriores
    for (ULONG i = 0; i < g_Hv.CpuCount; i++) {
        PVCPU v = g_Hv.Vcpus[i];
        if (!v || !v->Launched)
            continue;
        PEPT_STATE npt = SVM_PRIV(v)->Npt;
        for (UINT32 pg = 0; pg < pages; pg++) {
            UINT64* pte = NptGetPte(npt, gpa + (UINT64)pg * PAGE_SIZE);
            if (pte && firstVcpu)       // SavedPte só válido se já salvo
                *pte = r->SavedPte[pg];
        }
    }
    return STATUS_UNSUCCESSFUL;
}

// PASSIVE: desarma. Gpa=0 => todas as regiões (recovery).
NTSTATUS HvMmioTrapClear(UINT64 gpa)
{
    BOOLEAN any = FALSE;
    for (ULONG i = 0; i < SVM_MMIO_MAX_REGIONS; i++) {
        SVM_MMIO_REGION* r = &g_MmioRegions[i];
        if (!r->Active)
            continue;
        if (gpa && r->GpaBase != gpa)
            continue;
        InterlockedExchange(&r->Active, 0);
        SvmMmioRestoreAll(r);
        if (r->MappedVa) {
            MmUnmapIoSpace(r->MappedVa, (SIZE_T)r->Pages * PAGE_SIZE);
            r->MappedVa = NULL;
        }
        r->RangeCount = 0;
        any = TRUE;
    }
    if (!any)
        return STATUS_NOT_FOUND;
    SvmAsmHypercallFlush();
    return STATUS_SUCCESS;
}

VOID HvMmioStat(PHV_MMIO_STAT out)
{
    RtlZeroMemory(out, sizeof(*out));
    for (ULONG i = 0; i < SVM_MMIO_MAX_REGIONS; i++) {
        SVM_MMIO_REGION* r = &g_MmioRegions[i];
        if (!r->Active && !r->Hits)
            continue;                   // nunca usada
        HV_MMIO_REGION_STAT* s = &out->R[out->Count++];
        s->GpaBase = r->GpaBase;
        s->Pages = r->Pages;
        s->Active = (UINT32)r->Active;
        s->Mode = r->Mode;
        s->Hits = r->Hits;
        s->EmulatedHits = r->EmulatedHits;
        s->TotalCycles = r->TotalCycles;
        s->LastRip = r->LastRip;
        s->LastGpa = r->LastGpa;
        s->MaxCycles = r->MaxCycles;
    }
}

// PASSIVE: escrita física arbitrária via NPT map temporário.
// Usa MmMapIoSpace no PA (requer página reservada/non-paged).
// NOTA: RAM física do SO geralmente não é mapeável via MmMapIoSpace.
// Esta implementação tenta MmMapIoSpace; se falhar, retorna erro.
// Para escrita em RAM normal, seria necessário EPT hook (mais complexo).
NTSTATUS HvPhysWrite(UINT64 pa, const UCHAR* src, UINT32 len)
{
    if (!pa || !src || !len || len > 256)
        return STATUS_INVALID_PARAMETER;
    KdPrint(("HvCore/PhysWrite: attempt PA=0x%llX len=%u\n", pa, len));
    if (pa & (PAGE_SIZE - 1)) {
        // PA não alinhado a página: mapeia a página base
    }
    PHYSICAL_ADDRESS physAddr;
    physAddr.QuadPart = (LONGLONG)(pa & ~0xFFFULL);
    SIZE_T mapLen = PAGE_SIZE;
    PVOID va = MmMapIoSpace(physAddr, mapLen, MmNonCached);
    if (!va) {
        KdPrint(("HvCore/PhysWrite: MmMapIoSpace failed for PA=0x%llX\n", pa));
        return STATUS_UNSUCCESSFUL;
    }
    KdPrint(("HvCore/PhysWrite: MmMapIoSpace succeeded VA=%p\n", va));
    UINT64 offset = pa & 0xFFF;
    RtlCopyMemory((PUCHAR)va + offset, src, len);
    MmUnmapIoSpace(va, mapLen);
    KdPrint(("HvCore/PhysWrite: wrote %u bytes to PA=0x%llX\n", len, pa));
    return STATUS_SUCCESS;
}

// PASSIVE: define/substitui O range emulado da região (P1: IDR0-5 = 1 range).
NTSTATUS HvMmioEmulSet(UINT64 gpa, UINT32 off, UINT32 len, const UINT8* value)
{
    SVM_MMIO_REGION* r = SvmMmioFind(gpa);
    if (!r || r->Active != 1)
        return STATUS_NOT_FOUND;
    if (r->Mode == SVM_MMIO_MODE_EMULATE && !r->MappedVa)
        return STATUS_NOT_FOUND;
    if (r->Mode > SVM_MMIO_MODE_SMBIOS_READ_INTERCEPT || !len || len > 8 ||
        off + len > (UINT64)r->Pages * PAGE_SIZE)
        return STATUS_INVALID_PARAMETER;
    r->Ranges[0].Off = (UINT16)off;
    r->Ranges[0].Len = (UINT16)len;
    RtlCopyMemory(r->Ranges[0].Value, value, len);
    r->RangeCount = 1;
    KdPrint(("HvCore/MMIO: emul gpa=%llx off=%lu len=%lu\n", gpa, off, len));
    return STATUS_SUCCESS;
}

// ---------------------------------------------------------------------------
// Mini-decoder x86-64 p/ acessos MMIO estilo READ/WRITE_REGISTER_*.
// Cobre: mov r/m (0x88-0x8B, 0xC6/0xC7), movzx (0x0F B6/B7). Sem movsx/string/
// xmm — decode falha => caller cai no passthrough (diretriz).
// ---------------------------------------------------------------------------
static INT SvmMmioDecode(const UINT8* ip, INT* width, INT* isWrite,
                         INT* regIdx, BOOLEAN* zx)
{
    INT len = 0;
    BOOLEAN op66 = FALSE, rexW = FALSE;
    UINT8 rexR = 0;
    for (;;) {                                   // legacy prefixes
        UINT8 b = ip[len];
        if (b == 0x66) { op66 = TRUE; len++; continue; }
        if (b == 0x67 || b == 0xF0 || b == 0xF2 || b == 0xF3 ||
            b == 0x26 || b == 0x2E || b == 0x36 || b == 0x3E ||
            b == 0x64 || b == 0x65) { len++; continue; }
        break;
    }
    if ((ip[len] & 0xF0) == 0x40) {              // REX (último prefixo)
        rexW = (ip[len] & 8) != 0;
        rexR = (ip[len] & 4) ? 8 : 0;
        len++;
    }
    UINT8 op = ip[len];
    INT w = 0, wr = 0;
    BOOLEAN z = FALSE;
    if (op == 0x0F) {
        UINT8 op2 = ip[len + 1];
        if (op2 == 0xB6) { w = 1; z = TRUE; }
        else if (op2 == 0xB7) { w = 2; z = TRUE; }
        else return -1;                          // movsx e cia: passthrough
        len += 2;
    } else if (op == 0x8A) { w = 1; len++; }
    else if (op == 0x8B) { w = op66 ? 2 : (rexW ? 8 : 4); len++; }
    else if (op == 0x88) { w = 1; wr = 1; len++; }
    else if (op == 0x89) { w = op66 ? 2 : (rexW ? 8 : 4); wr = 1; len++; }
    else if (op == 0xC6) { w = 1; wr = 1; len++; }
    else if (op == 0xC7) { w = op66 ? 2 : 4; wr = 1; len++; }
    else return -1;
    UINT8 modrm = ip[len++];
    UINT8 mod = modrm >> 6, rm = modrm & 7;
    if (mod == 3)
        return -1;                               // reg-reg não faulta em MMIO
    if (rm == 4) {                               // SIB
        UINT8 sib = ip[len++];
        if (mod == 0 && (sib & 7) == 5) len += 4;
    }
    if (mod == 0 && rm == 5) len += 4;           // disp32 (RIP-rel ou abs)
    else if (mod == 1) len += 1;
    else if (mod == 2) len += 4;
    if (op == 0xC6) len += 1;                    // imm8
    else if (op == 0xC7) len += (w == 2 ? 2 : 4);// imm16/32
    *width = w;
    *isWrite = wr;
    *regIdx = ((modrm >> 3) & 7) | rexR;
    *zx = z;
    return len;
}

// Escreve resultado no registro guest (encoding ModRM: 0=rax..7=rdi, 8-15).
// Frame GUEST_REGS não tem RSP/RAX (vivem no VMCB; resume não lê RAX do frame).
static VOID SvmGuestWriteReg(PVCPU vcpu, PGUEST_REGS regs, INT idx,
                             UINT64 val, INT width, BOOLEAN zx)
{
    UINT64* slot;
    switch (idx) {
    case 0:  slot = &SVM_PRIV(vcpu)->Vmcb->State.Rax; break;
    case 1:  slot = &regs->Rcx; break;
    case 2:  slot = &regs->Rdx; break;
    case 3:  slot = &regs->Rbx; break;
    case 4:  slot = &SVM_PRIV(vcpu)->Vmcb->State.Rsp; break;
    case 5:  slot = &regs->Rbp; break;
    case 6:  slot = &regs->Rsi; break;
    case 7:  slot = &regs->Rdi; break;
    case 8:  slot = &regs->R8;  break;
    case 9:  slot = &regs->R9;  break;
    case 10: slot = &regs->R10; break;
    case 11: slot = &regs->R11; break;
    case 12: slot = &regs->R12; break;
    case 13: slot = &regs->R13; break;
    case 14: slot = &regs->R14; break;
    default: slot = &regs->R15; break;
    }
    if (zx || width == 4) {
        *slot = val;                             // movzx/mov r32: zero-extend
    } else if (width == 1) {
        *slot = (*slot & ~0xFFULL) | (val & 0xFF);
    } else if (width == 2) {
        *slot = (*slot & ~0xFFFFULL) | (val & 0xFFFF);
    } else {
        *slot = val;
    }
}

// EMULATE: responde o acesso sem liberar a página. TRUE = tratado (resume).
// FALSE = fora de range/decode falhou/rip não-kernel => passthrough.
static BOOLEAN SvmMmioEmulate(PVCPU vcpu, PGUEST_REGS regs, SVM_MMIO_REGION* r,
                              UINT64 gpa, UINT64 info1)
{
    UNREFERENCED_PARAMETER(info1);          // direção vem do decode (write/read)
    if (!r->MappedVa || !r->RangeCount)
        return FALSE;
    PSVM_VCPU p = SVM_PRIV(vcpu);
    PSVM_VMCB vmcb = p->Vmcb;
    if ((INT64)vmcb->State.Rip >= 0)
        return FALSE;                            // só emulamos código kernel
    INT width, isWrite, regIdx;
    BOOLEAN zx;
    INT len = SvmMmioDecode((const UINT8*)vmcb->State.Rip, &width, &isWrite,
                            &regIdx, &zx);
    if (len <= 0)
        return FALSE;
    UINT64 off = gpa - r->GpaBase;
    if (off + (UINT64)width > (UINT64)r->Pages * PAGE_SIZE)
        return FALSE;
    const SVM_MMIO_RANGE* rg = &r->Ranges[0];
    BOOLEAN hit = (off < (UINT64)rg->Off + rg->Len) &&
                  (off + width > rg->Off);
    // validação empírica NRIPS em #NPF (não usado p/ avanço — ainda)
    KdPrint(("HvCore/MMIO: emul rip=%llx next=%llx len=%d w=%d wr=%d off=%llx hit=%d\n",
             vmcb->State.Rip, vmcb->Control.NextRip, len, width, isWrite, off, hit));
    if (!hit)
        return FALSE;                            // resto da página: passthrough
    if (isWrite) {                               // write em range emulado: swallow
        vmcb->State.Rip += (UINT64)len;
        KdPrint(("HvCore/MMIO: write em range emulado (swallow) off=%llx\n", off));
        return TRUE;
    }
    // lê o real e compõe com os bytes emulados
    UINT64 val = 0;
    switch (width) {
    case 1: val = *(volatile UINT8*)((PUCHAR)r->MappedVa + off); break;
    case 2: val = *(volatile UINT16*)((PUCHAR)r->MappedVa + off); break;
    case 4: val = *(volatile UINT32*)((PUCHAR)r->MappedVa + off); break;
    default: val = *(volatile UINT64*)((PUCHAR)r->MappedVa + off); break;
    }
    for (UINT32 i = 0; i < (UINT32)width; i++) {
        UINT64 byteOff = off + i;
        if (byteOff >= rg->Off && byteOff < (UINT64)rg->Off + rg->Len)
            ((UINT8*)&val)[i] = rg->Value[byteOff - rg->Off];
    }
    SvmGuestWriteReg(vcpu, regs, regIdx, val, width, zx);
    vmcb->State.Rip += (UINT64)len;
    return TRUE;
}

// WRITE_INTERCEPT: modifica registrador fonte de instrução de escrita
// antes do passthrough nativo. TRUE = modificado + passthrough autorizado.
// FALSE = não tratado (passthrough normal).
static BOOLEAN SvmMmioInterceptWrite(PVCPU vcpu, PGUEST_REGS regs,
                                     SVM_MMIO_REGION* r, UINT64 gpa,
                                     UINT64 info1)
{
    UNREFERENCED_PARAMETER(info1); // já sabemos que é write (SVM_NPF_W)
    if (!r->MappedVa || !r->RangeCount)
        return FALSE;
    PSVM_VCPU p = SVM_PRIV(vcpu);
    PSVM_VMCB vmcb = p->Vmcb;
    if ((INT64)vmcb->State.Rip >= 0)
        return FALSE; // só kernel

    INT width, isWrite, regIdx;
    BOOLEAN zx;
    INT len = SvmMmioDecode((const UINT8*)vmcb->State.Rip, &width, &isWrite,
                            &regIdx, &zx);
    if (len <= 0 || !isWrite)
        return FALSE;

    UINT64 off = gpa - r->GpaBase;
    if (off + (UINT64)width > (UINT64)r->Pages * PAGE_SIZE)
        return FALSE;

    // Verifica se o GPA alvo é o buffer do MAC do miniport (PA 0x80300301C)
    // O MAC real está em +0x00, queremos substituir por 02AC3E02B650
    static const UINT64 TARGET_MAC_PA = 0x80300301CULL;
    static const UINT8 SPOOFED_MAC[6] = {0x02, 0xAC, 0x3E, 0x02, 0xB6, 0x50};
    UINT64 target_page = TARGET_MAC_PA & ~0xFFFULL;
    UINT64 this_page = gpa & ~0xFFFULL;
    if (this_page != target_page) {
        KdPrint(("HvCore/P5d: intercept write SKIP page mismatch this=0x%llX target=0x%llX off=%llx width=%d\n",
                 this_page, target_page, off, width));
        return FALSE; // não é a página do MAC do miniport
    }

    // Offsets dentro da página onde o miniport escreve o MAC
    // Pela análise: PA 0x80300301C tem MAC real em +0x00 e fake em +0x1C (ctx+0x1C)
    UINT64 offset_in_page = gpa & 0xFFF;
    if (offset_in_page != 0x00 && offset_in_page != 0x1C) {
        KdPrint(("HvCore/P5d: intercept write SKIP offset_in_page=0x%llX (expected 0x00 or 0x1C) gpa=0x%llX\n",
                 offset_in_page, gpa));
        return FALSE; // não é o campo MAC
    }

    KdPrint(("HvCore/P5d: intercept write HIT gpa=0x%llX off=0x%llX width=%d regIdx=%d\n",
             gpa, off, width, regIdx));

    // Decode para achar registrador fonte (src reg no ModRM reg field)
    UINT64* srcSlot = NULL;
    switch (regIdx) {
    case 0: srcSlot = &SVM_PRIV(vcpu)->Vmcb->State.Rax; break;
    case 1: srcSlot = &regs->Rcx; break;
    case 2: srcSlot = &regs->Rdx; break;
    case 3: srcSlot = &regs->Rbx; break;
    case 4: srcSlot = &SVM_PRIV(vcpu)->Vmcb->State.Rsp; break;
    case 5: srcSlot = &regs->Rbp; break;
    case 6: srcSlot = &regs->Rsi; break;
    case 7: srcSlot = &regs->Rdi; break;
    case 8:  srcSlot = &regs->R8;  break;
    case 9:  srcSlot = &regs->R9;  break;
    case 10: srcSlot = &regs->R10; break;
    case 11: srcSlot = &regs->R11; break;
    case 12: srcSlot = &regs->R12; break;
    case 13: srcSlot = &regs->R13; break;
    case 14: srcSlot = &regs->R14; break;
    case 15: srcSlot = &regs->R15; break;
    default: return FALSE;
    }


    // O miniport usa MOV [rdi+...], rax ou MOV [rdi+...], rdx etc.
    // width = 6 bytes (mov [mem], r64? não, 6 bytes = 2x32 ou 3x16 ou 6x8)
    // Se width==6, provavelmente MOV QWORD [mem], RAX (8 bytes) mas só 6 escritos

    UINT64 newVal = 0;
    if (width <= 8) {
        RtlCopyMemory(&newVal, SPOOFED_MAC, width);
        if (zx || width == 4) {
            *srcSlot = newVal;
        } else if (width == 1) {
            *srcSlot = (*srcSlot & ~0xFFULL) | (newVal & 0xFF);
        } else if (width == 2) {
            *srcSlot = (*srcSlot & ~0xFFFFULL) | (newVal & 0xFFFF);
        } else {
            *srcSlot = newVal;
        }
        KdPrint(("HvCore/P5d: intercept write MAC spoof reg=%d width=%d off=%llx gpa=%llx\n",
                 regIdx, width, off, gpa));
        return TRUE;
    }
    return FALSE;
}

// READ_INTERCEPT: intercepta leitura do buffer MAC do miniport (MOV reg, [mem])

static BOOLEAN SvmMmioInterceptRead(PVCPU vcpu, PGUEST_REGS regs,
                                    SVM_MMIO_REGION* r, UINT64 gpa,
                                    UINT64 info1)
{
    UNREFERENCED_PARAMETER(info1); // sabemos que NÃO é write (sem SVM_NPF_W)
    if (!r->MappedVa || !r->RangeCount)
        return FALSE;
    PSVM_VCPU p = SVM_PRIV(vcpu);
    PSVM_VMCB vmcb = p->Vmcb;
    if ((INT64)vmcb->State.Rip >= 0)
        return FALSE; // só kernel

    INT width, isWrite, regIdx;
    BOOLEAN zx;
    INT len = SvmMmioDecode((const UINT8*)vmcb->State.Rip, &width, &isWrite,
                            &regIdx, &zx);
    if (len <= 0 || isWrite)
        return FALSE; // só intercepta LEITURA

    UINT64 off = gpa - r->GpaBase;
    if (off + (UINT64)width > (UINT64)r->Pages * PAGE_SIZE)
        return FALSE;

    // Verifica se o GPA alvo é o buffer do MAC do miniport (PA 0x80300301C)
    static const UINT64 TARGET_MAC_PA = 0x80300301CULL;
    static const UINT8 SPOOFED_MAC[6] = {0x02, 0xAC, 0x3E, 0x02, 0xB6, 0x50};
    UINT64 target_page = TARGET_MAC_PA & ~0xFFFULL;
    UINT64 this_page = gpa & ~0xFFFULL;
    if (this_page != target_page) {
        KdPrint(("HvCore/P5d: intercept read SKIP page mismatch this=0x%llX target=0x%llX off=%llx width=%d\n",
                 this_page, target_page, off, width));
        return FALSE;
    }

    UINT64 offset_in_page = gpa & 0xFFF;
    if (offset_in_page != 0x00 && offset_in_page != 0x1C) {
        KdPrint(("HvCore/P5d: intercept read SKIP offset_in_page=0x%llX (expected 0x00 or 0x1C) gpa=0x%llX\n",
                 offset_in_page, gpa));
        return FALSE;
    }

    KdPrint(("HvCore/P5d: intercept read HIT gpa=0x%llX off=0x%llX width=%d regIdx=%d\n",
             gpa, off, width, regIdx));

    // Registrador destino (onde o valor lido será escrito)
    UINT64* dstSlot = NULL;
    switch (regIdx) {
    case 0: dstSlot = &SVM_PRIV(vcpu)->Vmcb->State.Rax; break;
    case 1: dstSlot = &regs->Rcx; break;
    case 2: dstSlot = &regs->Rdx; break;
    case 3: dstSlot = &regs->Rbx; break;
    case 4: dstSlot = &SVM_PRIV(vcpu)->Vmcb->State.Rsp; break;
    case 5: dstSlot = &regs->Rbp; break;
    case 6: dstSlot = &regs->Rsi; break;
    case 7: dstSlot = &regs->Rdi; break;
    case 8:  dstSlot = &regs->R8;  break;
    case 9:  dstSlot = &regs->R9;  break;
    case 10: dstSlot = &regs->R10; break;
    case 11: dstSlot = &regs->R11; break;
    case 12: dstSlot = &regs->R12; break;
    case 13: dstSlot = &regs->R13; break;
    case 14: dstSlot = &regs->R14; break;
    case 15: dstSlot = &regs->R15; break;
    default: return FALSE;
    }


    UINT64 newVal = 0;
    if (width <= 8) {
        RtlCopyMemory(&newVal, SPOOFED_MAC, width);
        if (zx || width == 4) {
            *dstSlot = newVal;
        } else if (width == 1) {
            *dstSlot = (*dstSlot & ~0xFFULL) | (newVal & 0xFF);
        } else if (width == 2) {
            *dstSlot = (*dstSlot & ~0xFFFFULL) | (newVal & 0xFFFF);
        } else {
            *dstSlot = newVal;
        }
        KdPrint(("HvCore/P5d: intercept read MAC spoof reg=%d width=%d off=%llx gpa=%llx\n",
                 regIdx, width, off, gpa));
        return TRUE;
    }
    return FALSE;
}

// READ_INTERCEPT SMBIOS: intercepta leitura da tabela SMBIOS (Type 1 UUID)

static BOOLEAN SvmMmioInterceptReadSmbios(PVCPU vcpu, PGUEST_REGS regs,
                                          SVM_MMIO_REGION* r, UINT64 gpa,
                                          UINT64 info1)
{
    UNREFERENCED_PARAMETER(info1); // sabemos que NÃO é write (sem SVM_NPF_W)
    if (!r->MappedVa || !r->RangeCount)
        return FALSE;
    PSVM_VCPU p = SVM_PRIV(vcpu);
    PSVM_VMCB vmcb = p->Vmcb;
    if ((INT64)vmcb->State.Rip >= 0)
        return FALSE; // só kernel

    INT width, isWrite, regIdx;
    BOOLEAN zx;
    INT len = SvmMmioDecode((const UINT8*)vmcb->State.Rip, &width, &isWrite,
                            &regIdx, &zx);
    if (len <= 0 || isWrite)
        return FALSE; // só intercepta LEITURA

    UINT64 off = gpa - r->GpaBase;
    if (off + (UINT64)width > (UINT64)r->Pages * PAGE_SIZE)
        return FALSE;

    // SMBIOS Type 1 UUID está em offset 0x4C (8 bytes) + 0x54 (6 bytes MAC) = 0x4C..0x5B
    // A estrutura SMBIOS começa no GPA base da região
    static const UINT8 SPOOFED_MAC[6] = {0x02, 0xAC, 0x3E, 0x02, 0xB6, 0x50};
    
    // Verifica se a leitura atinge o campo MAC do UUID (offset 0x54..0x5B no Type 1)
    // O Type 1 começa em offset 0x00 da tabela SMBIOS
    // Type 1 header: 4 bytes (type=1, length, handle)
    // UUID: 16 bytes em offset 0x08 do Type 1 = offset 0x0C da tabela
    // MAC está nos últimos 6 bytes do UUID = offset 0x16..0x1B do Type 1 = offset 0x1A..0x1F da tabela
    // Mas na prática o Windows lê via GetSystemFirmwareTable que copia tudo
    
    // Range configurado via HvMmioEmulSet deve cobrir o UUID completo (16 bytes em offset 0x4C)
    // Vamos verificar se a leitura está no range emulado
    BOOLEAN hit = FALSE;
    for (UINT32 ri = 0; ri < r->RangeCount; ri++) {
        if (off < (UINT64)r->Ranges[ri].Off + r->Ranges[ri].Len &&
            off + width > r->Ranges[ri].Off) {
            hit = TRUE;
            break;
        }
    }
    if (!hit)
        return FALSE; // fora do range emulado = passthrough

    KdPrint(("HvCore/SMBIOS: intercept read HIT gpa=0x%llX off=0x%llX width=%d regIdx=%d\n",
             gpa, off, width, regIdx));

    // Registrador destino
    UINT64* dstSlot = NULL;
    switch (regIdx) {
    case 0: dstSlot = &SVM_PRIV(vcpu)->Vmcb->State.Rax; break;
    case 1: dstSlot = &regs->Rcx; break;
    case 2: dstSlot = &regs->Rdx; break;
    case 3: dstSlot = &regs->Rbx; break;
    case 4: dstSlot = &SVM_PRIV(vcpu)->Vmcb->State.Rsp; break;
    case 5: dstSlot = &regs->Rbp; break;
    case 6: dstSlot = &regs->Rsi; break;
    case 7: dstSlot = &regs->Rdi; break;
    case 8:  dstSlot = &regs->R8;  break;
    case 9:  dstSlot = &regs->R9;  break;
    case 10: dstSlot = &regs->R10; break;
    case 11: dstSlot = &regs->R11; break;
    case 12: dstSlot = &regs->R12; break;
    case 13: dstSlot = &regs->R13; break;
    case 14: dstSlot = &regs->R14; break;
    case 15: dstSlot = &regs->R15; break;
    default: return FALSE;
    }

    // Lê o valor real da memória
    UINT64 val = 0;
    switch (width) {
    case 1: val = *(volatile UINT8*)((PUCHAR)r->MappedVa + off); break;
    case 2: val = *(volatile UINT16*)((PUCHAR)r->MappedVa + off); break;
    case 4: val = *(volatile UINT32*)((PUCHAR)r->MappedVa + off); break;
    default: val = *(volatile UINT64*)((PUCHAR)r->MappedVa + off); break;
    }


    // UUID offset 0x4C..0x5B (16 bytes), MAC nos últimos 6 bytes = 0x54..0x59
    for (UINT32 i = 0; i < (UINT32)width; i++) {
        UINT64 byteOff = off + i;
        if (byteOff >= 0x54 && byteOff < 0x5A) { // MAC bytes no UUID
            ((UINT8*)&val)[i] = SPOOFED_MAC[byteOff - 0x54];
        }
    }

    if (zx || width == 4) {
        *dstSlot = val;
    } else if (width == 1) {
        *dstSlot = (*dstSlot & ~0xFFULL) | (val & 0xFF);
    } else if (width == 2) {
        *dstSlot = (*dstSlot & ~0xFFFFULL) | (val & 0xFFFF);
    } else {
        *dstSlot = val;
    }
    KdPrint(("HvCore/SMBIOS: intercept read MAC spoof reg=%d width=%d off=%llx gpa=%llx val=%llx\n",
             regIdx, width, off, gpa, val));
    return TRUE;
}

// Root: #NPF em GPA trapado. TRUE = passthrough (página liberada + TF),
// emulado (resposta sintética) ou auto-desarme. FALSE = não é nosso.
BOOLEAN SvmMmioHandleNpf(PVCPU vcpu, PGUEST_REGS regs, UINT64 gpa, UINT64 info1)
{
    if (info1 & SVM_NPF_ID)
        return FALSE;                   // fetch de instrução em MMIO = bug real
    SVM_MMIO_REGION* r = SvmMmioFind(gpa);
    if (!r)
        return FALSE;
    PSVM_VCPU p = SVM_PRIV(vcpu);
    UINT64 page = gpa & ~(PAGE_SIZE - 1);
    // DRAIN (pós-MaxHits): bypass só do PRÓPRIO NPT; convergência por vCPU.
    // NUNCA toca NPT alheio em root (fix do hang 2026-09-16).
    if (r->Active == 2) {
        UINT64* pte = NptGetPte(p->Npt, page);
        if (pte)
            *pte = r->SavedPte[(page - r->GpaBase) / PAGE_SIZE];
        return TRUE;
    }
    r->Hits++;
    // observação: LastRip/LastGpa só quando o GPA cai num range (se houver) —
    // filtra o ruído da página quente (P1 obs-mode: range = campo do contexto)
    if (!r->RangeCount) {
        r->LastRip = p->Vmcb->State.Rip;
        r->LastGpa = gpa;
    } else {
        UINT32 goff = (UINT32)(gpa - r->GpaBase);
        for (UINT32 ri = 0; ri < r->RangeCount; ri++)
            if (goff >= r->Ranges[ri].Off && goff < (UINT32)r->Ranges[ri].Off + r->Ranges[ri].Len) {
                r->LastRip = p->Vmcb->State.Rip;
                r->LastGpa = gpa;
                break;
            }
    }
    if (r->MaxHits && r->Hits >= r->MaxHits) {
        if (InterlockedCompareExchange(&r->Active, 2, 1) == 1)
            KdPrint(("HvCore/MMIO: MaxHits — drain gpa=%llx hits=%llu\n", r->GpaBase, r->Hits));
        UINT64* pte = NptGetPte(p->Npt, page);
        if (pte)
            *pte = r->SavedPte[(page - r->GpaBase) / PAGE_SIZE];
        return TRUE;                    // reexecuta nativo, sem TF
    }
    if (r->Mode == SVM_MMIO_MODE_EMULATE &&
        SvmMmioEmulate(vcpu, regs, r, gpa, info1)) {
        r->EmulatedHits++;
        return TRUE;
    }
    // write-intercept: modifica registrador fonte da escrita antes do passthrough
    if (r->Mode == SVM_MMIO_MODE_WRITE_INTERCEPT &&
        (info1 & SVM_NPF_W)) {
        if (SvmMmioInterceptWrite(vcpu, regs, r, gpa, info1)) {
            r->EmulatedHits++;
            // passthrough com reg fonte modificado
            UINT64* pte = NptGetPte(p->Npt, page);
            if (!pte)
                return FALSE;
            *pte = r->SavedPte[(page - r->GpaBase) / PAGE_SIZE];
            if (p->MmioStepCount < 4) {
                if (!p->MmioStepCount)
                    p->MmioStepT0 = __rdtsc();
                p->MmioStepGpas[p->MmioStepCount++] = page;
            }
            p->Vmcb->State.Rflags |= RFLAGS_TF;
            return TRUE;
        }
    }

    if (r->Mode == SVM_MMIO_MODE_READ_INTERCEPT &&
        !(info1 & SVM_NPF_W)) {
        if (SvmMmioInterceptRead(vcpu, regs, r, gpa, info1)) {
            r->EmulatedHits++;
            // passthrough com reg destino modificado
            UINT64* pte = NptGetPte(p->Npt, page);
            if (!pte)
                return FALSE;
            *pte = r->SavedPte[(page - r->GpaBase) / PAGE_SIZE];
            if (p->MmioStepCount < 4) {
                if (!p->MmioStepCount)
                    p->MmioStepT0 = __rdtsc();
                p->MmioStepGpas[p->MmioStepCount++] = page;
            }
            p->Vmcb->State.Rflags |= RFLAGS_TF;
            return TRUE;
        }
    }

    if (r->Mode == SVM_MMIO_MODE_SMBIOS_READ_INTERCEPT &&
        !(info1 & SVM_NPF_W)) {
        if (SvmMmioInterceptReadSmbios(vcpu, regs, r, gpa, info1)) {
            r->EmulatedHits++;
            // passthrough com reg destino modificado
            UINT64* pte = NptGetPte(p->Npt, page);
            if (!pte)
                return FALSE;
            *pte = r->SavedPte[(page - r->GpaBase) / PAGE_SIZE];
            if (p->MmioStepCount < 4) {
                if (!p->MmioStepCount)
                    p->MmioStepT0 = __rdtsc();
                p->MmioStepGpas[p->MmioStepCount++] = page;
            }
            p->Vmcb->State.Rflags |= RFLAGS_TF;
            return TRUE;
        }
    }
    // passthrough: libera a página, executa nativo sob TF, re-arma no #DB
    UINT64* pte = NptGetPte(p->Npt, page);
    if (!pte)
        return FALSE;
    *pte = r->SavedPte[(page - r->GpaBase) / PAGE_SIZE];
    if (p->MmioStepCount < 4) {
        if (!p->MmioStepCount)
            p->MmioStepT0 = __rdtsc();
        p->MmioStepGpas[p->MmioStepCount++] = page;
    }
    // overflow (>4 páginas numa instrução): páginas ficam livres; sem crash.
    p->Vmcb->State.Rflags |= RFLAGS_TF;
    return TRUE;
}

// ----------------------------------------------------------------------------
// Root: #DB (0x41). TRUE = nosso TF (restaurado); FALSE = #DB alheio — o
// caller reflete pro guest via EventInj.
// ----------------------------------------------------------------------------
BOOLEAN SvmShadowHandleDb(PVCPU vcpu)
{
    PSVM_VCPU p = SVM_PRIV(vcpu);
    // Estágio 1: #DB de single-step MMIO tem prioridade (flag independente).
    if (p->MmioStepCount) {
        UINT64 dt = __rdtsc() - p->MmioStepT0;
        for (UINT32 i = 0; i < p->MmioStepCount; i++) {
            SVM_MMIO_REGION* r = SvmMmioFind(p->MmioStepGpas[i]);
            if (r && r->Active == 1) {           // draining/inativa: não re-arma
                UINT64* pte = NptGetPte(p->Npt, p->MmioStepGpas[i]);
                if (pte)
                    *pte &= ~SVM_NPT_PRESENT;      // re-arma o trap
                r->TotalCycles += dt;
                if (dt > r->MaxCycles)
                    r->MaxCycles = dt;
            }
            p->MmioStepGpas[i] = 0;
        }
        p->MmioStepCount = 0;
        p->Vmcb->State.Rflags &= ~RFLAGS_TF;
        return TRUE;
    }
    UINT64 gpa = p->ShadowResumeGpa;
    if (!gpa)
        return FALSE;
    const SVM_SHADOW_PAGE* sp = SvmShadowFind(gpa);
    if (sp) {
        UINT64* pte = NptGetPte(p->Npt, gpa);
        if (pte)
            *pte = sp->ShadowEntry;
    }
    p->ShadowResumeGpa = 0;
    p->ShadowRestores++;
    p->Vmcb->State.Rflags &= ~RFLAGS_TF;
    return TRUE;
}

// PASSIVE: esconde 1 página 4KB em todos os vCPUs lançados. Idempotente.
// allowExec vem do ShadowType do manifesto. Decoy nasce zerado; MaskedData

// seed=1: decoy nasce CÓPIA da página original (região compartilhada, ex.:
// SMBIOS) — DEVE acontecer antes do swap do PTE; depois do swap qualquer
// leitura do GPA cai no próprio decoy (lição: seed pós-swap copiou zeros).
static BOOLEAN SvmShadowHideEx(UINT64 gpa, UINT32 allowExec, BOOLEAN seed)
{
    gpa &= ~0xFFFULL;
    const SVM_SHADOW_PAGE* existing = SvmShadowFind(gpa);
    if (existing) {
        // Idempotente, mas nunca rebaixa DATA->EXEC silenciosamente:
        // a primeira classificação do manifesto vence.
        ((SVM_SHADOW_PAGE*)existing)->AllowExec |= allowExec;
        return TRUE;
    }

    ULONG slot = SVM_SHADOW_MAX_PAGES;
    for (ULONG i = 0; i < SVM_SHADOW_MAX_PAGES; i++)
        if (!g_ShadowPages[i].Gpa) { slot = i; break; }
    if (slot == SVM_SHADOW_MAX_PAGES)
        return FALSE;

    PVOID shadow = ExAllocatePool2(POOL_FLAG_NON_PAGED, PAGE_SIZE, HV_TAG_SHADOW);
    if (!shadow)
        return FALSE;
    if (seed) {
        // Identity NPT ainda aponta p/ original: cópia lê o conteúdo REAL.
        PHYSICAL_ADDRESS pa;
        pa.QuadPart = gpa;
        PUCHAR src = (PUCHAR)MmMapIoSpace(pa, PAGE_SIZE, MmNonCached);
        if (!src) {
            ExFreePoolWithTag(shadow, HV_TAG_SHADOW);
            return FALSE;
        }
        RtlCopyMemory(shadow, src, PAGE_SIZE);
        MmUnmapIoSpace(src, PAGE_SIZE);
    } else {
        RtlZeroMemory(shadow, PAGE_SIZE);
    }

    SVM_SHADOW_PAGE* sp = &g_ShadowPages[slot];
    sp->ShadowVa = shadow;
    sp->ShadowEntry = ((UINT64)MmGetPhysicalAddress(shadow).QuadPart) |
                      0x7ULL /* P|RW|US */ | NPT_NX;
    sp->OrigEntry = 0;
    sp->AllowExec = allowExec;

    // Split + template OrigEntry no primeiro vCPU; demais devem replicar.
    BOOLEAN first = TRUE;
    for (ULONG i = 0; i < g_Hv.CpuCount; i++) {
        PVCPU vcpu = g_Hv.Vcpus[i];
        if (!vcpu || !vcpu->Launched)
            continue;
        PSVM_VCPU p = SVM_PRIV(vcpu);
        if (!NptSplit2Mb(p->Npt, gpa))
            goto fail;
        UINT64* pte = NptGetPte(p->Npt, gpa);
        if (!pte)
            goto fail;
        if (first) { sp->OrigEntry = *pte; first = FALSE; }
    }
    if (!sp->OrigEntry)
        goto fail;                       // nenhum vCPU lançado

    // Publica (Gpa por último) ANTES de qualquer swap — ver contrato acima.
    InterlockedExchange64((volatile LONG64*)&sp->Gpa, (LONG64)gpa);

    for (ULONG i = 0; i < g_Hv.CpuCount; i++) {
        PVCPU vcpu = g_Hv.Vcpus[i];
        if (!vcpu || !vcpu->Launched)
            continue;
        UINT64* pte = NptGetPte(SVM_PRIV(vcpu)->Npt, gpa);
        if (pte)
            *pte = sp->ShadowEntry;
    }
    KdPrint(("HvCore/SHDW: hide gpa=%llx exec=%u\n", gpa, allowExec));
    // Round-trip p/ root: hypercall => #VMEXIT => VMRUN com
    // TlbControl=FLUSH_GUEST => derruba o TLB combinado DESTE vCPU (o swap
    // foi feito em contexto guest; sem um VMRUN intermediário a tradução
    // velha seguiria cacheada). Demais vCPUs: flush no próximo VMRUN deles.
    // P3-T: hypercall (CPUID intercept pode estar OFF por default).
    // TODO(shadow-prod): IPI de quiesce p/ efeito imediato em todos os CPUs.
    SvmAsmHypercallFlush();
    return TRUE;

fail:
    ExFreePoolWithTag(shadow, HV_TAG_SHADOW);
    sp->ShadowVa = NULL;
    return FALSE;
}

// ----------------------------------------------------------------------------
// PASSIVE: desfaz o hide. Restaura PTEs -> quiesce -> tombstone -> free.
// ----------------------------------------------------------------------------
static BOOLEAN SvmShadowUnhide(UINT64 gpa)
{
    gpa &= ~0xFFFULL;
    const SVM_SHADOW_PAGE* sp = SvmShadowFind(gpa);
    if (!sp)
        return FALSE;

    for (ULONG i = 0; i < g_Hv.CpuCount; i++) {
        PVCPU vcpu = g_Hv.Vcpus[i];
        if (!vcpu || !vcpu->Launched)
            continue;
        UINT64* pte = NptGetPte(SVM_PRIV(vcpu)->Npt, gpa);
        if (pte)
            *pte = sp->OrigEntry;
    }

    // Quiesce: nenhum vCPU pode estar com swap em voo antes de limpar/free.
    for (ULONG spin = 0; spin < 10000; spin++) {
        BOOLEAN busy = FALSE;
        for (ULONG i = 0; i < g_Hv.CpuCount; i++) {
            PVCPU vcpu = g_Hv.Vcpus[i];
            if (vcpu && vcpu->Launched && SVM_PRIV(vcpu)->ShadowResumeGpa)
                busy = TRUE;
        }
        if (!busy) break;
        KeStallExecutionProcessor(1);    // ~1us por iteração => ~10ms cap
    }

    InterlockedExchange64((volatile LONG64*)&sp->Gpa, 0);
    ExFreePoolWithTag(sp->ShadowVa, HV_TAG_SHADOW);
    ((SVM_SHADOW_PAGE*)sp)->ShadowVa = NULL;
    // Mesmo round-trip do Hide: flush do TLB combinado deste vCPU (P3-T: hypercall).
    SvmAsmHypercallFlush();
    return TRUE;
}

// Escreve MaskedData no decoy da página que contém (gpa+offset).
static BOOLEAN SvmShadowWriteDecoy(UINT64 gpa, UINT64 offsetInRegion,
                                   const UINT8* data, ULONG len)
{
    if (!len || (offsetInRegion & (PAGE_SIZE - 1)) + len > PAGE_SIZE)
        return FALSE;                    // escopo: MaskedData não cruza página
    const SVM_SHADOW_PAGE* sp = SvmShadowFind(gpa + offsetInRegion);
    if (!sp || !sp->ShadowVa)
        return FALSE;
    RtlCopyMemory((PUCHAR)sp->ShadowVa + (offsetInRegion & (PAGE_SIZE - 1)),
                  data, len);
    return TRUE;
}

// ----------------------------------------------------------------------------
// Validação do manifesto (antes de qualquer mutação). Regras:
//  - header: magic/version/counts dentro dos caps;

//  - Hide: Gpa page-aligned, Size 1..64KB;
//  - Intercepts NPF/DB: TargetAddress page-aligned; MSR/CPUID: só registram
//    (enforcement B3); StealthLevel <= ACTIVE; ShadowType/InterceptType nos enums.
// ----------------------------------------------------------------------------
static NTSTATUS SvmShadowValidateProfile(const HV_SHADOW_PROFILE* src)
{
    if (src->Magic != HV_SHADOW_PROFILE_MAGIC ||
        src->Version != HV_SHADOW_PROFILE_VERSION)
        return STATUS_INVALID_PARAMETER;
    if (src->SpoofCount > HV_SHADOW_MAX_SPOOF ||
        src->HideCount > HV_SHADOW_MAX_HIDE ||
        src->InterceptCount > HV_SHADOW_MAX_INTERCEPTS ||
        src->CpuidRuleCount > HV_SHADOW_MAX_CPUID_RULES)
        return STATUS_INVALID_PARAMETER;

    for (UINT32 i = 0; i < src->SpoofCount; i++) {
        const HV_SPOOF_ENTRY* e = &src->Spoof[i];
        if (!e->Enabled) continue;
        if (e->Category > HV_SPOOF_CAT_CPU_MSR)
            return STATUS_INVALID_PARAMETER;
        if (e->DataLength > HV_SPOOF_MASKED_DATA_MAX)
            return STATUS_INVALID_PARAMETER;
        if (e->Category == HV_SPOOF_CAT_CPU_MSR) {
            if (e->Gpa || e->Size)
                return STATUS_INVALID_PARAMETER;
            if (!e->Msr || e->Msr > 0xFFFFFFFFULL)
                return STATUS_INVALID_PARAMETER;
        } else {
            if ((e->Gpa & (PAGE_SIZE - 1)) || !e->Size ||
                e->Size > SVM_SHADOW_REGION_MAX_BYTES)
                return STATUS_INVALID_PARAMETER;
        }
    }
    for (UINT32 i = 0; i < src->HideCount; i++) {
        const HV_HIDE_REGION* r = &src->Hide[i];
        if (!r->Enabled) continue;
        if ((r->Gpa & (PAGE_SIZE - 1)) || !r->Size ||
            r->Size > SVM_SHADOW_REGION_MAX_BYTES || r->Tag > HV_HIDE_TAG_GENERIC)
            return STATUS_INVALID_PARAMETER;
    }
    for (UINT32 i = 0; i < src->InterceptCount; i++) {
        const HV_INTERCEPT_ENTRY* e = &src->Intercepts[i];
        if (!e->Enabled) continue;
        if (e->ShadowType > HV_SHADOW_TYPE_CODE ||
            e->InterceptType > HV_INTERCEPT_CPUID ||
            e->StealthLevel > HV_STEALTH_ACTIVE)
            return STATUS_INVALID_PARAMETER;
        if ((e->InterceptType == HV_INTERCEPT_NPF ||
             e->InterceptType == HV_INTERCEPT_DB) &&
            (e->TargetAddress & (PAGE_SIZE - 1)))
            return STATUS_INVALID_PARAMETER;
    }
    // CPUID rules: Set & Clear sobrepostos no mesmo registrador = manifesto
    // incoerente (bit seria ao mesmo tempo zerado e setado) => rejeita.
    for (UINT32 i = 0; i < src->CpuidRuleCount; i++) {
        const HV_CPUID_RULE* r = &src->CpuidRules[i];
        if (!r->Enabled) continue;
        if ((r->EaxSet & r->EaxClear) || (r->EbxSet & r->EbxClear) ||
            (r->EcxSet & r->EcxClear) || (r->EdxSet & r->EdxClear))
            return STATUS_INVALID_PARAMETER;
    }
    return STATUS_SUCCESS;
}

// ----------------------------------------------------------------------------
// PASSIVE (IOCTL_HV_SHADOW_LOAD_PROFILE): valida, aplica, publica.
// Falha em qualquer ponto => rollback completo (nada fica shadowado).
// Aplicação: Hide regions e Intercepts ACTIVE+NPF/DB viram shadow pages;

// ----------------------------------------------------------------------------
NTSTATUS HvShadowApplyProfile(const HV_SHADOW_PROFILE* src)
{
    if (!src)
        return STATUS_INVALID_PARAMETER;
    if (g_Hv.State != HvStateOn || g_Hv.Vendor != HV_VENDOR_AMD)
        return STATUS_INVALID_DEVICE_STATE;
    NTSTATUS st = SvmShadowValidateProfile(src);
    if (!NT_SUCCESS(st))
        return st;
    if (g_ProfileActive)
        HvShadowResetProfile();          // replace semântico: começa limpo

    HV_SHADOW_PROFILE* copy = ExAllocatePool2(POOL_FLAG_NON_PAGED,
                                              sizeof(*copy), HV_TAG_PROFILE);
    if (!copy)
        return STATUS_INSUFFICIENT_RESOURCES;
    RtlCopyMemory(copy, src, sizeof(*copy));

    ULONG hidden = 0;
    UINT64 hiddenGpas[SVM_SHADOW_MAX_PAGES];

    // Hide regions: integrity protection => DATA (fetch = erro). Código a
    // esconder NÃO vai aqui: vai na intercept list com ShadowType=CODE.
    for (UINT32 i = 0; i < copy->HideCount && NT_SUCCESS(st); i++) {
        const HV_HIDE_REGION* r = &copy->Hide[i];
        if (!r->Enabled) continue;
        for (UINT64 off = 0; off < r->Size; off += PAGE_SIZE) {
            BOOLEAN wasHidden = (SvmShadowFind(r->Gpa + off) != NULL);
            if (!SvmShadowHideEx(r->Gpa + off, FALSE, FALSE)) {
                st = STATUS_INSUFFICIENT_RESOURCES;
                break;
            }
            if (!wasHidden && hidden < SVM_SHADOW_MAX_PAGES)
                hiddenGpas[hidden++] = r->Gpa + off;
        }
    }

    // Intercept list: ACTIVE+NPF/DB => shadow page; AllowExec pelo ShadowType.
    for (UINT32 i = 0; i < copy->InterceptCount && NT_SUCCESS(st); i++) {
        const HV_INTERCEPT_ENTRY* e = &copy->Intercepts[i];
        if (!e->Enabled || e->StealthLevel != HV_STEALTH_ACTIVE)
            continue;
        if (e->InterceptType != HV_INTERCEPT_NPF &&
            e->InterceptType != HV_INTERCEPT_DB)
            continue;                    // MSR/CPUID: registrado, enforcement B3
        UINT32 allowExec = (e->ShadowType != HV_SHADOW_TYPE_DATA);
        BOOLEAN wasHidden = (SvmShadowFind(e->TargetAddress) != NULL);
        if (!SvmShadowHideEx(e->TargetAddress, allowExec, FALSE)) {
            st = STATUS_INSUFFICIENT_RESOURCES;
            break;
        }
        if (!wasHidden && hidden < SVM_SHADOW_MAX_PAGES)
            hiddenGpas[hidden++] = e->TargetAddress;
    }


    for (UINT32 i = 0; i < copy->SpoofCount && NT_SUCCESS(st); i++) {
        const HV_SPOOF_ENTRY* e = &copy->Spoof[i];
        if (!e->Enabled || e->Category == HV_SPOOF_CAT_CPU_MSR)
            continue;
        for (UINT64 off = 0; off < e->Size; off += PAGE_SIZE) {
            BOOLEAN wasHidden = (SvmShadowFind(e->Gpa + off) != NULL);
            // SMBIOS: página compartilhada => decoy SEMEADO com a cópia da
            // original (dentro do HideEx, ANTES do swap do PTE). Idempotente:
            // só o primeiro hide da página semeia; entradas seguintes na
            // mesma página caem no caminho 'existing' e só escrevem decoy.
            if (!SvmShadowHideEx(e->Gpa + off, FALSE,
                                 e->Category == HV_SPOOF_CAT_SMBIOS)) {
                st = STATUS_INSUFFICIENT_RESOURCES;
                break;
            }
            if (!wasHidden && hidden < SVM_SHADOW_MAX_PAGES)
                hiddenGpas[hidden++] = e->Gpa + off;
        }
        if (NT_SUCCESS(st) && e->DataLength &&
            !SvmShadowWriteDecoy(e->Gpa, e->DataOffset,
                                 e->MaskedData, e->DataLength)) {
            st = STATUS_INVALID_PARAMETER;
        }
    }


    // (só bit de READ). Como o apply sempre parte de estado limpo, o rollback
    // de falha zera TODOS os slots/bitmaps (abaixo).
    for (UINT32 i = 0; i < copy->SpoofCount && NT_SUCCESS(st); i++) {
        const HV_SPOOF_ENTRY* e = &copy->Spoof[i];
        if (!e->Enabled || e->Category != HV_SPOOF_CAT_CPU_MSR)
            continue;
        UINT32 msr = (UINT32)e->Msr;
        if (SvmMsrpmByteOffset(msr) < 0) {
            st = STATUS_INVALID_PARAMETER;
            break;
        }
        ULONG slot = SVM_SPOOF_MAX_MSR;
        for (ULONG s2 = 0; s2 < SVM_SPOOF_MAX_MSR; s2++)
            if (!g_SpoofMsrs[s2].Msr) { slot = s2; break; }
        if (slot == SVM_SPOOF_MAX_MSR) {
            st = STATUS_INSUFFICIENT_RESOURCES;
            break;
        }
        g_SpoofMsrs[slot].Value = *(const UINT64*)e->MaskedData;
        InterlockedExchange64((volatile LONG64*)&g_SpoofMsrs[slot].Msr, msr);
        SvmShadowMsrpmSetRead(msr, TRUE);
    }

    // CPUID rules (B3): republica do zero. Desarma TODOS os flags antes
    // (tombstone), copia cada regra e publica o flag por último.
    if (NT_SUCCESS(st)) {
        for (ULONG i = 0; i < HV_SHADOW_MAX_CPUID_RULES; i++) {
            InterlockedExchange((LONG*)&g_CpuidRuleOn[i], 0);
            RtlZeroMemory((VOID*)&g_CpuidRules[i], sizeof(HV_CPUID_RULE));
        }
        for (UINT32 i = 0; i < copy->CpuidRuleCount; i++) {
            if (!copy->CpuidRules[i].Enabled)
                continue;
            RtlCopyMemory((VOID*)&g_CpuidRules[i], &copy->CpuidRules[i],
                          sizeof(HV_CPUID_RULE));
            InterlockedExchange((LONG*)&g_CpuidRuleOn[i], 1);
        }
    }

    if (!NT_SUCCESS(st)) {
        for (ULONG i = 0; i < HV_SHADOW_MAX_CPUID_RULES; i++)
            InterlockedExchange((LONG*)&g_CpuidRuleOn[i], 0);
        for (ULONG i = 0; i < SVM_SPOOF_MAX_MSR; i++) {
            if (g_SpoofMsrs[i].Msr) {
                SvmShadowMsrpmSetRead((UINT32)g_SpoofMsrs[i].Msr, FALSE);
                InterlockedExchange64((volatile LONG64*)&g_SpoofMsrs[i].Msr, 0);
            }
        }
        for (ULONG i = 0; i < hidden; i++)
            (VOID)SvmShadowUnhide(hiddenGpas[i]);
        ExFreePoolWithTag(copy, HV_TAG_PROFILE);
        return st;
    }

    g_Profile = copy;
    InterlockedExchange(&g_ProfileActive, 1);   // publica POR ÚLTIMO
    // P3-T: CPUID intercept segue a existencia de regras CPUID no manifesto.
    SvmShadowSetCpuidIntercept(copy->CpuidRuleCount > 0);
    // Round-trip: efectiva o MSRPM neste vCPU sem esperar o próximo VMRUN
    // natural. P3-T: via hypercall (CPUID intercept pode estar OFF).
    SvmAsmHypercallFlush();
    KdPrint(("HvCore/SHDW: profile aplicado spoof=%lu hide=%lu intercept=%lu\n",
             copy->SpoofCount, copy->HideCount, copy->InterceptCount));
    return STATUS_SUCCESS;
}

// ----------------------------------------------------------------------------
// PASSIVE (IOCTL_HV_SHADOW_UNLOAD_PROFILE): desfaz tudo e limpa o manifesto.
// ----------------------------------------------------------------------------
VOID HvShadowResetProfile(VOID)
{
    InterlockedExchange(&g_ProfileActive, 0);   // root para de shadowar JÁ
    SvmShadowSetCpuidIntercept(FALSE);          // P3-T: volta p/ nativo
    for (ULONG i = 0; i < HV_SHADOW_MAX_CPUID_RULES; i++)
        InterlockedExchange((LONG*)&g_CpuidRuleOn[i], 0);   // flags primeiro
    for (ULONG i = 0; i < SVM_SPOOF_MAX_MSR; i++) {
        if (g_SpoofMsrs[i].Msr) {
            SvmShadowMsrpmSetRead((UINT32)g_SpoofMsrs[i].Msr, FALSE);
            InterlockedExchange64((volatile LONG64*)&g_SpoofMsrs[i].Msr, 0);
        }
    }
    for (ULONG i = 0; i < SVM_SHADOW_MAX_PAGES; i++)
        if (g_ShadowPages[i].Gpa)
            (VOID)SvmShadowUnhide(g_ShadowPages[i].Gpa);
    // Se nada foi escondido, nenhum Unhide fez o round-trip de TLB/efectivação
    // do bitmap neste vCPU — garante um aqui (P3-T: hypercall).
    SvmAsmHypercallFlush();
    if (g_Profile) {
        ExFreePoolWithTag(g_Profile, HV_TAG_PROFILE);
        g_Profile = NULL;
    }
}

// ----------------------------------------------------------------------------
// Alvo do self-test: código executável do PRÓPRIO driver em seção própria
// ".shdw" (page-aligned pelo linker) — NÃO divide página com os handlers
// root (senão o handler buscaria instrução em página escondida = #NPF
// recursivo no root). Lição dos 2× BSOD 0xFC com buffers de dados NX.
// ----------------------------------------------------------------------------
#pragma code_seg(push, ".shdw")
__declspec(noinline) static UINT32 SvmShadowTestTarget(VOID)
{
    return 0xC0DE;
}
#pragma code_seg(pop)

// ----------------------------------------------------------------------------
// PASSIVE (IOCTL_HV_SHADOW_TEST): self-test DIRIGIDO PELO MANIFESTO — prova
// que o motor decide pelo profile (não por chamada direta ao hide):
//   1) monta um HV_SHADOW_PROFILE com 1 intercept ACTIVE/NPF/EXEC no GPA do
//      alvo .shdw e aplica via HvShadowApplyProfile;
//   2) leitura vê o decoy (zeros);  3) execução roda o ORIGINAL (0xC0DE);
//   4) invariante ShadowSwaps == ShadowRestores >= 2;
//   5) ResetProfile limpa tudo.
// Requer hypervisor ON. Pin em DISPATCH p/ não migrar de vCPU no meio.
// ----------------------------------------------------------------------------
NTSTATUS HvShadowSelfTest(PHV_SHADOW_TEST_RESULT out)
{
    if (!out)
        return STATUS_INVALID_PARAMETER;
    RtlZeroMemory(out, sizeof(*out));
    if (g_Hv.State != HvStateOn || g_Hv.Vendor != HV_VENDOR_AMD)
        return STATUS_INVALID_DEVICE_STATE;

    NTSTATUS st = STATUS_SUCCESS;
    KIRQL oldIrql;
    KeRaiseIrql(DISPATCH_LEVEL, &oldIrql);

    typedef UINT32 (*PFN_SHADOW_TEST)(VOID);
    PUCHAR fnVa = (PUCHAR)(UINT_PTR)&SvmShadowTestTarget;
    UINT64 gpa  = (UINT64)MmGetPhysicalAddress(fnVa).QuadPart & ~0xFFFULL;

    HV_SHADOW_PROFILE prof;
    RtlZeroMemory(&prof, sizeof(prof));
    prof.Magic = HV_SHADOW_PROFILE_MAGIC;
    prof.Version = HV_SHADOW_PROFILE_VERSION;
    prof.InterceptCount = 1;
    prof.Intercepts[0].TargetAddress = gpa;
    prof.Intercepts[0].ShadowType    = HV_SHADOW_TYPE_EXEC;
    prof.Intercepts[0].InterceptType = HV_INTERCEPT_NPF;
    prof.Intercepts[0].StealthLevel  = HV_STEALTH_ACTIVE;
    prof.Intercepts[0].Enabled       = 1;

    st = HvShadowApplyProfile(&prof);
    if (!NT_SUCCESS(st))
        goto done;

    out->ReadMatchedDecoy = 1;
    for (int i = 0; i < 8; i++)
        if (fnVa[i] != 0)
            out->ReadMatchedDecoy = 0;

    {
        PFN_SHADOW_TEST fn = (PFN_SHADOW_TEST)(UINT_PTR)fnVa;
        out->ExecMagic = fn();
    }

    {
        ULONG cpu = HvCurrentCpuIndex();
        if (cpu < g_Hv.CpuCount && g_Hv.Vcpus[cpu]) {
            PSVM_VCPU p = SVM_PRIV(g_Hv.Vcpus[cpu]);
            out->ShadowSwaps    = p->ShadowSwaps;
            out->ShadowRestores = p->ShadowRestores;
        }
    }

    HvShadowResetProfile();

    // Fase 0 (diag): MSRPM 0xFF DIRETO no vCPU corrente — TODO RDMSR guest
    // deve sair p/ root. r21==0 aqui = CPU ignorando MSRPM por completo
    // (base/controle); r21>=1 = mecanismo vivo, bug no caminho do manifesto.
    {
        ULONG cpu = HvCurrentCpuIndex();
        if (cpu < g_Hv.CpuCount && g_Hv.Vcpus[cpu]) {
            PVCPU v0 = g_Hv.Vcpus[cpu];
            PSVM_VCPU pv = SVM_PRIV(v0);
            UINT64 before = v0->ExitCounts[21];
            RtlFillMemory(pv->Msrpm, 0x4000, 0xFF);
            SvmAsmHypercallFlush();
            (VOID)__readmsr(0x10);
            out->MsrExitSeen = (UINT32)(v0->ExitCounts[21] - before);
            RtlZeroMemory(pv->Msrpm, 0x4000);
            SvmShadowArmSelfProtectMsrpm(pv->Msrpm);  // P3: o zero do diag apaga o self-protect — re-arma
            SvmAsmHypercallFlush();
        }
    }


    // Fase 3 (B3): regra CPUID no MESMO profile — leaf 1, ECX.0 (SSE3).
    // No AMD nativo ECX.0=1, então: mascarado=0 prova o hook; restaurado=1
    // prova que o valor voltou ao nativo (teste não-vacuo).
    RtlZeroMemory(&prof, sizeof(prof));
    prof.Magic = HV_SHADOW_PROFILE_MAGIC;
    prof.Version = HV_SHADOW_PROFILE_VERSION;
    prof.SpoofCount = 1;
    prof.Spoof[0].Category = HV_SPOOF_CAT_CPU_MSR;
    prof.Spoof[0].Enabled  = 1;
    prof.Spoof[0].Msr      = 0x10;
    *(UINT64*)prof.Spoof[0].MaskedData = 0x1111111111111111ULL;
    prof.CpuidRuleCount = 1;
    prof.CpuidRules[0].Leaf    = 1;
    prof.CpuidRules[0].Subleaf = HV_CPUID_ANY_SUBLEAF;
    prof.CpuidRules[0].EcxClear = 1;        // SSE3
    prof.CpuidRules[0].Enabled = 1;

    st = HvShadowApplyProfile(&prof);
    if (NT_SUCCESS(st)) {
        // Diagnóstico: o bit de read do MSR está DE FATO armado no MSRPM
        // deste vCPU? (distingue bug de programação de bug de base/controle)
        ULONG cpu = HvCurrentCpuIndex();
        if (cpu < g_Hv.CpuCount && g_Hv.Vcpus[cpu]) {
            PSVM_VCPU pv = SVM_PRIV(g_Hv.Vcpus[cpu]);
            LONG bo = SvmMsrpmByteOffset(0x10);
            out->MsrBitmapArmed = (bo >= 0) &&
                ((((PUCHAR)pv->Msrpm)[bo] & 1) != 0);
            out->MsrpmPaOk = (pv->Vmcb->Control.MsrpmBasePa == pv->MsrpmPa);
        }
        out->MsrMaskedMatch = (__readmsr(0x10) == 0x1111111111111111ULL);
        if (cpu < g_Hv.CpuCount && g_Hv.Vcpus[cpu])
            out->MsrExitSeen += (UINT32)g_Hv.Vcpus[cpu]->ExitCounts[21];

        // Fase 3: este __cpuidex sai p/ root (intercept armado pela regra
        // CPUID do profile — P3-T: nao e' mais sempre-on) e DEVE voltar com
        // ECX.0=0 pela regra. Deltas de ExitCounts[22/23]
        // provam que o lookup e o hit aconteceram no dispatcher.
        {
            UINT64 cp22 = 0, cp23 = 0;
            int cpM[4] = {0};
            if (cpu < g_Hv.CpuCount && g_Hv.Vcpus[cpu]) {
                cp22 = g_Hv.Vcpus[cpu]->ExitCounts[22];
                cp23 = g_Hv.Vcpus[cpu]->ExitCounts[23];
            }
            __cpuidex(cpM, 1, 0);
            out->CpuidMaskedMatch = (((UINT32)cpM[2] & 1u) == 0);
            if (cpu < g_Hv.CpuCount && g_Hv.Vcpus[cpu]) {
                out->CpuidExitSeen =
                    (g_Hv.Vcpus[cpu]->ExitCounts[22] > cp22);
                out->CpuidRuleApplied =
                    (g_Hv.Vcpus[cpu]->ExitCounts[23] > cp23);
            }
        }

        HvShadowResetProfile();
        UINT64 real = __readmsr(0x10);
        out->MsrRestoredMatch = (real != 0x1111111111111111ULL);
        // Fase 3b: baseline restaurado — leaf1 ECX.0 volta ao nativo (1).
        {
            int cpR[4] = {0};
            __cpuidex(cpR, 1, 0);
            out->CpuidRestoredMatch = (((UINT32)cpR[2] & 1u) == 1u);
        }
    }

done:
    KeLowerIrql(oldIrql);
    return st;
}
