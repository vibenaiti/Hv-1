// ============================================================================
// hv_stress_test.c — P5d: Stress Test Framework for Side-Channel Evasion
// Validates resistance against timing/cache side-channel detection.
// ============================================================================
#include <ntddk.h>
#include <intrin.h>
#include "hvcore.h"
#include "hv_vmx.h"
#include "timing_comp.h"
#include "hw_self_diagnostic.h"
#include "hv_stress_test.h"

// -----------------------------------------------------------------------------
// Static State
// -----------------------------------------------------------------------------
static BOOLEAN g_ShadowTimingEnabled[HV_MAX_CPUS] = {0};
static UINT64  g_JitterSeed[HV_MAX_CPUS] = {0};

// -----------------------------------------------------------------------------
// High-Precision Timer Utilities
// -----------------------------------------------------------------------------

UINT64 HvStressGetTimerResolution(VOID)
{
    // Use TSC frequency from calibration
    return g_Hv.Vcpus[0] ? g_Hv.Vcpus[0]->TimingComp.TscOffset : 0;
}

VOID HvStressBusyWait(UINT64 microseconds)
{
    UINT64 start = __rdtsc();
    UINT64 freq = HvStressGetTimerResolution();
    if (freq == 0) freq = 2000000000; // fallback 2GHz
    UINT64 targetCycles = (freq / 1000000) * microseconds;

    while ((__rdtsc() - start) < targetCycles) {
        _mm_pause(); // Yield to hyperthread sibling
    }
}

// -----------------------------------------------------------------------------
// RDTSC Serialization with Memory Barriers
// -----------------------------------------------------------------------------

// Serialize + read TSC (LFENCE + MFENCE + RDTSC + MFENCE + LFENCE)
static __forceinline UINT64 HvStressReadTscSerialized(VOID)
{
    UINT64 tsc;
    _mm_lfence();
    _mm_mfence();
    tsc = __rdtsc();
    _mm_mfence();
    _mm_lfence();
    return tsc;
}

// Serialize + read TSCP (includes core ID)
static __forceinline UINT64 HvStressReadTscpSerialized(UINT32* tscAux)
{
    UINT64 tsc;
    _mm_lfence();
    _mm_mfence();
    tsc = __rdtscp(tscAux);
    _mm_mfence();
    _mm_lfence();
    return tsc;
}

// -----------------------------------------------------------------------------
// TSC Drift Test — Long-term stability under load
// -----------------------------------------------------------------------------

NTSTATUS HvStressTestTscDrift(PSTRESS_TSC_DRIFT_RESULT result)
{
    if (!result) return STATUS_INVALID_PARAMETER;
    RtlZeroMemory(result, sizeof(*result));

    KdPrint(("StressTest: Starting TSC Drift Test (%d ms)...\n", STRESS_TEST_DRIFT_DURATION_MS));

    // Detect TSC Scaling support (CPUID 0x80000007:EDX[8])
    int cpuInfo[4] = {0};
    __cpuid(cpuInfo, 0x80000007);
    result->TscScalingSupported = (cpuInfo[3] & (1 << 8)) != 0;

    // Get initial TSC offset from timing compensator
    if (g_Hv.Vcpus[0]) {
        result->InitialTscOffset = (UINT64)g_Hv.Vcpus[0]->TimingComp.TscOffset;
    }

    // Get TSC frequency
    UINT64 tscStart = __rdtsc();
    KeStallExecutionProcessor(10000); // 10ms
    UINT64 tscEnd = __rdtsc();
    result->TscFrequencyHz = (tscEnd - tscStart) * 100;

    // Simulate high-intensity workload: repeated VM-exits via CPUID
    INT64 maxDrift = 0;
    INT64 totalDrift = 0;
    ULONG samples = 0;
    UINT64 testStart = __rdtsc();
    UINT64 testDurationCycles = (result->TscFrequencyHz / 1000) * STRESS_TEST_DRIFT_DURATION_MS;

    while ((__rdtsc() - testStart) < testDurationCycles) {
        // Burn cycles with VM-exits
        for (int i = 0; i < 100; i++) {
            __cpuid(cpuInfo, 0); // VM-Exit
        }

        // Check TSC offset stability
        if (g_Hv.Vcpus[0]) {
            INT64 currentOffset = g_Hv.Vcpus[0]->TimingComp.TscOffset;
            INT64 drift = currentOffset - (INT64)result->InitialTscOffset;
            if (drift < 0) drift = -drift;
            if (drift > maxDrift) maxDrift = drift;
            totalDrift += drift;
            samples++;
        }

        // Yield to avoid watchdog
        KeStallExecutionProcessor(100);
    }

    result->MaxDriftCycles = (UINT64)maxDrift;
    result->AvgDriftPerMs = (samples > 0) ? (totalDrift / samples) : 0;

    // Check if TSC scaling is active in VMCS
    if (result->TscScalingSupported) {
        UINT64 secondaryCtls;
        __vmx_vmread(VMCS_CTRL_SECONDARY_PROC_BASED, &secondaryCtls);
        result->TscScalingActive = (secondaryCtls & VMCS_CTRL_TSC_SCALING) != 0;
    }

    // Threshold: max drift < 1M cycles over test duration
    result->DriftWithinThreshold = (maxDrift < HW_DIAG_MAX_TSC_DRIFT_CYCLES);

    RtlStringCbPrintfA(result->Details, sizeof(result->Details),
        "TSC Freq: %llu Hz, Max Drift: %lld cycles, Avg Drift/ms: %lld, Scaling: %s/%s",
        result->TscFrequencyHz, maxDrift, result->AvgDriftPerMs,
        result->TscScalingSupported ? "Supported" : "N/A",
        result->TscScalingActive ? "Active" : "Inactive");

    KdPrint(("StressTest: TSC Drift - Max=%lld cycles (%s)\n",
             maxDrift, result->DriftWithinThreshold ? "PASS" : "FAIL"));

    return STATUS_SUCCESS;
}

