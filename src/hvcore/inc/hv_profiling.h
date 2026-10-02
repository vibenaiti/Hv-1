// ============================================================================
// hv_profiling.h — Sprint 22: Performance Profiling & Latency Analysis
// Cycle-accurate profiling for synthesis, remapping, and covert channels
// ============================================================================
#pragma once
#include <ntddk.h>
#include "hvcore.h"

#if defined(__cplusplus)
extern "C" {
#endif

// ============================================================================
// Profiling Configuration
// ============================================================================
#define PROFILE_MAX_SAMPLES           10000
#define PROFILE_MAX_REGIONS           256
#define PROFILE_MAX_EVENTS            8192
#define PROFILE_HISTOGRAM_BUCKETS     64
#define PROFILE_MAX_THREADS           64

typedef enum _PROFILE_REGION_TYPE {
    PROFILE_REGION_SYNTHESIS_MUTATION    = 1,  // Full synthesis mutation cycle
    PROFILE_REGION_SYNTHESIS_SELFTEST    = 2,  // Self-test execution
    PROFILE_REGION_SYNTHESIS_JIT         = 3,  // JIT compilation
    PROFILE_REGION_REMAP_MOVE            = 4,  // Function re-mapping move
    PROFILE_REGION_REMAP_UPDATE_CALLS    = 5,  // Call site updates
    PROFILE_REGION_REMAP_ALLOC           = 6,  // Region allocation
    PROFILE_REGION_DMA_TRANSFER          = 7,  // DMA covert channel transfer
    PROFILE_REGION_DMA_SETUP             = 8,  // DMA channel setup
    PROFILE_REGION_DMA_TEARDOWN          = 9,  // DMA channel teardown
    PROFILE_REGION_TPM_ATTEST            = 10, // TPM attestation
    PROFILE_REGION_SEV_SNP_OP            = 11, // SEV-SNP operations
    PROFILE_REGION_CUSTOM                = 0xFF,
} PROFILE_REGION_TYPE;

typedef enum _PROFILE_EVENT_TYPE {
    PROFILE_EVENT_ENTER          = 0,
    PROFILE_EVENT_EXIT           = 1,
    PROFILE_EVENT_SAMPLE         = 2,  // Periodic sampling
    PROFILE_EVENT_COUNTER        = 3,  // Hardware counter snapshot
    PROFILE_EVENT_MARKER         = 4,  // User marker
} PROFILE_EVENT_TYPE;

// ============================================================================
// Profiling Data Structures
// ============================================================================
typedef struct _PROFILE_SAMPLE {
    UINT64 Timestamp;          // TSC at sample
    UINT64 Cycles;             // Cycles since region start
    UINT32 RegionId;
    UINT32 ThreadId;
    UINT32 CpuId;
    UINT8  EventType;          // PROFILE_EVENT_TYPE
    UINT8  Reserved[3];
    UINT64 PmcCounters[4];     // PMC0-3 if available
} PROFILE_SAMPLE, *PPROFILE_SAMPLE;

typedef struct _PROFILE_REGION_STATS {
    UINT32 RegionId;
    CHAR   Name[64];
    PROFILE_REGION_TYPE Type;
    
    // Timing (cycles)
    UINT64 MinCycles;
    UINT64 MaxCycles;
    UINT64 SumCycles;
    UINT64 SumSquaredCycles;   // For variance
    UINT64 Count;
    
    // Histogram
    UINT64 Histogram[PROFILE_HISTOGRAM_BUCKETS];
    UINT64 HistogramMin;
    UINT64 HistogramMax;
    
    // Cache/TLB metrics (from PMC)
    UINT64 L1Misses;
    UINT64 L2Misses;
    UINT64 L3Misses;
    UINT64 TlbMisses;
    UINT64 BranchMispredicts;
    UINT64 InstructionsRetired;
    
    // Jitter (microseconds)
    UINT64 MinJitterUs;
    UINT64 MaxJitterUs;
    UINT64 SumJitterUs;
    UINT64 JitterSamples;
    
    // Self-test specific
    BOOLEAN SelfTestAtomic;        // No long interruptions
    UINT64 SelfTestMaxPreemptUs;   // Max preemption during self-test
    
    // Stealth metrics
    UINT64 NopInstructionCount;
    UINT64 PredictableJumpCount;
    UINT64 EntropyScore;           // 0-100, higher = more random
} PROFILE_REGION_STATS, *PPROFILE_REGION_STATS;

typedef struct _PROFILE_CONTEXT {
    UINT32 Magic;
    UINT32 Version;
    BOOLEAN Enabled;
    BOOLEAN PmcEnabled;
    UINT32 ActiveRegions;
    UINT32 SampleCount;
    UINT32 EventCount;
    
    // Buffers (circular)
    PROFILE_SAMPLE Samples[PROFILE_MAX_SAMPLES];
    UINT32 SampleHead;
    UINT32 SampleTail;
    
    // Region stats
    PROFILE_REGION_STATS Regions[PROFILE_MAX_REGIONS];
    UINT32 RegionCount;
    
    // Events
    struct {
        UINT64 Timestamp;
        UINT32 RegionId;
        UINT8  Type;
        CHAR   Description[128];
    } Events[PROFILE_MAX_EVENTS];
    UINT32 EventHead;
    
    // Configuration
    UINT32 SampleIntervalUs;       // 0 = continuous (per-enter/exit)
    UINT32 HistogramBucketSize;    // Cycles per bucket
    BOOLEAN TrackPmc;
    BOOLEAN TrackJitter;
    BOOLEAN TrackStealth;
    
    // Lock
    KSPIN_LOCK Lock;
    
    // Calibration
    UINT64 TscFrequency;           // Hz
    UINT64 OverheadCycles;         // Profiling overhead
} PROFILE_CONTEXT, *PPROFILE_CONTEXT;

// ============================================================================
// Stress Test Configuration
// ============================================================================
#define STRESS_MAX_WORKERS          64
#define STRESS_MAX_SCENARIOS        32
#define STRESS_MAX_DURATION_MS      3600000  // 1 hour max

typedef enum _STRESS_SCENARIO {
    STRESS_SCEN_SYNTHESIS_CONTINUOUS    = 1 << 0,  // Continuous mutation
    STRESS_SCEN_REMAP_STORM             = 1 << 1,  // Rapid function moves
    STRESS_SCEN_DMA_SATURATION          = 1 << 2,  // Max DMA throughput
    STRESS_SCEN_TPM_ATTEST_STORM        = 1 << 3,  // Rapid attestations
    STRESS_SCEN_COMBINED_HEAVY          = 1 << 4,  // All modules max load
    STRESS_SCEN_JITTER_MEASUREMENT      = 1 << 5,  // Pure jitter measurement
    STRESS_SCEN_CACHE_THRESH            = 1 << 6,  // Cache pressure test
    STRESS_SCEN_TLB_THRESH              = 1 << 7,  // TLB pressure test
} STRESS_SCENARIO;

typedef struct _STRESS_WORKER {
    UINT32 WorkerId;
    HANDLE ThreadHandle;
    PKTHREAD ThreadObject;
    BOOLEAN Active;
    UINT64 Iterations;
    UINT64 Errors;
    UINT64 TotalCycles;
    UINT64 MaxLatencyCycles;
    STRESS_SCENARIO Scenario;
} STRESS_WORKER, *PSTRESS_WORKER;

typedef struct _STRESS_TEST_CONFIG {
    UINT32 DurationMs;
    UINT32 WorkerCount;
    STRESS_SCENARIO Scenarios;
    UINT32 JitterThresholdUs;       // Target: < X microseconds jitter
    BOOLEAN EnableProfiling;
    BOOLEAN EnableStealthAudit;
    BOOLEAN FailOnJitterExceed;     // Stop test if jitter exceeded
    UINT32 CpuAffinityMask;         // Which CPUs to use
} STRESS_TEST_CONFIG, *PSTRESS_TEST_CONFIG;

typedef struct _STRESS_TEST_RESULTS {
    UINT64 TotalIterations;
    UINT64 TotalErrors;
    UINT64 StartTimestamp;
    UINT64 EndTimestamp;
    UINT64 AvgJitterUs;
    UINT64 MaxJitterUs;
    UINT64 JitterExceedCount;
    UINT64 P99JitterUs;
    UINT64 P999JitterUs;
    
    // Per-scenario
    struct {
        STRESS_SCENARIO Scenario;
        UINT64 Iterations;
        UINT64 Errors;
        UINT64 AvgCycles;
        UINT64 MaxCycles;
        UINT64 AvgJitterUs;
        UINT64 MaxJitterUs;
    } ScenarioResults[STRESS_MAX_SCENARIOS];
    UINT32 ScenarioCount;
    
    // Cache/TLB pressure results
    UINT64 L1MissRate;       // Per 1000 instructions
    UINT64 L2MissRate;
    UINT64 TlbMissRate;
    
    // Overall verdict
    BOOLEAN JitterPass;
    BOOLEAN StabilityPass;
    BOOLEAN StealthPass;
    CHAR Summary[512];
} STRESS_TEST_RESULTS, *PSTRESS_TEST_RESULTS;

// ============================================================================
// Stealth Audit Configuration
// ============================================================================
#define STEALTH_MAX_SCAN_REGIONS    128
#define STEALTH_MAX_PCIE_DEVICES    256

typedef struct _STEALTH_ENTROPY_SCAN {
    PVOID BaseAddress;
    UINT32 Size;
    UINT64 EntropyScore;         // 0-100
    UINT32 NopCount;
    UINT32 NopRunMaxLength;      // Max consecutive NOPs
    UINT32 PredictableJumpCount; // Jumps to fixed offsets
    UINT32 InstructionDiversity; // Unique opcode count
    BOOLEAN SuspiciousPattern;
    CHAR Details[256];
} STEALTH_ENTROPY_SCAN, *PSTEALTH_ENTROPY_SCAN;

typedef struct _STEALTH_PCIE_SCAN {
    UINT16 VendorId;
    UINT16 DeviceId;
    UINT8  Bus, Device, Function;
    BOOLEAN ConfigSpaceVisible;  // True if detectable via bus scan
    BOOLEAN MaskingActive;       // True if our masking is applied
    UINT32 VisibleRegisters;     // Count of non-masked registers
    UINT32 HiddenRegisters;      // Count of masked registers
    BOOLEAN HasHoles;            // Gaps in masking
    CHAR HoleDetails[256];
} STEALTH_PCIE_SCAN, *PSTEALTH_PCIE_SCAN;

typedef struct _STEALTH_AUDIT_RESULTS {
    UINT64 Timestamp;
    UINT32 CodeRegionsScanned;
    UINT32 SuspiciousRegions;
    STEALTH_ENTROPY_SCAN CodeScans[STEALTH_MAX_SCAN_REGIONS];
    
    UINT32 PcieDevicesScanned;
    UINT32 DevicesWithHoles;
    STEALTH_PCIE_SCAN PcieScans[STEALTH_MAX_PCIE_DEVICES];
    
    BOOLEAN EntropyPass;
    BOOLEAN PciMaskingPass;
    CHAR Summary[512];
} STEALTH_AUDIT_RESULTS, *PSTEALTH_AUDIT_RESULTS;

// Profile Report (for IOCTL output)
typedef struct _PROFILE_REPORT {
    UINT64 Timestamp;
    UINT32 TotalRegions;
    UINT64 TotalSamples;
    PROFILE_REGION_STATS Regions[PROFILE_MAX_REGIONS];
    CHAR Summary[1024];
} PROFILE_REPORT, *PPROFILE_REPORT;

// ============================================================================
// Public API
// ============================================================================

// Profiling Engine
NTSTATUS ProfileEngineInitialize(VOID);
VOID ProfileEngineCleanup(VOID);
NTSTATUS ProfileEngineStart(IN UINT32 RegionMask);
NTSTATUS ProfileEngineStop(VOID);
NTSTATUS ProfileEngineGetReport(OUT PPROFILE_REPORT OutReport);
NTSTATUS ProfileEngineConfigure(
    IN UINT32 SampleIntervalUs,
    IN BOOLEAN TrackPmc,
    IN BOOLEAN TrackJitter,
    IN BOOLEAN TrackStealth
);
NTSTATUS ProfileRegionBegin(IN UINT32 RegionId, IN PROFILE_REGION_TYPE Type, IN const CHAR* Name);
NTSTATUS ProfileRegionEnd(IN UINT32 RegionId);
NTSTATUS ProfileSample(IN UINT32 RegionId);
NTSTATUS ProfileAddMarker(IN UINT32 RegionId, IN const CHAR* Description);
NTSTATUS ProfileGetRegionStats(IN UINT32 RegionId, OUT PPROFILE_REGION_STATS Stats);
NTSTATUS ProfileGetAllStats(OUT PVOID Buffer, IN UINT32 BufferSize, OUT PUINT32 OutSize);
NTSTATUS ProfileResetStats(VOID);
NTSTATUS ProfileCalibrateOverhead(VOID);
NTSTATUS ProfileEngineSetConfig(IN UINT32 SampleIntervalCycles, IN BOOLEAN EnableCacheAnalysis, IN BOOLEAN EnableTlbAnalysis);
VOID ProfileEngineDumpState(VOID);

// Stress Test Framework
NTSTATUS StressTestInitialize(IN const STRESS_TEST_CONFIG* Config);
NTSTATUS StressTestRun(OUT PSTRESS_TEST_RESULTS Results);
VOID StressTestCancel(VOID);
NTSTATUS StressTestGetStatus(OUT PSTRESS_TEST_RESULTS Results);
NTSTATUS StressTestConfigureJitterThreshold(IN UINT32 ThresholdUs);

// Stealth Audit
NTSTATUS StealthAuditInitialize(VOID);
VOID StealthAuditCleanup(VOID);
NTSTATUS StealthAuditScanCodeRegions(
    IN PVOID* Regions, IN UINT32 RegionCount,
    OUT PSTEALTH_AUDIT_RESULTS Results
);
NTSTATUS StealthAuditScanPcieDevices(
    OUT PSTEALTH_AUDIT_RESULTS Results
);
NTSTATUS StealthAuditRunFull(OUT PSTEALTH_AUDIT_RESULTS Results);
NTSTATUS StealthAuditCheckEntropy(PSTEALTH_AUDIT_RESULTS OutResults);
NTSTATUS StealthAuditCheckPciMasking(PSTEALTH_AUDIT_RESULTS OutResults);
NTSTATUS StealthAuditCheckCodePatterns(PSTEALTH_AUDIT_RESULTS OutResults);
NTSTATUS StealthAuditCheckNopPatterns(PSTEALTH_AUDIT_RESULTS OutResults);
NTSTATUS StealthAuditCheckJumpPatterns(PSTEALTH_AUDIT_RESULTS OutResults);
NTSTATUS StealthAuditGetLastReport(PSTEALTH_AUDIT_RESULTS OutResults);
VOID StealthAuditSetConfig(IN UINT32 EntropyThreshold, IN UINT32 MinInstructionDiversity, IN BOOLEAN CheckNop, IN BOOLEAN CheckJumps);
VOID StealthAuditDumpState(VOID);

#if defined(__cplusplus)
}
#endif