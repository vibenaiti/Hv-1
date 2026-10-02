// ============================================================================
// hv_forensics.h — Sprint 20: Forensic Evasion & Anti-Forensics
// Memory sanitization, log encryption, artifact protection
// ============================================================================
#pragma once
#include "hvcore.h"
#include "hv_timing_switch.h"
#include "hv_sidechannel.h"

#if defined(__cplusplus)
extern "C" {
#endif

// ============================================================================
// Forensic Evasion Configuration
// ============================================================================
#define HIC_FORENSICS_MAX_SANITIZATION_TARGETS  128
#define HIC_FORENSICS_MAX_LOG_BUFFER_SIZE       8192
#define HIC_FORENSICS_MAX_ENCRYPTED_LOG_SIZE    16384

typedef enum _HIC_SANITIZATION_TYPE {
    HIC_SANITIZE_MEMORY_BUFFER    = 0,  // Temporary memory buffers
    HIC_SANITIZE_CRYPTO_KEYS      = 1,  // Encryption keys
    HIC_SANITIZE_TELEMETRY_LOGS   = 2,  // Telemetry event logs
    HIC_SANITIZE_STACK_TRACES     = 3,  // Stack trace artifacts
    HIC_SANITIZE_REGISTRY_ARTIFACTS = 4, // Registry persistence
    HIC_SANITIZE_FILE_ARTIFACTS   = 5,  // File system artifacts
    HIC_SANITIZE_DRIVER_OBJECTS   = 6,  // Driver object references
    HIC_SANITIZE_TIMER_ARTIFACTS  = 7,  // Timer/DPC artifacts
    HIC_SANITIZE_INTERRUPT_STATE  = 8,  // Interrupt handler state
    HIC_SANITIZE_VCPU_STATE       = 9   // vCPU register/state snapshots
} HIC_SANITIZATION_TYPE;

typedef enum _HIC_LOG_ENCRYPTION_MODE {
    HIC_LOG_ENCRYPT_NONE          = 0,
    HIC_LOG_ENCRYPT_CHACHA20      = 1,
    HIC_LOG_ENCRYPT_AES_GCM       = 2,
    HIC_LOG_ENCRYPT_MUTABLE       = 3   // Format changes per session
} HIC_LOG_ENCRYPTION_MODE;

typedef enum _HIC_ANTI_FORENSIC_ACTION {
    HIC_ANTI_FORENSIC_ZERO_TRACE     = 0,  // Zero memory
    HIC_ANTI_FORENSIC_RANDOMIZE      = 1,  // Fill with random
    HIC_ANTI_FORENSIC_PATTERN_DESTROY = 2, // Destroy known patterns
    HIC_ANTI_FORENSIC_ENCRYPT_REMAIN = 3   // Encrypt and leave
} HIC_ANTI_FORENSIC_ACTION;

typedef struct _HIC_FORENSICS_CONFIG {
    BOOLEAN EnableMemorySanitization;
    BOOLEAN EnableLogEncryption;
    BOOLEAN EnableArtifactProtection;
    BOOLEAN EnableRegistryProtection;
    BOOLEAN EnableFileProtection;
    
    HIC_LOG_ENCRYPTION_MODE LogEncryptionMode;
    BOOLEAN MutableLogFormat;
    UINT32 LogRotationIntervalMs;
    UINT32 MaxLogSize;
    
    BOOLEAN AutoSanitizePostMission;
    BOOLEAN AutoSanitizePostMutation;
    BOOLEAN AutoSanitizeOnThreat;
    UINT32 SanitizationIntervalMs;
    
    HIC_ANTI_FORENSIC_ACTION DefaultAction;
    UINT32 SanitizationPasses;
} HIC_FORENSICS_CONFIG, *PHIC_FORENSICS_CONFIG;

typedef struct _HIC_SANITIZATION_TARGET {
    HIC_SANITIZATION_TYPE Type;
    PVOID Address;
    UINT32 Size;
    HIC_ANTI_FORENSIC_ACTION Action;
    BOOLEAN Recurring;
    UINT32 IntervalMs;
    UINT64 LastSanitized;
    UINT64 NextSanitization;
} HIC_SANITIZATION_TARGET, *PHIC_SANITIZATION_TARGET;

typedef struct _HIC_ENCRYPTED_LOG_ENTRY {
    UINT64 Timestamp;
    UINT32 EventType;
    UINT32 EncryptedSize;
    UINT8 EncryptedData[HIC_FORENSICS_MAX_LOG_BUFFER_SIZE];
    UINT8 Nonce[12];
    UINT8 Tag[16];
    UINT32 FormatVersion;  // Mutates per session
} HIC_ENCRYPTED_LOG_ENTRY, *PHIC_ENCRYPTED_LOG_ENTRY;

typedef struct _HIC_FORENSICS_CONTEXT {
    HIC_FORENSICS_CONFIG Config;
    
    // Sanitization targets
    HIC_SANITIZATION_TARGET Targets[HIC_FORENSICS_MAX_SANITIZATION_TARGETS];
    UINT32 TargetCount;
    KSPIN_LOCK TargetLock;
    
    // Log encryption
    UINT8 LogEncryptionKey[32];
    UINT8 LogNonce[12];
    UINT32 CurrentFormatVersion;
    UINT64 LastLogRotation;
    UINT64 LogBufferBytesWritten;
    
    // Artifact protection
    BOOLEAN RegistryProtected;
    BOOLEAN FilesProtected;
    PVOID RegistryCallbackHandle;
    PVOID FileCallbackHandle;
    
    // Statistics
    UINT64 TotalSanitizations;
    UINT64 TotalLogsEncrypted;
    UINT64 ArtifactsProtected;
    UINT64 RegistryArtifactsBlocked;
    UINT64 FileArtifactsBlocked;
    
    KDPC SanitizationDpc;
    KTIMER SanitizationTimer;
    BOOLEAN TimerActive;
} HIC_FORENSICS_CONTEXT, *PHIC_FORENSICS_CONTEXT;

// ============================================================================
// Anti-Forensics API
// ============================================================================
NTSTATUS HicForensicsInit(const HIC_FORENSICS_CONFIG* config);
VOID     HicForensicsCleanup(VOID);

NTSTATUS HicForensicsConfigure(const HIC_FORENSICS_CONFIG* config);
NTSTATUS HicForensicsGetConfig(PHIC_FORENSICS_CONFIG outConfig);

// Memory sanitization
NTSTATUS HicForensicsRegisterSanitizationTarget(const HIC_SANITIZATION_TARGET* target);
NTSTATUS HicForensicsUnregisterSanitizationTarget(HIC_SANITIZATION_TYPE type, PVOID address);
NTSTATUS HicForensicsSanitizeTarget(const HIC_SANITIZATION_TARGET* target);
NTSTATUS HicForensicsSanitizeAll(VOID);
NTSTATUS HicForensicsSanitizeMemory(PVOID address, UINT32 size, HIC_ANTI_FORENSIC_ACTION action);
NTSTATUS HicForensicsSanitizeCryptoKeys(VOID);
NTSTATUS HicForensicsSanitizeStackTraces(VOID);
NTSTATUS HicForensicsSanitizeVcpuState(PVCPU vcpu);

// Log encryption
NTSTATUS HicForensicsEncryptLogEntry(const UINT8* plaintext, UINT32 size, 
                                      PHIC_ENCRYPTED_LOG_ENTRY outEntry);
NTSTATUS HicForensicsDecryptLogEntry(const HIC_ENCRYPTED_LOG_ENTRY* entry, 
                                      UINT8* outPlaintext, UINT32 maxSize, PUINT32 outSize);
NTSTATUS HicForensicsRotateLogKeys(VOID);
NTSTATUS HicForensicsMutateLogFormat(VOID);

// Artifact protection
NTSTATUS HicForensicsProtectRegistryArtifacts(VOID);
NTSTATUS HicForensicsProtectFileArtifacts(VOID);
NTSTATUS HicForensicsUnprotectArtifacts(VOID);

// Statistics
NTSTATUS HicForensicsGetStatistics(PVOID outStats, UINT32 bufferSize, PUINT32 outSize);
VOID     HicForensicsResetStatistics(VOID);

// ============================================================================
// AI-Guided Combat API
// ============================================================================
#define HIC_AI_MAX_FEATURES             64
#define HIC_AI_MAX_PATTERNS             128
#define HIC_AI_MAX_RESPONSE_CANDIDATES  16

typedef enum _HIC_AI_FEATURE_TYPE {
    HIC_AI_FEATURE_LATENCY_MEAN       = 0,
    HIC_AI_FEATURE_LATENCY_VARIANCE   = 1,
    HIC_AI_FEATURE_JITTER_RATIO       = 2,
    HIC_AI_FEATURE_CACHE_MISS_RATE    = 3,
    HIC_AI_FEATURE_BRANCH_MISS_RATE   = 4,
    HIC_AI_FEATURE_INTERRUPT_FREQ     = 5,
    HIC_AI_FEATURE_VMEXIT_DISTRIBUTION = 6,
    HIC_AI_FEATURE_MEMORY_ACCESS_PATTERN = 7,
    HIC_AI_FEATURE_TIMING_ANOMALY     = 8,
    HIC_AI_FEATURE_HARDWARE_CONSISTENCY = 9,
    HIC_AI_FEATURE_ENTROPY_LEVEL      = 10,
    HIC_AI_FEATURE_THREAT_HISTORY     = 11,
    HIC_AI_FEATURE_RESOURCE_USAGE     = 12
} HIC_AI_FEATURE_TYPE;

typedef enum _HIC_AI_THREAT_PREDICTION {
    HIC_AI_PREDICT_NONE          = 0,
    HIC_AI_PREDICT_TIMING_ATTACK = 1,
    HIC_AI_PREDICT_SIDE_CHANNEL  = 2,
    HIC_AI_PREDICT_MEMORY_SCAN   = 3,
    HIC_AI_PREDICT_DETECTION     = 4,
    HIC_AI_PREDICT_INTEGRITY_FAIL = 5,
    HIC_AI_PREDICT_LATENCY_SPIKE  = 6,
    HIC_AI_PREDICT_HARDWARE_ANOMALY = 7
} HIC_AI_THREAT_PREDICTION;

typedef struct _HIC_AI_FEATURE_VECTOR {
    UINT32 FeatureCount;
    DOUBLE Features[HIC_AI_MAX_FEATURES];
    UINT64 Timestamp;
    BOOLEAN Valid;
} HIC_AI_FEATURE_VECTOR, *PHIC_AI_FEATURE_VECTOR;

typedef struct _HIC_AI_PATTERN {
    HIC_AI_THREAT_PREDICTION Prediction;
    DOUBLE Confidence;
    HIC_AI_FEATURE_VECTOR PatternVector;
    UINT32 OccurrenceCount;
    UINT64 LastSeen;
    DOUBLE Weight;
} HIC_AI_PATTERN, *PHIC_AI_PATTERN;

typedef enum _HIC_AI_RESPONSE_STRATEGY {
    HIC_AI_STRATEGY_NONE          = 0,
    HIC_AI_STRATEGY_MUTATE        = 1,
    HIC_AI_STRATEGY_ROLLBACK      = 2,
    HIC_AI_STRATEGY_STEALTH       = 3,
    HIC_AI_STRATEGY_HOTPATCH      = 4,
    HIC_AI_STRATEGY_SANITIZE      = 5,
    HIC_AI_STRATEGY_ROTATE_KEYS   = 6,
    HIC_AI_STRATEGY_HIBERNATE     = 7,
    HIC_AI_STRATEGY_DECOY         = 8
} HIC_AI_RESPONSE_STRATEGY;

typedef struct _HIC_AI_RESPONSE_CANDIDATE {
    HIC_AI_RESPONSE_STRATEGY Strategy;
    DOUBLE Score;
    DOUBLE ExpectedLatency;
    DOUBLE ExpectedSuccessRate;
    DOUBLE ResourceCost;
    UINT32 Priority;
    CHAR Reasoning[256];
} HIC_AI_RESPONSE_CANDIDATE, *PHIC_AI_RESPONSE_CANDIDATE;

typedef struct _HIC_FORENSICS_AI_COMBAT_CONFIG {
    BOOLEAN EnablePredictiveEngine;
    BOOLEAN EnableHeuristicResponse;
    BOOLEAN EnableContinuousLearning;
    BOOLEAN EnableContinuousIdentityRotation;
    BOOLEAN EnableHardwareConsistencyValidation;
    
    DOUBLE PredictionThreshold;
    DOUBLE ResponseScoreThreshold;
    UINT32 FeatureWindowSize;
    UINT32 MaxPatterns;
    UINT32 LearningIntervalMs;
    UINT32 IdentityRotationIntervalMs;
    
    // Weights for heuristic scoring
    DOUBLE WeightLatency;
    DOUBLE WeightStealth;
    DOUBLE WeightPerformance;
    DOUBLE WeightResource;
    DOUBLE WeightRisk;
} HIC_FORENSICS_AI_COMBAT_CONFIG, *PHIC_FORENSICS_AI_COMBAT_CONFIG;

typedef struct _HIC_FORENSICS_AI_COMBAT_CONTEXT {
    HIC_FORENSICS_AI_COMBAT_CONFIG Config;
    
    // Pattern database
    HIC_AI_PATTERN Patterns[HIC_AI_MAX_PATTERNS];
    UINT32 PatternCount;
    KSPIN_LOCK PatternLock;
    
    // Feature history
    HIC_AI_FEATURE_VECTOR FeatureHistory[HIC_AI_MAX_FEATURES];
    UINT32 FeatureHistoryCount;
    
    // Identity rotation
    BOOLEAN IdentityRotationActive;
    UINT64 LastIdentityRotation;
    UINT64 IdentityRotationInterval;
    
    // Hardware consistency
    BOOLEAN ConsistencyValidationEnabled;
    UINT64 LastConsistencyCheck;
    
    // Statistics
    UINT64 TotalPredictions;
    UINT64 CorrectPredictions;
    UINT64 TotalResponsesSelected;
    UINT64 SuccessfulResponses;
    UINT64 IdentityRotations;
    UINT64 ConsistencyViolations;
    
    KDPC AIDpc;
    KTIMER AITimer;
    BOOLEAN TimerActive;
} HIC_FORENSICS_AI_COMBAT_CONTEXT, *PHIC_FORENSICS_AI_COMBAT_CONTEXT;

NTSTATUS HicForensicsAICombatInit(const HIC_FORENSICS_AI_COMBAT_CONFIG* config);
VOID     HicForensicsAICombatCleanup(VOID);

NTSTATUS HicForensicsAICombatConfigure(const HIC_FORENSICS_AI_COMBAT_CONFIG* config);
NTSTATUS HicForensicsAICombatGetConfig(PHIC_FORENSICS_AI_COMBAT_CONFIG outConfig);

// Predictive engine
NTSTATUS HicForensicsAICombatExtractFeatures(PHIC_AI_FEATURE_VECTOR outVector);
NTSTATUS HicForensicsAICombatPredictThreat(const HIC_AI_FEATURE_VECTOR* features,
                                   HIC_AI_THREAT_PREDICTION* outPrediction, 
                                   DOUBLE* outConfidence);
NTSTATUS HicForensicsAICombatLearnPattern(const HIC_AI_FEATURE_VECTOR* features,
                                  HIC_AI_THREAT_PREDICTION actualThreat);
NTSTATUS HicForensicsAICombatUpdatePatternWeights(VOID);

// Heuristic response selection
NTSTATUS HicForensicsAICombatSelectResponse(const HIC_AI_FEATURE_VECTOR* features,
                                    HIC_AI_THREAT_PREDICTION prediction,
                                    PHIC_AI_RESPONSE_CANDIDATE outCandidates,
                                    UINT32 maxCandidates, PUINT32 outCount);
NTSTATUS HicForensicsAICombatEvaluateCandidate(const HIC_AI_RESPONSE_CANDIDATE* candidate,
                                       DOUBLE* outScore);
NTSTATUS HicForensicsAICombatExecuteSelectedResponse(const HIC_AI_RESPONSE_CANDIDATE* candidate);

// Identity rotation
NTSTATUS HicForensicsAICombatStartIdentityRotation(UINT64 intervalMs);
NTSTATUS HicForensicsAICombatStopIdentityRotation(VOID);
NTSTATUS HicForensicsAICombatRotateIdentity(HIC_MUTATION_SCOPE scope);
NTSTATUS HicForensicsAICombatValidateHardwareConsistency(BOOLEAN* outConsistent, CHAR* outIssues, UINT32 maxIssues);

// Statistics
NTSTATUS HicForensicsAICombatGetStatistics(PVOID outStats, UINT32 bufferSize, PUINT32 outSize);
VOID     HicForensicsAICombatResetStatistics(VOID);

#if defined(__cplusplus)
}
#endif