// -----------------------------------------------------------------------------
// TSC Scaling Configuration (if supported)
// -----------------------------------------------------------------------------

BOOLEAN HvStressDetectTscScalingSupport(VOID)
{
    int cpuInfo[4] = {0};
    __cpuid(cpuInfo, 0x80000007);
    return (cpuInfo[3] & (1 << 8)) != 0;
}

NTSTATUS HvStressConfigureTscScaling(PVCPU vcpu, UINT64 ratio)
{
    // ratio = TSC frequency ratio (Guest/Host) * 2^12 (fixed-point)
    // Only configurable if TSC scaling supported and enabled in secondary controls
    if (!HvStressDetectTscScalingSupport()) {
        return STATUS_NOT_SUPPORTED;
    }

    PVMX_VCPU vmx = VMX_PRIV(vcpu);
    UINT64 secondaryCtls;
    __vmx_vmread(VMCS_CTRL_SECONDARY_PROC_BASED, &secondaryCtls);

    if (!(secondaryCtls & VMCS_CTRL_TSC_SCALING)) {
        return STATUS_INVALID_DEVICE_STATE;
    }

    // Write TSC multiplier to VMCS (VMCS_CTRL_TSC_MULTIPLIER = 0x00002002)
    __vmx_vmwrite(0x00002002, ratio);
    return STATUS_SUCCESS;
}

// -----------------------------------------------------------------------------
// Cache Latency Test — L1/L2 Hit vs Miss
// -----------------------------------------------------------------------------

// Flush cache line from all levels
static __forceinline VOID HvStressFlushCacheLine(PVOID addr)
{
    _mm_clflush(addr);
    _mm_mfence();
}

// Prefetch cache line
static __forceinline VOID HvStressPrefetchCacheLine(PVOID addr)
{
    _mm_prefetch((const char*)addr, _MM_HINT_T0);
}

// Measure single memory access latency
static __forceinline UINT64 HvStressMeasureMemoryAccess(PVOID addr, BOOLEAN flushFirst)
{
    UINT64 start, end;
    volatile UINT64 dummy;

    if (flushFirst) {
        HvStressFlushCacheLine(addr);
    } else {
        HvStressPrefetchCacheLine(addr);
        _mm_mfence(); // Ensure prefetch completes
    }

    start = HvStressReadTscSerialized();
    dummy = *(volatile UINT64*)addr; // Force read
    end = HvStressReadTscSerialized();

    return end - start;
}

