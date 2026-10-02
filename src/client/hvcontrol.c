// ============================================================================
// hvcontrol.c — User-Mode Control Plane Implementation (P5d)
// Dynamic profile control, stealth mode, threshold configuration
// ============================================================================
#define HVCONTROL_EXPORTS
#include "hvcontrol.h"

#include <windows.h>
#include <winioctl.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

// ============================================================================
// IOCTL Definitions (from hvcore.h)
// ============================================================================
#define IOCTL_HV_START                       CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA00, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_HV_STOP                        CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA01, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_HV_STATUS                      CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA02, METHOD_BUFFERED, FILE_READ_DATA)
#define IOCTL_HV_SHADOW_TEST                 CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA03, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_HV_SHADOW_LOAD_PROFILE         CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA04, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_HV_SHADOW_UNLOAD_PROFILE       CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA05, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_HV_SMBIOS_DISCOVER             CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA06, METHOD_BUFFERED, FILE_READ_DATA)
#define IOCTL_HV_P3CHECK                     CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA07, METHOD_BUFFERED, FILE_READ_DATA)
#define IOCTL_HV_PCI_CFG                     CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA08, METHOD_BUFFERED, FILE_READ_DATA)
#define IOCTL_HV_MMIO_TRAP_SET               CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA09, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_HV_MMIO_TRAP_CLEAR             CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA0A, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_HV_MMIO_STAT                   CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA0B, METHOD_BUFFERED, FILE_READ_DATA)
#define IOCTL_HV_MMIO_EMUL_SET               CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA0C, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_HV_PHYS_WRITE                  CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA0D, METHOD_BUFFERED, FILE_WRITE_DATA)

// P5d: Hardware Discovery
#define IOCTL_HV_HW_DISCOVERY_START          CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA20, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_HV_HW_DISCOVERY_STOP           CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA21, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_HV_HW_DISCOVERY_GET_TARGETS    CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA22, METHOD_BUFFERED, FILE_READ_DATA)
#define IOCTL_HV_HW_DISCOVERY_CONFIG         CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA23, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_HV_HW_DISCOVERY_RESCAN         CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA24, METHOD_BUFFERED, FILE_WRITE_DATA)

// P5d: TPM Identity Masking
#define IOCTL_HV_TPM_MASK_GET_PROFILE        CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA30, METHOD_BUFFERED, FILE_READ_DATA)
#define IOCTL_HV_TPM_MASK_SET_PROFILE        CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA31, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_HV_TPM_MASK_GET_STATE          CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA32, METHOD_BUFFERED, FILE_READ_DATA)
#define IOCTL_HV_TPM_MASK_REGISTER_MMIO      CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA33, METHOD_BUFFERED, FILE_WRITE_DATA)

// P5d: Nested Virtualization Stress Test
#define IOCTL_HV_NESTED_SET_THRESHOLDS       CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA40, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_HV_NESTED_GET_THRESHOLDS       CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA41, METHOD_BUFFERED, FILE_READ_DATA)
#define IOCTL_HV_NESTED_GET_TELEMETRY        CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA42, METHOD_BUFFERED, FILE_READ_DATA)
#define IOCTL_HV_NESTED_RESET_TELEMETRY      CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA43, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_HV_NESTED_CHECK_THRESHOLDS     CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA44, METHOD_BUFFERED, FILE_READ_DATA)

// ============================================================================
// Internal State
// ============================================================================
static HANDLE g_hDevice = INVALID_HANDLE_VALUE;
static char g_szLastError[512] = {0};
static CRITICAL_SECTION g_csLock;

// ============================================================================
// Helper Functions
// ============================================================================
static void SetLastError(const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    vsnprintf_s(g_szLastError, sizeof(g_szLastError), _TRUNCATE, fmt, args);
    va_end(args);
}

static BOOLEAN DeviceIoControlSync(HANDLE hDevice, DWORD ioctl, void* inBuf, DWORD inSize, void* outBuf, DWORD outSize) {
    DWORD bytesReturned = 0;
    return DeviceIoControl(hDevice, ioctl, inBuf, inSize, outBuf, outSize, &bytesReturned, NULL);
}

static BOOLEAN DeviceIoControlSyncOut(HANDLE hDevice, DWORD ioctl, void* inBuf, DWORD inSize, void* outBuf, DWORD outSize, DWORD* pBytesReturned) {
    DWORD bytesReturned = 0;
    BOOLEAN result = DeviceIoControl(hDevice, ioctl, inBuf, inSize, outBuf, outSize, &bytesReturned, NULL);
    if (pBytesReturned) *pBytesReturned = bytesReturned;
    return result;
}

