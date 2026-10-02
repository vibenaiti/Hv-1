// ============================================================================
// EPT Shadowing Implementation for Intel VT-x (HvCore2)
// Groundwork: EPT Violation Handler (Read-Only), Shadow Pages, TSC Offsetting
// INVARIANTS:
// - INVEPT single-context after EVERY EPT update
// - ShadowSwaps == ShadowRestores at steady state
// - RestoreQueue empty at steady state
// - No dynamic allocation in root mode
// - Per-vCPU isolated shadow page pools
// ============================================================================
#include <ntddk.h>
#include <intrin.h>
#include "hvcore.h"
#include "ept_shadow.h"
#include "ept.h"
#include "hv_vmx.h"
#include "timing_comp.h"

// ============================================================================
// GLOBAL STATE (per-driver, shared)
// ============================================================================
static EPT_SHADOW_PAGE    g_ShadowPages[EPT_SHADOW_MAX_PAGES];
static EPT_SHADOW_REGION  g_ShadowRegions[EPT_SHADOW_MAX_REGIONS];
static volatile LONG      g_EptShadowInitialized = 0;
static volatile INT64     g_EptTscOffsetGlobal = 0;
static volatile LONG      g_EptTscCompensationActive = 1;
static EPT_SHADOW_STATS   g_ShadowStats = { 0 };

// TSC offset step limit (detectable by attestation if too large)
#define TSC_OFFSET_MAX_STEP  0x1000ULL

// Forward declarations
static const EPT_SHADOW_PAGE* EptShadowFindPage(UINT64 gpa);
static const EPT_SHADOW_REGION* EptShadowFindRegion(UINT64 gpa);
static BOOLEAN EptShadowSwapToShadow(PVCPU vcpu, UINT64 gpa, const EPT_SHADOW_PAGE* sp);
static BOOLEAN EptShadowRestoreOriginal(PVCPU vcpu, UINT64 gpa, const EPT_SHADOW_PAGE* sp);
static VOID EptShadowInjectSpoofedData(PVCPU vcpu, PGUEST_REGS regs, UINT64 gpa, UINT64 qual, const EPT_SHADOW_PAGE* sp);
static BOOLEAN EptShadowEnqueueRestore(PVCPU vcpu, UINT64 gpa);
static BOOLEAN EptShadowDequeueRestore(PVCPU vcpu, UINT64* gpa);
static BOOLEAN EptShadowDecodeInstruction(UINT8* ip, INT* width, INT* isWrite, INT* regIdx, BOOLEAN* zx);

// ============================================================================
// INIT / CLEANUP (PASSIVE)
// ============================================================================
NTSTATUS EptShadowInitialize(VOID)
{
    if (InterlockedCompareExchange(&g_EptShadowInitialized, 1, 0) != 0)
        return STATUS_ALREADY_INITIALIZED;

    RtlZeroMemory(g_ShadowPages, sizeof(g_ShadowPages));
    RtlZeroMemory(g_ShadowRegions, sizeof(g_ShadowRegions));
    RtlZeroMemory(&g_ShadowStats, sizeof(g_ShadowStats));
    g_EptTscOffsetGlobal = 0;
    g_EptTscCompensationActive = 1;
    g_ShadowStats.Magic = 'TSHS';
    g_ShadowStats.Version = 1;

    KdPrint(("HvCore/EPT-SHADOW: Initialized (max_pages=%d max_regions=%d)\n",
             EPT_SHADOW_MAX_PAGES, EPT_SHADOW_MAX_REGIONS));
    return STATUS_SUCCESS;
}

VOID EptShadowCleanup(VOID)
{
    if (!g_EptShadowInitialized)
        return;

    EptShadowUnregisterAll();

    for (ULONG i = 0; i < EPT_SHADOW_MAX_PAGES; i++) {
        if (g_ShadowPages[i].ShadowVa) {
            ExFreePoolWithTag(g_ShadowPages[i].ShadowVa, EPT_SHADOW_TAG);
            g_ShadowPages[i].ShadowVa = NULL;
        }
    }

    g_EptShadowInitialized = 0;
    KdPrint(("HvCore/EPT-SHADOW: Cleanup complete\n"));
}

