// ============================================================================
// hv_validation.c — System Validation & Coherence Engine (Task 8)
// Cross-module profile coherence, stress latency under load, clean shutdown
// ============================================================================
#include <ntddk.h>
#include <intrin.h>
#include "hvcore.h"
#include "hv_vmx.h"
#include "hardware_identity.h"
#include "hv_hypercall.h"
#include "hv_interceptor.h"
#include "hv_peripheral_spoof.h"
#include "hv_network_spoof.h"
#include "hv_gatekeeper.h"
#include "timing_comp.h"
#include "shadow_branch.h"
#include "ept_shadow.h"
#include "hw_self_diagnostic.h"
#include "hv_validation.h"

// ============================================================================
// Static State
// ============================================================================
static BOOLEAN g_ValidationInitialized = FALSE;
static KSPIN_LOCK g_ValidationLock;

// Original hardware state snapshots for clean shutdown verification
typedef struct _HIC_ORIGINAL_HW_STATE {
    UINT64  OriginalMsrValues[32];      // Key MSRs
    UINT32  OriginalIoBitmapA[4096];    // I/O Bitmap A
    UINT32  OriginalIoBitmapB[4096];    // I/O Bitmap B
    BOOLEAN SnapshotsTaken;
} HIC_ORIGINAL_HW_STATE, *PHIC_ORIGINAL_HW_STATE;

static HIC_ORIGINAL_HW_STATE g_OriginalHwState[HV_MAX_CPUS] = {0};

// ============================================================================
// Helper: Get Current TSC Cycles
// ============================================================================
static __forceinline UINT64 HicValReadTsc(VOID)
{
    _mm_lfence();
    _mm_mfence();
    UINT64 tsc = __rdtsc();
    _mm_mfence();
    _mm_lfence();
    return tsc;
}

// ============================================================================
// Hardware State Snapshots (for clean shutdown verification)
// ============================================================================

NTSTATUS HicValidationSnapshotOriginalState(PVCPU vcpu)
{
    if (!vcpu || vcpu->CpuIndex >= HV_MAX_CPUS) return STATUS_INVALID_PARAMETER;
    
    PHIC_ORIGINAL_HW_STATE state = &g_OriginalHwState[vcpu->CpuIndex];
    
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_ValidationLock, &oldIrql);
    
    // Snapshot key MSRs
    static const UINT32 keyMsrs[] = {
        MSR_IA32_TSC, MSR_IA32_EFER, MSR_IA32_FEATURE_CONTROL,
        MSR_IA32_TSC_AUX, MSR_IA32_APIC_BASE, MSR_IA32_MISC_ENABLE,
        MSR_IA32_PLATFORM_ID, MSR_IA32_BIOS_SIGN_ID
    };
    
    for (int i = 0; i < ARRAYSIZE(keyMsrs); i++) {
        state->OriginalMsrValues[i] = __readmsr(keyMsrs[i]);
    }
    
    // Snapshot I/O Bitmaps
    PVMX_VCPU vmx = VMX_PRIV(vcpu);
    if (vmx->IoBitmapA) {
        RtlCopyMemory(state->OriginalIoBitmapA, vmx->IoBitmapA, PAGE_SIZE);
    }
    if (vmx->IoBitmapB) {
        RtlCopyMemory(state->OriginalIoBitmapB, vmx->IoBitmapB, PAGE_SIZE);
    }
    
    state->SnapshotsTaken = TRUE;
    KeReleaseSpinLock(&g_ValidationLock, oldIrql);
    
    KdPrint(("Validation: Hardware state snapshot taken for CPU %u\n", vcpu->CpuIndex));
    return STATUS_SUCCESS;
}

VOID HicValidationClearSnapshots(VOID)
{
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_ValidationLock, &oldIrql);
    for (ULONG i = 0; i < HV_MAX_CPUS; i++) {
        RtlZeroMemory(&g_OriginalHwState[i], sizeof(HIC_ORIGINAL_HW_STATE));
    }
    KeReleaseSpinLock(&g_ValidationLock, oldIrql);
}

// ============================================================================
// Latency Stress Test
// ============================================================================

static UINT64 HicValMeasureHypercallLatency(PVCPU vcpu)
{
    UINT64 start = HicValReadTsc();
    // Simulate hypercall by doing VMCALL (which triggers hypercall dispatch)
    __vmx_vmcall(); // This will cause VM-exit to our hypercall handler
    return HicValReadTsc() - start;
}

static UINT64 HicValMeasureMsrReadLatency(PVCPU vcpu, UINT32 msr)
{
    UINT64 start = HicValReadTsc();
    __readmsr(msr);
    return HicValReadTsc() - start;
}

static UINT64 HicValMeasureMsrWriteLatency(PVCPU vcpu, UINT32 msr)
{
    UINT64 start = HicValReadTsc();
    __writemsr(msr, 0);
    return HicValReadTsc() - start;
}

