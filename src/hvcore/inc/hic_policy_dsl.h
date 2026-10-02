// ============================================================================


// ============================================================================
#pragma once
#include "hv_types.h"
#include "hic_threat_types.h"
#include "hv_mission.h"
#include "hardware_identity.h"
#include "hv_spoofing_payloads.h"

typedef struct _HIC_POLICY_THREAT_STATE {
    HIC_THREAT_LEVEL Level;
} HIC_POLICY_THREAT_STATE, *PHIC_POLICY_THREAT_STATE;

typedef VOID (*HIC_POLICY_THREAT_CHANGED_CALLBACK)(
    HIC_THREAT_LEVEL NewLevel,
    PVOID Context
);

#if defined(__cplusplus)
extern "C" {
#endif

// -----------------------------------------------------------------------------
// Policy DSL Structures (matching JSON/YAML schema)
// -----------------------------------------------------------------------------
#define HIC_POLICY_MAX_NAME         128
#define HIC_POLICY_MAX_DESC         512
#define HIC_POLICY_MAX_TARGETS      32
#define HIC_POLICY_MAX_RULES        64
#define HIC_POLICY_MAX_PROFILES     16

typedef enum _HIC_POLICY_STEALTH_LEVEL {
    HIC_POLICY_STEALTH_MINIMAL   = 0,
    HIC_POLICY_STEALTH_BALANCED  = 1,
    HIC_POLICY_STEALTH_HIGH      = 2,
    HIC_POLICY_STEALTH_EXTREME   = 3,
} HIC_POLICY_STEALTH_LEVEL;

typedef enum _HIC_POLICY_TARGET_TYPE {
    HIC_POLICY_TARGET_SMBIOS        = 0,
    HIC_POLICY_TARGET_STORAGE_NVME  = 1,
    HIC_POLICY_TARGET_STORAGE_SATA  = 2,
    HIC_POLICY_TARGET_NETWORK_NIC   = 3,
    HIC_POLICY_TARGET_CPU_MSR       = 4,
    HIC_POLICY_TARGET_CPU_CPUID     = 5,
    HIC_POLICY_TARGET_PCI_CONFIG    = 6,
    HIC_POLICY_TARGET_ACPI          = 7,
    HIC_POLICY_TARGET_TPM           = 8,
    HIC_POLICY_TARGET_UEFI_VAR      = 9,
} HIC_POLICY_TARGET_TYPE;

typedef enum _HIC_POLICY_ACTION_TYPE {
    HIC_POLICY_ACTION_SPOOF         = 0,
    HIC_POLICY_ACTION_HIDE          = 1,  // Hide structure
    HIC_POLICY_ACTION_REDIRECT      = 2,  // Redirect I/O
    HIC_POLICY_ACTION_EMULATE       = 3,  // Emulate device
    HIC_POLICY_ACTION_BLOCK         = 4,  // Block access
    HIC_POLICY_ACTION_ALERT         = 5,  // Generate alert
    HIC_POLICY_ACTION_ROLLBACK      = 6,  // Emergency rollback
    HIC_POLICY_ACTION_SWITCH_PROFILE = 7, // Switch to different profile
} HIC_POLICY_ACTION_TYPE;

typedef enum _HIC_POLICY_CONDITION_TYPE {
    HIC_POLICY_COND_THREAT_LEVEL    = 0,  // Threat level >= value
    HIC_POLICY_COND_PROCESS_NAME    = 1,  // Process name matches
    HIC_POLICY_COND_DRIVER_LOADED   = 2,  // Driver loaded
    HIC_POLICY_COND_LATENCY_EXCEED  = 3,  // Latency exceeds threshold
    HIC_POLICY_COND_JITTER_EXCEED   = 4,  // Jitter exceeds threshold
    HIC_POLICY_COND_TIME_WINDOW     = 5,  // Time of day window
    HIC_POLICY_COND_CPU_USAGE       = 6,  // CPU usage threshold
    HIC_POLICY_COND_MEMORY_PRESSURE = 7,  // Memory pressure
    HIC_POLICY_COND_CUSTOM          = 8,  // Custom callback
} HIC_POLICY_CONDITION_TYPE;

typedef struct _HIC_POLICY_TARGET {
    HIC_POLICY_TARGET_TYPE Type;
    BOOLEAN Enabled;
    CHAR Name[HIC_POLICY_MAX_NAME];
    CHAR Description[HIC_POLICY_MAX_DESC];
    
    // Target-specific configuration (union-like via void*)
    PVOID Config;  // Points to target-specific struct
    UINT32 ConfigSize;
    
    // Priority (higher = applied first)
    UINT32 Priority;
    
} HIC_POLICY_TARGET, *PHIC_POLICY_TARGET;

// Target-specific configs
typedef struct _HIC_POLICY_SMBIOS_CONFIG {
    CHAR Vendor[64];
    CHAR ProductName[64];
    CHAR Version[64];
    CHAR SerialNumber[64];
    UINT8 Uuid[16];
    CHAR SKUNumber[64];
    CHAR Family[64];
    CHAR BaseboardManufacturer[64];
    CHAR BaseboardProduct[64];
    CHAR BaseboardVersion[64];
    CHAR BaseboardSerial[64];
    CHAR ChassisManufacturer[64];
    CHAR ChassisSerial[64];
    CHAR ProcessorSocket[64];
    CHAR ProcessorManufacturer[64];
    CHAR ProcessorVersion[64];
    UINT64 ProcessorId;
} HIC_POLICY_SMBIOS_CONFIG, *PHIC_POLICY_SMBIOS_CONFIG;

typedef struct _HIC_POLICY_STORAGE_CONFIG {
    // NVMe
    UINT16 Vid;
    UINT16 Ssvid;
    CHAR SerialNumber[20];
    CHAR ModelNumber[40];
    CHAR FirmwareRevision[8];
    // SATA
    CHAR SataSerialNumber[20];
    CHAR SataModelNumber[40];
    CHAR SataFirmwareRevision[8];
    // Common
    BOOLEAN SpoofSmartData;
    BOOLEAN SpoofFirmwareSlots;
} HIC_POLICY_STORAGE_CONFIG, *PHIC_POLICY_STORAGE_CONFIG;

typedef struct _HIC_POLICY_NETWORK_CONFIG {
    UINT8 MacAddress[6];
    UINT8 PermanentMac[6];
    UINT16 VendorId;
    UINT16 DeviceId;
    UINT16 SubVendorId;
    UINT16 SubSystemId;
    CHAR DriverName[64];
    CHAR DriverVersion[32];
    UINT32 LinkSpeed;  // bps
} HIC_POLICY_NETWORK_CONFIG, *PHIC_POLICY_NETWORK_CONFIG;

typedef struct _HIC_POLICY_CPU_MSR_CONFIG {
    UINT32 MsrIndex;
    UINT64 Value;
    UINT64 Mask;
    BOOLEAN InterceptRead;
    BOOLEAN InterceptWrite;
} HIC_POLICY_CPU_MSR_CONFIG, *PHIC_POLICY_CPU_MSR_CONFIG;

typedef struct _HIC_POLICY_CPU_CPUID_CONFIG {
    UINT32 Leaf;
    UINT32 SubLeaf;
    UINT32 Eax, Ebx, Ecx, Edx;
    BOOLEAN Override;
} HIC_POLICY_CPU_CPUID_CONFIG, *PHIC_POLICY_CPU_CPUID_CONFIG;

typedef struct _HIC_POLICY_CONDITION {
    HIC_POLICY_CONDITION_TYPE Type;
    BOOLEAN Enabled;
    CHAR Name[HIC_POLICY_MAX_NAME];
    
    // Condition parameters
    union {
        struct { HIC_THREAT_LEVEL Level; } ThreatLevel;
        struct { CHAR ProcessName[256]; BOOLEAN CaseSensitive; } ProcessName;
        struct { CHAR DriverName[256]; } DriverLoaded;
        struct { UINT64 ThresholdUs; } LatencyExceed;
        struct { DOUBLE ThresholdRatio; } JitterExceed;
        struct { UINT32 StartHour, EndHour; } TimeWindow;
        struct { UINT32 ThresholdPercent; } CpuUsage;
        struct { UINT32 ThresholdPercent; } MemoryPressure;
        struct { PVOID Callback; PVOID Context; } Custom;
    } Params;
    
} HIC_POLICY_CONDITION, *PHIC_POLICY_CONDITION;

typedef struct _HIC_POLICY_RULE {
    CHAR Name[HIC_POLICY_MAX_NAME];
    CHAR Description[HIC_POLICY_MAX_DESC];
    BOOLEAN Enabled;
    
    // Conditions (ALL must match - AND logic)
    UINT32 ConditionCount;
    HIC_POLICY_CONDITION Conditions[HIC_POLICY_MAX_RULES];
    
    // Actions (executed in order)
    UINT32 ActionCount;
    struct {
        HIC_POLICY_ACTION_TYPE Type;
        UINT32 TargetIndex;  // Index into policy's Targets array
        PVOID Params;        // Action-specific params
        UINT32 ParamsSize;
    } Actions[HIC_POLICY_MAX_RULES];
    
    // Rule priority (higher = evaluated first)
    UINT32 Priority;
    
    // One-shot: disable rule after first trigger
    BOOLEAN OneShot;
    
} HIC_POLICY_RULE, *PHIC_POLICY_RULE;

typedef struct _HIC_POLICY_DOCUMENT {
    CHAR Name[HIC_POLICY_MAX_NAME];
    CHAR Version[32];
    CHAR Description[HIC_POLICY_MAX_DESC];
    CHAR Author[128];
    UINT64 CreatedTimestamp;
    UINT64 ModifiedTimestamp;
    
    // Target hardware profile
    CHAR TargetHardwareProfile[HIC_POLICY_MAX_NAME];  // e.g., "Dell Latitude 5420"
    HIC_POLICY_STEALTH_LEVEL DefaultStealthLevel;
    

    UINT32 TargetCount;
    HIC_POLICY_TARGET Targets[HIC_POLICY_MAX_TARGETS];
    
    // Rules (when to apply/change)
    UINT32 RuleCount;
    HIC_POLICY_RULE Rules[HIC_POLICY_MAX_RULES];
    
    // Global settings
    BOOLEAN AutoApplyOnLoad;
    BOOLEAN AutoMitigationEnabled;
    UINT32 MitigationCheckIntervalMs;
    
    // Validation
    UINT64 Checksum;  // CRC64 of document
    
} HIC_POLICY_DOCUMENT, *PHIC_POLICY_DOCUMENT;

// -----------------------------------------------------------------------------
// Policy Engine v2 API
// -----------------------------------------------------------------------------
typedef struct _HIC_POLICY_ENGINE HIC_POLICY_ENGINE, *PHIC_POLICY_ENGINE;

// Lifecycle
NTSTATUS HicPolicyEngineCreate(PHIC_POLICY_ENGINE* outEngine);
VOID HicPolicyEngineDestroy(PHIC_POLICY_ENGINE engine);

// Loading
NTSTATUS HicPolicyEngineLoadFromJson(PHIC_POLICY_ENGINE engine, PCSTR jsonText);
NTSTATUS HicPolicyEngineLoadFromYaml(PHIC_POLICY_ENGINE engine, PCSTR yamlText);
NTSTATUS HicPolicyEngineLoadFromFile(PHIC_POLICY_ENGINE engine, PCWSTR filePath);
NTSTATUS HicPolicyEngineSaveToJson(PHIC_POLICY_ENGINE engine, PSTR* outJsonText, PUINT32 outSize);
NTSTATUS HicPolicyEngineSaveToFile(PHIC_POLICY_ENGINE engine, PCWSTR filePath);

// Validation
NTSTATUS HicPolicyEngineValidate(PHIC_POLICY_ENGINE engine, PSTR* outErrors, PUINT32 outErrorCount);

// Execution
NTSTATUS HicPolicyEngineApply(PHIC_POLICY_ENGINE engine, PVOID missionManagerContext);
NTSTATUS HicPolicyEngineEvaluateRules(PHIC_POLICY_ENGINE engine, PHIC_POLICY_THREAT_STATE assessment);
NTSTATUS HicPolicyEngineGenerateMissions(PHIC_POLICY_ENGINE engine, PHIC_MISSION_REQUEST* outMissions, PUINT32 outCount);

// Profile generation
NTSTATUS HicPolicyEngineGenerateProfile(PHIC_POLICY_ENGINE engine, UINT32 profileIndex, PHIC_HARDWARE_PROFILE outProfile);

// Introspection
NTSTATUS HicPolicyEngineGetDocument(PHIC_POLICY_ENGINE engine, PHIC_POLICY_DOCUMENT* outDoc);
UINT32 HicPolicyEngineGetTargetCount(PHIC_POLICY_ENGINE engine);
UINT32 HicPolicyEngineGetRuleCount(PHIC_POLICY_ENGINE engine);
NTSTATUS HicPolicyEngineGetTarget(PHIC_POLICY_ENGINE engine, UINT32 index, PHIC_POLICY_TARGET* outTarget);
NTSTATUS HicPolicyEngineGetRule(PHIC_POLICY_ENGINE engine, UINT32 index, PHIC_POLICY_RULE* outRule);

// Utility
NTSTATUS HicPolicyEngineCreateDefaultPolicy(PHIC_POLICY_ENGINE engine, PCSTR targetProfile);
NTSTATUS HicPolicyEngineClone(PHIC_POLICY_ENGINE src, PHIC_POLICY_ENGINE* outDst);

// -----------------------------------------------------------------------------
// Predefined Hardware Profiles (JSON embedded)
// -----------------------------------------------------------------------------
extern const CHAR* HIC_POLICY_JSON_DELL_LATITUDE_5420;
extern const CHAR* HIC_POLICY_JSON_THINKPAD_X1_CARBON_9;
extern const CHAR* HIC_POLICY_JSON_MACBOOK_PRO_16_2021;
extern const CHAR* HIC_POLICY_JSON_GENERIC_GAMING_LAPTOP;
extern const CHAR* HIC_POLICY_JSON_CUSTOM_WORKSTATION;

// -----------------------------------------------------------------------------
// Validation / Fidelity Testing
// -----------------------------------------------------------------------------
typedef struct _HIC_FIDELITY_REPORT {
    CHAR TargetProfile[HIC_POLICY_MAX_NAME];
    UINT64 Timestamp;
    
    // Per-component validation
    struct {
        BOOLEAN SmbiosValid;
        CHAR SmbiosIssues[1024];
        
        BOOLEAN StorageValid;
        CHAR StorageIssues[1024];
        
        BOOLEAN NetworkValid;
        CHAR NetworkIssues[1024];
        
        BOOLEAN CpuValid;
        CHAR CpuIssues[1024];
        
        BOOLEAN AcpiValid;
        CHAR AcpiIssues[1024];
    } Components;
    
    // Cross-component consistency
    BOOLEAN CrossComponentConsistent;
    CHAR ConsistencyIssues[2048];
    
    // Latency impact
    struct {
        UINT64 SmbiosLatencyUs;
        UINT64 StorageLatencyUs;
        UINT64 NetworkLatencyUs;
        UINT64 CpuLatencyUs;
        UINT64 TotalLatencyUs;
        UINT64 MaxJitterUs;
    } Latency;
    
    // Overall score (0-100)
    UINT32 FidelityScore;
    UINT32 StealthScore;
    UINT32 PerformanceScore;
    
} HIC_FIDELITY_REPORT, *PHIC_FIDELITY_REPORT;

NTSTATUS HicFidelityValidateProfile(PHIC_HARDWARE_PROFILE profile, PHIC_FIDELITY_REPORT outReport);
NTSTATUS HicFidelityCompareWithDatabase(PHIC_HARDWARE_PROFILE profile, PCSTR databasePath, PHIC_FIDELITY_REPORT outReport);
NTSTATUS HicFidelityRunGhostTest(PHIC_HARDWARE_PROFILE profile, PHIC_FIDELITY_REPORT outReport);

#if defined(__cplusplus)
}
#endif

