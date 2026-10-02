// ============================================================================
// hv_stress_test.h — P5d: Stress Test Framework for Side-Channel Evasion
// Validates resistance against timing/cache side-channel detection.
// ============================================================================
#pragma once

#include "hvdef.h"

#if defined(__cplusplus)
extern "C" {
#endif

#pragma pack(push, 1)

// ============================================================================
// Stress Test Constants
// ============================================================================
#define STRESS_TEST_DRIFT_DURATION_MS      5000   // 5 seconds drift test
#define STRESS_TEST_MAX_ITERATIONS         100000 // Max iterations for cache test
#define STRESS_TEST_WARMUP_ITERATIONS      1000   // Warmup iterations
#define STRESS_TEST_CACHE_WAYS             64     // Cache ways to test
#define STRESS_TEST_CACHE_LINE_SIZE        64     // Cache line size
#define STRESS_TEST_MAX_JITTER_INJECT      100    // Max jitter cycles to inject

// ============================================================================
// Result Structures
// ============================================================================

typedef struct _STRESS_TSC_DRIFT_RESULT {
    BOOLEAN TscScalingSupported;
    BOOLEAN TscScalingActive;
    BOOLEAN DriftWithinThreshold;
    UINT64 TscFrequencyHz;
    UINT64 InitialTscOffset;
    UINT64 MaxDriftCycles;
    UINT64 AvgDriftPerMs;
    CHAR Details[512];
} STRESS_TSC_DRIFT_RESULT, *PSTRESS_TSC_DRIFT_RESULT;

typedef struct _STRESS_CACHE_LATENCY_RESULT {
    UINT64 CacheHitLatencyAvg;
    UINT64 CacheHitLatencyMin;
    UINT64 CacheHitLatencyMax;
    UINT64 CacheMissLatencyAvg;
    UINT64 CacheMissLatencyMin;
    UINT64 CacheMissLatencyMax;
    UINT64 HitMissRatio;           // Ratio * 10000 (basis points)
    BOOLEAN GuestHostGapAcceptable;
    CHAR Details[512];
} STRESS_CACHE_LATENCY_RESULT, *PSTRESS_CACHE_LATENCY_RESULT;

typedef struct _STRESS_JITTER_INJECTION_RESULT {
    UINT64 BaselineLatency;
    UINT64 JitterInjectedCycles;
    UINT64 JitterVariance;
    BOOLEAN ShadowTimingActive;
    CHAR Details[512];
} STRESS_JITTER_INJECTION_RESULT, *PSTRESS_JITTER_INJECTION_RESULT;

typedef struct _STRESS_TEST_REPORT {
    UINT32 TestVersion;
    UINT64 Timestamp;
    BOOLEAN OverallPass;
    STRESS_TSC_DRIFT_RESULT TscDrift;
    STRESS_CACHE_LATENCY_RESULT CacheLatency;
    STRESS_JITTER_INJECTION_RESULT JitterInjection;
    CHAR FailureReason[512];
} STRESS_TEST_REPORT, *PSTRESS_TEST_REPORT;

#pragma pack(pop)

// ============================================================================
// Public API
// ============================================================================

// TSC Drift Test
NTSTATUS HvStressTestTscDrift(PSTRESS_TSC_DRIFT_RESULT result);

// TSC Scaling
BOOLEAN HvStressDetectTscScalingSupport(VOID);
NTSTATUS HvStressConfigureTscScaling(PVCPU vcpu, UINT64 ratio);

// Cache Latency Test
NTSTATUS HvStressTestCacheLatency(PSTRESS_CACHE_LATENCY_RESULT result);

// Shadow Timing / Jitter Injection
VOID HvStressEnableShadowTiming(PVCPU vcpu, BOOLEAN enable);
BOOLEAN HvStressIsShadowTimingActive(PVCPU vcpu);
UINT64 HvStressApplyJitterInjection(PVCPU vcpu, UINT64 baseTsc);
NTSTATUS HvStressTestJitterInjection(PSTRESS_JITTER_INJECTION_RESULT result);

// Full Stress Test Suite
NTSTATUS HvStressRunFullSuite(PSTRESS_TEST_REPORT report);

// Initialization / Cleanup
NTSTATUS HvStressTestInit(PVCPU vcpu);
VOID HvStressTestCleanup(VOID);
BOOLEAN HvStressTestIsRunning(VOID);

#if defined(__cplusplus)
}
#endif