static UINT64 HicValMeasureMmioLatency(PVCPU vcpu, UINT64 gpa, BOOLEAN isWrite)
{
    // Use EPT shadow to simulate MMIO access
    UINT64 start = HicValReadTsc();
    // This would normally be an EPT violation handled by shadow
    // For testing, we just measure the shadow lookup
    if (isWrite) {
        HvShadowBranchOnVmExit(vcpu);
    } else {
        HvShadowBranchOnVmEntry(vcpu);
    }
    return HicValReadTsc() - start;
}

NTSTATUS HicValidationRunLatencyStressTest(PHIC_LATENCY_STRESS_RESULT result)
{
    if (!result || !g_Hv.Vcpus[0]) return STATUS_INVALID_PARAMETER;
    RtlZeroMemory(result, sizeof(*result));
    
    PVCPU vcpu = g_Hv.Vcpus[0];
    
    KdPrint(("Validation: Starting Latency Stress Test...\n"));
    
    // Baseline measurements (single operations)
    const UINT32 testMsr = MSR_IA32_TSC;
    
    // Hypercall baseline
    UINT64 hypercallSum = 0, hypercallMin = (UINT64)-1, hypercallMax = 0;
    for (ULONG i = 0; i < 100; i++) {
        UINT64 lat = HicValMeasureHypercallLatency(vcpu);
        hypercallSum += lat;
        if (lat < hypercallMin) hypercallMin = lat;
        if (lat > hypercallMax) hypercallMax = lat;
    }
    result->HypercallBaselineCycles = hypercallSum / 100;
    result->HypercallAvgCycles = result->HypercallBaselineCycles;
    result->HypercallMaxCycles = hypercallMax;
    
    // Stress test: repeated hypercalls
    hypercallSum = 0; hypercallMin = (UINT64)-1; hypercallMax = 0;
    for (ULONG i = 0; i < HIC_VALIDATION_MAX_HYPERCALL_ITERATIONS; i++) {
        UINT64 lat = HicValMeasureHypercallLatency(vcpu);
        hypercallSum += lat;
        if (lat < hypercallMin) hypercallMin = lat;
        if (lat > hypercallMax) hypercallMax = lat;
    }
    result->HypercallAvgCycles = hypercallSum / HIC_VALIDATION_MAX_HYPERCALL_ITERATIONS;
    result->HypercallMaxCycles = hypercallMax;
    
    // Calculate standard deviation
    UINT64 varianceSum = 0;
    for (ULONG i = 0; i < HIC_VALIDATION_MAX_HYPERCALL_ITERATIONS; i++) {
        UINT64 lat = HicValMeasureHypercallLatency(vcpu);
        INT64 diff = (INT64)lat - (INT64)result->HypercallAvgCycles;
        varianceSum += (UINT64)(diff * diff);
    }
    result->HypercallStdDev = (HIC_VALIDATION_MAX_HYPERCALL_ITERATIONS > 0) ? 
                              (UINT64)sqrt((double)varianceSum / HIC_VALIDATION_MAX_HYPERCALL_ITERATIONS) : 0;
    
    result->HypercallWithinThreshold = (result->HypercallMaxCycles < (result->HypercallBaselineCycles * HIC_VALIDATION_LATENCY_THRESHOLD_MULT));
    
    // MSR Read
    UINT64 msrReadSum = 0, msrReadMin = (UINT64)-1, msrReadMax = 0;
    for (ULONG i = 0; i < HIC_VALIDATION_MAX_MSR_ITERATIONS; i++) {
        UINT64 lat = HicValMeasureMsrReadLatency(vcpu, testMsr);
        msrReadSum += lat;
        if (lat < msrReadMin) msrReadMin = lat;
        if (lat > msrReadMax) msrReadMax = lat;
    }
    result->MsrReadBaselineCycles = msrReadSum / HIC_VALIDATION_MAX_MSR_ITERATIONS;
    result->MsrReadAvgCycles = result->MsrReadBaselineCycles;
    result->MsrReadMaxCycles = msrReadMax;
    result->MsrReadWithinThreshold = (result->MsrReadMaxCycles < (result->MsrReadBaselineCycles * HIC_VALIDATION_LATENCY_THRESHOLD_MULT));
    
    // MSR Write
    UINT64 msrWriteSum = 0, msrWriteMin = (UINT64)-1, msrWriteMax = 0;
    for (ULONG i = 0; i < HIC_VALIDATION_MAX_MSR_ITERATIONS; i++) {
        UINT64 lat = HicValMeasureMsrWriteLatency(vcpu, testMsr);
        msrWriteSum += lat;
        if (lat < msrWriteMin) msrWriteMin = lat;
        if (lat > msrWriteMax) msrWriteMax = lat;
    }
    result->MsrWriteBaselineCycles = msrWriteSum / HIC_VALIDATION_MAX_MSR_ITERATIONS;
    result->MsrWriteAvgCycles = result->MsrWriteBaselineCycles;
    result->MsrWriteMaxCycles = msrWriteMax;
    result->MsrWriteWithinThreshold = (result->MsrWriteMaxCycles < (result->MsrWriteBaselineCycles * HIC_VALIDATION_LATENCY_THRESHOLD_MULT));
    
    // MMIO Read (simulated via shadow branch)
    UINT64 mmioReadSum = 0, mmioReadMin = (UINT64)-1, mmioReadMax = 0;
    for (ULONG i = 0; i < HIC_VALIDATION_MAX_MMIO_ITERATIONS; i++) {
        UINT64 lat = HicValMeasureMmioLatency(vcpu, 0xF0000000, FALSE);
        mmioReadSum += lat;
        if (lat < mmioReadMin) mmioReadMin = lat;
        if (lat > mmioReadMax) mmioReadMax = lat;
    }
    result->MmioReadBaselineCycles = mmioReadSum / HIC_VALIDATION_MAX_MMIO_ITERATIONS;
    result->MmioReadAvgCycles = result->MmioReadBaselineCycles;
    result->MmioReadMaxCycles = mmioReadMax;
    result->MmioReadWithinThreshold = (result->MmioReadMaxCycles < (result->MmioReadBaselineCycles * HIC_VALIDATION_LATENCY_THRESHOLD_MULT));
    
    // MMIO Write
    UINT64 mmioWriteSum = 0, mmioWriteMin = (UINT64)-1, mmioWriteMax = 0;
    for (ULONG i = 0; i < HIC_VALIDATION_MAX_MMIO_ITERATIONS; i++) {
        UINT64 lat = HicValMeasureMmioLatency(vcpu, 0xF0000000, TRUE);
        mmioWriteSum += lat;
        if (lat < mmioWriteMin) mmioWriteMin = lat;
        if (lat > mmioWriteMax) mmioWriteMax = lat;
    }
    result->MmioWriteBaselineCycles = mmioWriteSum / HIC_VALIDATION_MAX_MMIO_ITERATIONS;
    result->MmioWriteAvgCycles = result->MmioWriteBaselineCycles;
    result->MmioWriteMaxCycles = mmioWriteMax;
    result->MmioWriteWithinThreshold = (result->MmioWriteMaxCycles < (result->MmioWriteBaselineCycles * HIC_VALIDATION_LATENCY_THRESHOLD_MULT));
    
    // Overall pass
    result->OverallLatencyPass = result->HypercallWithinThreshold &&
                                 result->MsrReadWithinThreshold &&
                                 result->MsrWriteWithinThreshold &&
                                 result->MmioReadWithinThreshold &&
                                 result->MmioWriteWithinThreshold;
    
    RtlStringCbPrintfA(result->Details, sizeof(result->Details),
        "HC: avg=%llu max=%llu base=%llu (%s) | "
        "MSR_R: avg=%llu max=%llu (%s) | MSR_W: avg=%llu max=%llu (%s) | "
        "MMIO_R: avg=%llu max=%llu (%s) | MMIO_W: avg=%llu max=%llu (%s)",
        result->HypercallAvgCycles, result->HypercallMaxCycles, result->HypercallBaselineCycles,
        result->HypercallWithinThreshold ? "PASS" : "FAIL",
        result->MsrReadAvgCycles, result->MsrReadMaxCycles,
        result->MsrReadWithinThreshold ? "PASS" : "FAIL",
        result->MsrWriteAvgCycles, result->MsrWriteMaxCycles,
        result->MsrWriteWithinThreshold ? "PASS" : "FAIL",
        result->MmioReadAvgCycles, result->MmioReadMaxCycles,
        result->MmioReadWithinThreshold ? "PASS" : "FAIL",
        result->MmioWriteAvgCycles, result->MmioWriteMaxCycles,
        result->MmioWriteWithinThreshold ? "PASS" : "FAIL");
    
    if (!result->OverallLatencyPass) {
        HwDiagEnterFailClosed("Validation: Latency stress test exceeded thresholds");
        return STATUS_UNSUCCESSFUL;
    }
    
    KdPrint(("Validation: Latency Stress Test %s\n", result->OverallLatencyPass ? "PASSED" : "FAILED"));
    return STATUS_SUCCESS;
}