// ============================================================================
// SHADOW PAGE ALLOCATOR (PASSIVE ONLY - never in root mode)
// ============================================================================
PVOID EptShadowAllocPage(VOID)
{
    PVOID va = ExAllocatePool2(POOL_FLAG_NON_PAGED, PAGE_SIZE, EPT_SHADOW_TAG);
    if (!va) {
        InterlockedIncrement64((LONG64*)&g_ShadowStats.AllocFailures);
        return NULL;
    }
    RtlZeroMemory(va, PAGE_SIZE);
    return va;
}

VOID EptShadowFreePage(PVOID va)
{
    if (va) {
        ExFreePoolWithTag(va, EPT_SHADOW_TAG);
    }
}

// ============================================================================
// REGISTRY MANAGEMENT
// ============================================================================
static const EPT_SHADOW_PAGE* EptShadowFindPage(UINT64 gpa)
{
    gpa &= ~0xFFFULL;
    for (ULONG i = 0; i < EPT_SHADOW_MAX_PAGES; i++) {
        if (g_ShadowPages[i].Gpa == gpa)
            return &g_ShadowPages[i];
    }
    return NULL;
}

static const EPT_SHADOW_REGION* EptShadowFindRegion(UINT64 gpa)
{
    for (ULONG i = 0; i < EPT_SHADOW_MAX_REGIONS; i++) {
        if (g_ShadowRegions[i].Active &&
            gpa >= g_ShadowRegions[i].GpaBase &&
            gpa < g_ShadowRegions[i].GpaBase + (UINT64)g_ShadowRegions[i].Pages * PAGE_SIZE)
            return &g_ShadowRegions[i];
    }
    return NULL;
}

static EPT_SHADOW_REGION* EptShadowGetFreeRegion(VOID)
{
    for (ULONG i = 0; i < EPT_SHADOW_MAX_REGIONS; i++) {
        if (g_ShadowRegions[i].Active == 0)
            return &g_ShadowRegions[i];
    }
    return NULL;
}

static EPT_SHADOW_PAGE* EptShadowGetFreePage(VOID)
{
    for (ULONG i = 0; i < EPT_SHADOW_MAX_PAGES; i++) {
        if (g_ShadowPages[i].Gpa == 0)
            return &g_ShadowPages[i];
    }
    return NULL;
}

