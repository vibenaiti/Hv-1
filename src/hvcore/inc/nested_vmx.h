// ============================================================================
// nested_vmx.h — P5d: Nested Virtualization Support
// Shadow VMCS, Nested EPT, VMX instruction emulation, enlightened VMCS
// ============================================================================
#pragma once

#include "hvcore_types.h"

// ============================================================================
// Nested VMX Constants
// ============================================================================
#define NESTED_MAX_DEPTH    4
#define NESTED_EPT_DIRTY_BITMAP_PAGES  64  // 256KB bitmap

// ============================================================================
// Nested VMX Structures
// ============================================================================
typedef struct _NESTED_EPT_STATE {
    PVOID NestedEptRoot;          // L1 GPA → L0 Shadow EPT root
    PVOID DirtyBitmap;            // 256KB dirty bitmap (2MB granularity)
    UINT32 DirtyBitmapPages;      // 64 pages
    KSPIN_LOCK Lock;
} NESTED_EPT_STATE, *PNESTED_EPT_STATE;

typedef struct _NESTED_VCPU_STATE {
    PVOID Vmcs12Pa;               // Guest VMCS (vmcs12) PA
    PVOID Vmcs12Va;               // Guest VMCS (vmcs12) VA
    PVOID Vmcs02Pa;               // Shadow VMCS (vmcs02) PA
    PVOID Vmcs02Va;               // Shadow VMCS (vmcs02) VA
    BOOLEAN Vmcs12Active;
    UINT32 Depth;
    PNESTED_EPT_STATE NestedEpt;
    BOOLEAN EnlightenedVmcs;
    BOOLEAN VmxonRegionAllocated;
    PVOID VmxonRegionPa;
    PVOID VmxonRegionVa;
    UINT64 Vmcs12Revision;
    UINT64 Vmcs12Size;
    UINT64 Vmcs12Phys;
    UINT64 Vmcs12PhysHigh;
} NESTED_VCPU_STATE, *PNESTED_VCPU_STATE;

// Nested VMX Stress Thresholds
typedef struct _NESTED_STRESS_THRESHOLDS {
    UINT32 MaxVmExitRatePerSec;
    UINT32 MaxVmxLatencyUs;
    UINT32 MaxEptLatencyUs;
    UINT32 MaxTscDriftCycles;
    UINT32 MaxNestedEntryLatencyUs;
    UINT32 MaxNestedExitLatencyUs;
} NESTED_STRESS_THRESHOLDS, *PNESTED_STRESS_THRESHOLDS;

// Nested Telemetry. Shared with hv_telemetry.h.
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

// VMCS12 Fields (critical subset for sync)
#define VMCS12_GUEST_CR0            0x00006800
#define VMCS12_GUEST_CR3            0x00006802
#define VMCS12_GUEST_CR4            0x00006804
#define VMCS12_GUEST_RSP            0x0000681C
#define VMCS12_GUEST_RIP            0x0000681E
#define VMCS12_GUEST_RFLAGS         0x00006820
#define VMCS12_GUEST_CS_SEL         0x00000802
#define VMCS12_GUEST_CS_BASE        0x00006800
#define VMCS12_GUEST_CS_LIMIT       0x00004800
#define VMCS12_GUEST_CS_AR          0x00004802
#define VMCS12_GUEST_SS_SEL         0x00000804
#define VMCS12_GUEST_SS_BASE        0x00006804
#define VMCS12_GUEST_SS_LIMIT       0x00004804
#define VMCS12_GUEST_SS_AR          0x00004806
#define VMCS12_HOST_CR0             0x00006C00
#define VMCS12_HOST_CR3             0x00006C02
#define VMCS12_HOST_CR4             0x00006C04
#define VMCS12_HOST_RSP             0x00006C1C
#define VMCS12_HOST_RIP             0x00006C1E

// ============================================================================
// Nested VMX API
// ============================================================================
NTSTATUS NestedVmxGlobalInit(VOID);
VOID NestedVmxGlobalCleanup(VOID);
NTSTATUS NestedVmxVcpuInit(PVCPU vcpu);
VOID NestedVmxVcpuCleanup(PVCPU vcpu);