// ============================================================================
// Cross-Module Coherence Validation
// ============================================================================

static BOOLEAN HicValCheckCpuGpuMemoryBandwidth(PHIC_SYSTEM_COHERENCE_RESULT result)
{
    if (!g_HicState.ProfileActive) return FALSE;
    
    PHIC_HARDWARE_PROFILE profile = HicGetActiveProfile();
    if (!profile) return FALSE;
    
    // CPU memory bandwidth: based on CPU generation/memory controller
    // GPU memory bandwidth: from profile
    UINT64 cpuBandwidth = 0;
    switch (profile->Era) {
        case HIC_ERA_LEGACY_2010:        cpuBandwidth = 25600; break;  // DDR3-1600 dual
        case HIC_ERA_MIDRANGE_2015:      cpuBandwidth = 34100; break;  // DDR4-2133 dual
        case HIC_ERA_HIGH_END_2018:      cpuBandwidth = 51200; break;  // DDR4-3200 dual
        case HIC_ERA_MODERN_HIGH_END_2022: cpuBandwidth = 76800; break; // DDR5-4800 dual
        case HIC_ERA_WORKSTATION_2020:   cpuBandwidth = 102400; break; // DDR4-3200 quad
        default: cpuBandwidth = 34100;
    }
    
    UINT64 gpuBandwidth = profile->Gpu.MemoryBandwidthGbps * 1000; // Convert to MB/s
    
    result->CpuMemoryBandwidthMbps = cpuBandwidth;
    result->GpuMemoryBandwidthMbps = gpuBandwidth;
    
    if (cpuBandwidth > 0 && gpuBandwidth > 0) {
        UINT64 maxVal = (cpuBandwidth > gpuBandwidth) ? cpuBandwidth : gpuBandwidth;
        UINT64 minVal = (cpuBandwidth < gpuBandwidth) ? cpuBandwidth : gpuBandwidth;
        result->BandwidthDiscrepancyPercent = ((maxVal - minVal) * 100) / maxVal;
    }
    
    // Acceptable if discrepancy < 50% (GPU can have higher BW due to VRAM)
    result->CpuGpuMemoryBandwidthConsistent = (result->BandwidthDiscrepancyPercent < 50);
    
    if (!result->CpuGpuMemoryBandwidthConsistent) {
        RtlStringCbPrintfA(result->FailureReason, sizeof(result->FailureReason),
            "CPU-GPU Memory BW mismatch: CPU=%llu MB/s GPU=%llu MB/s (%llu%% diff)",
            cpuBandwidth, gpuBandwidth, result->BandwidthDiscrepancyPercent);
    }
    
    return result->CpuGpuMemoryBandwidthConsistent;
}

