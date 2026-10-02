// ============================================================================
// hic_mutation_engine.h — Sprint 12: Dynamic Profile Mutation & Hardware Fingerprinting Resistance

// ============================================================================
#pragma once
#include "hic_profile_db.h"

#if defined(__cplusplus)
extern "C" {
#endif

// ============================================================================
// Mutation Engine Configuration
// ============================================================================
#define HIC_MUTATION_MAX_RULES        32
#define HIC_MUTATION_MAX_VARIANTS     256

typedef enum _HIC_MUTATION_TRIGGER {
    HIC_MUTATION_TRIGGER_NONE           = 0,
    HIC_MUTATION_TRIGGER_BOOT           = 1,  // On every boot
    HIC_MUTATION_TRIGGER_TIMER          = 2,  // Periodic (configurable interval)
    HIC_MUTATION_TRIGGER_THREAT         = 3,  // On threat level change
    HIC_MUTATION_TRIGGER_MANUAL         = 4,  // Manual command
    HIC_MUTATION_TRIGGER_DETECTION      = 5   // On detection event
} HIC_MUTATION_TRIGGER;

typedef enum _HIC_MUTATION_SCOPE {
    HIC_MUTATION_SCOPE_FULL             = 0,  // All components
    HIC_MUTATION_SCOPE_SMBIOS           = 1,  // SMBIOS only
    HIC_MUTATION_SCOPE_STORAGE          = 2,  // Storage only
    HIC_MUTATION_SCOPE_NETWORK          = 3,  // Network only
    HIC_MUTATION_SCOPE_CPU              = 4,
    HIC_MUTATION_SCOPE_CUSTOM           = 5   // Custom bitmask
} HIC_MUTATION_SCOPE;

typedef enum _HIC_FINGERPRINT_TARGET {
    HIC_FINGERPRINT_NONE                = 0,
    HIC_FINGERPRINT_TSC                 = 1,  // TSC frequency/offset
    HIC_FINGERPRINT_APIC_TIMER          = 2,  // APIC timer frequency
    HIC_FINGERPRINT_HPET                = 3,  // HPET frequency
    HIC_FINGERPRINT_POWER_MGMT          = 4,  // Power management registers
    HIC_FINGERPRINT_MSR_PLATFORM        = 5,  // MSR_PLATFORM_INFO
    HIC_FINGERPRINT_MSR_FEATURE_CTRL    = 6,  // MSR_FEATURE_CONTROL
    HIC_FINGERPRINT_MSR_TURBO           = 7,  // MSR_TURBO_RATIO_LIMIT
    HIC_FINGERPRINT_MSR_PKG_POWER       = 8,  // MSR_PKG_POWER_LIMIT
    HIC_FINGERPRINT_CACHE_TOPOLOGY      = 9,  // Cache topology (CPUID 0x4/0xB)
    HIC_FINGERPRINT_MEMORY_SPEED        = 10, // Memory speed via CPUID 0x16
    HIC_FINGERPRINT_ALL                 = 0xFFFF
} HIC_FINGERPRINT_TARGET;

// Mutation rule
typedef struct _HIC_MUTATION_RULE {
    HIC_MUTATION_TRIGGER Trigger;
    HIC_MUTATION_SCOPE Scope;
    UINT32 IntervalMs;              // For TIMER trigger
    HIC_THREAT_LEVEL MinThreatLevel; // For THREAT trigger
    BOOLEAN RequireConsistency;     // Ensure cross-component consistency
    BOOLEAN PersistVariant;         // Save variant for next boot
    CHAR Description[128];
} HIC_MUTATION_RULE, *PHIC_MUTATION_RULE;

// Mutation context (runtime state)
typedef struct _HIC_MUTATION_CONTEXT {
    HIC_MUTATION_RULE Rules[HIC_MUTATION_MAX_RULES];
    UINT32 RuleCount;
    
    // Current variant
    HIC_MUTATED_PROFILE CurrentVariant;
    BOOLEAN VariantActive;
    UINT64 VariantTimestamp;
    UINT32 VariantGeneration;
    
    // Fingerprint masking
    UINT32 FingerprintMask;         // Bitmask of HIC_FINGERPRINT_TARGET
    BOOLEAN FingerprintMaskingActive;
    
    // Statistics
    UINT64 TotalMutations;
    UINT64 SuccessfulMutations;
    UINT64 FailedMutations;
    UINT64 LastMutationTimestamp;
    
    // Timer
    KDPC MutationTimerDpc;
    KTIMER MutationTimer;
    BOOLEAN TimerActive;
    
    // Lock
    KSPIN_LOCK Lock;
} HIC_MUTATION_CONTEXT, *PHIC_MUTATION_CONTEXT;

// ============================================================================
// Mutation Engine API
// ============================================================================
NTSTATUS HicMutationEngineInit(VOID);
VOID     HicMutationEngineCleanup(VOID);

NTSTATUS HicMutationAddRule(const HIC_MUTATION_RULE* rule);
NTSTATUS HicMutationRemoveRule(UINT32 ruleIndex);
NTSTATUS HicMutationGetRules(HIC_MUTATION_RULE* outRules, UINT32 maxRules, PUINT32 outCount);
NTSTATUS HicMutationSetDefaultRules(VOID);

NTSTATUS HicMutationTrigger(HIC_MUTATION_TRIGGER trigger, HIC_THREAT_LEVEL threatLevel);
NTSTATUS HicMutationGenerateAndApply(HIC_MUTATION_SCOPE scope, PHIC_MUTATED_PROFILE outVariant);
NTSTATUS HicMutationRevertToBase(VOID);

NTSTATUS HicMutationConfigureFingerprintMask(UINT32 mask);
UINT32   HicMutationGetFingerprintMask(VOID);
NTSTATUS HicMutationEnableFingerprintMasking(BOOLEAN enable);
BOOLEAN  HicMutationIsFingerprintMaskingActive(VOID);

// Fingerprint masking handlers (called from VM-exit)
ULONG HicMaskTscFingerprint(PVCPU vcpu, PGUEST_REGS regs);
ULONG HicMaskApicTimerFingerprint(PVCPU vcpu, PGUEST_REGS regs);
ULONG HicMaskHpetFingerprint(PVCPU vcpu, PGUEST_REGS regs);
ULONG HicMaskPowerMgmtFingerprint(PVCPU vcpu, PGUEST_REGS regs);
ULONG HicMaskCacheTopologyFingerprint(PVCPU vcpu, PGUEST_REGS regs);

// Statistics
NTSTATUS HicMutationGetStats(PVOID outStats, UINT32 bufferSize, PUINT32 outSize);

#if defined(__cplusplus)
}
#endif