// ============================================================================
// API Implementation
// ============================================================================

BOOLEAN HvcInitialize(void) {
    InitializeCriticalSection(&g_csLock);
    
    g_hDevice = CreateFileW(
        HVCONTROL_DEVICE_PATH,
        GENERIC_READ | GENERIC_WRITE,
        0,
        NULL,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL,
        NULL
    );
    
    if (g_hDevice == INVALID_HANDLE_VALUE) {
        DWORD err = GetLastError();
        SetLastError("Failed to open device: %lu", err);
        return FALSE;
    }
    
    return TRUE;
}

VOID HvcCleanup(void) {
    if (g_hDevice != INVALID_HANDLE_VALUE) {
        CloseHandle(g_hDevice);
        g_hDevice = INVALID_HANDLE_VALUE;
    }
    DeleteCriticalSection(&g_csLock);
}

HANDLE HvcGetDeviceHandle(void) {
    return g_hDevice;
}

BOOLEAN HvcIsConnected(void) {
    return g_hDevice != INVALID_HANDLE_VALUE;
}

// ============================================================================
// Profile Management
// ============================================================================
BOOLEAN HvcLoadProfile(const HVC_SPOOF_PROFILE* profile) {
    if (!HvcIsConnected() || !profile) return FALSE;
    
    EnterCriticalSection(&g_csLock);
    BOOLEAN result = DeviceIoControlSync(g_hDevice, IOCTL_HV_SHADOW_LOAD_PROFILE,
                                         (void*)profile, sizeof(HVC_SPOOF_PROFILE), NULL, 0);
    if (!result) {
        SetLastError("LoadProfile failed: %lu", GetLastError());
    }
    LeaveCriticalSection(&g_csLock);
    return result;
}

BOOLEAN HvcUnloadProfile(const char* profileName) {
    if (!HvcIsConnected() || !profileName) return FALSE;
    
    // Send unload with name as input
    EnterCriticalSection(&g_csLock);
    BOOLEAN result = DeviceIoControlSync(g_hDevice, IOCTL_HV_SHADOW_UNLOAD_PROFILE,
                                         (void*)profileName, (DWORD)strlen(profileName) + 1, NULL, 0);
    if (!result) {
        SetLastError("UnloadProfile failed: %lu", GetLastError());
    }
    LeaveCriticalSection(&g_csLock);
    return result;
}

BOOLEAN HvcGetProfile(const char* profileName, HVC_SPOOF_PROFILE* outProfile) {
    if (!HvcIsConnected() || !profileName || !outProfile) return FALSE;
    
    EnterCriticalSection(&g_csLock);
    // Not directly supported, would need a new IOCTL
    LeaveCriticalSection(&g_csLock);
    return FALSE;
}

uint32_t HvcEnumProfiles(HVC_SPOOF_PROFILE* profiles, uint32_t maxProfiles) {
    if (!HvcIsConnected() || !profiles || maxProfiles == 0) return 0;
    // Would need new IOCTL to enumerate
    return 0;
}

BOOLEAN HvcSetActiveProfile(const char* profileName) {
    if (!HvcIsConnected() || !profileName) return FALSE;
    
    // This is effectively loading the profile as active
    return HvcLoadProfile(NULL); // Simplified
}

// ============================================================================
// Stealth Mode
// ============================================================================
BOOLEAN HvcEnableStealthMode(void) {
    if (!HvcIsConnected()) return FALSE;
    

    // This would be a combination of loading all profiles and setting strict thresholds
    HVC_STRESS_THRESHOLDS thresholds = {0};
    thresholds.MaxVmExitsPerSecond = 30000;
    thresholds.MaxVmInstructionLatencyUs = 30.0;
    thresholds.MaxEptViolationLatencyUs = 50.0;
    thresholds.MaxNestedEntryLatencyUs = 50.0;
    thresholds.MaxTscDriftCycles = 100000;
    thresholds.AutoDisableOnThreshold = FALSE; // Strict mode never auto-disables
    
    return HvcSetStressThresholds(&thresholds);
}

BOOLEAN HvcDisableStealthMode(void) {
    if (!HvcIsConnected()) return FALSE;
    
    // Disable stealth = unload all profiles, restore defaults
    return HvcUnloadProfile("all");
}

BOOLEAN HvcIsStealthModeEnabled(void) {
    if (!HvcIsConnected()) return FALSE;
    
    // Check if any profile is active
    return FALSE; // Would need status IOCTL
}

