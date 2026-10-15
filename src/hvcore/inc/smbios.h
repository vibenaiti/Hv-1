// ============================================================================
// smbios.h — SMBIOS Discovery & Interception Types
// SMBIOS table parsing, item enumeration, and interception structures
// ============================================================================
#pragma once
#include "hv_types_defs.h"

#include "hvdef.h"
#include "hv_types.h"

#if defined(__cplusplus)
extern "C" {
#endif

// Forward declaration: hardware profile used by SMBIOS spoofing.
typedef struct _HIC_HARDWARE_PROFILE HIC_HARDWARE_PROFILE, *PHIC_HARDWARE_PROFILE;

#pragma pack(push, 1)

// ============================================================================
// SMBIOS Discovery Constants
// ============================================================================
#define SMBIOS_SCAN_BASE              0xE0000
#define SMBIOS_SCAN_SIZE              0x20000     // 0xE0000..0xFFFFF (128KB)
#define SMBIOS_MAX_STRUCTS            512         // Cap defensivo do walk
#define SMBIOS_MAX_TABLE              0x10000     // Tabela DMI > 64KB = EPS suspeito

// ============================================================================
// SMBIOS Type Definitions (DMI Spec)
// ============================================================================
#define SMBIOS_TYPE_BIOS_INFO         0
#define SMBIOS_TYPE_SYSTEM_INFO       1
#define SMBIOS_TYPE_BOARD_INFO        2
#define SMBIOS_TYPE_CHASSIS_INFO      3
#define SMBIOS_TYPE_PROCESSOR_INFO    4
#define SMBIOS_TYPE_MEMORY_CONTROLLER 5
#define SMBIOS_TYPE_MEMORY_MODULE     6
#define SMBIOS_TYPE_CACHE_INFO        7
#define SMBIOS_TYPE_PORT_CONNECTOR    8
#define SMBIOS_TYPE_SYSTEM_SLOTS      9
#define SMBIOS_TYPE_ONBOARD_DEVICES   10
#define SMBIOS_TYPE_OEM_STRINGS       11
#define SMBIOS_TYPE_SYSTEM_CONFIG     12
#define SMBIOS_TYPE_BIOS_LANG         13
#define SMBIOS_TYPE_GROUP_ASSOC       14
#define SMBIOS_TYPE_SYSTEM_EVENT_LOG  15
#define SMBIOS_TYPE_PHYS_MEM_ARRAY    16
#define SMBIOS_TYPE_MEM_DEVICE        17
#define SMBIOS_TYPE_32BIT_MEM_ERROR   18
#define SMBIOS_TYPE_MEM_ARRAY_MAPPED  19
#define SMBIOS_TYPE_MEM_DEVICE_MAPPED 20
#define SMBIOS_TYPE_END_OF_TABLE      127

// ============================================================================
// SMBIOS Field IDs (for sensitive field tracking)
// ============================================================================
#define SMBIOS_FIELD_VENDOR           1   // Type 0: BIOS vendor
#define SMBIOS_FIELD_VERSION          2   // Type 0/1/2/3: Version string
#define SMBIOS_FIELD_MANUF            3   // Type 1/2/3: Manufacturer
#define SMBIOS_FIELD_PRODUCT          4   // Type 1/2: Product name
#define SMBIOS_FIELD_SERIAL           5   // Type 1/2/3: Serial number
#define SMBIOS_FIELD_UUID             6   // Type 1: UUID (16 bytes binary)
#define SMBIOS_FIELD_SKU              7   // Type 1: SKU
#define SMBIOS_FIELD_FAMILY           8   // Type 1: Family
#define SMBIOS_FIELD_ASSETTAG         9   // Type 2/3: Asset tag

// ============================================================================
// SMBIOS Structures
// ============================================================================

// Raw SMBIOS structure header
typedef struct _SMBIOS_STRUCT_HEADER {
    UINT8  Type;
    UINT8  Length;
    UINT16 Handle;
} SMBIOS_STRUCT_HEADER, *PSMBIOS_STRUCT_HEADER;

// SMBIOS Entry Point Structure (EPS)
typedef struct _SMBIOS_EPS {
    UINT8  Anchor[4];           // "_SM_"
    UINT8  Checksum;
    UINT8  Length;
    UINT16 MajorVersion;
    UINT16 MinorVersion;
    UINT16 MaxStructureSize;
    UINT8  EntryPointRevision;
    UINT8  FormattedArea[5];
    UINT8  IntermediateAnchor[5];  // "_DMI_"
    UINT8  IntermediateChecksum;
    UINT16 StructureTableLength;
    UINT32 StructureTableAddress;
    UINT16 NumberOfStructures;
    UINT8  BCDRevision;
} SMBIOS_EPS, *PSMBIOS_EPS;

// SMBIOS 3.0 Entry Point (EPS v3)
typedef struct _SMBIOS3_EPS {
    UINT8  Anchor[5];           // "_SM3_"
    UINT8  Checksum;
    UINT8  Length;
    UINT8  MajorVersion;
    UINT8  MinorVersion;
    UINT8  DocRevision;
    UINT8  EntryPointRevision;
    UINT8  Reserved;
    UINT32 StructureTableMaxSize;
    UINT64 StructureTableAddress;
} SMBIOS3_EPS, *PSMBIOS3_EPS;

#pragma pack(pop)

// ============================================================================
// SMBIOS Discovery API
// ============================================================================

// Initialize SMBIOS discovery engine
NTSTATUS HicSmbiosGlobalInit(VOID);
VOID HicSmbiosGlobalCleanup(VOID);

// Discover and parse SMBIOS tables
NTSTATUS HicSmbiosDiscover(PHV_SMBIOS_INFO outInfo);


NTSTATUS HicSmbiosInterceptRead(UINT32 tableType, PVOID* buffer, PUINT32 size);
NTSTATUS HicSmbiosInstallIntercept(VOID);
VOID HicSmbiosRemoveIntercept(VOID);

// Update SMBIOS from active hardware profile
NTSTATUS HicUpdateSmbiosFromProfile(PHIC_HARDWARE_PROFILE profile);

// Install SMBIOS shadow-table intercept using the supplied profile.
// Performs discovery, builds a shadow table, and registers it with NPT/EPT shadow.
NTSTATUS SmbiosInstallInterceptFromProfile(PHIC_HARDWARE_PROFILE profile);

// Build a raw (headerless) spoofed SMBIOS table from the active profile.
// Caller must free *outTable with SmbiosFreeRawTable().
NTSTATUS SmbiosBuildRawTable(PHIC_HARDWARE_PROFILE profile,
                              PUINT8* outTable,
                              PUINT32 outLength);
VOID SmbiosFreeRawTable(PUINT8 table);

// Validation
NTSTATUS HicSmbiosValidateChecksum(PVOID table, UINT32 length);
NTSTATUS HicSmbiosValidateStructure(PHV_SMBIOS_INFO info);

// Statistics
VOID HicSmbiosGetStatistics(PUINT64 intercepts, PUINT64 failures);

// SystemFirmwareTableInformation diagnostics
BOOLEAN HicSmbiosIsFirmwareTablePatched(VOID);
NTSTATUS HicSmbiosGetFirmwareTablePatchStatus(VOID);
UINT64  HicSmbiosGetFirmwareTableObjectAddress(VOID);
NTSTATUS HicSmbiosGetFirmwareTableScanStatus(VOID);
UINT64  HicSmbiosGetFirmwareTableScanModuleBase(VOID);
UINT32  HicSmbiosGetFirmwareTableScanModuleSize(VOID);
UINT64  HicSmbiosGetFirmwareTableScanRdataBase(VOID);
UINT32  HicSmbiosGetFirmwareTableScanRdataSize(VOID);
UINT32  HicSmbiosGetFirmwareTableScanGuidRdataOffset(VOID);
UINT64  HicSmbiosGetFirmwareTableScanDataBase(VOID);
UINT32  HicSmbiosGetFirmwareTableScanDataSize(VOID);
const UINT8* HicSmbiosGetFirmwareTableScanObjectSnapshot(VOID);
UINT32  HicSmbiosGetFirmwareTableOriginalLength(VOID);
UINT32  HicSmbiosGetFirmwareTableShadowLength(VOID);
UINT32  HicSmbiosGetFirmwareTableBufferSize(VOID);
UINT32  HicSmbiosGetFirmwareTableScanGuidMatches(VOID);
UINT32  HicSmbiosGetFirmwareTableScanSignatureHits(VOID);
UINT64  HicSmbiosGetFirmwareTableScanFirstCandidate(VOID);
NTSTATUS HicSmbiosGetFirmwareTableScanQueryStatus(VOID);
UINT32  HicSmbiosGetFirmwareTableScanModuleCount(VOID);
const CHAR* HicSmbiosGetFirmwareTableScanFirstName(VOID);
const CHAR* HicSmbiosGetFirmwareTableScanFoundName(VOID);

// NtQuerySystemInformation hook diagnostics
UINT32  HicSmbiosHookIsInstalled(VOID);
UINT32  HicSmbiosHookGetCallCount(VOID);
UINT64  HicSmbiosHookGetTarget(VOID);
const UINT8* HicSmbiosHookGetPrologue(VOID);

#if defined(__cplusplus)
}
#endif