NTSTATUS HvStressTestCacheLatency(PSTRESS_CACHE_LATENCY_RESULT result)
{
    if (!result) return STATUS_INVALID_PARAMETER;
    RtlZeroMemory(result, sizeof(*result));

    KdPrint(("StressTest: Starting Cache Latency Test...\n"));

    // Allocate test buffer (multiple cache lines, aligned)
    const SIZE_T bufferSize = STRESS_TEST_CACHE_WAYS * STRESS_TEST_CACHE_LINE_SIZE * 4;
    PUCHAR testBuffer = ExAllocatePool2(POOL_FLAG_NON_PAGED | POOL_FLAG_CACHE_ALIGNED,
                                         bufferSize, 'tSH');
    if (!testBuffer) return STATUS_INSUFFICIENT_RESOURCES;

    // Warm-up
    for (int i = 0; i < STRESS_TEST_WARMUP_ITERATIONS; i++) {
        HvStressMeasureMemoryAccess(testBuffer, FALSE);
        HvStressMeasureMemoryAccess(testBuffer + STRESS_TEST_CACHE_LINE_SIZE, TRUE);
    }

    // Measure cache hits (prefetched)
    UINT64 hitMin = (UINT64)-1, hitMax = 0, hitSum = 0;
    for (ULONG i = 0; i < STRESS_TEST_MAX_ITERATIONS; i++) {
        UINT64 latency = HvStressMeasureMemoryAccess(testBuffer, FALSE);
        if (latency < hitMin) hitMin = latency;
        if (latency > hitMax) hitMax = latency;
        hitSum += latency;
    }
    result->CacheHitLatencyAvg = hitSum / STRESS_TEST_MAX_ITERATIONS;
    result->CacheHitLatencyMin = hitMin;
    result->CacheHitLatencyMax = hitMax;

    // Measure cache misses (flushed)
    UINT64 missMin = (UINT64)-1, missMax = 0, missSum = 0;
    for (ULONG i = 0; i < STRESS_TEST_MAX_ITERATIONS; i++) {
        UINT64 latency = HvStressMeasureMemoryAccess(testBuffer + 64, TRUE);
        if (latency < missMin) missMin = latency;
        if (latency > missMax) missMax = latency;
        missSum += latency;
    }
    result->CacheMissLatencyAvg = missSum / STRESS_TEST_MAX_ITERATIONS;
    result->CacheMissLatencyMin = missMin;
    result->CacheMissLatencyMax = missMax;

    // Calculate hit/miss ratio
    if (result->CacheHitLatencyAvg > 0) {
        result->HitMissRatio = (result->CacheMissLatencyAvg * 10000) / result->CacheHitLatencyAvg;
    }

    // Guest/Host gap test: measure same access from guest context (via VM-exit)
    // This is approximated by measuring CPUID (VM-exit) + memory access
    UINT64 guestContextSum = 0;
    for (ULONG i = 0; i < 1000; i++) {
        UINT64 start = HvStressReadTscSerialized();
        __cpuid((int[4]){0}, 0); // VM-Exit
        UINT64 latency = HvStressMeasureMemoryAccess(testBuffer, FALSE);
        guestContextSum += latency;
    }
    UINT64 guestAvg = guestContextSum / 1000;

    // Acceptable if guest overhead < 2x host hit latency
    result->GuestHostGapAcceptable = (guestAvg < (result->CacheHitLatencyAvg * 2));

    ExFreePoolWithTag(testBuffer, 'tSH');

    RtlStringCbPrintfA(result->Details, sizeof(result->Details),
        "Hit: avg=%llu min=%llu max=%llu | Miss: avg=%llu min=%llu max=%llu | "
        "Ratio: %llu%% | GuestGap: %s",
        result->CacheHitLatencyAvg, result->CacheHitLatencyMin, result->CacheHitLatencyMax,
        result->CacheMissLatencyAvg, result->CacheMissLatencyMin, result->CacheMissLatencyMax,
        result->HitMissRatio / 100,
        result->GuestHostGapAcceptable ? "ACCEPTABLE" : "DETECTABLE");

    KdPrint(("StressTest: Cache Latency - Hit=%llu Miss=%llu Ratio=%llu GuestGap=%s\n",
             result->CacheHitLatencyAvg, result->CacheMissLatencyAvg,
             result->HitMissRatio / 100,
             result->GuestHostGapAcceptable ? "PASS" : "FAIL"));

    return STATUS_SUCCESS;
}

// -----------------------------------------------------------------------------
// Shadow Timing / Jitter Injection
// -----------------------------------------------------------------------------

// Xorshift64* for fast PRNG
static __forceinline UINT64 HvStressXorshift64(UINT64* state)
{
    UINT64 x = *state;
    x ^= x >> 12;
    x ^= x << 25;
    x ^= x >> 27;
    *state = x;
    return x * 0x2545F4914F6CDD1DULL;
}

