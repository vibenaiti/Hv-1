// ============================================================================
// hv_tactical.h — Sprint 28: Tactical Response Module
// Uses shared ABI definitions from hvcore_abi_kernel.h
// ============================================================================
#pragma once

#include "hvcore.h"
#include "tactical/hvcore_tactical_types.h"
#include "abi/hvcore_abi_kernel.h"

// ============================================================================
// Kernel-only function prototypes
// ============================================================================

NTSTATUS TacticalGlobalInit(VOID);
VOID TacticalGlobalCleanup(VOID);
NTSTATUS TacticalVcpuInit(PVCPU vcpu);
VOID TacticalVcpuCleanup(PVCPU vcpu);

NTSTATUS TacticalScannerConfigure(const HV_SCANNER_CONFIG* config);
VOID TacticalScannerGetState(PHV_SCANNER_STATE out);
VOID TacticalScannerDpc(PKDPC Dpc, PVOID DeferredContext, PVOID SystemArgument1, PVOID SystemArgument2);
VOID TacticalScannerStart(VOID);
VOID TacticalScannerStop(VOID);

NTSTATUS TacticalFingerprintAdd(const HV_THREAT_FINGERPRINT* fp);
NTSTATUS TacticalFingerprintRemove(UINT32 index);
VOID TacticalFingerprintClear(VOID);
VOID TacticalFingerprintGetState(PHV_FINGERPRINT_STATE out);
VOID TacticalFingerprintEvaluate(const HV_SCANNER_SNAPSHOT* snapshot);

NTSTATUS TacticalStageConfigure(const HV_STAGE_TRANSITION_CONFIG* config);
NTSTATUS TacticalStageForceTransition(UINT32 targetStage);
VOID TacticalStageGetState(PHV_STAGE_STATE out);
VOID TacticalStageEvaluate(UINT32 threatConfidence, UINT32 dangerLevel);

NTSTATUS TacticalDecoyDeploy(const HV_DECOY_CONFIG* config);
VOID TacticalDecoyGetState(PHV_DECOY_STATE out);
VOID TacticalDecoyOrchestrator(UINT32 threatPattern, UINT32 dangerLevel);

NTSTATUS TacticalFastPathSubmit(const HV_FASTPATH_CMD* cmd);
VOID TacticalFastPathGetStats(PHV_FASTPATH_STATS out);
VOID TacticalFastPathProcess(VOID);

NTSTATUS TacticalForceAnomaly(const HV_DECOY_CONFIG* config);

VOID TacticalGetFullState(PHV_TACTICAL_STATE out);

