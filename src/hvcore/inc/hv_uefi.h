// ============================================================================
// hv_uefi.h — Sprint 21: UEFI/Pre-boot Persistence (DXE Driver)
// Shadow bootstrapping, SMM awareness, Secure Boot emulation
// ============================================================================
#ifndef HV_UEFI_H
#define HV_UEFI_H

#include "core/hvcore_types.h"
#include "hvdef.h"

// ============================================================================
// UEFI-compatible types for kernel mode
// Only define if not already defined by WDK
// ============================================================================
#ifndef EFIAPI
#define EFIAPI
#endif

#ifndef EFI_SUCCESS
#define EFI_SUCCESS 0
#endif

#ifndef EFI_UNSUPPORTED
#define EFI_UNSUPPORTED 3
#endif

#ifndef HV_UEFI_SCALAR_TYPES_DEFINED
#define HV_UEFI_SCALAR_TYPES_DEFINED
typedef WCHAR CHAR16;
typedef PVOID EFI_HANDLE;
typedef ULONG_PTR UINTN;
typedef UINTN EFI_STATUS;
#endif

#ifndef _EFI_GUID_DEFINED
typedef struct _EFI_GUID {
    UINT32  Data1;
    UINT16  Data2;
    UINT16  Data3;
    UINT8   Data4[8];
} EFI_GUID;
#define _EFI_GUID_DEFINED
#endif

#ifndef _EFI_SYSTEM_TABLE_DEFINED
typedef struct _EFI_SYSTEM_TABLE {
    // Simplified for kernel use
    VOID*   Hdr;
    CHAR16* FirmwareVendor;
    UINT32  FirmwareRevision;
    EFI_HANDLE ConsoleInHandle;
    VOID*   ConIn;
    EFI_HANDLE ConsoleOutHandle;
    VOID*   ConOut;
    EFI_HANDLE StandardErrorHandle;
    VOID*   StdErr;
    VOID*   RuntimeServices;
    VOID*   BootServices;
    UINTN   NumberOfTableEntries;
    VOID*   ConfigurationTable;
} EFI_SYSTEM_TABLE;
#define _EFI_SYSTEM_TABLE_DEFINED
#endif

// Use Windows kernel types instead of UEFI typedefs to avoid conflicts
// WDK already defines: EFI_TPL, EFI_HANDLE, EFI_EVENT, EFI_LBA, EFI_STATUS,
// BOOLEAN, INT8, INT16, INT32, INT64, UINT8, UINT16, UINT32, UINT64, CHAR8, CHAR16

// UEFI DXE Driver Integration
typedef enum _HIC_UEFI_PHASE {
    HIC_UEFI_PHASE_SEC       = 0,  // SEC phase
    HIC_UEFI_PHASE_PEI       = 1,  // PEI phase
    HIC_UEFI_PHASE_DXE       = 2,  // DXE phase (target for driver)
    HIC_UEFI_PHASE_BDS       = 3,  // BDS phase
    HIC_UEFI_PHASE_TSL       = 4,  // Transient System Load
    HIC_UEFI_PHASE_RUNTIME   = 5   // Runtime phase
} HIC_UEFI_PHASE;

typedef enum _HIC_DXE_DRIVER_TYPE {
    HIC_DXE_SPOOFING_INIT    = 0,
    HIC_DXE_HV_PRELOAD       = 1,  // Hypervisor pre-load
    HIC_DXE_SECURE_BOOT      = 2,  // Secure Boot handling
    HIC_DXE_SMM_MONITOR      = 3,  // SMM monitoring
    HIC_DXE_COMM_CHANNEL     = 4   // Early comm channel
} HIC_DXE_DRIVER_TYPE;

// DXE Driver Configuration
typedef struct _HIC_DXE_CONFIG {
    BOOLEAN EnableSpoofingInit;
    BOOLEAN EnableHvPreload;
    BOOLEAN EnableSecureBootEmu;
    BOOLEAN EnableSmmMonitor;
    BOOLEAN EnableEarlyComm;
    CHAR    DriverName[64];           // DXE driver name
    CHAR    DriverGuid[64];           // Driver GUID
    UINT64  HvEntryPoint;             // Hypervisor entry point
    UINT64  HvSize;                   // Hypervisor size
    UINT8   SecureBootKey[32];        // Secure Boot key material
    UINT8   CommChannelKey[32];       // Early comm encryption key
} HIC_DXE_CONFIG, *PHIC_DXE_CONFIG;

// SMM (System Management Mode) Awareness
typedef enum _HIC_SMM_EVENT_TYPE {
    HIC_SMM_SMI_ENTRY     = 0,  // SMI entry detected
    HIC_SMM_SMI_EXIT      = 1,  // SMI exit detected
    HIC_SMM_LOCK_ACQUIRE  = 2,  // SMM lock acquired
    HIC_SMM_LOCK_RELEASE  = 3,  // SMM lock released
    HIC_SMM_HV_INTERFERE  = 4   // SMM interfering with HV
} HIC_SMM_EVENT_TYPE;

typedef struct _HIC_SMM_MONITOR_CONFIG {
    BOOLEAN EnableSmiDetection;
    BOOLEAN EnableLockMonitoring;
    BOOLEAN EnableInterferenceMitigation;
    UINT32  SmiThreshold;              // SMI frequency threshold
    UINT64  SmiLatencyBudget;          // Max acceptable SMI latency
    BOOLEAN HookSmiHandler;            // Hook SMI handler (advanced)
} HIC_SMM_MONITOR_CONFIG, *PHIC_SMM_MONITOR_CONFIG;

