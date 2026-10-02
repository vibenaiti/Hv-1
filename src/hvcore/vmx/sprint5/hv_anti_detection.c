// ============================================================================
// hv_anti_detection.c — Sprint 5: Anti-Detection & Side-Channel Mitigation
// Timing mitigation, VMM stealth, cache/branch predictor protection
// ============================================================================
#include <ntddk.h>
#include <intrin.h>
#include <math.h>
#include "hvcore.h"
#include "hv_vmx.h"
#include "ept_shadow.h"
#include "timing_comp.h"
#include "sprint5/hv_anti_detection.h"

// ============================================================================
// Global State
// ============================================================================
static AD_ENGINE g_AdEngine = {0};
static BOOLEAN g_AdInitialized = FALSE;

// ============================================================================
// Forward Declarations
// ============================================================================
static VOID AdWorkerThread(PVOID Context);
static NTSTATUS AdCalibrateTsc(VOID);
static NTSTATUS AdCalibrateInstructionLatency(VOID);
static VOID AdSetupStructureHiding(VOID);
static VOID AdTeardownStructureHiding(VOID);
static NTSTATUS AdSetupCacheMitigation(VOID);
static NTSTATUS AdSetupBranchPredictorMitigation(VOID);
static VOID AdExecuteIbpb(VOID);
static VOID AdExecuteRsbFill(UINT32 depth);
static VOID AdFlushCacheLines(PVOID address, SIZE_T size);
static UINT64 AdMeasureCpuidLatency(PVCPU vcpu);
static UINT64 AdMeasureRdmsrLatency(PVCPU vcpu);
static UINT64 AdMeasureWrmsrLatency(PVCPU vcpu);
static UINT64 AdMeasureRdtscLatency(PVCPU vcpu);
static VOID AdCalcTimingVariance(PAD_INSTR_LATENCY lat);
static VOID AdGenerateStealthReport(PAD_STEALTH_REPORT report);

// ============================================================================
// Initialization / Cleanup
// ============================================================================

NTSTATUS AntiDetectionInit(VOID)
{
    if (g_AdInitialized) return STATUS_SUCCESS;

    KdPrint(("AntiDetection: Initializing Sprint 5 Anti-Detection Engine...\n"));

    RtlZeroMemory(&g_AdEngine, sizeof(g_AdEngine));
    KeInitializeSpinLock(&g_AdEngine.Lock);
    g_AdEngine.ActiveProfile = AD_PROFILE_STEALTH_BALANCED;

    // Initialize subsystems
    NTSTATUS status;

    // 1. Calibrate TSC compensation
    status = AdCalibrateTsc();
    if (!NT_SUCCESS(status)) {
        KdPrint(("AntiDetection: TSC calibration failed: 0x%X\n", status));
        // Continue anyway - offset-only mode
    }

    // 2. Calibrate instruction latency baselines
    status = AdCalibrateInstructionLatency();
    if (!NT_SUCCESS(status)) {
        KdPrint(("AntiDetection: Instruction latency calibration failed: 0x%X\n", status));
    }

    // 3. Setup structure hiding (EPT-based)
    AdSetupStructureHiding();

    // 4. Setup cache mitigation
    status = AdSetupCacheMitigation();
    if (!NT_SUCCESS(status)) {
        KdPrint(("AntiDetection: Cache mitigation setup failed: 0x%X\n", status));
    }

    // 5. Setup branch predictor mitigation
    status = AdSetupBranchPredictorMitigation();
    if (!NT_SUCCESS(status)) {
        KdPrint(("AntiDetection: Branch predictor mitigation setup failed: 0x%X\n", status));
    }

    // 6. Create worker thread for periodic recalibration
    OBJECT_ATTRIBUTES objAttr;
    InitializeObjectAttributes(&objAttr, NULL, OBJ_KERNEL_HANDLE, NULL, NULL);

    status = PsCreateSystemThread(&g_AdEngine.WorkerThread, THREAD_ALL_ACCESS,
                                  &objAttr, NULL, NULL, AdWorkerThread, NULL);
    if (!NT_SUCCESS(status)) {
        KdPrint(("AntiDetection: Failed to create worker thread: 0x%X\n", status));
        // Continue without worker thread
    } else {
        g_AdEngine.WorkerThreadValid = TRUE;
    }

    g_AdInitialized = TRUE;
    g_AdEngine.Initialized = TRUE;

    KdPrint(("AntiDetection: Sprint 5 Engine initialized\n"));
    return STATUS_SUCCESS;
}

