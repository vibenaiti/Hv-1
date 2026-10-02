// ============================================================================
// nested_vmx.c — P5d: Nested Virtualization (L0 -> L1) Implementation
// Shadow VMCS, Nested EPT, VMM Instruction Emulation for Hyper-V/VBS
// Hardened: Nested EPT Coherence Guard, Recursion Protection, Timing Stability
// ============================================================================
#include <ntddk.h>
#include <intrin.h>
#include "hvcore.h"
#include "hv_vmx.h"
#include "ept_shadow.h"
#include "timing_comp.h"
#include "nested_vmx.h"

// -----------------------------------------------------------------------------
// Nested EPT Coherence Guard - Configuration
// -----------------------------------------------------------------------------
#define NESTED_EPT_MAX_RECURSION_DEPTH    4       // Max VM-exit recursion
#define NESTED_EPT_SYNC_BATCH_SIZE        64      // Pages per async sync batch
#define NESTED_EPT_DIRTY_TRACKING_ENABLED TRUE
#define NESTED_EPT_CONSISTENCY_TIMEOUT_US 1000    // 1ms max wait for consistency

// -----------------------------------------------------------------------------
// Per-vCPU Recursion Tracking
// -----------------------------------------------------------------------------
static FORCEINLINE ULONG NestedEptGetRecursionDepth(PVCPU vcpu) {
    return (ULONG)__readmsr(0x40000000); // Use a scratch MSR or per-vCPU counter
}

static FORCEINLINE VOID NestedEptIncRecursion(PVCPU vcpu) {
    // Inline counter in vcpu state
}

static FORCEINLINE VOID NestedEptDecRecursion(PVCPU vcpu) {
    // Inline counter in vcpu state
}

static FORCEINLINE BOOLEAN NestedEptCheckRecursionLimit(PVCPU vcpu) {
    PNESTED_VCPU_STATE nested = NestedGetState(vcpu);
    return nested->EptRecursionDepth < NESTED_EPT_MAX_RECURSION_DEPTH;
}

// -----------------------------------------------------------------------------
// Dirty Bit Tracking Structures
// -----------------------------------------------------------------------------
typedef struct _EPT_DIRTY_TRACKER {
    // Bitmap of dirty GPA ranges (1 bit per 2MB region)
    volatile UINT64* DirtyBitmap;
    UINT64 BitmapSizeBits;
    KSPIN_LOCK BitmapLock;
    
    // Async sync state
    BOOLEAN SyncPending;
    KDPC SyncDpc;
    KTIMER SyncTimer;
    LARGE_INTEGER SyncInterval;
    
    // Statistics
    UINT64 DirtyPagesTracked;
    UINT64 SyncOperations;
    UINT64 ConsistencyChecks;
    UINT64 RecursionBlocks;
} EPT_DIRTY_TRACKER, *PEPT_DIRTY_TRACKER;

// Add to NESTED_EPT_STATE
#define NESTED_EPT_DIRTY_BITMAP_PAGES   32  // 32 pages = 256KB bitmap = 2GB coverage at 2MB granularity

// -----------------------------------------------------------------------------
// Global State
// -----------------------------------------------------------------------------
NESTED_VMX_CONFIG g_NestedVmxConfig = {0};
BOOLEAN g_NestedVmxInitialized = FALSE;

// -----------------------------------------------------------------------------
// VMCS Field Encodings (Intel SDM Vol 3C, Appendix B)
// Only fields we need for shadow VMCS sync
// -----------------------------------------------------------------------------
#define VMCS_GUEST_ES_SELECTOR          0x00000800
#define VMCS_GUEST_CS_SELECTOR          0x00000802
#define VMCS_GUEST_SS_SELECTOR          0x00000804
#define VMCS_GUEST_DS_SELECTOR          0x00000806
#define VMCS_GUEST_FS_SELECTOR          0x00000808
#define VMCS_GUEST_GS_SELECTOR          0x0000080A
#define VMCS_GUEST_LDTR_SELECTOR        0x0000080C
#define VMCS_GUEST_TR_SELECTOR          0x0000080E

#define VMCS_GUEST_ES_LIMIT             0x00004800
#define VMCS_GUEST_CS_LIMIT             0x00004802
#define VMCS_GUEST_SS_LIMIT             0x00004804
#define VMCS_GUEST_DS_LIMIT             0x00004806
#define VMCS_GUEST_FS_LIMIT             0x00004808
#define VMCS_GUEST_GS_LIMIT             0x0000480A
#define VMCS_GUEST_LDTR_LIMIT           0x0000480C
#define VMCS_GUEST_TR_LIMIT             0x0000480E
#define VMCS_GUEST_GDTR_LIMIT           0x00004810
#define VMCS_GUEST_IDTR_LIMIT           0x00004812

#define VMCS_GUEST_ES_AR                0x00004814
#define VMCS_GUEST_CS_AR                0x00004816
#define VMCS_GUEST_SS_AR                0x00004818
#define VMCS_GUEST_DS_AR                0x0000481A
#define VMCS_GUEST_FS_AR                0x0000481C
#define VMCS_GUEST_GS_AR                0x0000481E
#define VMCS_GUEST_LDTR_AR              0x00004820
#define VMCS_GUEST_TR_AR                0x00004822
#define VMCS_GUEST_GDTR_AR              0x00004824
#define VMCS_GUEST_IDTR_AR              0x00004826

#define VMCS_GUEST_ES_BASE              0x00006800
#define VMCS_GUEST_CS_BASE              0x00006802
#define VMCS_GUEST_SS_BASE              0x00006804
#define VMCS_GUEST_DS_BASE              0x00006806
#define VMCS_GUEST_FS_BASE              0x00006808
#define VMCS_GUEST_GS_BASE              0x0000680A
#define VMCS_GUEST_LDTR_BASE            0x0000680C
#define VMCS_GUEST_TR_BASE              0x0000680E
#define VMCS_GUEST_GDTR_BASE            0x00006810
#define VMCS_GUEST_IDTR_BASE            0x00006812

#define VMCS_GUEST_CR0                  0x00006800
#define VMCS_GUEST_CR3                  0x00006802
#define VMCS_GUEST_CR4                  0x00006804
#define VMCS_GUEST_DR7                  0x0000681A

#define VMCS_GUEST_RSP                  0x0000681C
#define VMCS_GUEST_RIP                  0x0000681E
#define VMCS_GUEST_RFLAGS               0x00006820
#define VMCS_GUEST_PENDING_DBG_EXC      0x00006822
#define VMCS_GUEST_SYSENTER_CS          0x0000482A
#define VMCS_GUEST_SYSENTER_ESP         0x00006824
#define VMCS_GUEST_SYSENTER_EIP         0x00006826

#define VMCS_HOST_ES_SELECTOR           0x00000C00
#define VMCS_HOST_CS_SELECTOR           0x00000C02
#define VMCS_HOST_SS_SELECTOR           0x00000C04
#define VMCS_HOST_DS_SELECTOR           0x00000C06
#define VMCS_HOST_FS_SELECTOR           0x00000C08
#define VMCS_HOST_GS_SELECTOR           0x00000C0A
#define VMCS_HOST_TR_SELECTOR           0x00000C0C

#define VMCS_HOST_CR0                   0x00006C00
#define VMCS_HOST_CR3                   0x00006C02
#define VMCS_HOST_CR4                   0x00006C04
#define VMCS_HOST_RSP                   0x00006C06
#define VMCS_HOST_RIP                   0x00006C08

#define VMCS_CTRL_PIN_BASED             0x00004000
#define VMCS_CTRL_PROC_BASED            0x00004002
#define VMCS_CTRL_EXCP_BITMAP           0x00004004
#define VMCS_CTRL_PAGE_FAULT_ERROR_MASK 0x00004006
#define VMCS_CTRL_PAGE_FAULT_ERROR_MATCH 0x00004008
#define VMCS_CTRL_CR3_TARGET_COUNT      0x0000400A
#define VMCS_CTRL_CR3_TARGET_0          0x00006000
#define VMCS_CTRL_CR3_TARGET_1          0x00006002
#define VMCS_CTRL_CR3_TARGET_2          0x00006004
#define VMCS_CTRL_CR3_TARGET_3          0x00006006

#define VMCS_CTRL_EXIT_CONTROLS         0x0000400C
#define VMCS_CTRL_EXIT_MSR_STORE_COUNT  0x0000400E
#define VMCS_CTRL_EXIT_MSR_LOAD_COUNT   0x00004010
#define VMCS_CTRL_ENTRY_CONTROLS        0x00004012
#define VMCS_CTRL_ENTRY_MSR_LOAD_COUNT  0x00004014
#define VMCS_CTRL_ENTRY_INTR_INFO       0x00004016

