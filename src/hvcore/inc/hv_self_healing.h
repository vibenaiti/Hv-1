// ============================================================================
// hv_self_healing.h — Sprint 21: Self-Healing & Integrity Architecture
// State snapshots, dynamic integrity, self-checksumming, rollback
// ============================================================================
#pragma once
#include <ntddk.h>

// State Checkpoint Types
typedef enum _HIC_CHECKPOINT_TYPE {
    HIC_CHECKPOINT_CLEAN_BOOT    = 0,  // Clean boot state
    HIC_CHECKPOINT_PRE_MISSION   = 1,  // Before mission execution
    HIC_CHECKPOINT_POST_MISSION  = 2,  // After successful mission
    HIC_CHECKPOINT_PERIODIC      = 3,  // Periodic timer-based
    HIC_CHECKPOINT_PRE_MUTATION  = 4,  // Before polymorphism
    HIC_CHECKPOINT_MANUAL        = 5   // User-triggered
} HIC_CHECKPOINT_TYPE;

typedef enum _HIC_HEALING_ACTION {
    HIC_HEAL_ROLLBACK_STATE      = 0,  // Full state rollback
    HIC_HEAL_REPAIR_MEMORY       = 1,  // Repair corrupted memory
    HIC_HEAL_RELOAD_MODULE       = 2,  // Reload corrupted module
    HIC_HEAL_EMERGENCY_SHUTDOWN  = 3,  // Emergency shutdown
    HIC_HEAL_SAFE_FALLBACK       = 4,  // Safe fallback profile
    HIC_HEAL_RESTART_COMPONENT   = 5   // Restart specific component
} HIC_HEALING_ACTION;

// Self-Healing Configuration
typedef struct _HIC_SELF_HEALING_CONFIG {
    BOOLEAN EnableStateSnapshots;
    BOOLEAN EnableIntegrityWatchdog;
    BOOLEAN EnableAutoRollback;
    BOOLEAN EnableSelfChecksum;
    UINT32 SnapshotIntervalMs;           // Periodic snapshot interval
    UINT32 WatchdogIntervalMs;           // Integrity check interval
    UINT32 MaxSnapshots;                 // Max snapshots to retain
    UINT32 ChecksumIntervalMs;           // Self-checksum interval
    UINT32 RandomChecksumJitterMs;       // Jitter for anti-timing
    HIC_HEALING_ACTION DefaultHealingAction;
    BOOLEAN EnableMemoryRepair;
    BOOLEAN EnableModuleReload;
    UINT32 MaxHealingAttempts;
} HIC_SELF_HEALING_CONFIG, *PHIC_SELF_HEALING_CONFIG;

// State Snapshot
typedef struct _HIC_STATE_SNAPSHOT {
    UINT64 SnapshotId;
    HIC_CHECKPOINT_TYPE Type;
    UINT64 Timestamp;
    UINT64 TscAtSnapshot;
    
    // CPU State
    UINT64 Cr0, Cr3, Cr4;
    UINT64 Rip, Rsp, Rflags;
    UINT64 Gdtr, Idtr;
    UINT64 Ldtr, Tr;
    
    // MSR State (critical ones)
    UINT64 MsrIa32Efer;
    UINT64 MsrIa32Star;
    UINT64 MsrIa32Lstar;
    UINT64 MsrIa32Cstar;
    UINT64 MsrIa32Fmask;
    UINT64 MsrIa32KernelGsBase;
    
    // VMX State
    UINT64 VmxonRegionPa;
    UINT64 VmcsRegionPa;
    UINT64 Eptp;
    
    // Memory State
    UINT64 MemoryChecksum;
    UINT64 CodeChecksum;
    UINT64 DataChecksum;
    
    // Integrity
    UINT64 SnapshotChecksum;  // CRC64 of this snapshot
    BOOLEAN Valid;
    BOOLEAN Corrupted;
} HIC_STATE_SNAPSHOT, *PHIC_STATE_SNAPSHOT;

// Self-Checksumming
typedef enum _HIC_CHECKSUM_REGION {
    HIC_CHECKSUM_DRIVER_CODE    = 0,  // .text section
    HIC_CHECKSUM_CRITICAL_DATA  = 1,  // Critical data structures
    HIC_CHECKSUM_MSR_BITMAPS    = 2,  // MSR bitmaps
    HIC_CHECKSUM_EPT_TABLES     = 3,  // EPT page tables
    HIC_CHECKSUM_IDT_GDT        = 4,  // IDT/GDT
    HIC_CHECKSUM_HOOK_TABLES    = 5,  // Hook tables
    HIC_CHECKSUM_ALL            = 6   // All regions
} HIC_CHECKSUM_REGION;