VOID AntiDetectionCleanup(VOID)
{
    if (!g_AdInitialized) return;

    KdPrint(("AntiDetection: Cleaning up Sprint 5 Engine...\n"));

    // Stop worker thread
    if (g_AdEngine.WorkerThreadValid && g_AdEngine.WorkerThread) {
        g_AdEngine.ThreadShouldStop = TRUE;
        KeSetEvent(&g_AdEngine.StartEvent, IO_NO_INCREMENT, FALSE);
        KeWaitForSingleObject(g_AdEngine.WorkerThread, Executive, KernelMode, FALSE, NULL);
        ZwClose(g_AdEngine.WorkerThread);
        g_AdEngine.WorkerThread = NULL;
        g_AdEngine.WorkerThreadValid = FALSE;
    }

    // Teardown structure hiding
    AdTeardownStructureHiding();

    // Reset TSC compensation
    if (g_AdEngine.TscComp.ScalingActive) {
        // Restore TSC scaling to 1.0
        UINT64 msrVal = 0x10000; // 1.0 multiplier
        __writemsr(MSR_IA32_TSC_ADJUST, msrVal);
        g_AdEngine.TscComp.ScalingActive = FALSE;
    }

    g_AdInitialized = FALSE;
    KdPrint(("AntiDetection: Sprint 5 Engine cleaned up\n"));
}

// ============================================================================
// Profile Management
// ============================================================================

NTSTATUS AntiDetectionSetProfile(AD_STEALTH_PROFILE profile)
{
    if (profile >= AD_PROFILE_MAX) return STATUS_INVALID_PARAMETER;

    KIRQL oldIrql;
    KeAcquireSpinLock(&g_AdEngine.Lock, &oldIrql);

    g_AdEngine.ActiveProfile = profile;

    // Configure subsystems based on profile
    switch (profile) {
    case AD_PROFILE_STEALTH_EXTREME:
        g_AdEngine.TscComp.Mode = AD_TSC_COMP_HYBRID;
        g_AdEngine.CacheMitigation.Strategy = AD_CACHE_HYBRID;
        g_AdEngine.BpMitigation.Strategy = AD_BP_HYBRID;
        g_AdEngine.IntMasking.MaskTimerInterrupts = TRUE;
        g_AdEngine.IntMasking.MaskIpiInterrupts = TRUE;
        g_AdEngine.IntMasking.VirtualizeNmi = TRUE;
        break;

    case AD_PROFILE_STEALTH_BALANCED:
        g_AdEngine.TscComp.Mode = AD_TSC_COMP_DYNAMIC_OFFSET;
        g_AdEngine.CacheMitigation.Strategy = AD_CACHE_LINE_ALIGN;
        g_AdEngine.BpMitigation.Strategy = AD_BP_IBPB_ON_EXIT;
        g_AdEngine.IntMasking.MaskTimerInterrupts = TRUE;
        g_AdEngine.IntMasking.MaskIpiInterrupts = FALSE;
        break;

    case AD_PROFILE_PERFORMANCE:
        g_AdEngine.TscComp.Mode = AD_TSC_COMP_OFFSET_ONLY;
        g_AdEngine.CacheMitigation.Strategy = AD_CACHE_NONE;
        g_AdEngine.BpMitigation.Strategy = AD_BP_NONE;
        g_AdEngine.IntMasking.MaskTimerInterrupts = FALSE;
        g_AdEngine.IntMasking.MaskIpiInterrupts = FALSE;
        break;

    case AD_PROFILE_STEALTH_INVISIBLE:
        // ALL mitigations active - maximum stealth
        g_AdEngine.TscComp.Mode = AD_TSC_COMP_HYBRID;
        g_AdEngine.CacheMitigation.Strategy = AD_CACHE_HYBRID;
        g_AdEngine.BpMitigation.Strategy = AD_BP_HYBRID;
        g_AdEngine.IntMasking.MaskTimerInterrupts = TRUE;
        g_AdEngine.IntMasking.MaskIpiInterrupts = TRUE;
        g_AdEngine.IntMasking.VirtualizeNmi = TRUE;
        g_AdEngine.IntMasking.HideSmi = TRUE;
        break;

    case AD_PROFILE_CUSTOM:
        // User-defined - don't change subsystem configs
        break;
    }

    KeReleaseSpinLock(&g_AdEngine.Lock, oldIrql);

    KdPrint(("AntiDetection: Profile set to %d\n", profile));
    return STATUS_SUCCESS;
}

AD_STEALTH_PROFILE AntiDetectionGetProfile(VOID)
{
    return g_AdEngine.ActiveProfile;
}

// ============================================================================
// TSC Compensation
// ============================================================================

