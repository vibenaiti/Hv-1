// ============================================================================
// pci_spoof.h — PCI config-space spoofing via SVM I/O intercept (0xCF8/0xCFC)
// ============================================================================
#pragma once

#include <ntddk.h>
#include "core/hvcore_types.h"

// Public lifecycle/profile API (called from hardware_identity.c)
NTSTATUS HicPciSpoofGlobalInit(VOID);
VOID     HicPciSpoofGlobalCleanup(VOID);
NTSTATUS HicPciSpoofSyncProfile(VOID);
BOOLEAN  HicPciSpoofEnabled(VOID);

// Per-vCPU IOPM configuration (called from svm_phaseC.c)
#define HIC_PCI_SPOOF_IOPM_SIZE (3 * PAGE_SIZE)
VOID     HicPciSpoofConfigureIopm(_Inout_updates_bytes_(size) PVOID iopm, _In_ UINT32 size);

// VMEXIT handler for SVM_EXIT_IOIO (called from svm_phaseC.c fast path).
// Returns TRUE if the I/O was fully handled and the guest should resume.
// Returns FALSE if the intercept should fall through to the slow path.
BOOLEAN  HicPciSpoofHandleIoio(
    _Inout_ PVOID svmPrivate,        // PSVM_VCPU
    _Inout_ PGUEST_REGS regs,
    _In_    UINT64 exitInfo1,
    _In_    UINT64 exitInfo2);

#define HIC_PCI_CONFIG_SPACE_SIZE 256u

// Diagnostic query (called from driver_phaseC.c IOCTL handler).
typedef struct _HIC_PCI_SPOOF_STATUS {
    BOOLEAN  Enabled;
    UINT8    TargetBus;
    UINT8    TargetDevice;
    UINT8    TargetFunction;
    UINT16   RealVendorId;
    UINT16   RealDeviceId;
    UINT16   SpoofVendorId;
    UINT16   SpoofDeviceId;
    UINT16   ProfileVendorId;
    UINT16   ProfileDeviceId;
    UINT32   ScanResult;        // 0=enabled, 1=not initialized, 2=no profile, 3=no display, 4=vendor mismatch
    UINT64   InterceptCount;
    UINT64   SpoofReadCount;
    UINT64   SpoofWriteCount;
    UINT64      SyncCount;
    UINT64      InitCount;
    UINT32      ProfileEra;     // era used for the last sync
    BOOLEAN     ConfigSpaceValid;
    UINT8       Reserved0;
    UINT16      Reserved1;
    UINT64      EcamBase;       // physical base from ACPI MCFG
    UINT64      EcamGpa;        // GPA of the shadowed target BDF page
    BOOLEAN     EcamShadowActive;
} HIC_PCI_SPOOF_STATUS, *PHIC_PCI_SPOOF_STATUS;

#define HIC_PCI_ECAM_READ_VERSION 1U
typedef struct _HIC_PCI_ECAM_READ_REQUEST {
    UINT32 Version;
    UINT32 Size;
    UINT32 Offset;   // 0..255 config-space offset
    UINT32 Reserved;
} HIC_PCI_ECAM_READ_REQUEST, *PHIC_PCI_ECAM_READ_REQUEST;

typedef struct _HIC_PCI_ECAM_READ_RESULT {
    UINT32 Version;
    UINT32 Size;
    INT32  Status;       // NTSTATUS from the kernel path
    UINT32 Value;
    UINT64 EcamBase;     // physical ECAM base from ACPI MCFG
    UINT64 EcamGpa;      // GPA of the shadowed target BDF page
    UINT32 Valid;
    UINT32 Reserved;
} HIC_PCI_ECAM_READ_RESULT, *PHIC_PCI_ECAM_READ_RESULT;

VOID HicPciSpoofQueryStatus(_Out_ PHIC_PCI_SPOOF_STATUS status);
NTSTATUS HicPciSpoofEcamRead(
    _In_ PHIC_PCI_ECAM_READ_REQUEST request,
    _Out_ PHIC_PCI_ECAM_READ_RESULT result);