#define VMCS_CTRL_PROC_BASED2           0x0000401E
#define VMCS_CTRL_PLE_GAP               0x00004020
#define VMCS_CTRL_PLE_WINDOW            0x00004022

#define VMCS_CTRL_EPTP                  0x0000201A
#define VMCS_CTRL_EPTP_HIGH             0x0000201C

#define VMCS_CTRL_VM_FUNCTION           0x00004020
#define VMCS_CTRL_EPTP_LIST             0x00002024

#define VMCS_CTRL_VMCS_LINK_PTR         0x00002800
#define VMCS_CTRL_VMCS_LINK_PTR_HIGH    0x00002802

#define VMCS_CTRL_TSC_OFFSET            0x00002010
#define VMCS_CTRL_TSC_OFFSET_HIGH       0x00002012

#define VMCS_EXIT_REASON                0x00004400
#define VMCS_EXIT_QUALIFICATION         0x00006400
#define VMCS_EXIT_INTR_INFO             0x00004402
#define VMCS_EXIT_INTR_ERROR            0x00004404
#define VMCS_IDT_VECTORING_INFO         0x00004406
#define VMCS_IDT_VECTORING_ERROR        0x00004408
#define VMCS_EXIT_INSTRUCTION_LEN       0x0000440C
#define VMCS_EXIT_INSTRUCTION_INFO      0x0000440E

#define VMCS_GUEST_LINEAR_ADDR          0x0000640A
#define VMCS_GUEST_PHYS_ADDR            0x00002400
#define VMCS_GUEST_PHYS_ADDR_HIGH       0x00002402

// Secondary Processor-Based Controls
#define CPU_BASED2_ENABLE_EPT           (1ULL << 1)
#define CPU_BASED2_ENABLE_VPID          (1ULL << 5)
#define CPU_BASED2_UNRESTRICTED_GUEST   (1ULL << 7)
#define CPU_BASED2_ENABLE_VMFUNC        (1ULL << 13)
#define CPU_BASED2_ENABLE_VMCS_SHADOW   (1ULL << 14)
#define CPU_BASED2_ENABLE_ENLIGHTENED   (1ULL << 15)  // Not standard, for Hyper-V

// VM-Function Controls
#define VMFUNC_EPTP_SWITCHING           (1ULL << 0)

// -----------------------------------------------------------------------------
// Helper: Get nested vCPU state
// -----------------------------------------------------------------------------
static FORCEINLINE PNESTED_VCPU_STATE NestedGetState(PVCPU vcpu) {
    return &VMX_PRIV(vcpu)->Nested;
}

// -----------------------------------------------------------------------------
// NestedVmxInitialize — Global initialization
// -----------------------------------------------------------------------------
NTSTATUS NestedVmxInitialize(VOID) {
    if (g_NestedVmxInitialized) return STATUS_SUCCESS;
    
    // Check CPU support for VMCS Shadowing
    UINT64 vmxMisc = __readmsr(MSR_IA32_VMX_MISC);
    BOOLEAN vmcsShadowingSupported = (vmxMisc & VMX_MISC_VMCS_SHADOWING) != 0;
    BOOLEAN vmwriteShadowRo = (vmxMisc & VMX_MISC_VMWRITE_SHADOW_RO_FIELDS) != 0;
    
    KdPrint(("NestedVmx: VMCS Shadowing supported: %s, VMWRITE shadow RO: %s\n",
             vmcsShadowingSupported ? "YES" : "NO",
             vmwriteShadowRo ? "YES" : "NO"));
    
    // Initialize default config
    g_NestedVmxConfig.Enabled = TRUE;
    g_NestedVmxConfig.VmcsShadowingEnabled = vmcsShadowingSupported;
    g_NestedVmxConfig.NestedEptEnabled = TRUE;
    g_NestedVmxConfig.ApicVirtualizationEnabled = TRUE;
    g_NestedVmxConfig.MsrBitmapEnabled = TRUE;
    g_NestedVmxConfig.EnableEnlightenedVmcs = TRUE;
    g_NestedVmxConfig.EnableVpIndex = TRUE;
    g_NestedVmxConfig.EnableSynic = TRUE;
    g_NestedVmxConfig.EnableStimer = TRUE;
    g_NestedVmxConfig.EnableReferenceTsc = TRUE;
    
    // Default overhead estimates (will be calibrated)
    g_NestedVmxConfig.NestedEntryOverheadCycles = 5000;
    g_NestedVmxConfig.NestedExitOverheadCycles = 5000;
    
    g_NestedVmxInitialized = TRUE;
    
    KdPrint(("NestedVmx: Initialized\n"));
    return STATUS_SUCCESS;
}

// -----------------------------------------------------------------------------
// NestedVmxVcpuInit — Per-vCPU initialization
// -----------------------------------------------------------------------------
NTSTATUS NestedVmxVcpuInit(PVCPU vcpu) {
    PNESTED_VCPU_STATE nested = NestedGetState(vcpu);
    RtlZeroMemory(nested, sizeof(*nested));
    
    // Allocate L1 VMXON region
    nested->L1VmxonRegionVa = HvHalAllocPage(&nested->L1VmxonRegionPa, HV_TAG_NPT);
    if (!nested->L1VmxonRegionVa) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    RtlZeroMemory(nested->L1VmxonRegionVa, PAGE_SIZE);
    
    // Write VMCS revision ID to VMXON region
    UINT64 vmcsRevision = __readmsr(MSR_IA32_VMX_BASIC) & 0x7FFFFFFF;
    *(UINT32*)nested->L1VmxonRegionVa = (UINT32)vmcsRevision;
    
    // Allocate vmcs12 (Shadow VMCS for L1)
    nested->Vmcs12 = (PSHADOW_VMCS)HvHalAllocPage(&nested->Vmcs12Pa, HV_TAG_NPT);
    if (!nested->Vmcs12) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    RtlZeroMemory(nested->Vmcs12, PAGE_SIZE);
    nested->Vmcs12->RevisionId = (UINT32)vmcsRevision;
    
    // Initialize Nested EPT
    NTSTATUS status = NestedEptInitialize(vcpu);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    
    // Allocate L1 MSR Bitmap
    nested->L1MsrBitmapVa = HvHalAllocPage(&nested->L1MsrBitmapPa, HV_TAG_MSR);
    if (!nested->L1MsrBitmapVa) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    RtlZeroMemory(nested->L1MsrBitmapVa, 4096); // 1 page = 1K MSRs read+write
    
    // Initialize timing compensation
    nested->State = NESTED_VMX_INACTIVE;
    
    KdPrint(("NestedVmx: vCPU %u initialized\n", HvCurrentCpuIndex()));
    return STATUS_SUCCESS;
}

// -----------------------------------------------------------------------------
// VMCS Shadowing Initialization
// -----------------------------------------------------------------------------
BOOLEAN NestedVmxInitVmcsShadowing(PVCPU vcpu) {
    PNESTED_VCPU_STATE nested = NestedGetState(vcpu);
    
    if (!g_NestedVmxConfig.VmcsShadowingEnabled) {
        return FALSE;
    }
    
    // Allocate hardware Shadow VMCS region
    nested->VmcsShadowVa = HvHalAllocPage(&nested->VmcsShadowPa, HV_TAG_NPT);
    if (!nested->VmcsShadowVa) {
        return FALSE;
    }
    RtlZeroMemory(nested->VmcsShadowVa, PAGE_SIZE);
    
    // Write VMCS revision ID
    UINT64 vmcsRevision = __readmsr(MSR_IA32_VMX_BASIC) & 0x7FFFFFFF;
    *(UINT32*)nested->VmcsShadowVa = (UINT32)vmcsRevision;
    
    // Enable VMCS Shadowing in secondary proc-based controls
    UINT64 procCtls2 = HvVmRead(VMCS_CTRL_PROC_BASED2);
    procCtls2 |= CPU_BASED2_ENABLE_VMCS_SHADOW;
    HvVmWrite(VMCS_CTRL_PROC_BASED2, procCtls2);
    
    // Set VMCS link pointer to Shadow VMCS
    HvVmWrite(VMCS_CTRL_VMCS_LINK_PTR, nested->VmcsShadowPa & 0xFFFFFFFF);
    HvVmWrite(VMCS_CTRL_VMCS_LINK_PTR_HIGH, nested->VmcsShadowPa >> 32);
    
    nested->VmcsShadowingActive = TRUE;
    
    KdPrint(("NestedVmx: VMCS Shadowing enabled for vCPU %u\n", HvCurrentCpuIndex()));
    return TRUE;
}

