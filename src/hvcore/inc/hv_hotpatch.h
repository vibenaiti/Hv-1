// ============================================================================
// hv_hotpatch.h — Sprint 16: Hot-Patching Engine & Runtime Resilience
// Atomic relocation, shadow pages, runtime mutation, string re-encryption
// ============================================================================
#pragma once
#include "hvcore.h"
#include "hv_polymorphic.h"
#include "hv_relocation.h"

#if defined(__cplusplus)
extern "C" {
#endif

// ============================================================================
// Hot-Patching Configuration
// ============================================================================
#define HIC_HOTPATCH_MAX_SHADOW_PAGES     512
#define HIC_HOTPATCH_MAX_MODULES          64
#define HIC_HOTPATCH_MAX_REENCRYPT_STRINGS 1024

typedef enum _HIC_HOTPATCH_STATE {
    HIC_HOTPATCH_STATE_IDLE           = 0,
    HIC_HOTPATCH_STATE_PREPARING      = 1,  // Building shadow pages
    HIC_HOTPATCH_STATE_VALIDATING     = 2,  // Verifying shadow integrity
    HIC_HOTPATCH_STATE_SWITCHING      = 3,  // Atomic EPT switch
    HIC_HOTPATCH_STATE_COMMITTED      = 4,  // Switch complete
    HIC_HOTPATCH_STATE_ROLLING_BACK   = 5,  // Abort and restore
    HIC_HOTPATCH_STATE_FAILED         = 6
} HIC_HOTPATCH_STATE;

typedef enum _HIC_HOTPATCH_TRIGGER {
    HIC_HOTPATCH_TRIGGER_NONE             = 0,
    HIC_HOTPATCH_TRIGGER_THREAT           = 1,  // Threat level change
    HIC_HOTPATCH_TRIGGER_DETECTION        = 2,  // Memory scanner detected
    HIC_HOTPATCH_TRIGGER_LATENCY          = 3,  // Latency budget exceeded
    HIC_HOTPATCH_TRIGGER_MANUAL           = 4,  // Loader command
    HIC_HOTPATCH_TRIGGER_TIMER            = 5,  // Periodic rotation
    HIC_HOTPATCH_TRIGGER_INTEGRITY        = 6,  // Integrity check failed
    HIC_HOTPATCH_TRIGGER_MUTATION_PLAN    = 7   // From adaptive polymorphism
} HIC_HOTPATCH_TRIGGER;

typedef enum _HIC_HOTPATCH_SCOPE {
    HIC_HOTPATCH_SCOPE_FULL           = 0,  // Entire driver
    HIC_HOTPATCH_SCOPE_MODULE         = 1,  // Specific module (network, storage, etc.)
    HIC_HOTPATCH_SCOPE_STRINGS        = 2,  // String re-encryption only
    HIC_HOTPATCH_SCOPE_REGISTERS      = 3,  // Register map rotation
    HIC_HOTPATCH_SCOPE_CONSTANTS      = 4,  // Constant re-masking
    HIC_HOTPATCH_SCOPE_CUSTOM         = 0xFF
} HIC_HOTPATCH_SCOPE;

typedef struct _HIC_SHADOW_PAGE {
    PVOID ShadowVa;              // VA of shadow page (hidden)
    PVOID OriginalVa;            // VA of original page
    UINT64 OriginalPa;           // PA of original page
    UINT64 ShadowPa;             // PA of shadow page
    UINT32 Size;                 // Page size (typically 4KB)
    UINT32 ModuleId;             // Which module this belongs to
    BOOLEAN IsCode;              // TRUE = code, FALSE = data
    BOOLEAN IsModified;          // Has been modified
    UINT32 Checksum;             // CRC32 of shadow content
    UINT64 Timestamp;            // When created
} HIC_SHADOW_PAGE, *PHIC_SHADOW_PAGE;

typedef struct _HIC_HOTPATCH_MODULE {
    UINT32 ModuleId;
    CHAR Name[64];
    PVOID BaseAddress;
    UINT32 Size;
    BOOLEAN IsHotPath;
    BOOLEAN IsMutable;
    UINT32 ShadowPageCount;
    UINT32 ShadowPageIds[32];    // Indices into shadow page array
    UINT8 RegisterMap[16];       // Current register mapping
    UINT64 StringKey[4];         // Current string encryption key
    UINT64 ConstantMaskKey[4];   // Current constant masking key
} HIC_HOTPATCH_MODULE, *PHIC_HOTPATCH_MODULE;

typedef struct _HIC_HOTPATCH_PLAN {
    HIC_HOTPATCH_TRIGGER Trigger;
    HIC_HOTPATCH_SCOPE Scope;
    UINT32 ModuleId;             // 0 = all modules
    BOOLEAN RotateStringKeys;
    BOOLEAN RotateRegisterMap;
    BOOLEAN RotateConstantKeys;
    BOOLEAN ReShuffleCode;
    BOOLEAN ReMaskConstants;
    UINT32 SubstitutionRate;
    UINT32 JunkInjectionRate;
    UINT64 CorrelationId;
    UINT64 DeadlineTimestamp;
    UINT32 TimeoutMs;
} HIC_HOTPATCH_PLAN, *PHIC_HOTPATCH_PLAN;

typedef struct _HIC_HOTPATCH_CONTEXT {
    // State
    HIC_HOTPATCH_STATE State;
    HIC_HOTPATCH_TRIGGER LastTrigger;
    UINT64 LastMutationTimestamp;
    
    // Shadow pages
    HIC_SHADOW_PAGE ShadowPages[HIC_HOTPATCH_MAX_SHADOW_PAGES];
    UINT32 ShadowPageCount;
    
    // Modules
    HIC_HOTPATCH_MODULE Modules[HIC_HOTPATCH_MAX_MODULES];
    UINT32 ModuleCount;
    
    // String re-encryption
    UINT64 StringMasterKey[4];
    UINT64 StringRotationKey[4];
    UINT32 StringsReencrypted;
    UINT64 LastStringRotation;
    UINT32 StringRotationIntervalMs;
    
    // Stack canary rotation
    UINT64 StackCanaryRotationKey[4];
    UINT32 StackCanaryRotationIntervalMs;
    UINT64 LastCanaryRotation;
    
    // Synchronization
    KSPIN_LOCK Lock;
    KDPC VcpuPauseDpc;
    BOOLEAN VcpusPaused;
    UINT32 PausedVcpuMask;
    
    // Statistics
    UINT64 TotalHotPatches;
    UINT64 SuccessfulHotPatches;
    UINT64 FailedHotPatches;
    UINT64 RollbackCount;
    UINT64 TotalSwitchCycles;
    UINT64 TotalStringReencryptions;
    UINT64 TotalCanaryRotations;
    
    // Validation
    BOOLEAN EnableValidation;
    BOOLEAN EnableRollbackOnFailure;
    UINT32 ValidationTimeoutMs;
} HIC_HOTPATCH_CONTEXT, *PHIC_HOTPATCH_CONTEXT;

// ============================================================================
// Hot-Patching Engine API
// ============================================================================
NTSTATUS HicHotPatchEngineInit(VOID);
VOID     HicHotPatchEngineCleanup(VOID);

NTSTATUS HicHotPatchRegisterModule(UINT32 moduleId, const CHAR* name, 
                                    PVOID baseAddress, UINT32 size, 
                                    BOOLEAN isHotPath);
NTSTATUS HicHotPatchCreateShadowPages(UINT32 moduleId);
NTSTATUS HicHotPatchBuildShadowLayout(const HIC_HOTPATCH_PLAN* plan);
NTSTATUS HicHotPatchValidateShadowLayout(UINT32 moduleId);
NTSTATUS HicHotPatchAtomicSwitch(UINT32 moduleId);
NTSTATUS HicHotPatchRollback(UINT32 moduleId);

// vCPU synchronization
NTSTATUS HicHotPatchPauseVcpus(UINT32 vcpuMask, UINT32 timeoutMs);
NTSTATUS HicHotPatchResumeVcpus(UINT32 vcpuMask);
VOID     HicHotPatchVcpuPauseDpc(PKDPC Dpc, PVOID DeferredContext, 
                                  PVOID SystemArgument1, PVOID SystemArgument2);

// String re-encryption
NTSTATUS HicHotPatchReencryptStrings(UINT32 moduleId);
NTSTATUS HicHotPatchRotateStringKeys(VOID);
NTSTATUS HicHotPatchRotateRegisterMap(UINT32 moduleId);
NTSTATUS HicHotPatchRotateConstantKeys(UINT32 moduleId);

// Stack canary rotation
NTSTATUS HicHotPatchRotateStackCanaryKeys(VOID);
NTSTATUS HicHotPatchUpdateStackCanaries(UINT32 moduleId);

// High-level mutation
NTSTATUS HicHotPatchExecutePlan(const HIC_HOTPATCH_PLAN* plan);
NTSTATUS HicHotPatchExecuteIncremental(const HIC_HOTPATCH_PLAN* plan);

// Status & stats
NTSTATUS HicHotPatchGetStatus(PVOID outStatus, UINT32 bufferSize, PUINT32 outSize);
NTSTATUS HicHotPatchGetStats(PVOID outStats, UINT32 bufferSize, PUINT32 outSize);

// ============================================================================
// Runtime Resilience Helpers
// ============================================================================
NTSTATUS HicRuntimeResilienceInit(VOID);
VOID     HicRuntimeResilienceCleanup(VOID);

NTSTATUS HicRuntimeValidateCodeIntegrity(UINT32 moduleId);
NTSTATUS HicRuntimeValidateDataIntegrity(UINT32 moduleId);
NTSTATUS HicRuntimeDetectMemoryScanner(VOID);
NTSTATUS HicRuntimeOnLatencyBudgetExceeded(UINT64 currentLatency, UINT64 budget);

#if defined(__cplusplus)
}
#endif