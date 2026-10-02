#pragma once
#include "hvcore_types.h"
#include "hv_gatekeeper_types.h"

typedef struct _HIC_HYPERCALL_PACKET HIC_HYPERCALL_PACKET, *PHIC_HYPERCALL_PACKET;

NTSTATUS HicGatekeeperGlobalInit(VOID);
VOID HicGatekeeperGlobalCleanup(VOID);
NTSTATUS HicGatekeeperVcpuInit(PVCPU vcpu);
VOID HicGatekeeperVcpuCleanup(PVCPU vcpu);
VOID HicGatekeeperSetDefaultConfig(PHIC_GATEKEEPER_CONFIG config);
NTSTATUS HicGatekeeperSetPasswordHash(PVCPU vcpu, PUINT8 hash);
NTSTATUS HicGatekeeperSetTriggerPrefix(PVCPU vcpu, PUINT8 prefix, UINT32 len);
HIC_GATEKEEPER_STATE HicGatekeeperGetState(PVCPU vcpu);
BOOLEAN HicGatekeeperIsReady(PVCPU vcpu);
BOOLEAN HicGatekeeperIsListening(PVCPU vcpu);
BOOLEAN HicGatekeeperProcessInputByte(PVCPU vcpu, UINT8 inputByte);
NTSTATUS HicGatekeeperHandleArm(PVCPU vcpu, PHIC_HYPERCALL_PACKET packet);
NTSTATUS HicGatekeeperHandleDisarm(PVCPU vcpu, PHIC_HYPERCALL_PACKET packet);
NTSTATUS HicGatekeeperHandleAuthPassword(PVCPU vcpu, PHIC_HYPERCALL_PACKET packet);
NTSTATUS HicGatekeeperHandleGetStatus(PVCPU vcpu, PHIC_HYPERCALL_PACKET packet);
NTSTATUS HicGatekeeperHandleConfig(PVCPU vcpu, PHIC_HYPERCALL_PACKET packet);
PHIC_GATEKEEPER_VCPU_STATE HicGatekeeperGetInternalStatePtr(PVCPU vcpu);
VOID HicGatekeeperGetStatistics(PVCPU vcpu, PUINT64 triggerMatches, PUINT64 authAttempts, PUINT64 authFailures, PUINT64 lockouts);
VOID HicGatekeeperTriggerFailClosed(PVCPU vcpu, UINT32 errorCode, PCSTR reason);