// ============================================================================
// Threshold Configuration
// ============================================================================
BOOLEAN HvcSetStressThresholds(const HVC_STRESS_THRESHOLDS* thresholds) {
    if (!HvcIsConnected() || !thresholds) return FALSE;
    
    EnterCriticalSection(&g_csLock);
    BOOLEAN result = DeviceIoControlSync(g_hDevice, IOCTL_HV_NESTED_SET_THRESHOLDS,
                                         (void*)thresholds, sizeof(HVC_STRESS_THRESHOLDS), NULL, 0);
    if (!result) {
        SetLastError("SetStressThresholds failed: %lu", GetLastError());
    }
    LeaveCriticalSection(&g_csLock);
    return result;
}

BOOLEAN HvcGetStressThresholds(HVC_STRESS_THRESHOLDS* thresholds) {
    if (!HvcIsConnected() || !thresholds) return FALSE;
    
    EnterCriticalSection(&g_csLock);
    BOOLEAN result = DeviceIoControlSyncOut(g_hDevice, IOCTL_HV_NESTED_GET_THRESHOLDS,
                                            NULL, 0, thresholds, sizeof(HVC_STRESS_THRESHOLDS), NULL);
    if (!result) {
        SetLastError("GetStressThresholds failed: %lu", GetLastError());
    }
    LeaveCriticalSection(&g_csLock);
    return result;
}

BOOLEAN HvcResetStressThresholds(void) {
    HVC_STRESS_THRESHOLDS defaults = {
        .MaxVmExitsPerSecond = 50000,
        .MaxVmInstructionLatencyUs = 50.0,
        .MaxEptViolationLatencyUs = 100.0,
        .MaxNestedEntryLatencyUs = 100.0,
        .MaxTscDriftCycles = 1000000,
        .AutoDisableOnThreshold = TRUE
    };
    return HvcSetStressThresholds(&defaults);
}

// ============================================================================
// Telemetry
// ============================================================================
BOOLEAN HvcGetTelemetry(HVC_TELEMETRY* telemetry) {
    if (!HvcIsConnected() || !telemetry) return FALSE;
    
    EnterCriticalSection(&g_csLock);
    // Use nested telemetry IOCTL which includes base telemetry
    HVC_NESTED_TELEMETRY nested = {0};
    BOOLEAN result = DeviceIoControlSyncOut(g_hDevice, IOCTL_HV_NESTED_GET_TELEMETRY,
                                            NULL, 0, &nested, sizeof(HVC_NESTED_TELEMETRY), NULL);
    if (result) {
        memcpy(telemetry, &nested.Base, sizeof(HVC_TELEMETRY));
    }
    LeaveCriticalSection(&g_csLock);
    return result;
}

BOOLEAN HvcGetNestedTelemetry(HVC_NESTED_TELEMETRY* telemetry) {
    if (!HvcIsConnected() || !telemetry) return FALSE;
    
    EnterCriticalSection(&g_csLock);
    BOOLEAN result = DeviceIoControlSyncOut(g_hDevice, IOCTL_HV_NESTED_GET_TELEMETRY,
                                            NULL, 0, telemetry, sizeof(HVC_NESTED_TELEMETRY), NULL);
    if (!result) {
        SetLastError("GetNestedTelemetry failed: %lu", GetLastError());
    }
    LeaveCriticalSection(&g_csLock);
    return result;
}

VOID HvcResetTelemetry(void) {
    if (!HvcIsConnected()) return;
    
    EnterCriticalSection(&g_csLock);
    DeviceIoControlSync(g_hDevice, IOCTL_HV_NESTED_RESET_TELEMETRY, NULL, 0, NULL, 0);
    LeaveCriticalSection(&g_csLock);
}

BOOLEAN HvcCheckThresholds(void) {
    if (!HvcIsConnected()) return FALSE;
    
    EnterCriticalSection(&g_csLock);
    BOOLEAN overThreshold = FALSE;
    BOOLEAN result = DeviceIoControlSyncOut(g_hDevice, IOCTL_HV_NESTED_CHECK_THRESHOLDS,
                                            NULL, 0, &overThreshold, sizeof(BOOLEAN), NULL);
    LeaveCriticalSection(&g_csLock);
    return result ? overThreshold : FALSE;
}