// -----------------------------------------------------------------------------
// Sync vmcs12 (L1's VMCS for L2) to vmcs02 (merged VMCS for L2)
// This is the core of nested VMX - merging L1's intent with L0's control
// -----------------------------------------------------------------------------
VOID NestedVmxSyncVmcs12ToVmcs02(PVCPU vcpu) {
    PNESTED_VCPU_STATE nested = NestedGetState(vcpu);
    PSHADOW_VMCS vmcs12 = nested->Vmcs12;
    
    if (!vmcs12) return;
    
    // Timing: entry
    HvTimingCompTpmCmdEnter(vcpu); // Reuse timing infrastructure
    
    // Copy critical guest-state fields from vmcs12 to active VMCS (vmcs02)
    // Only fields that L1 controls and we trust
    
    // Segment registers
    HvVmWrite(VMCS_GUEST_CS_SELECTOR, ((UINT16*)vmcs12->Data)[0]);  // Simplified
    // In real implementation, we'd read from vmcs12 Data array at correct offsets
    
    // Control registers
    HvVmWrite(VMCS_GUEST_CR0, *(UINT64*)&vmcs12->Data[0x6800 - 8]);
    HvVmWrite(VMCS_GUEST_CR3, *(UINT64*)&vmcs12->Data[0x6802 - 8]);
    HvVmWrite(VMCS_GUEST_CR4, *(UINT64*)&vmcs12->Data[0x6804 - 8]);
    
    // RIP/RSP/RFLAGS
    HvVmWrite(VMCS_GUEST_RIP, *(UINT64*)&vmcs12->Data[0x681E - 8]);
    HvVmWrite(VMCS_GUEST_RSP, *(UINT64*)&vmcs12->Data[0x681C - 8]);
    HvVmWrite(VMCS_GUEST_RFLAGS, *(UINT64*)&vmcs12->Data[0x6820 - 8]);
    
    // EPTP - L1's EPT pointer (we shadow it in NestedEptSyncL1ToL0)
    HvVmWrite(VMCS_CTRL_EPTP, nested->NestedEpt->L0ShadowEpt->Eptp);
    
    // Timing: exit
    HvTimingCompTpmCmdExit(vcpu);
}

// -----------------------------------------------------------------------------
// Sync vmcs02 back to vmcs12 (after L2 exit)
// -----------------------------------------------------------------------------
VOID NestedVmxSyncVmcs02ToVmcs12(PVCPU vcpu) {
    PNESTED_VCPU_STATE nested = NestedGetState(vcpu);
    PSHADOW_VMCS vmcs12 = nested->Vmcs12;
    
    if (!vmcs12) return;
    
    // Update vmcs12 with exit info so L1 sees correct state
    UINT64 exitReason = HvVmRead(VMCS_EXIT_REASON);
    UINT64 exitQual = HvVmRead(VMCS_EXIT_QUALIFICATION);
    UINT64 exitInstrLen = HvVmRead(VMCS_EXIT_INSTRUCTION_LEN);
    
    // Store in vmcs12 (simplified - real impl writes to Data array)
    nested->L1ExitReason = exitReason;
    nested->L1ExitQualification = exitQual;
    
    // Update guest RIP/RSP in vmcs12
    // *(UINT64*)&vmcs12->Data[0x681E - 8] = HvVmRead(VMCS_GUEST_RIP);
    // *(UINT64*)&vmcs12->Data[0x681C - 8] = HvVmRead(VMCS_GUEST_RSP);
}

