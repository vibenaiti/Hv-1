// ============================================================================
// hic_client.h — HicClient SDK: High-level C++ API for Mission Control
// Sprint 7: User-mode SDK & Persistence Layer
// ============================================================================
#pragma once

#ifdef HICCLIENT_EXPORTS
#define HICCLIENT_API __declspec(dllexport)
#else
#define HICCLIENT_API __declspec(dllimport)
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

// Forward declare kernel types (matching hv_mission.h)
#define HIC_MISSION_MAX_TASKS          32
#define HIC_MISSION_NAME_LEN           64
#define HIC_MAX_CORRELATION_DATA       256

typedef enum _HIC_MISSION_TYPE {
    HIC_MISSION_SPOOF_DEVICE_IDENTITY   = 0,
    HIC_MISSION_SPOOF_NETWORK_STACK     = 1,
    HIC_MISSION_SPOOF_STORAGE_STACK     = 2,
    HIC_MISSION_STEALTH_PROFILE_SWITCH  = 3,
    HIC_MISSION_HARDWARE_REPROFILE      = 4,
    HIC_MISSION_CUSTOM                  = 5,
    HIC_MISSION_EMERGENCY_ROLLBACK      = 6,
    HIC_MISSION_MAX                     = 7
} HIC_MISSION_TYPE;

typedef enum _HIC_MISSION_STATE {
    HIC_MISSION_STATE_PENDING      = 0,
    HIC_MISSION_STATE_VALIDATING   = 1,
    HIC_MISSION_STATE_PREPARING    = 2,
    HIC_MISSION_STATE_EXECUTING    = 3,
    HIC_MISSION_STATE_VERIFYING    = 4,
    HIC_MISSION_STATE_COMMITTED    = 5,
    HIC_MISSION_STATE_ROLLED_BACK  = 6,
    HIC_MISSION_STATE_FAILED       = 7,
    HIC_MISSION_STATE_CANCELLED    = 8
} HIC_MISSION_STATE;

typedef enum _HIC_TASK_TYPE {
    HIC_TASK_SPOOF_MSR              = 0,
    HIC_TASK_SPOOF_CPUID            = 1,
    HIC_TASK_SPOOF_CR               = 2,
    HIC_TASK_SPOOF_EPT_SHADOW       = 3,
    HIC_TASK_SPOOF_PCI              = 4,
    HIC_TASK_SPOOF_SMBIOS           = 5,
    HIC_TASK_SPOOF_DISK             = 6,
    HIC_TASK_SPOOF_MAC              = 7,
    HIC_TASK_SPOOF_ACPI             = 8,
    HIC_TASK_SPOOF_TPM              = 9,
    HIC_TASK_SWITCH_STEALTH_PROFILE = 10,
    HIC_TASK_VALIDATE_LATENCY       = 11,
    HIC_TASK_MEMORY_BARRIER         = 12,
    HIC_TASK_CACHE_FLUSH            = 13,
    HIC_TASK_CUSTOM                 = 31
} HIC_TASK_TYPE;

typedef enum _HIC_STEALTH_LEVEL {
    HIC_STEALTH_OFF           = 0,
    HIC_STEALTH_BALANCED      = 1,
    HIC_STEALTH_EXTREME       = 2,
    HIC_STEALTH_CUSTOM        = 3
} HIC_STEALTH_LEVEL;

typedef enum _HIC_THREAT_LEVEL {
    HIC_THREAT_NONE      = 0,
    HIC_THREAT_LOW       = 1,
    HIC_THREAT_MEDIUM    = 2,
    HIC_THREAT_HIGH      = 3,
    HIC_THREAT_CRITICAL  = 4
} HIC_THREAT_LEVEL;