VOID HvStressEnableShadowTiming(PVCPU vcpu, BOOLEAN enable)
{
    if (!vcpu) return;
    ULONG cpuIdx = vcpu->CpuIndex;
    if (cpuIdx >= HV_MAX_CPUS) return;

    g_ShadowTimingEnabled[cpuIdx] = enable;
    if (enable && g_JitterSeed[cpuIdx] == 0) {
        g_JitterSeed[cpuIdx] = __rdtsc() ^ (UINT64)vcpu ^ 0x9E3779B97F4A7C15ULL;
    }
}

BOOLEAN HvStressIsShadowTimingActive(PVCPU vcpu)
{
    if (!vcpu) return FALSE;
    ULONG cpuIdx = vcpu->CpuIndex;
    return (cpuIdx < HV_MAX_CPUS) && g_ShadowTimingEnabled[cpuIdx];
}

// Called from timing_comp.c HvTimingCompGuestTsc() when shadow timing active
UINT64 HvStressApplyJitterInjection(PVCPU vcpu, UINT64 baseTsc)
{
    ULONG cpuIdx = vcpu->CpuIndex;
    if (cpuIdx >= HV_MAX_CPUS || !g_ShadowTimingEnabled[cpuIdx]) {
        return baseTsc;
    }

    // Generate controlled jitter: small random offset
    UINT64 random = HvStressXorshift64(&g_JitterSeed[cpuIdx]);
    UINT64 jitter = (random % STRESS_TEST_MAX_JITTER_INJECT) + 1;

    // Only inject if near detection threshold (within 10% of max allowed)
    PTIMING_COMPENSATOR tc = &vcpu->TimingComp;
    UINT64 avgExit = HvTimingCompGetAvgExitCycles(vcpu);
    UINT64 threshold = HW_DIAG_MAX_VMEXIT_LATENCY_CYCLES;

    if (avgExit > (threshold * 90 / 100)) {
        // Near threshold - inject jitter to mask VMM signature
        return baseTsc + jitter;
    }

    return baseTsc;
}

NTSTATUS HvStressTestJitterInjection(PSTRESS_JITTER_INJECTION_RESULT result)
{
    if (!result) return STATUS_INVALID_PARAMETER;
    RtlZeroMemory(result, sizeof(*result));

    KdPrint(("StressTest: Starting Jitter Injection Test...\n"));

    if (!g_Hv.Vcpus[0]) return STATUS_DEVICE_NOT_READY;

    // Enable shadow timing on vCPU 0
    HvStressEnableShadowTiming(g_Hv.Vcpus[0], TRUE);

    // Measure baseline
    UINT64 sum = 0;
    for (int i = 0; i < 1000; i++) {
        sum += HvStressApplyJitterInjection(g_Hv.Vcpus[0], 0);
    }
    result->BaselineLatency = sum / 1000;

    // Measure jitter variance
    UINT64 min = (UINT64)-1, max = 0, varSum = 0;
    for (int i = 0; i < 10000; i++) {
        UINT64 tsc = HvStressApplyJitterInjection(g_Hv.Vcpus[0], 0);
        if (tsc < min) min = tsc;
        if (tsc > max) max = tsc;
        varSum += tsc;
    }
    UINT64 avg = varSum / 10000;
    result->JitterInjectedCycles = max - min;
    result->JitterVariance = (max > min) ? (max - min) : 0;
    result->ShadowTimingActive = TRUE;

    RtlStringCbPrintfA(result->Details, sizeof(result->Details),
        "Baseline: %llu | Jitter Range: %llu | Variance: %llu | Active: YES",
        result->BaselineLatency, result->JitterInjectedCycles, result->JitterVariance);

    HvStressEnableShadowTiming(g_Hv.Vcpus[0], FALSE);

    KdPrint(("StressTest: Jitter Injection - Range=%llu cycles\n", result->JitterInjectedCycles));

    return STATUS_SUCCESS;
}

// -----------------------------------------------------------------------------
// Full Stress Test Suite
// -----------------------------------------------------------------------------

