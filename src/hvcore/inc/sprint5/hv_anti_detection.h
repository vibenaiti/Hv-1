// ============================================================================
// hv_anti_detection.h — Sprint 5: Anti-Detection & Side-Channel Mitigation
// TSC Offset/Scaling Engine, Instruction Latency Normalization, EPT-Based Structure Hiding
// ============================================================================
#pragma once

#include "hvcore.h"

// ============================================================================
// Sprint 5 Constants
// ============================================================================
#define SPRINT5_MAGIC       0x53505235  // 'SPR5'
#define SPRINT5_VERSION     1

// ============================================================================
// Sprint 5 Profiles
// ============================================================================
typedef enum _SPRINT5_PROFILE {
    SPRINT5_PROFILE_STEALTH_INVISIBLE = 0,
    SPRINT5_PROFILE_STEALTH_EXTREME   = 1,
    SPRINT5_PROFILE_STEALTH_BALANCED  = 2,
    SPRINT5_PROFILE_PERFORMANCE       = 3,
    SPRINT5_PROFILE_CUSTOM            = 4,
} SPRINT5_PROFILE;

// ============================================================================
// TSC Offset/Scaling Engine
// ============================================================================
typedef struct _SPRINT5_TSC_ENGINE {
    INT64   TscOffset;
    INT64   TscMultiplier;
    UINT64  LastGuestTsc;
    BOOLEAN MonotonicityEnforced;
    UINT64  MaxStepCycles;
    UINT64  DriftThreshold;
    UINT64  EmaOffset;
    UINT64  EmaCount;
} SPRINT5_TSC_ENGINE, *PSPRINT5_TSC_ENGINE;

#define SPRINT5_TSC_ALPHA_NUM   3
#define SPRINT5_TSC_ALPHA_DEN   256
#define SPRINT5_TSC_MAX_STEP_PCT 25

// ============================================================================
// Instruction Latency Normalization
// ============================================================================
typedef struct _SPRINT5_LATENCY_NORMALIZER {
    UINT64 CpuidLatencySum;
    UINT64 CpuidLatencyCount;
    UINT64 CpuidLatencyAvg;
    UINT64 CpuidLatencyMin;
    UINT64 CpuidLatencyMax;
    
    UINT64 MsrLatencySum;
    UINT64 MsrLatencyCount;
    UINT64 MsrLatencyAvg;
    UINT64 MsrLatencyMin;
    UINT64 MsrLatencyMax;
    
    UINT64 CrLatencySum;
    UINT64 CrLatencyCount;
    UINT64 CrLatencyAvg;
    UINT64 CrLatencyMin;
    UINT64 CrLatencyMax;
    
    UINT64 EptLatencySum;
    UINT64 EptLatencyCount;
    UINT64 EptLatencyAvg;
    UINT64 EptLatencyMin;
    UINT64 EptLatencyMax;
} SPRINT5_LATENCY_NORMALIZER, *PSPRINT5_LATENCY_NORMALIZER;

#define SPRINT5_LATENCY_ALPHA_NUM 3
#define SPRINT5_LATENCY_ALPHA_DEN 256
#define SPRINT5_MAX_STEP_PCT 25

// ============================================================================
// EPT-Based Structure Hiding
// ============================================================================
typedef struct _SPRINT5_HIDDEN_STRUCTURE {
    UINT64 GpaBase;
    UINT32 Pages;
    BOOLEAN Hidden;
    UINT64 DecoyPa;
    PVOID  DecoyVa;
    UINT64 OriginalPa;
    PVOID  OriginalVa;
} SPRINT5_HIDDEN_STRUCTURE, *PSPRINT5_HIDDEN_STRUCTURE;

#define SPRINT5_MAX_HIDDEN_STRUCTURES 64

// ============================================================================
// Interrupt/Exception Masking
// ============================================================================
typedef struct _SPRINT5_INTERRUPT_MASK {
    UINT64 IdtMask;
    UINT64 ExceptionMask;
    BOOLEAN Enabled;
} SPRINT5_INTERRUPT_MASK, *PSPRINT5_INTERRUPT_MASK;

// ============================================================================
// Cache Line Alignment & Isolation
// ============================================================================
#define SPRINT5_CACHE_LINE_SIZE 64
#define SPRINT5_CACHE_LINE_ALIGN(x) (((x) + 63) & ~63)

typedef struct _SPRINT5_CACHE_ISOLATION {
    PVOID IsolatedBuffer;
    UINT32 BufferSize;
    UINT32 CacheLines;
    BOOLEAN Isolated;
} SPRINT5_CACHE_ISOLATION, *PSPRINT5_CACHE_ISOLATION;

