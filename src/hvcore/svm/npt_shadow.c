// ============================================================================
// NPT Shadowing Implementation for AMD SVM/NPT (HvCore2)
// Mirrors EPT Shadow architecture using NPT structures and INVLPG instead of INVEPT
// INVARIANTS:
// - INVLPG after EVERY NPT update
// - ShadowSwaps == ShadowRestores at steady state
// - RestoreQueue empty at steady state
// - No dynamic allocation in root mode
// - Per-vCPU isolated shadow page pools
// ============================================================================
#include <ntddk.h>
#include <intrin.h>
#include "hvcore.h"
#include "npt_shadow.h"
#include "npt.h"
#include "hv_svm.h"
#include "timing_comp.h"

// ============================================================================
// GLOBAL STATE (per-driver, shared)
// ============================================================================
static NPT_SHADOW_PAGE    g_NptShadowPages[NPT_SHADOW_MAX_PAGES];
static NPT_SHADOW_REGION  g_NptShadowRegions[NPT_SHADOW_MAX_REGIONS];
volatile LONG             g_NptShadowInitialized = 0;
static volatile INT64     g_NptTscOffsetGlobal = 0;
static volatile LONG      g_NptTscCompensationActive = 1;
static NPT_SHADOW_STATS   g_NptShadowStats = { 0 };

#define TSC_OFFSET_MAX_STEP  0x1000ULL

// Forward declarations
static const NPT_SHADOW_PAGE* NptShadowFindPage(UINT64 gpa);
static const NPT_SHADOW_REGION* NptShadowFindRegion(UINT64 gpa);
static BOOLEAN NptShadowSwapToShadow(PVCPU vcpu, UINT64 gpa, const NPT_SHADOW_PAGE* sp);
static BOOLEAN NptShadowRestoreOriginal(PVCPU vcpu, UINT64 gpa, const NPT_SHADOW_PAGE* sp);
static VOID NptShadowInjectSpoofedData(PVCPU vcpu, PGUEST_REGS regs, UINT64 gpa, UINT64 exitInfo1, const NPT_SHADOW_PAGE* sp);
static BOOLEAN NptShadowEnqueueRestore(PVCPU vcpu, UINT64 gpa);
static BOOLEAN NptShadowDequeueRestore(PVCPU vcpu, UINT64* gpa);
static BOOLEAN NptShadowDecodeInstruction(UINT8* ip, INT* width, INT* isWrite, INT* regIdx, BOOLEAN* zx);

// ============================================================================
// NPT Permission Constants
// ============================================================================
#define NPT_PRESENT     (1ULL << 0)
#define NPT_RW          (1ULL << 1)
#define NPT_US          (1ULL << 2)
#define NPT_PWT         (1ULL << 3)
#define NPT_PCD         (1ULL << 4)
#define NPT_PS          (1ULL << 7)   // Large page (2MB)
#define NPT_NX          (1ULL << 63)  // No-execute
#define NPT_ADDR_MASK   (~0xFFFULL)

#define NPT_MT_WB       0ULL
#define NPT_MT_UC       (NPT_PWT | NPT_PCD)

#define NPT_READ        (NPT_PRESENT)
#define NPT_WRITE       (NPT_RW)
#define NPT_EXECUTE     0ULL  // NX=0 means executable

// AMD SVM #NPF EXITINFO1 bits
#define SVM_NPF_P       (1ULL << 0)   // protection violation / not present
#define SVM_NPF_W       (1ULL << 1)   // write access
#define SVM_NPF_US      (1ULL << 2)   // user/supervisor (reserved in NPT)
#define SVM_NPF_RSV     (1ULL << 3)   // reserved bit violation
#define SVM_NPF_ID      (1ULL << 4)   // instruction fetch

#define NPT_PERMS_RO    (NPT_READ | NPT_US | NPT_MT_WB | NPT_NX)  // Read-only, NX=1
#define NPT_PERMS_RW    (NPT_READ | NPT_WRITE | NPT_US | NPT_MT_WB | NPT_NX) // RW, NX=1
#define NPT_PERMS_EXEC  (NPT_READ | NPT_US | NPT_MT_WB)  // Executable (NX=0)

// ============================================================================
// INIT / CLEANUP (PASSIVE)
// ============================================================================
NTSTATUS NptShadowInitialize(VOID)
{
    if (InterlockedCompareExchange(&g_NptShadowInitialized, 1, 0) != 0)
        return STATUS_ALREADY_INITIALIZED;

    RtlZeroMemory(g_NptShadowPages, sizeof(g_NptShadowPages));
    RtlZeroMemory(g_NptShadowRegions, sizeof(g_NptShadowRegions));
    RtlZeroMemory(&g_NptShadowStats, sizeof(g_NptShadowStats));
    g_NptTscOffsetGlobal = 0;
    g_NptTscCompensationActive = 1;
    g_NptShadowStats.Magic = 'TPSN';
    g_NptShadowStats.Version = 1;

    KdPrint(("HvCore/NPT-SHADOW: Initialized (max_pages=%d max_regions=%d)\n",
             NPT_SHADOW_MAX_PAGES, NPT_SHADOW_MAX_REGIONS));
    return STATUS_SUCCESS;
}