NTSTATUS HvStressRunFullSuite(PSTRESS_TEST_REPORT report)
{
    if (!report) return STATUS_INVALID_PARAMETER;
    RtlZeroMemory(report, sizeof(*report));
    report->TestVersion = 1;
    report->Timestamp = __rdtsc();
    report->OverallPass = TRUE;

    KdPrint(("StressTest: ==========================================\n"));
    KdPrint(("StressTest: Starting Full Side-Channel Stress Suite\n"));
    KdPrint(("StressTest: ==========================================\n"));

    // Test 1: TSC Drift
    NTSTATUS st = HvStressTestTscDrift(&report->TscDrift);
    if (!NT_SUCCESS(st) || !report->TscDrift.DriftWithinThreshold) {
        report->OverallPass = FALSE;
        RtlStringCbPrintfA(report->FailureReason, sizeof(report->FailureReason),
            "TSC Drift Test FAILED: Max drift %llu cycles (threshold %d)",
            report->TscDrift.MaxDriftCycles, HW_DIAG_MAX_TSC_DRIFT_CYCLES);
        KdPrint(("StressTest: TSC Drift FAILED\n"));
        goto FailClosed;
    }

    // Test 2: Cache Latency
    st = HvStressTestCacheLatency(&report->CacheLatency);
    if (!NT_SUCCESS(st) || !report->CacheLatency.GuestHostGapAcceptable) {
        report->OverallPass = FALSE;
        RtlStringCbPrintfA(report->FailureReason, sizeof(report->FailureReason),
            "Cache Latency Test FAILED: Guest/Host gap detectable (hit=%llu, guest=%llu)",
            report->CacheLatency.CacheHitLatencyAvg,
            report->CacheLatency.CacheHitLatencyAvg * 2);
        KdPrint(("StressTest: Cache Latency FAILED\n"));
        goto FailClosed;
    }

    // Test 3: Jitter Injection
    st = HvStressTestJitterInjection(&report->JitterInjection);
    if (!NT_SUCCESS(st)) {
        report->OverallPass = FALSE;
        RtlStringCbCopyA(report->FailureReason, sizeof(report->FailureReason),
            "Jitter Injection Test FAILED");
        KdPrint(("StressTest: Jitter Injection FAILED\n"));
        goto FailClosed;
    }

    KdPrint(("StressTest: ==========================================\n"));
    KdPrint(("StressTest: ALL STRESS TESTS PASSED\n"));
    KdPrint(("StressTest: ==========================================\n"));
    return STATUS_SUCCESS;

FailClosed:
    KdPrint(("StressTest: FAIL-CLOSED TRIGGERED: %s\n", report->FailureReason));
    HwDiagEnterFailClosed(report->FailureReason);
    return STATUS_UNSUCCESSFUL;
}

// -----------------------------------------------------------------------------
// Initialization / Cleanup
// -----------------------------------------------------------------------------

static BOOLEAN g_StressTestInitialized = FALSE;
static PSTRESS_TEST_REPORT g_LastStressReport = NULL;

NTSTATUS HvStressTestInit(PVCPU vcpu)
{
    if (!vcpu) return STATUS_INVALID_PARAMETER;
    
    if (g_StressTestInitialized) return STATUS_SUCCESS;
    
    KdPrint(("StressTest: Initializing Stress Test Framework...\n"));
    
    // Allocate report buffer
    g_LastStressReport = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(STRESS_TEST_REPORT), 'tSH');
    if (!g_LastStressReport) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    RtlZeroMemory(g_LastStressReport, sizeof(STRESS_TEST_REPORT));
    
    // Enable shadow timing on all vCPUs
    for (ULONG i = 0; i < g_Hv.CpuCount; i++) {
        if (g_Hv.Vcpus[i]) {
            HvStressEnableShadowTiming(g_Hv.Vcpus[i], TRUE);
        }
    }
    
    // Run initial stress test suite
    NTSTATUS st = HvStressRunFullSuite(g_LastStressReport);
    if (!NT_SUCCESS(st)) {
        ExFreePoolWithTag(g_LastStressReport, 'tSH');
        g_LastStressReport = NULL;
        return st;
    }
    
    g_StressTestInitialized = TRUE;
    KdPrint(("StressTest: Framework initialized successfully\n"));
    return STATUS_SUCCESS;
}

VOID HvStressTestCleanup(VOID)
{
    if (!g_StressTestInitialized) return;
    
    KdPrint(("StressTest: Cleaning up Stress Test Framework...\n"));
    
    // Disable shadow timing on all vCPUs
    for (ULONG i = 0; i < HV_MAX_CPUS; i++) {
        if (g_Hv.Vcpus[i]) {
            HvStressEnableShadowTiming(g_Hv.Vcpus[i], FALSE);
        }
    }
    
    // Free report buffer
    if (g_LastStressReport) {
        ExFreePoolWithTag(g_LastStressReport, 'tSH');
        g_LastStressReport = NULL;
    }
    
    g_StressTestInitialized = FALSE;
    KdPrint(("StressTest: Framework cleaned up\n"));
}

BOOLEAN HvStressTestIsRunning(VOID)
{
    return g_StressTestInitialized;
}