// ============================================================================
// JSON Schema (for reference)
// ============================================================================
/*
{
  "$schema": "http://json-schema.org/draft-07/schema#",
  "title": "HicPolicy Document",
  "type": "object",
  "required": ["name", "version", "targetHardwareProfile", "targets", "rules"],
  "properties": {
    "name": { "type": "string", "maxLength": 128 },
    "version": { "type": "string", "maxLength": 32 },
    "description": { "type": "string", "maxLength": 512 },
    "author": { "type": "string", "maxLength": 128 },
    "targetHardwareProfile": { "type": "string", "maxLength": 128 },
    "defaultStealthLevel": { "type": "integer", "enum": [0,1,2,3] },
    "autoApplyOnLoad": { "type": "boolean" },
    "autoMitigationEnabled": { "type": "boolean" },
    "mitigationCheckIntervalMs": { "type": "integer", "minimum": 1000 },
    "targets": {
      "type": "array",
      "maxItems": 32,
      "items": {
        "type": "object",
        "required": ["type", "name", "enabled", "priority"],
        "properties": {
          "type": { "type": "integer", "enum": [0,1,2,3,4,5,6,7,8,9] },
          "name": { "type": "string", "maxLength": 128 },
          "description": { "type": "string", "maxLength": 512 },
          "enabled": { "type": "boolean" },
          "priority": { "type": "integer" },
          "config": { "type": "object" }
        }
      }
    },
    "rules": {
      "type": "array",
      "maxItems": 64,
      "items": {
        "type": "object",
        "required": ["name", "enabled", "conditions", "actions", "priority"],
        "properties": {
          "name": { "type": "string", "maxLength": 128 },
          "description": { "type": "string", "maxLength": 512 },
          "enabled": { "type": "boolean" },
          "priority": { "type": "integer" },
          "oneShot": { "type": "boolean" },
          "conditions": {
            "type": "array",
            "items": {
              "type": "object",
              "required": ["type", "enabled"],
              "properties": {
                "type": { "type": "integer", "enum": [0,1,2,3,4,5,6,7,8] },
                "enabled": { "type": "boolean" },
                "params": { "type": "object" }
              }
            }
          },
          "actions": {
            "type": "array",
            "items": {
              "type": "object",
              "required": ["type", "targetIndex"],
              "properties": {
                "type": { "type": "integer", "enum": [0,1,2,3,4,5,6,7] },
                "targetIndex": { "type": "integer" },
                "params": { "type": "object" }
              }
            }
          }
        }
      }
    }
  }
}
*/