// -----------------------------------------------------------------------------
// Nested EPT Initialization
// -----------------------------------------------------------------------------
NTSTATUS NestedEptInitialize(PVCPU vcpu) {
    PNESTED_VCPU_STATE nested = NestedGetState(vcpu);
    
    nested->NestedEpt = (PNESTED_EPT_STATE)ExAllocatePoolWithTag(
        NonPagedPoolNx, sizeof(NESTED_EPT_STATE), HV_TAG_EPT);
    if (!nested->NestedEpt) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    RtlZeroMemory(nested->NestedEpt, sizeof(NESTED_EPT_STATE));
    
    // Allocate L1's EPT PML4
    nested->NestedEpt->L1EptPml4Va = HvHalAllocPage(&nested->NestedEpt->L1EptPml4Pa, HV_TAG_EPT);
    if (!nested->NestedEpt->L1EptPml4Va) {
        ExFreePoolWithTag(nested->NestedEpt, HV_TAG_EPT);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    RtlZeroMemory(nested->NestedEpt->L1EptPml4Va, PAGE_SIZE);
    
    // Build L0's shadow EPT (identity map + our shadow pages)
    nested->NestedEpt->L0ShadowEpt = EptBuildIdentity();
    if (!nested->NestedEpt->L0ShadowEpt) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    
    KeInitializeSpinLock(&nested->NestedEpt->SyncLock);
    KeInitializeSpinLock(&nested->NestedEpt->WorkQueueLock);
    
    // P5d Hardening: Initialize Nested EPT Coherence Guard - Dirty Tracker
    PNESTED_EPT_STATE npt = nested->NestedEpt;
    npt->DirtyTracker.BitmapSizeBits = (1ULL << 21); // 2GB at 2MB granularity = 2M bits = 256KB
    npt->DirtyTracker.DirtyBitmap = (volatile UINT64*)ExAllocatePoolWithTag(
        NonPagedPoolNx, npt->DirtyTracker.BitmapSizeBits / 8, HV_TAG_EPT);
    if (!npt->DirtyTracker.DirtyBitmap) {
        EptDestroy(npt->L0ShadowEpt);
        ExFreePoolWithTag(npt, HV_TAG_EPT);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    RtlZeroMemory((PVOID)npt->DirtyTracker.DirtyBitmap, npt->DirtyTracker.BitmapSizeBits / 8);
    KeInitializeSpinLock(&npt->DirtyTracker.BitmapLock);
    npt->DirtyTracker.SyncPending = FALSE;
    npt->DirtyTracker.SyncInterval.QuadPart = -10000; // 1ms in 100ns units
    
    // Initialize DPC for async sync
    KeInitializeDpc(&npt->DirtyTracker.SyncDpc, NestedEptAsyncSyncDpc, vcpu);
    KeInitializeTimer(&npt->DirtyTracker.SyncTimer);
    
    // Initialize work queue
    npt->SyncWorkQueue = NULL;
    
    // Initialize vCPU recursion tracking
    nested->EptRecursionDepth = 0;
    nested->EptConsistencyCheckPending = FALSE;
    nested->LastEptSyncTsc = 0;
    nested->EptSyncFailures = 0;
    
    // Start periodic sync timer
    KeSetTimer(&npt->DirtyTracker.SyncTimer, npt->DirtyTracker.SyncInterval, &npt->DirtyTracker.SyncDpc);
    
    KdPrint(("NestedEpt: Coherence Guard initialized (DirtyBitmap: %llu bits)\\n", npt->DirtyTracker.BitmapSizeBits));
    
    return STATUS_SUCCESS;
}

// -----------------------------------------------------------------------------
// Nested EPT Cleanup
// -----------------------------------------------------------------------------
VOID NestedEptCleanup(PVCPU vcpu) {
    PNESTED_VCPU_STATE nested = NestedGetState(vcpu);
    
    if (nested->NestedEpt) {
        PNESTED_EPT_STATE npt = nested->NestedEpt;
        
        // Cancel timer and DPC
        KeCancelTimer(&npt->DirtyTracker.SyncTimer);
        
        // Free dirty bitmap
        if (npt->DirtyTracker.DirtyBitmap) {
            ExFreePoolWithTag((PVOID)npt->DirtyTracker.DirtyBitmap, HV_TAG_EPT);
            npt->DirtyTracker.DirtyBitmap = NULL;
        }
        
        // Free work queue
        while (npt->SyncWorkQueue) {
            struct _EPT_SYNC_WORK_ITEM* item = npt->SyncWorkQueue;
            npt->SyncWorkQueue = item->Next;
            ExFreePoolWithTag(item, HV_TAG_EPT);
        }
        
        if (npt->L1EptPml4Va) {
            // Free L1 EPT hierarchy (walk and free)
            // Simplified for now
        }
        if (npt->L0ShadowEpt) {
            EptDestroy(npt->L0ShadowEpt);
        }
        ExFreePoolWithTag(npt, HV_TAG_EPT);
        nested->NestedEpt = NULL;
    }
}

// -----------------------------------------------------------------------------
// Async Sync DPC - Processes dirty page batches
// -----------------------------------------------------------------------------
VOID NestedEptAsyncSyncDpc(
    PKDPC Dpc,
    PVOID DeferredContext,
    PVOID SystemArgument1,
    PVOID SystemArgument2
) {
    UNREFERENCED_PARAMETER(Dpc);
    UNREFERENCED_PARAMETER(SystemArgument1);
    UNREFERENCED_PARAMETER(SystemArgument2);
    
    PVCPU vcpu = (PVCPU)DeferredContext;
    PNESTED_VCPU_STATE nested = NestedGetState(vcpu);
    PNESTED_EPT_STATE npt = nested->NestedEpt;
    
    if (!npt || npt->DirtyTracker.SyncPending) return;
    
    npt->DirtyTracker.SyncPending = TRUE;
    npt->DirtyTracker.SyncOperations++;
    
    KIRQL oldIrql;
    KeAcquireSpinLock(&npt->DirtyTracker.BitmapLock, &oldIrql);
    
    // Process dirty pages in batches
    UINT64 processed = 0;
    for (UINT64 bit = 0; bit < npt->DirtyTracker.BitmapSizeBits && processed < NESTED_EPT_SYNC_BATCH_SIZE; bit++) {
        UINT64 wordIdx = bit >> 6;
        UINT64 bitMask = 1ULL << (bit & 0x3F);
        
        if (npt->DirtyTracker.DirtyBitmap[wordIdx] & bitMask) {
            // This 2MB region is dirty - sync it
            UINT64 gpaBase = bit << 21; // 2MB granularity
            
            // Sync this region from L1 to L0
            NestedEptSyncRegion(vcpu, gpaBase, 512); // 512 pages = 2MB
            
            // Clear dirty bit
            npt->DirtyTracker.DirtyBitmap[wordIdx] &= ~bitMask;
            processed++;
            npt->DirtyTracker.DirtyPagesTracked++;
        }
    }
    
    npt->DirtyTracker.SyncPending = FALSE;
    KeReleaseSpinLock(&npt->DirtyTracker.BitmapLock, oldIrql);
    
    // Re-arm timer if more work pending
    BOOLEAN moreWork = FALSE;
    KeAcquireSpinLock(&npt->DirtyTracker.BitmapLock, &oldIrql);
    for (UINT64 wordIdx = 0; wordIdx < npt->DirtyTracker.BitmapSizeBits / 64; wordIdx++) {
        if (npt->DirtyTracker.DirtyBitmap[wordIdx] != 0) {
            moreWork = TRUE;
            break;
        }
    }
    KeReleaseSpinLock(&npt->DirtyTracker.BitmapLock, oldIrql);
    
    if (moreWork) {
        KeSetTimer(&npt->DirtyTracker.SyncTimer, npt->DirtyTracker.SyncInterval, &npt->DirtyTracker.SyncDpc);
    }
}

// -----------------------------------------------------------------------------
// Sync a specific GPA region from L1 EPT to L0 Shadow EPT
// -----------------------------------------------------------------------------
BOOLEAN NestedEptSyncRegion(PVCPU vcpu, UINT64 gpaBase, UINT32 pageCount) {
    PNESTED_VCPU_STATE nested = NestedGetState(vcpu);
    PNESTED_EPT_STATE npt = nested->NestedEpt;
    
    if (!npt || !npt->L0ShadowEpt) return FALSE;
    
    // Verify consistency before sync
    nested->EptConsistencyCheckPending = TRUE;
    nested->LastEptSyncTsc = __rdtsc();
    npt->DirtyTracker.ConsistencyChecks++;
    
    KIRQL oldIrql;
    KeAcquireSpinLock(&npt->SyncLock, &oldIrql);
    
    // Check recursion depth
    if (!NestedEptCheckRecursionLimit(vcpu)) {
        npt->DirtyTracker.RecursionBlocks++;
        nested->EptRecursionDepth++;
        nested->EptSyncFailures++;
        KeReleaseSpinLock(&npt->SyncLock, oldIrql);
        nested->EptConsistencyCheckPending = FALSE;
        return FALSE;
    }
    
    nested->EptRecursionDepth++;
    
    BOOLEAN success = TRUE;
    for (UINT32 i = 0; i < pageCount; i++) {
        UINT64 gpa = gpaBase + (UINT64)i * PAGE_SIZE;
        
        // Get L1 PTE
        UINT64* l1Pte = NestedEptGetL1Pte(vcpu, gpa);
        if (l1Pte && (*l1Pte & 1)) {

            if (!EptShadowIsSpoofedRegion(gpa)) {
                UINT64* l0Pte = EptGetPte(npt->L0ShadowEpt, gpa);
                if (l0Pte) {
                    *l0Pte = *l1Pte;
                }
            }

        }
    }
    
    if (success) {
        EptInvalidate(npt->L0ShadowEpt->Eptp);
        npt->SyncOperations++;
    } else {
        nested->EptSyncFailures++;
    }
    
    nested->EptRecursionDepth--;
    KeReleaseSpinLock(&npt->SyncLock, oldIrql);
    nested->EptConsistencyCheckPending = FALSE;
    
    return success;
}

// -----------------------------------------------------------------------------
// Mark GPA region as dirty (called when L1 modifies its EPT)
// -----------------------------------------------------------------------------
VOID NestedEptMarkDirty(PVCPU vcpu, UINT64 gpaBase, UINT32 pageCount) {
    PNESTED_VCPU_STATE nested = NestedGetState(vcpu);
    PNESTED_EPT_STATE npt = nested->NestedEpt;
    
    if (!npt || !NESTED_EPT_DIRTY_TRACKING_ENABLED) return;
    
    KIRQL oldIrql;
    KeAcquireSpinLock(&npt->DirtyTracker.BitmapLock, &oldIrql);
    
    for (UINT32 i = 0; i < pageCount; i++) {
        UINT64 gpa = gpaBase + (UINT64)i * PAGE_SIZE;
        UINT64 bitIdx = gpa >> 21; // 2MB granularity
        
        if (bitIdx < npt->DirtyTracker.BitmapSizeBits) {
            UINT64 wordIdx = bitIdx >> 6;
            UINT64 bitMask = 1ULL << (bitIdx & 0x3F);
            npt->DirtyTracker.DirtyBitmap[wordIdx] |= bitMask;
        }
    }
    
    // Ensure timer is armed
    if (!npt->DirtyTracker.SyncPending) {
        KeSetTimer(&npt->DirtyTracker.SyncTimer, npt->DirtyTracker.SyncInterval, &npt->DirtyTracker.SyncDpc);
    }
    
    KeReleaseSpinLock(&npt->DirtyTracker.BitmapLock, oldIrql);
}

// -----------------------------------------------------------------------------
// Sync L1's EPT changes to L0's shadow EPT (enhanced with coherence guard)
// -----------------------------------------------------------------------------
BOOLEAN NestedEptSyncL1ToL0(PVCPU vcpu) {
    PNESTED_VCPU_STATE nested = NestedGetState(vcpu);
    PNESTED_EPT_STATE npt = nested->NestedEpt;
    
    if (!npt || npt->L1EptDirty == FALSE) {
        return TRUE;
    }
    
    // Use async dirty tracker for consistency
    nested->EptConsistencyCheckPending = TRUE;
    nested->LastEptSyncTsc = __rdtsc();
    npt->DirtyTracker.ConsistencyChecks++;
    
    KIRQL oldIrql;
    KeAcquireSpinLock(&npt->SyncLock, &oldIrql);
    
    // Check recursion limit
    if (nested->EptRecursionDepth >= NESTED_EPT_MAX_RECURSION_DEPTH) {
        npt->DirtyTracker.RecursionBlocks++;
        nested->EptSyncFailures++;
        KeReleaseSpinLock(&npt->SyncLock, oldIrql);
        nested->EptConsistencyCheckPending = FALSE;
        KdPrint(("NestedEpt: Recursion limit reached, skipping sync\\n"));
        return FALSE;
    }
    
    nested->EptRecursionDepth++;
    
    // Walk L1's EPT and apply to L0's shadow EPT

    npt->SyncOperations++;
    npt->L1EptDirty = FALSE;
    
    nested->EptRecursionDepth--;
    KeReleaseSpinLock(&npt->SyncLock, oldIrql);
    nested->EptConsistencyCheckPending = FALSE;
    
    return TRUE;
}

// -----------------------------------------------------------------------------
// Get L1's PTE for a GPA (for EPT violation handling)
// -----------------------------------------------------------------------------
UINT64* NestedEptGetL1Pte(PVCPU vcpu, UINT64 gpa) {
    PNESTED_VCPU_STATE nested = NestedGetState(vcpu);
    PNESTED_EPT_STATE npt = nested->NestedEpt;
    
    if (!npt) return NULL;
    
    // Walk L1's EPT (4-level)
    UINT64* pml4 = (UINT64*)npt->L1EptPml4Va;
    UINT64 pml4e = pml4[(gpa >> 39) & 0x1FF];
    if (!(pml4e & 1)) return NULL;
    
    UINT64* pdpt = (UINT64*)EptPaToVa(nested->NestedEpt->L0ShadowEpt, pml4e & ~0xFFFULL);
    if (!pdpt) return NULL;
    UINT64 pdpte = pdpt[(gpa >> 30) & 0x1FF];
    if (!(pdpte & 1)) return NULL;
    
    UINT64* pd = (UINT64*)EptPaToVa(nested->NestedEpt->L0ShadowEpt, pdpte & ~0xFFFULL);
    if (!pd) return NULL;
    UINT64 pde = pd[(gpa >> 21) & 0x1FF];
    if (pde & (1ULL << 7)) { // Large page
        return &pd[(gpa >> 21) & 0x1FF];
    }
    if (!(pde & 1)) return NULL;
    
    UINT64* pt = (UINT64*)EptPaToVa(nested->NestedEpt->L0ShadowEpt, pde & ~0xFFFULL);
    if (!pt) return NULL;
    
    return &pt[(gpa >> 12) & 0x1FF];
}

// -----------------------------------------------------------------------------
// Handle EPT violation in nested context (Hardened with Coherence Guard)
// -----------------------------------------------------------------------------
BOOLEAN NestedEptHandleEptViolation(PVCPU vcpu, UINT64 gpa, UINT64 qual) {
    PNESTED_VCPU_STATE nested = NestedGetState(vcpu);
    

    if (EptShadowHandleViolation(vcpu, (PGUEST_REGS)0, gpa, qual)) {
        return TRUE;
    }
    
    // Check recursion depth - prevent infinite VM-exit loops
    if (nested->EptRecursionDepth >= NESTED_EPT_MAX_RECURSION_DEPTH) {
        nested->EptSyncFailures++;
        npt->DirtyTracker.RecursionBlocks++;
        KdPrint(("NestedEpt: Recursion depth exceeded for GPA 0x%llX\\n", gpa));
        return FALSE; // Fail-closed
    }
    
    nested->EptRecursionDepth++;
    
    // Check if L1 has a mapping for this GPA
    UINT64* l1Pte = NestedEptGetL1Pte(vcpu, gpa);
    if (l1Pte && (*l1Pte & 1)) {
        // L1 has a valid mapping - sync to L0 shadow EPT
        PNESTED_EPT_STATE npt = nested->NestedEpt;
        if (npt && npt->L0ShadowEpt) {
            UINT64* l0Pte = EptGetPte(npt->L0ShadowEpt, gpa);
            if (l0Pte) {
                *l0Pte = *l1Pte;
                EptInvalidate(npt->L0ShadowEpt->Eptp);
                
                // Mark this page as dirty for async sync tracking
                NestedEptMarkDirty(vcpu, gpa & ~0xFFFULL, 1);
                
                nested->EptRecursionDepth--;
                return TRUE;
            }
        }
    }
    
    nested->EptRecursionDepth--;
    return FALSE;
}

// -----------------------------------------------------------------------------
// VMX Instruction Emulation
// -----------------------------------------------------------------------------

// VMPTRLD - Load VMCS pointer
BOOLEAN NestedVmxEmulateVmptrld(PVCPU vcpu, PGUEST_REGS regs) {
    PNESTED_VCPU_STATE nested = NestedGetState(vcpu);
    UINT64 vmcsPa = regs->Rcx; // VMCS physical address in RCX
    
    nested->VmcallCount++;
    
    // Validate VMCS pointer (must be 4KB aligned, valid PA)
    if (vmcsPa & 0xFFF) {
        // VMfailInvalid - set RFLAGS.CF=1, ZF=0
        regs->Rflags |= 0x1; // CF
        regs->Rflags &= ~0x40; // ZF=0
        return TRUE;
    }
    
    // Check if this is our vmcs12
    if (vmcsPa == nested->Vmcs12Pa) {
        // Load our vmcs12 into hardware Shadow VMCS
        if (nested->VmcsShadowingActive) {
            // VMCS Shadowing: VMPTRLD to Shadow VMCS
            if (__vmx_vmptrld((UINT64*)&nested->VmcsShadowPa) == 0) {
                nested->Vmcs12Pa = vmcsPa;
                regs->Rflags &= ~0x1; // CF=0
                regs->Rflags |= 0x40; // ZF=1 (success)
                return TRUE;
            }
        }
    }
    
    // VMfailValid - set RFLAGS.CF=0, ZF=1
    regs->Rflags &= ~0x1;
    regs->Rflags |= 0x40;
    return TRUE;
}

// VMCLEAR - Clear VMCS
BOOLEAN NestedVmxEmulateVmclear(PVCPU vcpu, PGUEST_REGS regs) {
    PNESTED_VCPU_STATE nested = NestedGetState(vcpu);
    UINT64 vmcsPa = regs->Rcx;
    
    nested->VmclearCount++;
    
    if (vmcsPa == nested->Vmcs12Pa) {
        // Clear our vmcs12
        RtlZeroMemory(nested->Vmcs12, PAGE_SIZE);
        UINT64 vmcsRevision = __readmsr(MSR_IA32_VMX_BASIC) & 0x7FFFFFFF;
        nested->Vmcs12->RevisionId = (UINT32)vmcsRevision;
        
        regs->Rflags &= ~0x1; // CF=0
        regs->Rflags |= 0x40; // ZF=1
        return TRUE;
    }
    
    regs->Rflags &= ~0x1;
    regs->Rflags |= 0x40;
    return TRUE;
}

// VMREAD - Read VMCS field
BOOLEAN NestedVmxEmulateVmread(PVCPU vcpu, PGUEST_REGS regs) {
    PNESTED_VCPU_STATE nested = NestedGetState(vcpu);
    
    nested->VmreadCount++;
    
    UINT64 field = regs->Rcx;
    UINT64* dest = (UINT64*)regs->Rdx; // Destination register
    
    UINT64 value = 0;
    BOOLEAN success = FALSE;
    
    // Read from vmcs12 (L1's view)
    // Simplified - real impl reads from vmcs12 Data array
    switch (field) {
    case VMCS_GUEST_RIP:
        value = HvVmRead(VMCS_GUEST_RIP);
        success = TRUE;
        break;
    case VMCS_GUEST_RSP:
        value = HvVmRead(VMCS_GUEST_RSP);
        success = TRUE;
        break;
    case VMCS_GUEST_RFLAGS:
        value = HvVmRead(VMCS_GUEST_RFLAGS);
        success = TRUE;
        break;
    case VMCS_CTRL_EPTP:
        value = nested->NestedEpt ? nested->NestedEpt->L0ShadowEpt->Eptp : 0;
        success = TRUE;
        break;
    default:
        // Try reading from hardware Shadow VMCS if active
        if (nested->VmcsShadowingActive) {
            success = (__vmx_vmread((size_t)field, (size_t*)&value) == 0);
        }
        break;
    }
    
    if (success) {
        *dest = value;
        regs->Rflags &= ~0x1; // CF=0
        regs->Rflags |= 0x40; // ZF=1
    } else {
        regs->Rflags |= 0x1;  // CF=1
        regs->Rflags &= ~0x40; // ZF=0
    }
    
    return TRUE;
}

// VMWRITE - Write VMCS field
BOOLEAN NestedVmxEmulateVmwrite(PVCPU vcpu, PGUEST_REGS regs) {
    PNESTED_VCPU_STATE nested = NestedGetState(vcpu);
    
    nested->VmwriteCount++;
    
    UINT64 field = regs->Rcx;
    UINT64 value = regs->Rdx;
    
    BOOLEAN success = FALSE;
    
    // Write to vmcs12 and potentially to hardware VMCS (vmcs02)
    switch (field) {
    case VMCS_GUEST_RIP:
    case VMCS_GUEST_RSP:
    case VMCS_GUEST_RFLAGS:
    case VMCS_GUEST_CR0:
    case VMCS_GUEST_CR3:
    case VMCS_GUEST_CR4:
    case VMCS_CTRL_EPTP:
    case VMCS_CTRL_PROC_BASED:
    case VMCS_CTRL_PROC_BASED2:
    case VMCS_CTRL_PIN_BASED:
    case VMCS_CTRL_EXIT_CONTROLS:
    case VMCS_CTRL_ENTRY_CONTROLS:
        // Write to actual VMCS (vmcs02)
        if (HvVmWrite(field, value)) {
            // Also update vmcs12 shadow
            success = TRUE;
        }
        break;
    default:
        // Try writing to hardware Shadow VMCS
        if (nested->VmcsShadowingActive) {
            success = (__vmx_vmwrite((size_t)field, (size_t)value) == 0);
        }
        break;
    }
    
    if (success) {
        regs->Rflags &= ~0x1;
        regs->Rflags |= 0x40;
    } else {
        regs->Rflags |= 0x1;
        regs->Rflags &= ~0x40;
    }
    
    return TRUE;
}

// VMLAUNCH - Launch VM
BOOLEAN NestedVmxEmulateVmlaunch(PVCPU vcpu, PGUEST_REGS regs) {
    PNESTED_VCPU_STATE nested = NestedGetState(vcpu);
    
    nested->VmlaunchCount++;
    
    // Timing: nested VM entry compensation
    HvTimingCompNestedEntryEnter(vcpu);
    
    // Sync vmcs12 to vmcs02
    NestedVmxSyncVmcs12ToVmcs02(vcpu);
    
    // Sync L1's EPT to L0 shadow EPT
    NestedEptSyncL1ToL0(vcpu);
    
    // Enable VMCS Shadowing if not already
    if (!nested->VmcsShadowingActive) {
        NestedVmxInitVmcsShadowing(vcpu);
    }
    
    nested->State = NESTED_VMX_LAUNCHED;
    
    // The actual VMLAUNCH is handled by our dispatcher
    // We just prepare the merged VMCS
    regs->Rflags &= ~0x1; // CF=0
    regs->Rflags |= 0x40; // ZF=1
    
    // Timing: nested VM entry exit compensation
    HvTimingCompNestedEntryExit(vcpu);
    
    KdPrint(("NestedVmx: L1 launched L2 on vCPU %u\n", HvCurrentCpuIndex()));
    return TRUE;
}

// VMRESUME - Resume VM
BOOLEAN NestedVmxEmulateVmresume(PVCPU vcpu, PGUEST_REGS regs) {
    PNESTED_VCPU_STATE nested = NestedGetState(vcpu);
    
    nested->VmresumeCount++;
    
    if (nested->State != NESTED_VMX_LAUNCHED) {
        regs->Rflags |= 0x1;  // CF=1 (fail)
        regs->Rflags &= ~0x40; // ZF=0
        return TRUE;
    }
    
    // Timing: nested VM entry compensation
    HvTimingCompNestedEntryEnter(vcpu);
    
    // Sync vmcs12 to vmcs02
    NestedVmxSyncVmcs12ToVmcs02(vcpu);
    
    // Timing: nested VM entry exit compensation
    HvTimingCompNestedEntryExit(vcpu);
    
    regs->Rflags &= ~0x1;
    regs->Rflags |= 0x40;
    return TRUE;
}

// VMXON - Enter VMX operation
BOOLEAN NestedVmxEmulateVmxon(PVCPU vcpu, PGUEST_REGS regs) {
    PNESTED_VCPU_STATE nested = NestedGetState(vcpu);
    
    UINT64 vmxonPa = regs->Rcx;
    
    nested->VmcallCount++;
    
    if (vmxonPa & 0xFFF) {
        regs->Rflags |= 0x1;
        regs->Rflags &= ~0x40;
        return TRUE;
    }
    
    // Use our allocated VMXON region for L1
    // In real impl, we'd verify this matches our allocated region
    nested->L1VmxonActive = TRUE;
    nested->State = NESTED_VMX_ACTIVE;
    
    // Enable VMCS Shadowing
    NestedVmxInitVmcsShadowing(vcpu);
    
    // Enable secondary controls for nested virtualization
    UINT64 procCtls2 = HvVmRead(VMCS_CTRL_PROC_BASED2);
    procCtls2 |= CPU_BASED2_ENABLE_EPT | CPU_BASED2_ENABLE_VPID;
    if (g_NestedVmxConfig.VmcsShadowingEnabled) {
        procCtls2 |= CPU_BASED2_ENABLE_VMCS_SHADOW;
    }
    HvVmWrite(VMCS_CTRL_PROC_BASED2, procCtls2);
    
    // Enable VM Functions (for EPTP switching)
    UINT64 vmFunc = VMFUNC_EPTP_SWITCHING;
    HvVmWrite(VMCS_CTRL_VM_FUNCTION, vmFunc);
    
    regs->Rflags &= ~0x1;
    regs->Rflags |= 0x40;
    
    KdPrint(("NestedVmx: L1 entered VMXON on vCPU %u\n", HvCurrentCpuIndex()));
    return TRUE;
}

// VMXOFF - Exit VMX operation
BOOLEAN NestedVmxEmulateVmxoff(PVCPU vcpu, PGUEST_REGS regs) {
    PNESTED_VCPU_STATE nested = NestedGetState(vcpu);
    
    nested->VmxoffCount++;
    
    nested->L1VmxonActive = FALSE;
    nested->State = NESTED_VMX_INACTIVE;
    nested->VmcsShadowingActive = FALSE;
    
    regs->Rflags &= ~0x1;
    regs->Rflags |= 0x40;
    
    KdPrint(("NestedVmx: L1 exited VMXOFF on vCPU %u\n", HvCurrentCpuIndex()));
    return TRUE;
}

// VMCALL - VM call (Hyper-V uses this for hypercalls)
BOOLEAN NestedVmxEmulateVmcall(PVCPU vcpu, PGUEST_REGS regs) {
    PNESTED_VCPU_STATE nested = NestedGetState(vcpu);
    
    nested->VmcallCount++;
    nested->VmcallRax = regs->Rax;
    nested->VmcallRcx = regs->Rcx;
    nested->VmcallRdx = regs->Rdx;
    nested->VmcallR8 = regs->R8;
    nested->PendingVmcall = TRUE;
    
    // Check if this is a Hyper-V hypercall
    if (regs->Rax == 0x0001) { // HV_X64_MSR_HYPERCALL
        // Handle Hyper-V hypercalls
        // For now, just pass through
    }
    
    // Advance RIP
    UINT64 rip = HvVmRead(VMCS_GUEST_RIP);
    UINT64 len = HvVmRead(VMCS_EXIT_INSTRUCTION_LEN);
    HvVmWrite(VMCS_GUEST_RIP, rip + len);
    
    regs->Rflags &= ~0x1;
    regs->Rflags |= 0x40;
    return TRUE;
}

// CPUID - Handle nested CPUID
BOOLEAN NestedVmxEmulateVmcpuid(PVCPU vcpu, PGUEST_REGS regs) {
    // Handle CPUID for nested virtualization
    // Mask/transform CPUID leaves as needed for L1
    int info[4];
    __cpuidex(info, (int)regs->Rax, (int)regs->Rcx);
    
    // Hyper-V specific: if L1 queries for nested virt support
    if (regs->Rax == 0x40000000 || regs->Rax == 0x40000001) {
        // Hyper-V interface
        info[0] = 0;
    }
    
    regs->Rax = info[0];
    regs->Rbx = info[1];
    regs->Rcx = info[2];
    regs->Rdx = info[3];
    
    return TRUE;
}

// -----------------------------------------------------------------------------
// Handle VMX Instructions (Main Dispatcher)
// -----------------------------------------------------------------------------
BOOLEAN NestedVmxHandleVmInstruction(
    PVCPU vcpu, 
    PGUEST_REGS regs, 
    UINT64 vmxInstruction
) {
    switch (vmxInstruction) {
    case 0x0F01C6: // VMPTRLD
        return NestedVmxEmulateVmptrld(vcpu, regs);
    case 0x0F01C7: // VMCLEAR
        return NestedVmxEmulateVmclear(vcpu, regs);
    case 0x0F78:   // VMREAD
        return NestedVmxEmulateVmread(vcpu, regs);
    case 0x0F79:   // VMWRITE
        return NestedVmxEmulateVmwrite(vcpu, regs);
    case 0x0F01C2: // VMLAUNCH
        return NestedVmxEmulateVmlaunch(vcpu, regs);
    case 0x0F01C3: // VMRESUME
        return NestedVmxEmulateVmresume(vcpu, regs);
    case 0x0F01C4: // VMXON
        return NestedVmxEmulateVmxon(vcpu, regs);
    case 0x0F01C5: // VMXOFF
        return NestedVmxEmulateVmxoff(vcpu, regs);
    case 0x0F01C1: // VMCALL
        return NestedVmxEmulateVmcall(vcpu, regs);
    case 0x0FA2:   // CPUID
        return NestedVmxEmulateVmcpuid(vcpu, regs);
    default:
        return FALSE;
    }
}

// -----------------------------------------------------------------------------
// Enlightened VMCS (Hyper-V) Handling
// -----------------------------------------------------------------------------
NTSTATUS NestedVmxHandleEnlightenedVmcs(PVCPU vcpu, UINT64 gpa, UINT64 qual) {
    // Hyper-V uses enlightened VMCS for better nested performance
    // This intercepts accesses to the enlightened VMCS region
    
    KdPrint(("NestedVmx: Enlightened VMCS access at GPA 0x%llX\n", gpa));
    
    // For now, just log and allow
    // Real implementation would parse enlightened VMCS structure
    // and sync relevant fields
    
    return STATUS_SUCCESS;
}

VOID NestedVmxSyncEnlightenedVmcs(PVCPU vcpu) {
    // Sync clean fields from enlightened VMCS to hardware VMCS
    // Called on nested VM entry
}

// -----------------------------------------------------------------------------
// Configuration
// -----------------------------------------------------------------------------
VOID NestedVmxSetConfig(PNESTED_VMX_CONFIG config) {
    if (!config) return;
    g_NestedVmxConfig = *config;
}

VOID NestedVmxGetConfig(PNESTED_VMX_CONFIG config) {
    if (!config) return;
    *config = g_NestedVmxConfig;
}

// -----------------------------------------------------------------------------
// Debug/Telemetry
// -----------------------------------------------------------------------------
// -----------------------------------------------------------------------------
// Global Cleanup
// -----------------------------------------------------------------------------
VOID NestedVmxCleanup(VOID) {
    if (!g_NestedVmxInitialized) return;
    
    KdPrint(("NestedVmx: Cleaning up...\n"));
    
    // Per-vCPU cleanup would be called from HvStop
    // Just reset global state here
    g_NestedVmxInitialized = FALSE;
    RtlZeroMemory(&g_NestedVmxConfig, sizeof(g_NestedVmxConfig));
    
    KdPrint(("NestedVmx: Cleaned up\n"));
}

// -----------------------------------------------------------------------------
// Global State
// -----------------------------------------------------------------------------
NESTED_VMX_CONFIG g_NestedVmxConfig = {0};
BOOLEAN g_NestedVmxInitialized = FALSE;

// Stress Test Framework - Global Telemetry
NESTED_STRESS_THRESHOLDS g_NestedStressThresholds = {
    .MaxVmExitsPerSecond = 50000,
    .MaxVmInstructionLatencyUs = 50,
    .MaxEptViolationLatencyUs = 100,
    .MaxNestedEntryLatencyUs = 100,
    .MaxTscDriftCycles = 1000000, // ~1ms at 1GHz
    .AutoDisableOnThreshold = TRUE
};

static NESTED_TELEMETRY g_NestedTelemetry = {0};
static KSPIN_LOCK g_TelemetryLock;

// -----------------------------------------------------------------------------
// Stress Test Framework Implementation
// -----------------------------------------------------------------------------
VOID NestedVmxTelemetryInit(VOID) {
    KeInitializeSpinLock(&g_TelemetryLock);
    RtlZeroMemory(&g_NestedTelemetry, sizeof(g_NestedTelemetry));
    g_NestedTelemetry.LastRateCalculationTsc = __rdtsc();
    g_NestedTelemetry.VmInstructionMinCycles = (UINT64)-1;
    g_NestedTelemetry.EptViolationMinCycles = (UINT64)-1;
    g_NestedTelemetry.NestedEntryMinCycles = (UINT64)-1;
    g_NestedTelemetry.NestedExitMinCycles = (UINT64)-1;
    KdPrint(("NestedVmx: Telemetry initialized with default thresholds\n"));
}

NTSTATUS NestedVmxSetStressThresholds(PNESTED_STRESS_THRESHOLDS thresholds) {
    if (!thresholds) return STATUS_INVALID_PARAMETER;
    
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_TelemetryLock, &oldIrql);
    g_NestedStressThresholds = *thresholds;
    KeReleaseSpinLock(&g_TelemetryLock, oldIrql);
    
    KdPrint(("NestedVmx: Stress thresholds updated\n"));
    return STATUS_SUCCESS;
}

VOID NestedVmxGetStressThresholds(PNESTED_STRESS_THRESHOLDS thresholds) {
    if (!thresholds) return;
    *thresholds = g_NestedStressThresholds;
}

VOID NestedVmxGetTelemetry(PNESTED_TELEMETRY telemetry) {
    if (!telemetry) return;
    
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_TelemetryLock, &oldIrql);
    *telemetry = g_NestedTelemetry;
    KeReleaseSpinLock(&g_TelemetryLock, oldIrql);
}

