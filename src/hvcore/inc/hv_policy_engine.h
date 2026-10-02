// ============================================================================
// hv_policy_engine.h — Sprint 23/24/25/26: Autonomous Performance Calibration & Policy Engine
// Sprint 23: Closed-loop performance-to-policy mapping, dynamic thresholds, operational profiles
// Sprint 24: Decision Hysteresis & Hardened Command Path
// Sprint 25: Synchronized Defense & Mission-Ready Orchestration
// Sprint 26: Instinctive Survival & Autonomous Threat Mitigation
// ============================================================================
#pragma once
#include "hvcore.h"
#include "hv_profiling.h"
#include "hv_combat.h"
#include "hv_ai_combat.h"
#include "hv_instinct.h"

#if defined(__cplusplus)
extern "C" {
#endif

// ============================================================================
// Policy Engine Configuration
// ============================================================================
#define POLICY_MAX_PROFILES           16
#define POLICY_MAX_RULES              64
#define POLICY_MAX_THROTTLE_RULES     32
#define POLICY_HISTORY_SIZE           1024
#define POLICY_DECISION_INTERVAL_MS   100      // Decision loop interval
#define POLICY_CALIBRATION_WINDOW_MS  5000     // Window for threshold calibration

// Sprint 24: Hysteresis & Stability
#define POLICY_HYSTERESIS_WINDOW_MS   5000     // Minimum time in profile before switch
#define POLICY_SMOOTHING_WINDOW       8        // Moving average window (samples)
#define POLICY_STABILITY_GUARDRAIL_MAX_DECISIONS_PER_SEC  100  // Max decisions/second
#define POLICY_MAX_PROFILE_SWITCHES_PER_MIN  6   // Rate limit for profile changes

// Sprint 24: Command Path Security
#define POLICY_CMD_MAX_PAYLOAD        1024     // Max command payload size
#define POLICY_CMD_SIGNATURE_SIZE     64       // PQC signature size (Dilithium2)
#define POLICY_CMD_SEQUENCE_WINDOW    1000     // Anti-replay window
#define POLICY_CMD_TIMESTAMP_TOLERANCE_MS  5000  // Timestamp tolerance

// Sprint 24: Decision Logging
#define POLICY_LOG_MAX_ENTRIES        2048
#define POLICY_LOG_ENCRYPTION_KEY_SIZE 32      // ChaCha20-Poly1305 key

// ============================================================================
// Operational Profiles (Risk/Performance Trade-offs)
// ============================================================================
typedef enum _POLICY_OPERATIONAL_PROFILE {
    POLICY_PROFILE_ULTRA_STEALTH    = 0,  // Min latency, low entropy, slow mutation, sparse comms
    POLICY_PROFILE_HIGH_EVASION     = 1,  // Constant mutation, identity rotation, higher jitter tolerance
    POLICY_PROFILE_EMERGENCY_COMBAT = 2,  // Max mutation, survival priority, performance secondary
    POLICY_PROFILE_BALANCED         = 3,  // Balanced stealth/performance (default)
    POLICY_PROFILE_PERFORMANCE      = 4,  // Max performance, minimal stealth overhead
    POLICY_PROFILE_SAFE_FALLBACK    = 5,  // Sprint 24: Minimal risk, max stability
    POLICY_PROFILE_CUSTOM           = 0xFF
} POLICY_OPERATIONAL_PROFILE;

// Sprint 24: System stability states
typedef enum _POLICY_STABILITY_STATE {
    POLICY_STABILITY_STABLE         = 0,  // Normal operation
    POLICY_STABILITY_DEGRADED       = 1,  // High load, reduced features
    POLICY_STABILITY_CRITICAL       = 2,  // Near BSOD threshold
    POLICY_STABILITY_SAFE_MODE      = 3   // Sprint 24: Safe fallback active
} POLICY_STABILITY_STATE;

// ============================================================================
// Policy Decision Sources (what triggers policy changes)
// ============================================================================
typedef enum _POLICY_DECISION_SOURCE {
    POLICY_SOURCE_PROFILER          = 0,  // Profiler metrics (jitter, cache, TLB)
    POLICY_SOURCE_STEALTH_AUDIT     = 1,  // Entropy drop, pattern detection
    POLICY_SOURCE_COMBAT_ENGINE     = 2,  // Threat level escalation
    POLICY_SOURCE_AI_COMBAT         = 3,  // Predicted threat, anomaly score
    POLICY_SOURCE_MANUAL            = 4,  // User/operator command
    POLICY_SOURCE_SELF_HEALING      = 5,  // Integrity violation recovery
    POLICY_SOURCE_CALIBRATION       = 6,  // Periodic recalibration
    POLICY_SOURCE_HYSTERESIS        = 7,  // Sprint 24: Hysteresis timeout
    POLICY_SOURCE_STABILITY_GUARD   = 8   // Sprint 24: Stability guardrail triggered
} POLICY_DECISION_SOURCE;

// ============================================================================
// Throttle Targets (what gets throttled)
// ============================================================================
typedef enum _POLICY_THROTTLE_TARGET {
    POLICY_THROTTLE_SYNTHESIS_RATE      = 0,  // Mutations per second
    POLICY_THROTTLE_REMAP_RATE          = 1,  // Function migrations per second
    POLICY_THROTTLE_DMA_THROUGHPUT      = 2,  // DMA covert channel bandwidth
    POLICY_THROTTLE_IDENTITY_ROTATION   = 3,  // MAC/Serial/UUID rotation frequency
    POLICY_THROTTLE_TPM_ATTESTATION     = 4,  // TPM attestation frequency
    POLICY_THROTTLE_SEV_SNP_OPS         = 5,  // SEV-SNP operations rate
    POLICY_THROTTLE_STEALTH_COMMS       = 6,  // Stealth communication frequency
    POLICY_THROTTLE_HOTPATCH_RATE       = 7   // Hotpatch execution rate
} POLICY_THROTTLE_TARGET;

// Sprint 24: Command Path Security
typedef enum _POLICY_COMMAND_TYPE {
    POLICY_CMD_NONE           = 0,
    POLICY_CMD_SET_PROFILE    = 1,
    POLICY_CMD_SET_THRESHOLDS = 2,
    POLICY_CMD_SET_THROTTLE   = 3,
    POLICY_CMD_RECALIBRATE    = 4,
    POLICY_CMD_SET_AUTO_MODE  = 5,
    POLICY_CMD_EMERGENCY_MUTATE = 6,
    POLICY_CMD_SANITIZE_CACHE = 7,
    POLICY_CMD_SANITIZE_BRANCH = 8,
    POLICY_CMD_ROTATE_IDENTITY = 9,
    POLICY_CMD_GET_STATE      = 10,
    POLICY_CMD_GET_HISTORY    = 11
} POLICY_COMMAND_TYPE;

typedef struct _POLICY_COMMAND_HEADER {
    POLICY_COMMAND_TYPE Type;
    UINT64 SequenceNumber;          // Monotonically increasing
    UINT64 Timestamp;               // TSC at creation
    UINT64 CorrelationId;           // For tracing
    UINT32 PayloadSize;
    UINT8 Signature[POLICY_CMD_SIGNATURE_SIZE];  // PQC signature
    UINT8 Reserved[32];
} POLICY_COMMAND_HEADER, *PPOLICY_COMMAND_HEADER;

typedef struct _POLICY_SIGNED_COMMAND {
    POLICY_COMMAND_HEADER Header;
    UINT8 Payload[POLICY_CMD_MAX_PAYLOAD];
} POLICY_SIGNED_COMMAND, *PPOLICY_SIGNED_COMMAND;

// ============================================================================
// Profile Configuration Structure
// ============================================================================
typedef struct _POLICY_PROFILE_CONFIG {
    POLICY_OPERATIONAL_PROFILE ProfileId;
    CHAR Name[64];
    CHAR Description[256];
    
    // Sprint 24: Hysteresis configuration per profile
    UINT32 MinDwellTimeMs;              // Minimum time before leaving this profile
    UINT32 UpgradeHysteresisPct;        // % above threshold to upgrade
    UINT32 DowngradeHysteresisPct;      // % below threshold to downgrade
    UINT32 UpgradeTimeWindowMs;         // Time at high level before upgrade
    UINT32 DowngradeTimeWindowMs;       // Time at low level before downgrade
    
    // Mutation parameters
    UINT32 MutationIntervalMs;           // Base mutation interval
    UINT32 MutationIntensity;            // 0-100: how aggressive
    BOOLEAN EnableSynthesis;             // Enable code synthesis
    BOOLEAN EnableISR;                   // Enable instruction substitution
    BOOLEAN EnableJunkInjection;         // Enable junk code injection
    
    // Remapping parameters
    UINT32 RemapIntervalMs;              // Function migration interval
    BOOLEAN EnableRemap;                 // Enable dynamic remapping
    BOOLEAN EnableAtomicMigration;       // Use atomic migration
    UINT32 MaxConcurrentMigrations;      // Parallel migrations
    
    // Identity rotation parameters
    UINT32 IdentityRotationIntervalMs;   // MAC/Serial/UUID rotation
    BOOLEAN EnableIdentityRotation;      // Enable rotation
    UINT32 MaxRotationsPerHour;          // Rate limit
    
    // DMA covert channel parameters
    UINT32 DmaMaxThroughputMbps;         // Bandwidth limit
    BOOLEAN EnableDmaChannel;            // Enable covert channel
    BOOLEAN EnableDmaEncryption;         // Encrypt covert traffic
    
    // Stealth communication parameters
    UINT32 StealthCommsIntervalMs;       // Keepalive/message interval
    BOOLEAN EnableStealthComms;          // Enable stealth comms
    UINT8 MimicryType;                   // STEALTH_MIMICRY_TYPE
    
    // Performance thresholds (dynamic, but profile provides defaults)
    UINT32 MaxJitterUs;                  // Jitter budget
    UINT32 MaxCacheMissRate;             // Per 1000 instructions
    UINT32 MaxTlbMissRate;               // Per 1000 instructions
    UINT32 MinEntropyScore;              // 0-100
    
    // Combat/response parameters
    HIC_THREAT_LEVEL AutoResponseThreshold;  // Threat level for auto-response
    BOOLEAN EnableProactiveMutation;     // Mutate before detection
    BOOLEAN EnableEmergencyRollback;     // Allow emergency rollback
    
    // Resource limits
    UINT32 MaxCpuPercent;                // CPU budget for stealth ops
    UINT32 MaxMemoryKb;                  // Memory budget
} POLICY_PROFILE_CONFIG, *PPOLICY_PROFILE_CONFIG;

// ============================================================================
// Dynamic Threshold Configuration
// ============================================================================
typedef struct _POLICY_DYNAMIC_THRESHOLDS {
    // Jitter thresholds (microseconds)
    UINT32 JitterWarningUs;      // Warning: increase monitoring
    UINT32 JitterThrottleUs;     // Throttle: reduce mutation/remap rate
    UINT32 JitterCriticalUs;     // Critical: emergency profile switch
    
    // Cache/TLB pressure thresholds (per 1000 instructions)
    UINT32 CacheMissWarning;     // Warning threshold
    UINT32 CacheMissThrottle;    // Throttle threshold
    UINT32 TlbMissWarning;
    UINT32 TlbMissThrottle;
    
    // Entropy thresholds (0-100)
    UINT32 EntropyWarning;       // Warning: entropy dropping
    UINT32 EntropyCritical;      // Critical: trigger emergency mutation
    
    // CPU utilization thresholds (percent)
    UINT32 CpuWarningPercent;
    UINT32 CpuThrottlePercent;
    UINT32 CpuCriticalPercent;
    
    // Sprint 24: Hysteresis thresholds
    UINT32 JitterUpgradeHysteresisUs;    // Hysteresis for profile upgrade
    UINT32 JitterDowngradeHysteresisUs;  // Hysteresis for profile downgrade
    UINT32 CacheUpgradeHysteresisPct;
    UINT32 CacheDowngradeHysteresisPct;
    UINT32 EntropyUpgradeHysteresis;
    UINT32 EntropyDowngradeHysteresis;
    
    // Calibration state
    BOOLEAN Calibrated;          // Has baseline been established
    UINT64 BaselineTimestamp;    // When calibration completed
    UINT32 SampleCount;          // Samples in current window
} POLICY_DYNAMIC_THRESHOLDS, *PPOLICY_DYNAMIC_THRESHOLDS;

// ============================================================================
// Sprint 24: Decision Smoothing (Moving Average Filter)
// ============================================================================
typedef struct _POLICY_SMOOTHING_FILTER {
    UINT64 Samples[POLICY_SMOOTHING_WINDOW];
    UINT32 Index;
    UINT32 Count;
    UINT64 Sum;
    BOOLEAN Initialized;
} POLICY_SMOOTHING_FILTER, *PPOLICY_SMOOTHING_FILTER;

typedef struct _POLICY_METRICS_WINDOW {
    POLICY_SMOOTHING_FILTER JitterFilter;
    POLICY_SMOOTHING_FILTER CacheMissFilter;
    POLICY_SMOOTHING_FILTER TlbMissFilter;
    POLICY_SMOOTHING_FILTER EntropyFilter;
    POLICY_SMOOTHING_FILTER CpuFilter;
    UINT64 LastSampleTime;
} POLICY_METRICS_WINDOW, *PPOLICY_METRICS_WINDOW;

// ============================================================================
// Sprint 24: Hysteresis State Machine
// ============================================================================
typedef struct _POLICY_HYSTERESIS_STATE {
    POLICY_OPERATIONAL_PROFILE TargetProfile;      // Desired profile
    POLICY_OPERATIONAL_PROFILE ConfirmedProfile;   // Currently confirmed
    UINT64 TargetSince;               // When target was first requested
    UINT64 ConfirmSince;              // When profile was confirmed
    UINT32 TimeAboveThreshold;        // Time above upgrade threshold
    UINT32 TimeBelowThreshold;        // Time below downgrade threshold
    BOOLEAN UpgradePending;
    BOOLEAN DowngradePending;
    UINT32 ConsecutiveHighSamples;    // For decision smoothing
    UINT32 ConsecutiveLowSamples;
} POLICY_HYSTERESIS_STATE, *PPOLICY_HYSTERESIS_STATE;

// ============================================================================
// Throttle Rule
// ============================================================================
typedef struct _POLICY_THROTTLE_RULE {
    POLICY_THROTTLE_TARGET Target;
    CHAR Name[64];
    BOOLEAN Enabled;
    
    // Throttle curve: maps pressure (0-100) to rate multiplier (0.0-1.0)
    struct {
        UINT32 PressurePercent;   // 0-100+
        UINT32 RateMultiplier;    // 0-1000 (0.000-1.000)
    } Curve[16];
    UINT32 CurvePoints;
    
    // Current state
    UINT32 CurrentRateMultiplier;  // 0-1000
    UINT32 BaseRate;               // Base operations per second
    UINT32 CurrentRate;            // Throttled rate
    UINT64 LastAdjustment;         // Timestamp of last change
} POLICY_THROTTLE_RULE, *PPOLICY_THROTTLE_RULE;

// ============================================================================
// Sprint 24: Encrypted Decision Log Entry
// ============================================================================
typedef struct _POLICY_DECISION_LOG_ENTRY {
    UINT64 Timestamp;
    POLICY_DECISION_SOURCE Source;
    POLICY_OPERATIONAL_PROFILE PreviousProfile;
    POLICY_OPERATIONAL_PROFILE NewProfile;
    CHAR TriggerMetric[64];
    UINT32 TriggerValue;
    UINT32 ThresholdValue;
    CHAR ActionTaken[128];          // Truncated for size
    BOOLEAN WasAutomatic;
    NTSTATUS ResultStatus;
    UINT8 Tag[16];                  // Poly1305 authentication tag
} POLICY_DECISION_LOG_ENTRY, *PPOLICY_DECISION_LOG_ENTRY;

// ============================================================================
// Policy Decision Record (for audit trail - legacy compatibility)
// ============================================================================
typedef struct _POLICY_DECISION_RECORD {
    UINT64 Timestamp;
    POLICY_DECISION_SOURCE Source;
    POLICY_OPERATIONAL_PROFILE PreviousProfile;
    POLICY_OPERATIONAL_PROFILE NewProfile;
    CHAR TriggerMetric[64];        // e.g., "Jitter=85us", "Entropy=42"
    UINT32 TriggerValue;
    UINT32 ThresholdValue;
    CHAR ActionTaken[256];         // Human-readable action description
    BOOLEAN WasAutomatic;
    NTSTATUS ResultStatus;
} POLICY_DECISION_RECORD, *PPOLICY_DECISION_RECORD;

// ============================================================================
// SPRINT 25: MISSION CONTEXT & ORCHESTRATION
// ============================================================================
typedef enum _MISSION_CONTEXT {
    MISSION_IDLE                    = 0,  // No active mission, max stealth
    MISSION_PREPARING               = 1,
    MISSION_ACTIVE_SPOOFING         = 2,
    MISSION_HIGH_THREAT             = 3,  // Detection likely, aggressive evasion
    MISSION_EVADING                 = 4,  // Active evasion, maximum mutation
    MISSION_EMERGENCY               = 5,  // Compromise imminent, survival mode
    MISSION_EXFILTRATING            = 6,  // Covert data exfiltration
    MISSION_CUSTOM                  = 0xFF
} MISSION_CONTEXT;

typedef enum _MISSION_EVENT {
    MISSION_EVENT_NONE              = 0,
    MISSION_EVENT_START_PREPARING   = 1,
    MISSION_EVENT_SPOOFING_ACTIVE   = 2,
    MISSION_EVENT_THREAT_DETECTED   = 3,
    MISSION_EVENT_EVASION_START     = 4,
    MISSION_EVENT_EMERGENCY         = 5,
    MISSION_EVENT_EXFIL_START       = 6,
    MISSION_EVENT_MISSION_COMPLETE  = 7,
    MISSION_EVENT_ABORT             = 8,
    MISSION_EVENT_CONTEXT_CHANGE    = 9
} MISSION_EVENT;

typedef struct _MISSION_CONTEXT_CONFIG {
    MISSION_CONTEXT Context;
    CHAR Name[64];
    CHAR Description[256];
    
    // Policy scaling factors (multiply base thresholds)
    double JitterThresholdScale;      // e.g., 1.5 = accept 50% more jitter
    double CacheMissScale;
    double TlbMissScale;
    double EntropyThresholdScale;
    double CpuThresholdScale;
    double MutationIntensityScale;    // e.g., 2.0 = double mutation rate
    double RemapIntensityScale;
    double IdentityRotationScale;
    double DmaThroughputScale;
    double StealthCommsScale;
    
    // Profile preferences for this mission context
    POLICY_OPERATIONAL_PROFILE PreferredProfile;
    POLICY_OPERATIONAL_PROFILE FallbackProfile;
    
    // Synchronization windows
    UINT32 MutationSyncWindowMs;      // Align mutations to this window
    UINT32 CommsSyncWindowMs;         // Align comms to this window
    BOOLEAN RequireSyncForMutation;   // Only mutate during sync windows
    BOOLEAN RequireSyncForComms;      // Only comm during sync windows
    
    // Proactive defense
    BOOLEAN EnablePreemptiveStealth;  // Act on AI predictions
    BOOLEAN EnableHoneyPatterns;      // Generate decoy patterns
    UINT32 HoneyPatternIntensity;     // 0-100
    UINT32 HoneyTrafficMbps;          // Decoy traffic bandwidth
    
    // State sync
    BOOLEAN EnableStateMirroring;     // Push state to client
    UINT32 StateMirrorIntervalMs;     // Mirror interval
    BOOLEAN EnableMutualAttestation;  // Periodic mutual attestation
    UINT32 AttestationIntervalMs;     // Attestation interval
} MISSION_CONTEXT_CONFIG, *PMISSION_CONTEXT_CONFIG;

typedef struct _MISSION_CONTEXT_STATE {
    MISSION_CONTEXT CurrentContext;
    MISSION_CONTEXT PreviousContext;
    UINT64 ContextSince;              // When current context started
    UINT64 LastEventTimestamp;        // Last mission event
    MISSION_EVENT LastEvent;
    BOOLEAN ContextLocked;            // Prevent auto-switching
    
    // Synchronization state
    UINT64 NextMutationWindow;        // Next allowed mutation window
    UINT64 NextCommsWindow;           // Next allowed comms window
    BOOLEAN InMutationWindow;
    BOOLEAN InCommsWindow;
    
    // Proactive defense state
    BOOLEAN PreemptiveSequenceActive;
    UINT64 PreemptiveSequenceStart;
    UINT32 HoneyPatternsGenerated;
    
    // Mutual attestation
    BOOLEAN AttestationPending;
    UINT64 LastAttestationTimestamp;
    UINT32 AttestationFailures;
} MISSION_CONTEXT_STATE, *PMISSION_CONTEXT_STATE;

typedef enum _PREEMPTIVE_STEALTH_ACTION {
    PREEMPTIVE_NONE                 = 0,
    PREEMPTIVE_PROFILE_SWITCH       = 1 << 0,  // Switch to stealthier profile
    PREEMPTIVE_SANITIZE_CACHE       = 1 << 1,  // Clear caches
    PREEMPTIVE_SANITIZE_BRANCH      = 1 << 2,  // Clear branch predictor
    PREEMPTIVE_ROTATE_KEYS          = 1 << 3,  // Rotate crypto keys
    PREEMPTIVE_ROTATE_IDENTITY      = 1 << 4,  // Rotate MAC/Serial/UUID
    PREEMPTIVE_EMERGENCY_MUTATE     = 1 << 5,  // Full emergency mutation
    PREEMPTIVE_GENERATE_HONEY       = 1 << 6,  // Generate decoy patterns
    PREEMPTIVE_PAUSE_NON_ESSENTIAL  = 1 << 7   // Pause non-critical ops
} PREEMPTIVE_STEALTH_ACTION;

typedef struct _PREEMPTIVE_STEALTH_CONFIG {
    UINT32 ActionMask;                // PREEMPTIVE_STEALTH_ACTION bits
    UINT32 TriggerConfidence;         // Min AI confidence (0-100) to trigger
    HIC_THREAT_LEVEL MinThreatLevel;  // Min threat level
    UINT32 MaxActionsPerMinute;       // Rate limit
    UINT32 CooldownMs;                // Cooldown between sequences
} PREEMPTIVE_STEALTH_CONFIG, *PPREEMPTIVE_STEALTH_CONFIG;

typedef struct _HONEY_PATTERN_CONFIG {
    BOOLEAN Enabled;
    UINT32 TrafficMbps;               // Decoy traffic bandwidth
    UINT32 MemoryPatternKb;           // Decoy memory allocations
    UINT32 CpuPatternPercent;         // Decoy CPU usage
    UINT32 TimingNoiseUs;             // Timing jitter noise
    UINT32 PacketSizeMin;             // Min decoy packet size
    UINT32 PacketSizeMax;             // Max decoy packet size
    UINT32 BurstIntervalMs;           // Burst interval
    BOOLEAN MimicRealTraffic;         // Mimic actual traffic patterns
} HONEY_PATTERN_CONFIG, *PHONEY_PATTERN_CONFIG;

typedef struct _MUTUAL_ATTESTATION_STATE {
    BOOLEAN Enabled;
    UINT64 LastCoreToClient;          // Core attested to client
    UINT64 LastClientToCore;          // Client attested to core
    UINT32 FailuresCoreToClient;
    UINT32 FailuresClientToCore;
    UINT8 CoreNonce[32];              // Core challenge nonce
    UINT8 ClientNonce[32];            // Client challenge nonce
    BOOLEAN CoreVerified;             // Core verified client
    BOOLEAN ClientVerified;           // Client verified core
} MUTUAL_ATTESTATION_STATE, *PMUTUAL_ATTESTATION_STATE;

typedef struct _POLICY_STATE_MIRROR {
    POLICY_OPERATIONAL_PROFILE ActiveProfile;
    POLICY_STABILITY_STATE StabilityState;
    MISSION_CONTEXT CurrentMission;
    UINT32 ThreatLevel;
    UINT64 MaxJitterUs;
    UINT32 EntropyScore;
    UINT32 CpuUtilizationPct;
    BOOLEAN AutoMode;
    BOOLEAN SafeMode;
    UINT64 Timestamp;
    UINT32 SequenceNumber;            // For ordering
} POLICY_STATE_MIRROR, *PPOLICY_STATE_MIRROR;

// Sprint 25: Mission Context API
NTSTATUS PolicyEngineSetMissionContext(
    IN MISSION_CONTEXT Context,
    IN BOOLEAN Force
);
NTSTATUS PolicyEngineGetMissionContext(
    OUT PMISSION_CONTEXT Context
);
NTSTATUS PolicyEngineGetMissionConfig(
    IN MISSION_CONTEXT Context,
    OUT PMISSION_CONTEXT_CONFIG Config
);
NTSTATUS PolicyEngineSetMissionConfig(
    IN const MISSION_CONTEXT_CONFIG* Config
);
NTSTATUS PolicyEngineGetMissionState(
    OUT PMISSION_CONTEXT_STATE State
);
NTSTATUS PolicyEngineSignalMissionEvent(
    IN MISSION_EVENT Event
);

NTSTATUS PolicyEngineSetPreemptiveConfig(
    IN const PREEMPTIVE_STEALTH_CONFIG* Config
);
NTSTATUS PolicyEngineGetPreemptiveConfig(
    OUT PPREEMPTIVE_STEALTH_CONFIG Config
);
NTSTATUS PolicyEngineTriggerPreemptiveSequence(
    IN UINT32 ActionMask
);

NTSTATUS PolicyEngineSetHoneyPatternConfig(
    IN const HONEY_PATTERN_CONFIG* Config
);
NTSTATUS PolicyEngineGetHoneyPatternConfig(
    OUT PHONEY_PATTERN_CONFIG Config
);
NTSTATUS PolicyEngineGenerateHoneyPattern(
    IN UINT32 PatternType
);

NTSTATUS PolicyEngineEnableStateMirroring(
    IN BOOLEAN Enable,
    IN UINT32 IntervalMs
);
NTSTATUS PolicyEngineGetStateMirror(
    OUT PPOLICY_STATE_MIRROR Mirror
);

NTSTATUS PolicyEngineSetMutualAttestationConfig(
    IN BOOLEAN Enable,
    IN UINT32 IntervalMs
);
NTSTATUS PolicyEngineInitiateAttestation(VOID);
NTSTATUS PolicyEngineVerifyAttestation(
    IN const UINT8* Challenge,
    IN UINT32 ChallengeSize,
    OUT PUINT8 Response,
    IN OUT PUINT32 ResponseSize
);
NTSTATUS PolicyEngineGetAttestationState(
    OUT PMUTUAL_ATTESTATION_STATE State
);

NTSTATUS PolicyEngineGetSyncWindowState(
    OUT PBOOLEAN InMutationWindow,
    OUT PBOOLEAN InCommsWindow,
    OUT PUINT64 NextMutationWindow,
    OUT PUINT64 NextCommsWindow
);

NTSTATUS PolicyEngineRegisterMissionCallback(
    IN PVOID Callback,
    IN PVOID Context
);

// ============================================================================
// Sprint 24: Command Sequence State (Anti-Replay)
// ============================================================================
typedef struct _POLICY_COMMAND_SEQUENCE {
    UINT64 LastSequenceNumber;
    UINT64 AcceptedSequences[POLICY_CMD_SEQUENCE_WINDOW / 64];  // Bitmap
    UINT64 WindowStartSequence;
    KSPIN_LOCK Lock;
} POLICY_COMMAND_SEQUENCE, *PPOLICY_COMMAND_SEQUENCE;

// ============================================================================
// Policy Engine Context
// ============================================================================
typedef struct _POLICY_ENGINE_CONTEXT {
    UINT32 Magic;
    UINT32 Version;
    BOOLEAN Initialized;
    BOOLEAN Enabled;
    BOOLEAN AutoMode;              // TRUE = automatic profile switching
    
    // Sprint 24: Stability state
    POLICY_STABILITY_STATE StabilityState;
    UINT64 StabilityStateSince;
    UINT32 DecisionsThisSecond;
    UINT64 LastDecisionReset;
    UINT32 ProfileSwitchesThisMinute;
    UINT64 LastProfileSwitchReset;
    
    // Current state
    POLICY_OPERATIONAL_PROFILE ActiveProfile;
    POLICY_OPERATIONAL_PROFILE PendingProfile;
    UINT64 ProfileSwitchTimestamp;
    UINT32 ProfileSwitchCount;
    
    // Sprint 24: Hysteresis state
    POLICY_HYSTERESIS_STATE Hysteresis;
    
    // Sprint 24: Metrics smoothing window
    POLICY_METRICS_WINDOW MetricsWindow;
    
    // Profile configurations
    POLICY_PROFILE_CONFIG Profiles[POLICY_MAX_PROFILES];
    UINT32 ProfileCount;
    
    // Dynamic thresholds
    POLICY_DYNAMIC_THRESHOLDS Thresholds;
    
    // Throttle rules
    POLICY_THROTTLE_RULE ThrottleRules[POLICY_MAX_THROTTLE_RULES];
    UINT32 ThrottleRuleCount;
    
    // Decision history (legacy)
    POLICY_DECISION_RECORD History[POLICY_HISTORY_SIZE];
    UINT32 HistoryIndex;
    UINT32 HistoryCount;
    
    // Sprint 24: Encrypted decision log
    POLICY_DECISION_LOG_ENTRY DecisionLog[POLICY_LOG_MAX_ENTRIES];
    UINT32 LogIndex;
    UINT32 LogCount;
    UINT8 LogEncryptionKey[POLICY_LOG_ENCRYPTION_KEY_SIZE];
    BOOLEAN LogEncryptionEnabled;
    
    // Sprint 24: Command sequence tracking (anti-replay)
    POLICY_COMMAND_SEQUENCE CommandSequence;
    
    // Calibration
    BOOLEAN CalibrationActive;
    UINT64 CalibrationStartTime;
    UINT32 CalibrationSamples;
    struct {
        UINT64 SumJitterUs;
        UINT64 SumCacheMisses;
        UINT64 SumTlbMisses;
        UINT64 SumEntropy;
        UINT32 Count;
    } CalibrationAccumulator;
    
    // Integration hooks
    BOOLEAN ProfilerHooked;
    BOOLEAN CombatHooked;
    BOOLEAN AiCombatHooked;
    BOOLEAN StealthAuditHooked;
    
    // Sprint 24: Stealth comms tunnel for commands
    BOOLEAN CommandTunnelEnabled;
    UINT64 CommandTunnelSessionId;
    
    // DPC/Timer for periodic evaluation
    KDPC EvaluationDpc;
    KTIMER EvaluationTimer;
    BOOLEAN EvaluationActive;
    
    // Lock
    KSPIN_LOCK Lock;
    
    // Statistics
    UINT64 TotalDecisions;
    UINT64 AutoDecisions;
    UINT64 ManualDecisions;
    UINT64 ThrottleAdjustments;
    UINT64 EmergencySwitches;
    UINT64 CalibrationCycles;
    UINT64 RejectedCommands;        // Sprint 24: Failed verification
    UINT64 ReplayAttempts;          // Sprint 24: Anti-replay hits
} POLICY_ENGINE_CONTEXT, *PPOLICY_ENGINE_CONTEXT;

// ============================================================================
// Sprint 24: Command Verification Result
// ============================================================================
typedef struct _POLICY_COMMAND_VERIFY_RESULT {
    BOOLEAN Valid;
    BOOLEAN ReplayDetected;
    BOOLEAN SignatureValid;
    BOOLEAN TimestampValid;
    POLICY_COMMAND_TYPE Type;
    UINT64 SequenceNumber;
} POLICY_COMMAND_VERIFY_RESULT, *PPOLICY_COMMAND_VERIFY_RESULT;

// ============================================================================
// Public API
// ============================================================================

// Initialization
NTSTATUS PolicyEngineInitialize(VOID);
VOID     PolicyEngineCleanup(VOID);
PPOLICY_ENGINE_CONTEXT PolicyEngineGetContext(VOID);

// Profile Management
NTSTATUS PolicyEngineRegisterProfile(IN const POLICY_PROFILE_CONFIG* Profile);
NTSTATUS PolicyEngineUnregisterProfile(IN POLICY_OPERATIONAL_PROFILE ProfileId);
NTSTATUS PolicyEngineSetActiveProfile(IN POLICY_OPERATIONAL_PROFILE ProfileId, IN BOOLEAN ForceAtomic);
NTSTATUS PolicyEngineGetActiveProfile(OUT PPOLICY_OPERATIONAL_PROFILE ProfileId);
NTSTATUS PolicyEngineGetProfileConfig(IN POLICY_OPERATIONAL_PROFILE ProfileId, OUT PPOLICY_PROFILE_CONFIG Config);

// Sprint 24: Hysteresis Configuration
NTSTATUS PolicyEngineSetHysteresisConfig(
    IN POLICY_OPERATIONAL_PROFILE ProfileId,
    IN UINT32 MinDwellTimeMs,
    IN UINT32 UpgradeHysteresisPct,
    IN UINT32 DowngradeHysteresisPct,
    IN UINT32 UpgradeTimeWindowMs,
    IN UINT32 DowngradeTimeWindowMs
);
NTSTATUS PolicyEngineGetHysteresisState(OUT PPOLICY_HYSTERESIS_STATE State);

// Sprint 24: Decision Smoothing Configuration
NTSTATUS PolicyEngineSetSmoothingWindow(IN UINT32 WindowSize);
NTSTATUS PolicyEngineGetSmoothedMetrics(
    OUT PUINT64 AvgJitterUs,
    OUT PUINT64 AvgCacheMissRate,
    OUT PUINT64 AvgTlbMissRate,
    OUT PUINT64 AvgEntropy,
    OUT PUINT64 AvgCpuPercent
);

// Dynamic Thresholds
NTSTATUS PolicyEngineUpdateThresholds(IN const POLICY_DYNAMIC_THRESHOLDS* Thresholds);
NTSTATUS PolicyEngineGetThresholds(OUT PPOLICY_DYNAMIC_THRESHOLDS Thresholds);
NTSTATUS PolicyEngineRecalibrateThresholds(VOID);

// Throttle Control
NTSTATUS PolicyEngineRegisterThrottleRule(IN const POLICY_THROTTLE_RULE* Rule);
NTSTATUS PolicyEngineUnregisterThrottleRule(IN POLICY_THROTTLE_TARGET Target);
NTSTATUS PolicyEngineGetThrottleState(IN POLICY_THROTTLE_TARGET Target, OUT PUINT32 CurrentRateMultiplier, OUT PUINT32 CurrentRate);
NTSTATUS PolicyEngineApplyThrottle(IN POLICY_THROTTLE_TARGET Target, IN UINT32 PressurePercent);

// Closed-Loop Evaluation
NTSTATUS PolicyEngineEvaluate(IN POLICY_DECISION_SOURCE Source, IN PVOID MetricsData);
VOID     PolicyEngineEvaluationDpcRoutine(PKDPC Dpc, PVOID DeferredContext, PVOID SystemArgument1, PVOID SystemArgument2);
NTSTATUS PolicyEngineStartEvaluationLoop(IN UINT32 IntervalMs);
VOID     PolicyEngineStopEvaluationLoop(VOID);

// Sprint 24: Stability Guardrails
NTSTATUS PolicyEngineCheckStabilityGuardrails(VOID);
VOID     PolicyEngineEnterSafeMode(VOID);
NTSTATUS PolicyEngineExitSafeMode(VOID);
NTSTATUS PolicyEngineGetStabilityState(OUT PPOLICY_STABILITY_STATE State);

// Security Telemetry Integration
NTSTATUS PolicyEngineOnStealthAuditResult(IN const STEALTH_AUDIT_RESULTS* Results);
NTSTATUS PolicyEngineOnCombatThreat(IN HIC_THREAT_SOURCE Source, IN HIC_THREAT_LEVEL Level, IN UINT64 CorrelationId);
NTSTATUS PolicyEngineOnAiPrediction(IN const HIC_THREAT_PREDICTION_OUTPUT* Prediction);
NTSTATUS PolicyEngineOnIntegrityViolation(IN UINT32 ViolationType, IN PVOID Details);

// Metrics Feed (from profiler)
NTSTATUS PolicyEngineFeedProfilerMetrics(
    IN UINT64 AvgJitterUs,
    IN UINT64 MaxJitterUs,
    IN UINT64 CacheMissRate,      // per 1000 instructions
    IN UINT64 TlbMissRate,        // per 1000 instructions
    IN UINT64 CpuUtilizationPercent,
    IN UINT64 EntropyScore        // 0-100
);

// Sprint 24: Hardened Command Path
NTSTATUS PolicyEngineVerifyCommand(
    IN const POLICY_SIGNED_COMMAND* Command,
    OUT PPOLICY_COMMAND_VERIFY_RESULT Result
);
NTSTATUS PolicyEngineExecuteVerifiedCommand(
    IN const POLICY_SIGNED_COMMAND* Command
);
NTSTATUS PolicyEngineSignCommand(
    IN POLICY_COMMAND_TYPE Type,
    IN const UINT8* Payload,
    IN UINT32 PayloadSize,
    OUT PPOLICY_SIGNED_COMMAND SignedCommand
);

// Sprint 24: Command Tunnel via Stealth Comms
NTSTATUS PolicyEngineEnableCommandTunnel(IN BOOLEAN Enable);
NTSTATUS PolicyEngineSendCommandViaTunnel(
    IN const POLICY_SIGNED_COMMAND* Command,
    OUT PUINT64 OutCorrelationId
);

// Configuration
NTSTATUS PolicyEngineSetAutoMode(IN BOOLEAN Enable);
NTSTATUS PolicyEngineSetConfig(
    IN UINT32 EvaluationIntervalMs,
    IN UINT32 CalibrationWindowMs,
    IN BOOLEAN EnableAutoThrottle,
    IN BOOLEAN EnableEmergencyMutation
);

// Sprint 24: Decision Logging
NTSTATUS PolicyEngineEnableDecisionLogging(IN BOOLEAN Enable, IN const UINT8* Key);
NTSTATUS PolicyEngineGetDecisionLog(
    OUT PPOLICY_DECISION_LOG_ENTRY Entries,
    IN UINT32 MaxEntries,
    OUT PUINT32 OutCount
);
NTSTATUS PolicyEngineClearDecisionLog(VOID);

// Status & Debug
NTSTATUS PolicyEngineGetStats(OUT PVOID Buffer, IN UINT32 BufferSize, OUT PUINT32 OutSize);
NTSTATUS PolicyEngineGetDecisionHistory(OUT PPOLICY_DECISION_RECORD* Records, OUT PUINT32 Count);
VOID     PolicyEngineDumpState(VOID);

// Helpers
FORCEINLINE BOOLEAN PolicyEngineIsInitialized(VOID);
FORCEINLINE const CHAR* PolicyProfileToString(IN POLICY_OPERATIONAL_PROFILE Profile);
BOOLEAN HicPolicyEngineCheckThrottle(IN HIC_POLICY_ACTION Action);

// ============================================================================
// SPRINT 25: MISSION CONTEXT API & SYNCHRONIZED DEFENSE
// ============================================================================

// Mission state types
typedef enum _POLICY_MISSION_STATE {
    POLICY_MISSION_IDLE           = 0,  // No active mission, minimum footprint
    POLICY_MISSION_PREPARING      = 1,  // Pre-mission setup, building context
    POLICY_MISSION_ACTIVE_SPOOFING = 2,
    POLICY_MISSION_HIGH_THREAT    = 3,  // Under active detection/analysis
    POLICY_MISSION_EVADING        = 4,  // Active evasion, aggressive stealth
    POLICY_MISSION_EXTRACTING     = 5,  // Data exfiltration / telemetry dump
    POLICY_MISSION_CLEANUP        = 6   // Post-mission cleanup
} POLICY_MISSION_STATE;

// Mission context configuration
typedef struct _POLICY_MISSION_CONFIG {
    POLICY_MISSION_STATE State;
    UINT64 Timestamp;
    BOOLEAN AcceptHigherJitter;
    BOOLEAN PrioritizeMutation;
    BOOLEAN PrioritizeIdentityRotation; // For EVADING
    BOOLEAN EnableDecoyPatterns;     // For HIGH_THREAT/EVADING
    BOOLEAN EnableProactiveMutation;
    BOOLEAN SynchronizeWithComms;    // Sync mutation with comms windows
    UINT32 MaxAllowedJitterUs;       // Override for current mission
    UINT32 MaxCpuPercent;            // Override for current mission
    UINT32 MutationSyncIntervalMs;   // Sync interval for mutation+comms
    UINT32 DecoyIntervalMs;          // Interval for decoy generation
    CHAR MissionId[64];              // Unique mission identifier
    CHAR Description[256];           // Human-readable description
} POLICY_MISSION_CONFIG, *PPOLICY_MISSION_CONFIG;

// Proactive defense sequence
typedef enum _POLICY_PREEMPTIVE_SEQUENCE {
    PREEMPTIVE_NONE          = 0,
    PREEMPTIVE_STEALTH_SEQ   = 1,  // Profile switch + buffer sanitize + key rotate
    PREEMPTIVE_EVASION_SEQ   = 2,  // Emergency mutate + identity rotate + comms silence
    PREEMPTIVE_DECOY_SEQ     = 3,  // Generate honey-patterns + mask real ops
    PREEMPTIVE_EXTRACT_SEQ   = 4,  // Accelerate telemetry dump + encrypt
    PREEMPTIVE_CUSTOM        = 0xFF
} POLICY_PREEMPTIVE_SEQUENCE;

// Decoy pattern configuration
typedef struct _POLICY_DECOY_CONFIG {
    BOOLEAN Enabled;
    UINT32 IntervalMs;               // How often to generate decoys
    UINT32 DecoySize;                // Size of decoy data
    BOOLEAN TimingDecoys;            // Generate timing noise
    BOOLEAN MemoryDecoys;            // Generate memory access patterns
    BOOLEAN NetworkDecoys;           // Generate network traffic patterns
    BOOLEAN CacheDecoys;             // Generate cache pressure patterns
    UINT32 DecoyIntensity;           // 0-100, how aggressive
    CHAR DecoyPattern[64];           // Pattern name for tracking
} POLICY_DECOY_CONFIG, *PPOLICY_DECOY_CONFIG;

// Mutual attestation state
typedef struct _POLICY_ATTESTATION_STATE {
    BOOLEAN ClientAttested;
    BOOLEAN CoreAttested;
    UINT64 LastClientAttestation;
    UINT64 LastCoreAttestation;
    UINT8 ClientNonce[32];
    UINT8 CoreNonce[32];
    UINT8 ClientPubKey[32];
    UINT8 CorePubKey[32];
    BOOLEAN AttestationValid;
    CHAR LastError[256];
} POLICY_ATTESTATION_STATE, *PPOLICY_ATTESTATION_STATE;

// Mission orchestration state
typedef struct _POLICY_MISSION_ORCHESTRATION {
    POLICY_MISSION_CONFIG CurrentMission;
    POLICY_MISSION_CONFIG PendingMission;
    BOOLEAN MissionTransitionPending;
    UINT64 MissionStartTime;
    UINT64 LastSyncTime;
    
    // Synchronization
    BOOLEAN MutationCommsSyncEnabled;
    UINT64 NextMutationWindowStart;
    UINT64 NextMutationWindowEnd;
    UINT32 MutationWindowDurationMs;
    
    // Proactive defense
    BOOLEAN ProactiveDefenseEnabled;
    POLICY_PREEMPTIVE_SEQUENCE LastPreemptiveSequence;
    UINT64 LastPreemptiveTime;
    UINT32 PreemptiveCooldownMs;
    
    // Decoy patterns
    POLICY_DECOY_CONFIG DecoyConfig;
    UINT64 LastDecoyGeneration;
    UINT32 DecoysGenerated;
    
    // Mutual attestation
    POLICY_ATTESTATION_STATE Attestation;
    UINT32 AttestationIntervalMs;
    
    // State mirroring
    BOOLEAN StateMirroringEnabled;
    UINT32 MirrorIntervalMs;
    UINT64 LastMirrorTime;
    
    // Event callbacks
    PVOID OnMissionChange;
    PVOID OnPreemptiveTrigger;
    PVOID OnDecoyGenerated;
    PVOID OnAttestationComplete;
    PVOID Context;
} POLICY_MISSION_ORCHESTRATION, *PPOLICY_MISSION_ORCHESTRATION;

// Mission context API
NTSTATUS PolicyEngineSetMissionState(IN POLICY_MISSION_STATE State, IN const CHAR* MissionId, IN const CHAR* Description);
NTSTATUS PolicyEngineGetMissionState(OUT PPOLICY_MISSION_CONFIG Config);
NTSTATUS PolicyEngineGetMissionOrchestration(OUT PPOLICY_MISSION_ORCHESTRATION Orchestration);

// Mission-driven profile scaling
NTSTATUS PolicyEngineApplyMissionScaling(IN POLICY_MISSION_STATE State);

// Synchronized mutation & comms
NTSTATUS PolicyEngineEnableMutationCommsSync(IN BOOLEAN Enable, IN UINT32 WindowDurationMs);
NTSTATUS PolicyEngineGetMutationWindow(OUT PUINT64 WindowStart, OUT PUINT64 WindowEnd, OUT PUINT32 DurationMs);

// Proactive defense orchestration
NTSTATUS PolicyEngineEnableProactiveDefense(IN BOOLEAN Enable, IN UINT32 CooldownMs);
NTSTATUS PolicyEngineTriggerPreemptiveSequence(IN POLICY_PREEMPTIVE_SEQUENCE Sequence);
NTSTATUS PolicyEngineConfigureDecoyPatterns(IN const POLICY_DECOY_CONFIG* Config);
NTSTATUS PolicyEngineGenerateDecoy(IN POLICY_DECOY_TYPE Type);

// Mutual attestation
NTSTATUS PolicyEngineInitiateMutualAttestation(IN const UINT8* ClientPubKey, IN const UINT8* ClientNonce);
NTSTATUS PolicyEngineRespondToAttestation(IN const UINT8* CorePubKey, IN const UINT8* CoreNonce, IN const UINT8* Signature);
NTSTATUS PolicyEngineVerifyAttestation(OUT PBOOLEAN Valid);

// State mirroring
NTSTATUS PolicyEngineEnableStateMirroring(IN BOOLEAN Enable, IN UINT32 IntervalMs);
NTSTATUS PolicyEnginePushStateToClient(VOID);

// Event-driven coordination
NTSTATUS PolicyEngineRegisterMissionCallbacks(
    IN PVOID OnMissionChange,
    IN PVOID OnPreemptiveTrigger,
    IN PVOID OnDecoyGenerated,
    IN PVOID OnAttestationComplete,
    IN PVOID Context
);

// Helper types for decoy generation
typedef enum _POLICY_DECOY_TYPE {
    POLICY_DECOY_TIMING    = 0,
    POLICY_DECOY_MEMORY    = 1,
    POLICY_DECOY_NETWORK   = 2,
    POLICY_DECOY_CACHE     = 3,
    POLICY_DECOY_CUSTOM    = 0xFF
} POLICY_DECOY_TYPE;

#if defined(__cplusplus)
}
#endif