VOID NptShadowCleanup(VOID)
{
    if (!g_NptShadowInitialized)
        return;

    NptShadowUnregisterAll();

    for (ULONG i = 0; i < NPT_SHADOW_MAX_PAGES; i++) {
        if (g_NptShadowPages[i].ShadowVa) {
            ExFreePoolWithTag(g_NptShadowPages[i].ShadowVa, NPT_SHADOW_TAG);
            g_NptShadowPages[i].ShadowVa = NULL;
        }
    }

    RtlZeroMemory(g_NptShadowPages, sizeof(g_NptShadowPages));
    RtlZeroMemory(g_NptShadowRegions, sizeof(g_NptShadowRegions));
    g_NptShadowInitialized = 0;
    KdPrint(("HvCore/NPT-SHADOW: Cleanup complete\n"));
}

// ============================================================================
// SHADOW PAGE ALLOCATOR (PASSIVE ONLY)
// ============================================================================
PVOID NptShadowAllocPage(VOID)
{
    PVOID va = ExAllocatePool2(POOL_FLAG_NON_PAGED, PAGE_SIZE, NPT_SHADOW_TAG);
    if (!va) {
        InterlockedIncrement64((LONG64*)&g_NptShadowStats.AllocFailures);
        return NULL;
    }
    RtlZeroMemory(va, PAGE_SIZE);
    return va;
}

VOID NptShadowFreePage(PVOID va)
{
    if (va) {
        ExFreePoolWithTag(va, NPT_SHADOW_TAG);
    }
}

// ============================================================================
// REGISTRY MANAGEMENT
// ============================================================================
static const NPT_SHADOW_PAGE* NptShadowFindPage(UINT64 gpa)
{
    gpa &= ~0xFFFULL;
    for (ULONG i = 0; i < NPT_SHADOW_MAX_PAGES; i++) {
        if (g_NptShadowPages[i].Gpa == gpa)
            return &g_NptShadowPages[i];
    }
    return NULL;
}

static const NPT_SHADOW_REGION* NptShadowFindRegion(UINT64 gpa)
{
    for (ULONG i = 0; i < NPT_SHADOW_MAX_REGIONS; i++) {
        if (g_NptShadowRegions[i].Active &&
            gpa >= g_NptShadowRegions[i].GpaBase &&
            gpa < g_NptShadowRegions[i].GpaBase + (UINT64)g_NptShadowRegions[i].Pages * PAGE_SIZE)
            return &g_NptShadowRegions[i];
    }
    return NULL;
}

static NPT_SHADOW_REGION* NptShadowGetFreeRegion(VOID)
{
    for (ULONG i = 0; i < NPT_SHADOW_MAX_REGIONS; i++) {
        if (g_NptShadowRegions[i].Active == 0)
            return &g_NptShadowRegions[i];
    }
    return NULL;
}

static NPT_SHADOW_PAGE* NptShadowGetFreePage(VOID)
{
    for (ULONG i = 0; i < NPT_SHADOW_MAX_PAGES; i++) {
        if (g_NptShadowPages[i].Gpa == 0)
            return &g_NptShadowPages[i];
    }
    return NULL;
}

