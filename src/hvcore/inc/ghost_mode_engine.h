// ============================================================================
// ghost_mode_engine.h — Ghost Mode Engine
// Stealth telemetry, mimicry, jitter, shadow queue, scrubbing
// ============================================================================
#pragma once

#include "core/hvcore_types.h"
#include "stealth_comm.h"

// ============================================================================
// Ghost Mode Constants
// ============================================================================
#define GHOST_MODE_MAGIC      0x47484F53  // 'GHOS'
#define GHOST_MODE_VERSION    1

// Telemetry Event Types
typedef enum _GHOST_TELEMETRY_EVENT_TYPE {
    GHOST_TELEMETRY_VMEXIT       = 0x01,
    GHOST_TELEMETRY_CPUID        = 0x02,
    GHOST_TELEMETRY_MSR_READ     = 0x03,
    GHOST_TELEMETRY_MSR_WRITE    = 0x04,
    GHOST_TELEMETRY_CR_ACCESS    = 0x05,
    GHOST_TELEMETRY_EPT_VIOLATION = 0x06,
    GHOST_TELEMETRY_IO_INSTR     = 0x07,
    GHOST_TELEMETRY_MEMORY_SCAN  = 0x08,
    GHOST_TELEMETRY_TIMING_ANOMALY = 0x09,
    GHOST_TELEMETRY_CRITICAL_FAILURE = 0x0A,
} GHOST_TELEMETRY_EVENT_TYPE;

typedef enum _GHOST_TELEMETRY_PRIORITY {
    GHOST_TELEMETRY_CRITICAL     = 0,
    GHOST_TELEMETRY_HIGH         = 1,
    GHOST_TELEMETRY_MEDIUM       = 2,
    GHOST_TELEMETRY_LOW          = 3,
} GHOST_TELEMETRY_PRIORITY;

typedef enum _GHOST_MODE_STATE {
    GHOST_MODE_INACTIVE          = 0,
    GHOST_MODE_ACTIVE            = 1,
    GHOST_MODE_STABILITY         = 2,
    GHOST_MODE_TOTAL_SILENCE     = 3,
} GHOST_MODE_STATE;

typedef enum _GHOST_MIMICRY_TYPE {
    GHOST_MIMICRY_NETWORK      = 0,
    GHOST_MIMICRY_STORAGE      = 1,
    GHOST_MIMICRY_HID          = 2,
    GHOST_MIMICRY_AUDIO        = 3,
    GHOST_MIMICRY_CUSTOM       = 0xFF,
} GHOST_MIMICRY_TYPE;

typedef struct _GHOST_MIMICRY_TEMPLATE {
    GHOST_MIMICRY_TYPE Type;
    UINT32 PatternSize;
    UINT8  Pattern[256];
    UINT32 IntervalMs;
    UINT32 JitterPercent;
    UINT32 DurationMs;
} GHOST_MIMICRY_TEMPLATE, *PGHOST_MIMICRY_TEMPLATE;

typedef struct _GHOST_SHADOW_COMMAND {
    UINT32 FunctionCode;
    UINT32 PayloadSize;
    UINT8  Payload[512];
} GHOST_SHADOW_COMMAND, *PGHOST_SHADOW_COMMAND;

typedef struct _GHOST_SHADOW_QUEUE {
    GHOST_SHADOW_COMMAND Commands[64];
    UINT32 Head;
    UINT32 Tail;
    UINT32 Count;
    KSPIN_LOCK Lock;
} GHOST_SHADOW_QUEUE, *PGHOST_SHADOW_QUEUE;

typedef struct _GHOST_TELEMETRY_ENTRY {
    GHOST_TELEMETRY_EVENT_TYPE Type;
    GHOST_TELEMETRY_PRIORITY Priority;
    UINT64 Timestamp;
    UINT64 Data1;
    UINT64 Data2;
    UINT64 Data3;
    UINT32 CpuId;
    UINT32 Reserved;
} GHOST_TELEMETRY_ENTRY, *PGHOST_TELEMETRY_ENTRY;

typedef struct _GHOST_TELEMETRY_BUFFER {
    GHOST_TELEMETRY_ENTRY Entries[1024];
    UINT32 Head;
    UINT32 Tail;
    UINT32 Count;
    KSPIN_LOCK Lock;
} GHOST_TELEMETRY_BUFFER, *PGHOST_TELEMETRY_BUFFER;

typedef struct _GHOST_MODE_STATE_CONTEXT {
    GHOST_MODE_STATE CurrentState;
    GHOST_MODE_STATE PreviousState;
    UINT64  StateEnterTimestamp;
    UINT32  StateTransitionCount;
    UINT32  ThreatLevel;
    BOOLEAN MimicryEnabled;
    UINT32  MimicryType;
    UINT32  ActiveMimicryCount;
    GHOST_MIMICRY_TEMPLATE MimicryTemplates[8];
    GHOST_SHADOW_QUEUE ShadowQueue;
    GHOST_TELEMETRY_BUFFER TelemetryBuffer;
    KSPIN_LOCK StateLock;
} GHOST_MODE_STATE_CONTEXT, *PGHOST_MODE_STATE_CONTEXT;

typedef struct _GHOST_MODE_CONFIG {
    UINT32 Magic;
    UINT32 Version;
    BOOLEAN Enabled;
    UINT32 MaxTelemetryEntries;
    UINT32 MimicryIntervalMs;
    UINT32 ScrubIntervalMs;
    UINT32 TelemetryPriorityMask;
    UINT32 Reserved;
} GHOST_MODE_CONFIG, *PGHOST_MODE_CONFIG;

// ============================================================================
// Ghost Mode API
// ============================================================================
NTSTATUS GhostModeGlobalInit(VOID);
VOID GhostModeGlobalCleanup(VOID);
NTSTATUS GhostModeVcpuInit(PVCPU vcpu);
VOID GhostModeVcpuCleanup(PVCPU vcpu);

VOID GhostModeLogEvent(GHOST_TELEMETRY_EVENT_TYPE type, GHOST_TELEMETRY_PRIORITY priority, PVCPU vcpu, PVOID data, UINT32 dataSize);
VOID GhostModeProcessIdleWindow(VOID);
NTSTATUS GhostTelemetryFlushBuffer(PVOID outBuffer, UINT32 bufferSize, PUINT32 outSize);
NTSTATUS GhostTelemetryGetStats(PVOID outBuffer, UINT32 bufferSize, PUINT32 outSize);

VOID GhostModeActivate(VOID);
VOID GhostModeDeactivate(VOID);
GHOST_MODE_STATE GhostModeGetState(VOID);
NTSTATUS GhostModeSetState(GHOST_MODE_STATE newState);
VOID GhostModeCheckStabilityThresholds(VOID);

NTSTATUS GhostMimicryCreateTemplate(const GHOST_MIMICRY_TEMPLATE* template);
NTSTATUS GhostMimicryDestroyTemplate(UINT32 type);
PSTEALTH_SESSION GhostMimicryFindSession(UINT64 sessionId);

VOID GhostShadowQueueCommand(UINT32 functionCode, PVOID payload, UINT32 payloadSize);
VOID GhostShadowProcessQueue(VOID);

