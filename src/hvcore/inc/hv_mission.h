// ============================================================================
// hv_mission.h — Mission Control System: FSM, Transactions, Snapshots
// Sprint 6: Operation Orchestrator & Transactional Engine
// ============================================================================
#pragma once
#include "hv_types.h"
#include "hvdef.h"
#include "sprint4/sprint4.h"
#include "../vmx/sprint5/hv_anti_detection.h"

// ---------------------------------------------------------------------------
// Mission Types & Operation Codes
// ---------------------------------------------------------------------------
typedef enum _HIC_MISSION_TYPE {
    HIC_MISSION_NONE            = 0,


    HIC_MISSION_SPOOF_MSR       = 0x100,
    HIC_MISSION_SPOOF_CPUID     = 0x101,
    HIC_MISSION_SPOOF_CR        = 0x102,
    HIC_MISSION_SPOOF_EPT       = 0x103,
    HIC_MISSION_SPOOF_PCI       = 0x104,

    // Composite missions (multi-step)
    HIC_MISSION_SPOOF_DEVICE_IDENTITY = 0x200,  // MSR + CPUID + PCI + SMBIOS
    HIC_MISSION_SPOOF_NETWORK_STACK   = 0x201,  // MAC + PCI + MMIO
    HIC_MISSION_SPOOF_STORAGE_STACK   = 0x202,
    HIC_MISSION_STEALTH_PROFILE_SWITCH = 0x203, // Anti-detection profile change
    HIC_MISSION_HARDWARE_REPROFILE    = 0x204,  // Full HW identity reprofile

    // Control missions
    HIC_MISSION_HV_START        = 0x300,
    HIC_MISSION_HV_STOP         = 0x301,
    HIC_MISSION_EMERGENCY_ROLLBACK = 0x302,
    HIC_MISSION_SELF_DIAGNOSTIC = 0x303,
} HIC_MISSION_TYPE;

// ---------------------------------------------------------------------------
// Mission FSM States
// ---------------------------------------------------------------------------
typedef enum _HIC_MISSION_STATE {
    HIC_MISSION_PENDING      = 0,  // Queued, not yet picked up
    HIC_MISSION_VALIDATING   = 1,  // Checking budgets, preconditions
    HIC_MISSION_PREPARING    = 2,  // Snapshot current state
    HIC_MISSION_EXECUTING    = 3,
    HIC_MISSION_VERIFYING    = 4,  // Latency/integrity checks
    HIC_MISSION_COMMITTING   = 5,  // Finalizing, releasing snapshot
    HIC_MISSION_COMMITTED    = 6,  // Success
    HIC_MISSION_ROLLING_BACK = 7,  // Reverting to snapshot
    HIC_MISSION_ROLLED_BACK  = 8,  // Rollback complete
    HIC_MISSION_FAILED       = 9,  // Terminal failure
    HIC_MISSION_CANCELLED    = 10, // Cancelled by user/timeout
} HIC_MISSION_STATE;

// ---------------------------------------------------------------------------
// Mission Priority (for queue ordering)
// ---------------------------------------------------------------------------
typedef enum _HIC_MISSION_PRIORITY {
    HIC_PRIORITY_LOW       = 0,  // Background/profile switches
    HIC_PRIORITY_NORMAL    = 1,
    HIC_PRIORITY_HIGH      = 2,  // Time-sensitive (anti-cheat response)
    HIC_PRIORITY_CRITICAL  = 3,  // Emergency rollback, HV stop
} HIC_MISSION_PRIORITY;

// ---------------------------------------------------------------------------
// Operation Step (atomic unit within a mission)
// ---------------------------------------------------------------------------
typedef enum _HIC_OP_STEP_TYPE {
    HIC_OP_STEP_NONE          = 0,
    HIC_OP_STEP_SNAPSHOT      = 1,  // Capture state before change
    HIC_OP_STEP_MSR_WRITE     = 2,
    HIC_OP_STEP_CPUID_MASK    = 3,  // Apply CPUID leaf mask
    HIC_OP_STEP_CR_SHADOW     = 4,  // Set CR0/CR4 shadow bits
    HIC_OP_STEP_EPT_REMAP     = 5,  // EPT shadow page remap
    HIC_OP_STEP_PCI_CONFIG    = 6,  // PCI config space write
    HIC_OP_STEP_MMIO_TRAP     = 7,  // Arm MMIO trap
    HIC_OP_STEP_CACHE_FLUSH   = 8,  // CLFLUSH/INVEPT/INVVPID
    HIC_OP_STEP_MEMORY_BARRIER = 9, // MFENCE/SFENCE/LFENCE
    HIC_OP_STEP_VERIFY_LATENCY = 10, // Check latency budget
    HIC_OP_STEP_VERIFY_INTEGRITY = 11,
    HIC_OP_STEP_RELEASE_SNAPSHOT = 12, // Free snapshot memory
    HIC_OP_STEP_ROLLBACK_STEP  = 13, // Revert single step
} HIC_OP_STEP_TYPE;

