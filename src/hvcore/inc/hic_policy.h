// ============================================================================
// hic_policy.h — Policy Engine for Threat Assessment & Automated Mitigation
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
#include <functional>

// Forward declarations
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

// Threat assessment result
typedef struct _HIC_THREAT_ASSESSMENT {
    HIC_THREAT_LEVEL Level;
    char DetectedTools[20][128];
    uint32_t ToolCount;
    BOOLEAN AnalysisToolsPresent;
    BOOLEAN DebuggerPresent;
    BOOLEAN HypervisorDetected;
    BOOLEAN SuspiciousDrivers;
    BOOLEAN NetworkAnomaly;
    BOOLEAN TimingAnomaly;
    uint64_t SystemLatencyBaseline;
    uint64_t CurrentLatencyDeviation;
    char Recommendations[10][256];
    uint32_t RecommendationCount;
    HIC_STEALTH_LEVEL RecommendedStealthLevel;
    uint64_t Timestamp;
} HIC_THREAT_ASSESSMENT, *PHIC_THREAT_ASSESSMENT;

// Mitigation policy entry
typedef struct _HIC_MITIGATION_POLICY {
    HIC_THREAT_LEVEL TriggerLevel;
    HIC_MISSION_TYPE MitigationMission;
    HIC_STEALTH_LEVEL TargetStealthLevel;
    uint32_t CooldownMs;          // Minimum time between triggers
    BOOLEAN Enabled;
} HIC_MITIGATION_POLICY, *PHIC_MITIGATION_POLICY;

// Callback types
typedef void (*HicThreatLevelChangedCallback)(HIC_THREAT_LEVEL newLevel, void* context);
typedef void (*HicMitigationTriggeredCallback)(HIC_THREAT_LEVEL level, HIC_MISSION_TYPE mission, void* context);
typedef void (*HicAnomalyDetectedCallback)(const char* anomalyType, const char* details, void* context);

#ifdef __cplusplus
extern "C" {
#endif

// Opaque handle
typedef void* HIC_POLICY_HANDLE;

HICCLIENT_API HIC_POLICY_HANDLE HicPolicy_Create();
HICCLIENT_API void HicPolicy_Destroy(HIC_POLICY_HANDLE handle);

// Initialization
HICCLIENT_API bool HicPolicy_Initialize(HIC_POLICY_HANDLE handle, 
                                         void* missionManager, 
                                         void* telemetryClient, 
                                         void* profileManager);
HICCLIENT_API void HicPolicy_Shutdown(HIC_POLICY_HANDLE handle);

// Threat Assessment
HICCLIENT_API HIC_THREAT_ASSESSMENT HicPolicy_AssessThreats(HIC_POLICY_HANDLE handle);
HICCLIENT_API HIC_THREAT_LEVEL HicPolicy_GetCurrentThreatLevel(HIC_POLICY_HANDLE handle);
HICCLIENT_API bool HicPolicy_RunPreScan(HIC_POLICY_HANDLE handle, HIC_THREAT_ASSESSMENT* outAssessment);

// Automated Mitigation
HICCLIENT_API bool HicPolicy_EnableAutoMitigation(HIC_POLICY_HANDLE handle, bool enable);
HICCLIENT_API bool HicPolicy_SetMitigationPolicy(HIC_POLICY_HANDLE handle, const HIC_MITIGATION_POLICY* policy);
HICCLIENT_API bool HicPolicy_GetMitigationPolicy(HIC_POLICY_HANDLE handle, HIC_THREAT_LEVEL level, HIC_MITIGATION_POLICY* outPolicy);
HICCLIENT_API bool HicPolicy_ResetMitigationPolicies(HIC_POLICY_HANDLE handle);

// Manual Triggers
HICCLIENT_API bool HicPolicy_TriggerReprofiling(HIC_POLICY_HANDLE handle, uint64_t correlationId);
HICCLIENT_API bool HicPolicy_TriggerEmergencyRollback(HIC_POLICY_HANDLE handle, uint64_t correlationId);
HICCLIENT_API bool HicPolicy_TriggerStealthSwitch(HIC_POLICY_HANDLE handle, HIC_STEALTH_LEVEL level, uint64_t correlationId);

// Monitoring
HICCLIENT_API bool HicPolicy_StartMonitoring(HIC_POLICY_HANDLE handle, uint32_t intervalMs);
HICCLIENT_API void HicPolicy_StopMonitoring(HIC_POLICY_HANDLE handle);
HICCLIENT_API bool HicPolicy_IsMonitoring(HIC_POLICY_HANDLE handle);

// Callbacks
HICCLIENT_API void HicPolicy_SetThreatLevelCallback(HIC_POLICY_HANDLE handle, HicThreatLevelChangedCallback callback, void* context);
HICCLIENT_API void HicPolicy_SetMitigationCallback(HIC_POLICY_HANDLE handle, HicMitigationTriggeredCallback callback, void* context);
HICCLIENT_API void HicPolicy_SetAnomalyCallback(HIC_POLICY_HANDLE handle, HicAnomalyDetectedCallback callback, void* context);

// Telemetry-based anomaly detection
HICCLIENT_API bool HicPolicy_EnableTelemetryAnomalyDetection(HIC_POLICY_HANDLE handle, bool enable);
HICCLIENT_API void HicPolicy_SetLatencyThreshold(HIC_POLICY_HANDLE handle, uint64_t maxLatencyCycles);
HICCLIENT_API void HicPolicy_SetErrorRateThreshold(HIC_POLICY_HANDLE handle, double maxErrorRate);

#ifdef __cplusplus
}

