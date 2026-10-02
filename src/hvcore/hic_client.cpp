// ============================================================================
// hic_client.cpp — HicClient SDK Implementation
// Sprint 7: User-mode SDK & Persistence Layer
// ============================================================================
#include "hic_client.h"
#include "hvcore.h"  // For IOCTL definitions
#include <windows.h>
#include <winioctl.h>
#include <bcrypt.h>
#include <json/json.h>  // Using jsoncpp or similar
#include <fstream>
#include <sstream>
#include <iomanip>
#include <algorithm>
#include <random>
#include <thread>
#include <condition_variable>
#include <queue>
#include <unordered_map>

#pragma comment(lib, "bcrypt.lib")

// ============================================================================
// IOCTL Definitions (from hvcore.h - Sprint 6)
// ============================================================================
#define IOCTL_HV_MISSION_SUBMIT           CTL_CODE(FILE_DEVICE_UNKNOWN, 0xD00, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_HV_MISSION_GET_STATUS       CTL_CODE(FILE_DEVICE_UNKNOWN, 0xD01, METHOD_BUFFERED, FILE_READ_DATA)
#define IOCTL_HV_MISSION_WAIT             CTL_CODE(FILE_DEVICE_UNKNOWN, 0xD02, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_HV_MISSION_CANCEL           CTL_CODE(FILE_DEVICE_UNKNOWN, 0xD03, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_HV_MISSION_BUILD_COMPOSITE  CTL_CODE(FILE_DEVICE_UNKNOWN, 0xD04, METHOD_BUFFERED, FILE_WRITE_DATA)

#define IOCTL_HV_TELEMETRY_QUERY          CTL_CODE(FILE_DEVICE_UNKNOWN, 0xD10, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_HV_TELEMETRY_GET_STATS      CTL_CODE(FILE_DEVICE_UNKNOWN, 0xD11, METHOD_BUFFERED, FILE_READ_DATA)
#define IOCTL_HV_TELEMETRY_GET_CORRELATION CTL_CODE(FILE_DEVICE_UNKNOWN, 0xD12, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_HV_TELEMETRY_ANALYZE_MISSION CTL_CODE(FILE_DEVICE_UNKNOWN, 0xD13, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_HV_TELEMETRY_CONFIG         CTL_CODE(FILE_DEVICE_UNKNOWN, 0xD14, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_HV_TELEMETRY_FLUSH          CTL_CODE(FILE_DEVICE_UNKNOWN, 0xD15, METHOD_BUFFERED, FILE_WRITE_DATA)

#define HICCLIENT_DEVICE_PATH L"\\\\.\\HvCoreCtl"

// ============================================================================
// Internal Structures
// ============================================================================
typedef struct _HIC_MISSION_WAIT_REQUEST {
    uint64_t MissionId;
    uint32_t TimeoutMs;
    uint32_t Reserved;
} HIC_MISSION_WAIT_REQUEST;

typedef struct _HIC_MISSION_BUILD_REQUEST {
    HIC_MISSION_TYPE CompositeType;
    uint64_t CorrelationId;
    uint32_t Profile;  // AD_STEALTH_PROFILE for profile switch
    uint32_t Reserved[3];
} HIC_MISSION_BUILD_REQUEST;

typedef struct _HIC_TELEMETRY_QUERY {
    uint64_t CorrelationId;
    uint64_t MissionId;
    uint32_t OperationType;
    uint64_t StartTime;
    uint64_t EndTime;
    uint32_t MaxEvents;
    uint32_t Reserved;
} HIC_TELEMETRY_QUERY;

typedef struct _HIC_TELEMETRY_STATS {
    uint64_t TotalEvents;
    uint64_t EventsByType[16];
    uint64_t EventsBySeverity[5];
    uint64_t AvgLatencyCycles;
    uint64_t MaxLatencyCycles;
    uint32_t ActiveCorrelations;
    uint32_t BufferUtilizationPercent;
} HIC_TELEMETRY_STATS;

typedef struct _HIC_TELEMETRY_CONFIG {
    BOOLEAN Enabled;
    BOOLEAN OverwriteMode;
    uint32_t MinSeverity;
    uint8_t Reserved[4];
} HIC_TELEMETRY_CONFIG;

// ============================================================================
// Helper Functions
// ============================================================================
static uint64_t GenerateCorrelationId() {
    static std::atomic<uint64_t> counter(1);
    uint64_t tick = GetTickCount64();
    return (tick << 32) | (counter++ & 0xFFFFFFFF);
}

static bool DeviceIoControlSync(HANDLE hDevice, DWORD ioctl, void* inBuf, DWORD inSize, void* outBuf, DWORD outSize, DWORD* pBytesReturned = nullptr) {
    DWORD bytesReturned = 0;
    BOOL result = DeviceIoControl(hDevice, ioctl, inBuf, inSize, outBuf, outSize, &bytesReturned, NULL);
    if (pBytesReturned) *pBytesReturned = bytesReturned;
    return result != FALSE;
}

// ============================================================================
// HicMissionManager Implementation
// ============================================================================
struct HicMissionManager::Impl {
    HANDLE hDevice = INVALID_HANDLE_VALUE;
    CRITICAL_SECTION csLock;
    MissionStatusCallback missionCallback;
    TelemetryEventCallback telemetryCallback;
    std::atomic<bool> connected{false};
    std::unordered_map<uint64_t, std::promise<HIC_MISSION_STATUS>> pendingWaits;
    std::mutex waitsMutex;
    std::thread pollingThread;
    std::atomic<bool> stopPolling{false};
    std::condition_variable cv;

    Impl() { InitializeCriticalSection(&csLock); }
    ~Impl() { DeleteCriticalSection(&csLock); }
};

HicMissionManager::HicMissionManager() : m_impl(std::make_unique<Impl>()) {}
HicMissionManager::~HicMissionManager() { Shutdown(); }