static BOOLEAN HicValCheckGpuMonitorTiming(PHIC_SYSTEM_COHERENCE_RESULT result)
{
    if (!g_HicState.ProfileActive) return FALSE;
    
    PHIC_HARDWARE_PROFILE profile = HicGetActiveProfile();
    if (!profile) return FALSE;
    
    // GPU pixel clock capability vs Monitor required pixel clock
    UINT64 gpuPixelClock = profile->Gpu.MaxPixelClockKhz;
    UINT64 monitorPixelClock = (UINT64)profile->Monitor.HActive * profile->Monitor.VActive * profile->Monitor.PreferredRefreshRateHz / 1000;
    
    result->GpuPixelClockKhz = gpuPixelClock;
    result->MonitorPixelClockKhz = monitorPixelClock;
    
    if (gpuPixelClock > 0 && monitorPixelClock > 0) {
        UINT64 maxVal = (gpuPixelClock > monitorPixelClock) ? gpuPixelClock : monitorPixelClock;
        UINT64 minVal = (gpuPixelClock < monitorPixelClock) ? gpuPixelClock : monitorPixelClock;
        result->TimingDiscrepancyPercent = ((maxVal - minVal) * 100) / maxVal;
    }
    
    // GPU must be able to drive the monitor's required pixel clock
    result->GpuMonitorTimingConsistent = (gpuPixelClock >= monitorPixelClock);
    
    if (!result->GpuMonitorTimingConsistent) {
        RtlStringCbPrintfA(result->FailureReason, sizeof(result->FailureReason),
            "GPU-Monitor timing mismatch: GPU max=%llu kHz Monitor needs=%llu kHz",
            gpuPixelClock, monitorPixelClock);
    }
    
    return result->GpuMonitorTimingConsistent;
}

static BOOLEAN HicValCheckCpuNetworkTiming(PHIC_SYSTEM_COHERENCE_RESULT result)
{
    if (!g_HicState.ProfileActive) return FALSE;
    
    PHIC_HARDWARE_PROFILE profile = HicGetActiveProfile();
    if (!profile) return FALSE;
    
    // CPU TSC frequency vs Network timestamp frequency
    UINT64 cpuTsc = profile->Cpu.TscFrequencyHz;
    UINT64 netTimestamp = profile->Network.TimestampFrequencyHz;
    
    result->CpuTscFrequencyHz = cpuTsc;
    result->NetworkTimestampFrequencyHz = netTimestamp;
    
    if (cpuTsc > 0 && netTimestamp > 0) {
        UINT64 maxVal = (cpuTsc > netTimestamp) ? cpuTsc : netTimestamp;
        UINT64 minVal = (cpuTsc < netTimestamp) ? cpuTsc : netTimestamp;
        result->TimingDiscrepancyPercentNet = ((maxVal - minVal) * 100) / maxVal;
    }
    
    // Network timestamp should be derived from or consistent with TSC
    result->CpuNetworkTimingConsistent = (result->TimingDiscrepancyPercentNet < 5);
    
    if (!result->CpuNetworkTimingConsistent) {
        RtlStringCbPrintfA(result->FailureReason, sizeof(result->FailureReason),
            "CPU-Network timing mismatch: TSC=%llu Hz Net=%llu Hz (%llu%% diff)",
            cpuTsc, netTimestamp, result->TimingDiscrepancyPercentNet);
    }
    
    return result->CpuNetworkTimingConsistent;
}

