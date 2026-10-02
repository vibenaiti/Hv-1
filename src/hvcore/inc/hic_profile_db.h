// ============================================================================
// hic_profile_db.h — Hardware Profile Database & Mutation Engine
// Sprint 9: Policy Engine Implementation & Profile Intelligence
// ============================================================================
#pragma once
#include "hv_spoofing_payloads.h"
#include "hic_policy_dsl.h"

#if defined(__cplusplus)
extern "C" {
#endif

// -----------------------------------------------------------------------------
// Hardware Profile Database
// -----------------------------------------------------------------------------
#define HIC_PROFILE_DB_MAX_ENTRIES      1024
#define HIC_PROFILE_DB_MAX_VENDORS      64
#define HIC_PROFILE_DB_MAX_MODELS       512

typedef enum _HIC_PROFILE_VENDOR {
    HIC_VENDOR_DELL         = 0,
    HIC_VENDOR_LENOVO       = 1,
    HIC_VENDOR_HP           = 2,
    HIC_VENDOR_APPLE        = 3,
    HIC_VENDOR_ASUS         = 4,
    HIC_VENDOR_ACER         = 5,
    HIC_VENDOR_MSI          = 6,
    HIC_VENDOR_RAZER        = 7,
    HIC_VENDOR_MICROSOFT    = 8,
    HIC_VENDOR_SAMSUNG      = 9,
    HIC_VENDOR_LG           = 10,
    HIC_VENDOR_CUSTOM       = 0xFF,
} HIC_PROFILE_VENDOR;

typedef struct _HIC_PROFILE_SERIAL_PATTERN {
    CHAR Prefix[16];
    CHAR Suffix[16];
    UINT32 MinNumeric;
    UINT32 MaxNumeric;
    UINT32 NumericDigits;
    CHAR Charset[32];  // Valid characters for alphanumeric parts
    BOOLEAN CaseSensitive;
} HIC_PROFILE_SERIAL_PATTERN, *PHIC_PROFILE_SERIAL_PATTERN;

typedef struct _HIC_PROFILE_MAC_PATTERN {
    UINT8  OUI[3];           // Organizationally Unique Identifier (first 3 bytes)
    UINT32 ValidRangeStart;  // For NIC-specific ranges
    UINT32 ValidRangeEnd;
    BOOLEAN LocallyAdministered;  // Bit 1 of first byte
    BOOLEAN Multicast;            // Bit 0 of first byte (should be 0 for unicast)
} HIC_PROFILE_MAC_PATTERN, *PHIC_PROFILE_MAC_PATTERN;

typedef struct _HIC_PROFILE_UUID_PATTERN {
    UINT32 TimeLow;
    UINT16 TimeMid;
    UINT16 TimeHiAndVersion;  // Version in upper 4 bits (4 = random)
    UINT8  ClockSeqHiAndReserved;  // Variant in upper 2 bits (10 = RFC 4122)
    UINT8  ClockSeqLow;
    UINT8  Node[6];  // MAC-based or random
    BOOLEAN UseMacForNode;
} HIC_PROFILE_UUID_PATTERN, *PHIC_PROFILE_UUID_PATTERN;

typedef struct _HIC_HARDWARE_PROFILE_ENTRY {
    // Identity
    UINT32 ProfileId;
    CHAR Name[128];
    CHAR DisplayName[128];
    HIC_PROFILE_VENDOR Vendor;
    CHAR Model[128];
    CHAR FormFactor[32];  // "Laptop", "Desktop", "Workstation", "Server"
    CHAR Year[8];
    
    // SMBIOS Data
    struct {
        CHAR BiosVendor[64];
        CHAR BiosVersion[64];
        CHAR BiosReleaseDate[32];
        CHAR SystemManufacturer[64];
        CHAR SystemProductName[64];
        CHAR SystemVersion[64];
        CHAR SystemSerialNumber[64];
        UINT8  SystemUuid[16];
        CHAR SystemSkuNumber[64];
        CHAR SystemFamily[64];
        CHAR BaseboardManufacturer[64];
        CHAR BaseboardProductName[64];
        CHAR BaseboardVersion[64];
        CHAR BaseboardSerialNumber[64];
        CHAR ChassisManufacturer[64];
        CHAR ChassisSerialNumber[64];
        CHAR ProcessorSocket[64];
        CHAR ProcessorManufacturer[64];
        CHAR ProcessorVersion[64];
        UINT64 ProcessorId;
    } Smbios;
    
    // Storage Data
    struct {
        UINT16 NvmeVendorId;
        UINT16 NvmeSubVendorId;
        CHAR NvmeSerialPattern[128];  // Pattern string for mutation
        CHAR NvmeModelNumber[64];
        CHAR NvmeFirmwareRevision[16];
        UINT16 SataVendorId;
        UINT16 SataDeviceId;
        CHAR SataSerialPattern[128];
        CHAR SataModelNumber[64];
        CHAR SataFirmwareRevision[16];
    } Storage;
    
    // Network Data
    struct {
        UINT16 VendorId;
        UINT16 DeviceId;
        UINT16 SubVendorId;
        UINT16 SubSystemId;
        HIC_PROFILE_MAC_PATTERN MacPattern;
        CHAR DriverName[64];
        CHAR DriverVersion[32];
        CHAR DriverDate[32];
        UINT32 LinkSpeed;
    } Network;
    
    // CPU Data
    struct {
        CHAR BrandString[64];
        UINT32 BaseFrequencyMHz;
        UINT32 MaxFrequencyMHz;
        UINT32 BusFrequencyMHz;
        UINT32 CoreCount;
        UINT32 ThreadCount;
        UINT64 MsrPlatformInfo;
        UINT64 MsrFeatureControl;
        UINT64 MsrTurboRatioLimit;
        UINT64 MsrMiscEnable;
        CHAR SocVendor[16];
        CHAR SocType[16];
        UINT16 SocStepping;
        // CPUID leaves
        UINT32 CpuidLeaf0_Ebx, CpuidLeaf0_Ecx, CpuidLeaf0_Edx;
        UINT32 CpuidLeaf1_Eax, CpuidLeaf1_Ebx, CpuidLeaf1_Ecx, CpuidLeaf1_Edx;
        UINT32 CpuidLeaf7_0_Ebx, CpuidLeaf7_0_Ecx, CpuidLeaf7_0_Edx;
    } Cpu;
    
    // Validation constraints
    struct {
        BOOLEAN RequireValidSmbiosChecksum;
        BOOLEAN RequireValidStorageIdentify;
        BOOLEAN RequireValidMacOui;
        BOOLEAN RequireConsistentCpuTopology;
    } Validation;
    
    // Metadata
    UINT64 CreatedTimestamp;
    UINT64 UpdatedTimestamp;
    UINT32 UsageCount;
    BOOLEAN Verified;  // Tested against real hardware
    UINT32 FidelityScore;  // 0-100
    
} HIC_HARDWARE_PROFILE_ENTRY, *PHIC_HARDWARE_PROFILE_ENTRY;

typedef struct _HIC_PROFILE_DATABASE {
    KSPIN_LOCK Lock;
    BOOLEAN Initialized;
    
    UINT32 EntryCount;
    HIC_HARDWARE_PROFILE_ENTRY Entries[HIC_PROFILE_DB_MAX_ENTRIES];
    
    // Vendor index
    UINT32 VendorCount;
    struct {
        HIC_PROFILE_VENDOR Vendor;
        UINT32 FirstProfileIndex;
        UINT32 ProfileCount;
    } VendorIndex[HIC_PROFILE_DB_MAX_VENDORS];
    
    // Search index (by name hash)
    struct {
        UINT32 Hash;
        UINT32 ProfileIndex;
    } NameIndex[HIC_PROFILE_DB_MAX_ENTRIES];
    UINT32 NameIndexCount;
    
} HIC_PROFILE_DATABASE, *PHIC_PROFILE_DATABASE;

extern HIC_PROFILE_DATABASE g_HicProfileDatabase;

// Database API
NTSTATUS HicProfileDbInit(VOID);
VOID HicProfileDbCleanup(VOID);
NTSTATUS HicProfileDbAddEntry(PHIC_HARDWARE_PROFILE_ENTRY entry);
NTSTATUS HicProfileDbRemoveEntry(UINT32 profileId);
PHIC_HARDWARE_PROFILE_ENTRY HicProfileDbFindById(UINT32 profileId);
PHIC_HARDWARE_PROFILE_ENTRY HicProfileDbFindByName(PCSTR name);
PHIC_HARDWARE_PROFILE_ENTRY HicProfileDbFindByVendorModel(HIC_PROFILE_VENDOR vendor, PCSTR model);
NTSTATUS HicProfileDbEnumerateByVendor(HIC_PROFILE_VENDOR vendor, PHIC_HARDWARE_PROFILE_ENTRY* outEntries, PUINT32 outCount);
NTSTATUS HicProfileDbLoadDefaults(VOID);
NTSTATUS HicProfileDbSaveToFile(PCWSTR filePath);
NTSTATUS HicProfileDbLoadFromFile(PCWSTR filePath);

// -----------------------------------------------------------------------------
// Dynamic Profile Mutation Engine
// -----------------------------------------------------------------------------
#define HIC_PROFILE_MUTATION_MAX_VARIANTS 1000
#define HIC_MUTATION_SEED_BYTES      32

typedef enum _HIC_MUTATION_TYPE {
    HIC_MUTATION_NONE          = 0,
    HIC_MUTATION_SERIAL_NUMBER = 1,
    HIC_MUTATION_UUID          = 2,
    HIC_MUTATION_MAC_ADDRESS   = 3,
    HIC_MUTATION_ASSET_TAG     = 4,
    HIC_MUTATION_FIRMWARE_REV  = 5,
    HIC_MUTATION_ALL           = 0xFF,
} HIC_MUTATION_TYPE;

typedef struct _HIC_PROFILE_MUTATION_CONTEXT {
    HIC_MUTATION_TYPE Type;
    UINT8 Seed[HIC_MUTATION_SEED_BYTES];
    UINT64 Counter;
    
    // Per-field mutation state
    UINT32 SerialVariantIndex;
    UINT32 UuidVariantIndex;
    UINT32 MacVariantIndex;
    
    // Constraints
    BOOLEAN PreserveVendorPrefix;
    BOOLEAN PreserveModelPattern;
    BOOLEAN ValidateChecksums;
    
} HIC_PROFILE_MUTATION_CONTEXT, *PHIC_PROFILE_MUTATION_CONTEXT;

typedef struct _HIC_MUTATED_PROFILE {
    HIC_HARDWARE_PROFILE_ENTRY BaseProfile;
    HIC_PROFILE_MUTATION_CONTEXT MutationCtx;
    UINT32 VariantId;
    UINT64 GeneratedTimestamp;
    
} HIC_MUTATED_PROFILE, *PHIC_MUTATED_PROFILE;

// Mutation API
NTSTATUS HicMutationEngineInit(VOID);
VOID HicMutationEngineCleanup(VOID);
NTSTATUS HicMutationGenerateVariant(
    PHIC_HARDWARE_PROFILE_ENTRY baseProfile,
    HIC_MUTATION_TYPE mutationTypes,
    PHIC_MUTATED_PROFILE outVariant
);
NTSTATUS HicMutationGenerateSerialNumber(
    PHIC_PROFILE_SERIAL_PATTERN pattern,
    UINT8* seed,
    PSTR outSerial,
    UINT32 outSize
);
NTSTATUS HicMutationGenerateUuid(
    PHIC_PROFILE_UUID_PATTERN pattern,
    UINT8* seed,
    UINT8* outUuid
);
NTSTATUS HicMutationGenerateMacAddress(
    PHIC_PROFILE_MAC_PATTERN pattern,
    UINT8* seed,
    UINT8* outMac
);
NTSTATUS HicMutationGenerateFirmwareRevision(
    PCSTR baseRevision,
    UINT8* seed,
    PSTR outRevision,
    UINT32 outSize
);
NTSTATUS HicMutationValidateVariant(PHIC_MUTATED_PROFILE variant, PBOOLEAN outValid, PSTR outIssues, UINT32 issuesSize);

// -----------------------------------------------------------------------------
// Fidelity CI / Compliance Reporting
// -----------------------------------------------------------------------------
typedef struct _HIC_COMPLIANCE_REPORT {
    CHAR ProfileName[128];
    UINT64 Timestamp;
    
    // Per-component compliance
    struct {
        BOOLEAN Compliant;
        CHAR Details[512];
        UINT32 Score;  // 0-100
    } Components[10];
    UINT32 ComponentCount;
    
    // Cross-validation
    BOOLEAN CrossComponentConsistent;
    CHAR ConsistencyDetails[1024];
    
    // Performance impact
    struct {
        UINT64 SmbiosLatencyUs;
        UINT64 StorageLatencyUs;
        UINT64 NetworkLatencyUs;
        UINT64 CpuLatencyUs;
        UINT64 TotalLatencyUs;
        UINT64 JitterUs;
    } Performance;
    
    // Overall
    UINT32 OverallScore;
    UINT32 StealthScore;
    UINT32 PerformanceScore;
    CHAR Summary[1024];
    
} HIC_COMPLIANCE_REPORT, *PHIC_COMPLIANCE_REPORT;

// Compliance API
NTSTATUS HicComplianceRunFullCheck(PHIC_HARDWARE_PROFILE_ENTRY profile, PHIC_COMPLIANCE_REPORT outReport);
NTSTATUS HicComplianceCheckSmbios(PHIC_HARDWARE_PROFILE_ENTRY profile, PHIC_COMPLIANCE_REPORT outReport);
NTSTATUS HicComplianceCheckStorage(PHIC_HARDWARE_PROFILE_ENTRY profile, PHIC_COMPLIANCE_REPORT outReport);
NTSTATUS HicComplianceCheckNetwork(PHIC_HARDWARE_PROFILE_ENTRY profile, PHIC_COMPLIANCE_REPORT outReport);
NTSTATUS HicComplianceCheckCpu(PHIC_HARDWARE_PROFILE_ENTRY profile, PHIC_COMPLIANCE_REPORT outReport);
NTSTATUS HicComplianceGenerateReport(PHIC_COMPLIANCE_REPORT report, PSTR* outJson, PUINT32 outSize);

// -----------------------------------------------------------------------------
// Predefined Profile JSONs (embedded)
// -----------------------------------------------------------------------------
extern const CHAR* HIC_POLICY_JSON_DELL_LATITUDE_5420;
extern const CHAR* HIC_POLICY_JSON_THINKPAD_X1_CARBON_9;
extern const CHAR* HIC_POLICY_JSON_MACBOOK_PRO_16_2021;
extern const CHAR* HIC_POLICY_JSON_GENERIC_GAMING_LAPTOP;
extern const CHAR* HIC_POLICY_JSON_CUSTOM_WORKSTATION;

#if defined(__cplusplus)
}
#endif