// C++ Wrapper
#include <memory>
#include <chrono>

namespace HicPolicy {

class HICCLIENT_API Engine {
public:
    Engine();
    ~Engine();

    bool Initialize(class HicMissionManager* missionMgr, 
                    class HicTelemetryClient* telemetryClient, 
                    class HicProfileManager* profileMgr);
    void Shutdown();

    // Threat Assessment
    HIC_THREAT_ASSESSMENT AssessThreats();
    HIC_THREAT_LEVEL GetCurrentThreatLevel() const;
    bool RunPreScan(HIC_THREAT_ASSESSMENT& outAssessment);

    // Automated Mitigation
    bool EnableAutoMitigation(bool enable);
    void SetMitigationPolicy(HIC_THREAT_LEVEL triggerLevel, HIC_MISSION_TYPE mitigationMission, HIC_STEALTH_LEVEL targetLevel = HIC_STEALTH_EXTREME);
    void SetMitigationCooldown(HIC_THREAT_LEVEL level, std::chrono::milliseconds cooldown);
    void ResetMitigationPolicies();

    // Manual Triggers
    bool TriggerReprofiling(uint64_t correlationId = 0);
    bool TriggerEmergencyRollback(uint64_t correlationId = 0);
    bool TriggerStealthSwitch(HIC_STEALTH_LEVEL level, uint64_t correlationId = 0);

    // Monitoring
    void StartMonitoring(std::chrono::milliseconds interval = std::chrono::seconds(5));
    void StopMonitoring();
    bool IsMonitoring() const;

    // Callbacks (C++ style)
    using ThreatCallback = std::function<void(HIC_THREAT_LEVEL)>;
    using MitigationCallback = std::function<void(HIC_THREAT_LEVEL, HIC_MISSION_TYPE)>;
    using AnomalyCallback = std::function<void(const std::string&, const std::string&)>;

    void SetThreatLevelCallback(ThreatCallback callback);
    void SetMitigationCallback(MitigationCallback callback);
    void SetAnomalyCallback(AnomalyCallback callback);

    // Telemetry Anomaly Detection
    void EnableTelemetryAnomalyDetection(bool enable);
    void SetLatencyThreshold(uint64_t maxLatencyCycles);
    void SetErrorRateThreshold(double maxErrorRate);

private:
    HIC_POLICY_HANDLE m_handle;
};

} // namespace HicPolicy

#endif // __cplusplus