// ============================================================================
// REGION REGISTER / UNREGISTER (PASSIVE)
// ============================================================================
NTSTATUS NptShadowRegisterRegion(
    UINT64 gpaBase,
    UINT32 pages,
    NPT_SHADOW_TYPE type,
    const UINT8* maskedData,
    UINT64 dataOffset,
    UINT32 dataLength,
    UINT64 maxHits,
    UINT32 allowRead,
    UINT32 allowWrite,
    UINT32 allowExec
)
{
#if defined(HV_GAME_NOSHADOW)
    // GAME MODE (Adendo 8, T2): nenhuma shadow registrada — NPT 1:1 puro.
    // Retorna SUCCESS para nao quebrar callers (smbios.c, pci_spoof.c).
    (void)gpaBase; (void)pages; (void)type; (void)maskedData;
    (void)dataOffset; (void)dataLength; (void)maxHits;
    (void)allowRead; (void)allowWrite; (void)allowExec;
    return STATUS_SUCCESS;
#else
    if (!gpaBase || (gpaBase & (PAGE_SIZE - 1)))
        return STATUS_INVALID_PARAMETER;
    if (!pages || pages > NPT_SHADOW_REGION_MAX_BYTES / PAGE_SIZE)
        return STATUS_INVALID_PARAMETER;
    if (!maskedData && dataLength > 0)
        return STATUS_INVALID_PARAMETER;
    if (dataLength > (UINT64)pages * PAGE_SIZE)
        return STATUS_INVALID_PARAMETER;

    // Check overlap
    for (ULONG i = 0; i < NPT_SHADOW_MAX_REGIONS; i++) {
        if (g_NptShadowRegions[i].Active) {
            UINT64 existingBase = g_NptShadowRegions[i].GpaBase;
            UINT64 existingEnd  = existingBase + (UINT64)g_NptShadowRegions[i].Pages * PAGE_SIZE;
            UINT64 newEnd = gpaBase + (UINT64)pages * PAGE_SIZE;
            if (!(newEnd <= existingBase || gpaBase >= existingEnd))
                return STATUS_OBJECTID_EXISTS;
        }
    }

    NPT_SHADOW_REGION* region = NptShadowGetFreeRegion();
    if (!region)
        return STATUS_INSUFFICIENT_RESOURCES;

    // For each page in region, create shadow page
    for (UINT32 pg = 0; pg < pages; pg++) {
        UINT64 pageGpa = gpaBase + (UINT64)pg * PAGE_SIZE;

        NPT_SHADOW_PAGE* sp = NptShadowGetFreePage();
        if (!sp) {
            // Rollback pages already partially allocated for this region.
            for (UINT32 p = 0; p < pg; p++) {
                UINT64 rollbackGpa = gpaBase + (UINT64)p * PAGE_SIZE;
                NPT_SHADOW_PAGE* rsp = (NPT_SHADOW_PAGE*)NptShadowFindPage(rollbackGpa);
                if (rsp) {
                    if (rsp->ShadowVa) {
                        NptShadowFreePage(rsp->ShadowVa);
                        rsp->ShadowVa = NULL;
                    }
                    rsp->Gpa = 0;
                    rsp->ShadowPte = 0;
                    InterlockedDecrement64((LONG64*)&g_NptShadowStats.PageCount);
                }
            }
            return STATUS_INSUFFICIENT_RESOURCES;
        }

        PVOID shadowVa = NptShadowAllocPage();
        if (!shadowVa) {
            sp->Gpa = 0;
            // Rollback pages already allocated for this region.
            for (UINT32 p = 0; p < pg; p++) {
                UINT64 rollbackGpa = gpaBase + (UINT64)p * PAGE_SIZE;
                NPT_SHADOW_PAGE* rsp = (NPT_SHADOW_PAGE*)NptShadowFindPage(rollbackGpa);
                if (rsp) {
                    if (rsp->ShadowVa) {
                        NptShadowFreePage(rsp->ShadowVa);
                        rsp->ShadowVa = NULL;
                    }
                    rsp->Gpa = 0;
                    rsp->ShadowPte = 0;
                    InterlockedDecrement64((LONG64*)&g_NptShadowStats.PageCount);
                }
            }
            return STATUS_INSUFFICIENT_RESOURCES;
        }

        // Copy maskedData into shadow page.  Supports both small decoy payloads
        // (<= 64 bytes) and full-page shadow copies (e.g. SMBIOS tables).
        if (dataLength > 0) {
            UINT64 pageOffset = (UINT64)pg * PAGE_SIZE;
            UINT64 srcStart = pageOffset;
            UINT64 copyOffset = 0;

            if (dataOffset > pageOffset) {
                srcStart = 0;
                copyOffset = dataOffset - pageOffset;
            }

            UINT64 pageEnd = pageOffset + PAGE_SIZE;
            UINT64 dataEnd = dataOffset + dataLength;
            if (dataOffset >= pageEnd || dataEnd <= pageOffset) {
                // No data for this page
            } else {
                if (dataOffset > pageOffset) {
                    pageOffset = dataOffset;
                }
                UINT64 clampedEnd = (dataEnd < pageEnd) ? dataEnd : pageEnd;
                UINT32 copyLen = (UINT32)(clampedEnd - pageOffset);
                if (copyLen > 0 && copyOffset + copyLen <= PAGE_SIZE) {
                    RtlCopyMemory((PUCHAR)shadowVa + copyOffset,
                                  maskedData + (pageOffset - srcStart),
                                  copyLen);
                }
            }

            if (dataLength >= PAGE_SIZE) {
                // Full-page shadow mode: swap the entire page, no decoy injection.
                sp->DataOffset = (UINT64)pg * PAGE_SIZE;
                sp->DataLength = PAGE_SIZE;
            } else {
                // Decoy mode: inject specific bytes into destination register.
                sp->DataOffset = dataOffset;
                sp->DataLength = dataLength;
            }
        }

        // Initialize shadow page (read-only, NX=1)
        sp->ShadowVa = shadowVa;
        sp->ShadowPte = (MmGetPhysicalAddress(shadowVa).QuadPart & ~0xFFFULL) |
                        NPT_PERMS_RO;
        sp->ShadowType = type;
        sp->AllowRead = allowRead;
        sp->AllowWrite = allowWrite;
        sp->AllowExec = allowExec;
        sp->OrigPte = 0;
        sp->Gpa = pageGpa; // Published immediately for lookup

        InterlockedIncrement64((LONG64*)&g_NptShadowStats.PageCount);
    }

    // Publish region
    region->GpaBase = gpaBase;
    region->Pages = pages;
    region->Type = type;
    region->MaxHits = maxHits;
    region->Hits = 0;
    InterlockedExchange(&region->Active, 1);

    InterlockedIncrement64((LONG64*)&g_NptShadowStats.RegionCount);

    KdPrint(("HvCore/NPT-SHADOW: Region registered gpa=%llx pages=%u type=%u read=%u write=%u exec=%u maxHits=%llu\n",
             gpaBase, pages, type, allowRead, allowWrite, allowExec, maxHits));
    return STATUS_SUCCESS;
#endif // HV_GAME_NOSHADOW
}