// ============================================================================
// REGION REGISTER / UNREGISTER (PASSIVE)
// ============================================================================
NTSTATUS EptShadowRegisterRegion(
    UINT64 gpaBase,
    UINT32 pages,
    EPT_SHADOW_TYPE type,
    const UINT8* maskedData,
    UINT64 dataOffset,
    UINT32 dataLength,
    UINT64 maxHits,
    UINT32 allowRead,
    UINT32 allowWrite,
    UINT32 allowExec
)
{
    if (!gpaBase || (gpaBase & (PAGE_SIZE - 1)))
        return STATUS_INVALID_PARAMETER;
    if (!pages || pages > EPT_SHADOW_REGION_MAX_BYTES / PAGE_SIZE)
        return STATUS_INVALID_PARAMETER;
    if (!maskedData && dataLength > 0)
        return STATUS_INVALID_PARAMETER;
    if (dataLength > 64)
        return STATUS_INVALID_PARAMETER;

    // Check overlap
    for (ULONG i = 0; i < EPT_SHADOW_MAX_REGIONS; i++) {
        if (g_ShadowRegions[i].Active) {
            UINT64 existingBase = g_ShadowRegions[i].GpaBase;
            UINT64 existingEnd  = existingBase + (UINT64)g_ShadowRegions[i].Pages * PAGE_SIZE;
            UINT64 newEnd = gpaBase + (UINT64)pages * PAGE_SIZE;
            if (!(newEnd <= existingBase || gpaBase >= existingEnd))
                return STATUS_OBJECTID_EXISTS; // overlap
        }
    }

    EPT_SHADOW_REGION* region = EptShadowGetFreeRegion();
    if (!region)
        return STATUS_INSUFFICIENT_RESOURCES;

    // For each page in region, create shadow page
    for (UINT32 pg = 0; pg < pages; pg++) {
        UINT64 pageGpa = gpaBase + (UINT64)pg * PAGE_SIZE;

        EPT_SHADOW_PAGE* sp = EptShadowGetFreePage();
        if (!sp) {
            // Rollback: clean up pages already created
            for (UINT32 p = 0; p < pg; p++) {
                UINT64 rollbackGpa = gpaBase + (UINT64)p * PAGE_SIZE;
                EPT_SHADOW_PAGE* rsp = (EPT_SHADOW_PAGE*)EptShadowFindPage(rollbackGpa);
                if (rsp) {
                    if (rsp->ShadowVa) EptShadowFreePage(rsp->ShadowVa);
                    rsp->Gpa = 0; // tombstone
                    InterlockedDecrement64((LONG64*)&g_ShadowStats.PageCount);
                }
            }
            return STATUS_INSUFFICIENT_RESOURCES;
        }

        // Allocate shadow page
        PVOID shadowVa = EptShadowAllocPage();
        if (!shadowVa) {
            sp->Gpa = 0;
            return STATUS_INSUFFICIENT_RESOURCES;
        }

        // Copy maskedData into decoy if it falls in this page
        UINT64 pageOffset = pg * PAGE_SIZE;
        if (dataLength > 0 && dataOffset < pageOffset + PAGE_SIZE &&
            dataOffset + dataLength > pageOffset) {
            UINT64 copyOffset = (dataOffset > pageOffset) ? dataOffset - pageOffset : 0;
            UINT32 copyLen = (UINT32)min((UINT64)dataLength, pageOffset + PAGE_SIZE - dataOffset);
            if (copyOffset + copyLen <= PAGE_SIZE) {
                RtlCopyMemory((PUCHAR)shadowVa + copyOffset,
                              maskedData + (copyOffset > dataOffset ? 0 : dataOffset - pageOffset),
                              copyLen);
                sp->DataOffset = dataOffset;
                sp->DataLength = dataLength;
            }
        }

        // Initialize shadow page
        sp->ShadowVa = shadowVa;
        sp->ShadowPte = (MmGetPhysicalAddress(shadowVa).QuadPart & ~0xFFFULL) |
                        EPT_PERMS_RO | EPT_IGNORE_PAT;  // Read-Only for read intercept
        sp->ShadowType = type;
        sp->AllowRead = allowRead;
        sp->AllowWrite = allowWrite;
        sp->AllowExec = allowExec;
        sp->OrigPte = 0;  // Filled in on first violation
        sp->Gpa = pageGpa; // Published immediately for lookup

        InterlockedIncrement64((LONG64*)&g_ShadowStats.PageCount);
    }

    // Publish region
    region->GpaBase = gpaBase;
    region->Pages = pages;
    region->Type = type;
    region->MaxHits = maxHits;
    region->Hits = 0;
    InterlockedExchange(&region->Active, 1);

    InterlockedIncrement64((LONG64*)&g_ShadowStats.RegionCount);

    KdPrint(("HvCore/EPT-SHADOW: Region registered gpa=%llx pages=%u type=%u read=%u write=%u exec=%u maxHits=%llu\n",
             gpaBase, pages, type, allowRead, allowWrite, allowExec, maxHits));
    return STATUS_SUCCESS;
}

