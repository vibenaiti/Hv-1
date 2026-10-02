// ============================================================================
// hvcontrol.h — User-Mode Control Plane Library for HvCore (P5d)
// Dynamic profile control, stealth mode, threshold configuration
// ============================================================================
#pragma once

#ifdef HVCONTROL_EXPORTS
#define HVCONTROL_API __declspec(dllexport)
#else
#define HVCONTROL_API __declspec(dllimport)
#endif

#include <windows.h>
#include <stdint.h>

// ============================================================================
// Version & Constants
// ============================================================================
#define HVCONTROL_VERSION_MAJOR 1
#define HVCONTROL_VERSION_MINOR 0
#define HVCONTROL_VERSION_PATCH 0

#define HVCONTROL_MAX_PROFILE_NAME 64
#define HVCONTROL_MAX_PROFILES 32
#define HVCONTROL_DEVICE_PATH L"\\\\.\\HvCoreCtl"

// ============================================================================

// ============================================================================
typedef enum _HVC_HARDWARE_TYPE {
    HVC_HW_MAC_ADDRESS     = 0,  // Network adapter MAC
    HVC_HW_PCI_CONFIG      = 1,  // PCI Vendor/Device ID
    HVC_HW_SMBIOS_TABLE    = 2,  // SMBIOS UUID/Serial
    HVC_HW_ACPI_TABLE      = 3,  // ACPI tables
    HVC_HW_DISK_SERIAL     = 4,  // Disk/Volume serial
    HVC_HW_TPM_DEVICE      = 5,  // TPM 2.0 device
    HVC_HW_MAX             = 6
} HVC_HARDWARE_TYPE;

// ============================================================================

// ============================================================================
typedef struct _HVC_SPOOF_PROFILE {
    char Name[HVCONTROL_MAX_PROFILE_NAME];
    BOOLEAN Enabled;
    

    struct {
        BOOLEAN Enable;
        uint8_t Address[6];
        uint8_t OriginalAddress[6]; // Original (for restore)
    } Mac;
    

    struct {
        BOOLEAN Enable;
        uint16_t VendorId;
        uint16_t DeviceId;
        uint16_t SubVendorId;
        uint16_t SubDeviceId;
        uint8_t RevisionId;
        uint32_t ClassCode;
    } Pci;
    

    struct {
        BOOLEAN Enable;
        uint8_t SystemUuid[16];
        char BaseboardSerial[64];
        char ChassisSerial[64];
        char BiosVersion[64];
        char ProcessorId[64];
    } Smbios;
    

    struct {
        BOOLEAN Enable;
        char DiskSerial[32];
        char VolumeSerial[32];
    } Disk;
    

    struct {
        BOOLEAN Enable;
        uint16_t VendorId;
        uint16_t DeviceId;
        uint8_t RevisionId;
        uint32_t ManufacturerId;
        char VendorString[16];
        uint64_t FirmwareVersion1;
        uint64_t FirmwareVersion2;
        uint32_t TpmType;
        BOOLEAN MaskEndorsementHierarchy;
        BOOLEAN MaskPlatformHierarchy;
    } Tpm;
    
} HVC_SPOOF_PROFILE, *PHVC_SPOOF_PROFILE;

// ============================================================================
// Telemetry Structures
// ============================================================================
typedef struct _HVC_TELEMETRY {
    // VM-Exit rates
    uint64_t VmExitCount;
    uint64_t VmExitRatePerSec;
    
    // VMX Instruction emulation
    uint64_t VmInstructionCount;
    double VmInstructionAvgUs;
    double VmInstructionMaxUs;
    double VmInstructionMinUs;
    
    // EPT Violation handling
    uint64_t EptViolationCount;
    double EptViolationAvgUs;
    double EptViolationMaxUs;
    uint64_t EptSyncOperations;
    uint64_t EptSyncFailures;
    uint64_t EptRecursionBlocks;
    
    // Nested VM Entry/Exit
    uint64_t NestedEntryCount;
    double NestedEntryAvgUs;
    double NestedEntryMaxUs;
    uint64_t NestedExitCount;
    double NestedExitAvgUs;
    double NestedExitMaxUs;
    
    // TSC Drift
    int64_t CurrentTscDrift;
    int64_t MaxTscDrift;
    uint64_t DriftCorrections;
    double LongTermExitAvgUs;
    
    // Intercepts
    uint64_t ShadowPageIntercepts;
    double ShadowPageAvgUs;
    uint64_t TpmIntercepts;
    double TpmAvgUs;
    
    // System health
    BOOLEAN OverThreshold;
    uint64_t ThresholdViolations;
    uint64_t Timestamp;
    
} HVC_TELEMETRY, *PHVC_TELEMETRY;