NTSTATUS NptShadowUnregisterRegion(UINT64 gpaBase)
{
    const NPT_SHADOW_REGION* region = NptShadowFindRegion(gpaBase);
    if (!region)
        return STATUS_NOT_FOUND;

    for (UINT32 pg = 0; pg < region->Pages; pg++) {
        UINT64 pageGpa = gpaBase + (UINT64)pg * PAGE_SIZE;
        NPT_SHADOW_PAGE* sp = (NPT_SHADOW_PAGE*)NptShadowFindPage(pageGpa);
        if (sp) {
            for (ULONG i = 0; i < g_Hv.CpuCount; i++) {
                PVCPU vcpu = g_Hv.Vcpus[i];
                if (!vcpu || !vcpu->Launched)
                    continue;
                PSVM_VCPU p = SVM_PRIV(vcpu);
                UINT64* pte = NptGetPte(p->Npt, pageGpa);
                if (pte && sp->OrigPte) {
                    *pte = sp->OrigPte;
                    // INVLPG for this GPA on this vCPU
                    __invlpg((void*)pageGpa);
                }
            }
            if (sp->ShadowVa) {
                NptShadowFreePage(sp->ShadowVa);
                sp->ShadowVa = NULL;
            }
            sp->Gpa = 0;
            sp->ShadowPte = 0;
            sp->OrigPte = 0;
            InterlockedDecrement64((LONG64*)&g_NptShadowStats.PageCount);
        }
    }

    NPT_SHADOW_REGION* r = (NPT_SHADOW_REGION*)region;
    InterlockedExchange(&r->Active, 0);
    InterlockedDecrement64((LONG64*)&g_NptShadowStats.RegionCount);

    KdPrint(("HvCore/NPT-SHADOW: Region unregistered gpa=%llx\n", gpaBase));
    return STATUS_SUCCESS;
}

NTSTATUS NptShadowUnregisterAll(VOID)
{
    for (ULONG i = 0; i < NPT_SHADOW_MAX_REGIONS; i++) {
        if (g_NptShadowRegions[i].Active) {
            NptShadowUnregisterRegion(g_NptShadowRegions[i].GpaBase);
        }
    }
    return STATUS_SUCCESS;
}

// ============================================================================
// PER-VCPU STATE MANAGEMENT (PASSIVE)
// ============================================================================
NTSTATUS NptShadowVcpuInit(PVCPU vcpu)
{
    if (!vcpu)
        return STATUS_INVALID_PARAMETER;

    // Fase 6.5c (relaunch re-init): o state sobrevive ao eject (frames nunca
    // sao liberados — FIX-R0). Relancar ALOCAVA um state novo por cima do
    // antigo: vazamento por launch e a restore queue da leg morta era
    // descartada sem drenar. Reusar: drena a queue (restaura PTEs originais
    // na NPT reutilizada), zera contadores volateis e rearma as regioes.
    if (vcpu->NptShadowState) {
        PNPT_SHADOW_VCPU_STATE reuse =
            (PNPT_SHADOW_VCPU_STATE)vcpu->NptShadowState;
        UINT64 pendingGpa;
        if (reuse->Magic != 'VCSN')
            return STATUS_DATA_ERROR;
        while (NptShadowDequeueRestore(vcpu, &pendingGpa)) {
            const NPT_SHADOW_PAGE* sp = NptShadowFindPage(pendingGpa);
            if (sp)
                NptShadowRestoreOriginal(vcpu, pendingGpa, sp);
        }
        reuse->Npt = SVM_PRIV(vcpu)->Npt;
        reuse->ShadowActive = TRUE;
        reuse->LastViolationGpa = 0;
        reuse->LastViolationTime = 0;
        reuse->ViolationCount = 0;
        reuse->ShadowSwaps = 0;
        reuse->ShadowRestores = 0;
        NptShadowArmAllRegions(vcpu);
        return STATUS_SUCCESS;
    }

    PNPT_SHADOW_VCPU_STATE shadowState = ExAllocatePool2(POOL_FLAG_NON_PAGED,
                                                          sizeof(NPT_SHADOW_VCPU_STATE),
                                                          NPT_SHADOW_TAG);
    if (!shadowState)
        return STATUS_INSUFFICIENT_RESOURCES;

    RtlZeroMemory(shadowState, sizeof(NPT_SHADOW_VCPU_STATE));
    shadowState->Magic = 'VCSN';
    shadowState->Version = 1;
    shadowState->Npt = SVM_PRIV(vcpu)->Npt;
    shadowState->ShadowActive = TRUE;

    vcpu->NptShadowState = shadowState;

    // Arm regions registered before this vCPU entered root mode.
    NptShadowArmAllRegions(vcpu);

    return STATUS_SUCCESS;
}