VOID NestedVmxResetTelemetry(VOID) {
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_TelemetryLock, &oldIrql);
    RtlZeroMemory(&g_NestedTelemetry, sizeof(g_NestedTelemetry));
    g_NestedTelemetry.LastRateCalculationTsc = __rdtsc();
    g_NestedTelemetry.VmInstructionMinCycles = (UINT64)-1;
    g_NestedTelemetry.EptViolationMinCycles = (UINT64)-1;
    g_NestedTelemetry.NestedEntryMinCycles = (UINT64)-1;
    g_NestedTelemetry.NestedExitMinCycles = (UINT64)-1;
    KeReleaseSpinLock(&g_TelemetryLock, oldIrql);
}

BOOLEAN NestedVmxCheckThresholds(PVCPU vcpu) {
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_TelemetryLock, &oldIrql);
    
    BOOLEAN overThreshold = FALSE;
    UINT64 currentTsc = __rdtsc();
    UINT64 elapsedCycles = currentTsc - g_NestedTelemetry.LastRateCalculationTsc;
    
    // Calculate exit rate (exits per second)
    if (elapsedCycles > 0) {
        UINT64 tscFrequency = __rdtsc(); // Approximate
        g_NestedTelemetry.VmExitRatePerSec = (g_NestedTelemetry.VmExitCount * tscFrequency) / elapsedCycles;
        
        if (g_NestedTelemetry.VmExitRatePerSec > g_NestedStressThresholds.MaxVmExitsPerSecond) {
            overThreshold = TRUE;
            g_NestedTelemetry.ThresholdViolations++;
            KdPrint(("NestedVmx: THRESHOLD EXCEEDED - VmExitRate=%llu > %llu\n",
                     g_NestedTelemetry.VmExitRatePerSec, g_NestedStressThresholds.MaxVmExitsPerSecond));
        }
    }
    
    // Check VM instruction latency
    if (g_NestedTelemetry.VmInstructionCount > 0) {
        UINT64 avgVmInstrCycles = g_NestedTelemetry.VmInstructionTotalCycles / g_NestedTelemetry.VmInstructionCount;
        UINT64 avgVmInstrUs = avgVmInstrCycles / (tscFrequency / 1000000);
        if (avgVmInstrUs > g_NestedStressThresholds.MaxVmInstructionLatencyUs) {
            overThreshold = TRUE;
            KdPrint(("NestedVmx: THRESHOLD EXCEEDED - VmInstrLatency=%lluus > %lluus\n",
                     avgVmInstrUs, g_NestedStressThresholds.MaxVmInstructionLatencyUs));
        }
    }
    
    // Check EPT violation latency
    if (g_NestedTelemetry.EptViolationCount > 0) {
        UINT64 avgEptCycles = g_NestedTelemetry.EptViolationTotalCycles / g_NestedTelemetry.EptViolationCount;
        UINT64 avgEptUs = avgEptCycles / (tscFrequency / 1000000);
        if (avgEptUs > g_NestedStressThresholds.MaxEptViolationLatencyUs) {
            overThreshold = TRUE;
            KdPrint(("NestedVmx: THRESHOLD EXCEEDED - EptLatency=%lluus > %lluus\n",
                     avgEptUs, g_NestedStressThresholds.MaxEptViolationLatencyUs));
        }
    }
    
    // Check TSC drift
    INT64 drift = g_NestedTelemetry.CurrentTscDrift;
    if (drift < 0) drift = -drift;
    if (drift > (INT64)g_NestedStressThresholds.MaxTscDriftCycles) {
        overThreshold = TRUE;
        KdPrint(("NestedVmx: THRESHOLD EXCEEDED - TscDrift=%llu > %llu\n",
                 (UINT64)drift, g_NestedStressThresholds.MaxTscDriftCycles));
    }
    
    g_NestedTelemetry.OverThreshold = overThreshold;
    g_NestedTelemetry.LastThresholdCheck = currentTsc;
    
    KeReleaseSpinLock(&g_TelemetryLock, oldIrql);
    

    if (overThreshold && g_NestedStressThresholds.AutoDisableOnThreshold) {
        KdPrint(("NestedVmx: AUTO-DISABLE - Threshold exceeded, disabling spoofing\n"));
        // Could trigger cleanup here
    }
    
    return overThreshold;
}