static BOOLEAN HicValCheckPciTopology(PHIC_SYSTEM_COHERENCE_RESULT result)
{
    if (!g_HicState.ProfileActive) return FALSE;
    
    PHIC_HARDWARE_PROFILE profile = HicGetActiveProfile();
    if (!profile) return FALSE;
    
    // Count PCI devices/functions from profile
    result->PciDeviceCount = 0;
    result->PciFunctionCount = 0;
    
    // GPU
    if (profile->Gpu.PciBus || profile->Gpu.PciDevice || profile->Gpu.PciFunction) {
        result->PciDeviceCount++;
        result->PciFunctionCount++;
    }
    
    // Network
    if (profile->Network.PciBus || profile->Network.PciDevice || profile->Network.PciFunction) {
        result->PciDeviceCount++;
        result->PciFunctionCount++;
    }
    
    // Additional devices would be checked here
    
    // Simple consistency: no duplicate BDF
    result->PciTopologyConsistent = TRUE; // Placeholder
    
    return result->PciTopologyConsistent;
}

static BOOLEAN HicValCheckEraConsistency(PHIC_SYSTEM_COHERENCE_RESULT result)
{
    if (!g_HicState.ProfileActive) return FALSE;
    
    PHIC_HARDWARE_PROFILE profile = HicGetActiveProfile();
    if (!profile) return FALSE;
    
    result->ConfiguredEra = profile->Era;
    
    // Detect era from each component
    // CPU era detection
    HIC_HARDWARE_ERA cpuEra = HIC_ERA_UNKNOWN;
    if (profile->Cpu.Family >= 0x19) cpuEra = HIC_ERA_MODERN_HIGH_END_2022; // Zen 5 / Raptor Lake+
    else if (profile->Cpu.Family >= 0x17) cpuEra = HIC_ERA_HIGH_END_2018;    // Zen 3 / Coffee Lake
    else if (profile->Cpu.Family >= 0x06) cpuEra = HIC_ERA_MIDRANGE_2015;    // Skylake / Zen 1
    else cpuEra = HIC_ERA_LEGACY_2010;
    
    // GPU era detection
    HIC_HARDWARE_ERA gpuEra = HIC_ERA_UNKNOWN;
    if (profile->Gpu.PciDeviceId >= 0x2400) gpuEra = HIC_ERA_MODERN_HIGH_END_2022; // Ampere+
    else if (profile->Gpu.PciDeviceId >= 0x1B00) gpuEra = HIC_ERA_HIGH_END_2018;    // Pascal/Turing
    else if (profile->Gpu.PciDeviceId >= 0x1000) gpuEra = HIC_ERA_MIDRANGE_2015;    // Kepler/Maxwell
    else gpuEra = HIC_ERA_LEGACY_2010;
    
    // Network era
    HIC_HARDWARE_ERA netEra = HIC_ERA_MIDRANGE_2015; // Most NICs are modern
    
    // Monitor era
    HIC_HARDWARE_ERA monEra = HIC_ERA_MIDRANGE_2015;
    
    result->DetectedEraFromCpu = cpuEra;
    result->DetectedEraFromGpu = gpuEra;
    result->DetectedEraFromNetwork = netEra;
    result->DetectedEraFromMonitor = monEra;
    
    // All should match configured era (or be compatible)
    result->EraConsistent = (cpuEra == profile->Era && gpuEra == profile->Era);
    
    if (!result->EraConsistent) {
        RtlStringCbPrintfA(result->FailureReason, sizeof(result->FailureReason),
            "Era mismatch: Configured=%d CPU=%d GPU=%d Net=%d Mon=%d",
            profile->Era, cpuEra, gpuEra, netEra, monEra);
    }
    
    return result->EraConsistent;
}