// Mission status (matches kernel HIC_MISSION_STATUS)
typedef struct _HIC_MISSION_STATUS {
    uint64_t MissionId;
    HIC_MISSION_TYPE Type;
    HIC_MISSION_STATE State;
    uint32_t ProgressPercent;
    uint32_t CurrentTaskIndex;
    uint32_t TotalTasks;
    uint64_t CorrelationId;
    int32_t ErrorCode;
    char ErrorMessage[256];
    uint64_t StartTimestamp;
    uint64_t EndTimestamp;
    uint64_t TotalLatencyUs;
    uint64_t MaxTaskLatencyUs;
    BOOLEAN LatencyBudgetExceeded;
    BOOLEAN RollbackPerformed;
} HIC_MISSION_STATUS, *PHIC_MISSION_STATUS;

// Task definition for custom missions
typedef struct _HIC_TASK {
    HIC_TASK_TYPE Type;
    uint32_t Parameter1;
    uint64_t Parameter2;
    uint64_t Parameter3;
    uint32_t LatencyBudgetUs;
    BOOLEAN RequiresMemoryBarrier;
    BOOLEAN RequiresCacheFlush;
    char Description[128];
} HIC_TASK, *PHIC_TASK;

// Mission request
typedef struct _HIC_MISSION_REQUEST {
    HIC_MISSION_TYPE Type;
    char Name[HIC_MISSION_NAME_LEN];
    uint64_t CorrelationId;
    HIC_TASK Tasks[HIC_MISSION_MAX_TASKS];
    uint32_t TaskCount;
    uint32_t GlobalLatencyBudgetUs;
    BOOLEAN AutoRollbackOnFailure;
    BOOLEAN RequireVerification;
    uint32_t Priority; // 0=high, 1=normal, 2=low
} HIC_MISSION_REQUEST, *PHIC_MISSION_REQUEST;

// Telemetry event (matches kernel HIC_TELEMETRY_EVENT)
typedef enum _HIC_TELEMETRY_SEVERITY {
    HIC_TELEMETRY_DEBUG    = 0,
    HIC_TELEMETRY_INFO     = 1,
    HIC_TELEMETRY_WARNING  = 2,
    HIC_TELEMETRY_ERROR    = 3,
    HIC_TELEMETRY_CRITICAL = 4
} HIC_TELEMETRY_SEVERITY;

typedef enum _HIC_TELEMETRY_OP_TYPE {
    HIC_TELEMETRY_OP_MSR_READ       = 0,
    HIC_TELEMETRY_OP_MSR_WRITE      = 1,
    HIC_TELEMETRY_OP_CPUID          = 2,
    HIC_TELEMETRY_OP_EPT_VIOLATION  = 3,
    HIC_TELEMETRY_OP_EPT_SHADOW     = 4,
    HIC_TELEMETRY_OP_IO_READ        = 5,
    HIC_TELEMETRY_OP_IO_WRITE       = 6,
    HIC_TELEMETRY_OP_VMEXIT         = 7,
    HIC_TELEMETRY_OP_TASK_START     = 8,
    HIC_TELEMETRY_OP_TASK_COMPLETE  = 9,
    HIC_TELEMETRY_OP_ROLLBACK       = 10,
    HIC_TELEMETRY_OP_MISSION_START  = 11,
    HIC_TELEMETRY_OP_MISSION_END    = 12
} HIC_TELEMETRY_OP_TYPE;

typedef struct _HIC_TELEMETRY_EVENT {
    uint64_t Timestamp;
    uint64_t CorrelationId;
    uint64_t MissionId;
    uint32_t VcpuIndex;
    HIC_TELEMETRY_OP_TYPE Operation;
    HIC_TELEMETRY_SEVERITY Severity;
    uint32_t ComponentId;
    uint64_t LatencyCycles;
    int32_t Status;
    uint8_t Data[HIC_MAX_CORRELATION_DATA];
    uint32_t DataLen;
} HIC_TELEMETRY_EVENT, *PHIC_TELEMETRY_EVENT;

