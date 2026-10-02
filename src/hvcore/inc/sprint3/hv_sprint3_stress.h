// ============================================================================
// hv_sprint3_stress.h — Sprint 3: Hypervisor Stress & VM-Exit Resilience
// Virtualization Hardening: VM-Exit Storm, EPT Violation Stress, TSC Sync Attack,
// Context Corruption, Interrupt/Exception Storms
// ============================================================================
#pragma once
#include "hvcore.h"
#include "timing_comp.h"
#include "ept_shadow.h"
#include "hv_resilience.h"
#include "hv_vmx.h"

#if defined(__cplusplus)
extern "C" {
#endif

// -----------------------------------------------------------------------------
// Configuration Constants
// -----------------------------------------------------------------------------
#define SPRINT3_MAX_VCPUS               HV_MAX_CPUS
#define SPRINT3_STORM_ITERATIONS        1000000     // 1M VM-Exits per storm test
#define SPRINT3_EPT_STRESS_ITERATIONS   500000      // 500K EPT violations
#define SPRINT3_TSC_SYNC_ITERATIONS     100000      // 100K TSC sync tests
#define SPRINT3_CONTEXT_STORM_ITERS     200000      // 200K context switches
#define SPRINT3_INTERRUPT_STORM_ITERS   100000      // 100K interrupt injections
#define SPRINT3_WARMUP_ITERATIONS       10000       // Warmup before measurement
#define SPRINT3_LATENCY_SAMPLES         10000       // Samples for percentile calc
#define SPRINT3_JITTER_THRESHOLD_CYCLES 5000        // 5K cycles jitter threshold
#define SPRINT3_MAX_LATENCY_CYCLES      100000      // 100K cycles max acceptable
#define SPRINT3_TSC_DRIFT_THRESHOLD     1000000     // 1M cycles max drift

// Test types
typedef enum _SPRINT3_TEST_TYPE {
    SPRINT3_TEST_VMEXIT_STORM       = 0,  // CPUID, RDMSR, INVD, VMCALL storm
    SPRINT3_TEST_EPT_VIOLATION      = 1,  // EPT violation stress
    SPRINT3_TEST_TSC_SYNC_ATTACK    = 2,  // TSC sync / timing attack
    SPRINT3_TEST_CONTEXT_CORRUPTION = 3,  // GPR/segment register corruption
    SPRINT3_TEST_INTERRUPT_STORM    = 4,  // Hardware interrupt/exception storm
    SPRINT3_TEST_COMPOSITE          = 5,  // All tests combined
    SPRINT3_TEST_MAX                = 6
} SPRINT3_TEST_TYPE;

// VM-Exit types for storm testing
typedef enum _SPRINT3_VMEXIT_TRIGGER {
    SPRINT3_TRIGGER_CPUID       = 0,
    SPRINT3_TRIGGER_RDMSR       = 1,
    SPRINT3_TRIGGER_WRMSR       = 2,
    SPRINT3_TRIGGER_INVD        = 3,
    SPRINT3_TRIGGER_VMCALL      = 4,
    SPRINT3_TRIGGER_IO_INSTR    = 5,
    SPRINT3_TRIGGER_CR_ACCESS   = 6,
    SPRINT3_TRIGGER_XSETBV      = 7,
    SPRINT3_TRIGGER_MAX         = 8
} SPRINT3_VMEXIT_TRIGGER;

// Latency tracking (percentiles)
typedef struct _SPRINT3_LATENCY_STATS {
    UINT64 MinCycles;
    UINT64 MaxCycles;
    UINT64 SumCycles;
    UINT64 Count;
    UINT64 P50Cycles;       // Median
    UINT64 P95Cycles;
    UINT64 P99Cycles;
    UINT64 P999Cycles;
    UINT64 StdDevCycles;
    double JitterRatio;     // StdDev / Mean
} SPRINT3_LATENCY_STATS, *PSPRINT3_LATENCY_STATS;

// Per-test result structures
typedef struct _SPRINT3_VMEXIT_STORM_RESULT {
    SPRINT3_LATENCY_STATS OverallLatency;
    SPRINT3_LATENCY_STATS PerTrigger[SPRINT3_TRIGGER_MAX];
    UINT64 TotalExits;
    UINT64 StormDurationMs;
    UINT64 ExitsPerSecond;
    BOOLEAN ThrottleActivated;
    UINT32 MaxThrottleLevel;
    double LatencyStabilityScore;  // 0.0-1.0
    BOOLEAN WithinThreshold;
    CHAR Details[512];
} SPRINT3_VMEXIT_STORM_RESULT, *PSPRINT3_VMEXIT_STORM_RESULT;

typedef struct _SPRINT3_EPT_VIOLATION_RESULT {
    SPRINT3_LATENCY_STATS ViolationLatency;
    SPRINT3_LATENCY_STATS RemapLatency;
    UINT64 TotalViolations;
    UINT64 ShadowPagesServed;
    UINT64 RealDataLeaks;
    UINT64 TlbFlushes;
    double ShadowHitRate;     // 0.0-1.0
    double LeakRate;          // 0.0-1.0 (must be 0)
    BOOLEAN WithinThreshold;
    CHAR Details[512];
} SPRINT3_EPT_VIOLATION_RESULT, *PSPRINT3_EPT_VIOLATION_RESULT;

typedef struct _SPRINT3_TSC_SYNC_RESULT {
    SPRINT3_LATENCY_STATS TscReadLatency;
    UINT64 MaxDriftCycles;
    UINT64 AvgDriftPerMs;
    UINT64 TscOffsetVariance;
    BOOLEAN TscScalingActive;
    BOOLEAN AdaptiveJitterActive;
    BOOLEAN DriftWithinThreshold;
    BOOLEAN SyncConsistent;
    CHAR Details[512];
} SPRINT3_TSC_SYNC_RESULT, *PSPRINT3_TSC_SYNC_RESULT;

typedef struct _SPRINT3_CONTEXT_CORRUPTION_RESULT {
    SPRINT3_LATENCY_STATS ContextSwitchLatency;
    UINT64 RegistersCorrupted;
    UINT64 SegmentRegsCorrupted;
    UINT64 FpuStateCorrupted;
    UINT64 CrRegistersCorrupted;
    UINT64 MsrCorrupted;
    BOOLEAN AtomicSaveRestore;
    BOOLEAN AllRegistersPreserved;
    CHAR Details[512];
} SPRINT3_CONTEXT_CORRUPTION_RESULT, *PSPRINT3_CONTEXT_CORRUPTION_RESULT;

typedef struct _SPRINT3_INTERRUPT_STORM_RESULT {
    SPRINT3_LATENCY_STATS InterruptLatency;
    SPRINT3_LATENCY_STATS ExceptionLatency;
    SPRINT3_LATENCY_STATS NmiLatency;
    UINT64 TotalInterrupts;
    UINT64 TotalExceptions;
    UINT64 TotalNmis;
    UINT64 NestedInterrupts;
    UINT64 InterruptsDuringCriticalSection;
    BOOLEAN CriticalSectionProtected;
    BOOLEAN NoDeadlock;
    BOOLEAN WithinThreshold;
    CHAR Details[512];
} SPRINT3_INTERRUPT_STORM_RESULT, *PSPRINT3_INTERRUPT_STORM_RESULT;

// Full Sprint 3 Report
typedef struct _SPRINT3_STRESS_REPORT {
    UINT64 Timestamp;
    UINT32 ReportVersion;
    UINT32 TestMask;              // Bitmask of tests run
    BOOLEAN OverallPass;
    CHAR FailureReason[1024];

    SPRINT3_VMEXIT_STORM_RESULT       VmExitStorm;
    SPRINT3_EPT_VIOLATION_RESULT      EptViolation;
    SPRINT3_TSC_SYNC_RESULT           TscSync;
    SPRINT3_CONTEXT_CORRUPTION_RESULT ContextCorruption;
    SPRINT3_INTERRUPT_STORM_RESULT    InterruptStorm;

    // Aggregate metrics
    double CompositeResilienceScore;  // 0.0-1.0
    UINT64 TotalTestDurationMs;
    UINT64 TotalVmExitsInduced;
} SPRINT3_STRESS_REPORT, *PSPRINT3_STRESS_REPORT;

// Internal state
typedef struct _SPRINT3_STRESS_ENGINE {
    KSPIN_LOCK Lock;
    BOOLEAN Initialized;
    BOOLEAN Running;
    SPRINT3_TEST_TYPE CurrentTest;
    PVCPU TargetVcpu;
    SPRINT3_STRESS_REPORT LastReport;
    KEVENT StartEvent;
    KEVENT CompleteEvent;
    HANDLE WorkerThread;
    BOOLEAN ThreadShouldStop;
} SPRINT3_STRESS_ENGINE, *PSPRINT3_STRESS_ENGINE;

extern SPRINT3_STRESS_ENGINE g_Sprint3Engine;

// -----------------------------------------------------------------------------
// Public API
// -----------------------------------------------------------------------------

// Initialization / Cleanup
NTSTATUS Sprint3StressInit(VOID);
VOID Sprint3StressCleanup(VOID);

// Individual Test Launchers
NTSTATUS Sprint3RunVmExitStorm(PSPRINT3_VMEXIT_STORM_RESULT result);
NTSTATUS Sprint3RunEptViolationStress(PSPRINT3_EPT_VIOLATION_RESULT result);
NTSTATUS Sprint3RunTscSyncAttack(PSPRINT3_TSC_SYNC_RESULT result);
NTSTATUS Sprint3RunContextCorruptionTest(PSPRINT3_CONTEXT_CORRUPTION_RESULT result);
NTSTATUS Sprint3RunInterruptStorm(PSPRINT3_INTERRUPT_STORM_RESULT result);

// Composite Test
NTSTATUS Sprint3RunFullSuite(PSPRINT3_STRESS_REPORT report);

// Configuration
VOID Sprint3SetVmExitStormConfig(UINT64 iterations, UINT32 triggersMask);
VOID Sprint3SetEptStressConfig(UINT64 iterations, UINT64 targetGpaRange);
VOID Sprint3SetTscSyncConfig(UINT64 iterations, BOOLEAN enableScaling);
VOID Sprint3SetContextTestConfig(UINT64 iterations, BOOLEAN testFpu, BOOLEAN testSegments);
VOID Sprint3SetInterruptStormConfig(UINT64 iterations, BOOLEAN testNmi, BOOLEAN testNested);

// Report Access
VOID Sprint3GetLastReport(PSPRINT3_STRESS_REPORT report);
BOOLEAN Sprint3IsRunning(VOID);
SPRINT3_TEST_TYPE Sprint3GetCurrentTest(VOID);

// Utility: Latency statistics calculation
VOID Sprint3CalcLatencyStats(UINT64* samples, UINT32 count, PSPRINT3_LATENCY_STATS stats);
VOID Sprint3PrintLatencyStats(const CHAR* name, const PSPRINT3_LATENCY_STATS stats);

// Utility: Percentile calculation
UINT64 Sprint3Percentile(UINT64* sortedSamples, UINT32 count, double percentile);

// -----------------------------------------------------------------------------
// Internal: VM-Exit Storm Generation
// -----------------------------------------------------------------------------
static VOID Sprint3GenerateVmExitStorm(PVCPU vcpu, UINT64 iterations, UINT32 triggerMask,
                                       PSPRINT3_VMEXIT_STORM_RESULT result);

// -----------------------------------------------------------------------------
// Internal: EPT Violation Stress
// -----------------------------------------------------------------------------
static VOID Sprint3GenerateEptViolations(PVCPU vcpu, UINT64 iterations,
                                         PSPRINT3_EPT_VIOLATION_RESULT result);

// -----------------------------------------------------------------------------
// Internal: TSC Sync Attack
// -----------------------------------------------------------------------------
static VOID Sprint3GenerateTscSyncAttack(PVCPU vcpu, UINT64 iterations,
                                         PSPRINT3_TSC_SYNC_RESULT result);

// -----------------------------------------------------------------------------
// Internal: Context Corruption
// -----------------------------------------------------------------------------
static VOID Sprint3GenerateContextCorruption(PVCPU vcpu, UINT64 iterations,
                                             PSPRINT3_CONTEXT_CORRUPTION_RESULT result);

// -----------------------------------------------------------------------------
// Internal: Interrupt Storm
// -----------------------------------------------------------------------------
static VOID Sprint3GenerateInterruptStorm(PVCPU vcpu, UINT64 iterations,
                                          PSPRINT3_INTERRUPT_STORM_RESULT result);

#if defined(__cplusplus)
}
#endif