// ============================================================================
// Stress Thresholds
// ============================================================================
typedef struct _HVC_STRESS_THRESHOLDS {
    uint64_t MaxVmExitsPerSecond;
    double MaxVmInstructionLatencyUs;
    double MaxEptViolationLatencyUs;
    double MaxNestedEntryLatencyUs;
    int64_t MaxTscDriftCycles;
    BOOLEAN AutoDisableOnThreshold;
} HVC_STRESS_THRESHOLDS, *PHVC_STRESS_THRESHOLDS;

// ============================================================================
// Hardware Discovery Target
// ============================================================================
typedef struct _HVC_HW_TARGET {
    uint64_t Gpa;
    uint32_t PageCount;
    HVC_HARDWARE_TYPE Type;
    uint8_t SpoofData[64];
    uint32_t SpoofDataLen;
    uint64_t OffsetInPage;
    uint32_t TargetSize;
    BOOLEAN Confirmed;
    BOOLEAN Registered;
    uint32_t ShadowRegionId;
} HVC_HW_TARGET, *PHVC_HW_TARGET;

// ============================================================================
// Nested VMX Telemetry (Extended)
// ============================================================================
typedef struct _HVC_NESTED_TELEMETRY {
    // Basic telemetry
    HVC_TELEMETRY Base;
    
    // Nested-specific
    uint64_t NestedEntryCount;
    double NestedEntryAvgUs;
    double NestedEntryMaxUs;
    uint64_t NestedExitCount;
    double NestedExitAvgUs;
    double NestedExitMaxUs;
    
    // Nested EPT
    uint64_t EptSyncOperations;
    uint64_t EptSyncFailures;
    uint64_t EptRecursionBlocks;
    uint64_t DirtyPagesTracked;
    
    // TSC Drift
    int64_t CurrentTscDrift;
    int64_t MaxTscDrift;
    uint64_t DriftCorrections;
    double LongTermExitAvgUs;
    
    // Intercepts
    uint64_t ShadowPageIntercepts;
    double ShadowPageAvgUs;
    uint64_t TpmIntercepts;
    double TpmAvgUs;
    
    // System health
    BOOLEAN OverThreshold;
    uint64_t ThresholdViolations;
    uint64_t Timestamp;
    
} HVC_NESTED_TELEMETRY, *PHVC_NESTED_TELEMETRY;

// ============================================================================
// API Functions
// ============================================================================

// Library initialization/cleanup
HVCONTROL_API BOOLEAN HvcInitialize(void);
HVCONTROL_API VOID HvcCleanup(void);

// Device handle
HVCONTROL_API HANDLE HvcGetDeviceHandle(void);
HVCONTROL_API BOOLEAN HvcIsConnected(void);

// Profile management
HVCONTROL_API BOOLEAN HvcLoadProfile(const HVC_SPOOF_PROFILE* profile);
HVCONTROL_API BOOLEAN HvcUnloadProfile(const char* profileName);
HVCONTROL_API BOOLEAN HvcGetProfile(const char* profileName, HVC_SPOOF_PROFILE* outProfile);
HVCONTROL_API uint32_t HvcEnumProfiles(HVC_SPOOF_PROFILE* profiles, uint32_t maxProfiles);
HVCONTROL_API BOOLEAN HvcSetActiveProfile(const char* profileName);

// Stealth mode
HVCONTROL_API BOOLEAN HvcEnableStealthMode(void);
HVCONTROL_API BOOLEAN HvcDisableStealthMode(void);
HVCONTROL_API BOOLEAN HvcIsStealthModeEnabled(void);

// Threshold configuration
HVCONTROL_API BOOLEAN HvcSetStressThresholds(const HVC_STRESS_THRESHOLDS* thresholds);
HVCONTROL_API BOOLEAN HvcGetStressThresholds(HVC_STRESS_THRESHOLDS* thresholds);
HVCONTROL_API BOOLEAN HvcResetStressThresholds(void);

// Telemetry
HVCONTROL_API BOOLEAN HvcGetTelemetry(HVC_TELEMETRY* telemetry);
HVCONTROL_API BOOLEAN HvcGetNestedTelemetry(HVC_NESTED_TELEMETRY* telemetry);
HVCONTROL_API VOID HvcResetTelemetry(void);
HVCONTROL_API BOOLEAN HvcCheckThresholds(void);