// ---------------------------------------------------------------------------
// Snapshot Entry (captured state for rollback)
// ---------------------------------------------------------------------------
typedef struct _HIC_SNAPSHOT_ENTRY {
    HIC_OP_STEP_TYPE   StepType;
    UINT32             TargetId;        // MSR index, CPUID leaf, CR num, EPT GPA, PCI address
    UINT64             OriginalValue;   // Original register/memory value
    UINT64             OriginalConfig;  // Original config (bitmap, mask, etc.)
    PVOID              OriginalPointer; // For pointer-based state (EPT PTE, etc.)
    BOOLEAN            IsValid;
    UINT32             _pad;
} HIC_SNAPSHOT_ENTRY, *PHIC_SNAPSHOT_ENTRY;

#define HIC_MAX_SNAPSHOT_ENTRIES  64

typedef struct _HIC_MISSION_SNAPSHOT {
    UINT32                 EntryCount;
    HIC_SNAPSHOT_ENTRY     Entries[HIC_MAX_SNAPSHOT_ENTRIES];
    UINT64                 TimestampTsc;
    UINT32                 VcpuMask;      // Which vCPUs affected
    BOOLEAN                IsConsistent;  // All entries captured atomically
} HIC_MISSION_SNAPSHOT, *PHIC_MISSION_SNAPSHOT;

// ---------------------------------------------------------------------------
// Mission Step Definition (for composite missions)
// ---------------------------------------------------------------------------
typedef struct _HIC_MISSION_STEP {
    HIC_OP_STEP_TYPE   Type;
    UINT32             TargetId;        // MSR, CPUID leaf, CR, GPA, PCI addr
    UINT64             PayloadValue;
    UINT64             PayloadConfig;   // Secondary config (e.g., mask width)
    UINT32             VcpuMask;        // Target vCPUs (0xFFFFFFFF = all)
    UINT32             TimeoutUs;       // Max time for this step
    BOOLEAN            RequiresBarrier; // Memory barrier after
    BOOLEAN            RequiresFlush;   // Cache flush after
    BOOLEAN            IsCritical;      // Failure triggers rollback
    BOOLEAN            IsIdempotent;    // Safe to retry
} HIC_MISSION_STEP, *PHIC_MISSION_STEP;

#define HIC_MAX_MISSION_STEPS  32

// ---------------------------------------------------------------------------
// Mission Request (User-mode -> Kernel)
// ---------------------------------------------------------------------------
typedef struct _HIC_MISSION_REQUEST {
    HIC_MISSION_TYPE     Type;
    HIC_MISSION_PRIORITY Priority;
    UINT64               CorrelationId;  // User-provided or auto-generated
    UINT32               StepCount;
    HIC_MISSION_STEP     Steps[HIC_MAX_MISSION_STEPS];
    UINT32               TotalTimeoutMs; // Mission-level timeout
    UINT32               VcpuMask;       // Target vCPUs
    UINT64               Reserved[4];    // Future expansion
} HIC_MISSION_REQUEST, *PHIC_MISSION_REQUEST;

// ---------------------------------------------------------------------------
// Mission Status (Kernel -> User-mode)
// ---------------------------------------------------------------------------
typedef struct _HIC_MISSION_STATUS {
    UINT64               MissionId;       // Kernel-assigned unique ID
    UINT64               CorrelationId;   // Echo from request
    HIC_MISSION_TYPE     Type;
    HIC_MISSION_STATE    State;
    HIC_MISSION_PRIORITY Priority;
    UINT32               CurrentStep;     // 0-based index
    UINT32               TotalSteps;
    NTSTATUS             LastStatus;      // Status of last step
    UINT64               StartTimestamp;
    UINT64               EndTimestamp;
    UINT64               ElapsedUs;
    UINT32               RetryCount;
    CHAR                 ErrorDetail[128]; // Human-readable error
} HIC_MISSION_STATUS, *PHIC_MISSION_STATUS;