VOID NptShadowVcpuCleanup(PVCPU vcpu)
{
    if (!vcpu || !vcpu->NptShadowState)
        return;

    PNPT_SHADOW_VCPU_STATE ss = (PNPT_SHADOW_VCPU_STATE)vcpu->NptShadowState;
    UINT64 gpa;
    while (NptShadowDequeueRestore(vcpu, &gpa)) {
        const NPT_SHADOW_PAGE* sp = NptShadowFindPage(gpa);
        if (sp)
            NptShadowRestoreOriginal(vcpu, gpa, sp);
    }

    ExFreePoolWithTag(vcpu->NptShadowState, NPT_SHADOW_TAG);
    vcpu->NptShadowState = NULL;
}

VOID NptShadowArmAllRegions(PVCPU vcpu)
{
    if (!vcpu || !g_NptShadowInitialized)
        return;

    PSVM_VCPU p = SVM_PRIV(vcpu);
    if (!p || !p->Npt)
        return;

    for (ULONG r = 0; r < NPT_SHADOW_MAX_REGIONS; r++) {
        const NPT_SHADOW_REGION* region = &g_NptShadowRegions[r];
        if (!region->Active)
            continue;

        for (UINT32 pg = 0; pg < region->Pages; pg++) {
            UINT64 pageGpa = region->GpaBase + (UINT64)pg * PAGE_SIZE;
            NPT_SHADOW_PAGE* sp = (NPT_SHADOW_PAGE*)NptShadowFindPage(pageGpa);
            if (!sp)
                continue;

            UINT64* pte = NptGetPte(p->Npt, pageGpa);
            if (!pte)
                continue;

            // Capture original PTE on first arming; clear present bit to force
            // an #NPF on the next guest read.
            if (!sp->OrigPte)
                sp->OrigPte = *pte;

            UINT64 disabled = *pte & ~NPT_PRESENT;
            *pte = disabled;
            __invlpg((void*)pageGpa);

            InterlockedIncrement64((LONG64*)&g_NptShadowStats.TlbFlushes);
        }
    }

    KdPrint(("HvCore/NPT-SHADOW: armed regions on CPU%u\n", vcpu->CpuIndex));
}

// ============================================================================
// NPT VIOLATION HANDLER (ROOT MODE - #NPF)
// ============================================================================
BOOLEAN NptShadowHandleViolation(
    PVCPU vcpu,
    PGUEST_REGS regs,
    UINT64 gpa,
    UINT64 exitInfo1
)
{
    if (!g_NptShadowInitialized)
        return FALSE;

    // EXITINFO1 bits (AMD SVM #NPF):
    // bit 0: Protection violation (not present)
    // bit 1: Write access
    // bit 2: Reserved
    // bit 3: Reserved
    // bit 4: Instruction fetch
    // bit 5-7: Reserved
    BOOLEAN isWrite   = (exitInfo1 & SVM_NPF_W) != 0;
    BOOLEAN isExec    = (exitInfo1 & SVM_NPF_ID) != 0;
    BOOLEAN isRead    = !isWrite && !isExec;

    UINT64 pageGpa = gpa & ~0xFFFULL;
    const NPT_SHADOW_PAGE* sp = NptShadowFindPage(pageGpa);
    if (!sp)
        return FALSE;

    const NPT_SHADOW_REGION* region = NptShadowFindRegion(gpa);
    if (region)
        InterlockedIncrement64((LONG64*)&region->Hits);

    InterlockedIncrement64((LONG64*)&g_NptShadowStats.TotalIntercepts);
    InterlockedIncrement64((LONG64*)&g_NptShadowStats.TotalViolations);

    PSVM_VCPU p = SVM_PRIV(vcpu);
    UINT64* pte = NptGetPte(p->Npt, pageGpa);

    if (!pte) {
        KdPrint(("HvCore/NPT-SHADOW: PTE not found gpa=%llx\n", pageGpa));
        return FALSE;
    }

    if (!sp->OrigPte) {
        ((NPT_SHADOW_PAGE*)sp)->OrigPte = *pte;
    }

    // --- READ INTERCEPT ---
    if (isRead && sp->AllowRead) {
        InterlockedIncrement64((LONG64*)&g_NptShadowStats.ReadIntercepts);
        InterlockedIncrement64((LONG64*)&g_NptShadowStats.ReadViolations);

        if (!NptShadowSwapToShadow(vcpu, pageGpa, sp))
            return FALSE;

        NptShadowInjectSpoofedData(vcpu, regs, gpa, exitInfo1, sp);

        // Advance RIP (NRIPS - Next RIP is in VMCB)
        p->Vmcb->State.Rip = p->Vmcb->Control.NextRip;

        return TRUE;
    }

    // --- WRITE INTERCEPT ---
    if (isWrite && sp->AllowWrite) {
        InterlockedIncrement64((LONG64*)&g_NptShadowStats.WriteIntercepts);
        InterlockedIncrement64((LONG64*)&g_NptShadowStats.WriteViolations);

        // Swap to RW shadow page
        *pte = sp->ShadowPte | NPT_RW; // Make RW (NX still set)
        __invlpg((void*)pageGpa);

        p->Vmcb->State.Rip = p->Vmcb->Control.NextRip;

        return TRUE;
    }

    // --- EXEC INTERCEPT ---
    if (isExec && sp->AllowExec) {
        InterlockedIncrement64((LONG64*)&g_NptShadowStats.ExecIntercepts);
        InterlockedIncrement64((LONG64*)&g_NptShadowStats.ExecViolations);

        // Exec intercept: swap to ORIGINAL page (executable, NX=0), set TF for single-step
        if (!NptShadowRestoreOriginal(vcpu, pageGpa, sp))
            return FALSE;

        if (!NptShadowEnqueueRestore(vcpu, pageGpa)) {
            // Queue full - but we already restored, so just return
            return TRUE;
        }

        // Set TF (RFLAGS.TF) for single-step
        p->Vmcb->State.Rflags |= 0x100ULL; // RFLAGS_TF

        return TRUE;
    }

    return FALSE;
}

