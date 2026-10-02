// ============================================================================
// hic_loader.h — HicLoader: User-mode Orchestration Framework
// Sprint 11: Loader Integration & Deploy Preparation
// ============================================================================
#pragma once

#ifdef HICLOADER_EXPORTS
#define HICLOADER_API __declspec(dllexport)
#else
#define HICLOADER_API __declspec(dllimport)
#endif

#include <windows.h>
#include <stdint.h>
#include <string>
#include <vector>
#include <future>
#include <functional>
#include <memory>
#include <mutex>
#include <atomic>
#include <chrono>

// Forward declarations
struct HIC_MISSION_STATUS;
struct HIC_TELEMETRY_EVENT;
struct HIC_THREAT_ASSESSMENT;
struct HIC_HARDWARE_PROFILE;
struct HIC_POLICY_DOCUMENT;

// ============================================================================
// Loader Version & Constants
// ============================================================================
#define HICLOADER_VERSION_MAJOR 1
#define HICLOADER_VERSION_MINOR 0
#define HICLOADER_VERSION_PATCH 0

#define HICLOADER_DEVICE_PATH L"\\\\.\\HvCoreCtl"
#define HICLOADER_MAX_SESSION_TOKEN_LEN 64
#define HICLOADER_MAX_PROFILE_NAME 64
#define HICLOADER_MAX_LOG_ENTRIES 1024

// ============================================================================
// Loader State & Types
// ============================================================================
typedef enum _HIC_LOADER_STATE {
    HIC_LOADER_STATE_UNINITIALIZED = 0,
    HIC_LOADER_STATE_INITIALIZING  = 1,
    HIC_LOADER_STATE_ENV_CHECK     = 2,
    HIC_LOADER_STATE_DRIVER_DEPLOY = 3,
    HIC_LOADER_STATE_DRIVER_RUNNING = 4,
    HIC_LOADER_STATE_MISSION_ACTIVE = 5,
    HIC_LOADER_STATE_MONITORING    = 6,
    HIC_LOADER_STATE_SHUTTING_DOWN = 7,
    HIC_LOADER_STATE_ERROR         = 8,
    HIC_LOADER_STATE_EMERGENCY_STOP = 9
} HIC_LOADER_STATE;

typedef enum _HIC_DEPLOY_MODE {
    HIC_DEPLOY_MODE_SERVICE      = 0,  // Standard service install (detectable)
    HIC_DEPLOY_MODE_MANUAL_MAP   = 1,  // Manual mapping (stealth)
    HIC_DEPLOY_MODE_HYBRID       = 2   // Service + manual map fallback
} HIC_DEPLOY_MODE;

typedef enum _HIC_ENV_CHECK_RESULT {
    HIC_ENV_CLEAN                = 0,  // Clean baremetal environment
    HIC_ENV_VM_DETECTED          = 1,  // Virtual machine detected
    HIC_ENV_DEBUGGER_DETECTED    = 2,  // Debugger attached
    HIC_ENV_ANALYSIS_TOOLS       = 3,  // Analysis tools (IDA, windbg, etc.)
    HIC_ENV_HYPERVISOR_PRESENT   = 4,  // Another hypervisor running
    HIC_ENV_SECURE_BOOT_ACTIVE   = 5,  // Secure Boot enabled
    HIC_ENV_HVCI_ACTIVE          = 6,  // HVCI/VBS active
    HIC_ENV_UNSUPPORTED_HW       = 7   // Unsupported hardware
} HIC_ENV_CHECK_RESULT;

typedef enum _HIC_LOADER_LOG_LEVEL {
    HIC_LOG_TRACE    = 0,
    HIC_LOG_DEBUG    = 1,
    HIC_LOG_INFO     = 2,
    HIC_LOG_WARNING  = 3,
    HIC_LOG_ERROR    = 4,
    HIC_LOG_CRITICAL = 5
} HIC_LOADER_LOG_LEVEL;

// ============================================================================
// Session Security Context
// ============================================================================
typedef struct _HIC_SESSION_CONTEXT {
    uint64_t SessionId;
    uint8_t SessionToken[HICLOADER_MAX_SESSION_TOKEN_LEN];
    uint32_t TokenLen;
    uint8_t AesKey[32];           // AES-256 key
    uint8_t HmacKey[32];          // HMAC-SHA256 key
    uint64_t CreatedTimestamp;
    uint64_t LastActivityTimestamp;
    BOOLEAN IsAuthenticated;
    BOOLEAN KeysDerived;
} HIC_SESSION_CONTEXT, *PHIC_SESSION_CONTEXT;