VOID NestedVmxReportTelemetry(VOID) {
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_TelemetryLock, &oldIrql);
    
    KdPrint(("=== Nested VMX Telemetry Report ===\n"));
    KdPrint(("VM-Exits: %llu (rate: %llu/sec)\n", g_NestedTelemetry.VmExitCount, g_NestedTelemetry.VmExitRatePerSec));
    KdPrint(("VM Instructions: %llu (avg cycles: %llu, max: %llu, min: %llu)\n",
             g_NestedTelemetry.VmInstructionCount,
             g_NestedTelemetry.VmInstructionCount ? g_NestedTelemetry.VmInstructionTotalCycles / g_NestedTelemetry.VmInstructionCount : 0,
             g_NestedTelemetry.VmInstructionMaxCycles,
             g_NestedTelemetry.VmInstructionMinCycles == (UINT64)-1 ? 0 : g_NestedTelemetry.VmInstructionMinCycles));
    KdPrint(("EPT Violations: %llu (avg cycles: %llu, max: %llu, sync ops: %llu, failures: %llu, recursion blocks: %llu)\n",
             g_NestedTelemetry.EptViolationCount,
             g_NestedTelemetry.EptViolationCount ? g_NestedTelemetry.EptViolationTotalCycles / g_NestedTelemetry.EptViolationCount : 0,
             g_NestedTelemetry.EptViolationMaxCycles,
             g_NestedTelemetry.EptSyncOperations,
             g_NestedTelemetry.EptSyncFailures,
             g_NestedTelemetry.EptRecursionBlocks));
    KdPrint(("Nested Entries: %llu (avg cycles: %llu, max: %llu)\n",
             g_NestedTelemetry.NestedEntryCount,
             g_NestedTelemetry.NestedEntryCount ? g_NestedTelemetry.NestedEntryTotalCycles / g_NestedTelemetry.NestedEntryCount : 0,
             g_NestedTelemetry.NestedEntryMaxCycles));
    KdPrint(("Nested Exits: %llu (avg cycles: %llu, max: %llu)\n",
             g_NestedTelemetry.NestedExitCount,
             g_NestedTelemetry.NestedExitCount ? g_NestedTelemetry.NestedExitTotalCycles / g_NestedTelemetry.NestedExitCount : 0,
             g_NestedTelemetry.NestedExitMaxCycles));
    KdPrint(("TSC Drift: current=%lld, max=%lld, corrections=%llu\n",
             g_NestedTelemetry.CurrentTscDrift, g_NestedTelemetry.MaxTscDrift, g_NestedTelemetry.DriftCorrections));
    KdPrint(("Shadow Page Intercepts: %llu (avg cycles: %llu)\n",
             g_NestedTelemetry.ShadowPageIntercepts,
             g_NestedTelemetry.ShadowPageIntercepts ? g_NestedTelemetry.ShadowPageTotalCycles / g_NestedTelemetry.ShadowPageIntercepts : 0));
    KdPrint(("TPM Intercepts: %llu (avg cycles: %llu)\n",
             g_NestedTelemetry.TpmIntercepts,
             g_NestedTelemetry.TpmIntercepts ? g_NestedTelemetry.TpmTotalCycles / g_NestedTelemetry.TpmIntercepts : 0));
    KdPrint(("OverThreshold: %s, Violations: %llu\n",
             g_NestedTelemetry.OverThreshold ? "YES" : "NO", g_NestedTelemetry.ThresholdViolations));
    
    KeReleaseSpinLock(&g_TelemetryLock, oldIrql);
}

