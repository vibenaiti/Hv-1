// ============================================================================
// hv_combat.h — Sprint 19: Combat Engine & Deployment Hardening
// Automated threat response, adaptive latency, deploy hardening
// ============================================================================
#pragma once
#include "hvcore.h"
#include "hv_timing_switch.h"
#include "hv_sidechannel.h"
#include "hv_polymorphic.h"
#include "hv_mission.h"

#if defined(__cplusplus)
extern "C" {
#endif

// ============================================================================
// Combat Engine Configuration
// ============================================================================
#define HIC_COMBAT_MAX_RESPONSE_RULES    32
#define HIC_COMBAT_MAX_THREAT_HISTORY    256

typedef enum _HIC_COMBAT_STATE {
    HIC_COMBAT_STATE_STANDBY      = 0,
    HIC_COMBAT_STATE_MONITORING   = 1,
    HIC_COMBAT_STATE_ENGAGED      = 2,
    HIC_COMBAT_STATE_EVASIVE      = 3,
    HIC_COMBAT_STATE_RECOVERY     = 4,
    HIC_COMBAT_STATE_STEALTH      = 5
} HIC_COMBAT_STATE;

typedef enum _HIC_THREAT_SOURCE {
    HIC_THREAT_SOURCE_TIMING          = 0,  // Anti-timing detection
    HIC_THREAT_SOURCE_SIDE_CHANNEL    = 1,  // Side-channel anomaly
    HIC_THREAT_SOURCE_INTEGRITY       = 2,  // Integrity violation
    HIC_THREAT_SOURCE_MANUAL          = 3,  // Manual trigger
    HIC_THREAT_SOURCE_LATENCY         = 4,  // Latency budget exceeded
    HIC_THREAT_SOURCE_DETECTION       = 5,  // External detection
    HIC_THREAT_SOURCE_BOOT            = 6,  // Boot environment threat
    HIC_THREAT_SOURCE_MEMORY_SCAN     = 7   // Memory scanner detected
} HIC_THREAT_SOURCE;

typedef enum _HIC_COMBAT_RESPONSE_ACTION {
    HIC_ACTION_NONE                 = 0,
    HIC_ACTION_SWITCH_PROFILE       = 1,  // Switch stealth profile
    HIC_ACTION_MUTATE               = 2,  // Trigger mutation
    HIC_ACTION_HOTPATCH             = 3,  // Execute hotpatch plan
    HIC_ACTION_SANITIZE_CACHE       = 4,  // Sanitize cache
    HIC_ACTION_SANITIZE_BRANCH      = 5,  // Sanitize branch predictor
    HIC_ACTION_ROTATE_KEYS          = 6,  // Rotate crypto keys
    HIC_ACTION_ROTATE_CANARIES      = 7,  // Rotate stack canaries
    HIC_ACTION_ENABLE_STEALTH       = 8,  // Enable stealth mode
    HIC_ACTION_EMERGENCY_ROLLBACK   = 9,  // Emergency rollback
    HIC_ACTION_SAFE_FALLBACK        = 10, // Safe fallback mode
    HIC_ACTION_SHUTDOWN             = 11  // Emergency shutdown
} HIC_COMBAT_RESPONSE_ACTION, *PHIC_COMBAT_RESPONSE_ACTION;

typedef struct _HIC_COMBAT_RESPONSE_RULE {
    HIC_THREAT_SOURCE Source;
    HIC_THREAT_LEVEL MinThreatLevel;
    HIC_COMBAT_RESPONSE_ACTION Action;
    UINT32 ActionParam;          // Profile index, mutation plan ID, etc.
    BOOLEAN AutoExecute;
    BOOLEAN CooldownEnabled;
    UINT32 CooldownMs;
    UINT64 LastTriggered;
    CHAR Description[128];
} HIC_COMBAT_RESPONSE_RULE, *PHIC_COMBAT_RESPONSE_RULE;

typedef struct _HIC_COMBAT_THREAT_EVENT {
    UINT64 Timestamp;
    HIC_THREAT_SOURCE Source;
    HIC_THREAT_LEVEL Level;
    UINT64 CorrelationId;
    CHAR Details[256];
    BOOLEAN ResponseTriggered;
    HIC_COMBAT_RESPONSE_ACTION ResponseAction;
} HIC_COMBAT_THREAT_EVENT, *PHIC_COMBAT_THREAT_EVENT;

typedef struct _HIC_COMBAT_CONFIG {
    BOOLEAN EnableAutoResponse;
    BOOLEAN EnableAdaptiveLatency;
    BOOLEAN EnableProactiveMutation;
    BOOLEAN EnableSafeFallback;
    UINT32 ResponseCooldownMs;
    UINT32 MaxConcurrentResponses;
    HIC_THREAT_LEVEL AutoStealthThreshold;
    HIC_THREAT_LEVEL EmergencyThreshold;
    UINT32 MaxThreatHistory;
} HIC_COMBAT_CONFIG, *PHIC_COMBAT_CONFIG;

typedef struct _HIC_COMBAT_CONTEXT {
    HIC_COMBAT_STATE State;
    HIC_COMBAT_CONFIG Config;
    
    // Response rules
    HIC_COMBAT_RESPONSE_RULE Rules[HIC_COMBAT_MAX_RESPONSE_RULES];
    UINT32 RuleCount;
    
    // Threat history
    struct {
        HIC_COMBAT_THREAT_EVENT Events[HIC_COMBAT_MAX_THREAT_HISTORY];
        UINT32 Index;
        UINT32 Count;
    } ThreatHistory;
    
    // Latency management
    struct {
        UINT64 TargetLatencyCycles;
        UINT64 CurrentJitterBudget;
        BOOLEAN JitterInjectionActive;
        BOOLEAN CycleBurningActive;
        UINT64 AdaptiveTargetCycles;
        UINT64 MeasuredAvgLatency;
        UINT64 MeasuredMaxLatency;
    } LatencyManager;
    
    // Statistics
    UINT64 TotalThreats;
    UINT64 AutoResponses;
    UINT64 SuccessfulEvasions;
    UINT64 FailedResponses;
    UINT64 SafeFallbacks;
    UINT64 EmergencyRollbacks;
    
    KDPC LatencyAdjustDpc;
    KTIMER LatencyAdjustTimer;
    BOOLEAN LatencyAdjustActive;
    
    KSPIN_LOCK Lock;
} HIC_COMBAT_CONTEXT, *PHIC_COMBAT_CONTEXT;

// ============================================================================
// Combat Engine API
// ============================================================================
NTSTATUS HicCombatEngineInit(VOID);
VOID     HicCombatEngineCleanup(VOID);

NTSTATUS HicCombatConfigure(const HIC_COMBAT_CONFIG* config);
NTSTATUS HicCombatGetConfig(PHIC_COMBAT_CONFIG outConfig);
NTSTATUS HicCombatAddResponseRule(const HIC_COMBAT_RESPONSE_RULE* rule);
NTSTATUS HicCombatRemoveRule(UINT32 ruleIndex);
NTSTATUS HicCombatOnThreatDetected(HIC_THREAT_SOURCE source, HIC_THREAT_LEVEL level, 
                                    UINT64 correlationId, const CHAR* details);
NTSTATUS HicCombatEvaluateResponse(HIC_THREAT_SOURCE source, HIC_THREAT_LEVEL level,
                                    PHIC_COMBAT_RESPONSE_ACTION outAction, PUINT32 outParam);
NTSTATUS HicCombatExecuteResponse(HIC_COMBAT_RESPONSE_ACTION action, UINT32 param,
                                   UINT64 correlationId);
NTSTATUS HicCombatSetState(HIC_COMBAT_STATE state);
HIC_COMBAT_STATE HicCombatGetState(VOID);

// Adaptive Latency Management
NTSTATUS HicCombatLatencyManagerInit(VOID);
VOID     HicCombatLatencyManagerCleanup(VOID);
NTSTATUS HicCombatLatencyManagerUpdate(UINT64 currentLatencyCycles, UINT64 budgetCycles);
NTSTATUS HicCombatLatencyManagerGetConfig(PVOID outConfig, UINT32 bufferSize, PUINT32 outSize);
NTSTATUS HicCombatLatencyManagerSetTarget(UINT64 targetCycles);
NTSTATUS HicCombatLatencyManagerEnableAdaptive(BOOLEAN enable);

// ============================================================================
// Deployment Hardening
// ============================================================================
#define HIC_DEPLOY_MAX_OBFUSCATION_PASSES  5

typedef enum _HIC_DEPLOY_OBFUSCATION_LEVEL {
    HIC_DEPLOY_OBFUSCATION_NONE      = 0,
    HIC_DEPLOY_OBFUSCATION_BASIC     = 1,   // String encryption only
    HIC_DEPLOY_OBFUSCATION_STANDARD  = 2,   // + Junk code + Opaque predicates
    HIC_DEPLOY_OBFUSCATION_AGGRESSIVE = 3,  // + Control flow flattening + CFG
    HIC_DEPLOY_OBFUSCATION_PARANOID  = 4    // All + VM-based obfuscation
} HIC_DEPLOY_OBFUSCATION_LEVEL;

typedef struct _HIC_COMBAT_DEPLOY_CONFIG {
    HIC_DEPLOY_OBFUSCATION_LEVEL ObfuscationLevel;
    BOOLEAN EnableStringEncryption;
    BOOLEAN EnableJunkCode;
    BOOLEAN EnableOpaquePredicates;
    BOOLEAN EnableControlFlowFlattening;
    BOOLEAN EnableVMProtection;
    BOOLEAN EnableAntiDebugging;
    BOOLEAN EnableAntiTamper;
    BOOLEAN EnableUniqueBuild;
    CHAR BuildSeed[64];
    UINT32 ObfuscationPasses;
} HIC_COMBAT_DEPLOY_CONFIG, *PHIC_COMBAT_DEPLOY_CONFIG;

NTSTATUS HicDeployHardeningInit(const HIC_COMBAT_DEPLOY_CONFIG* config);
VOID     HicDeployHardeningCleanup(VOID);
NTSTATUS HicDeployGenerateUniqueBuildSeed(CHAR* outSeed, UINT32 maxLen);
NTSTATUS HicDeployApplyObfuscation(PVOID imageBase, UINT32 imageSize, 
                                    const HIC_COMBAT_DEPLOY_CONFIG* config);
NTSTATUS HicDeployVerifyObfuscation(PVOID imageBase, UINT32 imageSize);
NTSTATUS HicDeployGenerateAntiDebugStub(PVOID outBuffer, UINT32 bufferSize, 
                                         PUINT32 outSize);

// Loader Anti-Debugging
NTSTATUS HicLoaderAntiDebugInit(VOID);
VOID     HicLoaderAntiDebugCleanup(VOID);
NTSTATUS HicLoaderAntiDebugInstallHooks(VOID);
NTSTATUS HicLoaderAntiDebugRemoveHooks(VOID);
NTSTATUS HicLoaderAntiDebugDetect(VOID);
NTSTATUS HicLoaderAntiDebugObfuscateEntry(PVOID entryPoint, UINT32 size);

// ============================================================================
// Baremetal Readiness
// ============================================================================
typedef enum _HIC_HARDWARE_COMPAT {
    HIC_HARDWARE_COMPAT_UNKNOWN     = 0,
    HIC_HARDWARE_COMPAT_FULL        = 1,
    HIC_HARDWARE_COMPAT_PARTIAL     = 2,
    HIC_HARDWARE_COMPAT_INCOMPATIBLE = 3
} HIC_HARDWARE_COMPAT;

typedef enum _HIC_BOOT_ENVIRONMENT {
    HIC_BOOT_ENV_UNKNOWN      = 0,
    HIC_BOOT_ENV_CLEAN        = 1,
    HIC_BOOT_ENV_VM           = 2,
    HIC_BOOT_ENV_DEBUGGER     = 3,
    HIC_BOOT_ENV_HYPERVISOR   = 4,
    HIC_BOOT_ENV_ANALYSIS     = 5
} HIC_BOOT_ENVIRONMENT;

typedef struct _HIC_HARDWARE_COMPAT_RESULT {
    HIC_HARDWARE_COMPAT OverallCompat;
    BOOLEAN VmxSupported;
    BOOLEAN SvmSupported;
    BOOLEAN EptSupported;
    BOOLEAN NptSupported;
    BOOLEAN VpidSupported;
    BOOLEAN InvpcidSupported;
    BOOLEAN CatSupported;
    BOOLEAN PcidSupported;
    BOOLEAN RdrandSupported;
    BOOLEAN RdseedSupported;
    BOOLEAN AesniSupported;
    BOOLEAN AvxSupported;
    BOOLEAN Avx2Supported;
    BOOLEAN Avx512Supported;
    BOOLEAN TscInvariant;
    UINT32 MaxVcpus;
    CHAR CpuBrand[64];
    CHAR ChipsetInfo[128];
    CHAR IncompatibilityReason[256];
} HIC_HARDWARE_COMPAT_RESULT, *PHIC_HARDWARE_COMPAT_RESULT;

typedef struct _HIC_BOOT_INTEGRITY_RESULT {
    HIC_BOOT_ENVIRONMENT Environment;
    BOOLEAN SecureBootEnabled;
    BOOLEAN HvciEnabled;
    BOOLEAN DmaProtection;
    BOOLEAN KernelDebuggingEnabled;
    BOOLEAN TestSigningEnabled;
    BOOLEAN DebugPortEnabled;
    CHAR DetectedHypervisor[64];
    CHAR DetectedDebugger[64];
    CHAR DetectedAnalysisTools[256];
    UINT64 BootTimeCycles;
    BOOLEAN IntegrityPassed;
} HIC_BOOT_INTEGRITY_RESULT, *PHIC_BOOT_INTEGRITY_RESULT;

NTSTATUS HicBaremetalReadinessInit(VOID);
VOID     HicBaremetalReadinessCleanup(VOID);

NTSTATUS HicHardwareCompatibilityCheck(PHIC_HARDWARE_COMPAT_RESULT outResult);
NTSTATUS HicBootEnvironmentIntegrityCheck(PHIC_BOOT_INTEGRITY_RESULT outResult);
NTSTATUS HicBaremetalPreDeployCheck(PVOID outReport, UINT32 bufferSize, PUINT32 outSize);
NTSTATUS HicBaremetalGenerateReport(const PHIC_HARDWARE_COMPAT_RESULT hwResult,
                                     const PHIC_BOOT_INTEGRITY_RESULT bootResult,
                                     PVOID outReport, UINT32 bufferSize, PUINT32 outSize);

#if defined(__cplusplus)
}
#endif