// ============================================================================
// Loader Configuration
// ============================================================================
typedef struct _HIC_LOADER_CONFIG {
    HIC_DEPLOY_MODE DeployMode;
    BOOLEAN AutoSelectProfile;
    BOOLEAN EnableStealthDeployment;
    BOOLEAN EnableAntiDetection;
    BOOLEAN EnableTelemetryStreaming;
    BOOLEAN EnableAutoMitigation;
    BOOLEAN RequireCleanEnvironment;
    uint32_t EnvCheckTimeoutMs;
    uint32_t DriverDeployTimeoutMs;
    uint32_t MissionTimeoutMs;
    uint32_t TelemetryIntervalMs;
    uint32_t HealthCheckIntervalMs;
    wchar_t DriverPath[MAX_PATH];
    wchar_t ProfileDirectory[MAX_PATH];
    wchar_t PolicyDirectory[MAX_PATH];
    wchar_t LogDirectory[MAX_PATH];
    char DefaultProfileName[HICLOADER_MAX_PROFILE_NAME];
    char EmergencyProfileName[HICLOADER_MAX_PROFILE_NAME];
} HIC_LOADER_CONFIG, *PHIC_LOADER_CONFIG;

// ============================================================================
// Mission Dashboard Types
// ============================================================================
typedef struct _HIC_DASHBOARD_METRICS {
    HIC_LOADER_STATE LoaderState;
    uint64_t UptimeMs;
    
    // Driver status
    BOOLEAN DriverLoaded;
    BOOLEAN HypervisorActive;
    uint32_t ActiveVcpuCount;
    
    // Current mission
    uint64_t CurrentMissionId;
    char CurrentMissionName[64];
    int CurrentMissionState;
    uint32_t MissionProgressPercent;
    uint64_t MissionStartTime;
    uint64_t MissionElapsedMs;
    
    // Stealth status
    int CurrentStealthLevel;
    BOOLEAN StealthModeActive;
    BOOLEAN AntiDetectionActive;
    
    // Performance metrics
    double AvgLatencyUs;
    double MaxLatencyUs;
    double JitterRatio;
    double CpuOverheadPercent;
    uint64_t TotalVmExits;
    uint64_t TotalInterceptions;
    
    // Component status
    BOOLEAN MsrSpoofingActive;
    BOOLEAN CpuidSpoofingActive;
    BOOLEAN EptShadowActive;
    BOOLEAN PciSpoofingActive;
    BOOLEAN SmbiosSpoofingActive;
    BOOLEAN DiskSpoofingActive;
    BOOLEAN MacSpoofingActive;
    BOOLEAN TpmMaskingActive;
    
    // Threat assessment
    int CurrentThreatLevel;
    uint32_t ThreatFlags;
    
    // Integrity
    BOOLEAN IntegrityHealthy;
    uint64_t LastIntegrityCheck;
    uint32_t IntegrityViolations;
    
    // Persistence
    BOOLEAN ProfilePersisted;
    BOOLEAN PolicyPersisted;
    char ActiveProfileName[HICLOADER_MAX_PROFILE_NAME];
} HIC_DASHBOARD_METRICS, *PHIC_DASHBOARD_METRICS;

typedef struct _HIC_LOADER_LOG_ENTRY {
    uint64_t Timestamp;
    HIC_LOADER_LOG_LEVEL Level;
    char Component[32];
    char Message[512];
    uint64_t CorrelationId;
} HIC_LOADER_LOG_ENTRY, *PHIC_LOADER_LOG_ENTRY;

// ============================================================================
// Callback Types
// ============================================================================
typedef void (*HIC_LOADER_STATE_CALLBACK)(HIC_LOADER_STATE oldState, HIC_LOADER_STATE newState, void* context);
typedef void (*HIC_LOADER_LOG_CALLBACK)(const HIC_LOADER_LOG_ENTRY* entry, void* context);
typedef void (*HIC_LOADER_MISSION_CALLBACK)(const HIC_MISSION_STATUS* status, void* context);
typedef void (*HIC_LOADER_TELEMETRY_CALLBACK)(const HIC_TELEMETRY_EVENT* event, void* context);
typedef void (*HIC_LOADER_THREAT_CALLBACK)(const HIC_THREAT_ASSESSMENT* assessment, void* context);
typedef void (*HIC_LOADER_METRICS_CALLBACK)(const HIC_DASHBOARD_METRICS* metrics, void* context);

// ============================================================================
// HicSessionManager — Secure Communication Bridge
// ============================================================================
class HICLOADER_API HicSessionManager {
public:
    HicSessionManager();
    ~HicSessionManager();