typedef struct _HIC_SMM_EVENT {
    HIC_SMM_EVENT_TYPE Type;
    UINT64 Timestamp;
    UINT64 SmiLatencyCycles;
    UINT32 SmiSource;
    BOOLEAN HvInterference;
} HIC_SMM_EVENT, *PHIC_SMM_EVENT;

// Secure Boot Emulation / Bypass
typedef enum _HIC_SECURE_BOOT_MODE {
    HIC_SECURE_BOOT_STRICT    = 0,  // Full Secure Boot compliance
    HIC_SECURE_BOOT_EMULATE   = 1,  // Emulate Secure Boot state
    HIC_SECURE_BOOT_BYPASS    = 2,  // Bypass Secure Boot checks
    HIC_SECURE_BOOT_HYBRID    = 3   // Hybrid mode
} HIC_SECURE_BOOT_MODE;

typedef struct _HIC_SECURE_BOOT_CONFIG {
    HIC_SECURE_BOOT_MODE Mode;
    BOOLEAN EmulatePkKekDb;         // Emulate PK/KEK/db variables
    BOOLEAN EmulateSetupMode;       // Emulate Setup Mode
    BOOLEAN HideHvFromMeasurements; // Hide HV from PCR measurements
    UINT8   EmulatedPk[32];         // Emulated Platform Key
    UINT8   EmulatedKek[32];        // Emulated Key Exchange Key
    UINT8   EmulatedDb[64];         // Emulated Signature Database
    BOOLEAN EnableTamperDetection;  // Detect Secure Boot tampering
} HIC_SECURE_BOOT_CONFIG, *PHIC_SECURE_BOOT_CONFIG;

// UEFI Variable Manipulation
typedef struct _HIC_UEFI_VARIABLE {
    CHAR16  Name[256];
    EFI_GUID VendorGuid;
    UINT32  Attributes;
    UINTN   DataSize;
    UINT8   Data[1024];
} HIC_UEFI_VARIABLE, *PHIC_UEFI_VARIABLE;

// DXE Driver Entry Point (called by UEFI)
typedef EFI_STATUS (EFIAPI *HIC_DXE_ENTRY_POINT)(
    IN EFI_HANDLE ImageHandle,
    IN EFI_SYSTEM_TABLE *SystemTable
);

// UEFI Runtime Services Hook
typedef EFI_STATUS (EFIAPI *HIC_UEFI_RUNTIME_HOOK)(
    IN CHAR16 *VariableName,
    IN EFI_GUID *VendorGuid,
    IN UINT32 Attributes,
    IN UINTN DataSize,
    IN VOID *Data
);

// API Functions
NTSTATUS HicUefiInit(const HIC_DXE_CONFIG* config);
VOID HicUefiCleanup(VOID);
NTSTATUS HicUefiRegisterDxeDriver(HIC_DXE_DRIVER_TYPE type, const HIC_DXE_CONFIG* config);
NTSTATUS HicUefiUnregisterDxeDriver(HIC_DXE_DRIVER_TYPE type);
NTSTATUS HicUefiGetPhase(HIC_UEFI_PHASE* outPhase);
NTSTATUS HicUefiSetPhase(HIC_UEFI_PHASE phase);

// SMM Monitor
NTSTATUS HicSmmMonitorInit(const HIC_SMM_MONITOR_CONFIG* config);
VOID HicSmmMonitorCleanup(VOID);
NTSTATUS HicSmmMonitorStart(VOID);
NTSTATUS HicSmmMonitorStop(VOID);
NTSTATUS HicSmmRegisterCallback(VOID (*callback)(const HIC_SMM_EVENT* event));
NTSTATUS HicSmmGetLastEvent(PHIC_SMM_EVENT outEvent);
NTSTATUS HicSmmGetStats(PVOID outStats, UINT32 bufferSize, PUINT32 outSize);

// Secure Boot Emulation
NTSTATUS HicSecureBootInit(const HIC_SECURE_BOOT_CONFIG* config);
VOID HicSecureBootCleanup(VOID);
NTSTATUS HicSecureBootConfigure(const HIC_SECURE_BOOT_CONFIG* config);
NTSTATUS HicSecureBootEmulateVariables(VOID);
NTSTATUS HicSecureBootHideFromMeasurements(VOID);
NTSTATUS HicSecureBootGetStatus(PVOID outStatus, UINT32 bufferSize, PUINT32 outSize);

// UEFI Variable Management
NTSTATUS HicUefiVariableRead(const CHAR16* name, const EFI_GUID* guid, PHIC_UEFI_VARIABLE outVar);
NTSTATUS HicUefiVariableWrite(const HIC_UEFI_VARIABLE* var);
NTSTATUS HicUefiVariableDelete(const CHAR16* name, const EFI_GUID* guid);
NTSTATUS HicUefiVariableEnumerate(PVOID outVars, UINT32 maxVars, PUINT32 outCount);

// Early Communication Channel (Pre-OS)
NTSTATUS HicUefiEarlyCommInit(const UINT8* key, UINT32 keyLen);
VOID HicUefiEarlyCommCleanup(VOID);
NTSTATUS HicUefiEarlyCommSend(const UINT8* data, UINT32 size);
NTSTATUS HicUefiEarlyCommReceive(UINT8* buffer, UINT32 bufferSize, PUINT32 outSize);
NTSTATUS HicUefiEarlyCommEstablishSession(UINT64* outSessionId);

// DXE Driver Build Support
NTSTATUS HicUefiGenerateDxeDriver(const HIC_DXE_CONFIG* config, PVOID outBuffer, UINT32 bufferSize, PUINT32 outSize);
NTSTATUS HicUefiSignDxeDriver(PVOID driverBuffer, UINT32 driverSize, const UINT8* key, UINT32 keyLen);

#endif // HV_UEFI_H