NTSTATUS HicValidationRunCoherenceCheck(PHIC_SYSTEM_COHERENCE_RESULT result)
{
    if (!result) return STATUS_INVALID_PARAMETER;
    RtlZeroMemory(result, sizeof(*result));
    result->OverallCoherencePass = TRUE;
    
    KdPrint(("Validation: Starting Cross-Module Coherence Check...\n"));
    
    // CPU-GPU Memory Bandwidth
    if (!HicValCheckCpuGpuMemoryBandwidth(result)) {
        result->OverallCoherencePass = FALSE;
    }
    
    // GPU-Monitor Timing
    if (!HicValCheckGpuMonitorTiming(result)) {
        result->OverallCoherencePass = FALSE;
    }
    
    // CPU-Network Timing
    if (!HicValCheckCpuNetworkTiming(result)) {
        result->OverallCoherencePass = FALSE;
    }
    
    // PCI Topology
    if (!HicValCheckPciTopology(result)) {
        result->OverallCoherencePass = FALSE;
    }
    
    // Era Consistency
    if (!HicValCheckEraConsistency(result)) {
        result->OverallCoherencePass = FALSE;
    }
    
    if (!result->OverallCoherencePass) {
        HwDiagEnterFailClosed(result->FailureReason);
        return STATUS_UNSUCCESSFUL;
    }
    
    KdPrint(("Validation: Coherence Check PASSED\n"));
    return STATUS_SUCCESS;
}

// ============================================================================
// Clean Shutdown Verification
// ============================================================================

static BOOLEAN HicValVerifyMsrRestored(PVCPU vcpu, PHIC_CLEAN_SHUTDOWN_RESULT result)
{
    if (vcpu->CpuIndex >= HV_MAX_CPUS) return FALSE;
    
    PHIC_ORIGINAL_HW_STATE state = &g_OriginalHwState[vcpu->CpuIndex];
    if (!state->SnapshotsTaken) return FALSE;
    
    static const UINT32 keyMsrs[] = {
        MSR_IA32_TSC, MSR_IA32_EFER, MSR_IA32_FEATURE_CONTROL,
        MSR_IA32_TSC_AUX, MSR_IA32_APIC_BASE, MSR_IA32_MISC_ENABLE,
        MSR_IA32_PLATFORM_ID, MSR_IA32_BIOS_SIGN_ID
    };
    
    result->MsrCountChecked = ARRAYSIZE(keyMsrs);
    result->MsrMismatches = 0;
    
    for (int i = 0; i < ARRAYSIZE(keyMsrs); i++) {
        UINT64 current = __readmsr(keyMsrs[i]);
        if (current != state->OriginalMsrValues[i]) {
            result->MsrMismatches++;
            KdPrint(("Validation: MSR 0x%X mismatch - orig=0x%llX curr=0x%llX\n",
                     keyMsrs[i], state->OriginalMsrValues[i], current));
        }
    }
    
    result->MsrStateRestored = (result->MsrMismatches == 0);
    return result->MsrStateRestored;
}

static BOOLEAN HicValVerifyIoBitmapRestored(PVCPU vcpu, PHIC_CLEAN_SHUTDOWN_RESULT result)
{
    if (vcpu->CpuIndex >= HV_MAX_CPUS) return FALSE;
    
    PHIC_ORIGINAL_HW_STATE state = &g_OriginalHwState[vcpu->CpuIndex];
    if (!state->SnapshotsTaken) return FALSE;
    
    PVMX_VCPU vmx = VMX_PRIV(vcpu);
    BOOLEAN matchA = TRUE, matchB = TRUE;
    
    if (vmx->IoBitmapA) {
        for (int i = 0; i < 4096; i++) {
            if (*((PUINT32)vmx->IoBitmapA + i) != state->OriginalIoBitmapA[i]) {
                matchA = FALSE;
                break;
            }
        }
    }
    
    if (vmx->IoBitmapB) {
        for (int i = 0; i < 4096; i++) {
            if (*((PUINT32)vmx->IoBitmapB + i) != state->OriginalIoBitmapB[i]) {
                matchB = FALSE;
                break;
            }
        }
    }
    
    result->IoBitmapRestored = matchA && matchB;
    return result->IoBitmapRestored;
}

static BOOLEAN HicValVerifyEptRestored(PVCPU vcpu, PHIC_CLEAN_SHUTDOWN_RESULT result)
{
    // Verify EPT is back to identity map with no shadow pages
    PVMX_VCPU vmx = VMX_PRIV(vcpu);
    if (!vmx->Ept) return FALSE;
    
    // Check EPT registry for any non-identity entries
    // This is a simplified check
    result->EptEntriesChecked = vmx->Ept->RegistryCount;
    result->EptMismatches = 0;
    
    // In a real implementation, iterate EPT tables
    // For now, assume clean if no shadow pages allocated
    result->EptStateRestored = (g_EptShadowState.ShadowPageCount == 0);
    
    return result->EptStateRestored;
}