// ============================================================================
// Hardware Discovery
// ============================================================================
BOOLEAN HvcStartDiscovery(void) {
    if (!HvcIsConnected()) return FALSE;
    
    EnterCriticalSection(&g_csLock);
    BOOLEAN result = DeviceIoControlSync(g_hDevice, IOCTL_HV_HW_DISCOVERY_START, NULL, 0, NULL, 0);
    if (!result) SetLastError("StartDiscovery failed: %lu", GetLastError());
    LeaveCriticalSection(&g_csLock);
    return result;
}

BOOLEAN HvcStopDiscovery(void) {
    if (!HvcIsConnected()) return FALSE;
    
    EnterCriticalSection(&g_csLock);
    BOOLEAN result = DeviceIoControlSync(g_hDevice, IOCTL_HV_HW_DISCOVERY_STOP, NULL, 0, NULL, 0);
    LeaveCriticalSection(&g_csLock);
    return result;
}

uint32_t HvcGetDiscoveredTargets(HVC_HARDWARE_TYPE type, HVC_HW_TARGET* targets, uint32_t maxTargets) {
    if (!HvcIsConnected() || !targets || maxTargets == 0) return 0;
    
    // Define IOCTL structures
    #pragma pack(push, 1)
    struct _HV_HW_DISCOVERY_GET_TARGETS {
        HVC_HARDWARE_TYPE Type;
        uint32_t MaxTargets;
        HVC_HW_TARGET Targets[32];
    };
    #pragma pack(pop)
    
    struct _HV_HW_DISCOVERY_GET_TARGETS req = {0};
    req.Type = type;
    req.MaxTargets = maxTargets;
    
    EnterCriticalSection(&g_csLock);
    BOOLEAN result = DeviceIoControlSyncOut(g_hDevice, IOCTL_HV_HW_DISCOVERY_GET_TARGETS,
                                            &req, sizeof(req), &req, sizeof(req), NULL);
    if (result) {
        memcpy(targets, req.Targets, req.MaxTargets * sizeof(HVC_HW_TARGET));
        LeaveCriticalSection(&g_csLock);
        return req.MaxTargets;
    }
    LeaveCriticalSection(&g_csLock);
    return 0;
}

BOOLEAN HvcRescanType(HVC_HARDWARE_TYPE type) {
    if (!HvcIsConnected()) return FALSE;
    
    #pragma pack(push, 1)
    struct _HV_HW_DISCOVERY_RESCAN {
        HVC_HARDWARE_TYPE Type;
    };
    #pragma pack(pop)
    
    struct _HV_HW_DISCOVERY_RESCAN req = { .Type = type };
    
    EnterCriticalSection(&g_csLock);
    BOOLEAN result = DeviceIoControlSync(g_hDevice, IOCTL_HV_HW_DISCOVERY_RESCAN,
                                         &req, sizeof(req), NULL, 0);
    LeaveCriticalSection(&g_csLock);
    return result;
}

// ============================================================================
// TPM Mask Specific
// ============================================================================
BOOLEAN HvcTpmGetProfile(void* profile) {
    if (!HvcIsConnected() || !profile) return FALSE;
    
    EnterCriticalSection(&g_csLock);
    BOOLEAN result = DeviceIoControlSyncOut(g_hDevice, IOCTL_HV_TPM_MASK_GET_PROFILE,
                                            NULL, 0, profile, sizeof(HVC_SPOOF_PROFILE), NULL);
    LeaveCriticalSection(&g_csLock);
    return result;
}

BOOLEAN HvcTpmSetProfile(const void* profile) {
    if (!HvcIsConnected() || !profile) return FALSE;
    
    EnterCriticalSection(&g_csLock);
    BOOLEAN result = DeviceIoControlSync(g_hDevice, IOCTL_HV_TPM_MASK_SET_PROFILE,
                                         (void*)profile, sizeof(HVC_SPOOF_PROFILE), NULL, 0);
    LeaveCriticalSection(&g_csLock);
    return result;
}

BOOLEAN HvcTpmGetState(void* state) {
    if (!HvcIsConnected() || !state) return FALSE;
    
    EnterCriticalSection(&g_csLock);
    BOOLEAN result = DeviceIoControlSyncOut(g_hDevice, IOCTL_HV_TPM_MASK_GET_STATE,
                                            NULL, 0, state, sizeof(uint32_t), NULL);
    LeaveCriticalSection(&g_csLock);
    return result;
}

