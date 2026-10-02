// ============================================================================
// sprint3.h — Sprint 3: Hypervisor Stress & VM-Exit Resilience
// Public API header for integration into HV Stack
// ============================================================================
#pragma once

#include "hvcore.h"

#if defined(__cplusplus)
extern "C" {
#endif

// ============================================================================
// Sprint 3 Test Types
// ============================================================================
typedef enum _SPRINT3_TEST_TYPE {
    SPRINT3_TEST_NONE = 0,
    SPRINT3_TEST_VMEXIT_STORM = 1,
    SPRINT3_TEST_EPT_VIOLATION = 2,
    SPRINT3_TEST_TSC_SYNC_ATTACK = 3,
    SPRINT3_TEST_CONTEXT_CORRUPTION = 4,
    SPRINT3_TEST_INTERRUPT_STORM = 5,
    SPRINT3_TEST_COMPOSITE = 0xFF
} SPRINT3_TEST_TYPE;

// ============================================================================
// VM-Exit Storm Types
// ============================================================================
typedef enum _SPRINT3_VMEXIT_TRIGGER {
    SPRINT3_TRIGGER_CPUID = 0,
    SPRINT3_TRIGGER_RDMSR = 1,
    SPRINT3_TRIGGER_WRMSR = 2,
    SPRINT3_TRIGGER_INVD = 3,
    SPRINT3_TRIGGER_VMCALL = 4,
    SPRINT3_TRIGGER_IO_INSTR = 5,
    SPRINT3_TRIGGER_CR_ACCESS = 6,
    SPRINT3_TRIGGER_XSETBV = 7,
    SPRINT3_TRIGGER_MAX = 8
} SPRINT3_VMEXIT_TRIGGER;

// ============================================================================
// Latency Statistics Structure
// ============================================================================
typedef struct _SPRINT3_LATENCY_STATS {
    UINT64 MinCycles;
    UINT64 MaxCycles;
    UINT64 SumCycles;
    UINT64 P50Cycles;
    UINT64 P95Cycles;
    UINT64 P99Cycles;
    UINT64 P999Cycles;
    UINT64 StdDevCycles;
    double JitterRatio;
    UINT64 Count;
} SPRINT3_LATENCY_STATS, *PSPRINT3_LATENCY_STATS;

// ============================================================================
// Test Result Structures
// ============================================================================

// VM-Exit Storm Result
typedef struct _SPRINT3_VMEXIT_STORM_RESULT {
    SPRINT3_LATENCY_STATS OverallLatency;
    SPRINT3_LATENCY_STATS PerTrigger[SPRINT3_TRIGGER_MAX];
    UINT64 TotalExits;
    UINT64 StormDurationMs;
    UINT64 ExitsPerSecond;
    BOOLEAN WithinThreshold;
    BOOLEAN ThrottleActivated;
    RESILIENCE_THROTTLE_MODE MaxThrottleLevel;
    CHAR Details[512];
} SPRINT3_VMEXIT_STORM_RESULT, *PSPRINT3_VMEXIT_STORM_RESULT;

// EPT Violation Stress Result
typedef struct _SPRINT3_EPT_VIOLATION_RESULT {
    SPRINT3_LATENCY_STATS ViolationLatency;
    SPRINT3_LATENCY_STATS RemapLatency;
    UINT64 TotalViolations;
    UINT64 ShadowPagesServed;
    UINT64 RealDataLeaks;
    UINT64 TlbFlushes;
    double ShadowHitRate;
    double LeakRate;
    BOOLEAN WithinThreshold;
    CHAR Details[512];
} SPRINT3_EPT_VIOLATION_RESULT, *PSPRINT3_EPT_VIOLATION_RESULT;

// TSC Sync Attack Result
typedef struct _SPRINT3_TSC_SYNC_RESULT {
    SPRINT3_LATENCY_STATS TscReadLatency;
    UINT64 MaxDriftCycles;
    UINT64 AvgDriftPerMs;
    UINT64 TscOffsetVariance;
    BOOLEAN TscScalingSupported;
    BOOLEAN TscScalingActive;
    BOOLEAN AdaptiveJitterActive;
    BOOLEAN DriftWithinThreshold;
    BOOLEAN SyncConsistent;
    CHAR Details[512];
} SPRINT3_TSC_SYNC_RESULT, *PSPRINT3_TSC_SYNC_RESULT;

// Context Corruption Result
typedef struct _SPRINT3_CONTEXT_CORRUPTION_RESULT {
    SPRINT3_LATENCY_STATS ContextSwitchLatency;
    UINT64 RegistersCorrupted;
    UINT64 SegmentRegsCorrupted;
    UINT64 FpuStateCorrupted;
    UINT64 CrRegistersCorrupted;
    UINT64 MsrCorrupted;
    BOOLEAN AllRegistersPreserved;
    BOOLEAN AtomicSaveRestore;
    CHAR Details[512];
} SPRINT3_CONTEXT_CORRUPTION_RESULT, *PSPRINT3_CONTEXT_CORRUPTION_RESULT;

// Interrupt Storm Result
typedef struct _SPRINT3_INTERRUPT_STORM_RESULT {
    SPRINT3_LATENCY_STATS InterruptLatency;
    SPRINT3_LATENCY_STATS ExceptionLatency;
    SPRINT3_LATENCY_STATS NmiLatency;
    UINT64 TotalInterrupts;
    UINT64 TotalExceptions;
    UINT64 TotalNmis;
    UINT64 NestedInterrupts;
    UINT64 InterruptsDuringCriticalSection;
    BOOLEAN WithinThreshold;
    BOOLEAN CriticalSectionProtected;
    BOOLEAN NoDeadlock;
    CHAR Details[512];
} SPRINT3_INTERRUPT_STORM_RESULT, *PSPRINT3_INTERRUPT_STORM_RESULT;

// ============================================================================
// Composite Report
// ============================================================================
typedef struct _SPRINT3_STRESS_REPORT {
    UINT32 ReportVersion;
    UINT64 Timestamp;
    UINT32 TestMask;
    BOOLEAN OverallPass;
    CHAR FailureReason[1024];

    SPRINT3_VMEXIT_STORM_RESULT VmExitStorm;
    SPRINT3_EPT_VIOLATION_RESULT EptViolation;
    SPRINT3_TSC_SYNC_RESULT TscSync;
    SPRINT3_CONTEXT_CORRUPTION_RESULT ContextCorruption;
    SPRINT3_INTERRUPT_STORM_RESULT InterruptStorm;

    UINT64 TotalTestDurationMs;
    UINT64 TotalVmExitsInduced;
    double CompositeResilienceScore;
} SPRINT3_STRESS_REPORT, *PSPRINT3_STRESS_REPORT;

// ============================================================================
// Public API
// ============================================================================

// Initialization
NTSTATUS Sprint3StressInit(VOID);
VOID Sprint3StressCleanup(VOID);

// Individual Test Launchers
NTSTATUS Sprint3RunVmExitStorm(PSPRINT3_VMEXIT_STORM_RESULT result);
NTSTATUS Sprint3RunEptViolationStress(PSPRINT3_EPT_VIOLATION_RESULT result);
NTSTATUS Sprint3RunTscSyncAttack(PSPRINT3_TSC_SYNC_RESULT result);
NTSTATUS Sprint3RunContextCorruptionTest(PSPRINT3_CONTEXT_CORRUPTION_RESULT result);
NTSTATUS Sprint3RunInterruptStorm(PSPRINT3_INTERRUPT_STORM_RESULT result);

// Full Suite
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

// ============================================================================
// IOCTL Codes for Client Communication (if needed)
// ============================================================================
#define IOCTL_SPRINT3_RUN_VMEXIT_STORM     CTL_CODE(FILE_DEVICE_UNKNOWN, 0x900, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_SPRINT3_RUN_EPT_STRESS       CTL_CODE(FILE_DEVICE_UNKNOWN, 0x901, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_SPRINT3_RUN_TSC_SYNC         CTL_CODE(FILE_DEVICE_UNKNOWN, 0x902, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_SPRINT3_RUN_CONTEXT_TEST     CTL_CODE(FILE_DEVICE_UNKNOWN, 0x903, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_SPRINT3_RUN_INT_STORM        CTL_CODE(FILE_DEVICE_UNKNOWN, 0x904, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_SPRINT3_RUN_FULL_SUITE       CTL_CODE(FILE_DEVICE_UNKNOWN, 0x905, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_SPRINT3_GET_REPORT           CTL_CODE(FILE_DEVICE_UNKNOWN, 0x906, METHOD_BUFFERED, FILE_ANY_ACCESS)

#if defined(__cplusplus)
}
#endif