// ============================================================================
// SHADOW SWAP / RESTORE (ROOT MODE)
// ============================================================================
static BOOLEAN NptShadowSwapToShadow(PVCPU vcpu, UINT64 gpa, const NPT_SHADOW_PAGE* sp)
{
    PSVM_VCPU p = SVM_PRIV(vcpu);
    UINT64* pte = NptGetPte(p->Npt, gpa);
    if (!pte)
        return FALSE;

    *pte = sp->ShadowPte;
    __invlpg((void*)gpa);

    PNPT_SHADOW_VCPU_STATE ss = (PNPT_SHADOW_VCPU_STATE)vcpu->NptShadowState;
    if (ss) {
        InterlockedIncrement64((LONG64*)&ss->ShadowSwaps);
    }
    InterlockedIncrement64((LONG64*)&g_NptShadowStats.ShadowSwaps);

    return TRUE;
}

static BOOLEAN NptShadowRestoreOriginal(PVCPU vcpu, UINT64 gpa, const NPT_SHADOW_PAGE* sp)
{
    PSVM_VCPU p = SVM_PRIV(vcpu);
    UINT64* pte = NptGetPte(p->Npt, gpa);
    if (!pte || !sp->OrigPte)
        return FALSE;

    *pte = sp->OrigPte;
    __invlpg((void*)gpa);

    PNPT_SHADOW_VCPU_STATE ss = (PNPT_SHADOW_VCPU_STATE)vcpu->NptShadowState;
    if (ss) {
        InterlockedIncrement64((LONG64*)&ss->ShadowRestores);
    }
    InterlockedIncrement64((LONG64*)&g_NptShadowStats.ShadowRestores);

    return TRUE;
}

// ============================================================================
// DECOY INJECTION (ROOT MODE)
// ============================================================================
static VOID NptShadowInjectSpoofedData(
    PVCPU vcpu,
    PGUEST_REGS regs,
    UINT64 gpa,
    UINT64 exitInfo1,
    const NPT_SHADOW_PAGE* sp
)
{
    PSVM_VCPU p = SVM_PRIV(vcpu);
    UINT64 rip = p->Vmcb->State.Rip;
    INT width = 0, isWrite = 0, regIdx = 0;
    BOOLEAN zx = FALSE;

    // Full-page shadow: the swapped shadow page already contains the spoofed
    // data; the guest will re-execute the access and read it directly.
    if (sp->DataLength >= PAGE_SIZE) {
        InterlockedIncrement64((LONG64*)&g_NptShadowStats.DecoyInjections);
        return;
    }

    if (!NptShadowDecodeInstruction((UINT8*)rip, &width, &isWrite, &regIdx, &zx)) {
        InterlockedIncrement64((LONG64*)&g_NptShadowStats.DecoyInjections);
        return;
    }

    UINT64 pageOffset = gpa & 0xFFF;

    UINT64 val = 0;
    if (sp->DataLength > 0 && pageOffset < sp->DataOffset + sp->DataLength) {
        UINT64 copyStart = (pageOffset > sp->DataOffset) ? pageOffset - sp->DataOffset : 0;
        UINT32 copyLen = (UINT32)min((UINT64)width, sp->DataLength - copyStart);
        UINT8* decoyPtr = (UINT8*)sp->ShadowVa + (pageOffset & 0xFFF);
        RtlCopyMemory(&val, decoyPtr, copyLen);
    } else {
        val = 0;
    }

    UINT64* dstSlot = NULL;
    BOOLEAN writeGuestRsp = FALSE;
    switch (regIdx) {
    case 0:  dstSlot = &regs->Rax; break;
    case 1:  dstSlot = &regs->Rcx; break;
    case 2:  dstSlot = &regs->Rdx; break;
    case 3:  dstSlot = &regs->Rbx; break;
    case 4:  writeGuestRsp = TRUE; break;
    case 5:  dstSlot = &regs->Rbp; break;
    case 6:  dstSlot = &regs->Rsi; break;
    case 7:  dstSlot = &regs->Rdi; break;
    case 8:  dstSlot = &regs->R8;  break;
    case 9:  dstSlot = &regs->R9;  break;
    case 10: dstSlot = &regs->R10; break;
    case 11: dstSlot = &regs->R11; break;
    case 12: dstSlot = &regs->R12; break;
    case 13: dstSlot = &regs->R13; break;
    case 14: dstSlot = &regs->R14; break;
    case 15: dstSlot = &regs->R15; break;
    default: return;
    }

    if (writeGuestRsp) {
        UINT64 oldRsp = p->Vmcb->State.Rsp;
        UINT64 newRsp = val;
        if (!zx && width == 1) newRsp = (oldRsp & ~0xFFULL) | (val & 0xFF);
        else if (!zx && width == 2) newRsp = (oldRsp & ~0xFFFFULL) | (val & 0xFFFF);
        p->Vmcb->State.Rsp = newRsp;
    } else if (zx || width == 4) {
        *dstSlot = val;
    } else if (width == 1) {
        *dstSlot = (*dstSlot & ~0xFFULL) | (val & 0xFF);
    } else if (width == 2) {
        *dstSlot = (*dstSlot & ~0xFFFFULL) | (val & 0xFFFF);
    } else {
        *dstSlot = val;
    }

    InterlockedIncrement64((LONG64*)&g_NptShadowStats.DecoyInjections);

    KdPrint(("HvCore/NPT-SHADOW: Read intercept gpa=%llx reg=%d width=%d val=%llx\n",
             gpa, regIdx, width, val));
}

