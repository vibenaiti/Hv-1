// ============================================================================
// hv_ai_combat.h — Sprint 20: AI-Guided Combat Intelligence
// Threat prediction, heuristic response, identity rotation
// ============================================================================
#pragma once
#include <ntddk.h>
#include "hic_threat_types.h"
#include "hv_combat.h"

// AI Combat Configuration
typedef enum _HIC_PREDICTION_MODEL {
    HIC_PREDICTION_TEMPORAL       = 0,  // Time-series + Markov chain
    HIC_PREDICTION_PATTERN        = 1,  // Pattern matching
    HIC_PREDICTION_ANOMALY        = 2,  // Isolation forest-like
    HIC_PREDICTION_CORRELATION    = 3   // Cross-component correlation
} HIC_PREDICTION_MODEL;

typedef enum _HIC_RESPONSE_ACTION {
    HIC_RESPONSE_MUTATE           = 0,  // Trigger mutation
    HIC_RESPONSE_SWITCH_PROFILE   = 1,  // Switch stealth profile
    HIC_RESPONSE_HOTPATCH         = 2,  // Execute hotpatch
    HIC_RESPONSE_SANITIZE         = 3,  // Sanitize cache/branch
    HIC_RESPONSE_ROTATE_IDENTITY  = 4,
    HIC_RESPONSE_ROLLBACK         = 5,  // Emergency rollback
    HIC_RESPONSE_ROTATE_KEYS      = 6,  // Rotate crypto keys
    HIC_RESPONSE_SAFE_FALLBACK    = 7,  // Switch to safe profile
    HIC_RESPONSE_SHUTDOWN         = 8   // Emergency shutdown
} HIC_RESPONSE_ACTION;

// Threat Prediction Input/Output
typedef struct _HIC_THREAT_PREDICTION_INPUT {
    UINT64 Timestamp;
    HIC_THREAT_LEVEL CurrentThreatLevel;
    UINT64 CurrentLatencyCycles;
    UINT64 LatencyBudgetCycles;
    BOOLEAN HardwareConsistent;
    UINT64 SideChannelActivity;
    UINT64 MemoryAccessPattern;
    UINT64 CacheMissRate;
    UINT64 BranchMispredictRate;
    UINT64 InterruptLatencyVariance;
    UINT64 TscOffsetDrift;
    UINT64 DetectionEventsLastHour;
} HIC_THREAT_PREDICTION_INPUT, *PHIC_THREAT_PREDICTION_INPUT;

typedef struct _HIC_THREAT_PREDICTION_OUTPUT {
    HIC_THREAT_LEVEL PredictedThreatLevel;
    double ThreatProbability;           // 0.0 - 1.0
    double Confidence;                  // 0.0 - 1.0
    UINT64 TimeToThreatCycles;          // Estimated cycles until threat
    HIC_THREAT_SOURCE PredictedSource;  // Predicted threat source
    BOOLEAN PreemptiveActionRecommended;
    HIC_RESPONSE_ACTION RecommendedAction;
} HIC_THREAT_PREDICTION_OUTPUT, *PHIC_THREAT_PREDICTION_OUTPUT;

// Response Selection Input/Output
typedef struct _HIC_RESPONSE_SELECTION_INPUT {
    HIC_THREAT_LEVEL ThreatLevel;
    UINT64 LatencyBudgetCycles;
    UINT64 CurrentLatencyCycles;
    BOOLEAN HardwareConsistent;
    UINT64 AvailableMemoryKb;
    UINT64 CpuUtilizationPercent;
    BOOLEAN ActiveMissions;
    UINT32 ActiveMutationCount;
} HIC_RESPONSE_SELECTION_INPUT, *PHIC_RESPONSE_SELECTION_INPUT;

typedef struct _HIC_RESPONSE_SELECTION_OUTPUT {
    HIC_RESPONSE_ACTION SelectedAction;
    UINT32 ActionParam;                 // Parameter for action (e.g., profile index)
    double Confidence;                  // 0.0 - 1.0
    CHAR Reasoning[256];                // Human-readable reasoning
    UINT64 EstimatedLatencyImpactCycles;
    BOOLEAN SafeToExecute;
} HIC_RESPONSE_SELECTION_OUTPUT, *PHIC_RESPONSE_SELECTION_OUTPUT;