    // Session lifecycle
    bool Initialize(const uint8_t* masterKey, size_t masterKeyLen);
    void Shutdown();
    
    bool CreateSession(uint64_t* outSessionId);
    bool DestroySession(uint64_t sessionId);
    bool GetSession(uint64_t sessionId, HIC_SESSION_CONTEXT* outContext);
    
    // Crypto operations
    bool EncryptPayload(uint64_t sessionId, const uint8_t* input, size_t inputLen, 
                        uint8_t* output, size_t* outputLen);
    bool DecryptPayload(uint64_t sessionId, const uint8_t* input, size_t inputLen,
                        uint8_t* output, size_t* outputLen);
    bool SignPayload(uint64_t sessionId, const uint8_t* input, size_t inputLen,
                     uint8_t* signature, size_t* sigLen);
    bool VerifySignature(uint64_t sessionId, const uint8_t* input, size_t inputLen,
                         const uint8_t* signature, size_t sigLen);
    
    // Key rotation
    bool RotateKeys(uint64_t sessionId);
    bool DeriveKeysFromPassword(const wchar_t* password, uint8_t* aesKey, uint8_t* hmacKey);
    
    // Status
    bool IsInitialized() const { return m_initialized; }
    uint64_t GetActiveSessionCount() const;

private:
    std::atomic<bool> m_initialized{false};
    std::mutex m_sessionsMutex;
    std::map<uint64_t, HIC_SESSION_CONTEXT> m_sessions;
    uint8_t m_masterKey[32];
    bool m_hasMasterKey;
    std::atomic<uint64_t> m_sessionCounter{1};
};

// ============================================================================
// HicEnvironmentChecker — Anti-VM/Anti-Debug/Anti-Analysis
// ============================================================================
class HICLOADER_API HicEnvironmentChecker {
public:
    struct CheckResult {
        HIC_ENV_CHECK_RESULT Result;
        std::vector<std::string> Details;
        uint32_t Flags;
        double ConfidenceScore;  // 0.0 - 1.0
    };

    HicEnvironmentChecker();
    ~HicEnvironmentChecker();

    // Run all checks
    CheckResult RunFullCheck(uint32_t timeoutMs = 5000);
    
    // Individual checks
    CheckResult CheckVirtualMachine();
    CheckResult CheckDebugger();
    CheckResult CheckAnalysisTools();
    CheckResult CheckHypervisor();
    CheckResult CheckSecureBoot();
    CheckResult CheckHVCI();
    CheckResult CheckHardwareSupport();

    // Configuration
    void SetRequiredChecks(uint32_t checkFlags);
    void SetConfidenceThreshold(double threshold);

private:
    uint32_t m_requiredChecks;
    double m_confidenceThreshold;
    
    // Implementation helpers
    bool DetectVmViaCpuid();
    bool DetectVmViaTiming();
    bool DetectVmViaDevices();
    bool DetectVmViaMacAddress();
    bool DetectDebuggerViaApi();
    bool DetectDebuggerViaTiming();
    bool DetectDebuggerViaHardware();
    bool DetectAnalysisTools();
    bool DetectHypervisor();
    bool CheckSecureBootState();
    bool CheckHVCIState();
    bool CheckCpuFeatures();
};

// ============================================================================
// HicManualMapper — Stealth Driver Deployment
// ============================================================================
class HICLOADER_API HicManualMapper {
public:
    struct MapResult {
        bool Success;
        uint64_t DriverBase;
        uint32_t DriverSize;
        std::string ErrorMessage;
        bool RequiresReboot;
    };

    struct MapOptions {
        BOOLEAN HideFromModuleList;
        BOOLEAN SpoofDriverName;
        BOOLEAN ClearUnloadedDrivers;
        BOOLEAN FakeSignature;
        wchar_t SpoofedName[64];
        uint32_t AllocationFlags;
    };

    HicManualMapper();
    ~HicManualMapper();

    // Deploy driver via manual mapping
    MapResult MapDriver(const wchar_t* driverPath, const MapOptions* options = nullptr);
    
    // Unmap driver
    bool UnmapDriver(uint64_t driverBase, uint32_t driverSize);
    
    // Anti-detection: hide driver from system queries
    bool HideDriverFromList(uint64_t driverBase);
    bool SpoofDriverEntry(uint64_t driverBase, const wchar_t* fakeName);
    bool ClearPiDDBCache();
    bool ClearMmUnloadedDrivers();
    bool PatchPsLoadedModuleList(uint64_t driverBase);
    