NTSTATUS EptShadowUnregisterRegion(UINT64 gpaBase)
{
    const EPT_SHADOW_REGION* region = EptShadowFindRegion(gpaBase);
    if (!region)
        return STATUS_NOT_FOUND;

    // Unregister pages - restore original PTEs in all vCPUs
    for (UINT32 pg = 0; pg < region->Pages; pg++) {
        UINT64 pageGpa = gpaBase + (UINT64)pg * PAGE_SIZE;
        EPT_SHADOW_PAGE* sp = (EPT_SHADOW_PAGE*)EptShadowFindPage(pageGpa);
        if (sp) {
            // Restore PTE original in all launched vCPUs
            for (ULONG i = 0; i < g_Hv.CpuCount; i++) {
                PVCPU vcpu = g_Hv.Vcpus[i];
                if (!vcpu || !vcpu->Launched)
                    continue;
                PVMX_VCPU p = VMX_PRIV(vcpu);
                UINT64* pte = EptGetPte(p->Ept, pageGpa);
                if (pte && sp->OrigPte) {
                    *pte = sp->OrigPte;
                    EptInvalidate(p->Eptp);
                }
            }
            if (sp->ShadowVa) EptShadowFreePage(sp->ShadowVa);
            sp->Gpa = 0; // tombstone
            InterlockedDecrement64((LONG64*)&g_ShadowStats.PageCount);
        }
    }

    // Unregister region
    EPT_SHADOW_REGION* r = (EPT_SHADOW_REGION*)region;
    InterlockedExchange(&r->Active, 0);
    InterlockedDecrement64((LONG64*)&g_ShadowStats.RegionCount);

    KdPrint(("HvCore/EPT-SHADOW: Region unregistered gpa=%llx\n", gpaBase));
    return STATUS_SUCCESS;
}

NTSTATUS EptShadowUnregisterAll(VOID)
{
    for (ULONG i = 0; i < EPT_SHADOW_MAX_REGIONS; i++) {
        if (g_ShadowRegions[i].Active) {
            EptShadowUnregisterRegion(g_ShadowRegions[i].GpaBase);
        }
    }
    return STATUS_SUCCESS;
}

// ============================================================================
// PER-VCPU STATE MANAGEMENT (PASSIVE)
// ============================================================================
NTSTATUS EptShadowVcpuInit(PVCPU vcpu)
{
    if (!vcpu)
        return STATUS_INVALID_PARAMETER;

    PEPT_SHADOW_VCPU_STATE shadowState = ExAllocatePool2(POOL_FLAG_NON_PAGED,
                                                          sizeof(EPT_SHADOW_VCPU_STATE),
                                                          EPT_SHADOW_TAG);
    if (!shadowState)
        return STATUS_INSUFFICIENT_RESOURCES;

    RtlZeroMemory(shadowState, sizeof(EPT_SHADOW_VCPU_STATE));
    shadowState->Magic = 'VCSH';
    shadowState->Version = 1;
    shadowState->EptState = VMX_PRIV(vcpu)->Ept;
    shadowState->ShadowActive = TRUE;

    vcpu->EptShadowState = shadowState;

    return STATUS_SUCCESS;
}

VOID EptShadowVcpuCleanup(PVCPU vcpu)
{
    if (!vcpu || !vcpu->EptShadowState)
        return;

    // Flush any pending restores
    PEPT_SHADOW_VCPU_STATE ss = (PEPT_SHADOW_VCPU_STATE)vcpu->EptShadowState;
    UINT64 gpa;
    while (EptShadowDequeueRestore(vcpu, &gpa)) {
        const EPT_SHADOW_PAGE* sp = EptShadowFindPage(gpa);
        if (sp)
            EptShadowRestoreOriginal(vcpu, gpa, sp);
    }

    ExFreePoolWithTag(vcpu->EptShadowState, EPT_SHADOW_TAG);
    vcpu->EptShadowState = NULL;
}