typedef struct _HIC_CHECKSUM_RESULT {
    HIC_CHECKSUM_REGION Region;
    UINT64 ExpectedChecksum;
    UINT64 ActualChecksum;
    BOOLEAN Match;
    UINT64 Timestamp;
    UINT32 MismatchCount;
} HIC_CHECKSUM_RESULT, *PHIC_CHECKSUM_RESULT;

// Integrity Watchdog
typedef struct _HIC_INTEGRITY_WATCHDOG_CONFIG {
    UINT32 CheckIntervalMs;
    UINT32 RandomJitterMs;
    HIC_CHECKSUM_REGION Regions[8];
    UINT32 RegionCount;
    BOOLEAN EnableRandomization;
    BOOLEAN EnableSelfRepair;
    HIC_HEALING_ACTION OnMismatchAction;
} HIC_INTEGRITY_WATCHDOG_CONFIG, *PHIC_INTEGRITY_WATCHDOG_CONFIG;

// State Healing
typedef struct _HIC_HEALING_REPORT {
    HIC_HEALING_ACTION ActionTaken;
    UINT64 Timestamp;
    HIC_CHECKSUM_REGION CorruptedRegion;
    BOOLEAN Success;
    CHAR Details[256];
    UINT64 SnapshotIdUsed;
} HIC_HEALING_REPORT, *PHIC_HEALING_REPORT;

// API Functions
NTSTATUS HicSelfHealingInit(const HIC_SELF_HEALING_CONFIG* config);
VOID HicSelfHealingCleanup(VOID);
NTSTATUS HicSelfHealingConfigure(const HIC_SELF_HEALING_CONFIG* config);
NTSTATUS HicSelfHealingGetConfig(PHIC_SELF_HEALING_CONFIG outConfig);

// State Snapshots
NTSTATUS HicSelfHealingCreateSnapshot(HIC_CHECKPOINT_TYPE type, PUINT64 outSnapshotId);
NTSTATUS HicSelfHealingRestoreSnapshot(UINT64 snapshotId);
NTSTATUS HicSelfHealingDeleteSnapshot(UINT64 snapshotId);
NTSTATUS HicSelfHealingListSnapshots(PVOID outSnapshots, UINT32 maxSnapshots, PUINT32 outCount);
NTSTATUS HicSelfHealingValidateSnapshot(UINT64 snapshotId, PBOOLEAN outValid);

// Integrity Watchdog
NTSTATUS HicIntegrityWatchdogInit(const HIC_INTEGRITY_WATCHDOG_CONFIG* config);
VOID HicIntegrityWatchdogCleanup(VOID);
NTSTATUS HicIntegrityWatchdogStart(VOID);
NTSTATUS HicIntegrityWatchdogStop(VOID);
NTSTATUS HicIntegrityWatchdogRunCheck(VOID);
NTSTATUS HicIntegrityWatchdogGetLastResult(PHIC_CHECKSUM_RESULT outResult);
NTSTATUS HicIntegrityWatchdogGetStats(PVOID outStats, UINT32 bufferSize, PUINT32 outSize);

// Self-Checksumming
NTSTATUS HicSelfChecksumInit(VOID);
VOID HicSelfChecksumCleanup(VOID);
NTSTATUS HicSelfChecksumCalculateRegion(HIC_CHECKSUM_REGION region, PUINT64 outChecksum);
NTSTATUS HicSelfChecksumVerifyRegion(HIC_CHECKSUM_REGION region, PBOOLEAN outMatch);
NTSTATUS HicSelfChecksumRunFull(VOID);
NTSTATUS HicSelfChecksumGetLastResult(PHIC_CHECKSUM_RESULT outResult);

// State Healing
NTSTATUS HicSelfHealingExecute(HIC_HEALING_ACTION action, UINT64 snapshotId, PHIC_HEALING_REPORT outReport);
NTSTATUS HicSelfHealingAutoHeal(const HIC_CHECKSUM_RESULT* mismatch);
NTSTATUS HicSelfHealingGetHistory(PVOID outReports, UINT32 maxReports, PUINT32 outCount);
NTSTATUS HicSelfHealingForceCheckpoint(HIC_CHECKPOINT_TYPE type);

// Self-Checksumming (Inline for hot path)
__forceinline UINT64 HicSelfChecksumFast(PVOID address, UINT32 size);
__forceinline VOID HicSelfChecksumFastVerify(PVOID address, UINT32 size, UINT64 expected, PBOOLEAN outMatch);

#ifdef __cplusplus
}
#endif