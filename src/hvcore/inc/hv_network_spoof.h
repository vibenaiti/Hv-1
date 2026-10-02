// ============================================================================


// ============================================================================
#pragma once
#include "hvcore.h"
#include "hv_vmx.h"
#include "hardware_identity.h"

#if defined(__cplusplus)
extern "C" {
#endif

// ============================================================================
// Network Intercept Types (for Dispatch)
// ============================================================================
#define HIC_NET_INTERCEPT_NDIS_OID_QUERY   0
#define HIC_NET_INTERCEPT_NDIS_OID_SET     1
#define HIC_NET_INTERCEPT_TCP_PARAM_QUERY  2
#define HIC_NET_INTERCEPT_REGISTRY_QUERY   3
#define HIC_NET_INTERCEPT_DHCP_PACKET      4

// ============================================================================
// Public API: Global Initialization
// ============================================================================
NTSTATUS HicNetworkSpoofGlobalInit(VOID);
VOID HicNetworkSpoofGlobalCleanup(VOID);

// ============================================================================
// Public API: Profile Synchronization
// ============================================================================
NTSTATUS HicNetworkSpoofSyncProfile(VOID);

// ============================================================================
// Public API: Main Dispatch Entry (called from VM-exit handler)
// ============================================================================
BOOLEAN HicNetworkSpoofDispatch(PVCPU vcpu, PGUEST_REGS regs, UINT32 interceptType, PVOID context);

// ============================================================================
// Public API: NDIS OID Handlers (can be called directly from NDIS filter/LWF)
// ============================================================================
BOOLEAN HicNetworkSpoofHandleNdisOidQuery(
    PVCPU vcpu, PGUEST_REGS regs, 
    UINT32 oid, PVOID buffer, UINT32 bufferSize, PUINT32 bytesNeeded);

BOOLEAN HicNetworkSpoofHandleNdisOidSet(
    PVCPU vcpu, PGUEST_REGS regs,
    UINT32 oid, PVOID buffer, UINT32 bufferSize);

// ============================================================================
// Public API: TCP/IP Parameter Handlers
// ============================================================================
BOOLEAN HicNetworkSpoofHandleTcpParameterQuery(
    PVCPU vcpu, PGUEST_REGS regs,
    UINT32 paramId, PVOID buffer, UINT32 bufferSize);

BOOLEAN HicNetworkSpoofHandleRegistryQuery(
    PVCPU vcpu, PGUEST_REGS regs,
    PCWSTR keyPath, PCWSTR valueName,
    PVOID buffer, UINT32 bufferSize);

// ============================================================================
// Public API: Configuration
// ============================================================================
NTSTATUS HicNetworkSpoofSetTargetAdapter(PCSTR adapterName);
NTSTATUS HicNetworkSpoofSetInterceptConfig(
    BOOLEAN ndisOids, BOOLEAN tcpParams, BOOLEAN ipParams, 
    BOOLEAN registry, BOOLEAN dhcp);

// ============================================================================
// Public API: Dynamic MAC Address Override (for rotation)
// ============================================================================
NTSTATUS HicNetworkSpoofSetMacAddress(const UINT8* newMac);

// ============================================================================
// Public API: Statistics & Diagnostics
// ============================================================================
VOID HicNetworkSpoofGetStatistics(
    OUT PUINT64 macReads,
    OUT PUINT64 macWrites,
    OUT PUINT64 oidQueries,
    OUT PUINT64 oidSets,
    OUT PUINT64 tcpParams,
    OUT PUINT64 registryQueries,
    OUT PUINT64 coherenceViolations);

VOID HicNetworkSpoofDumpState(VOID);

// ============================================================================

// ============================================================================
NTSTATUS HicNetworkSpoofGlobalInit_Impl(VOID);
VOID HicNetworkSpoofGlobalCleanup_Impl(VOID);
NTSTATUS HicNetworkSpoofSyncProfile_Impl(VOID);
BOOLEAN HicNetworkSpoofDispatch_Impl(PVCPU vcpu, PGUEST_REGS regs, UINT32 interceptType, PVOID context);

#if defined(__cplusplus)
}
#endif