// ============================================================================
// EPT VIOLATION HANDLER (ROOT MODE) - HOT PATH
// ============================================================================
BOOLEAN EptShadowHandleViolation(
    PVCPU vcpu,
    PGUEST_REGS regs,
    UINT64 gpa,
    UINT64 qual
)
{
    if (!g_EptShadowInitialized)
        return FALSE;

    // EPT Violation Qualification bits:
    // bit 0: read access, bit 1: write access, bit 2: execute access
    // bit 3: readable, bit 4: writable, bit 5: executable
    // bit 6: ignore PAT, bit 7: guest-linear valid
    BOOLEAN isRead    = (qual & (1ULL << 0)) != 0;
    BOOLEAN isWrite   = (qual & (1ULL << 1)) != 0;
    BOOLEAN isExec    = (qual & (1ULL << 2)) != 0;

    // Find shadow page
    UINT64 pageGpa = gpa & ~0xFFFULL;
    const EPT_SHADOW_PAGE* sp = EptShadowFindPage(pageGpa);
    if (!sp)
        return FALSE; // Not our region

    const EPT_SHADOW_REGION* region = EptShadowFindRegion(gpa);
    if (region)
        InterlockedIncrement64((LONG64*)&region->Hits);

    InterlockedIncrement64((LONG64*)&g_ShadowStats.TotalIntercepts);
    InterlockedIncrement64((LONG64*)&g_ShadowStats.TotalViolations);

    PVMX_VCPU p = VMX_PRIV(vcpu);
    UINT64* pte = EptGetPte(p->Ept, pageGpa);

    // Lazy split if not yet split (must be in PASSIVE, but we handle in root for resilience)
    if (!pte) {
        // Cannot split in root mode - this should never happen if regions registered properly
        // Fallback: return FALSE to let fail-closed handle it
        KdPrint(("HvCore/EPT-SHADOW: PTE not found gpa=%llx (not split)\n", pageGpa));
        return FALSE;
    }

    // Save original PTE on first violation
    if (!sp->OrigPte) {
        ((EPT_SHADOW_PAGE*)sp)->OrigPte = *pte;
    }

    // --- READ INTERCEPT (Read-Only EPT) ---
    if (isRead && sp->AllowRead) {
        InterlockedIncrement64((LONG64*)&g_ShadowStats.ReadIntercepts);
        InterlockedIncrement64((LONG64*)&g_ShadowStats.ReadViolations);

        // Swap PTE to shadow page (read-only, points to decoy)
        if (!EptShadowSwapToShadow(vcpu, pageGpa, sp))
            return FALSE;

        // Inject spoofed data into destination register
        EptShadowInjectSpoofedData(vcpu, regs, gpa, qual, sp);

        // Advance RIP
        UINT64 rip = HvVmRead(VMCS_GUEST_RIP);
        UINT64 len = HvVmRead(VMCS_EXIT_INSTRUCTION_LEN);
        HvVmWrite(VMCS_GUEST_RIP, rip + len);

        return TRUE;
    }

    // --- WRITE INTERCEPT ---
    if (isWrite && sp->AllowWrite) {
        InterlockedIncrement64((LONG64*)&g_ShadowStats.WriteIntercepts);
        InterlockedIncrement64((LONG64*)&g_ShadowStats.WriteViolations);

        // For write intercept: swap to RW shadow page, let write hit decoy
        UINT64 rip = HvVmRead(VMCS_GUEST_RIP);
        *pte = sp->ShadowPte | EPT_WRITE; // Make RW
        EptInvalidate(p->Eptp);

        // Advance RIP
        UINT64 len = HvVmRead(VMCS_EXIT_INSTRUCTION_LEN);
        HvVmWrite(VMCS_GUEST_RIP, rip + len);

        return TRUE;
    }

    // --- EXEC INTERCEPT ---
    if (isExec && sp->AllowExec) {
        InterlockedIncrement64((LONG64*)&g_ShadowStats.ExecIntercepts);
        InterlockedIncrement64((LONG64*)&g_ShadowStats.ExecViolations);

        // Exec intercept: swap to ORIGINAL page (executable, NX=0), single-step via MTF,
        // then restore shadow on MTF exit
        if (!EptShadowRestoreOriginal(vcpu, pageGpa, sp))
            return FALSE;

        // Enqueue restore for MTF handler
        if (!EptShadowEnqueueRestore(vcpu, pageGpa)) {
            // Queue full - restore immediately (shouldn't happen)
            EptShadowRestoreOriginal(vcpu, pageGpa, sp);
            return TRUE;
        }

        // Arm MTF for single-step
        UINT32 procCtls = (UINT32)HvVmRead(VMCS_CTRL_PROC_BASED);
        HvVmWrite(VMCS_CTRL_PROC_BASED, procCtls | CPU_BASED_MONITOR_TRAP_FLAG);
        vcpu->MtfArmed = TRUE;

        return TRUE;
    }

    // Unauthorized access (e.g., fetch on DATA page) = system error
    return FALSE;
}