// ============================================================================
// RESTORE QUEUE FOR TF (ROOT MODE)
// ============================================================================
static BOOLEAN NptShadowEnqueueRestore(PVCPU vcpu, UINT64 gpa)
{
    PNPT_SHADOW_VCPU_STATE ss = (PNPT_SHADOW_VCPU_STATE)vcpu->NptShadowState;
    if (!ss)
        return FALSE;

    UINT64 nextTail = (ss->RestoreQueueTail + 1) % 16;
    if (nextTail == ss->RestoreQueueHead) {
        InterlockedIncrement64((LONG64*)&g_NptShadowStats.PoolExhaustions);
        return FALSE;
    }

    ss->RestoreQueue[ss->RestoreQueueTail] = gpa;
    ss->RestoreQueueTail = nextTail;
    return TRUE;
}

static BOOLEAN NptShadowDequeueRestore(PVCPU vcpu, UINT64* gpa)
{
    PNPT_SHADOW_VCPU_STATE ss = (PNPT_SHADOW_VCPU_STATE)vcpu->NptShadowState;
    if (!ss || ss->RestoreQueueHead == ss->RestoreQueueTail)
        return FALSE;

    *gpa = ss->RestoreQueue[ss->RestoreQueueHead];
    ss->RestoreQueueHead = (ss->RestoreQueueHead + 1) % 16;
    return TRUE;
}

// ============================================================================
// INSTRUCTION DECODER (ROOT MODE)
// ============================================================================
static BOOLEAN NptShadowDecodeInstruction(UINT8* ip, INT* width, INT* isWrite, INT* regIdx, BOOLEAN* zx)
{
    INT len = 0;
    BOOLEAN op66 = FALSE, rexW = FALSE;
    UINT8 rexR = 0;

    for (;;) {
        UINT8 b = ip[len];
        if (b == 0x66) { op66 = TRUE; len++; continue; }
        if (b == 0x67 || b == 0xF0 || b == 0xF2 || b == 0xF3 ||
            b == 0x26 || b == 0x2E || b == 0x36 || b == 0x3E ||
            b == 0x64 || b == 0x65) { len++; continue; }
        break;
    }

    if ((ip[len] & 0xF0) == 0x40) {
        rexW = (ip[len] & 8) != 0;
        rexR = (ip[len] & 4) ? 8 : 0;
        len++;
    }

    UINT8 op = ip[len];
    if (op == 0x0F) {
        UINT8 op2 = ip[len + 1];
        if (op2 == 0xB6) { *width = 1; *zx = TRUE; }
        else if (op2 == 0xB7) { *width = 2; *zx = TRUE; }
        else return FALSE;
        len += 2;
    } else if (op == 0x8A) { *width = 1; len++; }
    else if (op == 0x8B) { *width = op66 ? 2 : (rexW ? 8 : 4); len++; }
    else return FALSE;

    UINT8 modrm = ip[len++];
    UINT8 mod = modrm >> 6, rm = modrm & 7;
    if (mod == 3) return FALSE;
    if (rm == 4) {
        UINT8 sib = ip[len++];
        if (mod == 0 && (sib & 7) == 5) len += 4;
    }
    if (mod == 0 && rm == 5) len += 4;
    else if (mod == 1) len += 1;
    else if (mod == 2) len += 4;

    *regIdx = ((modrm >> 3) & 7) | rexR;
    *isWrite = 0;
    return TRUE;
}