    // Utilities
    bool IsDriverLoaded(const wchar_t* driverName, uint64_t* outBase = nullptr);
    bool GetDriverInfo(const wchar_t* driverName, uint64_t* outBase, uint32_t* outSize);

private:
    MapOptions m_defaultOptions;
    
    // Kernel memory operations
    bool AllocateKernelMemory(uint32_t size, uint64_t* outAddress);
    bool FreeKernelMemory(uint64_t address, uint32_t size);
    bool WriteKernelMemory(uint64_t address, const void* buffer, uint32_t size);
    bool ReadKernelMemory(uint64_t address, void* buffer, uint32_t size);
    
    // PE parsing
    bool ParseDriverPE(const wchar_t* path, std::vector<uint8_t>& outImage, 
                       uint64_t* outEntryPoint, uint32_t* outImageSize);
    bool RelocateImage(std::vector<uint8_t>& image, uint64_t newBase);
    bool ResolveImports(std::vector<uint8_t>& image);
    bool CallDriverEntry(uint64_t driverBase, uint64_t entryPoint);
};

// ============================================================================
// HicDashboard — Mission Dashboard & Visualization
// ============================================================================
class HICLOADER_API HicDashboard {
public:
    HicDashboard();
    ~HicDashboard();

    // Lifecycle
    bool Initialize();
    void Shutdown();

    // Metrics collection
    bool UpdateMetrics();
    bool GetMetrics(HIC_DASHBOARD_METRICS* outMetrics);
    
    // Real-time streaming
    void StartStreaming(uint32_t intervalMs = 1000);
    void StopStreaming();
    void SetMetricsCallback(HIC_LOADER_METRICS_CALLBACK callback, void* context);

    // Logging
    void Log(HIC_LOADER_LOG_LEVEL level, const char* component, const char* fmt, ...);
    bool GetLogs(HIC_LOADER_LOG_ENTRY* outLogs, uint32_t maxEntries, uint32_t* outCount);
    void ClearLogs();
    void SetLogCallback(HIC_LOADER_LOG_CALLBACK callback, void* context);

    // Export
    bool ExportMetricsJson(const wchar_t* filePath);
    bool ExportLogsJson(const wchar_t* filePath);

private:
    std::atomic<bool> m_initialized{false};
    std::atomic<bool> m_streaming{false};
    std::thread m_streamThread;
    std::mutex m_logsMutex;
    std::vector<HIC_LOADER_LOG_ENTRY> m_logs;
    HIC_DASHBOARD_METRICS m_currentMetrics;
    
    HIC_LOADER_METRICS_CALLBACK m_metricsCallback = nullptr;
    HIC_LOADER_LOG_CALLBACK m_logCallback = nullptr;
    void* m_callbackContext = nullptr;
    
    void StreamingThread();
    void CollectDriverMetrics();
    void CollectMissionMetrics();
    void CollectTelemetryMetrics();
    void CollectIntegrityMetrics();
};

// ============================================================================
// HicLoader — Main Orchestration Class
// ============================================================================
class HICLOADER_API HicLoader {
public:
    HicLoader();
    ~HicLoader();

    // Configuration
    bool Configure(const HIC_LOADER_CONFIG* config);
    const HIC_LOADER_CONFIG* GetConfig() const;

    // Lifecycle
    bool Initialize();
    bool Start();
    bool Stop();
    bool EmergencyStop();
    void Shutdown();

    // State management
    HIC_LOADER_STATE GetState() const;
    void SetStateCallback(HIC_LOADER_STATE_CALLBACK callback, void* context);
    void SetMissionCallback(HIC_LOADER_MISSION_CALLBACK callback, void* context);
    void SetTelemetryCallback(HIC_LOADER_TELEMETRY_CALLBACK callback, void* context);
    void SetThreatCallback(HIC_LOADER_THREAT_CALLBACK callback, void* context);

    // Environment check
    HIC_ENV_CHECK_RESULT RunEnvironmentCheck();

    // Driver deployment
    bool DeployDriver();
    bool UnloadDriver();

    // Profile & Policy management
    bool LoadProfile(const char* profileName);
    bool SaveCurrentProfile();
    bool LoadPolicy(const char* policyPath);
    bool SaveCurrentPolicy();
    bool ApplyProfile(const char* profileName);
    bool SwitchStealthLevel(int stealthLevel);

    // Mission control
    bool SubmitMission(const char* missionType, uint64_t* outMissionId);
    bool WaitForMission(uint64_t missionId, uint32_t timeoutMs);
    bool CancelMission(uint64_t missionId);
    bool EmergencyRollback(uint32_t timeoutMs = 10000);

    // Monitoring
    bool StartMonitoring();
    void StopMonitoring();
    bool GetDashboardMetrics(HIC_DASHBOARD_METRICS* outMetrics);