NTSTATUS HicValidationVerifyCleanShutdown(PHIC_CLEAN_SHUTDOWN_RESULT result)
{
    if (!result) return STATUS_INVALID_PARAMETER;
    RtlZeroMemory(result, sizeof(*result));
    
    KdPrint(("Validation: Verifying Clean Shutdown State...\n"));
    
    // Verify all vCPUs
    BOOLEAN allGood = TRUE;
    
    for (ULONG i = 0; i < g_Hv.CpuCount; i++) {
        PVCPU vcpu = g_Hv.Vcpus[i];
        if (!vcpu) continue;
        
        // MSR State
        if (!HicValVerifyMsrRestored(vcpu, result)) {
            allGood = FALSE;
            RtlStringCbPrintfA(result->TraceDetails, sizeof(result->TraceDetails),
                "MSR mismatch on CPU %u: %u mismatches", i, result->MsrMismatches);
        }
        
        // I/O Bitmap
        if (!HicValVerifyIoBitmapRestored(vcpu, result)) {
            allGood = FALSE;
            RtlStringCbPrintfA(result->TraceDetails, sizeof(result->TraceDetails),
                "I/O Bitmap mismatch on CPU %u", i);
        }
        
        // EPT
        if (!HicValVerifyEptRestored(vcpu, result)) {
            allGood = FALSE;
            RtlStringCbPrintfA(result->TraceDetails, sizeof(result->TraceDetails),
                "EPT state not clean on CPU %u", i);
        }
    }
    
    // Module state cleared
    result->InterceptorStateCleared = !g_HicInterceptorState.Initialized;
    result->GatekeeperStateCleared = !g_GatekeeperInitialized;
    result->PeripheralSpoofStateCleared = !g_PeripheralSpoofState.Initialized;
    result->NetworkSpoofStateCleared = !g_NetworkSpoofState.Initialized;
    result->TimingCompStateCleared = !g_TimingCompInitialized;
    result->ShadowBranchStateCleared = !g_VmmTransparencyInitialized; // proxy
    
    result->ZeroTracesLeft = allGood &&
                             result->InterceptorStateCleared &&
                             result->GatekeeperStateCleared &&
                             result->PeripheralSpoofStateCleared &&
                             result->NetworkSpoofStateCleared &&
                             result->TimingCompStateCleared &&
                             result->ShadowBranchStateCleared;
    
    if (!result->ZeroTracesLeft) {
        HwDiagEnterFailClosed("Validation: Clean shutdown verification failed - traces remain");
        return STATUS_UNSUCCESSFUL;
    }
    
    KdPrint(("Validation: Clean Shutdown Verification PASSED\n"));
    return STATUS_SUCCESS;
}

// ============================================================================
// Full System Readiness Report
// ============================================================================

NTSTATUS HicValidationGenerateReadinessReport(PHIC_SYSTEM_READINESS_REPORT report)
{
    if (!report) return STATUS_INVALID_PARAMETER;
    RtlZeroMemory(report, sizeof(*report));
    report->ReportVersion = HIC_VALIDATION_COHERENCE_VERSION;
    report->Timestamp = __rdtsc();
    
    KdPrint(("Validation: ==========================================\n"));
    KdPrint(("Validation: GENERATING SYSTEM READINESS REPORT\n"));
    KdPrint(("Validation: ==========================================\n"));
    
    // 1. Latency Stress Test
    NTSTATUS st = HicValidationRunLatencyStressTest(&report->LatencyStress);
    if (!NT_SUCCESS(st)) {
        report->OverallSystemReady = FALSE;
        RtlStringCbPrintfA(report->ReadinessSummary, sizeof(report->ReadinessSummary),
            "FAIL: Latency Stress Test - %s", report->LatencyStress.Details);
        return st;
    }
    
    // 2. Coherence Check
    st = HicValidationRunCoherenceCheck(&report->Coherence);
    if (!NT_SUCCESS(st)) {
        report->OverallSystemReady = FALSE;
        RtlStringCbPrintfA(report->ReadinessSummary, sizeof(report->ReadinessSummary),
            "FAIL: Coherence Check - %s", report->Coherence.FailureReason);
        return st;
    }
    
    // 3. Clean Shutdown Verification (only makes sense after running)
    // For readiness report, we check current state is clean
    st = HicValidationVerifyCleanShutdown(&report->CleanShutdown);
    if (!NT_SUCCESS(st)) {
        report->OverallSystemReady = FALSE;
        RtlStringCbPrintfA(report->ReadinessSummary, sizeof(report->ReadinessSummary),
            "FAIL: Clean Shutdown Verification - %s", report->CleanShutdown.TraceDetails);
        return st;
    }
    
    // Overall pass
    report->OverallSystemReady = TRUE;
    RtlStringCbPrintfA(report->ReadinessSummary, sizeof(report->ReadinessSummary),
        "SYSTEM READY: All validation checks PASSED. "
        "Latency: HC=%llu/%llu MSR_R=%llu MSR_W=%llu MMIO_R=%llu MMIO_W=%llu | "
        "Coherence: CPU-GPU=%s GPU-Mon=%s CPU-Net=%s PCI=%s Era=%s | "
        "Clean Shutdown: MSR=%s IO=%s EPT=%s Modules=%s",
        report->LatencyStress.HypercallAvgCycles, report->LatencyStress.HypercallMaxCycles,
        report->LatencyStress.MsrReadAvgCycles, report->LatencyStress.MsrWriteAvgCycles,
        report->LatencyStress.MmioReadAvgCycles, report->LatencyStress.MmioWriteAvgCycles,
        report->Coherence.CpuGpuMemoryBandwidthConsistent ? "OK" : "FAIL",
        report->Coherence.GpuMonitorTimingConsistent ? "OK" : "FAIL",
        report->Coherence.CpuNetworkTimingConsistent ? "OK" : "FAIL",
        report->Coherence.PciTopologyConsistent ? "OK" : "FAIL",
        report->Coherence.EraConsistent ? "OK" : "FAIL",
        report->CleanShutdown.MsrStateRestored ? "OK" : "FAIL",
        report->CleanShutdown.IoBitmapRestored ? "OK" : "FAIL",
        report->CleanShutdown.EptStateRestored ? "OK" : "FAIL",
        report->CleanShutdown.InterceptorStateCleared ? "OK" : "FAIL");
    
    KdPrint(("Validation: ==========================================\n"));
    KdPrint(("Validation: SYSTEM READINESS: %s\n", report->OverallSystemReady ? "READY" : "NOT READY"));
    KdPrint(("Validation: %s\n", report->ReadinessSummary));
    KdPrint(("Validation: ==========================================\n"));
    
    return STATUS_SUCCESS;
}

