// ============================================================================
// shadow_branch.h — Shadow Branch Control
// LBR/BTS clear on VM-Entry/Exit, branch predictor sanitization
// ============================================================================
#pragma once

#include "hvcore_types.h"

// ============================================================================
// Shadow Branch Constants
// ============================================================================
#define SHADOW_BRANCH_MAGIC     0x53484442  // 'SHDB'
#define SHADOW_BRANCH_VERSION   1

// Shadow Branch State
typedef struct _SHADOW_BRANCH_STATE {
    UINT32 Magic;
    UINT32 Version;
    BOOLEAN Enabled;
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
} SHADOW_BRANCH_STATE, *PSHADOW_BRANCH_STATE;

// Per-vCPU Shadow Branch State
typedef struct _SHADOW_BRANCH_VCPU_STATE {
    UINT32 Magic;
    UINT32 Version;
    BOOLEAN Enabled;
    BOOLEAN LbrClearOnEntry;
    BOOLEAN LbrClearOnExit;
    BOOLEAN BtsClearOnEntry;
    BOOLEAN BtsClearOnExit;
    UINT32 SanitizationInterval;
    UINT64 LastSanitization;
    UINT64 SanitizationCount;
    UINT64 PredictorFlushes;
    UINT64 LbrClears;
    UINT64 BtsClears;
} SHADOW_BRANCH_VCPU_STATE, *PSHADOW_BRANCH_VCPU_STATE;

// ============================================================================
// Shadow Branch API
// ============================================================================
NTSTATUS ShadowBranchGlobalInit(VOID);
VOID ShadowBranchGlobalCleanup(VOID);
NTSTATUS ShadowBranchVcpuInit(PVCPU vcpu);
VOID ShadowBranchVcpuCleanup(PVCPU vcpu);

VOID ShadowBranchOnEntry(PVCPU vcpu);
VOID ShadowBranchOnExit(PVCPU vcpu);
VOID ShadowBranchSanitizePredictor(PVCPU vcpu);
VOID ShadowBranchClearLbr(PVCPU vcpu);
VOID ShadowBranchClearBts(PVCPU vcpu);
VOID ShadowBranchGetState(PSHADOW_BRANCH_STATE out);
VOID ShadowBranchVcpuGetState(PVCPU vcpu, PSHADOW_BRANCH_VCPU_STATE out);