// ============================================================================
// #DB HANDLER - Called from SVM dispatcher on #DB (Vector 1)
// ============================================================================
BOOLEAN NptShadowHandleDb(PVCPU vcpu)
{
    PSVM_VCPU p = SVM_PRIV(vcpu);
    if (!(p->Vmcb->State.Rflags & 0x100ULL)) // TF not set
        return FALSE;

    UINT64 gpa;
    while (NptShadowDequeueRestore(vcpu, &gpa)) {
        const NPT_SHADOW_PAGE* sp = NptShadowFindPage(gpa);
        if (sp)
            NptShadowRestoreOriginal(vcpu, gpa, sp);
    }

    // Clear TF
    p->Vmcb->State.Rflags &= ~0x100ULL;

    return TRUE;
}

// ============================================================================
// TIMING COMPENSATOR
// ============================================================================
VOID NptTimingCompensate(PVCPU vcpu, UINT64 exitTsc)
{
    if (!g_NptTscCompensationActive)
        return;

    UINT64 now = __rdtsc();
    UINT64 dt = now - exitTsc;

    INT64 delta = -(INT64)dt;

    if (delta > TSC_OFFSET_MAX_STEP) delta = TSC_OFFSET_MAX_STEP;
    if (delta < -TSC_OFFSET_MAX_STEP) delta = -TSC_OFFSET_MAX_STEP;

    INT64 newOffset = InterlockedAdd64(&g_NptTscOffsetGlobal, delta);

    for (ULONG i = 0; i < g_Hv.CpuCount; i++) {
        PVCPU v = g_Hv.Vcpus[i];
        if (!v || !v->Launched)
            continue;
        v->TscOffset = newOffset;
        // AMD SVM doesn't have TSC_OFFSET - use MSR write or per-vcpu offset in RDTSC handler
    }
}

UINT64 NptGuestTsc(PVCPU vcpu)
{
    INT64 t = (INT64)__rdtsc() + vcpu->TscOffset;
    if ((UINT64)t < vcpu->LastGuestTsc)
        t = (INT64)vcpu->LastGuestTsc;
    vcpu->LastGuestTsc = (UINT64)t;
    return (UINT64)t;
}

VOID NptTimingInit(VOID)
{
    g_NptTscOffsetGlobal = 0;
    g_NptTscCompensationActive = 1;
}

VOID NptTimingCleanup(VOID)
{
    g_NptTscCompensationActive = 0;
    g_NptTscOffsetGlobal = 0;
}

// ============================================================================
// TLB FLUSHING (INVLPG per page, or full flush)
// ============================================================================
VOID NptShadowFlushTlb(UINT64 gpa)
{
    gpa &= ~0xFFFULL;
    for (ULONG i = 0; i < g_Hv.CpuCount; i++) {
        PVCPU vcpu = g_Hv.Vcpus[i];
        if (!vcpu || !vcpu->Launched)
            continue;
        __invlpg((void*)gpa);
    }
    InterlockedIncrement64((LONG64*)&g_NptShadowStats.TlbFlushes);
}

VOID NptShadowFlushAll(VOID)
{
    // Full TLB flush on AMD: reload CR3 on each vCPU or INVLPG all shadow pages
    for (ULONG i = 0; i < g_Hv.CpuCount; i++) {
        PVCPU vcpu = g_Hv.Vcpus[i];
        if (!vcpu || !vcpu->Launched)
            continue;
        // Force TLB flush by invalidating all tracked shadow pages
        for (ULONG pg = 0; pg < NPT_SHADOW_MAX_PAGES; pg++) {
            if (g_NptShadowPages[pg].Gpa != 0) {
                __invlpg((void*)g_NptShadowPages[pg].Gpa);
            }
        }
    }
    InterlockedIncrement64((LONG64*)&g_NptShadowStats.TlbFlushes);
}

// ============================================================================
// TELEMETRY
// ============================================================================
VOID NptShadowGetStats(PNPT_SHADOW_STATS out)
{
    if (out)
        *out = g_NptShadowStats;
}

BOOLEAN NptShadowIsSpoofedRegion(UINT64 gpa)
{
    UINT64 pageGpa = gpa & ~0xFFFULL;
    return NptShadowFindPage(pageGpa) != NULL;
}

NTSTATUS NptShadowPeekPage(UINT64 gpa, PVOID outBuffer, UINT32 outLength)
{
    if (!outBuffer || outLength < PAGE_SIZE)
        return STATUS_BUFFER_TOO_SMALL;

    UINT64 pageGpa = gpa & ~0xFFFULL;
    const NPT_SHADOW_PAGE* sp = NptShadowFindPage(pageGpa);
    if (!sp || !sp->ShadowVa)
        return STATUS_NOT_FOUND;

    RtlCopyMemory(outBuffer, sp->ShadowVa, PAGE_SIZE);
    return STATUS_SUCCESS;
}

NTSTATUS NptShadowGetFirstRegion(PNPT_SHADOW_REGION outRegion)
{
    if (!outRegion)
        return STATUS_INVALID_PARAMETER;

    for (ULONG i = 0; i < NPT_SHADOW_MAX_REGIONS; i++) {
        if (g_NptShadowRegions[i].Active) {
            *outRegion = g_NptShadowRegions[i];
            return STATUS_SUCCESS;
        }
    }
    return STATUS_NOT_FOUND;
}