NTSTATUS NestedVmxSetStressThresholds(PNESTED_STRESS_THRESHOLDS thresholds);
VOID NestedVmxGetStressThresholds(PNESTED_STRESS_THRESHOLDS thresholds);
VOID NestedVmxGetTelemetry(PNESTED_TELEMETRY telemetry);
VOID NestedVmxResetTelemetry(VOID);
BOOLEAN NestedVmxCheckThresholds(PVCPU vcpu);
VOID NestedVmxReportTelemetry(VOID);

// VMX Instruction Emulation
BOOLEAN NestedVmxHandleVmcall(PVCPU vcpu, PGUEST_REGS regs);
BOOLEAN NestedVmxHandleVmxon(PVCPU vcpu, PGUEST_REGS regs);
BOOLEAN NestedVmxHandleVmptrld(PVCPU vcpu, PGUEST_REGS regs);
BOOLEAN NestedVmxHandleVmptrst(PVCPU vcpu, PGUEST_REGS regs);
BOOLEAN NestedVmxHandleVmclear(PVCPU vcpu, PGUEST_REGS regs);
BOOLEAN NestedVmxHandleVmread(PVCPU vcpu, PGUEST_REGS regs);
BOOLEAN NestedVmxHandleVmwrite(PVCPU vcpu, PGUEST_REGS regs);
BOOLEAN NestedVmxHandleVmlaunch(PVCPU vcpu, PGUEST_REGS regs);
BOOLEAN NestedVmxHandleVmresume(PVCPU vcpu, PGUEST_REGS regs);
BOOLEAN NestedVmxHandleVmptrld(PVCPU vcpu, PGUEST_REGS regs);
BOOLEAN NestedVmxHandleVmxoff(PVCPU vcpu, PGUEST_REGS regs);
BOOLEAN NestedVmxHandleVmptrst(PVCPU vcpu, PGUEST_REGS regs);
BOOLEAN NestedVmxHandleVmclear(PVCPU vcpu, PGUEST_REGS regs);
BOOLEAN NestedVmxHandleInvept(PVCPU vcpu, PGUEST_REGS regs);
BOOLEAN NestedVmxHandleInvvpid(PVCPU vcpu, PGUEST_REGS regs);

// Shadow VMCS Management
NTSTATUS NestedVmxInitShadowVmcs(PVCPU vcpu);
VOID NestedVmxCleanupShadowVmcs(PVCPU vcpu);
VOID NestedVmxSyncVmcs12ToVmcs02(PVCPU vcpu);
VOID NestedVmxSyncVmcs02ToVmcs12(PVCPU vcpu);
VOID NestedVmxSyncVmcs02ToVmcs12(PVCPU vcpu);
NTSTATUS NestedVmxInitVmcsShadowing(PVCPU vcpu);
VOID NestedVmxCleanupVmcsShadowing(PVCPU vcpu);

// Nested EPT Management
NTSTATUS NestedVmxInitNestedEpt(PVCPU vcpu);
VOID NestedVmxCleanupNestedEpt(PVCPU vcpu);
VOID NestedVmxSyncNestedEpt(PVCPU vcpu);
BOOLEAN NestedVmxCheckEptCoherence(PVCPU vcpu, UINT64 gpa);
NTSTATUS NestedVmxSetDirtyBitmapThresholds(UINT32 maxDirtyPages);
VOID NestedVmxSyncDirtyBitmap(PVCPU vcpu);

// Stress Test
NTSTATUS NestedVmxSetStressThresholds(PNESTED_STRESS_THRESHOLDS thresholds);
VOID NestedVmxGetStressThresholds(PNESTED_STRESS_THRESHOLDS thresholds);
VOID NestedVmxGetTelemetry(PNESTED_TELEMETRY telemetry);
VOID NestedVmxResetTelemetry(VOID);
BOOLEAN NestedVmxCheckThresholds(PVCPU vcpu);
VOID NestedVmxReportTelemetry(VOID);