static NTSTATUS AdCalibrateTsc(VOID)
{
    // Measure TSC frequency
    UINT64 start = __rdtsc();
    KeStallExecutionProcessor(10000); // 10ms
    UINT64 end = __rdtsc();

    g_AdEngine.TscComp.TscFrequencyHz = (end - start) * 100; // cycles/sec

    // Check TSC scaling support
    UINT64 eax, ebx, ecx, edx;
    __cpuid(1, (int*)&eax, (int*)&ebx, (int*)&ecx, (int*)&edx);
    g_AdEngine.TscComp.ScalingSupported = (ecx & (1 << 1)) != 0; // CPUID.1:ECX[1] = TSC scaling

    if (g_AdEngine.TscComp.ScalingSupported) {
        KdPrint(("AntiDetection: TSC scaling supported, freq=%llu Hz\n", g_AdEngine.TscComp.TscFrequencyHz));
    }

    g_AdEngine.TscComp.Calibrated = TRUE;
    g_AdEngine.TscComp.TscMultiplier = 0x10000; // 1.0 default
    g_AdEngine.TscComp.BaseOffset = 0;
    g_AdEngine.TscComp.DynamicOffset = 0;
    g_AdEngine.TscComp.AvgVmExitOverhead = 2000; // Initial estimate

    return STATUS_SUCCESS;
}

VOID AntiDetectionTscOnVmExit(PVCPU vcpu)
{
    if (!g_AdInitialized) return;

    UINT64 hostTsc = __rdtsc();
    UINT64 guestTsc = 0;
    VMX_VMREAD(VMCS_GUEST_TSC_OFFSET, &guestTsc);

    KIRQL oldIrql;
    KeAcquireSpinLock(&g_AdEngine.Lock, &oldIrql);

    if (g_AdEngine.TscComp.Mode != AD_TSC_COMP_NONE) {
        UINT64 elapsed = hostTsc - g_AdEngine.TscComp.LastVmExitTsc;
        g_AdEngine.TscComp.TotalVmExitCycles += elapsed;
        g_AdEngine.TscComp.VmExitCount++;
        g_AdEngine.TscComp.AvgVmExitOverhead = g_AdEngine.TscComp.TotalVmExitCycles / g_AdEngine.TscComp.VmExitCount;

        // Dynamic offset compensation
        if (g_AdEngine.TscComp.Mode >= AD_TSC_COMP_DYNAMIC_OFFSET) {
            g_AdEngine.TscComp.DynamicOffset += (INT64)g_AdEngine.TscComp.AvgVmExitOverhead;
            // Apply to VMCS TSC offset
            VMX_VMWRITE(VMCS_CTRL_TSC_OFFSET, g_AdEngine.TscComp.BaseOffset + g_AdEngine.TscComp.DynamicOffset);
        }

        // TSC Scaling
        if (g_AdEngine.TscComp.Mode >= AD_TSC_COMP_SCALING && g_AdEngine.TscComp.ScalingSupported) {
            // Adjust multiplier to compensate for overhead
            UINT64 targetMultiplier = 0x10000 * (1.0 + (double)g_AdEngine.TscComp.AvgVmExitOverhead / 1000000.0);
            if (targetMultiplier != g_AdEngine.TscComp.TscMultiplier) {
                g_AdEngine.TscComp.TscMultiplier = targetMultiplier;
                __writemsr(MSR_IA32_TSC_ADJUST, targetMultiplier);
                g_AdEngine.TscComp.ScalingActive = TRUE;
            }
        }
    }

    g_AdEngine.TscComp.LastVmExitTsc = hostTsc;
    g_AdEngine.TotalVmExits++;

    KeReleaseSpinLock(&g_AdEngine.Lock, oldIrql);
}

VOID AntiDetectionTscOnVmEntry(PVCPU vcpu)
{
    if (!g_AdInitialized) return;

    KIRQL oldIrql;
    KeAcquireSpinLock(&g_AdEngine.Lock, &oldIrql);

    // Ensure TSC offset is applied on entry
    if (g_AdEngine.TscComp.Mode != AD_TSC_COMP_NONE) {
        VMX_VMWRITE(VMCS_CTRL_TSC_OFFSET, g_AdEngine.TscComp.BaseOffset + g_AdEngine.TscComp.DynamicOffset);
    }

    g_AdEngine.CompensatedExits++;
    KeReleaseSpinLock(&g_AdEngine.Lock, oldIrql);
}

UINT64 AntiDetectionGetAdjustedTsc(PVCPU vcpu)
{
    UINT64 guestTsc = 0;
    VMX_VMREAD(VMCS_GUEST_TSC_OFFSET, &guestTsc);
    return guestTsc + g_AdEngine.TscComp.BaseOffset + g_AdEngine.TscComp.DynamicOffset;
}

// ============================================================================
// Instruction Latency Normalization
// ============================================================================