    // Component control
    bool EnableComponent(int componentType, bool enable);
    bool IsComponentActive(int componentType) const;

    // Persistence
    bool PersistConfiguration();
    bool RestoreConfiguration();

    // Logging
    void SetLogCallback(HIC_LOADER_LOG_CALLBACK callback, void* context);

    // Version
    static void GetVersion(int* major, int* minor, int* patch);

private:
    // Internal components
    std::unique_ptr<HicSessionManager> m_sessionManager;
    std::unique_ptr<HicEnvironmentChecker> m_envChecker;
    std::unique_ptr<HicManualMapper> m_manualMapper;
    std::unique_ptr<HicDashboard> m_dashboard;
    
    // Configuration
    HIC_LOADER_CONFIG m_config;
    std::atomic<bool> m_configured{false};
    std::atomic<HIC_LOADER_STATE> m_state{HIC_LOADER_STATE_UNINITIALIZED};
    
    // Callbacks
    HIC_LOADER_STATE_CALLBACK m_stateCallback = nullptr;
    HIC_LOADER_MISSION_CALLBACK m_missionCallback = nullptr;
    HIC_LOADER_TELEMETRY_CALLBACK m_telemetryCallback = nullptr;
    HIC_LOADER_THREAT_CALLBACK m_threatCallback = nullptr;
    HIC_LOADER_LOG_CALLBACK m_logCallback = nullptr;
    void* m_callbackContext = nullptr;
    
    // Threads
    std::thread m_monitorThread;
    std::atomic<bool> m_monitoring{false};
    std::atomic<uint64_t> m_currentMissionId{0};
    
    // Driver handle
    HANDLE m_driverHandle = INVALID_HANDLE_VALUE;
    uint64_t m_driverBase = 0;
    uint32_t m_driverSize = 0;
    
    // Profile/Policy
    std::string m_activeProfileName;
    std::string m_activePolicyPath;
    
    // Implementation
    bool OpenDriverHandle();
    void CloseDriverHandle();
    bool SendIoctl(DWORD ioctl, void* inBuf, DWORD inSize, void* outBuf, DWORD outSize, DWORD* outBytes = nullptr);
    
    void StateTransition(HIC_LOADER_STATE newState);
    void MonitoringThread();
    void OnMissionStatusUpdate(const HIC_MISSION_STATUS* status);
    void OnTelemetryEvent(const HIC_TELEMETRY_EVENT* event);
    void OnThreatAssessment(const HIC_THREAT_ASSESSMENT* assessment);
    void LogInternal(HIC_LOADER_LOG_LEVEL level, const char* component, const char* message, uint64_t correlationId = 0);
};

// ============================================================================
// High-level Convenience API (C-style for interop)
// ============================================================================
extern "C" {
    HICLOADER_API void* HicLoader_Create();
    HICLOADER_API void HicLoader_Destroy(void* handle);
    HICLOADER_API bool HicLoader_Configure(void* handle, const HIC_LOADER_CONFIG* config);
    HICLOADER_API bool HicLoader_Initialize(void* handle);
    HICLOADER_API bool HicLoader_Start(void* handle);
    HICLOADER_API bool HicLoader_Stop(void* handle);
    HICLOADER_API bool HicLoader_EmergencyStop(void* handle);
    HICLOADER_API int HicLoader_GetState(void* handle);
    HICLOADER_API bool HicLoader_RunEnvironmentCheck(void* handle, int* outResult);
    HICLOADER_API bool HicLoader_DeployDriver(void* handle);
    HICLOADER_API bool HicLoader_ApplyProfile(void* handle, const char* profileName);
    HICLOADER_API bool HicLoader_SubmitMission(void* handle, const char* missionType, uint64_t* outMissionId);
    HICLOADER_API bool HicLoader_WaitForMission(void* handle, uint64_t missionId, uint32_t timeoutMs);
    HICLOADER_API bool HicLoader_EmergencyRollback(void* handle, uint32_t timeoutMs);
    HICLOADER_API bool HicLoader_GetDashboardMetrics(void* handle, HIC_DASHBOARD_METRICS* outMetrics);
    HICLOADER_API void HicLoader_SetStateCallback(void* handle, HIC_LOADER_STATE_CALLBACK callback, void* context);
    HICLOADER_API void HicLoader_SetMissionCallback(void* handle, HIC_LOADER_MISSION_CALLBACK callback, void* context);
    HICLOADER_API void HicLoader_GetVersion(int* major, int* minor, int* patch);
}

#endif // _HIC_LOADER_H_