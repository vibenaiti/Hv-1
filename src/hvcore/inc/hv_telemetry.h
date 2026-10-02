// ============================================================================
// hv_telemetry.h — Telemetry Module
// Ring buffer, zero dropped events, 30+ nested counters
// ============================================================================
#pragma once

#include <ntddk.h>
#include "core/hvcore_types.h"

// ============================================================================
// Telemetry Constants
// ============================================================================
#define HV_TELEMETRY_MAGIC        0x54454C4D  // 'TELM'
#define HV_TELEMETRY_VERSION      1

#define HV_TELEMETRY_RING_SIZE    8192
#define HV_TELEMETRY_MAX_EVENTS   4096

// Event Types
typedef enum _HV_TELEMETRY_EVENT_TYPE {
    HV_TELEMETRY_VMEXIT           = 0x01,
    HV_TELEMETRY_CPUID            = 0x02,
    HV_TELEMETRY_MSR_READ         = 0x03,
    HV_TELEMETRY_MSR_WRITE        = 0x04,
    HV_TELEMETRY_CR_ACCESS        = 0x05,
    HV_TELEMETRY_EPT_VIOLATION    = 0x06,
    HV_TELEMETRY_IO_INSTR         = 0x07,
    HV_TELEMETRY_MEMORY_SCAN      = 0x08,
    HV_TELEMETRY_TIMING_ANOMALY   = 0x09,
    HV_TELEMETRY_CRITICAL_FAILURE = 0x0A,
} HV_TELEMETRY_EVENT_TYPE;

typedef enum _HV_TELEMETRY_PRIORITY {
    HV_TELEMETRY_CRITICAL     = 0,
    HV_TELEMETRY_HIGH         = 1,
    HV_TELEMETRY_MEDIUM       = 2,
    HV_TELEMETRY_LOW          = 3,
} HV_TELEMETRY_PRIORITY;

typedef struct _HV_TELEMETRY_EVENT {
    HV_TELEMETRY_EVENT_TYPE Type;
    HV_TELEMETRY_PRIORITY Priority;
    UINT64 Timestamp;
    UINT64 Data1;
    UINT64 Data2;
    UINT64 Data3;
    UINT32 CpuId;
    UINT32 Reserved;
} HV_TELEMETRY_EVENT, *PHV_TELEMETRY_EVENT;

typedef struct _HV_TELEMETRY_STATE {
    UINT32 Magic;
    UINT32 Version;
    BOOLEAN Enabled;
    UINT32 PriorityMask;
    UINT32 BufferSize;
    UINT32 EventCount;
    UINT32 Head;
    UINT32 Tail;
    UINT64 DroppedEvents;
    KSPIN_LOCK Lock;
    HV_TELEMETRY_EVENT Events[8192];
} HV_TELEMETRY_STATE, *PHV_TELEMETRY_STATE;

// Nested Telemetry (for nested virtualization). Shared with nested_vmx.h.
#ifndef HV_NESTED_TELEMETRY_DEFINED
#define HV_NESTED_TELEMETRY_DEFINED
typedef struct _NESTED_TELEMETRY {
    UINT32 Magic;
    UINT32 Version;
    UINT64 VmExitRate;
    UINT64 VmEntryRate;
    UINT64 VmxLatencyCycles;
    UINT64 EptLatencyCycles;
    UINT64 TscDriftCycles;
    UINT64 NestedEntryRate;
    UINT64 NestedExitRate;
    UINT64 NestedEntryCyclesTotal;
    UINT64 NestedExitCyclesTotal;
    UINT64 NestedEntryCyclesMin;
    UINT64 NestedEntryCyclesMax;
    UINT64 NestedExitCyclesMin;
    UINT64 NestedExitCyclesMax;
    UINT64 VmcsSyncCount;
    UINT64 VmcsSyncFailures;
    UINT64 EptSyncCount;
    UINT64 EptSyncFailures;
    UINT64 VmcallEmulationCount;
    UINT64 VmcallEmulationFailures;
    UINT64 VmxInstructionEmulationCount;
    UINT64 VmxInstructionEmulationFailures;
    UINT32 CurrentDepth;
    UINT32 MaxDepthReached;
    BOOLEAN OverThreshold;
    UINT64 LastThresholdCheck;
    UINT64 ThresholdViolations;
    UINT64 LastRateCalculationTsc;
} NESTED_TELEMETRY, *PNESTED_TELEMETRY;
#endif

// ============================================================================
// Telemetry API
// ============================================================================
NTSTATUS HvTelemetryGlobalInit(VOID);
VOID HvTelemetryGlobalCleanup(VOID);
NTSTATUS HvTelemetryVcpuInit(PVCPU vcpu);
VOID HvTelemetryVcpuCleanup(PVCPU vcpu);

VOID HvTelemetryLogEvent(HV_TELEMETRY_EVENT_TYPE type, HV_TELEMETRY_PRIORITY priority, PVCPU vcpu, PVOID data, UINT32 dataSize);
VOID HvTelemetryProcessIdleWindow(VOID);
NTSTATUS HvTelemetryFlushBuffer(PVOID outBuffer, UINT32 bufferSize, PUINT32 outSize);
NTSTATUS HvTelemetryGetStats(PVOID outBuffer, UINT32 bufferSize, PUINT32 outSize);

VOID HvNestedTelemetryInit(PNESTED_TELEMETRY telemetry);
VOID HvNestedTelemetryRecordVmExit(PVCPU vcpu);
VOID HvNestedTelemetryRecordVmEntry(PVCPU vcpu);
VOID HvNestedTelemetryRecordEptViolation(PVCPU vcpu);
VOID HvNestedTelemetryRecordVmcall(PVCPU vcpu);
VOID HvNestedTelemetryGetStats(PNESTED_TELEMETRY out);