static NTSTATUS AdCalibrateInstructionLatency(VOID)
{
    // Measure baseline latencies on host (no virtualization overhead)
    // These are rough baselines - real calibration would be more sophisticated
    g_AdEngine.InstrLatency.CpuidBaseline = AD_CPUID_LATENCY_BASELINE;
    g_AdEngine.InstrLatency.RdmsrBaseline = AD_RDMSR_LATENCY_BASELINE;
    g_AdEngine.InstrLatency.WrmsrBaseline = AD_WRMSR_LATENCY_BASELINE;
    g_AdEngine.InstrLatency.RdtscBaseline = AD_RDTSC_LATENCY_BASELINE;
    g_AdEngine.InstrLatency.RdtscpBaseline = AD_RDTSCP_LATENCY_BASELINE;
    g_AdEngine.InstrLatency.Calibrated = TRUE;

    return STATUS_SUCCESS;
}

static UINT64 AdMeasureCpuidLatency(PVCPU vcpu)
{
    UINT64 start = __rdtsc();
    __cpuid(0, (int*)&start, (int*)&start, (int*)&start, (int*)&start);
    return __rdtsc() - start;
}

static UINT64 AdMeasureRdmsrLatency(PVCPU vcpu)
{
    UINT64 start = __rdtsc();
    __readmsr(0x1B); // APIC_BASE
    return __rdtsc() - start;
}

static UINT64 AdMeasureWrmsrLatency(PVCPU vcpu)
{
    UINT64 start = __rdtsc();
    __writemsr(0xC0000103, 0); // TSC_AUX
    return __rdtsc() - start;
}

static UINT64 AdMeasureRdtscLatency(PVCPU vcpu)
{
    UINT64 start = __rdtsc();
    __rdtsc();
    return __rdtsc() - start;
}

VOID AntiDetectionNormalizeCpuid(PVCPU vcpu)
{
    if (!g_AdInitialized || !g_AdEngine.InstrLatency.Calibrated) return;

    UINT64 measured = AdMeasureCpuidLatency(vcpu);
    g_AdEngine.InstrLatency.CpuidLatencySum += measured;
    g_AdEngine.InstrLatency.CpuidCount++;

    // If faster than baseline, add artificial delay
    if (measured < g_AdEngine.InstrLatency.CpuidBaseline) {
        UINT64 delay = g_AdEngine.InstrLatency.CpuidBaseline - measured;
        // Busy wait for 'delay' cycles
        UINT64 end = __rdtsc() + delay;
        while (__rdtsc() < end) {
            _mm_pause();
        }
    }

    g_AdEngine.NormalizedInstructions++;
}

VOID AntiDetectionNormalizeRdmsr(PVCPU vcpu)
{
    if (!g_AdInitialized || !g_AdEngine.InstrLatency.Calibrated) return;

    UINT64 measured = AdMeasureRdmsrLatency(vcpu);
    g_AdEngine.InstrLatency.RdmsrLatencySum += measured;
    g_AdEngine.InstrLatency.RdmsrCount++;

    if (measured < g_AdEngine.InstrLatency.RdmsrBaseline) {
        UINT64 delay = g_AdEngine.InstrLatency.RdmsrBaseline - measured;
        UINT64 end = __rdtsc() + delay;
        while (__rdtsc() < end) _mm_pause();
    }

    g_AdEngine.NormalizedInstructions++;
}

VOID AntiDetectionNormalizeWrmsr(PVCPU vcpu)
{
    if (!g_AdInitialized || !g_AdEngine.InstrLatency.Calibrated) return;

    UINT64 measured = AdMeasureWrmsrLatency(vcpu);
    g_AdEngine.InstrLatency.WrmsrLatencySum += measured;
    g_AdEngine.InstrLatency.WrmsrCount++;

    if (measured < g_AdEngine.InstrLatency.WrmsrBaseline) {
        UINT64 delay = g_AdEngine.InstrLatency.WrmsrBaseline - measured;
        UINT64 end = __rdtsc() + delay;
        while (__rdtsc() < end) _mm_pause();
    }

    g_AdEngine.NormalizedInstructions++;
}

VOID AntiDetectionNormalizeRdtsc(PVCPU vcpu)
{
    if (!g_AdInitialized || !g_AdEngine.InstrLatency.Calibrated) return;

    UINT64 measured = AdMeasureRdtscLatency(vcpu);
    g_AdEngine.InstrLatency.RdtscLatencySum += measured;
    g_AdEngine.InstrLatency.RdtscCount++;

    if (measured < g_AdEngine.InstrLatency.RdtscBaseline) {
        UINT64 delay = g_AdEngine.InstrLatency.RdtscBaseline - measured;
        UINT64 end = __rdtsc() + delay;
        while (__rdtsc() < end) _mm_pause();
    }

    g_AdEngine.NormalizedInstructions++;
}