// ---------------------------------------------------------------------------
// Mission Control Block (internal kernel state)
// ---------------------------------------------------------------------------
typedef struct _HIC_MISSION {
    // Identity
    UINT64               MissionId;
    UINT64               CorrelationId;
    HIC_MISSION_TYPE     Type;
    HIC_MISSION_PRIORITY Priority;

    // FSM
    HIC_MISSION_STATE    State;
    volatile LONG        StateLock;       // Interlocked state transitions

    // Steps
    UINT32               StepCount;
    HIC_MISSION_STEP     Steps[HIC_MAX_MISSION_STEPS];
    UINT32               CurrentStep;

    // Snapshot for rollback
    HIC_MISSION_SNAPSHOT Snapshot;
    BOOLEAN              SnapshotTaken;

    // Timing
    UINT64               StartTsc;
    UINT64               StepStartTsc;
    UINT32               TotalTimeoutMs;
    UINT32               StepTimeoutMs;

    // Target
    UINT32               VcpuMask;

    // Result
    NTSTATUS             FinalStatus;
    CHAR                 ErrorDetail[128];
    UINT32               RetryCount;

    // Linkage for queue
    LIST_ENTRY           QueueEntry;

    // Telemetry correlation
    UINT64               TelemetryTraceId;
} HIC_MISSION, *PHIC_MISSION;

// ---------------------------------------------------------------------------
// Async Command Queue
// ---------------------------------------------------------------------------
#define HIC_MAX_QUEUED_MISSIONS  256

typedef struct _HIC_COMMAND_QUEUE {
    KSPIN_LOCK         Lock;
    LIST_ENTRY         PendingList;      // Missions waiting for worker
    LIST_ENTRY         ActiveList;       // Missions being processed
    LIST_ENTRY         CompletedList;    // Missions done (for status query)
    UINT32             PendingCount;
    UINT32             ActiveCount;
    UINT32             CompletedCount;
    KEVENT             WorkEvent;        // Signaled when work arrives
    BOOLEAN            Shutdown;         // Worker exit signal
    PKTHREAD           WorkerThread;     // System worker thread handle
} HIC_COMMAND_QUEUE, *PHIC_COMMAND_QUEUE;

// ---------------------------------------------------------------------------
// Public API
// ---------------------------------------------------------------------------
NTSTATUS HicMissionSystemInit(VOID);
VOID     HicMissionSystemCleanup(VOID);

// Mission submission (from IOCTL)
NTSTATUS HicMissionSubmit(PHIC_MISSION_REQUEST request, PUINT64 outMissionId);

// Mission status query
NTSTATUS HicMissionGetStatus(UINT64 missionId, PHIC_MISSION_STATUS outStatus);
NTSTATUS HicMissionWait(UINT64 missionId, UINT32 timeoutMs, PHIC_MISSION_STATUS outStatus);
NTSTATUS HicMissionCancel(UINT64 missionId);

// Worker thread control
NTSTATUS HicOrchestratorStartWorker(VOID);
VOID     HicOrchestratorStopWorker(VOID);

// Snapshot / Rollback primitives
NTSTATUS HicSnapshotCapture(PHIC_MISSION mission, PHIC_MISSION_SNAPSHOT snapshot);
NTSTATUS HicSnapshotRollback(PHIC_MISSION mission, PHIC_MISSION_SNAPSHOT snapshot);
NTSTATUS HicSnapshotRelease(PHIC_MISSION_SNAPSHOT snapshot);

// Memory barrier & cache sync primitives
VOID     HicMemoryBarrierFull(VOID);        // MFENCE
VOID     HicMemoryBarrierStore(VOID);       // SFENCE
VOID     HicMemoryBarrierLoad(VOID);        // LFENCE
VOID     HicCacheFlushAddress(PVOID va);    // CLFLUSH
VOID     HicCacheFlushRange(PVOID va, SIZE_T size);
VOID     HicInvEptAllContexts(VOID);        // INVEPT type 1
VOID     HicInvVpidAllContexts(VOID);       // INVVPID type 1

// Predefined composite mission builders
NTSTATUS HicBuildMission_SpoofDeviceIdentity(PHIC_MISSION_REQUEST out, UINT64 correlationId);
NTSTATUS HicBuildMission_SpoofNetworkStack(PHIC_MISSION_REQUEST out, UINT64 correlationId);
NTSTATUS HicBuildMission_SpoofStorageStack(PHIC_MISSION_REQUEST out, UINT64 correlationId);
NTSTATUS HicBuildMission_StealthProfileSwitch(PHIC_MISSION_REQUEST out, AD_STEALTH_PROFILE profile, UINT64 correlationId);
NTSTATUS HicBuildMission_HardwareReprofile(PHIC_MISSION_REQUEST out, UINT64 correlationId);

// Internal worker entry
VOID HicOrchestratorWorkerThread(PVOID context);