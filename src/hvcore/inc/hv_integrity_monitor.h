// ============================================================================
// hv_integrity_monitor.h — Sprint 10: Anti-Tamper & Integrity Guard
// Self-checksum, structure validation, config HMAC verification
// ============================================================================
#pragma once
#include "hv_types.h"
#include "hvdef.h"

#if defined(__cplusplus)
extern "C" {
#endif

// -----------------------------------------------------------------------------
// Integrity Monitor Types
// -----------------------------------------------------------------------------
#define INTEGRITY_MAX_WATCHED_REGIONS   32
#define INTEGRITY_CHECK_INTERVAL_MS     5000
#define INTEGRITY_HMAC_KEY_SIZE         32
#define INTEGRITY_SHA256_DIGEST_SIZE    32

typedef enum _INTEGRITY_REGION_TYPE {
    INTEGRITY_REGION_DRIVER_TEXT        = 0,  // .text section of HvCore.sys
    INTEGRITY_REGION_DRIVER_DATA        = 1,  // .data/.rdata sections
    INTEGRITY_REGION_MSR_BITMAP         = 2,  // MSR permission bitmaps
    INTEGRITY_REGION_EPT_ROOT           = 3,  // EPT PML4 + page tables
    INTEGRITY_REGION_IDT                = 4,  // Interrupt Descriptor Table
    INTEGRITY_REGION_GDT                = 5,  // Global Descriptor Table
    INTEGRITY_REGION_VMCS               = 6,  // VMCS regions (per vCPU)
    INTEGRITY_REGION_VMCB               = 7,  // VMCB regions (per vCPU)
    INTEGRITY_REGION_POLICY_CONFIG      = 8,  // Loaded policy document
    INTEGRITY_REGION_PROFILE_DATA       = 9,  // Active hardware profile
    INTEGRITY_REGION_HYPERCALL_TABLE    = 10, // Hypercall dispatch table
    INTEGRITY_REGION_SHADOW_HOOKS       = 11, // EPT shadow hooks
    INTEGRITY_REGION_MAX                = 12
} INTEGRITY_REGION_TYPE;

typedef enum _INTEGRITY_ACTION {
    INTEGRITY_ACTION_LOG_ONLY           = 0,  // Just log, continue
    INTEGRITY_ACTION_ALERT              = 1,  // Log + telemetry alert
    INTEGRITY_ACTION_DISABLE_COMPONENT  = 2,
    INTEGRITY_ACTION_EMERGENCY_ROLLBACK = 3,  // Trigger mission rollback
    INTEGRITY_ACTION_FAIL_CLOSED        = 4,  // Full fail-closed shutdown
} INTEGRITY_ACTION;

typedef struct _INTEGRITY_WATCHED_REGION {
    INTEGRITY_REGION_TYPE Type;
    PVOID                 BaseAddress;
    SIZE_T                Size;
    UINT8                 BaselineHash[INTEGRITY_SHA256_DIGEST_SIZE];
    UINT8                 CurrentHash[INTEGRITY_SHA256_DIGEST_SIZE];
    BOOLEAN               Active;
    BOOLEAN               Critical;            // If true, corruption = fail-closed
    INTEGRITY_ACTION      ActionOnMismatch;
    UINT64                LastCheckTimestamp;
    UINT32                MismatchCount;
} INTEGRITY_WATCHED_REGION, *PINTEGRITY_WATCHED_REGION;

typedef struct _INTEGRITY_MONITOR_STATE {
    KSPIN_LOCK            Lock;
    BOOLEAN               Initialized;
    BOOLEAN               MonitoringActive;
    HANDLE                MonitorThread;
    KEVENT                StopEvent;
    ULONG                 CheckIntervalMs;
    
    // Watched regions
    INTEGRITY_WATCHED_REGION Regions[INTEGRITY_MAX_WATCHED_REGIONS];
    UINT32                RegionCount;
    
    // HMAC key for config validation
    UINT8                 HmacKey[INTEGRITY_HMAC_KEY_SIZE];
    BOOLEAN               HmacKeySet;
    
    // Statistics
    UINT64                TotalChecks;
    UINT64                TotalMismatches;
    UINT64                LastCheckTimestamp;
    UINT64                LastMismatchTimestamp;
    INTEGRITY_REGION_TYPE LastMismatchRegion;
} INTEGRITY_MONITOR_STATE, *PINTEGRITY_MONITOR_STATE;

typedef struct _INTEGRITY_REPORT {
    UINT64                Timestamp;
    UINT32                RegionsChecked;
    UINT32                RegionsPassed;
    UINT32                RegionsFailed;
    BOOLEAN               OverallIntegrity;
    INTEGRITY_ACTION      HighestActionTriggered;
    CHAR                  Details[512];
} INTEGRITY_REPORT, *PINTEGRITY_REPORT;

// -----------------------------------------------------------------------------
// Public API
// -----------------------------------------------------------------------------
NTSTATUS HicIntegrityMonitorInit(VOID);
VOID HicIntegrityMonitorCleanup(VOID);
NTSTATUS HicIntegrityMonitorStart(ULONG checkIntervalMs);
VOID HicIntegrityMonitorStop(VOID);
NTSTATUS HicIntegrityRegisterRegion(
    INTEGRITY_REGION_TYPE type,
    PVOID baseAddress,
    SIZE_T size,
    BOOLEAN critical,
    INTEGRITY_ACTION actionOnMismatch
);
NTSTATUS HicIntegrityUnregisterRegion(INTEGRITY_REGION_TYPE type);
NTSTATUS HicIntegritySetHmacKey(const UINT8* key, SIZE_T keyLen);
NTSTATUS HicIntegrityValidateConfig(PCSTR policyJson, SIZE_T jsonLen, const UINT8* hmac, SIZE_T hmacLen);
NTSTATUS HicIntegrityRunFullCheck(PINTEGRITY_REPORT outReport);
NTSTATUS HicIntegrityGetState(PINTEGRITY_MONITOR_STATE outState);
VOID HicIntegrityTriggerAction(INTEGRITY_REGION_TYPE region, INTEGRITY_ACTION action);

// Internal: called by monitor thread
VOID HicIntegrityMonitorWorkerThread(PVOID context);
BOOLEAN HicIntegrityComputeHash(PVOID base, SIZE_T size, UINT8* outHash);
BOOLEAN HicIntegrityVerifyHmac(PCSTR data, SIZE_T dataLen, const UINT8* hmac, SIZE_T hmacLen, const UINT8* key, SIZE_T keyLen);

#if defined(__cplusplus)
}
#endif