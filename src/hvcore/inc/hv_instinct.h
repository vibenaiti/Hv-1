// ============================================================================
// hv_instinct.h — Sprint 26/27: Instinctive Response Layer & Autonomous Threat Mitigation
// Sprint 26: Sub-microsecond reflex actions, autonomous danger assessment, adaptive survival
// Sprint 27: Feedback Regulation & Hysteresis Stabilization
// ============================================================================
#pragma once
#include "hvcore.h"
#include "hv_profiling.h"
#include "hv_combat.h"
#include "hv_ai_combat.h"

#if defined(__cplusplus)
extern "C" {
#endif

// ============================================================================
// INSTINCT ENGINE CONFIGURATION
// ============================================================================
#define INSTINCT_MAX_REFLEX_RULES     32
#define INSTINCT_MAX_THREAT_HISTORY   256
#define INSTINCT_REFLEX_LATENCY_BUDGET_CYCLES  500   // Target: < 500 cycles per reflex
#define INSTINCT_DANGER_WINDOW_MS     100    // Rolling window for danger assessment
#define INSTINCT_MAX_DANGER_SCORE     10000  // Fixed-point 0-10000 (100 = 1.00)

// Sprint 27: Regulation Configuration
#define INSTINCT_MAX_DAMPING_RULES    16
#define INSTINCT_MAX_COOLDOWN_TYPES   16
#define INSTINCT_MAX_BUDGET_CATEGORIES 8
#define INSTINCT_SHADOW_BUFFER_SIZE   (64 * 1024)  // 64KB shadow buffer

// ============================================================================
// DANGER LEVEL & THREAT VECTORS
// ============================================================================
typedef enum _INSTINCT_DANGER_LEVEL {
    INSTINCT_DANGER_NONE          = 0,  // No detectable threat
    INSTINCT_DANGER_LOW           = 1,  // Anomalous but benign patterns
    INSTINCT_DANGER_ELEVATED      = 2,  // Likely analysis/monitoring
    INSTINCT_DANGER_CRITICAL      = 3,  // Active detection/attack
    INSTINCT_DANGER_EXISTENTIAL   = 4   // Imminent compromise/capture
} INSTINCT_DANGER_LEVEL;

typedef enum _INSTINCT_THREAT_VECTOR {
    INSTINCT_VECTOR_NONE              = 0,
    INSTINCT_VECTOR_TIMING_ANALYSIS   = 1 << 0,  // TSC drift, interrupt latency, CPUID timing
    INSTINCT_VECTOR_MEMORY_SCAN       = 1 << 1,  // Memory enumeration, page walks, EPT violations
    INSTINCT_VECTOR_SIDE_CHANNEL      = 1 << 2,  // Cache timing, branch predictor, port contention
    INSTINCT_VECTOR_INTEGRITY_PROBE   = 1 << 3,  // Code checksums, control flow, hypercall probing
    INSTINCT_VECTOR_EXTERNAL_INTEL    = 1 << 4,  // Network recon, hardware fingerprinting
    INSTINCT_VECTOR_AI_PREDICTION     = 1 << 5,  // AI combat engine prediction
    INSTINCT_VECTOR_HYPERVISOR_DETECT = 1 << 6,  // VMX/CPUID/MSR leaf enumeration
    INSTINCT_VECTOR_ALL               = 0x7F
} INSTINCT_THREAT_VECTOR;

// ============================================================================
// REFLEX ACTIONS (Zero-dependency, lock-free execution)
// ============================================================================
typedef enum _INSTINCT_REFLEX_ACTION {
    INSTINCT_REFLEX_NONE                 = 0,
    INSTINCT_REFLEX_IMMEDIATE_SANITIZE   = 1 << 0,  // CLFLUSH + INVD + IBPB
    INSTINCT_REFLEX_PROFILE_ULTRA_STEALTH = 1 << 1, // Atomic profile switch
    INSTINCT_REFLEX_EMERGENCY_MUTATE     = 1 << 2,  // Immediate code mutation
    INSTINCT_REFLEX_LOCKDOWN_MEMORY      = 1 << 3,  // WP/PAGE_GUARD sensitive regions
    INSTINCT_REFLEX_ROTATE_IDENTITY      = 1 << 4,  // MAC/Serial/UUID rotation
    INSTINCT_REFLEX_ROTATE_KEYS          = 1 << 5,  // Crypto key rotation
    INSTINCT_REFLEX_SILENCE_COMMS        = 1 << 6,  // Halt stealth comms
    INSTINCT_REFLEX_EMERGENCY_ROLLBACK   = 1 << 7,  // Restore last known good state
    INSTINCT_REFLEX_DECOY_FLOOD          = 1 << 8,  // Maximum decoy generation
    INSTINCT_REFLEX_HYPERVISOR_HIDE      = 1 << 9,  // VMM transparency max
    INSTINCT_REFLEX_SAFE_FALLBACK        = 1 << 10, // Enter safe fallback mode
    INSTINCT_REFLEX_ALL                  = 0x7FF
} INSTINCT_REFLEX_ACTION;

// ============================================================================
// SPRINT 27: RESPONSE COST TIERS (Proportionality)
// ============================================================================
typedef enum _INSTINCT_RESPONSE_COST {
    INSTINCT_COST_NONE       = 0,
    INSTINCT_COST_NEGLIGIBLE = 1,   // < 0.1% CPU, < 1ms latency (sanitize, subtle decoy)
    INSTINCT_COST_LOW        = 2,   // < 0.5% CPU, < 5ms latency (profile switch, rotate keys)
    INSTINCT_COST_MEDIUM     = 3,   // < 2% CPU, < 20ms latency (rotate identity, mutation)
    INSTINCT_COST_HIGH       = 4,   // < 5% CPU, < 50ms latency (emergency mutate, rollback)
    INSTINCT_COST_CRITICAL   = 5,   // < 15% CPU, < 100ms latency (full decoy flood, lockdown)
    INSTINCT_COST_EXISTENTIAL = 6   // Unlimited (safe fallback, hide HV)
} INSTINCT_RESPONSE_COST;

// Sprint 27: Proportionality mapping - max cost per danger level
typedef struct _INSTINCT_PROPORTIONALITY_MAP {
    INSTINCT_DANGER_LEVEL DangerLevel;
    INSTINCT_RESPONSE_COST MaxAllowedCost;
    INSTINCT_REFLEX_ACTION AllowedActions;
    BOOLEAN AllowEscalation;          // Allow next tier if threat persists
    UINT32 EscalationTimeMs;          // Time before escalation
} INSTINCT_PROPORTIONALITY_MAP, *PINSTINCT_PROPORTIONALITY_MAP;

// ============================================================================
// REFLEX ACTIONS (Zero-dependency, lock-free execution)
// ============================================================================
typedef enum _INSTINCT_REFLEX_ACTION {
    INSTINCT_REFLEX_NONE                 = 0,
    INSTINCT_REFLEX_IMMEDIATE_SANITIZE   = 1 << 0,  // CLFLUSH + INVD + IBPB
    INSTINCT_REFLEX_PROFILE_ULTRA_STEALTH = 1 << 1, // Atomic profile switch
    INSTINCT_REFLEX_EMERGENCY_MUTATE     = 1 << 2,  // Immediate code mutation
    INSTINCT_REFLEX_LOCKDOWN_MEMORY      = 1 << 3,  // WP/PAGE_GUARD sensitive regions
    INSTINCT_REFLEX_ROTATE_IDENTITY      = 1 << 4,  // MAC/Serial/UUID rotation
    INSTINCT_REFLEX_ROTATE_KEYS          = 1 << 5,  // Crypto key rotation
    INSTINCT_REFLEX_SILENCE_COMMS        = 1 << 6,  // Halt stealth comms
    INSTINCT_REFLEX_EMERGENCY_ROLLBACK   = 1 << 7,  // Restore last known good state
    INSTINCT_REFLEX_DECOY_FLOOD          = 1 << 8,  // Maximum decoy generation
    INSTINCT_REFLEX_HYPERVISOR_HIDE      = 1 << 9,  // VMM transparency max
    INSTINCT_REFLEX_SAFE_FALLBACK        = 1 << 10, // Enter safe fallback mode
    INSTINCT_REFLEX_ALL                  = 0x7FF
} INSTINCT_REFLEX_ACTION;

// ============================================================================
// REFLEX TRIGGER RULE
// ============================================================================
typedef struct _INSTINCT_REFLEX_RULE {
    UINT32 RuleId;
    INSTINCT_DANGER_LEVEL MinDangerLevel;
    INSTINCT_THREAT_VECTOR TriggerVectors;   // Bitmask of vectors that trigger
    INSTINCT_REFLEX_ACTION ActionMask;       // Actions to execute
    BOOLEAN AutoExecute;                     // TRUE = immediate, FALSE = queue for review
    BOOLEAN OneShot;                         // TRUE = disable after first trigger
    UINT32 CooldownMs;                       // Minimum time between executions
    UINT64 LastTriggered;                    // Timestamp of last execution
    CHAR Description[128];
} INSTINCT_REFLEX_RULE, *PINSTINCT_REFLEX_RULE;

// ============================================================================
// SPRINT 27: RESPONSE DAMPING (S-Curve Transitions)
// ============================================================================
typedef enum _INSTINCT_DAMPING_STATE {
    INSTINCT_DAMPING_STEADY      = 0,  // Stable at target
    INSTINCT_DAMPING_ACCELERATING = 1, // Ramping up response
    INSTINCT_DAMPING_DECELERATING = 2, // Ramping down response
    INSTINCT_DAMPING_COOLDOWN    = 3   // Forced cooldown
} INSTINCT_DAMPING_STATE;

typedef struct _INSTINCT_DAMPING_CONFIG {
    INSTINCT_DANGER_LEVEL FromLevel;
    INSTINCT_DANGER_LEVEL ToLevel;
    UINT32 AccelerationTimeMs;    // Time to ramp up to full response
    UINT32 DecelerationTimeMs;    // Time to ramp down from full response
    UINT32 S_CurveSteepness;      // 1-10, higher = more gradual
    BOOLEAN EnableOvershootProtection;
} INSTINCT_DAMPING_CONFIG, *PINSTINCT_DAMPING_CONFIG;

typedef struct _INSTINCT_DAMPING_STATE_DATA {
    INSTINCT_DAMPING_STATE State;
    INSTINCT_DANGER_LEVEL TargetLevel;
    INSTINCT_DANGER_LEVEL CurrentLevel;
    UINT64 TransitionStartTime;
    UINT32 TransitionDurationMs;
    UINT32 CurrentIntensityPercent;  // 0-10000
    UINT32 TargetIntensityPercent;   // 0-10000
} INSTINCT_DAMPING_STATE_DATA, *PINSTINCT_DAMPING_STATE_DATA;

// ============================================================================
// SPRINT 27: COOLDOWN & RECOVERY WINDOWS
// ============================================================================
typedef enum _INSTINCT_COOLDOWN_TYPE {
    INSTINCT_COOLDOWN_ACTION_SPECIFIC = 0,  // Per-reflex-action cooldown
    INSTINCT_COOLDOWN_GLOBAL        = 1,    // Global reflex cooldown
    INSTINCT_COOLDOWN_LEVEL_CHANGE  = 2,    // Cooldown after danger level change
    INSTINCT_COOLDOWN_RECOVERY      = 3     // Post-high-cost recovery window
} INSTINCT_COOLDOWN_TYPE;

typedef struct _INSTINCT_COOLDOWN_CONFIG {
    INSTINCT_COOLDOWN_TYPE Type;
    INSTINCT_REFLEX_ACTION ActionMask;     // Which actions this applies to
    INSTINCT_DANGER_LEVEL MinDangerLevel;  // Minimum level to apply
    UINT32 CooldownMs;                     // Base cooldown duration
    UINT32 RecoveryValidationMs;           // Time to validate stability
    BOOLEAN RequireJitterValidation;       // Must verify jitter normalized
    BOOLEAN RequireCpuValidation;          // Must verify CPU normalized
    UINT32 MaxJitterUsForRecovery;         // Jitter threshold for recovery
    UINT32 MaxCpuPctForRecovery;           // CPU threshold for recovery
} INSTINCT_COOLDOWN_CONFIG, *PINSTINCT_COOLDOWN_CONFIG;

typedef struct _INSTINCT_COOLDOWN_STATE {
    INSTINCT_COOLDOWN_TYPE Type;
    UINT64 CooldownUntil;           // Timestamp when cooldown expires
    BOOLEAN InRecoveryWindow;       // TRUE = in post-cooldown validation
    UINT64 RecoveryStartTime;
    UINT32 ValidationFailures;
} INSTINCT_COOLDOWN_STATE, *PINSTINCT_COOLDOWN_STATE;

// ============================================================================
// SPRINT 27: ANTI-OSCILLATION GUARD (AOG)
// ============================================================================
typedef struct _INSTINCT_AOG_CONFIG {
    UINT32 MaxDangerLevelChangesPerWindow;  // Max level changes in window
    UINT32 WindowMs;                        // Time window for rate limiting
    UINT32 MinDwellTimeMs;                  // Minimum time at a level before change
    UINT32 HysteresisBandPercent;           // % band around threshold to prevent flip-flop
    UINT32 MaxProfileSwitchesPerWindow;     // Max mission profile switches
    BOOLEAN EnablePreventiveDamping;        // Pre-emptively damp if approaching limit
} INSTINCT_AOG_CONFIG, *PINSTINCT_AOG_CONFIG;

typedef struct _INSTINCT_AOG_STATE {
    UINT32 LevelChangesInWindow;
    UINT64 WindowStartTime;
    UINT64 LastLevelChangeTime;
    INSTINCT_DANGER_LEVEL LastLevel;
    UINT32 ProfileSwitchesInWindow;
    UINT64 ProfileWindowStartTime;
    BOOLEAN OscillationDetected;
    BOOLEAN DampingActive;
} INSTINCT_AOG_STATE, *PINSTINCT_AOG_STATE;

// ============================================================================
// SPRINT 27: TELEMETRY VALIDATION & FALSE POSITIVE FILTERING
// ============================================================================
typedef enum _INSTINCT_TELEMETRY_FILTER_TYPE {
    INSTINCT_FILTER_MOVING_AVERAGE   = 0,  // Simple moving average
    INSTINCT_FILTER_EWMA             = 1,  // Exponentially weighted moving average
    INSTINCT_FILTER_MEDIAN           = 2,  // Median filter (outlier resistant)
    INSTINCT_FILTER_GRUBBS           = 3,  // Grubbs' test for outliers
    INSTINCT_FILTER_IQR              = 4   // Interquartile range
} INSTINCT_TELEMETRY_FILTER_TYPE;

typedef struct _INSTINCT_TELEMETRY_FILTER_CONFIG {
    INSTINCT_TELEMETRY_FILTER_TYPE Type;
    UINT32 WindowSize;                  // Samples in window
    UINT32 MinSamplesForTrigger;        // Minimum samples before allowing trigger
    double OutlierThreshold;            // Std deviations (Grubbs) or IQR multiplier
    BOOLEAN RequireConsistentSamples;   // N consecutive samples above threshold
    UINT32 RequiredConsistentCount;
    BOOLEAN ConfidenceWeighted;         // Weight by sensor confidence
} INSTINCT_TELEMETRY_FILTER_CONFIG, *PINSTINCT_TELEMETRY_FILTER_CONFIG;

// ============================================================================
// SPRINT 27: RESOURCE BUDGETING
// ============================================================================
typedef enum _INSTINCT_BUDGET_CATEGORY {
    INSTINCT_BUDGET_CPU_PERCENT      = 0,  // CPU utilization budget
    INSTINCT_BUDGET_MEMORY_KB        = 1,  // Memory allocation budget
    INSTINCT_BUDGET_BANDWIDTH_MBPS   = 2,  // Network bandwidth budget
    INSTINCT_BUDGET_LATENCY_US       = 3,  // Added latency budget
    INSTINCT_BUDGET_DECOY_INTENSITY  = 4,  // Decoy generation intensity
    INSTINCT_BUDGET_MUTATION_RATE    = 5,  // Mutation frequency budget
} INSTINCT_BUDGET_CATEGORY;

typedef struct _INSTINCT_BUDGET_CONFIG {
    INSTINCT_DANGER_LEVEL DangerLevel;
    INSTINCT_BUDGET_CATEGORY Category;
    UINT64 BudgetLimit;                 // Hard limit
    UINT64 SoftLimit;                   // Soft limit (warn but allow)
    BOOLEAN EnableGracefulDegradation;  // Reduce quality instead of hard stop
    UINT32 GracefulDegradationSteps;    // Number of quality steps
} INSTINCT_BUDGET_CONFIG, *PINSTINCT_BUDGET_CONFIG;

typedef struct _INSTINCT_BUDGET_STATE {
    INSTINCT_BUDGET_CATEGORY Category;
    UINT64 CurrentUsage;
    UINT64 BudgetLimit;
    UINT64 SoftLimit;
    BOOLEAN SoftLimitExceeded;
    BOOLEAN HardLimitExceeded;
    UINT64 LastResetTime;
} INSTINCT_BUDGET_STATE, *PINSTINCT_BUDGET_STATE;

// ============================================================================
// SPRINT 27: SHADOW-MODE TESTING
// ============================================================================
typedef enum _INSTINCT_SHADOW_ACTION {
    INSTINCT_SHADOW_REFLEX       = 0,  // Simulate reflex action
    INSTINCT_SHADOW_MUTATION     = 1,  // Simulate code mutation
    INSTINCT_SHADOW_DECOY        = 2,  // Simulate decoy generation
    INSTINCT_SHADOW_PROFILE_SWITCH = 3 // Simulate profile change
} INSTINCT_SHADOW_ACTION;

typedef struct _INSTINCT_SHADOW_TEST_REQUEST {
    INSTINCT_SHADOW_ACTION Action;
    INSTINCT_REFLEX_ACTION ReflexMask;
    INSTINCT_DANGER_LEVEL SimulatedLevel;
    UINT8 ShadowBuffer[INSTINCT_SHADOW_BUFFER_SIZE];
    UINT32 BufferSize;
    BOOLEAN MeasureJitterImpact;
    BOOLEAN MeasureCpuImpact;
    BOOLEAN MeasureMemoryImpact;
} INSTINCT_SHADOW_TEST_REQUEST, *PINSTINCT_SHADOW_TEST_REQUEST;

typedef struct _INSTINCT_SHADOW_TEST_RESULT {
    BOOLEAN SimulationValid;
    UINT32 PredictedJitterUs;
    UINT32 PredictedCpuPct;
    UINT32 PredictedMemoryKb;
    UINT32 PredictedLatencyUs;
    BOOLEAN WithinBudget;
    CHAR FailureReason[256];
} INSTINCT_SHADOW_TEST_RESULT, *PINSTINCT_SHADOW_TEST_RESULT;

// ============================================================================
// DANGER ASSESSMENT INPUT (from sensors)
// ============================================================================
typedef struct _INSTINCT_SENSOR_INPUT {
    // Hardware telemetry
    UINT64 AvgJitterUs;
    UINT64 MaxJitterUs;
    UINT32 L1MissRatePct;
    UINT32 L2MissRatePct;
    UINT32 TlbMissRatePct;
    UINT32 BranchMispredictPct;
    UINT32 CacheMissRatePer1k;      // Per 1000 instructions

    // Timing anomalies
    UINT64 TscDriftUs;
    UINT64 InterruptLatencyVarianceUs;
    BOOLEAN CpuidTimingAnomaly;
    BOOLEAN MsrAccessTimingAnomaly;

    // Memory/integrity
    BOOLEAN MemoryScanDetected;
    BOOLEAN PageWalkAnomaly;
    BOOLEAN EptViolationSpike;
    BOOLEAN CodeIntegrityViolation;
    BOOLEAN ControlFlowDeviation;

    // External detection
    BOOLEAN NetworkReconDetected;
    BOOLEAN HardwareFingerprinting;
    BOOLEAN HypervisorEnumeration;

    // AI Combat
    HIC_THREAT_LEVEL AiThreatLevel;
    double AiThreatProbability;     // 0.0 - 1.0
    double AiConfidence;            // 0.0 - 1.0
    HIC_THREAT_SOURCE AiPredictedSource;

    // Timestamp
    UINT64 Timestamp;
} INSTINCT_SENSOR_INPUT, *PINSTINCT_SENSOR_INPUT;

// ============================================================================
// DANGER ASSESSMENT OUTPUT
// ============================================================================
typedef struct _INSTINCT_DANGER_ASSESSMENT {
    INSTINCT_DANGER_LEVEL DangerLevel;
    UINT32 DangerScore;              // 0-10000
    INSTINCT_THREAT_VECTOR ActiveVectors;
    INSTINCT_THREAT_VECTOR PrimaryVector;
    INSTINCT_REFLEX_ACTION RecommendedReflex;
    UINT32 Confidence;               // 0-100
    BOOLEAN ImmediateReflexRequired; // TRUE if > CRITICAL
    CHAR Summary[256];
    UINT64 Timestamp;
} INSTINCT_DANGER_ASSESSMENT, *PINSTINCT_DANGER_ASSESSMENT;

// ============================================================================
// ADAPTIVE MUTATION RATE
// ============================================================================
typedef struct _INSTINCT_AMR_CONFIG {
    UINT32 BaseMutationIntervalMs;       // Base interval (e.g., 30000ms)
    UINT32 MinMutationIntervalMs;        // Hard floor (e.g., 5000ms)
    UINT32 MaxMutationIntervalMs;        // Hard ceiling (e.g., 120000ms)
    UINT32 AggressivenessFactor;         // 0-1000 (multiplier per danger level)
    UINT32 CpuBudgetPercent;             // Max CPU% for mutation (e.g., 15%)
    BOOLEAN EnableAutoTune;              // Auto-adjust based on CPU pressure
} INSTINCT_AMR_CONFIG, *PINSTINCT_AMR_CONFIG;

typedef struct _INSTINCT_AMR_STATE {
    UINT32 CurrentIntervalMs;
    UINT32 CurrentRateMultiplier;        // Fixed-point 1000 = 1.0x
    UINT32 LastDangerLevel;
    UINT64 LastAdjustmentTime;
    UINT32 MutationsLastMinute;
    UINT32 CpuUtilizationPercent;
} INSTINCT_AMR_STATE, *PINSTINCT_AMR_STATE;

// ============================================================================
// DYNAMIC DECOY SCALING
// ============================================================================
typedef struct _INSTINCT_DECOY_SCALING {
    POLICY_DECOY_TYPE Type;
    UINT32 BaseIntensity;                // 0-100
    UINT32 DangerMultiplier[5];          // Per danger level multiplier
    UINT32 MaxIntensity;                 // Cap
    UINT32 MinIntervalMs;                // Min time between generations
    UINT64 LastGeneration;
} INSTINCT_DECOY_SCALING, *PINSTINCT_DECOY_SCALING;

// ============================================================================
// SPRINT 27: REGULATION STATE (Damping, Cooldown, AOG, Budget, Shadow)
// ============================================================================
typedef struct _INSTINCT_REGULATION_STATE {
    // Damping
    INSTINCT_DAMPING_STATE_DATA DampingState;
    INSTINCT_DAMPING_CONFIG DampingConfig[5];  // Per level transition

    // Cooldowns
    INSTINCT_COOLDOWN_STATE Cooldowns[INSTINCT_MAX_COOLDOWN_TYPES];
    INSTINCT_COOLDOWN_CONFIG CooldownConfig[INSTINCT_MAX_COOLDOWN_TYPES];
    UINT32 CooldownCount;

    // Anti-Oscillation Guard
    INSTINCT_AOG_STATE AogState;
    INSTINCT_AOG_CONFIG AogConfig;

    // Telemetry Filtering
    INSTINCT_TELEMETRY_FILTER_CONFIG TelemetryFilters[8];  // Per metric
    UINT32 FilterCount;

    // Resource Budgeting
    INSTINCT_BUDGET_STATE Budgets[INSTINCT_MAX_BUDGET_CATEGORIES];
    INSTINCT_BUDGET_CONFIG BudgetConfig[5][INSTINCT_MAX_BUDGET_CATEGORIES];  // Per danger level

    // Shadow Mode
    BOOLEAN ShadowModeEnabled;
    UINT8* ShadowBuffer;
    UINT32 ShadowBufferSize;

    // Proportionality
    INSTINCT_PROPORTIONALITY_MAP ProportionalityMap[5];  // Per danger level

    // Statistics
    UINT64 DampingTransitions;
    UINT64 CooldownsTriggered;
    UINT64 OscillationsPrevented;
    UINT64 FalsePositivesFiltered;
    UINT64 BudgetViolations;
    UINT64 ShadowTestsRun;
    UINT64 ShadowTestsPassed;
} INSTINCT_REGULATION_STATE, *PINSTINCT_REGULATION_STATE;

// ============================================================================
// INSTINCT ENGINE CONTEXT (Extended with Sprint 27)
// ============================================================================
typedef struct _INSTINCT_ENGINE_CONTEXT {
    UINT32 Magic;
    UINT32 Version;
    BOOLEAN Initialized;
    BOOLEAN Enabled;
    BOOLEAN ReflexModeEnabled;           // TRUE = reflexes bypass policy engine

    // Reflex rules
    INSTINCT_REFLEX_RULE ReflexRules[INSTINCT_MAX_REFLEX_RULES];
    UINT32 ReflexRuleCount;

    // Danger assessment
    INSTINCT_DANGER_ASSESSMENT CurrentAssessment;
    INSTINCT_DANGER_ASSESSMENT History[INSTINCT_MAX_THREAT_HISTORY];
    UINT32 HistoryIndex;
    UINT32 HistoryCount;

    // Threat history for grading
    struct {
        INSTINCT_THREAT_VECTOR Vector;
        INSTINCT_DANGER_LEVEL Level;
        UINT64 Timestamp;
    } ThreatHistory[INSTINCT_MAX_THREAT_HISTORY];
    UINT32 ThreatHistoryIndex;

    // Adaptive Mutation Rate
    INSTINCT_AMR_CONFIG AmrConfig;
    INSTINCT_AMR_STATE AmrState;

    // Dynamic Decoy Scaling
    INSTINCT_DECOY_SCALING DecoyScaling[8];  // Per decoy type
    UINT32 DecoyScalingCount;

    // Safe Fallback
    BOOLEAN SafeFallbackActive;
    UINT64 SafeFallbackTimestamp;
    POLICY_OPERATIONAL_PROFILE PreFallbackProfile;

    // Self-Healing Integration
    BOOLEAN SelfHealingTriggered;
    UINT64 LastHealingTime;
    UINT32 HealingCount;

    // Sprint 27: Regulation
    INSTINCT_REGULATION_STATE Regulation;

    // Statistics
    UINT64 TotalReflexesExecuted;
    UINT64 TotalDangerAssessments;
    UINT64 CriticalDangerEvents;
    UINT64 ExistentialDangerEvents;
    UINT64 FalsePositives;

    // Lock
    KSPIN_LOCK Lock;

    // DPC/Timer for periodic assessment
    KDPC AssessmentDpc;
    KTIMER AssessmentTimer;
    BOOLEAN AssessmentActive;
} INSTINCT_ENGINE_CONTEXT, *PINSTINCT_ENGINE_CONTEXT;

// ============================================================================
// PUBLIC API (Extended with Sprint 27)
// ============================================================================

// Initialization
NTSTATUS InstinctEngineInitialize(VOID);
VOID InstinctEngineCleanup(VOID);
PINSTINCT_ENGINE_CONTEXT InstinctEngineGetContext(VOID);

// Reflex Rules
NTSTATUS InstinctEngineRegisterReflexRule(IN const INSTINCT_REFLEX_RULE* Rule);
NTSTATUS InstinctEngineUnregisterReflexRule(IN UINT32 RuleId);
NTSTATUS InstinctEngineGetReflexRule(IN UINT32 RuleId, OUT PINSTINCT_REFLEX_RULE Rule);
NTSTATUS InstinctEngineEnableReflexMode(IN BOOLEAN Enable);

// Danger Assessment
NTSTATUS InstinctEngineAssessDanger(
    IN const INSTINCT_SENSOR_INPUT* Sensors,
    OUT PINSTINCT_DANGER_ASSESSMENT Assessment
);
NTSTATUS InstinctEngineGetCurrentAssessment(OUT PINSTINCT_DANGER_ASSESSMENT Assessment);
NTSTATUS InstinctEngineGetDangerHistory(
    OUT PINSTINCT_DANGER_ASSESSMENT* Assessments,
    OUT PUINT32 Count
);

// Reflex Execution
NTSTATUS InstinctEngineExecuteReflex(
    IN INSTINCT_REFLEX_ACTION ActionMask,
    IN INSTINCT_THREAT_VECTOR TriggerVector,
    IN const CHAR* Reason
);
NTSTATUS InstinctEngineExecuteImmediateSanitize(VOID);
NTSTATUS InstinctEngineExecuteEmergencyMutate(VOID);
NTSTATUS InstinctEngineExecuteEmergencyRollback(VOID);
NTSTATUS InstinctEngineEnterSafeFallback(VOID);
NTSTATUS InstinctEngineExitSafeFallback(VOID);

// Adaptive Mutation Rate
NTSTATUS InstinctEngineSetAmrConfig(IN const INSTINCT_AMR_CONFIG* Config);
NTSTATUS InstinctEngineGetAmrConfig(OUT PINSTINCT_AMR_CONFIG Config);
NTSTATUS InstinctEngineGetAmrState(OUT PINSTINCT_AMR_STATE State);
NTSTATUS InstinctEngineAdjustMutationRate(IN INSTINCT_DANGER_LEVEL DangerLevel);

// Dynamic Decoy Scaling
NTSTATUS InstinctEngineConfigureDecoyScaling(
    IN POLICY_DECOY_TYPE Type,
    IN const INSTINCT_DECOY_SCALING* Config
);
NTSTATUS InstinctEngineGenerateDecoyForThreat(
    IN INSTINCT_THREAT_VECTOR Vector,
    IN INSTINCT_DANGER_LEVEL Level
);

// Autonomous Threat Grading
NTSTATUS InstinctEngineGradeThreat(
    IN const INSTINCT_SENSOR_INPUT* Sensors,
    OUT PINSTINCT_DANGER_ASSESSMENT Assessment
);
NTSTATUS InstinctEngineAutoCalibrateThresholds(VOID);

// Safe Fallback & Self-Healing
NTSTATUS InstinctEngineCheckMissionMismatch(
    IN POLICY_MISSION_STATE ClientMission,
    IN POLICY_MISSION_STATE CoreMission
);
NTSTATUS InstinctEngineTriggerSelfHealing(
    IN UINT32 CorruptionType,
    IN PVOID Details
);

// ============================================================================
// SPRINT 27: REGULATION API
// ============================================================================

// Response Damping (S-Curve)
NTSTATUS InstinctEngineSetDampingConfig(
    IN const INSTINCT_DAMPING_CONFIG* Config,
    IN INSTINCT_DANGER_LEVEL FromLevel,
    IN INSTINCT_DANGER_LEVEL ToLevel
);
NTSTATUS InstinctEngineGetDampingState(
    OUT PINSTINCT_DAMPING_STATE_DATA State
);

// Proportionality (Threat-to-Action Mapping)
NTSTATUS InstinctEngineSetProportionalityMap(
    IN const INSTINCT_PROPORTIONALITY_MAP* Map,
    IN INSTINCT_DANGER_LEVEL Level
);
NTSTATUS InstinctEngineGetProportionalityMap(
    IN INSTINCT_DANGER_LEVEL Level,
    OUT PINSTINCT_PROPORTIONALITY_MAP Map
);
NTSTATUS InstinctEngineGetActionCost(
    IN INSTINCT_REFLEX_ACTION Action,
    OUT PINSTINCT_RESPONSE_COST Cost
);

// Cooldown & Recovery Windows
NTSTATUS InstinctEngineSetCooldownConfig(
    IN const INSTINCT_COOLDOWN_CONFIG* Config
);
NTSTATUS InstinctEngineGetCooldownState(
    OUT PINSTINCT_COOLDOWN_STATE* States,
    OUT PUINT32 Count
);
NTSTATUS InstinctEngineCheckCooldown(
    IN INSTINCT_REFLEX_ACTION Action,
    OUT PBOOLEAN InCooldown,
    OUT PUINT64 RemainingMs
);

// Anti-Oscillation Guard
NTSTATUS InstinctEngineSetAogConfig(
    IN const INSTINCT_AOG_CONFIG* Config
);
NTSTATUS InstinctEngineGetAogState(
    OUT PINSTINCT_AOG_STATE State
);
NTSTATUS InstinctEngineCheckOscillation(
    IN INSTINCT_DANGER_LEVEL NewLevel,
    OUT PBOOLEAN WouldOscillate
);

// Telemetry Validation
NTSTATUS InstinctEngineSetTelemetryFilter(
    IN const INSTINCT_TELEMETRY_FILTER_CONFIG* Config,
    IN UINT32 MetricIndex
);
NTSTATUS InstinctEngineGetTelemetryFilter(
    IN UINT32 MetricIndex,
    OUT PINSTINCT_TELEMETRY_FILTER_CONFIG Config
);
NTSTATUS InstinctEngineValidateTelemetry(
    IN const INSTINCT_SENSOR_INPUT* Sensors,
    OUT PBOOLEAN Valid,
    OUT PUINT32 FilteredMetrics
);

// Resource Budgeting
NTSTATUS InstinctEngineSetBudgetConfig(
    IN const INSTINCT_BUDGET_CONFIG* Config
);
NTSTATUS InstinctEngineGetBudgetState(
    OUT PINSTINCT_BUDGET_STATE* States,
    OUT PUINT32 Count
);
NTSTATUS InstinctEngineCheckBudget(
    IN INSTINCT_BUDGET_CATEGORY Category,
    IN UINT64 RequestedAmount,
    OUT PBOOLEAN WithinBudget,
    OUT PUINT64 RemainingBudget
);

// Shadow-Mode Testing
NTSTATUS InstinctEngineEnableShadowMode(IN BOOLEAN Enable);
NTSTATUS InstinctEngineRunShadowTest(
    IN const INSTINCT_SHADOW_TEST_REQUEST* Request,
    OUT PINSTINCT_SHADOW_TEST_RESULT Result
);
NTSTATUS InstinctEngineGetShadowResult(
    OUT PINSTINCT_SHADOW_TEST_RESULT Result
);

// Regulation State & Debug
NTSTATUS InstinctEngineGetRegulationState(
    OUT PINSTINCT_REGULATION_STATE State
);
NTSTATUS InstinctEngineGetRegulationStats(
    OUT PVOID Buffer,
    IN UINT32 Size
);

// Status & Debug
NTSTATUS InstinctEngineGetState(OUT PVOID Buffer, IN UINT32 BufferSize, OUT PUINT32 OutSize);
VOID InstinctEngineDumpState(VOID);
NTSTATUS InstinctEngineGetStats(OUT PVOID Stats, IN UINT32 Size);

// Helpers
FORCEINLINE BOOLEAN InstinctEngineIsInitialized(VOID);
FORCEINLINE const CHAR* InstinctDangerLevelToString(IN INSTINCT_DANGER_LEVEL Level);
FORCEINLINE const CHAR* InstinctReflexActionToString(IN INSTINCT_REFLEX_ACTION Action);

#if defined(__cplusplus)
}
#endif