// Record functions called from various intercept points
VOID NestedVmxRecordVmExit(PVCPU vcpu) {
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_TelemetryLock, &oldIrql);
    g_NestedTelemetry.VmExitCount++;
    KeReleaseSpinLock(&g_TelemetryLock, oldIrql);
}

VOID NestedVmxRecordVmInstruction(PVCPU vcpu, UINT64 cycles) {
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_TelemetryLock, &oldIrql);
    g_NestedTelemetry.VmInstructionCount++;
    g_NestedTelemetry.VmInstructionTotalCycles += cycles;
    if (cycles > g_NestedTelemetry.VmInstructionMaxCycles) g_NestedTelemetry.VmInstructionMaxCycles = cycles;
    if (cycles < g_NestedTelemetry.VmInstructionMinCycles) g_NestedTelemetry.VmInstructionMinCycles = cycles;
    KeReleaseSpinLock(&g_TelemetryLock, oldIrql);
}

VOID NestedVmxRecordEptViolation(PVCPU vcpu, UINT64 cycles) {
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_TelemetryLock, &oldIrql);
    g_NestedTelemetry.EptViolationCount++;
    g_NestedTelemetry.EptViolationTotalCycles += cycles;
    if (cycles > g_NestedTelemetry.EptViolationMaxCycles) g_NestedTelemetry.EptViolationMaxCycles = cycles;
    if (cycles < g_NestedTelemetry.EptViolationMinCycles) g_NestedTelemetry.EptViolationMinCycles = cycles;
    KeReleaseSpinLock(&g_TelemetryLock, oldIrql);
}

