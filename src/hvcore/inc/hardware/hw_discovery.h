// ============================================================================
// hw_discovery.h — Hardware Discovery Module
// Async scanner for MAC/PCI/SMBIOS/ACPI/TPM targets
// ============================================================================
#pragma once

#include "hvcore_types.h"
#include "hw_types.h"

// ============================================================================
// Hardware Discovery Constants
// ============================================================================
#define HV_HW_DISCOVERY_MAX_TARGETS   256
#define HV_HW_SCAN_CHUNK_SIZE         (64 * 1024)  // 64KB chunks
#define HV_HW_SCAN_CYCLE_BUDGET       50000  // cycles per scan iteration

// Target types
#define HV_HW_TARGET_TYPE_MAC         0
#define HV_HW_TARGET_TYPE_PCI         1
#define HV_HW_TARGET_TYPE_SMBIOS      2
#define HV_HW_TARGET_TYPE_ACPI        3
#define HV_HW_TARGET_TYPE_TPM         4

// OUI Database (48 entries)
#define HV_HW_OUI_COUNT               48

// TPM VID/DID pairs (14 entries)
#define HV_HW_TPM_VID_DID_COUNT       14

// ============================================================================
// Hardware Target Structure
// ============================================================================
typedef struct _HV_HW_TARGET {
    UINT32 Type;                    // HV_HW_TARGET_TYPE_*
    UINT64 Gpa;                     // Guest Physical Address
    UINT32 Size;                    // Size in bytes
    UINT32 Confidence;              // 0-100
    union {
        // MAC target
        struct {
            UINT8 Mac[6];
            UINT8 Oui[3];
            CHAR  VendorName[64];
        } Mac;
        // PCI target
        struct {
            UINT16 VendorId;
            UINT16 DeviceId;
            UINT16 SubVendorId;
            UINT16 SubDeviceId;
            UINT8  RevisionId;
            UINT8  ProgIf;
            UINT8  SubClass;
            UINT8  BaseClass;
        } Pci;
        // SMBIOS target
        struct {
            UINT8  Type;
            UINT16 Handle;
            UINT32 Offset;
            UINT32 Length;
        } Smbios;
        // ACPI target
        struct {
            CHAR   Signature[4];
            UINT64 Address;
            UINT32 Length;
        } Acpi;
        // TPM target
        struct {
            UINT16 VendorId;
            UINT16 DeviceId;
            UINT32 Locality;
            UINT64 MmioBase;
        } Tpm;
    } Data;
} HV_HW_TARGET, *PHV_HW_TARGET;

typedef struct _HV_HW_DISCOVERY_STATE {
    UINT32 Magic;
    UINT32 Version;
    BOOLEAN Active;
    UINT32 ScanIntervalMs;
    UINT64 MetricsMask;
    UINT32 SampleWindowSize;
    UINT64 TotalScans;
    UINT64 DroppedScans;
    UINT32 TargetCount;
    HV_HW_TARGET Targets[256];
    UINT32 TargetHead;
    UINT32 TargetTail;
} HV_HW_DISCOVERY_STATE, *PHV_HW_DISCOVERY_STATE;

// OUI Database Entry
typedef struct _HV_HW_OUI_ENTRY {
    UINT8 Oui[3];
    CHAR  VendorName[64];
} HV_HW_OUI_ENTRY, *PHV_HW_OUI_ENTRY;

// TPM VID/DID Entry
typedef struct _HV_HW_TPM_VID_DID {
    UINT16 VendorId;
    UINT16 DeviceId;
    CHAR   VendorName[64];
} HV_HW_TPM_VID_DID, *PHV_HW_TPM_VID_DID;

// ============================================================================
// Hardware Discovery API
// ============================================================================
NTSTATUS HvHwDiscoveryGlobalInit(VOID);
VOID HvHwDiscoveryGlobalCleanup(VOID);
NTSTATUS HvHwDiscoveryStartAsyncScanner(VOID);
VOID HvHwDiscoveryStopAsyncScanner(VOID);
VOID HvHwDiscoveryRescan(VOID);
VOID HvHwDiscoveryGetState(PHV_HW_DISCOVERY_STATE out);
NTSTATUS HvHwDiscoveryRegisterTarget(PHV_HW_TARGET target);
NTSTATUS HvHwDiscoveryUnregisterTarget(UINT64 gpa);

// OUI Database (defined in hw_discovery.c)
extern const HV_HW_OUI_ENTRY g_HwOuiDatabase[48];
extern const HV_HW_TPM_VID_DID g_HwTpmVidDidDatabase[14];