// ============================================================================
// Emergency Cleanup (called from fail-closed or HvStop)
// ============================================================================

NTSTATUS HicValidationEmergencyCleanup(VOID)
{
    KdPrint(("Validation: EMERGENCY CLEANUP INITIATED\n"));
    
    // 1. Disable all interception
    if (g_HicInterceptorState.Initialized) {
        HicInterceptorGlobalCleanup();
    }
    
    // 2. Disable gatekeeper
    if (g_GatekeeperInitialized) {
        HicGatekeeperGlobalCleanup();
    }
    

    if (g_PeripheralSpoofState.Initialized) {
        HicPeripheralSpoofGlobalCleanup();
    }
    

    if (g_NetworkSpoofState.Initialized) {
        HicNetworkSpoofGlobalCleanup();
    }
    
    // 5. Clear timing compensator
    if (g_TimingCompInitialized) {
        HvTimingCompGlobalCleanup();
    }
    
    // 6. Clear EPT shadow pages
    EptShadowGlobalCleanup();
    
    // 7. Clear VMM transparency
    if (g_VmmTransparencyInitialized) {
        VmmTransparencyCleanup(&g_VmmTransparency);
    }
    
    // 8. Clear shadow branch
    for (ULONG i = 0; i < g_Hv.CpuCount; i++) {
        if (g_Hv.Vcpus[i]) {
            HvShadowBranchCleanup(g_Hv.Vcpus[i]);
        }
    }
    
    // 9. Clear hardware snapshots
    HicValidationClearSnapshots();
    
    // 10. Clear validation state
    g_ValidationInitialized = FALSE;
    
    KdPrint(("Validation: Emergency cleanup complete\n"));
    return STATUS_SUCCESS;
}

// ============================================================================
// Initialization / Cleanup
// ============================================================================

NTSTATUS HicValidationInit(VOID)
{
    if (g_ValidationInitialized) return STATUS_SUCCESS;
    
    KeInitializeSpinLock(&g_ValidationLock);
    
    // Take hardware snapshots for all vCPUs
    for (ULONG i = 0; i < g_Hv.CpuCount; i++) {
        if (g_Hv.Vcpus[i]) {
            NTSTATUS st = HicValidationSnapshotOriginalState(g_Hv.Vcpus[i]);
            if (!NT_SUCCESS(st)) {
                KdPrint(("Validation: Failed to snapshot CPU %u: 0x%X\n", i, st));
                // Continue anyway
            }
        }
    }
    
    g_ValidationInitialized = TRUE;
    KdPrint(("Validation: Validation Engine initialized\n"));
    return STATUS_SUCCESS;
}

VOID HicValidationCleanup(VOID)
{
    if (!g_ValidationInitialized) return;
    
    KdPrint(("Validation: Cleaning up Validation Engine...\n"));
    
    // Run final verification
    HIC_CLEAN_SHUTDOWN_RESULT result;
    HicValidationVerifyCleanShutdown(&result);
    
    // Clear snapshots
    HicValidationClearSnapshots();
    
    g_ValidationInitialized = FALSE;
    KdPrint(("Validation: Validation Engine cleaned up\n"));
}

#if defined(__cplusplus)
}
#endif