// Hardware discovery
HVCONTROL_API BOOLEAN HvcStartDiscovery(void);
HVCONTROL_API BOOLEAN HvcStopDiscovery(void);
HVCONTROL_API uint32_t HvcGetDiscoveredTargets(HVC_HARDWARE_TYPE type, HVC_HW_TARGET* targets, uint32_t maxTargets);
HVCONTROL_API BOOLEAN HvcRescanType(HVC_HARDWARE_TYPE type);

// TPM Mask specific
HVCONTROL_API BOOLEAN HvcTpmGetProfile(void* profile);
HVCONTROL_API BOOLEAN HvcTpmSetProfile(const void* profile);
HVCONTROL_API BOOLEAN HvcTpmGetState(void* state);
HVCONTROL_API BOOLEAN HvcTpmRegisterMmio(uint64_t gpaBase, uint32_t pages);

// HV Control
HVCONTROL_API BOOLEAN HvcStart(void);
HVCONTROL_API BOOLEAN HvcStop(void);
HVCONTROL_API BOOLEAN HvcGetStatus(void* status);

// Utility
HVCONTROL_API const char* HvcGetLastError(void);
HVCONTROL_API uint32_t HvcGetVersion(void);

#ifdef __cplusplus
}
#endif

// ============================================================================
// C++ Convenience Wrapper
// ============================================================================
#ifdef __cplusplus
#include <string>
#include <vector>
#include <memory>

namespace HvControl {

class Profile {
public:
    Profile() { memset(&m_profile, 0, sizeof(m_profile)); }
    ~Profile() = default;
    
    bool Load(const std::string& name) {
        return HvcLoadProfile(&m_profile) && (strcpy_s(m_profile.Name, name.c_str()), true);
    }
    
    bool Save() { return HvcSetActiveProfile(m_profile.Name); }
    
    HVC_SPOOF_PROFILE& Get() { return m_profile; }
    const HVC_SPOOF_PROFILE& Get() const { return m_profile; }
    
    void SetMac(const uint8_t addr[6]) {
        m_profile.Mac.Enable = TRUE;
        memcpy(m_profile.Mac.Address, addr, 6);
    }
    
    void SetPci(uint16_t vendor, uint16_t device, uint16_t subVendor = 0, uint16_t subDevice = 0) {
        m_profile.Pci.Enable = TRUE;
        m_profile.Pci.VendorId = vendor;
        m_profile.Pci.DeviceId = device;
        m_profile.Pci.SubVendorId = subVendor;
        m_profile.Pci.SubDeviceId = subDevice;
    }
    
    void SetSmbiosUuid(const uint8_t uuid[16]) {
        m_profile.Smbios.Enable = TRUE;
        memcpy(m_profile.Smbios.SystemUuid, uuid, 16);
    }

private:
    HVC_SPOOF_PROFILE m_profile;
};

class Telemetry {
public:
    Telemetry() { memset(&m_telemetry, 0, sizeof(m_telemetry)); }
    
    bool Refresh() { return HvcGetTelemetry(&m_telemetry); }
    bool RefreshNested() { return HvcGetNestedTelemetry(&m_nestedTelemetry); }
    
    const HVC_TELEMETRY& Get() const { return m_telemetry; }
    const HVC_NESTED_TELEMETRY& GetNested() const { return m_nestedTelemetry; }
    
    double GetVmExitRate() const { return m_telemetry.VmExitRatePerSec; }
    double GetVmInstrAvgUs() const { return m_telemetry.VmInstructionAvgUs; }
    double GetEptViolationAvgUs() const { return m_telemetry.EptViolationAvgUs; }
    int64_t GetTscDrift() const { return m_nestedTelemetry.CurrentTscDrift; }
    bool IsOverThreshold() const { return m_telemetry.OverThreshold; }
    
    void Print() const;

private:
    HVC_TELEMETRY m_telemetry;
    HVC_NESTED_TELEMETRY m_nestedTelemetry;
};

class Controller {
public:
    Controller() : m_initialized(false) {}
    ~Controller() { if (m_initialized) HvcCleanup(); }
    
    bool Initialize() { return m_initialized = HvcInitialize(); }
    
    bool Start() { return m_initialized && HvcStart(); }
    bool Stop() { return m_initialized && HvcStop(); }
    bool GetStatus(void* status) { return m_initialized && HvcGetStatus(status); }
    
    // Profile management
    bool LoadProfile(const Profile& profile) { return m_initialized && HvcLoadProfile(&profile.Get()); }
    bool SetActiveProfile(const std::string& name) { return m_initialized && HvcSetActiveProfile(name.c_str()); }
    