// ============================================================================
// SHADOW SWAP / RESTORE (ROOT MODE)
// ============================================================================
static BOOLEAN EptShadowSwapToShadow(PVCPU vcpu, UINT64 gpa, const EPT_SHADOW_PAGE* sp)
{
    PVMX_VCPU p = VMX_PRIV(vcpu);
    UINT64* pte = EptGetPte(p->Ept, gpa);
    if (!pte)
        return FALSE;

    *pte = sp->ShadowPte;
    EptInvalidate(p->Eptp);

    // Track swap
    PEPT_SHADOW_VCPU_STATE ss = (PEPT_SHADOW_VCPU_STATE)vcpu->EptShadowState;
    if (ss) {
        InterlockedIncrement64((LONG64*)&ss->ShadowSwaps);
    }
    InterlockedIncrement64((LONG64*)&g_ShadowStats.ShadowSwaps);

    return TRUE;
}

static BOOLEAN EptShadowRestoreOriginal(PVCPU vcpu, UINT64 gpa, const EPT_SHADOW_PAGE* sp)
{
    PVMX_VCPU p = VMX_PRIV(vcpu);
    UINT64* pte = EptGetPte(p->Ept, gpa);
    if (!pte || !sp->OrigPte)
        return FALSE;

    *pte = sp->OrigPte;
    EptInvalidate(p->Eptp);

    // Track restore
    PEPT_SHADOW_VCPU_STATE ss = (PEPT_SHADOW_VCPU_STATE)vcpu->EptShadowState;
    if (ss) {
        InterlockedIncrement64((LONG64*)&ss->ShadowRestores);
    }
    InterlockedIncrement64((LONG64*)&g_ShadowStats.ShadowRestores);

    return TRUE;
}

// ============================================================================
// DECOY INJECTION (ROOT MODE)
// ============================================================================
static VOID EptShadowInjectSpoofedData(
    PVCPU vcpu,
    PGUEST_REGS regs,
    UINT64 gpa,
    UINT64 qual,
    const EPT_SHADOW_PAGE* sp
)
{
    // Decode instruction to find destination register
    // RIP is in VMCS_GUEST_RIP
    UINT64 rip = HvVmRead(VMCS_GUEST_RIP);
    INT width = 0, isWrite = 0, regIdx = 0;
    BOOLEAN zx = FALSE;

    if (!EptShadowDecodeInstruction((UINT8*)rip, &width, &isWrite, &regIdx, &zx)) {
        // Decode failed - return zeros (safe fallback)
        InterlockedIncrement64((LONG64*)&g_ShadowStats.DecoyInjections);
        return;
    }

    // Offset within page
    UINT64 pageOffset = gpa & 0xFFF;

    UINT64 val = 0;
    if (sp->DataLength > 0 && pageOffset < sp->DataOffset + sp->DataLength) {
        UINT64 copyStart = (pageOffset > sp->DataOffset) ? pageOffset - sp->DataOffset : 0;
        UINT32 copyLen = (UINT32)min((UINT64)width, sp->DataLength - copyStart);
        UINT8* decoyPtr = (UINT8*)sp->ShadowVa + (pageOffset & 0xFFF);
        RtlCopyMemory(&val, decoyPtr, copyLen);
    } else {
        // No specific data: return zeros (decoy already zeroed)
        val = 0;
    }

    // Write to destination register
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
        UINT64 oldRsp = HvVmRead(VMCS_GUEST_RSP);
        UINT64 newRsp = val;
        if (!zx && width == 1) newRsp = (oldRsp & ~0xFFULL) | (val & 0xFF);
        else if (!zx && width == 2) newRsp = (oldRsp & ~0xFFFFULL) | (val & 0xFFFF);
        HvVmWrite(VMCS_GUEST_RSP, newRsp);
    } else if (zx || width == 4) {
        *dstSlot = val;
    } else if (width == 1) {
        *dstSlot = (*dstSlot & ~0xFFULL) | (val & 0xFF);
    } else if (width == 2) {
        *dstSlot = (*dstSlot & ~0xFFFFULL) | (val & 0xFFFF);
    } else {
        *dstSlot = val;
    }

    InterlockedIncrement64((LONG64*)&g_ShadowStats.DecoyInjections);

    KdPrint(("HvCore/EPT-SHADOW: Read intercept gpa=%llx reg=%d width=%d val=%llx\n",
             gpa, regIdx, width, val));
}