bool HicMissionManager::Initialize() {
    auto& impl = *m_impl;
    if (impl.connected) return true;

    impl.hDevice = CreateFileW(HICCLIENT_DEVICE_PATH, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (impl.hDevice == INVALID_HANDLE_VALUE) {
        return false;
    }
    impl.connected = true;

    // Start polling thread for async completion
    impl.stopPolling = false;
    impl.pollingThread = std::thread([this]() {
        auto& impl = *m_impl;
        while (!impl.stopPolling) {
            // Poll for mission completions
            std::unique_lock<std::mutex> lock(impl.waitsMutex);
            if (impl.pendingWaits.empty()) {
                impl.cv.wait_for(lock, std::chrono::milliseconds(100), [&]() { return impl.stopPolling || !impl.pendingWaits.empty(); });
                continue;
            }

            // Check status of pending missions
            std::vector<uint64_t> toCheck;
            for (auto& kv : impl.pendingWaits) {
                toCheck.push_back(kv.first);
            }
            lock.unlock();

            for (uint64_t missionId : toCheck) {
                HIC_MISSION_STATUS status = {0};
                if (GetMissionStatus(missionId, status)) {
                    if (status.State == HIC_MISSION_STATE_COMMITTED || 
                        status.State == HIC_MISSION_STATE_ROLLED_BACK || 
                        status.State == HIC_MISSION_STATE_FAILED ||
                        status.State == HIC_MISSION_STATE_CANCELLED) {
                        
                        lock.lock();
                        auto it = impl.pendingWaits.find(missionId);
                        if (it != impl.pendingWaits.end()) {
                            it->second.set_value(status);
                            impl.pendingWaits.erase(it);
                        }
                        lock.unlock();

                        if (impl.missionCallback) {
                            impl.missionCallback(status);
                        }
                    }
                }
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
    });

    return true;
}

void HicMissionManager::Shutdown() {
    auto& impl = *m_impl;
    if (!impl.connected) return;

    impl.stopPolling = true;
    impl.cv.notify_all();
    if (impl.pollingThread.joinable()) {
        impl.pollingThread.join();
    }

    // Fail any pending waits
    std::lock_guard<std::mutex> lock(impl.waitsMutex);
    for (auto& kv : impl.pendingWaits) {
        HIC_MISSION_STATUS status = {0};
        status.State = HIC_MISSION_STATE_FAILED;
        status.ErrorCode = ERROR_CANCELLED;
        kv.second.set_value(status);
    }
    impl.pendingWaits.clear();

    CloseHandle(impl.hDevice);
    impl.hDevice = INVALID_HANDLE_VALUE;
    impl.connected = false;
}

bool HicMissionManager::IsConnected() const {
    return m_impl->connected;
}

bool HicMissionManager::SubmitMission(const HIC_MISSION_REQUEST& request, uint64_t* outMissionId) {
    auto& impl = *m_impl;
    if (!impl.connected) return false;

    EnterCriticalSection(&impl.csLock);
    HIC_MISSION_REQUEST req = request;
    if (req.CorrelationId == 0) req.CorrelationId = GenerateCorrelationId();
    
    BOOL result = DeviceIoControlSync(impl.hDevice, IOCTL_HV_MISSION_SUBMIT, &req, sizeof(req), outMissionId, sizeof(uint64_t));
    LeaveCriticalSection(&impl.csLock);
    return result != FALSE;
}

std::future<uint64_t> HicMissionManager::SubmitMissionAsync(const HIC_MISSION_REQUEST& request) {
    auto promise = std::make_shared<std::promise<uint64_t>>();
    std::future<uint64_t> future = promise->get_future();

    auto& impl = *m_impl;
    if (!impl.connected) {
        promise->set_value(0);
        return future;
    }

    // Submit in background
    std::thread([this, request, promise]() {
        uint64_t missionId = 0;
        if (SubmitMission(request, &missionId)) {
            promise->set_value(missionId);
        } else {
            promise->set_value(0);
        }
    }).detach();

    return future;
}

bool HicMissionManager::WaitForMission(uint64_t missionId, HIC_MISSION_STATUS& outStatus, uint32_t timeoutMs) {
    auto& impl = *m_impl;
    if (!impl.connected) return false;

    HIC_MISSION_WAIT_REQUEST req = { missionId, timeoutMs, 0 };
    return DeviceIoControlSync(impl.hDevice, IOCTL_HV_MISSION_WAIT, &req, sizeof(req), &outStatus, sizeof(outStatus)) != FALSE;
}

std::future<HIC_MISSION_STATUS> HicMissionManager::WaitForMissionAsync(uint64_t missionId, uint32_t timeoutMs) {
    auto promise = std::make_shared<std::promise<HIC_MISSION_STATUS>>();
    std::future<HIC_MISSION_STATUS> future = promise->get_future();

    auto& impl = *m_impl;
    {
        std::lock_guard<std::mutex> lock(impl.waitsMutex);
        impl.pendingWaits[missionId] = std::move(*promise);
    }
    impl.cv.notify_one();

    return future;
}

bool HicMissionManager::CancelMission(uint64_t missionId) {
    auto& impl = *m_impl;
    if (!impl.connected) return false;

    EnterCriticalSection(&impl.csLock);
    BOOL result = DeviceIoControlSync(impl.hDevice, IOCTL_HV_MISSION_CANCEL, &missionId, sizeof(missionId), NULL, 0);
    LeaveCriticalSection(&impl.csLock);
    return result != FALSE;
}

bool HicMissionManager::GetMissionStatus(uint64_t missionId, HIC_MISSION_STATUS& outStatus) {
    auto& impl = *m_impl;
    if (!impl.connected) return false;

    EnterCriticalSection(&impl.csLock);
    BOOL result = DeviceIoControlSync(impl.hDevice, IOCTL_HV_MISSION_GET_STATUS, &missionId, sizeof(missionId), &outStatus, sizeof(outStatus));
    LeaveCriticalSection(&impl.csLock);
    return result != FALSE;
}

std::vector<HIC_MISSION_STATUS> HicMissionManager::GetAllActiveMissions() {
    // Would need a new IOCTL to enumerate all missions
    return {};
}

void HicMissionManager::SetMissionStatusCallback(MissionStatusCallback callback) {
    m_impl->missionCallback = std::move(callback);
}

void HicMissionManager::SetTelemetryEventCallback(TelemetryEventCallback callback) {
    m_impl->telemetryCallback = std::move(callback);
}

// Composite mission builders
HIC_MISSION_REQUEST HicMissionManager::BuildSpoofDeviceIdentity(uint64_t correlationId) {
    HIC_MISSION_REQUEST req = {0};
    req.Type = HIC_MISSION_SPOOF_DEVICE_IDENTITY;
    strcpy_s(req.Name, "SpoofDeviceIdentity");
    req.CorrelationId = correlationId ? correlationId : GenerateCorrelationId();
    req.GlobalLatencyBudgetUs = 50000;  // 50ms total budget
    req.AutoRollbackOnFailure = TRUE;
    req.RequireVerification = TRUE;
    req.Priority = 0;  // High priority

    // Tasks will be filled by kernel based on composite type
    req.TaskCount = 0;
    return req;
}

HIC_MISSION_REQUEST HicMissionManager::BuildSpoofNetworkStack(uint64_t correlationId) {
    HIC_MISSION_REQUEST req = {0};
    req.Type = HIC_MISSION_SPOOF_NETWORK_STACK;
    strcpy_s(req.Name, "SpoofNetworkStack");
    req.CorrelationId = correlationId ? correlationId : GenerateCorrelationId();
    req.GlobalLatencyBudgetUs = 100000;  // 100ms
    req.AutoRollbackOnFailure = TRUE;
    req.RequireVerification = TRUE;
    req.Priority = 0;
    req.TaskCount = 0;
    return req;
}

HIC_MISSION_REQUEST HicMissionManager::BuildSpoofStorageStack(uint64_t correlationId) {
    HIC_MISSION_REQUEST req = {0};
    req.Type = HIC_MISSION_SPOOF_STORAGE_STACK;
    strcpy_s(req.Name, "SpoofStorageStack");
    req.CorrelationId = correlationId ? correlationId : GenerateCorrelationId();
    req.GlobalLatencyBudgetUs = 100000;
    req.AutoRollbackOnFailure = TRUE;
    req.RequireVerification = TRUE;
    req.Priority = 0;
    req.TaskCount = 0;
    return req;
}

HIC_MISSION_REQUEST HicMissionManager::BuildStealthProfileSwitch(HIC_STEALTH_LEVEL level, uint64_t correlationId) {
    HIC_MISSION_REQUEST req = {0};
    req.Type = HIC_MISSION_STEALTH_PROFILE_SWITCH;
    strcpy_s(req.Name, "StealthProfileSwitch");
    req.CorrelationId = correlationId ? correlationId : GenerateCorrelationId();
    req.GlobalLatencyBudgetUs = 20000;  // 20ms
    req.AutoRollbackOnFailure = TRUE;
    req.RequireVerification = TRUE;
    req.Priority = 0;
    req.TaskCount = 0;
    return req;
}

HIC_MISSION_REQUEST HicMissionManager::BuildHardwareReprofile(uint64_t correlationId) {
    HIC_MISSION_REQUEST req = {0};
    req.Type = HIC_MISSION_HARDWARE_REPROFILE;
    strcpy_s(req.Name, "HardwareReprofile");
    req.CorrelationId = correlationId ? correlationId : GenerateCorrelationId();
    req.GlobalLatencyBudgetUs = 500000;  // 500ms
    req.AutoRollbackOnFailure = TRUE;
    req.RequireVerification = TRUE;
    req.Priority = 1;  // Normal priority
    req.TaskCount = 0;
    return req;
}

HIC_MISSION_REQUEST HicMissionManager::BuildEmergencyRollback(uint64_t correlationId) {
    HIC_MISSION_REQUEST req = {0};
    req.Type = HIC_MISSION_EMERGENCY_ROLLBACK;
    strcpy_s(req.Name, "EmergencyRollback");
    req.CorrelationId = correlationId ? correlationId : GenerateCorrelationId();
    req.GlobalLatencyBudgetUs = 10000;  // 10ms - fast!
    req.AutoRollbackOnFailure = FALSE;  // Already a rollback
    req.RequireVerification = FALSE;
    req.Priority = 0;  // Highest priority
    req.TaskCount = 0;
    return req;
}

// ============================================================================
// HicTelemetryClient Implementation
// ============================================================================
struct HicTelemetryClient::Impl {
    HANDLE hDevice = INVALID_HANDLE_VALUE;
    TelemetryEventCallback eventCallback;
    std::atomic<bool> initialized{false};
    std::thread streamingThread;
    std::atomic<bool> stopStreaming{false};
    HIC_TELEMETRY_SEVERITY minSeverity = HIC_TELEMETRY_INFO;

    Impl() {}
    ~Impl() {}
};

HicTelemetryClient::HicTelemetryClient() : m_impl(std::make_unique<Impl>()) {}
HicTelemetryClient::~HicTelemetryClient() { Shutdown(); }

bool HicTelemetryClient::Initialize(HANDLE deviceHandle) {
    auto& impl = *m_impl;
    if (impl.initialized) return true;

    if (deviceHandle) {
        impl.hDevice = deviceHandle;
    } else {
        impl.hDevice = CreateFileW(HICCLIENT_DEVICE_PATH, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
        if (impl.hDevice == INVALID_HANDLE_VALUE) return false;
    }
    impl.initialized = true;
    return true;
}

void HicTelemetryClient::Shutdown() {
    auto& impl = *m_impl;
    if (!impl.initialized) return;

    StopStreaming();
    if (impl.hDevice != INVALID_HANDLE_VALUE) {
        CloseHandle(impl.hDevice);
        impl.hDevice = INVALID_HANDLE_VALUE;
    }
    impl.initialized = false;
}

std::vector<HIC_TELEMETRY_EVENT> HicTelemetryClient::QueryEvents(uint64_t correlationId, uint64_t missionId, HIC_TELEMETRY_OP_TYPE opType, uint64_t startTime, uint64_t endTime, uint32_t maxEvents) {
    auto& impl = *m_impl;
    if (!impl.initialized) return {};

    HIC_TELEMETRY_QUERY query = {0};
    query.CorrelationId = correlationId;
    query.MissionId = missionId;
    query.OperationType = (opType == (HIC_TELEMETRY_OP_TYPE)-1) ? 0xFFFFFFFF : (uint32_t)opType;
    query.StartTime = startTime;
    query.EndTime = endTime;
    query.MaxEvents = maxEvents;

    std::vector<HIC_TELEMETRY_EVENT> events(maxEvents);
    DWORD bytesReturned = 0;
    if (!DeviceIoControlSync(impl.hDevice, IOCTL_HV_TELEMETRY_QUERY, &query, sizeof(query), events.data(), (DWORD)(events.size() * sizeof(HIC_TELEMETRY_EVENT)), &bytesReturned)) {
        return {};
    }

    size_t count = bytesReturned / sizeof(HIC_TELEMETRY_EVENT);
    events.resize(count);
    return events;
}

bool HicTelemetryClient::GetCorrelationContext(uint64_t correlationId, HIC_CORRELATION_CONTEXT& outContext) {
    auto& impl = *m_impl;
    if (!impl.initialized) return false;

    return DeviceIoControlSync(impl.hDevice, IOCTL_HV_TELEMETRY_GET_CORRELATION, &correlationId, sizeof(correlationId), &outContext, sizeof(outContext)) != FALSE;
}

std::string HicTelemetryClient::AnalyzeMission(uint64_t missionId) {
    auto& impl = *m_impl;
    if (!impl.initialized) return "Not initialized";

    char buffer[4096] = {0};
    DWORD bytesReturned = 0;
    if (!DeviceIoControlSync(impl.hDevice, IOCTL_HV_TELEMETRY_ANALYZE_MISSION, &missionId, sizeof(missionId), buffer, sizeof(buffer), &bytesReturned)) {
        return "Analysis failed";
    }
    return std::string(buffer);
}

std::string HicTelemetryClient::AnalyzeCorrelation(uint64_t correlationId) {
    HIC_CORRELATION_CONTEXT ctx = {0};
    if (!GetCorrelationContext(correlationId, ctx)) return "Failed to get correlation context";

    std::ostringstream oss;
    oss << "=== Correlation Analysis ===\n";
    oss << "Correlation ID: 0x" << std::hex << ctx.CorrelationId << std::dec << "\n";
    oss << "Mission ID: 0x" << std::hex << ctx.MissionId << std::dec << "\n";
    oss << "Event Count: " << ctx.EventCount << "\n";
    oss << "Error Count: " << ctx.ErrorCount << "\n";
    oss << "Warning Count: " << ctx.WarningCount << "\n";
    oss << "Total Latency: " << ctx.TotalLatencyCycles << " cycles\n";
    oss << "Max Latency: " << ctx.MaxLatencyCycles << " cycles\n";
    oss << "Components Touched: " << ctx.ComponentCount << "\n";
    if (ctx.RootCause[0]) oss << "Root Cause: " << ctx.RootCause << "\n";
    return oss.str();
}

bool HicTelemetryClient::GetStats(TelemetryStats& outStats) {
    auto& impl = *m_impl;
    if (!impl.initialized) return false;

    HIC_TELEMETRY_STATS stats = {0};
    if (!DeviceIoControlSync(impl.hDevice, IOCTL_HV_TELEMETRY_GET_STATS, NULL, 0, &stats, sizeof(stats))) {
        return false;
    }

    outStats.TotalEvents = stats.TotalEvents;
    memcpy(outStats.EventsByType, stats.EventsByType, sizeof(stats.EventsByType));
    memcpy(outStats.EventsBySeverity, stats.EventsBySeverity, sizeof(stats.EventsBySeverity));
    outStats.AvgLatencyCycles = stats.AvgLatencyCycles;
    outStats.MaxLatencyCycles = stats.MaxLatencyCycles;
    outStats.ActiveCorrelations = stats.ActiveCorrelations;
    outStats.BufferUtilizationPercent = stats.BufferUtilizationPercent;
    return true;
}

void HicTelemetryClient::SetEnabled(bool enabled) {
    auto& impl = *m_impl;
    if (!impl.initialized) return;

    HIC_TELEMETRY_CONFIG cfg = { enabled, true, impl.minSeverity, {0} };
    DeviceIoControlSync(impl.hDevice, IOCTL_HV_TELEMETRY_CONFIG, &cfg, sizeof(cfg), NULL, 0);
}

void HicTelemetryClient::SetSeverityFilter(HIC_TELEMETRY_SEVERITY minSeverity) {
    m_impl->minSeverity = minSeverity;
    SetEnabled(true);  // Re-apply config
}

void HicTelemetryClient::Flush() {
    auto& impl = *m_impl;
    if (!impl.initialized) return;
    DeviceIoControlSync(impl.hDevice, IOCTL_HV_TELEMETRY_FLUSH, NULL, 0, NULL, 0);
}

void HicTelemetryClient::SetEventCallback(TelemetryEventCallback callback) {
    m_impl->eventCallback = std::move(callback);
}

// ============================================================================
// HicProfileManager Implementation
// ============================================================================
struct HicProfileManager::Impl {
    std::wstring configPath;
    BCRYPT_ALG_HANDLE hAlg = NULL;
    BCRYPT_KEY_HANDLE hKey = NULL;
    std::mutex mutex;
    std::string activeProfile;
    bool initialized = false;

    Impl() {}
    ~Impl() { Cleanup(); }

    void Cleanup() {
        if (hKey) BCryptDestroyKey(hKey);
        if (hAlg) BCryptCloseAlgorithmProvider(hAlg, 0);
        hKey = NULL;
        hAlg = NULL;
    }

    bool InitCrypto() {
        if (hAlg) return true;
        NTSTATUS status = BCryptOpenAlgorithmProvider(&hAlg, BCRYPT_AES_ALGORITHM, NULL, 0);
        if (!NT_SUCCESS(status)) return false;
        status = BCryptSetProperty(hAlg, BCRYPT_CHAINING_MODE, (PUCHAR)BCRYPT_CHAIN_MODE_CBC, sizeof(BCRYPT_CHAIN_MODE_CBC), 0);
        if (!NT_SUCCESS(status)) { BCryptCloseAlgorithmProvider(hAlg, 0); hAlg = NULL; return false; }
        return true;
    }

    bool SetKey(const uint8_t* key, size_t keyLen) {
        if (!InitCrypto()) return false;
        if (hKey) BCryptDestroyKey(hKey);
        NTSTATUS status = BCryptGenerateSymmetricKey(hAlg, &hKey, NULL, 0, (PUCHAR)key, (ULONG)keyLen, 0);
        return NT_SUCCESS(status);
    }

    bool DeriveKey(const std::wstring& password) {
        // PBKDF2 via BCrypt - simplified
        uint8_t key[32] = {0};
        // In production, use proper PBKDF2 with salt
        std::hash<std::wstring> hasher;
        size_t hash = hasher(password);
        memcpy(key, &hash, sizeof(size_t));
        return SetKey(key, 32);
    }

    std::wstring GetProfilePath(const std::string& name) {
        std::wstring wname(name.begin(), name.end());
        return configPath + L"\\" + wname + L".hicprofile";
    }

    bool ComputeHmac(const uint8_t* data, size_t len, uint8_t* outHmac) {
        // Simplified HMAC-SHA256
        BCRYPT_ALG_HANDLE hHashAlg = NULL;
        BCRYPT_HASH_HANDLE hHash = NULL;
        NTSTATUS status = BCryptOpenAlgorithmProvider(&hHashAlg, BCRYPT_SHA256_ALGORITHM, NULL, 0);
        if (!NT_SUCCESS(status)) return false;
        status = BCryptCreateHash(hHashAlg, &hHash, NULL, 0, (PUCHAR)hKey, (ULONG)32, 0);
        if (NT_SUCCESS(status)) {
            status = BCryptHashData(hHash, (PUCHAR)data, (ULONG)len, 0);
            if (NT_SUCCESS(status)) {
                status = BCryptFinishHash(hHash, outHmac, 32, 0);
            }
        }
        if (hHash) BCryptDestroyHash(hHash);
        if (hHashAlg) BCryptCloseAlgorithmProvider(hHashAlg, 0);
        return NT_SUCCESS(status);
    }

    bool VerifyHmac(const uint8_t* data, size_t len, const uint8_t* expectedHmac) {
        uint8_t computed[32];
        if (!ComputeHmac(data, len, computed)) return false;
        return memcmp(computed, expectedHmac, 32) == 0;
    }

    bool EncryptData(const uint8_t* plain, size_t plainLen, std::vector<uint8_t>& outCipher) {
        if (!hKey) return false;
        uint8_t iv[16]; RtlGenRandom(iv, 16);
        ULONG resultLen = 0;
        NTSTATUS status = BCryptEncrypt(hKey, (PUCHAR)plain, (ULONG)plainLen, NULL, iv, 16, NULL, 0, &resultLen, 0);
        if (!NT_SUCCESS(status)) return false;
        outCipher.resize(16 + resultLen);
        memcpy(outCipher.data(), iv, 16);
        status = BCryptEncrypt(hKey, (PUCHAR)plain, (ULONG)plainLen, NULL, iv, 16, outCipher.data() + 16, resultLen, &resultLen, 0);
        return NT_SUCCESS(status);
    }

    bool DecryptData(const uint8_t* cipher, size_t cipherLen, std::vector<uint8_t>& outPlain) {
        if (!hKey || cipherLen < 16) return false;
        uint8_t iv[16]; memcpy(iv, cipher, 16);
        ULONG resultLen = 0;
        NTSTATUS status = BCryptDecrypt(hKey, (PUCHAR)(cipher + 16), (ULONG)(cipherLen - 16), NULL, iv, 16, NULL, 0, &resultLen, 0);
        if (!NT_SUCCESS(status)) return false;
        outPlain.resize(resultLen);
        status = BCryptDecrypt(hKey, (PUCHAR)(cipher + 16), (ULONG)(cipherLen - 16), NULL, iv, 16, outPlain.data(), resultLen, &resultLen, 0);
        return NT_SUCCESS(status);
    }
};

HicProfileManager::HicProfileManager() : m_impl(std::make_unique<Impl>()) {}
HicProfileManager::~HicProfileManager() { Shutdown(); }

bool HicProfileManager::Initialize(const std::wstring& configPath) {
    auto& impl = *m_impl;
    if (impl.initialized) return true;

    impl.configPath = configPath.empty() ? L"C:\\ProgramData\\HicClient\\Profiles" : configPath;
    CreateDirectoryW(impl.configPath.c_str(), NULL);

    // Generate or load encryption key
    if (!impl.InitCrypto()) return false;

    // Try to load key from secure storage (DPAPI would be better)
    // For now, derive from machine-specific data
    uint8_t key[32] = {0};
    HCRYPTPROV hProv = 0;
    if (CryptAcquireContext(&hProv, NULL, NULL, PROV_RSA_AES, CRYPT_VERIFYCONTEXT)) {
        CryptGenRandom(hProv, 32, key);
        CryptReleaseContext(hProv, 0);
    }
    impl.SetKey(key, 32);

    impl.initialized = true;
    return true;
}

void HicProfileManager::Shutdown() {
    m_impl->Cleanup();
    m_impl->initialized = false;
}

bool HicProfileManager::SaveProfile(const HIC_PROFILE_CONFIG& profile) {
    auto& impl = *m_impl;
    if (!impl.initialized) return false;

    std::lock_guard<std::mutex> lock(impl.mutex);

    // Compute HMAC of profile (excluding HMAC field itself)
    HIC_PROFILE_CONFIG profileCopy = profile;
    memset(profileCopy.Hmac, 0, 32);
    uint8_t hmac[32];
    if (!impl.ComputeHmac((uint8_t*)&profileCopy, sizeof(profileCopy) - 32, hmac)) return false;
    profileCopy.Hmac[0] = 1;  // Mark as valid
    memcpy(profileCopy.Hmac, hmac, 32);

    // Serialize to JSON then encrypt
    Json::Value root;
    root["name"] = profileCopy.Name;
    root["stealth_level"] = (int)profileCopy.StealthLevel;
    root["enable_msr"] = profileCopy.EnableMsrSpoofing;
    root["enable_cpuid"] = profileCopy.EnableCpuidSpoofing;
    root["enable_cr"] = profileCopy.EnableCrSpoofing;
    root["enable_ept_shadow"] = profileCopy.EnableEptShadow;
    root["enable_pci"] = profileCopy.EnablePciSpoofing;
    root["enable_smbios"] = profileCopy.EnableSmbiosSpoofing;
    root["enable_disk"] = profileCopy.EnableDiskSpoofing;
    root["enable_mac"] = profileCopy.EnableMacSpoofing;
    root["enable_tpm"] = profileCopy.EnableTpmMasking;
    root["latency_budget_us"] = profileCopy.LatencyBudgetUs;
    root["verification_timeout_ms"] = profileCopy.VerificationTimeoutMs;

    Json::StreamWriterBuilder builder;
    std::string json = Json::writeString(builder, root);

    std::vector<uint8_t> cipher;
    if (!impl.EncryptData((uint8_t*)json.c_str(), json.size() + 1, cipher)) return false;

    // Write to file
    std::wstring path = impl.GetProfilePath(profileCopy.Name);
    std::ofstream file(path, std::ios::binary);
    if (!file) return false;
    file.write((char*)cipher.data(), cipher.size());
    file.close();

    return true;
}

bool HicProfileManager::LoadProfile(const std::string& name, HIC_PROFILE_CONFIG& outProfile) {
    auto& impl = *m_impl;
    if (!impl.initialized) return false;

    std::lock_guard<std::mutex> lock(impl.mutex);

    std::wstring path = impl.GetProfilePath(name);
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file) return false;
    size_t size = file.tellg();
    file.seekg(0);
    std::vector<uint8_t> cipher(size);
    file.read((char*)cipher.data(), size);
    file.close();

    std::vector<uint8_t> plain;
    if (!impl.DecryptData(cipher.data(), cipher.size(), plain)) return false;

    // Parse JSON
    Json::CharReaderBuilder reader;
    Json::Value root;
    std::string errors;
    std::string json((char*)plain.data(), plain.size());
    std::istringstream iss(json);
    if (!Json::parseFromStream(reader, iss, &root, &errors)) return false;

    // Fill output
    memset(&outProfile, 0, sizeof(outProfile));
    strncpy_s(outProfile.Name, root["name"].asCString(), HIC_MISSION_NAME_LEN - 1);
    outProfile.StealthLevel = (HIC_STEALTH_LEVEL)root["stealth_level"].asInt();
    outProfile.EnableMsrSpoofing = root["enable_msr"].asBool();
    outProfile.EnableCpuidSpoofing = root["enable_cpuid"].asBool();
    outProfile.EnableCrSpoofing = root["enable_cr"].asBool();
    outProfile.EnableEptShadow = root["enable_ept_shadow"].asBool();
    outProfile.EnablePciSpoofing = root["enable_pci"].asBool();
    outProfile.EnableSmbiosSpoofing = root["enable_smbios"].asBool();
    outProfile.EnableDiskSpoofing = root["enable_disk"].asBool();
    outProfile.EnableMacSpoofing = root["enable_mac"].asBool();
    outProfile.EnableTpmMasking = root["enable_tpm"].asBool();
    outProfile.LatencyBudgetUs = root["latency_budget_us"].asUInt();
    outProfile.VerificationTimeoutMs = root["verification_timeout_ms"].asUInt();

    // Verify HMAC
    uint8_t expectedHmac[32];
    memcpy(expectedHmac, outProfile.Hmac, 32);
    memset(outProfile.Hmac, 0, 32);
    if (!impl.VerifyHmac((uint8_t*)&outProfile, sizeof(outProfile) - 32, expectedHmac)) {
        return false;  // Integrity check failed
    }

    return true;
}

bool HicProfileManager::DeleteProfile(const std::string& name) {
    auto& impl = *m_impl;
    if (!impl.initialized) return false;
    std::wstring path = impl.GetProfilePath(name);
    return DeleteFileW(path.c_str()) != FALSE;
}

std::vector<std::string> HicProfileManager::ListProfiles() {
    auto& impl = *m_impl;
    std::vector<std::string> result;
    if (!impl.initialized) return result;

    std::wstring searchPath = impl.configPath + L"\\*.hicprofile";
    WIN32_FIND_DATAW findData;
    HANDLE hFind = FindFirstFileW(searchPath.c_str(), &findData);
    if (hFind == INVALID_HANDLE_VALUE) return result;

    do {
        std::wstring wname(findData.cFileName);
        // Remove .hicprofile extension
        if (wname.size() > 11) {
            wname = wname.substr(0, wname.size() - 11);
            result.emplace_back(wname.begin(), wname.end());
        }
    } while (FindNextFileW(hFind, &findData));
    FindClose(hFind);
    return result;
}

bool HicProfileManager::SetActiveProfile(const std::string& name) {
    auto& impl = *m_impl;
    if (!impl.initialized) return false;

    HIC_PROFILE_CONFIG profile;
    if (!LoadProfile(name, profile)) return false;

    impl.activeProfile = name;
    return true;
}

std::string HicProfileManager::GetActiveProfileName() const {
    return m_impl->activeProfile;
}

bool HicProfileManager::ValidateProfile(const HIC_PROFILE_CONFIG& profile) {
    // Basic validation
    if (profile.Name[0] == 0) return false;
    if (profile.StealthLevel >= HIC_STEALTH_CUSTOM && profile.StealthLevel != HIC_STEALTH_CUSTOM) return false;
    if (profile.LatencyBudgetUs == 0) return false;
    return true;
}

bool HicProfileManager::VerifyIntegrity(const std::string& name) {
    HIC_PROFILE_CONFIG profile;
    return LoadProfile(name, profile);  // Load does HMAC verification
}

bool HicProfileManager::ExportProfile(const std::string& name, const std::wstring& filePath) {
    HIC_PROFILE_CONFIG profile;
    if (!LoadProfile(name, profile)) return false;

    Json::Value root;
    root["name"] = profile.Name;
    root["stealth_level"] = (int)profile.StealthLevel;
    root["enable_msr"] = profile.EnableMsrSpoofing;
    root["enable_cpuid"] = profile.EnableCpuidSpoofing;
    root["enable_cr"] = profile.EnableCrSpoofing;
    root["enable_ept_shadow"] = profile.EnableEptShadow;
    root["enable_pci"] = profile.EnablePciSpoofing;
    root["enable_smbios"] = profile.EnableSmbiosSpoofing;
    root["enable_disk"] = profile.EnableDiskSpoofing;
    root["enable_mac"] = profile.EnableMacSpoofing;
    root["enable_tpm"] = profile.EnableTpmMasking;
    root["latency_budget_us"] = profile.LatencyBudgetUs;
    root["verification_timeout_ms"] = profile.VerificationTimeoutMs;
    // Include HMAC for verification
    std::stringstream ss;
    ss << std::hex << std::setfill('0');
    for (int i = 0; i < 32; i++) ss << std::setw(2) << (int)profile.Hmac[i];
    root["hmac"] = ss.str();

    Json::StreamWriterBuilder builder;
    std::string json = Json::writeString(builder, root);

    std::ofstream file(filePath);
    if (!file) return false;
    file << json;
    return true;
}

bool HicProfileManager::ImportProfile(const std::wstring& filePath, std::string& outName) {
    std::ifstream file(filePath);
    if (!file) return false;
    std::string json((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());

    Json::CharReaderBuilder reader;
    Json::Value root;
    std::string errors;
    std::istringstream iss(json);
    if (!Json::parseFromStream(reader, iss, &root, &errors)) return false;

    HIC_PROFILE_CONFIG profile = {0};
    strncpy_s(profile.Name, root["name"].asCString(), HIC_MISSION_NAME_LEN - 1);
    profile.StealthLevel = (HIC_STEALTH_LEVEL)root["stealth_level"].asInt();
    profile.EnableMsrSpoofing = root["enable_msr"].asBool();
    profile.EnableCpuidSpoofing = root["enable_cpuid"].asBool();
    profile.EnableCrSpoofing = root["enable_cr"].asBool();
    profile.EnableEptShadow = root["enable_ept_shadow"].asBool();
    profile.EnablePciSpoofing = root["enable_pci"].asBool();
    profile.EnableSmbiosSpoofing = root["enable_smbios"].asBool();
    profile.EnableDiskSpoofing = root["enable_disk"].asBool();
    profile.EnableMacSpoofing = root["enable_mac"].asBool();
    profile.EnableTpmMasking = root["enable_tpm"].asBool();
    profile.LatencyBudgetUs = root["latency_budget_us"].asUInt();
    profile.VerificationTimeoutMs = root["verification_timeout_ms"].asUInt();

    // Parse HMAC
    std::string hmacStr = root["hmac"].asString();
    if (hmacStr.size() == 64) {
        for (int i = 0; i < 32; i++) {
            sscanf_s(hmacStr.substr(i * 2, 2).c_str(), "%2hhx", &profile.Hmac[i]);
        }
    }

    if (!ValidateProfile(profile)) return false;
    if (!SaveProfile(profile)) return false;

    outName = profile.Name;
    return true;
}

bool HicProfileManager::SetEncryptionKey(const uint8_t* key, size_t keyLen) {
    return m_impl->SetKey(key, keyLen);
}

bool HicProfileManager::DeriveKeyFromPassword(const std::wstring& password) {
    return m_impl->DeriveKey(password);
}

// ============================================================================
// HicPolicyEngine Implementation
// ============================================================================
struct HicPolicyEngine::Impl {
    HicMissionManager* missionMgr = nullptr;
    HicTelemetryClient* telemetryClient = nullptr;
    HicProfileManager* profileMgr = nullptr;
    std::atomic<bool> initialized{false};
    std::atomic<bool> autoMitigationEnabled{false};
    std::atomic<bool> monitoring{false};
    std::thread monitorThread;
    uint32_t monitorIntervalMs = 5000;
    HIC_THREAT_LEVEL currentThreatLevel = HIC_THREAT_NONE;
    std::unordered_map<HIC_THREAT_LEVEL, HIC_MISSION_TYPE> mitigationPolicy;
    ThreatLevelChangedCallback threatCallback;
    std::mutex mutex;

    Impl() {
        // Default mitigation policies
        mitigationPolicy[HIC_THREAT_LOW] = HIC_MISSION_STEALTH_PROFILE_SWITCH;
        mitigationPolicy[HIC_THREAT_MEDIUM] = HIC_MISSION_HARDWARE_REPROFILE;
        mitigationPolicy[HIC_THREAT_HIGH] = HIC_MISSION_EMERGENCY_ROLLBACK;
        mitigationPolicy[HIC_THREAT_CRITICAL] = HIC_MISSION_EMERGENCY_ROLLBACK;
    }
    ~Impl() { Shutdown(); }

    void Shutdown() {
        StopMonitoring();
    }
};

HicPolicyEngine::HicPolicyEngine() : m_impl(std::make_unique<Impl>()) {}
HicPolicyEngine::~HicPolicyEngine() { Shutdown(); }

bool HicPolicyEngine::Initialize(HicMissionManager* missionMgr, HicTelemetryClient* telemetryClient, HicProfileManager* profileMgr) {
    auto& impl = *m_impl;
    if (impl.initialized) return true;

    impl.missionMgr = missionMgr;
    impl.telemetryClient = telemetryClient;
    impl.profileMgr = profileMgr;
    impl.initialized = true;
    return true;
}

void HicPolicyEngine::Shutdown() {
    m_impl->Shutdown();
    m_impl->initialized = false;
}

HIC_THREAT_ASSESSMENT HicPolicyEngine::AssessThreats() {
    HIC_THREAT_ASSESSMENT assessment = {0};
    assessment.Level = HIC_THREAT_NONE;

    // Check for analysis tools (simplified)
    const char* suspiciousProcesses[] = {
        "ida64.exe", "x64dbg.exe", "ollydbg.exe", "windbg.exe",
        "procmon.exe", "procexp.exe", "regmon.exe", "filemon.exe",
        "vmwaretray.exe", "vboxservice.exe", "vboxtray.exe",
        "wireshark.exe", "fiddler.exe", "charles.exe"
    };

    HANDLE hSnapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (hSnapshot != INVALID_HANDLE_VALUE) {
        PROCESSENTRY32W pe = { sizeof(pe) };
        if (Process32FirstW(hSnapshot, &pe)) {
            do {
                std::wstring wname(pe.szExeFile);
                std::string name(wname.begin(), wname.end());
                std::transform(name.begin(), name.end(), name.begin(), ::tolower);
                
                for (const char* suspicious : suspiciousProcesses) {
                    if (name.find(suspicious) != std::string::npos) {
                        if (assessment.ToolCount < 10) {
                            strcpy_s(assessment.DetectedTools[assessment.ToolCount++], suspicious);
                        }
                        assessment.Level = std::max(assessment.Level, HIC_THREAT_MEDIUM);
                        assessment.AnalysisToolsPresent = TRUE;
                    }
                }
            } while (Process32NextW(hSnapshot, &pe));
        }
        CloseHandle(hSnapshot);
    }

    // Check for debugger
    assessment.DebuggerPresent = IsDebuggerPresent();
    if (assessment.DebuggerPresent) {
        assessment.Level = std::max(assessment.Level, HIC_THREAT_HIGH);
    }

    // Check for hypervisor (we are one, but check for nested)
    int cpuInfo[4];
    __cpuid(cpuInfo, 1);
    assessment.HypervisorDetected = (cpuInfo[2] & (1 << 31)) != 0;  // Hypervisor present bit
    if (assessment.HypervisorDetected && assessment.Level < HIC_THREAT_LOW) {
        assessment.Level = HIC_THREAT_LOW;
    }

    // Check for suspicious drivers (simplified - would need kernel enum)
    assessment.SuspiciousDrivers = FALSE;

    // Measure system latency baseline
    LARGE_INTEGER freq, start, end;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&start);
    Sleep(1);
    QueryPerformanceCounter(&end);
    assessment.SystemLatencyBaseline = (end.QuadPart - start.QuadPart) * 1000000 / freq.QuadPart;

    // Generate recommendations
    if (assessment.Level >= HIC_THREAT_MEDIUM) {
        strcpy_s(assessment.Recommendations[assessment.RecommendationCount++], "Switch to STEALTH_EXTREME profile");
        strcpy_s(assessment.Recommendations[assessment.RecommendationCount++], "Enable all spoofing modules");
        assessment.RecommendedStealthLevel = HIC_STEALTH_EXTREME;
    } else if (assessment.Level == HIC_THREAT_LOW) {
        strcpy_s(assessment.Recommendations[assessment.RecommendationCount++], "Switch to STEALTH_BALANCED profile");
        assessment.RecommendedStealthLevel = HIC_STEALTH_BALANCED;
    } else {
        strcpy_s(assessment.Recommendations[assessment.RecommendationCount++], "Maintain current profile");
        assessment.RecommendedStealthLevel = HIC_STEALTH_BALANCED;
    }

    return assessment;
}

HIC_THREAT_LEVEL HicPolicyEngine::GetCurrentThreatLevel() const {
    return m_impl->currentThreatLevel;
}

bool HicPolicyEngine::EnableAutoMitigation(bool enable) {
    m_impl->autoMitigationEnabled = enable;
    return true;
}

void HicPolicyEngine::SetMitigationPolicy(HIC_THREAT_LEVEL triggerLevel, HIC_MISSION_TYPE mitigationMission) {
    m_impl->mitigationPolicy[triggerLevel] = mitigationMission;
}

bool HicPolicyEngine::RunPreScan(HIC_THREAT_ASSESSMENT& outAssessment) {
    outAssessment = AssessThreats();
    return true;
}

void HicPolicyEngine::StartMonitoring(uint32_t intervalMs) {
    auto& impl = *m_impl;
    if (impl.monitoring) return;
    impl.monitorIntervalMs = intervalMs;
    impl.monitoring = true;
    impl.monitorThread = std::thread([this]() {
        auto& impl = *m_impl;
        while (impl.monitoring) {
            HIC_THREAT_ASSESSMENT assessment = AssessThreats();
            HIC_THREAT_LEVEL oldLevel = impl.currentThreatLevel.exchange(assessment.Level);

            if (oldLevel != assessment.Level && impl.threatCallback) {
                impl.threatCallback(assessment.Level);
            }

            // Auto-mitigation
            if (impl.autoMitigationEnabled && assessment.Level >= HIC_THREAT_MEDIUM) {
                auto it = impl.mitigationPolicy.find(assessment.Level);
                if (it != impl.mitigationPolicy.end() && impl.missionMgr) {
                    uint64_t correlationId = GenerateCorrelationId();
                    HIC_MISSION_REQUEST req;
                    switch (it->second) {
                        case HIC_MISSION_STEALTH_PROFILE_SWITCH:
                            req = HicMissionManager::BuildStealthProfileSwitch(assessment.RecommendedStealthLevel, correlationId);
                            break;
                        case HIC_MISSION_HARDWARE_REPROFILE:
                            req = HicMissionManager::BuildHardwareReprofile(correlationId);
                            break;
                        case HIC_MISSION_EMERGENCY_ROLLBACK:
                            req = HicMissionManager::BuildEmergencyRollback(correlationId);
                            break;
                        default:
                            continue;
                    }
                    impl.missionMgr->SubmitMission(req, nullptr);  // Fire and forget
                }
            }

            // Check telemetry for anomalies
            if (impl.telemetryClient) {
                HicTelemetryClient::TelemetryStats stats;
                if (impl.telemetryClient->GetStats(stats)) {
                    if (stats.BufferUtilizationPercent > 90) {
                        // Telemetry buffer nearly full - flush
                        impl.telemetryClient->Flush();
                    }
                }
            }

            std::this_thread::sleep_for(std::chrono::milliseconds(impl.monitorIntervalMs));
        }
    });
}

void HicPolicyEngine::StopMonitoring() {
    auto& impl = *m_impl;
    if (!impl.monitoring) return;
    impl.monitoring = false;
    if (impl.monitorThread.joinable()) {
        impl.monitorThread.join();
    }
}

void HicPolicyEngine::SetThreatLevelChangedCallback(ThreatLevelChangedCallback callback) {
    m_impl->threatCallback = std::move(callback);
}

bool HicPolicyEngine::TriggerReprofiling(uint64_t correlationId) {
    auto& impl = *m_impl;
    if (!impl.missionMgr) return false;
    HIC_MISSION_REQUEST req = HicMissionManager::BuildHardwareReprofile(correlationId ? correlationId : GenerateCorrelationId());
    uint64_t missionId;
    return impl.missionMgr->SubmitMission(req, &missionId);
}

bool HicPolicyEngine::TriggerEmergencyRollback(uint64_t correlationId) {
    auto& impl = *m_impl;
    if (!impl.missionMgr) return false;
    HIC_MISSION_REQUEST req = HicMissionManager::BuildEmergencyRollback(correlationId ? correlationId : GenerateCorrelationId());
    uint64_t missionId;
    return impl.missionMgr->SubmitMission(req, &missionId);
}

// ============================================================================
// High-level Convenience API
// ============================================================================
namespace HicClient {

bool ApplyIdentitySpoofing(const std::string& profileName, uint32_t timeoutMs) {
    HicMissionManager missionMgr;
    if (!missionMgr.Initialize()) return false;

    HicProfileManager profileMgr;
    if (!profileMgr.Initialize()) return false;

    HIC_PROFILE_CONFIG profile;
    if (!profileMgr.LoadProfile(profileName, profile)) return false;

    // Build and submit mission
    HIC_MISSION_REQUEST req = HicMissionManager::BuildSpoofDeviceIdentity();
    uint64_t missionId;
    if (!missionMgr.SubmitMission(req, &missionId)) return false;

    HIC_MISSION_STATUS status;
    return missionMgr.WaitForMission(missionId, status, timeoutMs) && status.State == HIC_MISSION_STATE_COMMITTED;
}

bool SetStealthMode(HIC_STEALTH_LEVEL level, uint32_t timeoutMs) {
    HicMissionManager missionMgr;
    if (!missionMgr.Initialize()) return false;

    HIC_MISSION_REQUEST req = HicMissionManager::BuildStealthProfileSwitch(level);
    uint64_t missionId;
    if (!missionMgr.SubmitMission(req, &missionId)) return false;

    HIC_MISSION_STATUS status;
    return missionMgr.WaitForMission(missionId, status, timeoutMs) && status.State == HIC_MISSION_STATE_COMMITTED;
}

bool EmergencyRollback(uint32_t timeoutMs) {
    HicMissionManager missionMgr;
    if (!missionMgr.Initialize()) return false;

    HIC_MISSION_REQUEST req = HicMissionManager::BuildEmergencyRollback();
    uint64_t missionId;
    if (!missionMgr.SubmitMission(req, &missionId)) return false;

    HIC_MISSION_STATUS status;
    return missionMgr.WaitForMission(missionId, status, timeoutMs) && status.State == HIC_MISSION_STATE_COMMITTED;
}

bool ReprofileHardware(uint32_t timeoutMs) {
    HicMissionManager missionMgr;
    if (!missionMgr.Initialize()) return false;

    HIC_MISSION_REQUEST req = HicMissionManager::BuildHardwareReprofile();
    uint64_t missionId;
    if (!missionMgr.SubmitMission(req, &missionId)) return false;

    HIC_MISSION_STATUS status;
    return missionMgr.WaitForMission(missionId, status, timeoutMs) && status.State == HIC_MISSION_STATE_COMMITTED;
}

bool GetSystemHealth(SystemHealth& outHealth) {
    HicMissionManager missionMgr;
    if (!missionMgr.Initialize()) {
        outHealth.DriverConnected = false;
        outHealth.LastError = "Failed to connect to driver";
        return false;
    }

    outHealth.DriverConnected = true;
    outHealth.HypervisorActive = true;  // Would check via status IOCTL
    
    HicPolicyEngine policyEngine;
    policyEngine.Initialize(&missionMgr, nullptr, nullptr);
    outHealth.ThreatLevel = policyEngine.GetCurrentThreatLevel();
    outHealth.ActiveStealthLevel = HIC_STEALTH_BALANCED;  // Would query actual

    outHealth.UptimeSeconds = GetTickCount64() / 1000;
    outHealth.TotalMissionsCompleted = 0;  // Would track
    outHealth.TotalMissionsFailed = 0;
    outHealth.OverThreshold = false;  // Would check telemetry
    outHealth.LastError = "";

    return true;
}

uint32_t GetVersion() {
    return (1 << 16) | (0 << 8) | 0;  // 1.0.0
}

const char* GetVersionString() {
    return "HicClient SDK 1.0.0 (Sprint 7)";
}

} // namespace HicClient

// ============================================================================
// C API Implementation
// ============================================================================
extern "C" {

void* HicMissionManager_Create() {
    return new HicMissionManager();
}

void HicMissionManager_Destroy(void* handle) {
    delete static_cast<HicMissionManager*>(handle);
}

bool HicMissionManager_Initialize(void* handle) {
    return static_cast<HicMissionManager*>(handle)->Initialize();
}

bool HicMissionManager_SubmitMission(void* handle, const HIC_MISSION_REQUEST* request, uint64_t* outMissionId) {
    return static_cast<HicMissionManager*>(handle)->SubmitMission(*request, outMissionId);
}

bool HicMissionManager_WaitForMission(void* handle, uint64_t missionId, HIC_MISSION_STATUS* outStatus, uint32_t timeoutMs) {
    return static_cast<HicMissionManager*>(handle)->WaitForMission(missionId, *outStatus, timeoutMs);
}

void* HicTelemetryClient_Create() {
    return new HicTelemetryClient();
}

void HicTelemetryClient_Destroy(void* handle) {
    delete static_cast<HicTelemetryClient*>(handle);
}

bool HicTelemetryClient_Initialize(void* handle, HANDLE deviceHandle) {
    return static_cast<HicTelemetryClient*>(handle)->Initialize(deviceHandle);
}

bool HicTelemetryClient_QueryEvents(void* handle, uint64_t correlationId, HIC_TELEMETRY_EVENT* outEvents, uint32_t maxEvents, uint32_t* outCount) {
    auto events = static_cast<HicTelemetryClient*>(handle)->QueryEvents(correlationId);
    uint32_t count = (uint32_t)std::min<size_t>(events.size(), maxEvents);
    memcpy(outEvents, events.data(), count * sizeof(HIC_TELEMETRY_EVENT));
    *outCount = count;
    return count > 0;
}

void* HicProfileManager_Create() {
    return new HicProfileManager();
}

void HicProfileManager_Destroy(void* handle) {
    delete static_cast<HicProfileManager*>(handle);
}

bool HicProfileManager_Initialize(void* handle, const wchar_t* configPath) {
    return static_cast<HicProfileManager*>(handle)->Initialize(configPath ? configPath : L"");
}

bool HicProfileManager_SaveProfile(void* handle, const HIC_PROFILE_CONFIG* profile) {
    return static_cast<HicProfileManager*>(handle)->SaveProfile(*profile);
}

bool HicProfileManager_LoadProfile(void* handle, const char* name, HIC_PROFILE_CONFIG* outProfile) {
    return static_cast<HicProfileManager*>(handle)->LoadProfile(name, *outProfile);
}

void* HicPolicyEngine_Create() {
    return new HicPolicyEngine();
}

void HicPolicyEngine_Destroy(void* handle) {
    delete static_cast<HicPolicyEngine*>(handle);
}

bool HicPolicyEngine_Initialize(void* handle, void* missionMgr, void* telemetryClient, void* profileMgr) {
    return static_cast<HicPolicyEngine*>(handle)->Initialize(
        static_cast<HicMissionManager*>(missionMgr),
        static_cast<HicTelemetryClient*>(telemetryClient),
        static_cast<HicProfileManager*>(profileMgr)
    );
}

HIC_THREAT_ASSESSMENT HicPolicyEngine_AssessThreats(void* handle) {
    return static_cast<HicPolicyEngine*>(handle)->AssessThreats();
}

} // extern "C"