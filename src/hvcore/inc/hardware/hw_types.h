// ============================================================================
// hw_types.h — Basic Hardware Types
// ============================================================================
#pragma once

#include <ntddk.h>

// ============================================================================
// Basic Hardware Types
// ============================================================================
typedef struct _PCI_DEVICE_INFO {
    UINT16 VendorId;
    UINT16 DeviceId;
    UINT16 SubsystemVendorId;
    UINT16 SubsystemDeviceId;
    UINT8  RevisionId;
    UINT8  ProgIf;
    UINT8  SubClass;
    UINT8  BaseClass;
    UINT64 BaseAddresses[6];
    UINT32 BusNumber;
    UINT32 DeviceNumber;
    UINT32 FunctionNumber;
} PCI_DEVICE_INFO, *PPCI_DEVICE_INFO;

typedef struct _ACPI_TABLE_HEADER {
    CHAR   Signature[4];
    UINT32 Length;
    UINT8  Revision;
    UINT8  Checksum;
    CHAR   OemId[6];
    CHAR   OemTableId[8];
    UINT32 OemRevision;
    UINT32 CreatorId;
    UINT32 CreatorRevision;
} ACPI_TABLE_HEADER, *PACPI_TABLE_HEADER;

typedef struct _SMBIOS_STRUCTURE_HEADER {
    UINT8  Type;
    UINT8  Length;
    UINT16 Handle;
} SMBIOS_STRUCTURE_HEADER, *PSMBIOS_STRUCTURE_HEADER;

// ============================================================================
// TPM Types
// ============================================================================
#define TPM_MMIO_DID_VID    0xF00
#define TPM_MMIO_RID        0xF04
#define TPM_MMIO_STS        0xF08
#define TPM_MMIO_DATA_FIFO  0xF80
#define TPM_MMIO_INTF_CAP   0xF84

#define TPM_STS_VALID            (1 << 7)
#define TPM_STS_COMMAND_READY    (1 << 6)
#define TPM_STS_GO               (1 << 5)
#define TPM_STS_DATA_AVAIL       (1 << 4)
#define TPM_STS_EXPECT           (1 << 3)
#define TPM_STS_SELF_TEST_DONE   (1 << 2)
#define TPM_STS_RESPONSE_RETRY   (1 << 1)

#define TPM_ACCESS_ACTIVE        (1 << 0)
#define TPM_ACCESS_REQUEST_USE   (1 << 1)

#define TPM_INTF_CAP_LOCALITY_0  (1 << 0)
#define TPM_INTF_CAP_LOCALITY_1  (1 << 1)
#define TPM_INTF_CAP_LOCALITY_2  (1 << 2)
#define TPM_INTF_CAP_LOCALITY_3  (1 << 3)
#define TPM_INTF_CAP_LOCALITY_4  (1 << 4)

#define TPM_DID_VID_INFINEON     0x000015D1
#define TPM_DID_VID_STMICRO      0x00001020
#define TPM_DID_VID_NUVOTON      0x00001050
#define TPM_DID_VID_NATIONAL     0x0000100B

// ============================================================================
// SMBIOS Types
// ============================================================================
#define SMBIOS_TYPE_BIOS_INFO          0
#define SMBIOS_TYPE_SYSTEM_INFO        1
#define SMBIOS_TYPE_BASEBOARD          2
#define SMBIOS_TYPE_CHASSIS            3
#define SMBIOS_TYPE_PROCESSOR          4
#define SMBIOS_TYPE_MEMORY_CONTROLLER  5
#define SMBIOS_TYPE_MEMORY_MODULE      6
#define SMBIOS_TYPE_CACHE              7
#define SMBIOS_TYPE_PORT_CONNECTOR     8
#define SMBIOS_TYPE_SYSTEM_SLOTS       9
#define SMBIOS_TYPE_OEM_STRINGS        11
#define SMBIOS_TYPE_SYSTEM_CONFIG      12
#define SMBIOS_TYPE_BIOS_LANGUAGE      13
#define SMBIOS_TYPE_GROUP_ASSOC        14
#define SMBIOS_TYPE_SYSTEM_EVENT_LOG   15
#define SMBIOS_TYPE_PHYSICAL_MEMORY    16
#define SMBIOS_TYPE_MEMORY_DEVICE      17
#define SMBIOS_TYPE_MEMORY_ERROR       18
#define SMBIOS_TYPE_MEMORY_ARRAY_MAPPED 19
#define SMBIOS_TYPE_MEMORY_DEVICE_MAPPED 20
#define SMBIOS_TYPE_END_OF_TABLE       127

// SMBIOS Entry Point
typedef struct _SMBIOS_ENTRY_POINT {
    CHAR   Anchor[4];          // "_SM_"
    UINT8  Checksum;
    UINT8  Length;
    UINT8  MajorVersion;
    UINT8  MinorVersion;
    UINT16 MaxStructureSize;
    UINT8  EntryPointRevision;
    UINT8  FormattedArea[5];
    CHAR   IntermediateAnchor[5]; // "_DMI_"
    UINT8  IntermediateChecksum;
    UINT16 StructureTableLength;
    UINT32 StructureTableAddress;
    UINT16 NumberOfStructures;
    UINT8  BCDRevision;
} SMBIOS_ENTRY_POINT, *PSMBIOS_ENTRY_POINT;

typedef struct _SMBIOS3_ENTRY_POINT {
    CHAR   Anchor[5];          // "_SM3_"
    UINT8  Checksum;
    UINT8  Length;
    UINT8  MajorVersion;
    UINT8  MinorVersion;
    UINT8  DocRevision;
    UINT8  Revision;
    UINT8  Reserved[1];
    UINT32 StructureTableMaxSize;
    UINT64 StructureTableAddress;
} SMBIOS3_ENTRY_POINT, *PSMBIOS3_ENTRY_POINT;