    // Stealth
    bool EnableStealth() { return m_initialized && HvcEnableStealthMode(); }
    bool DisableStealth() { return m_initialized && HvcDisableStealthMode(); }
    bool IsStealthEnabled() { return m_initialized && HvcIsStealthModeEnabled(); }
    
    // Thresholds
    bool SetThresholds(const HVC_STRESS_THRESHOLDS& t) { return m_initialized && HvcSetStressThresholds(&t); }
    bool GetThresholds(HVC_STRESS_THRESHOLDS& t) { return m_initialized && HvcGetStressThresholds(&t); }
    
    // Telemetry
    bool GetTelemetry(Telemetry& t) { return m_initialized && t.Refresh(); }
    bool GetNestedTelemetry(Telemetry& t) { return m_initialized && t.RefreshNested(); }
    
    // Discovery
    bool StartDiscovery() { return m_initialized && HvcStartDiscovery(); }
    bool StopDiscovery() { return m_initialized && HvcStopDiscovery(); }
    std::vector<HVC_HW_TARGET> GetTargets(HVC_HARDWARE_TYPE type) {
        std::vector<HVC_HW_TARGET> result;
        HVC_HW_TARGET targets[32];
        uint32_t count = HvcGetDiscoveredTargets(type, targets, 32);
        result.assign(targets, targets + count);
        return result;
    }
    
    // TPM
    bool TpmGetProfile(void* p) { return m_initialized && HvcTpmGetProfile(p); }
    bool TpmSetProfile(const void* p) { return m_initialized && HvcTpmSetProfile(p); }
    bool TpmRegisterMmio(uint64_t gpa, uint32_t pages) { return m_initialized && HvcTpmRegisterMmio(gpa, pages); }

private:
    bool m_initialized;
};

} // namespace HvControl
#endif

// ============================================================================
// Python Bindings Header (optional)
// ============================================================================
#if defined(__cplusplus) && defined(HVCONTROL_PYTHON)
#include <pybind11/pybind11.h>
namespace py = pybind11;

PYBIND11_MODULE(hvcontrol, m) {
    m.doc() = "HvCore User-Mode Control Plane";
    
    py::class_<HvControl::Profile>(m, "Profile")
        .def(py::init<>())
        .def("load", &HvControl::Profile::Load)
        .def("save", &HvControl::Profile::Save)
        .def("set_mac", &HvControl::Profile::SetMac)
        .def("set_pci", &HvControl::Profile::SetPci)
        .def("set_smbios_uuid", &HvControl::Profile::SetSmbiosUuid);
    
    py::class_<HvControl::Telemetry>(m, "Telemetry")
        .def(py::init<>())
        .def("refresh", &HvControl::Telemetry::Refresh)
        .def("refresh_nested", &HvControl::Telemetry::RefreshNested)
        .def("get_vm_exit_rate", &HvControl::Telemetry::GetVmExitRate)
        .def("get_vm_instr_avg_us", &HvControl::Telemetry::GetVmInstrAvgUs)
        .def("get_ept_violation_avg_us", &HvControl::Telemetry::GetEptViolationAvgUs)
        .def("get_tsc_drift", &HvControl::Telemetry::GetTscDrift)
        .def("is_over_threshold", &HvControl::Telemetry::IsOverThreshold)
        .def("print", &HvControl::Telemetry::Print);
    
    py::class_<HvControl::Controller>(m, "Controller")
        .def(py::init<>())
        .def("initialize", &HvControl::Controller::Initialize)
        .def("start", &HvControl::Controller::Start)
        .def("stop", &HvControl::Controller::Stop)
        .def("load_profile", &HvControl::Controller::LoadProfile)
        .def("set_active_profile", &HvControl::Controller::SetActiveProfile)
        .def("enable_stealth", &HvControl::Controller::EnableStealth)
        .def("disable_stealth", &HvControl::Controller::DisableStealth)
        .def("is_stealth_enabled", &HvControl::Controller::IsStealthEnabled)
        .def("set_thresholds", &HvControl::Controller::SetThresholds)
        .def("get_telemetry", &HvControl::Controller::GetTelemetry)
        .def("get_nested_telemetry", &HvControl::Controller::GetNestedTelemetry)
        .def("start_discovery", &HvControl::Controller::StartDiscovery)
        .def("get_targets", &HvControl::Controller::GetTargets)
        .def("tpm_set_profile", &HvControl::Controller::TpmSetProfile)
        .def("tpm_register_mmio", &HvControl::Controller::TpmRegisterMmio);
}

#endif // HVCONTROL_PYTHON