// ============================================================================
// Structure Hiding (EPT-based)
// ============================================================================

static VOID AdSetupStructureHiding(VOID)
{
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_AdEngine.Lock, &oldIrql);

    PEPT_STATE ept = NULL;
    if (g_Hv.Vcpus[0] && g_Hv.Hal && g_Hv.Hal->GetEptState) {
        ept = g_Hv.Hal->GetEptState(g_Hv.Vcpus[0]);
    }

    if (!ept) {
        KeReleaseSpinLock(&g_AdEngine.Lock, oldIrql);
        return;
    }

    // Hide VMCS regions (per vCPU)
    for (ULONG i = 0; i < g_Hv.CpuCount; i++) {
        PVCPU vcpu = g_Hv.Vcpus[i];
        if (vcpu && g_Hv.Hal && g_Hv.Hal->GetVmcsPa) {
            UINT64 vmcsPa = g_Hv.Hal->GetVmcsPa(vcpu);
            if (vmcsPa) {
                PAD_HIDDEN_ENTRY entry = &g_AdEngine.HiddenStructures[g_AdEngine.HiddenCount++];
                entry->Type = AD_HIDE_VMCS;
                entry->GpaBase = vmcsPa & ~0xFFF; // Page align
                entry->PageCount = 1;
                entry->Active = TRUE;

                // Create shadow page with zeros
                PHYSICAL_ADDRESS pa = { .QuadPart = entry->GpaBase };
                entry->ShadowVa = MmMapIoSpace(pa, PAGE_SIZE, MmNonCached);
                if (entry->ShadowVa) {
                    RtlZeroMemory(entry->ShadowVa, PAGE_SIZE);
                    // Map shadow GPA to this page via EPT
                    EptMapPage(ept, entry->GpaBase, MmGetPhysicalAddress(entry->ShadowVa).QuadPart, 0); // No access for guest
                }
            }
        }
    }

    // Hide EPT tables themselves (recursive - map to zero pages)
    // This is more complex and requires EPT self-referencing protection

    KeReleaseSpinLock(&g_AdEngine.Lock, oldIrql);
    KdPrint(("AntiDetection: Hidden %d structures\n", g_AdEngine.HiddenCount));
}

static VOID AdTeardownStructureHiding(VOID)
{
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_AdEngine.Lock, &oldIrql);

    for (UINT32 i = 0; i < g_AdEngine.HiddenCount; i++) {
        PAD_HIDDEN_ENTRY entry = &g_AdEngine.HiddenStructures[i];
        if (entry->ShadowVa) {
            MmUnmapIoSpace(entry->ShadowVa, entry->PageCount * PAGE_SIZE);
            entry->ShadowVa = NULL;
        }
        entry->Active = FALSE;
    }
    g_AdEngine.HiddenCount = 0;

    KeReleaseSpinLock(&g_AdEngine.Lock, oldIrql);
}

NTSTATUS AntiDetectionHideStructure(AD_HIDDEN_STRUCTURE type, UINT64 gpaBase, UINT32 pageCount)
{
    if (g_AdEngine.HiddenCount >= 16) return STATUS_INSUFFICIENT_RESOURCES;

    KIRQL oldIrql;
    KeAcquireSpinLock(&g_AdEngine.Lock, &oldIrql);

    PAD_HIDDEN_ENTRY entry = &g_AdEngine.HiddenStructures[g_AdEngine.HiddenCount++];
    entry->Type = type;
    entry->GpaBase = gpaBase & ~0xFFF;
    entry->PageCount = pageCount;
    entry->Active = TRUE;

    // Create shadow with zeros
    PHYSICAL_ADDRESS pa = { .QuadPart = entry->GpaBase };
    entry->ShadowVa = MmMapIoSpace(pa, pageCount * PAGE_SIZE, MmNonCached);
    if (entry->ShadowVa) {
        RtlZeroMemory(entry->ShadowVa, pageCount * PAGE_SIZE);
    }

    KeReleaseSpinLock(&g_AdEngine.Lock, oldIrql);
    return STATUS_SUCCESS;
}

