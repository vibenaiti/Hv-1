// Stable kernel control contract.
#pragma once
#include <ntddk.h>
#include "core/hvcore_types.h"
#include "hv_types_defs.h"
#include "abi/hvcore_ioctl.h"

typedef struct _HV_P3_CHECK {
    UINT32 CpuCount;
    UINT32 VmCrArmed;
    UINT32 HsaveArmed;
    UINT32 VmCrByte0;
    UINT32 HsaveByte0;
} HV_P3_CHECK, *PHV_P3_CHECK;

typedef struct _HV_PCI_CFG_REQ {
    UINT32 Bus;
    UINT32 Dev;
    UINT32 Func;
    UINT32 Length;
    UINT8 Data[256];
} HV_PCI_CFG_REQ, *PHV_PCI_CFG_REQ;

typedef struct _HV_MMIO_TRAP_REQ {
    UINT64 Gpa;
    UINT32 Pages;
    UINT32 Mode;
    UINT64 MaxHits;
} HV_MMIO_TRAP_REQ, *PHV_MMIO_TRAP_REQ;

typedef struct _HV_MMIO_EMUL_REQ {
    UINT64 Gpa;
    UINT32 Off;
    UINT32 Len;
    UINT64 Value;
} HV_MMIO_EMUL_REQ, *PHV_MMIO_EMUL_REQ;

typedef struct _HV_MMIO_REGION_STAT {
    UINT64 GpaBase;
    UINT32 Pages;
    UINT32 Active;
    UINT32 Mode;
    UINT64 Hits;
    UINT64 EmulatedHits;
    UINT64 TotalCycles;
    UINT64 MaxCycles;
    UINT64 LastRip;
    UINT64 LastGpa;
} HV_MMIO_REGION_STAT;

typedef struct _HV_MMIO_STAT {
    UINT32 Count;
    HV_MMIO_REGION_STAT R[4];
} HV_MMIO_STAT, *PHV_MMIO_STAT;

#pragma pack(push, 1)
typedef struct _HV_SHADOW_TEST_RESULT {
    UINT32 ReadMatchedDecoy;
    UINT32 ExecMagic;
    UINT64 ShadowSwaps;
    UINT64 ShadowRestores;
    UINT32 MsrMaskedMatch;
    UINT32 MsrRestoredMatch;
    UINT32 MsrBitmapArmed;
    UINT32 MsrpmPaOk;
    UINT32 MsrExitSeen;
    UINT32 CpuidMaskedMatch;
    UINT32 CpuidRestoredMatch;
    UINT32 CpuidExitSeen;
    UINT32 CpuidRuleApplied;
} HV_SHADOW_TEST_RESULT, *PHV_SHADOW_TEST_RESULT;
#pragma pack(pop)
C_ASSERT(sizeof(HV_SHADOW_TEST_RESULT) == 60);

typedef struct _HV_STATUS {
    UINT32 State;
    UINT32 CpuCount;
    UINT32 GuestCount;
    UINT32 VmxOnCount;
    UINT32 LastStartStatus;
    UINT32 Vendor;
    UINT32 WorkerCode[HV_MAX_CPUS];
    UINT32 LaunchError[HV_MAX_CPUS];
    UINT64 ExitCounts[64];
    INT64 TscOffset[HV_MAX_CPUS];
    UINT64 BackendPageAlloc;
    UINT64 BackendPageFree;
    UINT64 VmEntryCount;
    UINT64 VmExitCount;
    UINT64 EjectCount;
} HV_STATUS, *PHV_STATUS;

NTSTATUS HvMmioTrapSet(UINT64 gpa, UINT32 pages, UINT64 maxHits, UINT32 mode);
NTSTATUS HvMmioTrapClear(UINT64 gpa);
NTSTATUS HvMmioEmulSet(UINT64 gpa, UINT32 off, UINT32 len, const UINT8* value);
VOID HvMmioStat(PHV_MMIO_STAT out);
NTSTATUS HvShadowSelfTest(PHV_SHADOW_TEST_RESULT out);
NTSTATUS HvSmbiosDiscover(PHV_SMBIOS_INFO out);
VOID HvP3Check(PHV_P3_CHECK out);
NTSTATUS HvShadowApplyProfile(const HV_SHADOW_PROFILE* src);
VOID HvShadowResetProfile(VOID);
#include "../lifecycle/lifecycle_runtime_api.h"

NTSTATUS HvGetStatus(PHV_STATUS st);
