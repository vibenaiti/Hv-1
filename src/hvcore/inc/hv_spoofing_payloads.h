// ============================================================================


// ============================================================================
#pragma once
#include <ntddk.h>
#include "core/hvcore_types.h"
#include "sprint4/hv_spoofing_engine.h"
#include "ept_shadow.h"

#if defined(__cplusplus)
extern "C" {
#endif

// -----------------------------------------------------------------------------

// -----------------------------------------------------------------------------
#define SMBIOS_MAX_TABLE_SIZE       0x10000  // 64KB max SMBIOS table area
#define SMBIOS_MAX_STRINGS          256
#define SMBIOS_STRING_BUFFER_SIZE   4096

typedef enum _SMBIOS_TABLE_TYPE {
    HIC_SMBIOS_TYPE_BIOS_INFO       = 0,   // Type 0
    HIC_SMBIOS_TYPE_SYSTEM_INFO     = 1,   // Type 1 (UUID, Serial, SKU, Family)
    HIC_SMBIOS_TYPE_BASEBOARD_INFO  = 2,   // Type 2 (Manufacturer, Product, Version, Serial)
    HIC_SMBIOS_TYPE_CHASSIS_INFO    = 3,   // Type 3 (Manufacturer, Type, Serial, Asset)
    HIC_SMBIOS_TYPE_PROCESSOR_INFO  = 4,   // Type 4 (Socket, Type, Family, Manufacturer, ID, Version)
    HIC_SMBIOS_TYPE_MEMORY_CONTROLLER = 5, // Type 5
    HIC_SMBIOS_TYPE_MEMORY_MODULE   = 6,   // Type 6
    HIC_SMBIOS_TYPE_CACHE_INFO      = 7,   // Type 7
    HIC_SMBIOS_TYPE_PORT_CONNECTOR  = 8,   // Type 8
    HIC_SMBIOS_TYPE_SYSTEM_SLOTS    = 9,   // Type 9
    HIC_SMBIOS_TYPE_OEM_STRINGS     = 11,  // Type 11
    HIC_SMBIOS_TYPE_SYSTEM_CONFIG   = 12,  // Type 12
    HIC_SMBIOS_TYPE_BIOS_LANG       = 13,  // Type 13
    HIC_SMBIOS_TYPE_GROUP_ASSOC     = 14,  // Type 14
    HIC_SMBIOS_TYPE_SYSTEM_EVENT    = 15,  // Type 15
    HIC_SMBIOS_TYPE_PHYS_MEM_ARRAY  = 16,  // Type 16
    HIC_SMBIOS_TYPE_MEM_DEVICE      = 17,  // Type 17
    HIC_SMBIOS_TYPE_MEM_ERROR_32    = 18,  // Type 18
    HIC_SMBIOS_TYPE_MEM_ARRAY_MAPPED = 19, // Type 19
    HIC_SMBIOS_TYPE_MEM_DEV_MAPPED  = 20,  // Type 20
    HIC_SMBIOS_TYPE_BUILTIN_POINT   = 21,  // Type 21
    HIC_SMBIOS_TYPE_PORTABLE_BATT   = 22,  // Type 22
    HIC_SMBIOS_TYPE_SYSTEM_RESET    = 23,  // Type 23
    HIC_SMBIOS_TYPE_HW_SECURITY     = 24,  // Type 24
    HIC_SMBIOS_TYPE_SYS_POWER_CTRL  = 25,  // Type 25
    HIC_SMBIOS_TYPE_VOLTAGE_PROBE   = 26,  // Type 26
    HIC_SMBIOS_TYPE_COOLING_DEV     = 27,  // Type 27
    HIC_SMBIOS_TYPE_TEMP_PROBE      = 28,  // Type 28
    HIC_SMBIOS_TYPE_ELECT_CURRENT   = 29,  // Type 29
    HIC_SMBIOS_TYPE_OOB_REMOTE      = 30,  // Type 30
    HIC_SMBIOS_TYPE_BOOT_INTEGRITY  = 31,  // Type 31
    HIC_SMBIOS_TYPE_SYSTEM_BOOT     = 32,  // Type 32
    HIC_SMBIOS_TYPE_MGMT_DEV        = 33,  // Type 33
    HIC_SMBIOS_TYPE_MGMT_DEV_COMP   = 34,  // Type 34
    HIC_SMBIOS_TYPE_MGMT_DEV_THRESH = 35,  // Type 35
    HIC_SMBIOS_TYPE_MEM_CHANNEL     = 36,  // Type 36
    HIC_SMBIOS_TYPE_IPMI_DEV        = 37,  // Type 37
    HIC_SMBIOS_TYPE_SYS_POWER_SUPPLY = 38, // Type 38
    HIC_SMBIOS_TYPE_ADDITIONAL_INFO = 39,  // Type 39
    HIC_SMBIOS_TYPE_ONBOARD_DEV_EXT = 40,  // Type 40
    HIC_SMBIOS_TYPE_MGMT_CONT_HOST  = 41,  // Type 41
    HIC_SMBIOS_TYPE_TPM_DEV         = 43,  // Type 43
} SMBIOS_TABLE_TYPE;

typedef struct _SMBIOS_SPOOF_ENTRY {
    UINT8  TableType;
    UINT16 Handle;
    BOOLEAN Active;
    
    // Type 0 - BIOS Information
    struct {
        CHAR Vendor[64];
        CHAR Version[64];
        UINT16 StartingSegment;
        CHAR ReleaseDate[32];
        UINT8  BiosRomSize;
        UINT64 Characteristics;
        UINT8  CharacteristicsExt1;
        UINT8  CharacteristicsExt2;
        UINT8  SystemBiosMajor;
        UINT8  SystemBiosMinor;
        UINT8  EmbeddedControllerMajor;
        UINT8  EmbeddedControllerMinor;
    } BiosInfo;
    
    // Type 1 - System Information
    struct {
        CHAR Manufacturer[64];
        CHAR ProductName[64];
        CHAR Version[64];
        CHAR SerialNumber[64];
        UINT8  Uuid[16];
        UINT8  WakeUpType;
        CHAR SKUNumber[64];
        CHAR Family[64];
    } SystemInfo;
    
    // Type 2 - Baseboard Information
    struct {
        CHAR Manufacturer[64];
        CHAR ProductName[64];
        CHAR Version[64];
        CHAR SerialNumber[64];
        CHAR AssetTag[64];
        UINT8  FeatureFlags;
        CHAR LocationInChassis[64];
        UINT16 ChassisHandle;
        UINT8  BoardType;
        UINT16 NumberOfContainedHandles;
    } BaseboardInfo;
    
    // Type 3 - Chassis Information
    struct {
        CHAR Manufacturer[64];
        UINT8  Type;
        CHAR Version[64];
        CHAR SerialNumber[64];
        CHAR AssetTag[64];
        UINT8  BootupState;
        UINT8  PowerSupplyState;
        UINT8  ThermalState;
        UINT8  SecurityStatus;
        UINT32 OemDefined;
        UINT8  Height;
        UINT8  NumberOfPowerCords;
        UINT16 ContainedElementCount;
        UINT16 ContainedElementRecordLength;
    } ChassisInfo;
    
    // Type 4 - Processor Information
    struct {
        CHAR SocketDesignation[64];
        UINT8  ProcessorType;
        UINT8  ProcessorFamily;
        CHAR Manufacturer[64];
        UINT64 ProcessorId;
        CHAR Version[64];
        UINT8  Voltage;
        UINT16 ExternalClock;
        UINT16 MaxSpeed;
        UINT16 CurrentSpeed;
        UINT8  Status;
        UINT8  ProcessorUpgrade;
        UINT16 L1CacheHandle;
        UINT16 L2CacheHandle;
        UINT16 L3CacheHandle;
        CHAR SerialNumber[64];
        CHAR AssetTag[64];
        CHAR PartNumber[64];
        UINT8  CoreCount;
        UINT8  CoreEnabled;
        UINT8  ThreadCount;
        UINT16 ProcessorCharacteristics;
        UINT16 ProcessorFamily2;
        UINT16 CoreCount2;
        UINT16 CoreEnabled2;
        UINT16 ThreadCount2;
    } ProcessorInfo;
    

    struct {
        UINT16 PhysicalMemoryArrayHandle;
        UINT16 MemoryErrorInformationHandle;
        UINT16 TotalWidth;
        UINT16 DataWidth;
        UINT16 Size;
        UINT8  FormFactor;
        UINT16 DeviceSet;
        CHAR DeviceLocator[64];
        CHAR BankLocator[64];
        UINT8  MemoryType;
        UINT16 TypeDetail;
        UINT16 Speed;
        CHAR Manufacturer[64];
        CHAR SerialNumber[64];
        CHAR AssetTag[64];
        CHAR PartNumber[64];
        UINT8  Attributes;
        UINT32 ExtendedSize;
        UINT16 ConfiguredMemorySpeed;
        UINT16 MinimumVoltage;
        UINT16 MaximumVoltage;
        UINT16 ConfiguredVoltage;
    } MemoryDevice;
    
} SMBIOS_SPOOF_ENTRY, *PSMBIOS_SPOOF_ENTRY;

typedef struct _SMBIOS_SPOOF_STATE {
    KSPIN_LOCK Lock;
    BOOLEAN Initialized;
    BOOLEAN Enabled;
    
    // EPT Shadow for SMBIOS table region
    UINT64 SmbiosTableGpa;
    UINT32 SmbiosTablePages;
    UINT64 ShadowGpa;
    PVOID  ShadowVa;
    PVOID  OriginalVa;
    
    // String table
    CHAR StringBuffer[SMBIOS_STRING_BUFFER_SIZE];
    UINT32 StringBufferUsed;
    
    // Entries
    UINT32 EntryCount;
    SMBIOS_SPOOF_ENTRY Entries[64];
    
    // Statistics
    UINT64 ReadIntercepts;
    UINT64 WriteIntercepts;
    UINT64 EptViolations;
    
} SMBIOS_SPOOF_STATE, *PSMBIOS_SPOOF_STATE;

extern SMBIOS_SPOOF_STATE g_SmbiosSpoofState;

// SMBIOS API
NTSTATUS SmbiosSpoofInit(VOID);
VOID SmbiosSpoofCleanup(VOID);
NTSTATUS SmbiosSpoofAddEntry(UINT32 profileIndex, PSMBIOS_SPOOF_ENTRY entry);
NTSTATUS SmbiosSpoofRemoveEntry(UINT32 profileIndex, UINT8 tableType, UINT16 handle);
BOOLEAN SmbiosSpoofHandleEptViolation(PVCPU vcpu, PGUEST_REGS regs, UINT64 gpa, UINT64 qual);
VOID SmbiosSpoofApplyToProfile(UINT32 profileIndex, PHIC_HARDWARE_PROFILE hwProfile);
VOID SmbiosSpoofGenerateTables(PVOID buffer, UINT32* size);

// -----------------------------------------------------------------------------

// -----------------------------------------------------------------------------
#define NVME_MAX_NAMESPACES       32
#define NVME_IDENTIFY_SIZE        4096
#define SATA_IDENTIFY_SIZE        512

typedef enum _STORAGE_SPOOF_TYPE {
    STORAGE_SPOOF_NVME_CONTROLLER = 0,
    STORAGE_SPOOF_NVME_NAMESPACE  = 1,
    STORAGE_SPOOF_SATA_IDENTIFY   = 2,
    STORAGE_SPOOF_SCSI_INQUIRY    = 3,
    STORAGE_SPOOF_ATA_PASS_THRU   = 4,
} STORAGE_SPOOF_TYPE;

typedef struct _NVME_IDENTIFY_CONTROLLER {
    // Controller Capabilities and Features
    UINT16 Vid;                    // PCI Vendor ID
    UINT16 Ssvid;                  // PCI Subsystem Vendor ID
    CHAR   Sn[20];                 // Serial Number
    CHAR   Mn[40];                 // Model Number
    CHAR   Fr[8];                  // Firmware Revision
    UINT8  Rab;                    // Recommended Arbitration Burst
    UINT8  Ieee[3];                // IEEE OUI Identifier
    UINT8  Cmic;                   // Controller Multi-Path I/O and Namespace Sharing Capabilities
    UINT8  Mdts;                   // Maximum Data Transfer Size
    UINT16 Cntlid;                 // Controller ID
    UINT32 Ver;                    // Version
    UINT32 Rtd3r;                  // RTD3 Resume Latency
    UINT32 Rtd3e;                  // RTD3 Entry Latency
    UINT32 Oaes;                   // Optional Asynchronous Events Supported
    UINT32 Ctratt;                 // Controller Attributes
    UINT16 Rrls;                   // Read Recovery Levels Supported
    // ... (truncated for brevity, full struct is 4096 bytes)
    UINT8  Reserved[4096 - 256];
} NVME_IDENTIFY_CONTROLLER, *PNVME_IDENTIFY_CONTROLLER;

typedef struct _NVME_IDENTIFY_NAMESPACE {
    UINT64 Nsze;                   // Namespace Size
    UINT64 Ncap;                   // Namespace Capacity
    UINT64 Nuse;                   // Namespace Utilization
    UINT8  Nsfeat;                 // Namespace Features
    UINT8  Nlbaf;                  // Number of LBA Formats
    UINT8  Flbas;                  // Formatted LBA Size
    UINT8  Mc;                     // Metadata Capabilities
    UINT8  Dpc;                    // End-to-end Data Protection Capabilities
    UINT8  Dps;                    // End-to-end Data Protection Type Settings
    UINT8  Nmic;                   // Namespace Multi-path I/O and Namespace Sharing Capabilities
    UINT8  Rescap;                 // Reservation Capabilities
    UINT8  Fpi;                    // Format Progress Indicator
    UINT8  Dlfeat;                 // Deallocate Logical Block Features
    UINT16 Nawun;                  // Namespace Atomic Write Unit Normal
    UINT16 Nawupf;                 // Namespace Atomic Write Unit Power Fail
    UINT16 Nacwu;                  // Namespace Atomic Compare & Write Unit
    UINT16 Nabsn;                  // Namespace Atomic Boundary Size Normal
    UINT16 Nabo;                   // Namespace Atomic Boundary Offset
    UINT16 Nabspf;                 // Namespace Atomic Boundary Size Power Fail
    UINT16 Noiob;                  // Non-Operational I/O Boundary
    UINT8  Nvmcap[16];             // NVM Capacity
    UINT8  Reserved[4096 - 100];
    UINT8  Eui64[8];               // IEEE Extended Unique Identifier
    // LBA Formats (16 entries)
    struct {
        UINT32 Ms;                 // Metadata Size
        UINT8  Lbads;              // LBA Data Size
        UINT8  Rp;                 // Relative Performance
    } Lbaf[16];
} NVME_IDENTIFY_NAMESPACE, *PNVME_IDENTIFY_NAMESPACE;

typedef struct _SATA_IDENTIFY_DEVICE {
    UINT16 GeneralConfig;
    UINT16 NumCylinders;
    UINT16 Reserved1;
    UINT16 NumHeads;
    UINT16 BytesPerTrack;
    UINT16 BytesPerSector;
    UINT16 SectorsPerTrack;
    UINT16 VendorUnique1[3];
    CHAR   SerialNumber[20];
    UINT16 BufferType;
    UINT16 BufferSize;
    UINT16 EccBytes;
    CHAR   FirmwareRevision[8];
    CHAR   ModelNumber[40];
    UINT16 MaxMultiSectors;
    UINT16 VendorUnique2;
    UINT16 DoubleWordIo;
    UINT16 Capabilities;
    UINT16 Reserved2;
    UINT16 PioTiming;
    UINT16 DmaTiming;
    UINT16 FieldValid;
    UINT16 CurrentCylinders;
    UINT16 CurrentHeads;
    UINT16 CurrentSectors;
    UINT16 CurrentCapacity;
    UINT16 MultiSectorSetting;
    UINT64 TotalLba28;
    UINT16 SingleWordDma;
    UINT16 MultiWordDma;
    UINT16 AdvancedPioModes;
    UINT16 Reserved3;
    UINT16 MinMultiWordDmaCycle;
    UINT16 RecMultiWordDmaCycle;
    UINT16 MinPioCycleNoFlow;
    UINT16 MinPioCycleFlow;
    UINT16 Reserved4[14];
    UINT16 MajorVersion;
    UINT16 MinorVersion;
    UINT16 CommandSetSupported1;
    UINT16 CommandSetSupported2;
    UINT16 Cfsse;
    UINT16 CommandSetSupported3;
    UINT16 CommandSetEnabled1;
    UINT16 CommandSetEnabled2;
    UINT16 CommandSetDefault;
    UINT16 UltraDmaModes;
    UINT16 TimeSecurityErase;
    UINT16 TimeEnhancedErase;
    UINT16 CurrentApMLevel;
    UINT16 MasterPasswordId;
    UINT16 HardwareResetResult;
    UINT16 CurrentAcousticValue;
    UINT16 RecommendedAcousticValue;
    UINT16 StreamMinRequestSize;
    UINT16 StreamXferTimeDma;
    UINT16 StreamAccessLatency;
    UINT16 StreamPerfGranularity;
    UINT64 Max48BitLba;
    UINT16 StreamMinXferSize;
    UINT16 Reserved5[2];
    UINT16 PhysicalLogicalSectorSize;
    UINT16 InterSeekDelay;
    UINT16 WorldWideName[4];
    UINT16 Reserved6[8];
    UINT16 CommandSetSupportedExt;
    UINT16 CommandSetEnabledExt;
    UINT16 Reserved7[13];
    UINT16 TransportMajorVersion;
    UINT16 TransportMinorVersion;
    UINT16 Reserved8[31];
    UINT16 IntegrityWord;
} SATA_IDENTIFY_DEVICE, *PSATA_IDENTIFY_DEVICE;

typedef struct _STORAGE_SPOOF_ENTRY {
    STORAGE_SPOOF_TYPE Type;
    BOOLEAN Active;
    
    // NVMe Controller
    NVME_IDENTIFY_CONTROLLER NvmeController;
    BOOLEAN NvmeControllerValid;
    
    // NVMe Namespaces
    UINT32 NamespaceCount;
    NVME_IDENTIFY_NAMESPACE Namespaces[NVME_MAX_NAMESPACES];
    
    // SATA
    SATA_IDENTIFY_DEVICE SataIdentify;
    BOOLEAN SataIdentifyValid;
    
    // Interception config
    BOOLEAN InterceptAdminCommands;
    BOOLEAN InterceptIoCommands;
    BOOLEAN InterruptIdentifyReads;   // Intercept IDENTIFY (0x06) admin command
    BOOLEAN InterruptSmartReads;      // Intercept SMART (0x02) admin command
    BOOLEAN InterruptFirmwareReads;   // Intercept FIRMWARE SLOT (0x07) admin command
    
    // EPT Shadow for data buffers
    UINT64 DataBufferGpa;
    UINT32 DataBufferPages;
    PVOID  ShadowVa;
    
    CHAR Description[128];
    
} STORAGE_SPOOF_ENTRY, *PSTORAGE_SPOOF_ENTRY;

typedef struct _STORAGE_SPOOF_STATE {
    KSPIN_LOCK Lock;
    BOOLEAN Initialized;
    BOOLEAN Enabled;
    
    UINT32 EntryCount;
    STORAGE_SPOOF_ENTRY Entries[16];
    
    // PCI config interception for storage controllers
    BOOLEAN PciConfigInterceptEnabled;
    UINT16 TargetVendorId;
    UINT16 TargetDeviceId;
    
    // Statistics
    UINT64 IdentifyIntercepts;
    UINT64 SmartIntercepts;
    UINT64 FirmwareIntercepts;
    UINT64 IoCommandIntercepts;
    UINT64 EptViolations;
    
} STORAGE_SPOOF_STATE, *PSTORAGE_SPOOF_STATE;

extern STORAGE_SPOOF_STATE g_StorageSpoofState;

// Storage API
NTSTATUS StorageSpoofInit(VOID);
VOID StorageSpoofCleanup(VOID);
NTSTATUS StorageSpoofAddEntry(UINT32 profileIndex, PSTORAGE_SPOOF_ENTRY entry);
NTSTATUS StorageSpoofRemoveEntry(UINT32 profileIndex, STORAGE_SPOOF_TYPE type);
BOOLEAN StorageSpoofHandlePciConfigRead(PVCPU vcpu, UINT8 bus, UINT8 device, UINT8 function, UINT8 offset, UINT32* outValue, UINT32 width);
BOOLEAN StorageSpoofHandlePciConfigWrite(PVCPU vcpu, UINT8 bus, UINT8 device, UINT8 function, UINT8 offset, UINT32 value, UINT32 width);
BOOLEAN StorageSpoofHandleIoCommand(PVCPU vcpu, UINT64 gpa, UINT64 qual);
BOOLEAN StorageSpoofHandleEptViolation(PVCPU vcpu, PGUEST_REGS regs, UINT64 gpa, UINT64 qual);
VOID StorageSpoofApplyToProfile(UINT32 profileIndex, PHIC_HARDWARE_PROFILE hwProfile);
VOID StorageSpoofGenerateNvmeIdentify(PVOID buffer, BOOLEAN isController, UINT32 nsid);

// -----------------------------------------------------------------------------

// -----------------------------------------------------------------------------
#define NIC_MAX_REGISTRY_KEYS     32
#define NIC_MAX_MAC_ADDRESSES     8

typedef struct _NIC_REGISTRY_ENTRY {
    CHAR KeyName[128];
    CHAR ValueName[128];
    UINT32 Type;  // REG_SZ, REG_DWORD, REG_BINARY, etc.
    UINT8  Data[256];
    UINT32 DataSize;
    BOOLEAN Active;
} NIC_REGISTRY_ENTRY, *PNIC_REGISTRY_ENTRY;

typedef struct _NIC_SPOOF_ENTRY {
    BOOLEAN Active;
    
    // MAC Addresses
    UINT8  MacAddresses[NIC_MAX_MAC_ADDRESSES][6];
    UINT32 MacCount;
    UINT8  PermanentMac[6];
    UINT8  CurrentMac[6];
    
    // PCI Configuration
    UINT16 VendorId;
    UINT16 DeviceId;
    UINT16 SubVendorId;
    UINT16 SubSystemId;
    UINT8  RevisionId;
    UINT8  ClassCode[3];
    UINT32 Bar[6];
    

    UINT32 RegistryKeyCount;
    NIC_REGISTRY_ENTRY RegistryKeys[NIC_MAX_REGISTRY_KEYS];
    
    // Driver info
    CHAR DriverName[64];
    CHAR DriverVersion[32];
    CHAR DriverDate[32];
    CHAR ProviderName[128];
    
    // NDIS OID interception
    BOOLEAN InterceptOidQuery;
    BOOLEAN InterceptOidSet;
    UINT32 OidMacAddress;           // OID_802_3_CURRENT_ADDRESS
    UINT32 OidPermanentAddress;     // OID_802_3_PERMANENT_ADDRESS
    UINT32 OidLinkSpeed;            // OID_GEN_LINK_SPEED
    UINT32 OidVendorDescription;    // OID_GEN_VENDOR_DESCRIPTION
    UINT32 OidDriverVersion;        // OID_GEN_DRIVER_VERSION
    UINT32 OidHardwareStatus;       // OID_GEN_HARDWARE_STATUS
    UINT32 OidMediaConnectStatus;   // OID_GEN_MEDIA_CONNECT_STATUS
    UINT32 OidMaxFrameSize;         // OID_GEN_MAXIMUM_FRAME_SIZE
    UINT32 OidMaxTotalSize;         // OID_GEN_MAXIMUM_TOTAL_SIZE
    UINT32 OidMacOptions;           // OID_802_3_MAC_OPTIONS
    
    // Statistics
    UINT64 MacIntercepts;
    UINT64 PciConfigIntercepts;
    UINT64 OidQueryIntercepts;
    UINT64 OidSetIntercepts;
    UINT64 RegistryIntercepts;
    
    CHAR Description[128];
    
} NIC_SPOOF_ENTRY, *PNIC_SPOOF_ENTRY;

typedef struct _NIC_SPOOF_STATE {
    KSPIN_LOCK Lock;
    BOOLEAN Initialized;
    BOOLEAN Enabled;
    
    UINT32 EntryCount;
    NIC_SPOOF_ENTRY Entries[8];
    
    // Global NDIS interception
    BOOLEAN NdisInterceptEnabled;
    
    // Statistics
    UINT64 TotalMacIntercepts;
    UINT64 TotalOidIntercepts;
    
} NIC_SPOOF_STATE, *PNIC_SPOOF_STATE;

extern NIC_SPOOF_STATE g_NicSpoofState;

// NIC API
NTSTATUS NicSpoofInit(VOID);
VOID NicSpoofCleanup(VOID);
NTSTATUS NicSpoofAddEntry(UINT32 profileIndex, PNIC_SPOOF_ENTRY entry);
NTSTATUS NicSpoofRemoveEntry(UINT32 profileIndex);
BOOLEAN NicSpoofHandlePciConfigRead(PVCPU vcpu, UINT8 bus, UINT8 device, UINT8 function, UINT8 offset, UINT32* outValue, UINT32 width);
BOOLEAN NicSpoofHandlePciConfigWrite(PVCPU vcpu, UINT8 bus, UINT8 device, UINT8 function, UINT8 offset, UINT32 value, UINT32 width);
BOOLEAN NicSpoofHandleMacRead(PVCPU vcpu, PUINT8 macBuffer, UINT32 bufferSize);
BOOLEAN NicSpoofHandleOidQuery(PVCPU vcpu, UINT32 oid, PVOID buffer, UINT32* bufferSize);
BOOLEAN NicSpoofHandleOidSet(PVCPU vcpu, UINT32 oid, PVOID buffer, UINT32 bufferSize);
BOOLEAN NicSpoofHandleRegistryRead(PVCPU vcpu, PUNICODE_STRING keyName, PUNICODE_STRING valueName, PVOID buffer, UINT32* bufferSize);
VOID NicSpoofApplyToProfile(UINT32 profileIndex, PHIC_HARDWARE_PROFILE hwProfile);

// -----------------------------------------------------------------------------

// -----------------------------------------------------------------------------
#define CPU_MSR_SPOOF_MAX         128

typedef enum _CPU_MSR_DEEP_TYPE {
    CPU_MSR_PLATFORM_INFO       = 0x00000017,  // Platform Information
    CPU_MSR_FEATURE_CONTROL     = 0x0000003A,  // Feature Control
    CPU_MSR_MISC_ENABLE         = 0x000001A0,  // Misc Enable
    CPU_MSR_TSC_AUX             = 0xC0000103,  // TSC Auxiliary
    CPU_MSR_SPEC_CTRL           = 0x00000048,  // Speculation Control
    CPU_MSR_PRED_CMD            = 0x00000049,  // Prediction Command
    CPU_MSR_TSC_DEADLINE        = 0x000006E0,  // TSC Deadline
    CPU_MSR_PKG_CST_CONFIG      = 0x00000E2,   // Package C-State Config
    CPU_MSR_POWER_CTL           = 0x000001FC,  // Power Control
    CPU_MSR_TURBO_RATIO_LIMIT   = 0x000001AD,  // Turbo Ratio Limit
    CPU_MSR_TURBO_RATIO_LIMIT1  = 0x000001AE,  // Turbo Ratio Limit 1
    CPU_MSR_TURBO_RATIO_LIMIT2  = 0x000001AF,  // Turbo Ratio Limit 2
    CPU_MSR_TURBO_ACTIVATION    = 0x0000064C,  // Turbo Activation Ratio
    CPU_MSR_CONFIG_TDP_NOMINAL  = 0x00000648,  // Config TDP Nominal
    CPU_MSR_CONFIG_TDP_LEVEL1   = 0x00000649,  // Config TDP Level 1
    CPU_MSR_CONFIG_TDP_LEVEL2   = 0x0000064A,  // Config TDP Level 2
    CPU_MSR_CONFIG_TDP_CONTROL  = 0x0000064B,  // Config TDP Control
    CPU_MSR_PKG_POWER_LIMIT     = 0x00000610,  // Package Power Limit
    CPU_MSR_PP0_POWER_LIMIT     = 0x00000638,  // PP0 Power Limit
    CPU_MSR_PP1_POWER_LIMIT     = 0x00000640,  // PP1 Power Limit
    CPU_MSR_DRAM_POWER_LIMIT    = 0x00000618,  // DRAM Power Limit
    CPU_MSR_IA32_PERF_STATUS    = 0x00000198,  // Performance Status
    CPU_MSR_IA32_PERF_CTL       = 0x00000199,  // Performance Control
    CPU_MSR_PLATFORM_ID         = 0x00000017,  // Platform ID (alias)
    CPU_MSR_BIOS_SIGN_ID        = 0x0000008B,  // BIOS Sign ID
    CPU_MSR_MCG_CAP             = 0x00000179,  // MCG Capability
    CPU_MSR_MCG_STATUS          = 0x0000017A,  // MCG Status
    CPU_MSR_MCG_CTL             = 0x0000017B,  // MCG Control
    CPU_MSR_VMX_BASIC           = 0x00000480,  // VMX Basic
    CPU_MSR_VMX_PINBASED_CTLS   = 0x00000481,  // VMX Pinbased Controls
    CPU_MSR_VMX_PROCBASED_CTLS  = 0x00000482,  // VMX Procbased Controls
    CPU_MSR_VMX_EXIT_CTLS       = 0x00000483,  // VMX Exit Controls
    CPU_MSR_VMX_ENTRY_CTLS      = 0x00000484,  // VMX Entry Controls
    CPU_MSR_VMX_MISC            = 0x00000485,  // VMX Misc
    CPU_MSR_VMX_CR0_FIXED0      = 0x00000486,  // VMX CR0 Fixed 0
    CPU_MSR_VMX_CR0_FIXED1      = 0x00000487,  // VMX CR0 Fixed 1
    CPU_MSR_VMX_CR4_FIXED0      = 0x00000488,  // VMX CR4 Fixed 0
    CPU_MSR_VMX_CR4_FIXED1      = 0x00000489,  // VMX CR4 Fixed 1
    CPU_MSR_VMX_VMCS_ENUM       = 0x0000048A,  // VMX VMCS Enum
    CPU_MSR_VMX_PROCBASED_CTLS2 = 0x0000048B,  // VMX Procbased Controls 2
    CPU_MSR_VMX_EPT_VPID_CAP    = 0x0000048C,  // VMX EPT/VPID Cap
    CPU_MSR_VMX_TRUE_PINBASED   = 0x0000048D,  // VMX True Pinbased
    CPU_MSR_VMX_TRUE_PROCBASED  = 0x0000048E,  // VMX True Procbased
    CPU_MSR_VMX_TRUE_EXIT       = 0x0000048F,  // VMX True Exit
    CPU_MSR_VMX_TRUE_ENTRY      = 0x00000490,  // VMX True Entry
    CPU_MSR_VMX_VMFUNC          = 0x00000491,  // VMX VM Func
    CPU_MSR_CUSTOM              = 0xFFFFFFFF,
} CPU_MSR_DEEP_TYPE;

typedef struct _CPU_DEEP_SPOOF_ENTRY {
    UINT32 MsrIndex;
    UINT64 SpoofValue;
    UINT64 OriginalValue;
    BOOLEAN InterceptRead;
    BOOLEAN InterceptWrite;
    BOOLEAN Active;
    CPU_MSR_DEEP_TYPE Type;
    CHAR Description[128];
    
    // Validation constraints
    UINT64 MinValidValue;
    UINT64 MaxValidValue;
    UINT64 ValidMask;  // Bits that must match specific pattern
    
} CPU_DEEP_SPOOF_ENTRY, *PCPU_DEEP_SPOOF_ENTRY;

typedef struct _CPU_DEEP_SPOOF_STATE {
    KSPIN_LOCK Lock;
    BOOLEAN Initialized;
    BOOLEAN Enabled;
    
    UINT32 EntryCount;
    CPU_DEEP_SPOOF_ENTRY Entries[CPU_MSR_SPOOF_MAX];
    

    struct {
        // Leaf 0x16 - Processor Frequency Information
        BOOLEAN Leaf16Active;
        UINT16 BaseFrequencyMHz;
        UINT16 MaxFrequencyMHz;
        UINT16 BusFrequencyMHz;
        
        // Leaf 0x17 - Processor SoC Vendor Information
        BOOLEAN Leaf17Active;
        CHAR SocVendor[16];
        CHAR SocType[16];
        UINT16 SocStepping;
        
        // Leaf 0x18 - Deterministic Address Translation Parameters
        BOOLEAN Leaf18Active;
        // ... sub-leaves for cache topology
        
        // Leaf 0x1F - V2 Extended Topology
        BOOLEAN Leaf1FActive;
        
        // Hypervisor leaves (0x40000000+)
        BOOLEAN HypervisorLeavesActive;
        CHAR HypervisorVendor[12];
        UINT32 HypervisorInterface;
        
    } CpuidDeep;
    
    // Statistics
    UINT64 MsrReadIntercepts;
    UINT64 MsrWriteIntercepts;
    UINT64 CpuidIntercepts;
    
} CPU_DEEP_SPOOF_STATE, *PCPU_DEEP_SPOOF_STATE;

extern CPU_DEEP_SPOOF_STATE g_CpuDeepSpoofState;

// CPU Deep API
NTSTATUS CpuDeepSpoofInit(VOID);
VOID CpuDeepSpoofCleanup(VOID);
NTSTATUS CpuDeepSpoofAddEntry(UINT32 profileIndex, PCPU_DEEP_SPOOF_ENTRY entry);
NTSTATUS CpuDeepSpoofRemoveEntry(UINT32 profileIndex, UINT32 msrIndex);
BOOLEAN CpuDeepSpoofHandleMsrRead(PVCPU vcpu, UINT32 msrIndex, UINT64* outValue);
BOOLEAN CpuDeepSpoofHandleMsrWrite(PVCPU vcpu, UINT32 msrIndex, UINT64 value);
VOID CpuDeepSpoofHandleCpuid(PVCPU vcpu, PGUEST_REGS regs);
VOID CpuDeepSpoofApplyToProfile(UINT32 profileIndex, PHIC_HARDWARE_PROFILE hwProfile);
VOID CpuDeepSpoofSetCpuidLeaf16(UINT16 base, UINT16 max, UINT16 bus);
VOID CpuDeepSpoofSetCpuidLeaf17(const CHAR* vendor, const CHAR* type, UINT16 stepping);
VOID CpuDeepSpoofSetHypervisorId(const CHAR* vendor, UINT32 interface);

// -----------------------------------------------------------------------------
// Unified Payload Dispatcher (called from vmexit.c)
// -----------------------------------------------------------------------------
ULONG PayloadDispatchMsrExit(PVCPU vcpu, PGUEST_REGS regs, BOOLEAN isWrite);
ULONG PayloadDispatchCpuidExit(PVCPU vcpu, PGUEST_REGS regs);
ULONG PayloadDispatchEptViolation(PVCPU vcpu, PGUEST_REGS regs, UINT64 gpa, UINT64 qual);
ULONG PayloadDispatchIoExit(PVCPU vcpu, PGUEST_REGS regs, UINT16 port, BOOLEAN isWrite, UINT32 width);
ULONG PayloadDispatchPciConfig(PVCPU vcpu, PGUEST_REGS regs, UINT8 bus, UINT8 device, UINT8 function, UINT8 offset, BOOLEAN isWrite, UINT32 width, UINT32* value);

// -----------------------------------------------------------------------------
// Profile Builders (convenience - create complete high-fidelity profiles)
// -----------------------------------------------------------------------------
NTSTATUS BuildProfile_DellLatitude5420(UINT32* outProfileIndex);
NTSTATUS BuildProfile_ThinkPadX1Carbon9(UINT32* outProfileIndex);
NTSTATUS BuildProfile_MacBookPro16_2021(UINT32* outProfileIndex);
NTSTATUS BuildProfile_CustomWorkstation(UINT32* outProfileIndex);
NTSTATUS BuildProfile_GenericGamingLaptop(UINT32* outProfileIndex);

#if defined(__cplusplus)
}
#endif