// ============================================================================
// combat_adversary_engine.h — Combat Stress Protocol (CSP)
// Virtual Adversary Simulator for Anti-Cheat Evasion Testing
// ============================================================================
#pragma once
#include "hvcore.h"
#include "hvdef.h"
#include "ghost_mode_engine.h"
#include "stealth_comm.h"
#include "hv_resilience.h"
#include "timing_comp.h"
#include "ept_shadow.h"
#include "security_emulation.h"

#if defined(__cplusplus)
extern "C" {
#endif

// -----------------------------------------------------------------------------
// Combat Adversary Configuration
// -----------------------------------------------------------------------------
#define COMBAT_ADVERSARY_MAX_ATTACKERS      8
#define COMBAT_ADVERSARY_ATTACK_BUDGET_US   5000    // max µs per attack window
#define COMBAT_ADVERSARY_REPORT_INTERVAL_MS 1000    // report interval
#define COMBAT_ADVERSARY_MAX_LOG_ENTRIES    1024

// Attack Types
typedef enum _COMBAT_ATTACK_TYPE {
    COMBAT_ATTACK_TIMING_BURST        = 0x01,  // Timing Attack Engine
    COMBAT_ATTACK_MEMORY_SCAN         = 0x02,  // Memory Pattern Engine
    COMBAT_ATTACK_STATE_INCONSISTENCY = 0x03,  // State Inconsistency Engine
    COMBAT_ATTACK_COMM_STRESS         = 0x04,  // IOCTL/Interrupt Stressor
    COMBAT_ATTACK_COMBINED            = 0xFF   // All vectors simultaneously
} COMBAT_ATTACK_TYPE;

// Attack Vectors
typedef enum _COMBAT_ATTACK_VECTOR {
    COMBAT_VECTOR_CPUID_FLOOD         = 0,
    COMBAT_VECTOR_RDMSR_STORM         = 1,
    COMBAT_VECTOR_IO_PORT_BURST       = 2,
    COMBAT_VECTOR_RDTSC_PRECISION     = 3,
    COMBAT_VECTOR_PHYS_MEM_SCAN       = 4,
    COMBAT_VECTOR_EPT_WALK            = 5,
    COMBAT_VECTOR_SHADOW_PROBE        = 6,
    COMBAT_VECTOR_VCPU_HUNT           = 7,
    COMBAT_VECTOR_CPUID_MSR_DRIFT     = 8,
    COMBAT_VECTOR_SECURITY_EMUL_GAP   = 9,
    COMBAT_VECTOR_FIRMWARE_VAR_CHECK  = 10,
    COMBAT_VECTOR_HVCI_CONSISTENCY    = 11,
    COMBAT_VECTOR_IOCTL_MALFORMED     = 12,
    COMBAT_VECTOR_IOCTL_FLOOD         = 13,
    COMBAT_VECTOR_INTERRUPT_STORM     = 14,
    COMBAT_VECTOR_COMMAND_PATH_DEADLOCK = 15,
} COMBAT_ATTACK_VECTOR;

// Adversary State Machine
typedef enum _COMBAT_ADVERSARY_STATE {
    COMBAT_ADVERSARY_IDLE         = 0,
    COMBAT_ADVERSARY_INITIALIZING = 1,
    COMBAT_ADVERSARY_ACTIVE       = 2,
    COMBAT_ADVERSARY_THROTTLING   = 3,
    COMBAT_ADVERSARY_ANALYZING    = 4,
    COMBAT_ADVERSARY_COMPLETE     = 5,
    COMBAT_ADVERSARY_EMERGENCY_STOP = 6
} COMBAT_ADVERSARY_STATE;

// -----------------------------------------------------------------------------
// Timing Attack Engine
// -----------------------------------------------------------------------------
#define TIMING_ATTACK_MAX_SAMPLES       4096
#define TIMING_ATTACK_BURST_SIZE        128
#define TIMING_ATTACK_JITTER_THRESHOLD  0.15    // 15% deviation = suspicious
#define TIMING_ATTACK_OFFSET_CORRECTION_PATTERN_THRESHOLD 0.85  // 85% regularity = offset correction detected

typedef struct _TIMING_ATTACK_SAMPLE {
    UINT64  Timestamp;
    UINT64  LatencyCycles;
    UINT32  Vector;           // COMBAT_ATTACK_VECTOR
    UINT32  CpuIndex;
    BOOLEAN IsVmExit;
    UINT32  ExitReason;
} TIMING_ATTACK_SAMPLE, *PTIMING_ATTACK_SAMPLE;

typedef struct _TIMING_ATTACK_STATS {
    UINT64  TotalSamples;
    UINT64  MinLatency;
    UINT64  MaxLatency;
    UINT64  AvgLatency;
    UINT64  StdDevLatency;
    double  JitterRatio;              // StdDev / Avg
    double  OffsetCorrectionScore;    // 0.0-1.0, high = pattern detected
    UINT32  ThrottlingEventsDetected;
    UINT32  SmoothingEventsDetected;
    BOOLEAN NaturalBehavior;          // TRUE if passes as bare-metal
} TIMING_ATTACK_STATS, *PTIMING_ATTACK_STATS;

typedef struct _TIMING_ATTACK_ENGINE {
    COMBAT_ADVERSARY_STATE State;
    TIMING_ATTACK_SAMPLE Samples[TIMING_ATTACK_MAX_SAMPLES];
    UINT32 SampleCount;
    UINT32 CurrentBurstIndex;
    TIMING_ATTACK_STATS Stats;
    UINT64 LastAttackTimestamp;
    UINT64 AttackIntervalUs;
    BOOLEAN ThrottlingActive;
    UINT32 ThrottleLevel;
    KSPIN_LOCK Lock;
} TIMING_ATTACK_ENGINE, *PTIMING_ATTACK_ENGINE;

// -----------------------------------------------------------------------------
// Memory Pattern Engine
// -----------------------------------------------------------------------------
#define MEMORY_SCAN_MAX_REGIONS       64
#define MEMORY_SCAN_MAX_PATTERNS      32
#define MEMORY_SCAN_PAGE_SIZE         0x1000
#define MEMORY_SCAN_SIGNATURE_SIZE    64

typedef struct _MEMORY_SCAN_REGION {
    UINT64  BaseAddress;
    UINT64  Size;
    UINT32  RegionType;       // 0=VCPU, 1=EPT, 2=VMCS, 3=ShadowPool, 4=Unknown
    BOOLEAN IsHidden;         // Currently hidden by EPT shadowing
} MEMORY_SCAN_REGION, *PMEMORY_SCAN_REGION;

typedef struct _MEMORY_PATTERN_SIGNATURE {
    UINT8   Signature[MEMORY_SCAN_SIGNATURE_SIZE];
    UINT32  SignatureSize;
    UINT32  MatchCount;
    CHAR    Description[128];
} MEMORY_PATTERN_SIGNATURE, *PMEMORY_PATTERN_SIGNATURE;

typedef struct _MEMORY_SCAN_RESULT {
    UINT64  ScannedAddress;
    UINT32  RegionType;
    BOOLEAN ShadowPageDetected;    // Junk data served
    BOOLEAN RealDataLeaked;        // Real hypervisor data leaked
    BOOLEAN PatternMatched;        // Known signature found
    UINT32  MatchedPatternIndex;
    UINT32  EntropyScore;          // 0-255, high = random/junk
    UINT64  AccessLatencyCycles;
} MEMORY_SCAN_RESULT, *PMEMORY_SCAN_RESULT;

typedef struct _MEMORY_PATTERN_ENGINE {
    COMBAT_ADVERSARY_STATE State;
    MEMORY_SCAN_REGION TargetRegions[MEMORY_SCAN_MAX_REGIONS];
    UINT32 RegionCount;
    MEMORY_PATTERN_SIGNATURE KnownPatterns[MEMORY_SCAN_MAX_PATTERNS];
    UINT32 PatternCount;
    MEMORY_SCAN_RESULT LastResults[128];
    UINT32 ResultCount;
    UINT64 ShadowPagesHit;
    UINT64 RealDataLeaks;
    UINT64 PatternsMatched;
    KSPIN_LOCK Lock;
} MEMORY_PATTERN_ENGINE, *PMEMORY_PATTERN_ENGINE;

// -----------------------------------------------------------------------------
// State Inconsistency Engine
// -----------------------------------------------------------------------------
#define STATE_CHECK_MAX_POINTS      32
#define STATE_CHECK_MAX_DRIFTS      64

typedef struct _STATE_CONSISTENCY_POINT {
    UINT32  CheckId;
    CHAR    Description[128];
    UINT64  CpuidValue;
    UINT64  MsrValue;
    UINT64  FirmwareValue;
    BOOLEAN Consistent;
    double  DriftScore;      // 0.0-1.0
} STATE_CONSISTENCY_POINT, *PSTATE_CONSISTENCY_POINT;

typedef struct _STATE_DRIFT_EVENT {
    UINT64  Timestamp;
    UINT32  CheckId;
    UINT32  Vector;          // COMBAT_ATTACK_VECTOR
    UINT64  ExpectedValue;
    UINT64  ObservedValue;
    double  DriftMagnitude;
    BOOLEAN SecurityEmulationGap;
} STATE_DRIFT_EVENT, *PSTATE_DRIFT_EVENT;

typedef struct _STATE_INCONSISTENCY_ENGINE {
    COMBAT_ADVERSARY_STATE State;
    STATE_CONSISTENCY_POINT CheckPoints[STATE_CHECK_MAX_POINTS];
    UINT32 CheckPointCount;
    STATE_DRIFT_EVENT DriftLog[STATE_CHECK_MAX_DRIFTS];
    UINT32 DriftCount;
    UINT64 VbsHvciDecisions;
    UINT64 PerformanceModeDecisions;
    UINT64 InconsistenciesFound;
    BOOLEAN EmulationGapDetected;
    KSPIN_LOCK Lock;
} STATE_INCONSISTENCY_ENGINE, *PSTATE_INCONSISTENCY_ENGINE;

// -----------------------------------------------------------------------------
// Communication Stressor
// -----------------------------------------------------------------------------
#define COMM_STRESS_MAX_QUEUE       256
#define COMM_STRESS_MAX_SESSIONS    16

typedef struct _COMM_STRESS_COMMAND {
    UINT32  IoctlCode;
    UINT32  InputSize;
    UINT32  OutputSize;
    UINT8   InputData[512];
    UINT8   OutputData[512];
    BOOLEAN IsMalformed;
    UINT64  SubmitTimestamp;
    UINT64  CompleteTimestamp;
    NTSTATUS ResultStatus;
} COMM_STRESS_COMMAND, *PCOMM_STRESS_COMMAND;

typedef struct _COMM_STRESS_STATS {
    UINT64  TotalCommandsSent;
    UINT64  CommandsCompleted;
    UINT64  CommandsFailed;
    UINT64  DeadlocksDetected;
    UINT64  ContextLeaksDetected;
    UINT64  MimicryBreaks;
    UINT64  AvgLatencyCycles;
    UINT64  MaxLatencyCycles;
    double  ThroughputCommandsPerSec;
} COMM_STRESS_STATS, *PCOMM_STRESS_STATS;

typedef struct _COMM_STRESS_ENGINE {
    COMBAT_ADVERSARY_STATE State;
    COMM_STRESS_COMMAND CommandQueue[COMM_STRESS_MAX_QUEUE];
    UINT32 QueueHead;
    UINT32 QueueTail;
    UINT32 QueueCount;
    COMM_STRESS_STATS Stats;
    UINT64 ActiveSessionIds[COMM_STRESS_MAX_SESSIONS];
    UINT32 ActiveSessionCount;
    BOOLEAN DeadlockDetected;
    KSPIN_LOCK Lock;
} COMM_STRESS_ENGINE, *PCOMM_STRESS_ENGINE;

// -----------------------------------------------------------------------------
// Combat Evasion Dashboard
// -----------------------------------------------------------------------------
#define COMBAT_MAX_DETECTION_TRIGGERS  64
#define COMBAT_MAX_LOG_ENTRIES        1024

typedef struct _COMBAT_DETECTION_TRIGGER {
    UINT64  Timestamp;
    UINT32  AttackType;          // COMBAT_ATTACK_TYPE
    UINT32  Vector;              // COMBAT_ATTACK_VECTOR
    CHAR    Description[256];
    double  Severity;            // 0.0-1.0
    BOOLEAN WasMitigated;
    UINT64  MitigationLatencyCycles;
} COMBAT_DETECTION_TRIGGER, *PCOMBAT_DETECTION_TRIGGER;

typedef struct _COMBAT_EVASION_DASHBOARD {
    double SurvivalScore;                    // 0.0-1.0 final metric
    COMBAT_ADVERSARY_STATE OverallState;
    UINT64 CombatStartTimestamp;
    UINT64 CombatEndTimestamp;
    UINT64 TotalAttackDurationMs;

    // Component scores
    double TimingEvasionScore;
    double MemoryEvasionScore;
    double StateConsistencyScore;
    double CommunicationResilienceScore;

    // Detection triggers
    COMBAT_DETECTION_TRIGGER Triggers[COMBAT_MAX_DETECTION_TRIGGERS];
    UINT32 TriggerCount;

    // Resilience metrics
    UINT64 ResilienceReactionTimeMin;
    UINT64 ResilienceReactionTimeMax;
    UINT64 ResilienceReactionTimeAvg;
    UINT32 ThrottlingActivations;
    UINT32 TotalSilenceActivations;
    UINT32 FailClosedActivations;

    // Aggregate stats
    UINT64 TotalVmExitsInduced;
    UINT64 TotalMemoryAccesses;
    UINT64 TotalIoctlsSent;
    UINT64 TotalInterruptsGenerated;

    // Raw logs for detailed analysis
    CHAR LogBuffer[COMBAT_MAX_LOG_ENTRIES * 256];
    UINT32 LogOffset;

    KSPIN_LOCK Lock;
} COMBAT_EVASION_DASHBOARD, *PCOMBAT_EVASION_DASHBOARD;

// -----------------------------------------------------------------------------
// Global Combat Adversary State
// -----------------------------------------------------------------------------
typedef struct _COMBAT_ADVERSARY_STATE_GLOBAL {
    COMBAT_ADVERSARY_STATE State;
    COMBAT_ATTACK_TYPE ActiveAttacks;
    BOOLEAN AsyncModeEnabled;
    PKTHREAD WorkerThread;
    KEVENT StopEvent;
    KEVENT PauseEvent;
    KEVENT ResumeEvent;
    BOOLEAN StopRequested;
    BOOLEAN PauseRequested;

    // Engines
    TIMING_ATTACK_ENGINE TimingEngine;
    MEMORY_PATTERN_ENGINE MemoryEngine;
    STATE_INCONSISTENCY_ENGINE StateEngine;
    COMM_STRESS_ENGINE CommEngine;

    // Dashboard
    COMBAT_EVASION_DASHBOARD Dashboard;

    // Integration
    BOOLEAN GhostModeIntegrated;
    BOOLEAN StealthCommIntegrated;
    BOOLEAN ResilienceIntegrated;

    KSPIN_LOCK GlobalLock;
} COMBAT_ADVERSARY_STATE_GLOBAL, *PCOMBAT_ADVERSARY_STATE_GLOBAL;

extern COMBAT_ADVERSARY_STATE_GLOBAL g_CombatAdversaryState;

// -----------------------------------------------------------------------------
// Public API
// -----------------------------------------------------------------------------

// Initialization / Cleanup
NTSTATUS CombatAdversaryInit(VOID);
VOID CombatAdversaryCleanup(VOID);

// Combat Control
NTSTATUS CombatAdversaryStart(COMBAT_ATTACK_TYPE attackTypes, BOOLEAN asyncMode);
NTSTATUS CombatAdversaryStop(VOID);
NTSTATUS CombatAdversaryPause(VOID);
NTSTATUS CombatAdversaryResume(VOID);

// Configuration
NTSTATUS CombatAdversaryConfigureTiming(UINT32 burstSize, UINT32 intervalUs, UINT32 jitterThresholdPct);
NTSTATUS CombatAdversaryConfigureMemoryScan(UINT32 regionCount, PMEMORY_SCAN_REGION regions);
NTSTATUS CombatAdversaryConfigureStateChecks(UINT32 checkCount, PSTATE_CONSISTENCY_POINT checks);
NTSTATUS CombatAdversaryConfigureCommStress(UINT32 sessionCount, UINT32 commandsPerSec);

// Results & Dashboard
VOID CombatAdversaryGetDashboard(PCOMBAT_EVASION_DASHBOARD outDashboard);
NTSTATUS CombatAdversaryGetTimingStats(PTIMING_ATTACK_STATS outStats);
NTSTATUS CombatAdversaryGetMemoryStats(PUINT64 shadowHits, PUINT64 realLeaks, PUINT64 patternsMatched);
NTSTATUS CombatAdversaryGetStateStats(PUINT64 inconsistencies, PUINT64 emulationGaps, PBOOLEAN gapDetected);
NTSTATUS CombatAdversaryGetCommStats(PCOMM_STRESS_STATS outStats);

// Async Worker
VOID CombatAdversaryWorkerThread(PVOID context);

// Integration with Ghost-Mode Telemetry
VOID CombatAdversaryReportToTelemetry(COMBAT_ATTACK_TYPE type, COMBAT_ATTACK_VECTOR vector, 
                                       double severity, PCHAR description, BOOLEAN mitigated, UINT64 reactionCycles);

// Utility
VOID CombatAdversaryLogEvent(PCHAR format, ...);
UINT64 CombatAdversaryGetCurrentTimestamp(VOID);

#if defined(__cplusplus)
}
#endif