// ============================================================================
// Branch Predictor Sanitization
// ============================================================================
typedef struct _SPRINT5_BRANCH_SANITIZER {
    BOOLEAN LbrClearOnEntry;
    BOOLEAN LbrClearOnExit;
    BOOLEAN BtsClearOnEntry;
    BOOLEAN BtsClearOnExit;
    BOOLEAN PredictorSanitization;
    UINT32 SanitizationInterval;
    UINT64 LastSanitization;
    UINT64 SanitizationCount;
    UINT64 PredictorFlushes;
    UINT64 LbrClears;
    UINT64 BtsClears;
} SPRINT5_BRANCH_SANITIZER, *PSPRINT5_BRANCH_SANITIZER;

// ============================================================================
// Sprint 5 State
// ============================================================================
typedef struct _SPRINT5_STATE {
    UINT32 Magic;
    UINT32 Version;
    BOOLEAN Initialized;
    SPRINT5_PROFILE ActiveProfile;
    
    // TSC Engine
    struct {
        INT64 TscOffset;
        INT64 TscMultiplier;
        UINT64 LastGuestTsc;
        BOOLEAN MonotonicityEnforced;
        UINT64 MaxStepCycles;
        UINT64 DriftThreshold;
        UINT64 EmaOffset;
        UINT64 EmaCount;
    } TscEngine;
    
    // Latency Normalizer
    struct {
        UINT64 CpuidLatencySum;
        UINT64 CpuidLatencyCount;
        UINT64 CpuidLatencyAvg;
        UINT64 CpuidLatencyMin;
        UINT64 CpuidLatencyMax;
        
        UINT64 MsrLatencySum;
        UINT64 MsrLatencyCount;
        UINT64 MsrLatencyAvg;
        UINT64 MsrLatencyMin;
        UINT64 MsrLatencyMax;
        
        UINT64 CrLatencySum;
        UINT64 CrLatencyCount;
        UINT64 CrLatencyAvg;
        UINT64 CrLatencyMin;
        UINT64 CrLatencyMax;
        
        UINT64 EptLatencySum;
        UINT64 EptLatencyCount;
        UINT64 EptLatencyAvg;
        UINT64 EptLatencyMin;
        UINT64 EptLatencyMax;
    } LatencyNormalizer;
    
    // Hidden Structures
    struct {
        UINT32 Count;
        struct {
            UINT64 GpaBase;
            UINT32 Pages;
            BOOLEAN Hidden;
            UINT64 DecoyPa;
            PVOID DecoyVa;
            UINT64 OriginalPa;
            PVOID OriginalVa;
        } Structures[64];
    } HiddenStructures;
    
    // Interrupt/Exception Masking
    struct {
        UINT64 IdtMask;
        UINT64 ExceptionMask;
        BOOLEAN Enabled;
    } InterruptMask;
    
    // Cache Isolation
    struct {
        PVOID IsolatedBuffer;
        UINT32 BufferSize;
        UINT32 CacheLines;
        BOOLEAN Isolated;
    } CacheIsolation;
    
    // Branch Sanitizer
    struct {
        BOOLEAN LbrClearOnEntry;
        BOOLEAN LbrClearOnExit;
        BOOLEAN BtsClearOnEntry;
        BOOLEAN BtsClearOnExit;
        BOOLEAN PredictorSanitization;
        UINT32 SanitizationInterval;
        UINT64 LastSanitization;
        UINT64 SanitizationCount;
        UINT64 PredictorFlushes;
        UINT64 LbrClears;
        UINT64 BtsClears;
    } BranchSanitizer;
    
} SPRINT5_STATE, *PSPRINT5_STATE;

// ============================================================================
// Sprint 5 API
// ============================================================================
NTSTATUS Sprint5GlobalInit(VOID);
VOID Sprint5GlobalCleanup(VOID);
NTSTATUS Sprint5VcpuInit(PVCPU vcpu);
VOID Sprint5VcpuCleanup(PVCPU vcpu);

NTSTATUS Sprint5SetProfile(SPRINT5_PROFILE profile);
SPRINT5_PROFILE Sprint5GetProfile(VOID);

NTSTATUS Sprint5ConfigureTscEngine(INT64 offset, INT64 multiplier);
VOID Sprint5GetTscEngineState(PVOID out);

NTSTATUS Sprint5ConfigureLatencyNormalizer(BOOLEAN enable);
VOID Sprint5GetLatencyStats(PVOID out);

NTSTATUS Sprint5ConfigureHiddenStructures(UINT32 count, const UINT64* gpas, const UINT32* pages);
VOID Sprint5GetHiddenStructures(PVOID out);

NTSTATUS Sprint5ConfigureInterruptMask(UINT64 idtMask, UINT64 exceptionMask);
VOID Sprint5GetInterruptMask(PVOID out);

NTSTATUS Sprint5ConfigureCacheIsolation(UINT32 cacheLines);
VOID Sprint5GetCacheIsolation(PVOID out);

NTSTATUS Sprint5ConfigureBranchSanitizer(BOOLEAN lbrEntry, BOOLEAN lbrExit, 
                                         BOOLEAN btsEntry, BOOLEAN btsExit,
                                         UINT32 intervalMs);

VOID Sprint5ResetLatencyStats(VOID);