// Identity Rotation
typedef enum _HIC_IDENTITY_COMPONENT {
    HIC_IDENTITY_MAC            = 0,
    HIC_IDENTITY_SERIAL         = 1,
    HIC_IDENTITY_UUID           = 2,
    HIC_IDENTITY_CPUID          = 3,
    HIC_IDENTITY_MSR_PLATFORM   = 4,
    HIC_IDENTITY_APIC_TIMER     = 5,
    HIC_IDENTITY_HPET_TIMER     = 6,
    HIC_IDENTITY_POWER_MGMT     = 7
} HIC_IDENTITY_COMPONENT;

typedef struct _HIC_IDENTITY_ROTATION_PLAN {
    BOOLEAN EnableRotation;
    UINT32 RotationIntervalMs;
    UINT32 RotationScope;           // Bitmask of HIC_IDENTITY_COMPONENT
    BOOLEAN EnableHardwareConsistency;
    double ConsistencyThreshold;    // 0.0 - 1.0
    UINT32 MaxRotationPerHour;
} HIC_IDENTITY_ROTATION_PLAN, *PHIC_IDENTITY_ROTATION_PLAN;

// AI Combat Configuration
typedef struct _HIC_AI_COMBAT_CONFIG {
    BOOLEAN EnableThreatPrediction;
    UINT32 PredictionModels;        // Bitmask of HIC_PREDICTION_MODEL
    UINT32 PredictionIntervalMs;
    BOOLEAN PreemptiveActionEnabled;
    double PreemptiveThreshold;     // Confidence threshold for preemptive action
    
    BOOLEAN EnableHeuristicResponse;
    UINT32 ResponseSelectionStrategy; // 0=weighted, 1=ML, 2=rule-based
    
    BOOLEAN EnableIdentityRotation;
    HIC_IDENTITY_ROTATION_PLAN IdentityPlan;
    
    BOOLEAN EnableContinuousLearning;
    UINT32 LearningIntervalMs;
    
    // Callbacks
    VOID (*ThreatCallback)(const HIC_THREAT_PREDICTION_OUTPUT* output, PVOID context);
    PVOID ThreatCallbackContext;
} HIC_AI_COMBAT_CONFIG, *PHIC_AI_COMBAT_CONFIG;

// Prediction Statistics
typedef struct _HIC_AI_PREDICTION_STATS {
    UINT64 TotalPredictions;
    UINT64 CorrectPredictions;
    UINT64 FalsePositives;
    UINT64 FalseNegatives;
    double Accuracy;
    double Precision;
    double Recall;
    double F1Score;
    UINT64 PreemptiveActionsTaken;
    UINT64 SuccessfulPreemptions;
} HIC_AI_PREDICTION_STATS, *PHIC_AI_PREDICTION_STATS;

// API Functions
NTSTATUS HicAICombatInit(const HIC_AI_COMBAT_CONFIG* config);
VOID HicAICombatCleanup(VOID);
NTSTATUS HicAICombatConfigure(const HIC_AI_COMBAT_CONFIG* config);
NTSTATUS HicAICombatGetConfig(PHIC_AI_COMBAT_CONFIG outConfig);
NTSTATUS HicAICombatPredictThreat(const HIC_THREAT_PREDICTION_INPUT* input, PHIC_THREAT_PREDICTION_OUTPUT outOutput);
NTSTATUS HicAICombatSelectResponse(const HIC_RESPONSE_SELECTION_INPUT* input, PHIC_RESPONSE_SELECTION_OUTPUT outOutput);
NTSTATUS HicAICombatRotateIdentity(const HIC_IDENTITY_ROTATION_PLAN* plan);
NTSTATUS HicAICombatValidateIdentityConsistency(PVOID outReport, UINT32 bufferSize, PUINT32 outSize);
NTSTATUS HicAICombatGetPredictionStats(PHIC_AI_PREDICTION_STATS outStats);
NTSTATUS HicAICombatSetThreatCallback(VOID (*callback)(const HIC_THREAT_PREDICTION_OUTPUT*, PVOID), PVOID context);

#ifdef __cplusplus
}
#endif