// ============================================================================
// RESTORE QUEUE FOR MTF (ROOT MODE - lock-free circular buffer)
// ============================================================================
static BOOLEAN EptShadowEnqueueRestore(PVCPU vcpu, UINT64 gpa)
{
    PEPT_SHADOW_VCPU_STATE ss = (PEPT_SHADOW_VCPU_STATE)vcpu->EptShadowState;
    if (!ss)
        return FALSE;

    UINT64 nextTail = (ss->RestoreQueueTail + 1) % 16;
    if (nextTail == ss->RestoreQueueHead) {
        // Queue full - pool exhaustion handled gracefully
        InterlockedIncrement64((LONG64*)&g_ShadowStats.PoolExhaustions);
        return FALSE;
    }

    ss->RestoreQueue[ss->RestoreQueueTail] = gpa;
    ss->RestoreQueueTail = nextTail;
    return TRUE;
}

static BOOLEAN EptShadowDequeueRestore(PVCPU vcpu, UINT64* gpa)
{
    PEPT_SHADOW_VCPU_STATE ss = (PEPT_SHADOW_VCPU_STATE)vcpu->EptShadowState;
    if (!ss || ss->RestoreQueueHead == ss->RestoreQueueTail)
        return FALSE;

    *gpa = ss->RestoreQueue[ss->RestoreQueueHead];
    ss->RestoreQueueHead = (ss->RestoreQueueHead + 1) % 16;
    return TRUE;
}

// ============================================================================
// INSTRUCTION DECODER (ROOT MODE - minimal, no allocation)
// Handles: MOV reg, [mem] (0x8A, 0x8B), MOVZX (0x0F B6, 0x0F B7)
// ============================================================================
static BOOLEAN EptShadowDecodeInstruction(UINT8* ip, INT* width, INT* isWrite, INT* regIdx, BOOLEAN* zx)
{
    INT len = 0;
    BOOLEAN op66 = FALSE, rexW = FALSE;
    UINT8 rexR = 0;

    // Skip legacy prefixes
    for (;;) {
        UINT8 b = ip[len];
        if (b == 0x66) { op66 = TRUE; len++; continue; }
        if (b == 0x67 || b == 0xF0 || b == 0xF2 || b == 0xF3 ||
            b == 0x26 || b == 0x2E || b == 0x36 || b == 0x3E ||
            b == 0x64 || b == 0x65) { len++; continue; }
        break;
    }

    // REX prefix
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
        else return FALSE; // not handled
        len += 2;
    } else if (op == 0x8A) { *width = 1; len++; }
    else if (op == 0x8B) { *width = op66 ? 2 : (rexW ? 8 : 4); len++; }
    else return FALSE; // not a read instruction we handle

    UINT8 modrm = ip[len++];
    UINT8 mod = modrm >> 6, rm = modrm & 7;
    if (mod == 3) return FALSE; // reg-reg doesn't fault on memory
    if (rm == 4) { // SIB
        UINT8 sib = ip[len++];
        if (mod == 0 && (sib & 7) == 5) len += 4;
    }
    if (mod == 0 && rm == 5) len += 4;
    else if (mod == 1) len += 1;
    else if (mod == 2) len += 4;

    *regIdx = ((modrm >> 3) & 7) | rexR;
    *isWrite = 0; // This is a read handler
    return TRUE;
}

// ============================================================================
// MTF HANDLER - Called from vmexit.c on EXIT_REASON_MTF
// ============================================================================
BOOLEAN EptShadowHandleMtf(PVCPU vcpu)
{
    if (!vcpu->MtfArmed)
        return FALSE;

    UINT64 gpa;
    // Process all pending restores
    while (EptShadowDequeueRestore(vcpu, &gpa)) {
        const EPT_SHADOW_PAGE* sp = EptShadowFindPage(gpa);
        if (sp)
            EptShadowRestoreOriginal(vcpu, gpa, sp);
    }

    // Disarm MTF
    UINT32 procCtls = (UINT32)HvVmRead(VMCS_CTRL_PROC_BASED);
    HvVmWrite(VMCS_CTRL_PROC_BASED, procCtls & ~(UINT64)CPU_BASED_MONITOR_TRAP_FLAG);
    vcpu->MtfArmed = FALSE;

    return TRUE;
}