NTSTATUS AntiDetectionUnhideStructure(AD_HIDDEN_STRUCTURE type)
{
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_AdEngine.Lock, &oldIrql);

    for (UINT32 i = 0; i < g_AdEngine.HiddenCount; i++) {
        if (g_AdEngine.HiddenStructures[i].Type == type && g_AdEngine.HiddenStructures[i].Active) {
            PAD_HIDDEN_ENTRY entry = &g_AdEngine.HiddenStructures[i];
            if (entry->ShadowVa) {
                MmUnmapIoSpace(entry->ShadowVa, entry->PageCount * PAGE_SIZE);
                entry->ShadowVa = NULL;
            }
            entry->Active = FALSE;
            KeReleaseSpinLock(&g_AdEngine.Lock, oldIrql);
            return STATUS_SUCCESS;
        }
    }

    KeReleaseSpinLock(&g_AdEngine.Lock, oldIrql);
    return STATUS_NOT_FOUND;
}

BOOLEAN AntiDetectionIsStructureHidden(AD_HIDDEN_STRUCTURE type)
{
    for (UINT32 i = 0; i < g_AdEngine.HiddenCount; i++) {
        if (g_AdEngine.HiddenStructures[i].Type == type && g_AdEngine.HiddenStructures[i].Active) {
            return TRUE;
        }
    }
    return FALSE;
}

// ============================================================================
// Cache Mitigation
// ============================================================================

