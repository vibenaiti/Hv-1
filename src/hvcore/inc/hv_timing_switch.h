// ============================================================================
// hv_timing_switch.h — Sprint 17: Timing-Constant Switch & Side-Channel Hardening
// Latency jitter masking, cache/branch sanitization, constant-time operations
// ============================================================================
#pragma once
#include "hvcore.h"
#include "hv_hotpatch.h"
#include "timing_comp.h"

#if defined(__cplusplus)
extern "C" {
#endif

// ============================================================================
// Timing-Constant Switch Configuration
// ============================================================================
#define HIC_TIMING_MAX_HISTORY_SAMPLES    1024
#define HIC_TIMING_MAX_DELAY_CYCLES       5000000  // 5M cycles max delay
#define HIC_TIMING_TARGET_WINDOW_US       100      // Target 100µs window
#define HIC_TIMING_JITTER_BUDGET_US       10       // ±10µs jitter budget

typedef enum _HIC_TIMING_STATE {
    HIC_TIMING_STATE_IDLE           = 0,
    HIC_TIMING_STATE_MEASURING      = 1,  // Measuring baseline
    HIC_TIMING_STATE_SWITCHING      = 2,  // In switch
    HIC_TIMING_STATE_NORMALIZING    = 3,  // Adding delay
    HIC_TIMING_STATE_COMPLETE       = 4,
    HIC_TIMING_STATE_ROLLBACK       = 5
} HIC_TIMING_STATE;

typedef enum _HIC_SIDE_CHANNEL_TYPE {
    HIC_SIDE_CHANNEL_CACHE          = 0,  // Cache timing
    HIC_SIDE_CHANNEL_BRANCH         = 1,  // Branch predictor
    HIC_SIDE_CHANNEL_TLB            = 2,  // TLB flush
    HIC_SIDE_CHANNEL_MEMORY         = 3,  // Memory access pattern
    HIC_SIDE_CHANNEL_INTERRUPT      = 4   // Interrupt latency
} HIC_SIDE_CHANNEL_TYPE;

typedef struct _HIC_TIMING_SAMPLE {
    UINT64 Timestamp;
    UINT64 DurationCycles;
    UINT32 OperationType;
    BOOLEAN Success;
} HIC_TIMING_SAMPLE, *PHIC_TIMING_SAMPLE;

typedef struct _HIC_TIMING_STATISTICS {
    UINT64 MinCycles;
    UINT64 MaxCycles;
    UINT64 AvgCycles;
    UINT64 StdDevCycles;
    UINT64 TargetCycles;
    UINT64 TotalSamples;
    UINT64 OutOfBudgetCount;
} HIC_TIMING_STATISTICS, *PHIC_TIMING_STATISTICS;

typedef struct _HIC_CONSTANT_TIME_CONFIG {
    BOOLEAN EnableConstantTime;
    UINT64 TargetDurationCycles;   // Target duration in cycles
    UINT64 MaxJitterCycles;        // Maximum allowed jitter
    BOOLEAN UseRdtscCompensation;  // Use TSC compensator
    BOOLEAN EnableDelayInjection;  // Inject delay if too fast
    BOOLEAN EnableCycleBurning;    // Burn cycles if needed
    UINT32 MaxBurnIterations;      // Max busy-wait iterations
} HIC_CONSTANT_TIME_CONFIG, *PHIC_CONSTANT_TIME_CONFIG;

typedef struct _HIC_SIDE_CHANNEL_CONFIG {
    BOOLEAN EnableCacheSanitization;
    BOOLEAN EnableBranchSanitization;
    BOOLEAN EnableTlbFlush;
    BOOLEAN EnableMemoryScrub;
    BOOLEAN EnableInterruptNormalization;
    UINT32 CacheFlushLevel;        // 0=CLFLUSH, 1=WBINVD, 2=Full
    UINT32 BranchFlushIterations;  // Number of branch flush ops
} HIC_SIDE_CHANNEL_CONFIG, *PHIC_SIDE_CHANNEL_CONFIG;

typedef struct _HIC_SWITCH_CONTEXT {
    // Timing
    HIC_TIMING_STATE State;
    HIC_CONSTANT_TIME_CONFIG ConstantTimeConfig;
    HIC_SIDE_CHANNEL_CONFIG SideChannelConfig;
    
    // Measurements
    HIC_TIMING_SAMPLE Samples[HIC_TIMING_MAX_HISTORY_SAMPLES];
    UINT32 SampleIndex;
    UINT32 SampleCount;
    HIC_TIMING_STATISTICS Stats;
    
    // Current operation
    UINT64 SwitchStartTsc;
    UINT64 SwitchEndTsc;
    UINT64 PauseStartTsc;
    UINT64 PauseEndTsc;
    UINT64 EptSwitchStartTsc;
    UINT64 EptSwitchEndTsc;
    UINT64 ResumeStartTsc;
    UINT64 ResumeEndTsc;
    
    // Delay injection
    UINT64 RequiredDelayCycles;
    UINT64 InjectedDelayCycles;
    BOOLEAN DelayInjected;
    
    // Cache/Branch state
    BOOLEAN CacheFlushed;
    BOOLEAN BranchSanitized;
    BOOLEAN TlbFlushed;
    
    // Synchronization
    KSPIN_LOCK Lock;
    KDPC TimingDpc;
    
    // Statistics
    UINT64 TotalSwitches;
    UINT64 ConstantTimeSwitches;
    UINT64 FailedSwitches;
    UINT64 RollbackCount;
} HIC_SWITCH_CONTEXT, *PHIC_SWITCH_CONTEXT;

// ============================================================================
// Timing-Constant Switch API
// ============================================================================
NTSTATUS HicTimingSwitchInit(VOID);
VOID     HicTimingSwitchCleanup(VOID);

NTSTATUS HicTimingConfigureConstantTime(const HIC_CONSTANT_TIME_CONFIG* config);
NTSTATUS HicTimingGetConfig(PHIC_CONSTANT_TIME_CONFIG outConfig);
NTSTATUS HicTimingConfigureSideChannel(const HIC_SIDE_CHANNEL_CONFIG* config);
NTSTATUS HicTimingGetSideChannelConfig(PHIC_SIDE_CHANNEL_CONFIG outConfig);

// Core timing operations
NTSTATUS HicTimingBeginMeasurement(UINT32 operationType);
NTSTATUS HicTimingEndMeasurement(UINT32 operationType, BOOLEAN success);
NTSTATUS HicTimingCalculateRequiredDelay(UINT64 elapsedCycles, PUINT64 outDelayCycles);
NTSTATUS HicTimingInjectDelay(UINT64 delayCycles);
NTSTATUS HicTimingBurnCycles(UINT64 cycles);

// Cache sanitization
NTSTATUS HicTimingSanitizeCache(UINT32 level);
NTSTATUS HicTimingFlushCacheLines(PVOID address, UINT32 size);
NTSTATUS HicTimingFlushInstructionCache(VOID);
NTSTATUS HicTimingWbinvdControlled(VOID);

// Branch predictor sanitization
NTSTATUS HicTimingSanitizeBranchPredictor(UINT32 iterations);
NTSTATUS HicTimingFlushBranchHistory(VOID);
NTSTATUS HicTimingExecuteBranchBarrier(VOID);

// TLB flush
NTSTATUS HicTimingFlushTlb(VOID);

// Interrupt latency normalization
NTSTATUS HicTimingNormalizeInterruptLatency(VOID);
NTSTATUS HicTimingMeasureInterruptLatency(PUINT64 outLatencyCycles);

// Constant-time operations
NTSTATUS HicTimingConstantTimeMemcpy(PVOID dest, const PVOID src, UINT32 size);
NTSTATUS HicTimingConstantTimeMemset(PVOID dest, UINT8 value, UINT32 size);
NTSTATUS HicTimingConstantTimeCompare(const PVOID a, const PVOID b, UINT32 size, PBOOLEAN outEqual);
NTSTATUS HicTimingConstantTimeEncrypt(PVOID data, UINT32 size, const UINT64* key);
NTSTATUS HicTimingConstantTimeDecrypt(PVOID data, UINT32 size, const UINT64* key);

// Anti-pattern detection
NTSTATUS HicTimingScanForPatterns(PVOID codeStart, UINT32 codeSize);
NTSTATUS HicTimingValidateSwitchIntegrity(UINT32 moduleId);

// Statistics
NTSTATUS HicTimingGetStatistics(PHIC_TIMING_STATISTICS outStats);
NTSTATUS HicTimingGetHistory(PVOID outBuffer, UINT32 bufferSize, PUINT32 outCount);
VOID     HicTimingResetStatistics(VOID);

// ============================================================================
// Integration with Hot-Patching
// ============================================================================
NTSTATUS HicTimingWrapHotPatchSwitch(const HIC_HOTPATCH_PLAN* plan, 
                                      NTSTATUS (*switchFn)(const HIC_HOTPATCH_PLAN*));

#if defined(__cplusplus)
}
#endif