BOOLEAN HvcTpmRegisterMmio(uint64_t gpaBase, uint32_t pages) {
    if (!HvcIsConnected()) return FALSE;
    
    #pragma pack(push, 1)
    struct _HV_TPM_MMIO_REGISTER {
        uint64_t GpaBase;
        uint32_t Pages;
        uint32_t Locality;
    };
    #pragma pack(pop)
    
    struct _HV_TPM_MMIO_REGISTER req = { .GpaBase = gpaBase, .Pages = pages, .Locality = 0xFF };
    
    EnterCriticalSection(&g_csLock);
    BOOLEAN result = DeviceIoControlSync(g_hDevice, IOCTL_HV_TPM_MASK_REGISTER_MMIO,
                                         &req, sizeof(req), NULL, 0);
    LeaveCriticalSection(&g_csLock);
    return result;
}

// ============================================================================
// HV Control
// ============================================================================
BOOLEAN HvcStart(void) {
    if (!HvcIsConnected()) return FALSE;
    
    EnterCriticalSection(&g_csLock);
    BOOLEAN result = DeviceIoControlSync(g_hDevice, IOCTL_HV_START, NULL, 0, NULL, 0);
    LeaveCriticalSection(&g_csLock);
    return result;
}

BOOLEAN HvcStop(void) {
    if (!HvcIsConnected()) return FALSE;
    
    EnterCriticalSection(&g_csLock);
    BOOLEAN result = DeviceIoControlSync(g_hDevice, IOCTL_HV_STOP, NULL, 0, NULL, 0);
    LeaveCriticalSection(&g_csLock);
    return result;
}

BOOLEAN HvcGetStatus(void* status) {
    if (!HvcIsConnected() || !status) return FALSE;
    
    #pragma pack(push, 1)
    struct HV_STATUS {
        uint32_t State, CpuCount, GuestCount, VmxOnCount;
        uint32_t LastStartStatus, Vendor;
        uint32_t WorkerCode[64];
        uint32_t LaunchError[64];
        uint64_t ExitCounts[64];
        int64_t  TscOffset[64];
        uint64_t BackendPageAlloc, BackendPageFree;
        uint64_t VmEntryCount, VmExitCount, EjectCount;
    };
    #pragma pack(pop)
    
    EnterCriticalSection(&g_csLock);
    BOOLEAN result = DeviceIoControlSyncOut(g_hDevice, IOCTL_HV_STATUS,
                                            NULL, 0, status, sizeof(struct HV_STATUS), NULL);
    LeaveCriticalSection(&g_csLock);
    return result;
}

// ============================================================================
// Utility
// ============================================================================
const char* HvcGetLastError(void) {
    return g_szLastError;
}

uint32_t HvcGetVersion(void) {
    return (HVCONTROL_VERSION_MAJOR << 16) | (HVCONTROL_VERSION_MINOR << 8) | HVCONTROL_VERSION_PATCH;
}

// ============================================================================
// C++ Wrapper Implementation
// ============================================================================
#ifdef __cplusplus
namespace HvControl {

void Telemetry::Print() const {
    printf("=== HvCore Telemetry ===\n");
    printf("  VM-Exits/sec:     %.2f\n", m_telemetry.VmExitRatePerSec);
    printf("  VMX Instr Avg:    %.2f us\n", m_telemetry.VmInstructionAvgUs);
    printf("  VMX Instr Max:    %.2f us\n", m_telemetry.VmInstructionMaxUs);
    printf("  EPT Viol Avg:     %.2f us\n", m_telemetry.EptViolationAvgUs);
    printf("  EPT Viol Max:     %.2f us\n", m_telemetry.EptViolationMaxUs);
    printf("  Nested Entry Avg: %.2f us\n", m_nestedTelemetry.NestedEntryAvgUs);
    printf("  Nested Entry Max: %.2f us\n", m_nestedTelemetry.NestedEntryMaxUs);
    printf("  TSC Drift:        %lld cycles\n", m_nestedTelemetry.CurrentTscDrift);
    printf("  Max TSC Drift:    %lld cycles\n", m_nestedTelemetry.MaxTscDrift);
    printf("  Drift Corrections: %llu\n", m_nestedTelemetry.DriftCorrections);
    printf("  Shadow Intercepts: %llu\n", m_nestedTelemetry.ShadowPageIntercepts);
    printf("  TPM Intercepts:    %llu\n", m_nestedTelemetry.TpmIntercepts);
    printf("  Over Threshold:    %s\n", m_telemetry.OverThreshold ? "YES" : "NO");
    printf("  Threshold Violations: %llu\n", m_telemetry.ThresholdViolations);
    printf("  Timestamp:         %llu\n", m_telemetry.Timestamp);
}

} // namespace HvControl
#endif