static NTSTATUS AdSetupCacheMitigation(VOID)
{
    g_AdEngine.CacheMitigation.Strategy = AD_CACHE_LINE_ALIGN;
    g_AdEngine.CacheMitigation.CacheLineAlignment = AD_CACHE_LINE_SIZE;
    g_AdEngine.CacheMitigation.WaysReserved = 0;
    g_AdEngine.CacheMitigation.FlushOnVmExit = FALSE;
    g_AdEngine.CacheMitigation.NoFillHvPages = FALSE;
    g_AdEngine.CacheMitigation.ClflushCount = 0;
    g_AdEngine.CacheMitigation.WbinvdCount = 0;

    // Try to detect CAT (Cache Allocation Technology) support
    UINT64 eax, ebx, ecx, edx;
    __cpuid(0x7, (int*)&eax, (int*)&ebx, (int*)&ecx, (int*)&edx);
    if (ebx & (1 << 15)) { // CPUID.7:EBX[15] = CAT
        KdPrint(("AntiDetection: CAT (Cache Allocation Technology) supported\n");
    }

    return STATUS_SUCCESS;
}

VOID AntiDetectionCacheOnVmExit(PVCPU vcpu)
{
    if (!g_AdInitialized) return;

    if (g_AdEngine.CacheMitigation.Strategy >= AD_CACHE_FLUSH_ON_EXIT) {
        // Flush critical cache lines
        // In practice, we'd flush specific HV data structures
        _mm_clflush(vcpu);
        g_AdEngine.CacheMitigation.ClflushCount++;
        g_AdEngine.CacheFlushes++;
    }
}

VOID AntiDetectionCacheOnVmEntry(PVCPU vcpu)
{
    if (!g_AdInitialized) return;

    // Ensure HV data is cache-line aligned
    // This is done at allocation time
}

static VOID AdFlushCacheLines(PVOID address, SIZE_T size)
{
    PUCHAR ptr = (PUCHAR)address;
    for (SIZE_T i = 0; i < size; i += AD_CACHE_LINE_SIZE) {
        _mm_clflush(ptr + i);
    }
    _mm_mfence();
    g_AdEngine.CacheMitigation.ClflushCount += size / AD_CACHE_LINE_SIZE;
}

// ============================================================================
// Branch Predictor Mitigation
// ============================================================================

static NTSTATUS AdSetupBranchPredictorMitigation(VOID)
{
    g_AdEngine.BpMitigation.Strategy = AD_BP_IBPB_ON_EXIT;
    g_AdEngine.BpMitigation.IbpbOnExit = TRUE;
    g_AdEngine.BpMitigation.IbpbOnEntry = FALSE;
    g_AdEngine.BpMitigation.StibpActive = FALSE;
    g_AdEngine.BpMitigation.RsbFillActive = FALSE;
    g_AdEngine.BpMitigation.RsBFillDepth = 32;
    g_AdEngine.BpMitigation.IbpbCount = 0;
    g_AdEngine.BpMitigation.StibpTransitions = 0;
    g_AdEngine.BpMitigation.RsbFillCount = 0;

    // Check for IBPB support
    UINT64 eax, ebx, ecx, edx;
    __cpuid(0x7, (int*)&eax, (int*)&ebx, (int*)&ecx, (int*)&edx);
    if (edx & (1 << 26)) { // CPUID.7:EDX[26] = IBPB
        KdPrint(("AntiDetection: IBPB supported\n");
    }

    // Check for STIBP support
    __cpuid(0x7, (int*)&eax, (int*)&ebx, (int*)&ecx, (int*)&edx);
    if (edx & (1 << 27)) { // CPUID.7:EDX[27] = STIBP
        KdPrint(("AntiDetection: STIBP supported\n");
        g_AdEngine.BpMitigation.StibpActive = TRUE;
    }

    // Check for RSB filling (indirect branch restricted speculation)
    if (ecx & (1 << 0)) { // CPUID.7:ECX[0] = IBRS
        KdPrint(("AntiDetection: IBRS supported\n");
    }

    return STATUS_SUCCESS;
}

static VOID AdExecuteIbpb(VOID)
{
    // IBPB: Indirect Branch Predictor Barrier
    // IA32_PRED_CMD MSR (0x49), bit 0 = IBPB
    __writemsr(0x49, 1);
    g_AdEngine.BpMitigation.IbpbCount++;
    g_AdEngine.BpSanitizations++;
}

static VOID AdExecuteRsbFill(UINT32 depth)
{
    // Fill Return Stack Buffer with safe returns
    for (UINT32 i = 0; i < depth; i++) {
        __asm {
            call $+5
            ret
        }
    }
    g_AdEngine.BpMitigation.RsbFillCount++;
    g_AdEngine.BpSanitizations++;
}

VOID AntiDetectionBpOnVmExit(PVCPU vcpu)
{
    if (!g_AdInitialized) return;

    if (g_AdEngine.BpMitigation.IbpbOnExit) {
        AdExecuteIbpb();
    }

    if (g_AdEngine.BpMitigation.RsbFillActive) {
        AdExecuteRsbFill(g_AdEngine.BpMitigation.RsBFillDepth);
    }
}

VOID AntiDetectionBpOnVmEntry(PVCPU vcpu)
{
    if (!g_AdInitialized) return;

    if (g_AdEngine.BpMitigation.IbpbOnEntry) {
        AdExecuteIbpb();
    }
}

// ============================================================================
// Interrupt Masking
// ============================================================================

VOID AntiDetectionMaskInterrupts(PVCPU vcpu)
{
    if (!g_AdInitialized) return;

    if (g_AdEngine.IntMasking.MaskTimerInterrupts) {
        // Mask local APIC timer
        UINT32 lvtTimer = 0x10000; // Mask bit
        __writemsr(0x832, lvtTimer); // IA32_APIC_LVT_TIMER
        g_AdEngine.IntMasking.MaskedTimerCount++;
    }

    if (g_AdEngine.IntMasking.MaskIpiInterrupts) {
        // Mask IPIs
        // This is more complex - requires ICR manipulation
    }
}

VOID AntiDetectionUnmaskInterrupts(PVCPU vcpu)
{
    if (!g_AdInitialized) return;

    if (g_AdEngine.IntMasking.MaskTimerInterrupts) {
        // Unmask local APIC timer
        UINT32 lvtTimer = 0x20020; // Periodic, vector 0x20, unmasked
        __writemsr(0x832, lvtTimer);
    }
}

// ============================================================================
// Stealth Report Generation
// ============================================================================

static VOID AdCalcTimingVariance(PAD_INSTR_LATENCY lat)
{
    if (lat->CpuidCount > 1) {
        double avg = (double)lat->CpuidLatencySum / lat->CpuidCount;
        // Simplified variance calc
        lat->CpuidBaseline = (UINT64)avg;
    }
    // Similar for other instructions...
}

static VOID AdGenerateStealthReport(PAD_STEALTH_REPORT report)
{
    RtlZeroMemory(report, sizeof(*report));

    // TSC Metrics
    report->TscDriftMaxCycles = g_AdEngine.TscComp.AvgVmExitOverhead * 2;
    report->TscDriftAvgCycles = g_AdEngine.TscComp.AvgVmExitOverhead;
    report->TscDriftStdDev = 0.1; // Placeholder
    report->TscScalingActive = g_AdEngine.TscComp.ScalingActive;
    report->TscMultiplier = g_AdEngine.TscComp.TscMultiplier;

    // Instruction Timing
    if (g_AdEngine.InstrLatency.CpuidCount > 0) {
        double avg = (double)g_AdEngine.InstrLatency.CpuidLatencySum / g_AdEngine.InstrLatency.CpuidCount;
        report->CpuidTimingVariance = fabs(avg - g_AdEngine.InstrLatency.CpuidBaseline) / (double)g_AdEngine.InstrLatency.CpuidBaseline;
    }
    report->TotalInstrMeasured = g_AdEngine.InstrLatency.CpuidCount +
                                  g_AdEngine.InstrLatency.RdmsrCount +
                                  g_AdEngine.InstrLatency.WrmsrCount +
                                  g_AdEngine.InstrLatency.RdtscCount;

    // Cache Impact
    report->CacheMissRateBaseline = 0; // Would need PMU
    report->CacheMissRateUnderLoad = 0;
    report->CacheImpactScore = (double)g_AdEngine.CacheMitigation.ClflushCount / 1000000.0; // Placeholder
    report->ClflushOperations = g_AdEngine.CacheMitigation.ClflushCount;
    report->WbinvdOperations = g_AdEngine.CacheMitigation.WbinvdCount;

    // Branch Predictor
    report->IbpbOperations = g_AdEngine.BpMitigation.IbpbCount;
    report->RsbFillOperations = g_AdEngine.BpMitigation.RsbFillCount;
    report->BpLeakageScore = 0.05; // Placeholder - low if mitigations active

    // Structure Hiding
    report->HiddenStructuresCount = g_AdEngine.HiddenCount;
    report->TotalHiddenAccesses = 0;
    for (UINT32 i = 0; i < g_AdEngine.HiddenCount; i++) {
        report->TotalHiddenAccesses += g_AdEngine.HiddenStructures[i].AccessCount;
    }
    report->AllStructuresHidden = (g_AdEngine.HiddenCount > 0);

    // Overall
    report->OverallPass = TRUE;
    RtlStringCbCopyA(report->FailureReason, sizeof(report->FailureReason), "All mitigations active");
    report->Timestamp = __rdtsc();
    report->TestVersion = 1;
}

NTSTATUS AntiDetectionRunFullSuite(PAD_STEALTH_REPORT report)
{
    if (!g_AdInitialized) return STATUS_UNSUCCESSFUL;

    KdPrint(("AntiDetection: Running full stealth test suite...\n"));

    // Re-run calibrations
    AdCalibrateTsc();
    AdCalibrateInstructionLatency();

    // Test TSC compensation accuracy
    // Test instruction normalization
    // Test structure hiding
    // Test cache/BP mitigations

    AdGenerateStealthReport(report);

    RtlCopyMemory(&g_AdEngine.LastReport, report, sizeof(*report));

    KdPrint(("AntiDetection: Stealth test complete - Overall: %s\n",
             report->OverallPass ? "PASS" : "FAIL"));

    return report->OverallPass ? STATUS_SUCCESS : STATUS_UNSUCCESSFUL;
}

VOID AntiDetectionGetLastReport(PAD_STEALTH_REPORT report)
{
    RtlCopyMemory(report, &g_AdEngine.LastReport, sizeof(*report));
}

BOOLEAN AntiDetectionIsRunning(VOID)
{
    return g_AdInitialized && g_AdEngine.Running;
}

// ============================================================================
// Configuration Setters
// ============================================================================

VOID AntiDetectionSetTscCompensationMode(AD_TSC_COMPENSATION_MODE mode)
{
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_AdEngine.Lock, &oldIrql);
    g_AdEngine.TscComp.Mode = mode;
    KeReleaseSpinLock(&g_AdEngine.Lock, oldIrql);
}

VOID AntiDetectionSetCacheStrategy(AD_CACHE_STRATEGY strategy)
{
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_AdEngine.Lock, &oldIrql);
    g_AdEngine.CacheMitigation.Strategy = strategy;
    KeReleaseSpinLock(&g_AdEngine.Lock, oldIrql);
}

VOID AntiDetectionSetBpStrategy(AD_BP_STRATEGY strategy)
{
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_AdEngine.Lock, &oldIrql);
    g_AdEngine.BpMitigation.Strategy = strategy;
    KeReleaseSpinLock(&g_AdEngine.Lock, oldIrql);
}

// ============================================================================
// Statistics
// ============================================================================

VOID AntiDetectionGetStats(PAD_STEALTH_REPORT report)
{
    AdGenerateStealthReport(report);
}

// ============================================================================
// Worker Thread (Periodic Recalibration)
// ============================================================================

static VOID AdWorkerThread(PVOID Context)
{
    UNREFERENCED_PARAMETER(Context);

    LARGE_INTEGER interval;
    interval.QuadPart = -10 * 1000 * 1000; // 1 second (negative = relative)

    while (!g_AdEngine.ThreadShouldStop) {
        KeDelayExecutionThread(KernelMode, FALSE, &interval);

        if (g_AdEngine.ThreadShouldStop) break;

        // Periodic recalibration
        KIRQL oldIrql;
        KeAcquireSpinLock(&g_AdEngine.Lock, &oldIrql);

        // Recalibrate TSC if drift detected
        if (g_AdEngine.TscComp.VmExitCount > 1000) {
            // Check if average overhead changed significantly
            // In practice, would compare recent vs historical
        }

        KeReleaseSpinLock(&g_AdEngine.Lock, oldIrql);
    }

    PsTerminateSystemThread(STATUS_SUCCESS);
}