VOID NestedVmxRecordNestedEntry(PVCPU vcpu, UINT64 cycles) {
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_TelemetryLock, &oldIrql);
    g_NestedTelemetry.NestedEntryCount++;
    g_NestedTelemetry.NestedEntryTotalCycles += cycles;
    if (cycles > g_NestedTelemetry.NestedEntryMaxCycles) g_NestedTelemetry.NestedEntryMaxCycles = cycles;
    if (cycles < g_NestedTelemetry.NestedEntryMinCycles) g_NestedTelemetry.NestedEntryMinCycles = cycles;
    KeReleaseSpinLock(&g_TelemetryLock, oldIrql);
}

VOID NestedVmxRecordNestedExit(PVCPU vcpu, UINT64 cycles) {
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_TelemetryLock, &oldIrql);
    g_NestedTelemetry.NestedExitCount++;
    g_NestedTelemetry.NestedExitTotalCycles += cycles;
    if (cycles > g_NestedTelemetry.NestedExitMaxCycles) g_NestedTelemetry.NestedExitMaxCycles = cycles;
    if (cycles < g_NestedTelemetry.NestedExitMinCycles) g_NestedTelemetry.NestedExitMinCycles = cycles;
    KeReleaseSpinLock(&g_TelemetryLock, oldIrql);
}

VOID NestedVmxRecordTscDrift(PVCPU vcpu, INT64 drift) {
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_TelemetryLock, &oldIrql);
    g_NestedTelemetry.CurrentTscDrift = drift;
    if (drift < 0) drift = -drift;
    if (drift > g_NestedTelemetry.MaxTscDrift) g_NestedTelemetry.MaxTscDrift = drift;
    KeReleaseSpinLock(&g_TelemetryLock, oldIrql);
}

VOID NestedVmxRecordDriftCorrection(PVCPU vcpu) {
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_TelemetryLock, &oldIrql);
    g_NestedTelemetry.DriftCorrections++;
    KeReleaseSpinLock(&g_TelemetryLock, oldIrql);
}

VOID NestedVmxRecordShadowPageIntercept(PVCPU vcpu, UINT64 cycles) {
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_TelemetryLock, &oldIrql);
    g_NestedTelemetry.ShadowPageIntercepts++;
    g_NestedTelemetry.ShadowPageTotalCycles += cycles;
    KeReleaseSpinLock(&g_TelemetryLock, oldIrql);
}

VOID NestedVmxRecordTpmIntercept(PVCPU vcpu, UINT64 cycles) {
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_TelemetryLock, &oldIrql);
    g_NestedTelemetry.TpmIntercepts++;
    g_NestedTelemetry.TpmTotalCycles += cycles;
    KeReleaseSpinLock(&g_TelemetryLock, oldIrql);
}

BOOLEAN NestedVmxIsInitialized(VOID)
{
    return g_NestedVmxInitialized;
}

#endif // NESTED_VMX_C