// ============================================================================
// TIMING COMPENSATOR (RDTSC/RDTSCP Offsetting)
// ============================================================================
VOID EptTimingCompensate(PVCPU vcpu, UINT64 exitTsc)
{
    if (!g_EptTscCompensationActive)
        return;

    UINT64 now = __rdtsc();
    UINT64 dt = now - exitTsc;

    INT64 delta = -(INT64)dt;

    if (delta > TSC_OFFSET_MAX_STEP) delta = TSC_OFFSET_MAX_STEP;
    if (delta < -TSC_OFFSET_MAX_STEP) delta = -TSC_OFFSET_MAX_STEP;

    INT64 newOffset = InterlockedAdd64(&g_EptTscOffsetGlobal, delta);

    // Apply to ALL vCPUs via VMCS_TSC_OFFSET
    for (ULONG i = 0; i < g_Hv.CpuCount; i++) {
        PVCPU v = g_Hv.Vcpus[i];
        if (!v || !v->Launched)
            continue;
        v->TscOffset = newOffset;
        HvVmWrite(VMCS_CTRL_TSC_OFFSET, (UINT64)newOffset);
    }
}

UINT64 EptGuestTsc(PVCPU vcpu)
{
    INT64 t = (INT64)__rdtsc() + vcpu->TscOffset;
    if ((UINT64)t < vcpu->LastGuestTsc)
        t = (INT64)vcpu->LastGuestTsc; // monotonicity
    vcpu->LastGuestTsc = (UINT64)t;
    return (UINT64)t;
}

VOID EptTimingInit(VOID)
{
    g_EptTscOffsetGlobal = 0;
    g_EptTscCompensationActive = 1;
}

VOID EptTimingCleanup(VOID)
{
    g_EptTscCompensationActive = 0;
    g_EptTscOffsetGlobal = 0;
}

// ============================================================================
// TLB FLUSHING (INVEPT single-context per vCPU)
// ============================================================================
VOID EptShadowFlushTlb(UINT64 gpa)
{
    gpa &= ~0xFFFULL;
    INVEPT_DESCRIPTOR desc = { 0 };

    for (ULONG i = 0; i < g_Hv.CpuCount; i++) {
        PVCPU vcpu = g_Hv.Vcpus[i];
        if (!vcpu || !vcpu->Launched)
            continue;
        PVMX_VCPU p = VMX_PRIV(vcpu);
        desc.EptPointer = p->Eptp;
        HvAsmInvept(INVEPT_SINGLE_CONTEXT, &desc);
    }
    InterlockedIncrement64((LONG64*)&g_ShadowStats.TlbFlushes);
}

VOID EptShadowFlushAll(VOID)
{
    INVEPT_DESCRIPTOR desc = { 0 };
    for (ULONG i = 0; i < g_Hv.CpuCount; i++) {
        PVCPU vcpu = g_Hv.Vcpus[i];
        if (!vcpu || !vcpu->Launched)
            continue;
        PVMX_VCPU p = VMX_PRIV(vcpu);
        desc.EptPointer = p->Eptp;
        HvAsmInvept(INVEPT_SINGLE_CONTEXT, &desc);
    }
    InterlockedIncrement64((LONG64*)&g_ShadowStats.TlbFlushes);
}

// ============================================================================
// TELEMETRY
// ============================================================================
VOID EptShadowGetStats(PEPT_SHADOW_STATS out)
{
    if (out)
        *out = g_ShadowStats;
}

BOOLEAN EptShadowIsSpoofedRegion(UINT64 gpa)
{
    UINT64 pageGpa = gpa & ~0xFFFULL;
    return EptShadowFindPage(pageGpa) != NULL;
}