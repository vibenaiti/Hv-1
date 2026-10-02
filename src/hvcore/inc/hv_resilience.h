// ============================================================================
// hv_resilience.h — Sprint 3: Hypervisor Resilience & VM-Exit Stress Test
// FULL/FASTPATH/MINIMAL modes, auto-disable on threshold breach
// ============================================================================
#pragma once

#include "hvcore_types.h"

// ============================================================================
// Resilience Constants
// ============================================================================
#define HV_RESILIENCE_MAGIC       0x5245534C  // 'RESL'
#define HV_RESILIENCE_VERSION     1

#define HV_RESILIENCE_MODE_FULL       0
#define HV_RESILIENCE_MODE_FASTPATH   1
#define HV_RESILIENCE_MODE_MINIMAL    2

// Stress Test Thresholds
typedef struct _HV_RESILIENCE_STRESS_THRESHOLDS {
    UINT32 MaxVmExitRatePerSec;
    UINT32 MaxVmxLatencyUs;
    UINT32 MaxEptLatencyUs;
    UINT32 MaxTscDriftCycles;
    UINT32 MaxNestedEntryLatencyUs;
    UINT32 MaxNestedExitLatencyUs;
} HV_RESILIENCE_STRESS_THRESHOLDS, *PHV_RESILIENCE_STRESS_THRESHOLDS;

// Per-vCPU Resilience State
typedef struct _HV_RESILIENCE_VCPU_STATE {
    UINT32 Magic;
    UINT32 Version;
    UINT32 CurrentMode;  // HV_RESILIENCE_MODE_*
    UINT32 ThresholdBreachCount;
    UINT64 LastModeChange;
    UINT64 ModeEnterTime;
    UINT64 FastPathHits;
    UINT64 FastPathMisses;
    UINT64 MinimalModeEntries;
    UINT64 AutoDisableCount;
} HV_RESILIENCE_VCPU_STATE, *PHV_RESILIENCE_VCPU_STATE;

// Global Resilience State
typedef struct _HV_RESILIENCE_STATE {
    UINT32 Magic;
    UINT32 Version;
    UINT32 GlobalMode;
    UINT32 AutoTransitionEnabled;
    HV_RESILIENCE_STRESS_THRESHOLDS Thresholds;
    UINT32 GlobalThresholdBreachCount;
    UINT64 LastGlobalModeChange;
    UINT32 VcpuModes[64];  // Per-vCPU mode
    UINT64 LastModeChangePerCpu[64];
    KSPIN_LOCK Lock;
} HV_RESILIENCE_STATE, *PHV_RESILIENCE_STATE;

// ============================================================================
// Resilience API
// ============================================================================
NTSTATUS HvResilienceGlobalInit(VOID);
VOID HvResilienceGlobalCleanup(VOID);
NTSTATUS HvResilienceVcpuInit(PVCPU vcpu);
VOID HvResilienceVcpuCleanup(PVCPU vcpu);

NTSTATUS HvResilienceSetStressThresholds(PHV_RESILIENCE_STRESS_THRESHOLDS thresholds);
VOID HvResilienceGetStressThresholds(PHV_RESILIENCE_STRESS_THRESHOLDS thresholds);
VOID HvResilienceGetState(PHV_RESILIENCE_STATE out);
NTSTATUS HvResilienceSetMode(UINT32 mode);
NTSTATUS HvResilienceLockProfile(VOID);
BOOLEAN HvResilienceCheckThresholds(PVCPU vcpu);
VOID HvResilienceReportTelemetry(VOID);

// Per-vCPU helpers
VOID HvResilienceRecordVmExit(PVCPU vcpu, UINT64 cycles);
VOID HvResilienceRecordEptViolation(PVCPU vcpu, UINT64 cycles);
VOID HvResilienceRecordNestedEntry(PVCPU vcpu, UINT64 cycles);
VOID HvResilienceRecordNestedExit(PVCPU vcpu, UINT64 cycles);
VOID HvResilienceRecordTscDrift(PVCPU vcpu, INT64 drift);