// Correlation context
typedef struct _HIC_CORRELATION_CONTEXT {
    uint64_t CorrelationId;
    uint64_t MissionId;
    uint64_t FirstEventTime;
    uint64_t LastEventTime;
    uint32_t EventCount;
    uint32_t ErrorCount;
    uint32_t WarningCount;
    uint64_t TotalLatencyCycles;
    uint64_t MaxLatencyCycles;
    uint32_t ComponentsTouched[16];
    uint32_t ComponentCount;
    char RootCause[256];
} HIC_CORRELATION_CONTEXT, *PHIC_CORRELATION_CONTEXT;

// Threat assessment result
typedef struct _HIC_THREAT_ASSESSMENT {
    HIC_THREAT_LEVEL Level;
    char DetectedTools[10][64];
    uint32_t ToolCount;
    BOOLEAN AnalysisToolsPresent;
    BOOLEAN DebuggerPresent;
    BOOLEAN HypervisorDetected;
    BOOLEAN SuspiciousDrivers;
    uint64_t SystemLatencyBaseline;
    uint64_t CurrentLatencyDeviation;
    char Recommendations[5][256];
    uint32_t RecommendationCount;
    HIC_STEALTH_LEVEL RecommendedStealthLevel;
} HIC_THREAT_ASSESSMENT, *PHIC_THREAT_ASSESSMENT;

// Profile configuration (persisted)
typedef struct _HIC_PROFILE_CONFIG {
    char Name[HIC_MISSION_NAME_LEN];
    HIC_STEALTH_LEVEL StealthLevel;
    BOOLEAN EnableMsrSpoofing;
    BOOLEAN EnableCpuidSpoofing;
    BOOLEAN EnableCrSpoofing;
    BOOLEAN EnableEptShadow;
    BOOLEAN EnablePciSpoofing;
    BOOLEAN EnableSmbiosSpoofing;
    BOOLEAN EnableDiskSpoofing;
    BOOLEAN EnableMacSpoofing;
    BOOLEAN EnableTpmMasking;
    uint32_t LatencyBudgetUs;
    uint32_t VerificationTimeoutMs;
    uint8_t Hmac[32]; // SHA-256 for integrity
} HIC_PROFILE_CONFIG, *PHIC_PROFILE_CONFIG;

// Callback types
typedef std::function<void(const HIC_MISSION_STATUS&)> MissionStatusCallback;
typedef std::function<void(const HIC_TELEMETRY_EVENT&)> TelemetryEventCallback;
typedef std::function<void(HIC_THREAT_LEVEL)> ThreatLevelChangedCallback;

// ============================================================================
// HicMissionManager — Async mission submission and tracking
// ============================================================================
class HICCLIENT_API HicMissionManager {
public:
    HicMissionManager();
    ~HicMissionManager();

    // Initialize/cleanup
    bool Initialize();
    void Shutdown();
    bool IsConnected() const;

    // Async mission submission
    std::future<uint64_t> SubmitMissionAsync(const HIC_MISSION_REQUEST& request);
    std::future<HIC_MISSION_STATUS> WaitForMissionAsync(uint64_t missionId, uint32_t timeoutMs = 30000);
    
    // Sync wrappers
    bool SubmitMission(const HIC_MISSION_REQUEST& request, uint64_t* outMissionId);
    bool WaitForMission(uint64_t missionId, HIC_MISSION_STATUS& outStatus, uint32_t timeoutMs = 30000);
    bool CancelMission(uint64_t missionId);

    // Status polling
    bool GetMissionStatus(uint64_t missionId, HIC_MISSION_STATUS& outStatus);
    std::vector<HIC_MISSION_STATUS> GetAllActiveMissions();

    // Composite mission builders (convenience)
    static HIC_MISSION_REQUEST BuildSpoofDeviceIdentity(uint64_t correlationId = 0);
    static HIC_MISSION_REQUEST BuildSpoofNetworkStack(uint64_t correlationId = 0);
    static HIC_MISSION_REQUEST BuildSpoofStorageStack(uint64_t correlationId = 0);
    static HIC_MISSION_REQUEST BuildStealthProfileSwitch(HIC_STEALTH_LEVEL level, uint64_t correlationId = 0);
    static HIC_MISSION_REQUEST BuildHardwareReprofile(uint64_t correlationId = 0);
    static HIC_MISSION_REQUEST BuildEmergencyRollback(uint64_t correlationId = 0);

    // Event callbacks
    void SetMissionStatusCallback(MissionStatusCallback callback);
    void SetTelemetryEventCallback(TelemetryEventCallback callback);

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

// ============================================================================
// HicTelemetryClient — Correlated telemetry query and analysis
// ============================================================================
class HICCLIENT_API HicTelemetryClient {
public:
    HicTelemetryClient();
    ~HicTelemetryClient();

    bool Initialize(HANDLE deviceHandle = NULL);
    void Shutdown();

    // Query telemetry events
    std::vector<HIC_TELEMETRY_EVENT> QueryEvents(uint64_t correlationId = 0, 
                                                  uint64_t missionId = 0,
                                                  HIC_TELEMETRY_OP_TYPE opType = (HIC_TELEMETRY_OP_TYPE)-1,
                                                  uint64_t startTime = 0,
                                                  uint64_t endTime = 0,
                                                  uint32_t maxEvents = 1000);

    // Correlation analysis
    bool GetCorrelationContext(uint64_t correlationId, HIC_CORRELATION_CONTEXT& outContext);
    std::string AnalyzeMission(uint64_t missionId);
    std::string AnalyzeCorrelation(uint64_t correlationId);

    // Stats
    struct TelemetryStats {
        uint64_t TotalEvents;
        uint64_t EventsByType[16];
        uint64_t EventsBySeverity[5];
        uint64_t AvgLatencyCycles;
        uint64_t MaxLatencyCycles;
        uint32_t ActiveCorrelations;
        uint32_t BufferUtilizationPercent;
    };
    bool GetStats(TelemetryStats& outStats);

    // Configuration
    void SetEnabled(bool enabled);
    void SetSeverityFilter(HIC_TELEMETRY_SEVERITY minSeverity);
    void Flush();

    // Event callback for real-time streaming
    void SetEventCallback(TelemetryEventCallback callback);

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

// ============================================================================
// HicProfileManager — Profile persistence and management
// ============================================================================
class HICCLIENT_API HicProfileManager {
public:
    HicProfileManager();
    ~HicProfileManager();

    bool Initialize(const std::wstring& configPath = L"");
    void Shutdown();

    // Profile CRUD
    bool SaveProfile(const HIC_PROFILE_CONFIG& profile);
    bool LoadProfile(const std::string& name, HIC_PROFILE_CONFIG& outProfile);
    bool DeleteProfile(const std::string& name);
    std::vector<std::string> ListProfiles();
    bool SetActiveProfile(const std::string& name);
    std::string GetActiveProfileName() const;

    // Profile validation
    bool ValidateProfile(const HIC_PROFILE_CONFIG& profile);
    bool VerifyIntegrity(const std::string& name);

    // Export/Import
    bool ExportProfile(const std::string& name, const std::wstring& filePath);
    bool ImportProfile(const std::wstring& filePath, std::string& outName);

    // Encryption key management
    bool SetEncryptionKey(const uint8_t* key, size_t keyLen);
    bool DeriveKeyFromPassword(const std::wstring& password);

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

// ============================================================================
// HicPolicyEngine — Threat model integration and automated mitigation
// ============================================================================
class HICCLIENT_API HicPolicyEngine {
public:
    HicPolicyEngine();
    ~HicPolicyEngine();

    bool Initialize(HicMissionManager* missionMgr, HicTelemetryClient* telemetryClient, HicProfileManager* profileMgr);
    void Shutdown();

    // Threat assessment
    HIC_THREAT_ASSESSMENT AssessThreats();
    HIC_THREAT_LEVEL GetCurrentThreatLevel() const;

    // Automated mitigation
    bool EnableAutoMitigation(bool enable);
    void SetMitigationPolicy(HIC_THREAT_LEVEL triggerLevel, HIC_MISSION_TYPE mitigationMission);
    
    // Pre-scan
    bool RunPreScan(HIC_THREAT_ASSESSMENT& outAssessment);
    
    // Monitoring loop (call periodically or run in background thread)
    void StartMonitoring(uint32_t intervalMs = 5000);
    void StopMonitoring();
    
    // Callbacks
    void SetThreatLevelChangedCallback(ThreatLevelChangedCallback callback);

    // Manual triggers
    bool TriggerReprofiling(uint64_t correlationId = 0);
    bool TriggerEmergencyRollback(uint64_t correlationId = 0);

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

// ============================================================================
// High-level convenience API (one-liners for common operations)
// ============================================================================
namespace HicClient {

// One-shot operations (blocking)
HICCLIENT_API bool ApplyIdentitySpoofing(const std::string& profileName = "default", uint32_t timeoutMs = 30000);
HICCLIENT_API bool SetStealthMode(HIC_STEALTH_LEVEL level, uint32_t timeoutMs = 30000);
HICCLIENT_API bool EmergencyRollback(uint32_t timeoutMs = 10000);
HICCLIENT_API bool ReprofileHardware(uint32_t timeoutMs = 60000);

// Health check
struct SystemHealth {
    bool DriverConnected;
    bool HypervisorActive;
    HIC_THREAT_LEVEL ThreatLevel;
    HIC_STEALTH_LEVEL ActiveStealthLevel;
    uint64_t UptimeSeconds;
    uint64_t TotalMissionsCompleted;
    uint64_t TotalMissionsFailed;
    bool OverThreshold;
    std::string LastError;
};
HICCLIENT_API bool GetSystemHealth(SystemHealth& outHealth);

// Version
HICCLIENT_API uint32_t GetVersion();
HICCLIENT_API const char* GetVersionString();

} // namespace HicClient

#ifdef __cplusplus
extern "C" {
#endif

// C-compatible API for non-C++ consumers
HICCLIENT_API void* HicMissionManager_Create();
HICCLIENT_API void HicMissionManager_Destroy(void* handle);
HICCLIENT_API bool HicMissionManager_Initialize(void* handle);
HICCLIENT_API bool HicMissionManager_SubmitMission(void* handle, const HIC_MISSION_REQUEST* request, uint64_t* outMissionId);
HICCLIENT_API bool HicMissionManager_WaitForMission(void* handle, uint64_t missionId, HIC_MISSION_STATUS* outStatus, uint32_t timeoutMs);

HICCLIENT_API void* HicTelemetryClient_Create();
HICCLIENT_API void HicTelemetryClient_Destroy(void* handle);
HICCLIENT_API bool HicTelemetryClient_Initialize(void* handle, HANDLE deviceHandle);
HICCLIENT_API bool HicTelemetryClient_QueryEvents(void* handle, uint64_t correlationId, HIC_TELEMETRY_EVENT* outEvents, uint32_t maxEvents, uint32_t* outCount);

HICCLIENT_API void* HicProfileManager_Create();
HICCLIENT_API void HicProfileManager_Destroy(void* handle);
HICCLIENT_API bool HicProfileManager_Initialize(void* handle, const wchar_t* configPath);
HICCLIENT_API bool HicProfileManager_SaveProfile(void* handle, const HIC_PROFILE_CONFIG* profile);
HICCLIENT_API bool HicProfileManager_LoadProfile(void* handle, const char* name, HIC_PROFILE_CONFIG* outProfile);

HICCLIENT_API void* HicPolicyEngine_Create();
HICCLIENT_API void HicPolicyEngine_Destroy(void* handle);
HICCLIENT_API bool HicPolicyEngine_Initialize(void* handle, void* missionMgr, void* telemetryClient, void* profileMgr);
HICCLIENT_API HIC_THREAT_ASSESSMENT HicPolicyEngine_AssessThreats(void* handle);

#ifdef __cplusplus
}
#endif