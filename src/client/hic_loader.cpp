// ============================================================================
// hic_loader.cpp — HicLoader Implementation
// Sprint 11: Loader Integration & Deploy Preparation
// ============================================================================
#define HICLOADER_EXPORTS
#include "hic_loader.h"

#include <windows.h>
#include <winioctl.h>
#include <bcrypt.h>
#include <vector>
#include <string>
#include <sstream>
#include <iomanip>
#include <algorithm>
#include <ctime>

#pragma comment(lib, "bcrypt.lib")
#pragma comment(lib, "advapi32.lib")

// ============================================================================
// IOCTL Definitions (matching hvcore.h)
// ============================================================================
#define IOCTL_HV_START                       CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA00, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_HV_STOP                        CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA01, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_HV_STATUS                      CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA02, METHOD_BUFFERED, FILE_READ_DATA)
#define IOCTL_HV_MISSION_SUBMIT              CTL_CODE(FILE_DEVICE_UNKNOWN, 0xD00, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_HV_MISSION_GET_STATUS          CTL_CODE(FILE_DEVICE_UNKNOWN, 0xD01, METHOD_BUFFERED, FILE_READ_DATA)
#define IOCTL_HV_MISSION_WAIT                CTL_CODE(FILE_DEVICE_UNKNOWN, 0xD02, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_HV_MISSION_CANCEL              CTL_CODE(FILE_DEVICE_UNKNOWN, 0xD03, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_HV_MISSION_BUILD_COMPOSITE     CTL_CODE(FILE_DEVICE_UNKNOWN, 0xD04, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_HV_TELEMETRY_QUERY             CTL_CODE(FILE_DEVICE_UNKNOWN, 0xD10, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_HV_TELEMETRY_GET_STATS         CTL_CODE(FILE_DEVICE_UNKNOWN, 0xD11, METHOD_BUFFERED, FILE_READ_DATA)
#define IOCTL_HV_TELEMETRY_GET_CORRELATION   CTL_CODE(FILE_DEVICE_UNKNOWN, 0xD12, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_HV_TELEMETRY_ANALYZE_MISSION   CTL_CODE(FILE_DEVICE_UNKNOWN, 0xD13, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_HV_TELEMETRY_CONFIG            CTL_CODE(FILE_DEVICE_UNKNOWN, 0xD14, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_HV_TELEMETRY_FLUSH             CTL_CODE(FILE_DEVICE_UNKNOWN, 0xD15, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_HV_INTEGRITY_CHECK             CTL_CODE(FILE_DEVICE_UNKNOWN, 0xE00, METHOD_BUFFERED, FILE_READ_DATA)
#define IOCTL_HV_INTEGRITY_GET_STATUS        CTL_CODE(FILE_DEVICE_UNKNOWN, 0xE01, METHOD_BUFFERED, FILE_READ_DATA)
#define IOCTL_HV_PERSISTENCE_SAVE_PROFILE    CTL_CODE(FILE_DEVICE_UNKNOWN, 0xE10, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_HV_PERSISTENCE_LOAD_PROFILE    CTL_CODE(FILE_DEVICE_UNKNOWN, 0xE11, METHOD_BUFFERED, FILE_READ_DATA)
#define IOCTL_HV_PERSISTENCE_SAVE_POLICY     CTL_CODE(FILE_DEVICE_UNKNOWN, 0xE12, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_HV_PERSISTENCE_LOAD_POLICY     CTL_CODE(FILE_DEVICE_UNKNOWN, 0xE13, METHOD_BUFFERED, FILE_READ_DATA)
#define IOCTL_HV_PERSISTENCE_RESTORE_BOOT    CTL_CODE(FILE_DEVICE_UNKNOWN, 0xE14, METHOD_BUFFERED, FILE_WRITE_DATA)

// Mission types
#define HIC_MISSION_SPOOF_DEVICE_IDENTITY    0
#define HIC_MISSION_SPOOF_NETWORK_STACK      1
#define HIC_MISSION_SPOOF_STORAGE_STACK      2
#define HIC_MISSION_STEALTH_PROFILE_SWITCH   3
#define HIC_MISSION_HARDWARE_REPROFILE       4
#define HIC_MISSION_EMERGENCY_ROLLBACK       6

// Stealth levels
#define HIC_STEALTH_OFF           0
#define HIC_STEALTH_BALANCED      1
#define HIC_STEALTH_EXTREME       2
#define HIC_STEALTH_CUSTOM        3

// ============================================================================
// Helper: Time & Correlation ID
// ============================================================================
static uint64_t GetTimestampMs() {
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    ULARGE_INTEGER uli;
    uli.LowPart = ft.dwLowDateTime;
    uli.HighPart = ft.dwHighDateTime;
    return (uli.QuadPart - 116444736000000000ULL) / 10000; // Convert to ms since epoch
}

static uint64_t GenerateCorrelationId() {
    static std::atomic<uint64_t> counter{1};
    return (GetTimestampMs() << 20) ^ counter.fetch_add(1, std::memory_order_relaxed);
}

// ============================================================================
// HicSessionManager Implementation
// ============================================================================
HicSessionManager::HicSessionManager() : m_hasMasterKey(false) {
    RtlZeroMemory(m_masterKey, sizeof(m_masterKey));
}

HicSessionManager::~HicSessionManager() {
    Shutdown();
}

bool HicSessionManager::Initialize(const uint8_t* masterKey, size_t masterKeyLen) {
    if (m_initialized.load()) return true;
    
    if (masterKey && masterKeyLen >= 32) {
        memcpy(m_masterKey, masterKey, 32);
        m_hasMasterKey = true;
    } else {
        // Generate random master key
        BCRYPT_ALG_HANDLE hAlg = NULL;
        if (BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&hAlg, BCRYPT_RNG_ALGORITHM, NULL, 0))) {
            BCryptGenRandom(hAlg, m_masterKey, 32, 0);
            BCryptCloseAlgorithmProvider(hAlg, 0);
            m_hasMasterKey = true;
        }
    }
    
    m_initialized.store(true);
    return m_initialized.load();
}

void HicSessionManager::Shutdown() {
    std::lock_guard<std::mutex> lock(m_sessionsMutex);
    m_sessions.clear();
    RtlZeroMemory(m_masterKey, sizeof(m_masterKey));
    m_hasMasterKey = false;
    m_initialized.store(false);
}

bool HicSessionManager::CreateSession(uint64_t* outSessionId) {
    if (!m_initialized.load()) return false;
    
    uint64_t sessionId = m_sessionCounter.fetch_add(1, std::memory_order_relaxed);
    
    HIC_SESSION_CONTEXT ctx = {0};
    ctx.SessionId = sessionId;
    ctx.CreatedTimestamp = GetTimestampMs();
    ctx.LastActivityTimestamp = ctx.CreatedTimestamp;
    
    // Generate session token
    BCRYPT_ALG_HANDLE hAlg = NULL;
    if (BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&hAlg, BCRYPT_RNG_ALGORITHM, NULL, 0))) {
        BCryptGenRandom(hAlg, ctx.SessionToken, HICLOADER_MAX_SESSION_TOKEN_LEN, 0);
        ctx.TokenLen = HICLOADER_MAX_SESSION_TOKEN_LEN;
        BCryptCloseAlgorithmProvider(hAlg, 0);
    }
    
    // Derive AES and HMAC keys from master key + session token
    if (m_hasMasterKey) {
        uint8_t derivationInput[64 + HICLOADER_MAX_SESSION_TOKEN_LEN];
        memcpy(derivationInput, m_masterKey, 32);
        memcpy(derivationInput + 32, ctx.SessionToken, ctx.TokenLen);
        
        BCRYPT_ALG_HANDLE hSha256 = NULL;
        if (BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&hSha256, BCRYPT_SHA256_ALGORITHM, NULL, 0))) {
            uint8_t hash[32];
            ULONG hashLen = 0;
            if (BCRYPT_SUCCESS(BCryptHashData(hSha256, derivationInput, sizeof(derivationInput), 0)) &&
                BCRYPT_SUCCESS(BCryptFinishHash(hSha256, hash, 32, &hashLen, 0))) {
                memcpy(ctx.AesKey, hash, 32);
                
                // Second derivation for HMAC key
                uint8_t hash2[32];
                if (BCRYPT_SUCCESS(BCryptHashData(hSha256, hash, 32, 0)) &&
                    BCRYPT_SUCCESS(BCryptFinishHash(hSha256, hash2, 32, &hashLen, 0))) {
                    memcpy(ctx.HmacKey, hash2, 32);
                    ctx.KeysDerived = true;
                }
            }
            BCryptCloseAlgorithmProvider(hSha256, 0);
        }
    }
    
    {
        std::lock_guard<std::mutex> lock(m_sessionsMutex);
        m_sessions[sessionId] = ctx;
    }
    
    if (outSessionId) *outSessionId = sessionId;
    return true;
}

bool HicSessionManager::DestroySession(uint64_t sessionId) {
    std::lock_guard<std::mutex> lock(m_sessionsMutex);
    auto it = m_sessions.find(sessionId);
    if (it != m_sessions.end()) {
        RtlZeroMemory(&it->second, sizeof(HIC_SESSION_CONTEXT));
        m_sessions.erase(it);
        return true;
    }
    return false;
}

bool HicSessionManager::GetSession(uint64_t sessionId, HIC_SESSION_CONTEXT* outContext) {
    std::lock_guard<std::mutex> lock(m_sessionsMutex);
    auto it = m_sessions.find(sessionId);
    if (it != m_sessions.end()) {
        if (outContext) *outContext = it->second;
        return true;
    }
    return false;
}

bool HicSessionManager::EncryptPayload(uint64_t sessionId, const uint8_t* input, size_t inputLen,
                                       uint8_t* output, size_t* outputLen) {
    HIC_SESSION_CONTEXT ctx;
    if (!GetSession(sessionId, &ctx) || !ctx.KeysDerived) return false;
    
    BCRYPT_ALG_HANDLE hAes = NULL;
    if (!BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&hAes, BCRYPT_AES_ALGORITHM, NULL, 0))) return false;
    
    BCRYPT_KEY_HANDLE hKey = NULL;
    if (!BCRYPT_SUCCESS(BCryptGenerateSymmetricKey(hAes, &hKey, NULL, 0, ctx.AesKey, 32, 0))) {
        BCryptCloseAlgorithmProvider(hAes, 0);
        return false;
    }
    
    // Set chaining mode to CBC
    const wchar_t* chainingMode = BCRYPT_CHAIN_MODE_CBC;
    BCryptSetProperty(hKey, BCRYPT_CHAINING_MODE, (PUCHAR)chainingMode, (ULONG)(wcslen(chainingMode) * sizeof(wchar_t)), 0);
    
    // Generate IV
    uint8_t iv[16];
    BCRYPT_ALG_HANDLE hRng = NULL;
    BCryptOpenAlgorithmProvider(&hRng, BCRYPT_RNG_ALGORITHM, NULL, 0);
    BCryptGenRandom(hRng, iv, 16, 0);
    BCryptCloseAlgorithmProvider(hRng, 0);
    
    // Calculate output size (input + padding + IV prefix)
    ULONG cipherLen = 0;
    BCryptEncrypt(hKey, (PUCHAR)input, (ULONG)inputLen, NULL, iv, 16, NULL, 0, &cipherLen, 0);
    
    size_t totalLen = 16 + cipherLen; // IV + ciphertext
    if (*outputLen < totalLen) {
        *outputLen = totalLen;
        BCryptDestroyKey(hKey);
        BCryptCloseAlgorithmProvider(hAes, 0);
        return false;
    }
    
    // Write IV first
    memcpy(output, iv, 16);
    
    ULONG resultLen = 0;
    NTSTATUS status = BCryptEncrypt(hKey, (PUCHAR)input, (ULONG)inputLen, NULL, iv, 16, 
                                     output + 16, cipherLen, &resultLen, 0);
    
    BCryptDestroyKey(hKey);
    BCryptCloseAlgorithmProvider(hAes, 0);
    
    if (!BCRYPT_SUCCESS(status)) return false;
    
    *outputLen = totalLen;
    return true;
}

bool HicSessionManager::DecryptPayload(uint64_t sessionId, const uint8_t* input, size_t inputLen,
                                       uint8_t* output, size_t* outputLen) {
    HIC_SESSION_CONTEXT ctx;
    if (!GetSession(sessionId, &ctx) || !ctx.KeysDerived || inputLen < 16) return false;
    
    BCRYPT_ALG_HANDLE hAes = NULL;
    if (!BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&hAes, BCRYPT_AES_ALGORITHM, NULL, 0))) return false;
    
    BCRYPT_KEY_HANDLE hKey = NULL;
    if (!BCRYPT_SUCCESS(BCryptGenerateSymmetricKey(hAes, &hKey, NULL, 0, ctx.AesKey, 32, 0))) {
        BCryptCloseAlgorithmProvider(hAes, 0);
        return false;
    }
    
    const wchar_t* chainingMode = BCRYPT_CHAIN_MODE_CBC;
    BCryptSetProperty(hKey, BCRYPT_CHAINING_MODE, (PUCHAR)chainingMode, (ULONG)(wcslen(chainingMode) * sizeof(wchar_t)), 0);
    
    // First 16 bytes = IV
    uint8_t iv[16];
    memcpy(iv, input, 16);
    
    const uint8_t* ciphertext = input + 16;
    size_t cipherLen = inputLen - 16;
    
    ULONG plainLen = 0;
    BCryptDecrypt(hKey, (PUCHAR)ciphertext, (ULONG)cipherLen, NULL, iv, 16, NULL, 0, &plainLen, 0);
    
    if (*outputLen < plainLen) {
        *outputLen = plainLen;
        BCryptDestroyKey(hKey);
        BCryptCloseAlgorithmProvider(hAes, 0);
        return false;
    }
    
    ULONG resultLen = 0;
    NTSTATUS status = BCryptDecrypt(hKey, (PUCHAR)ciphertext, (ULONG)cipherLen, NULL, iv, 16,
                                     output, plainLen, &resultLen, 0);
    
    BCryptDestroyKey(hKey);
    BCryptCloseAlgorithmProvider(hAes, 0);
    
    if (!BCRYPT_SUCCESS(status)) return false;
    
    *outputLen = resultLen;
    return true;
}

bool HicSessionManager::SignPayload(uint64_t sessionId, const uint8_t* input, size_t inputLen,
                                    uint8_t* signature, size_t* sigLen) {
    HIC_SESSION_CONTEXT ctx;
    if (!GetSession(sessionId, &ctx) || !ctx.KeysDerived) return false;
    
    BCRYPT_ALG_HANDLE hHmac = NULL;
    if (!BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&hHmac, BCRYPT_SHA256_ALGORITHM, NULL, BCRYPT_ALG_HANDLE_HMAC_FLAG))) return false;
    
    BCRYPT_KEY_HANDLE hKey = NULL;
    if (!BCRYPT_SUCCESS(BCryptGenerateSymmetricKey(hHmac, &hKey, NULL, 0, ctx.HmacKey, 32, 0))) {
        BCryptCloseAlgorithmProvider(hHmac, 0);
        return false;
    }
    
    BCRYPT_HASH_HANDLE hHash = NULL;
    if (!BCRYPT_SUCCESS(BCryptCreateHash(hHmac, &hHash, NULL, 0, NULL, 0, 0))) {
        BCryptDestroyKey(hKey);
        BCryptCloseAlgorithmProvider(hHmac, 0);
        return false;
    }
    
    NTSTATUS status = BCryptHashData(hHash, (PUCHAR)input, (ULONG)inputLen, 0);
    if (BCRYPT_SUCCESS(status)) {
        status = BCryptFinishHash(hHash, signature, 32, sigLen, 0);
    }
    
    BCryptDestroyHash(hHash);
    BCryptDestroyKey(hKey);
    BCryptCloseAlgorithmProvider(hHmac, 0);
    
    return BCRYPT_SUCCESS(status);
}

bool HicSessionManager::VerifySignature(uint64_t sessionId, const uint8_t* input, size_t inputLen,
                                        const uint8_t* signature, size_t sigLen) {
    uint8_t computedSig[32];
    size_t computedLen = 32;
    if (!SignPayload(sessionId, input, inputLen, computedSig, &computedLen)) return false;
    
    // Constant-time comparison
    volatile uint8_t result = 0;
    for (size_t i = 0; i < 32 && i < sigLen; i++) {
        result |= computedSig[i] ^ signature[i];
    }
    return result == 0;
}

bool HicSessionManager::RotateKeys(uint64_t sessionId) {
    std::lock_guard<std::mutex> lock(m_sessionsMutex);
    auto it = m_sessions.find(sessionId);
    if (it == m_sessions.end() || !it->second.KeysDerived) return false;
    
    HIC_SESSION_CONTEXT& ctx = it->second;
    
    // Generate new session token
    BCRYPT_ALG_HANDLE hAlg = NULL;
    if (BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&hAlg, BCRYPT_RNG_ALGORITHM, NULL, 0))) {
        BCryptGenRandom(hAlg, ctx.SessionToken, HICLOADER_MAX_SESSION_TOKEN_LEN, 0);
        ctx.TokenLen = HICLOADER_MAX_SESSION_TOKEN_LEN;
        BCryptCloseAlgorithmProvider(hAlg, 0);
    }
    
    // Re-derive keys
    if (m_hasMasterKey) {
        uint8_t derivationInput[64 + HICLOADER_MAX_SESSION_TOKEN_LEN];
        memcpy(derivationInput, m_masterKey, 32);
        memcpy(derivationInput + 32, ctx.SessionToken, ctx.TokenLen);
        
        BCRYPT_ALG_HANDLE hSha256 = NULL;
        if (BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&hSha256, BCRYPT_SHA256_ALGORITHM, NULL, 0))) {
            uint8_t hash[32];
            ULONG hashLen = 0;
            if (BCRYPT_SUCCESS(BCryptHashData(hSha256, derivationInput, sizeof(derivationInput), 0)) &&
                BCRYPT_SUCCESS(BCryptFinishHash(hSha256, hash, 32, &hashLen, 0))) {
                memcpy(ctx.AesKey, hash, 32);
                
                uint8_t hash2[32];
                if (BCRYPT_SUCCESS(BCryptHashData(hSha256, hash, 32, 0)) &&
                    BCRYPT_SUCCESS(BCryptFinishHash(hSha256, hash2, 32, &hashLen, 0))) {
                    memcpy(ctx.HmacKey, hash2, 32);
                }
            }
            BCryptCloseAlgorithmProvider(hSha256, 0);
        }
    }
    
    ctx.LastActivityTimestamp = GetTimestampMs();
    return true;
}

bool HicSessionManager::DeriveKeysFromPassword(const wchar_t* password, uint8_t* aesKey, uint8_t* hmacKey) {
    if (!password || !aesKey || !hmacKey) return false;
    
    // Use PBKDF2 via BCrypt
    BCRYPT_ALG_HANDLE hPbkdf2 = NULL;
    if (!BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&hPbkdf2, BCRYPT_SHA256_ALGORITHM, NULL, 0))) return false;
    
    // Simple derivation (in production use proper PBKDF2 with salt)
    size_t passLen = wcslen(password) * sizeof(wchar_t);
    uint8_t hash[32];
    ULONG hashLen = 0;
    if (BCRYPT_SUCCESS(BCryptHashData(hPbkdf2, (PUCHAR)password, (ULONG)passLen, 0)) &&
        BCRYPT_SUCCESS(BCryptFinishHash(hPbkdf2, hash, 32, &hashLen, 0))) {
        memcpy(aesKey, hash, 32);
        
        uint8_t hash2[32];
        if (BCRYPT_SUCCESS(BCryptHashData(hPbkdf2, hash, 32, 0)) &&
            BCRYPT_SUCCESS(BCryptFinishHash(hPbkdf2, hash2, 32, &hashLen, 0))) {
            memcpy(hmacKey, hash2, 32);
        }
    }
    
    BCryptCloseAlgorithmProvider(hPbkdf2, 0);
    return true;
}

uint64_t HicSessionManager::GetActiveSessionCount() const {
    return m_sessions.size();
}

// ============================================================================
// HicEnvironmentChecker Implementation
// ============================================================================
HicEnvironmentChecker::HicEnvironmentChecker() : m_requiredChecks(0xFFFFFFFF), m_confidenceThreshold(0.7) {}

HicEnvironmentChecker::~HicEnvironmentChecker() {}

HicEnvironmentChecker::CheckResult HicEnvironmentChecker::RunFullCheck(uint32_t timeoutMs) {
    CheckResult finalResult = {HIC_ENV_CLEAN, {}, 0, 1.0};
    uint32_t checksRun = 0;
    uint32_t checksFailed = 0;
    
    auto runCheck = [&](const char* name, CheckResult (HicEnvironmentChecker::* checkFunc)()) {
        CheckResult result = (this->*checkFunc)();
        finalResult.Details.push_back(std::string(name) + ": " + 
            (result.Result == HIC_ENV_CLEAN ? "PASS" : "FAIL") + 
            " (confidence: " + std::to_string(result.ConfidenceScore) + ")");
        finalResult.Flags |= result.Flags;
        if (result.Result != HIC_ENV_CLEAN && result.ConfidenceScore > m_confidenceThreshold) {
            checksFailed++;
            if (result.Result > finalResult.Result) {
                finalResult.Result = result.Result;
            }
        }
        checksRun++;
    };
    
    runCheck("VM", &HicEnvironmentChecker::CheckVirtualMachine);
    runCheck("Debugger", &HicEnvironmentChecker::CheckDebugger);
    runCheck("AnalysisTools", &HicEnvironmentChecker::CheckAnalysisTools);
    runCheck("Hypervisor", &HicEnvironmentChecker::CheckHypervisor);
    runCheck("SecureBoot", &HicEnvironmentChecker::CheckSecureBoot);
    runCheck("HVCI", &HicEnvironmentChecker::CheckHVCI);
    runCheck("Hardware", &HicEnvironmentChecker::CheckHardwareSupport);
    
    if (checksRun > 0) {
        finalResult.ConfidenceScore = 1.0 - (double)checksFailed / checksRun;
    }
    
    return finalResult;
}

HicEnvironmentChecker::CheckResult HicEnvironmentChecker::CheckVirtualMachine() {
    CheckResult result = {HIC_ENV_CLEAN, {}, 0, 1.0};
    
    // CPUID hypervisor bit
    if (DetectVmViaCpuid()) {
        result.Result = HIC_ENV_VM_DETECTED;
        result.Details.push_back("CPUID hypervisor bit set");
        result.ConfidenceScore = 0.95;
        result.Flags |= 0x1;
    }
    
    // Timing checks
    if (DetectVmViaTiming()) {
        result.Result = HIC_ENV_VM_DETECTED;
        result.Details.push_back("Timing anomalies detected");
        result.ConfidenceScore = std::max(result.ConfidenceScore, 0.7);
        result.Flags |= 0x2;
    }
    
    // Device checks
    if (DetectVmViaDevices()) {
        result.Result = HIC_ENV_VM_DETECTED;
        result.Details.push_back("VM-specific devices found");
        result.ConfidenceScore = std::max(result.ConfidenceScore, 0.8);
        result.Flags |= 0x4;
    }
    
    // MAC address OUI check
    if (DetectVmViaMacAddress()) {
        result.Result = HIC_ENV_VM_DETECTED;
        result.Details.push_back("VM vendor MAC OUI detected");
        result.ConfidenceScore = std::max(result.ConfidenceScore, 0.6);
        result.Flags |= 0x8;
    }
    
    return result;
}

HicEnvironmentChecker::CheckResult HicEnvironmentChecker::CheckDebugger() {
    CheckResult result = {HIC_ENV_CLEAN, {}, 0, 1.0};
    
    if (DetectDebuggerViaApi()) {
        result.Result = HIC_ENV_DEBUGGER_DETECTED;
        result.Details.push_back("Debugger detected via API");
        result.ConfidenceScore = 0.9;
        result.Flags |= 0x10;
    }
    
    if (DetectDebuggerViaTiming()) {
        result.Result = HIC_ENV_DEBUGGER_DETECTED;
        result.Details.push_back("Debugger detected via timing");
        result.ConfidenceScore = std::max(result.ConfidenceScore, 0.6);
        result.Flags |= 0x20;
    }
    
    if (DetectDebuggerViaHardware()) {
        result.Result = HIC_ENV_DEBUGGER_DETECTED;
        result.Details.push_back("Hardware breakpoints detected");
        result.ConfidenceScore = std::max(result.ConfidenceScore, 0.8);
        result.Flags |= 0x40;
    }
    
    return result;
}

HicEnvironmentChecker::CheckResult HicEnvironmentChecker::CheckAnalysisTools() {
    CheckResult result = {HIC_ENV_CLEAN, {}, 0, 1.0};
    
    if (DetectAnalysisTools()) {
        result.Result = HIC_ENV_ANALYSIS_TOOLS;
        result.Details.push_back("Analysis tools detected");
        result.ConfidenceScore = 0.75;
        result.Flags |= 0x80;
    }
    
    return result;
}

HicEnvironmentChecker::CheckResult HicEnvironmentChecker::CheckHypervisor() {
    CheckResult result = {HIC_ENV_CLEAN, {}, 0, 1.0};
    
    if (DetectHypervisor()) {
        result.Result = HIC_ENV_HYPERVISOR_PRESENT;
        result.Details.push_back("Nested hypervisor detected");
        result.ConfidenceScore = 0.85;
        result.Flags |= 0x100;
    }
    
    return result;
}

HicEnvironmentChecker::CheckResult HicEnvironmentChecker::CheckSecureBoot() {
    CheckResult result = {HIC_ENV_CLEAN, {}, 0, 1.0};
    
    if (CheckSecureBootState()) {
        result.Result = HIC_ENV_SECURE_BOOT_ACTIVE;
        result.Details.push_back("Secure Boot enabled");
        result.ConfidenceScore = 1.0;
        result.Flags |= 0x200;
    }
    
    return result;
}

HicEnvironmentChecker::CheckResult HicEnvironmentChecker::CheckHVCI() {
    CheckResult result = {HIC_ENV_CLEAN, {}, 0, 1.0};
    
    if (CheckHVCIState()) {
        result.Result = HIC_ENV_HVCI_ACTIVE;
        result.Details.push_back("HVCI/VBS active");
        result.ConfidenceScore = 1.0;
        result.Flags |= 0x400;
    }
    
    return result;
}

HicEnvironmentChecker::CheckResult HicEnvironmentChecker::CheckHardwareSupport() {
    CheckResult result = {HIC_ENV_CLEAN, {}, 0, 1.0};
    
    if (!CheckCpuFeatures()) {
        result.Result = HIC_ENV_UNSUPPORTED_HW;
        result.Details.push_back("Required CPU features missing (VMX/EPT)");
        result.ConfidenceScore = 1.0;
        result.Flags |= 0x800;
    }
    
    return result;
}

void HicEnvironmentChecker::SetRequiredChecks(uint32_t checkFlags) {
    m_requiredChecks = checkFlags;
}

void HicEnvironmentChecker::SetConfidenceThreshold(double threshold) {
    m_confidenceThreshold = std::clamp(threshold, 0.0, 1.0);
}

// Implementation helpers
bool HicEnvironmentChecker::DetectVmViaCpuid() {
    int cpuInfo[4];
    __cpuid(cpuInfo, 1);
    return (cpuInfo[2] & (1 << 31)) != 0; // ECX bit 31 = hypervisor present
}

bool HicEnvironmentChecker::DetectVmViaTiming() {
    // RDTSC timing check
    uint64_t t1 = __rdtsc();
    Sleep(1);
    uint64_t t2 = __rdtsc();
    uint64_t diff = t2 - t1;
    
    // If diff is too consistent or too low, likely VM
    return diff < 1000000; // Less than ~1M cycles for 1ms sleep
}

bool HicEnvironmentChecker::DetectVmViaDevices() {
    // Check for VMware/VirtualBox/Hyper-V devices
    HKEY hKey;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Services\\Disk\\Enum", 0, KEY_READ, &hKey) == ERROR_SUCCESS) {
        wchar_t value[256];
        DWORD size = sizeof(value);
        if (RegQueryValueExW(hKey, L"0", NULL, NULL, (LPBYTE)value, &size) == ERROR_SUCCESS) {
            std::wstring ws(value);
            std::transform(ws.begin(), ws.end(), ws.begin(), ::towlower);
            if (ws.find(L"vmware") != std::wstring::npos ||
                ws.find(L"vbox") != std::wstring::npos ||
                ws.find(L"virtual") != std::wstring::npos) {
                RegCloseKey(hKey);
                return true;
            }
        }
        RegCloseKey(hKey);
    }
    return false;
}

bool HicEnvironmentChecker::DetectVmViaMacAddress() {
    // Check MAC OUI for known VM vendors
    IP_ADAPTER_ADDRESSES* adapters = NULL;
    ULONG bufLen = 0;
    GetAdaptersAddresses(AF_UNSPEC, 0, NULL, NULL, &bufLen);
    adapters = (IP_ADAPTER_ADDRESSES*)malloc(bufLen);
    if (GetAdaptersAddresses(AF_UNSPEC, 0, NULL, adapters, &bufLen) == ERROR_SUCCESS) {
        for (IP_ADAPTER_ADDRESSES* a = adapters; a; a = a->Next) {
            if (a->PhysicalAddressLength == 6) {
                uint8_t oui[3] = {a->PhysicalAddress[0], a->PhysicalAddress[1], a->PhysicalAddress[2]};
                // VMware: 00:05:69, 00:0C:29, 00:1C:14, 00:50:56
                // VirtualBox: 08:00:27
                // Hyper-V: 00:15:5D
                if ((oui[0] == 0x00 && oui[1] == 0x05 && oui[2] == 0x69) ||
                    (oui[0] == 0x00 && oui[1] == 0x0C && oui[2] == 0x29) ||
                    (oui[0] == 0x00 && oui[1] == 0x1C && oui[2] == 0x14) ||
                    (oui[0] == 0x00 && oui[1] == 0x50 && oui[2] == 0x56) ||
                    (oui[0] == 0x08 && oui[1] == 0x00 && oui[2] == 0x27) ||
                    (oui[0] == 0x00 && oui[1] == 0x15 && oui[2] == 0x5D)) {
                    free(adapters);
                    return true;
                }
            }
        }
    }
    free(adapters);
    return false;
}

bool HicEnvironmentChecker::DetectDebuggerViaApi() {
    return IsDebuggerPresent() != FALSE;
}

bool HicEnvironmentChecker::DetectDebuggerViaTiming() {
    uint64_t t1 = __rdtsc();
    DebugBreak(); // Will be caught if debugger attached
    uint64_t t2 = __rdtsc();
    return (t2 - t1) > 100000; // Exception handling takes time with debugger
}

bool HicEnvironmentChecker::DetectDebuggerViaHardware() {
    // Check DR registers for hardware breakpoints
    CONTEXT ctx = {0};
    ctx.ContextFlags = CONTEXT_DEBUG_REGISTERS;
    if (GetThreadContext(GetCurrentThread(), &ctx)) {
        return (ctx.Dr0 != 0) || (ctx.Dr1 != 0) || (ctx.Dr2 != 0) || (ctx.Dr3 != 0);
    }
    return false;
}

bool HicEnvironmentChecker::DetectAnalysisTools() {
    // Check for common analysis tool processes
    const wchar_t* tools[] = {
        L"ida64.exe", L"ida32.exe", L"x64dbg.exe", L"x32dbg.exe",
        L"ollydbg.exe", L"windbg.exe", L"cdb.exe", L"ntsd.exe",
        L"processhacker.exe", L"procexp.exe", L"procmon.exe",
        L"regmon.exe", L"filemon.exe", L"wireshark.exe"
    };
    
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap != INVALID_HANDLE_VALUE) {
        PROCESSENTRY32W pe = {sizeof(pe)};
        if (Process32FirstW(snap, &pe)) {
            do {
                for (const wchar_t* tool : tools) {
                    if (_wcsicmp(pe.szExeFile, tool) == 0) {
                        CloseHandle(snap);
                        return true;
                    }
                }
            } while (Process32NextW(snap, &pe));
        }
        CloseHandle(snap);
    }
    return false;
}

bool HicEnvironmentChecker::DetectHypervisor() {
    // Check for nested virtualization (already running under HV)
    int cpuInfo[4];
    __cpuid(cpuInfo, 1);
    if (cpuInfo[2] & (1 << 31)) return true; // Hypervisor bit
    
    // Check for Hyper-V
    __cpuidex(cpuInfo, 0x40000000, 0);
    char vendor[13];
    *(int*)(vendor) = cpuInfo[1];
    *(int*)(vendor+4) = cpuInfo[2];
    *(int*)(vendor+8) = cpuInfo[3];
    vendor[12] = 0;
    
    return (strcmp(vendor, "Microsoft Hv") == 0);
}

bool HicEnvironmentChecker::CheckSecureBootState() {
    // Check Secure Boot via registry
    HKEY hKey;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Control\\SecureBoot\\State", 0, KEY_READ, &hKey) == ERROR_SUCCESS) {
        DWORD value = 0, size = sizeof(value);
        LSTATUS status = RegQueryValueExW(hKey, L"UEFISecureBootEnabled", NULL, NULL, (LPBYTE)&value, &size);
        RegCloseKey(hKey);
        return (status == ERROR_SUCCESS && value == 1);
    }
    return false;
}

bool HicEnvironmentChecker::CheckHVCIState() {
    // Check HVCI via registry
    HKEY hKey;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Control\\DeviceGuard", 0, KEY_READ, &hKey) == ERROR_SUCCESS) {
        DWORD value = 0, size = sizeof(value);
        LSTATUS status = RegQueryValueExW(hKey, L"EnableVirtualizationBasedSecurity", NULL, NULL, (LPBYTE)&value, &size);
        RegCloseKey(hKey);
        return (status == ERROR_SUCCESS && value == 1);
    }
    return false;
}

bool HicEnvironmentChecker::CheckCpuFeatures() {
    int cpuInfo[4];
    __cpuid(cpuInfo, 1);
    
    bool vmx = (cpuInfo[2] & (1 << 5)) != 0;     // ECX bit 5 = VMX
    bool ept = false;
    
    // Check EPT via VMX capability MSR
    // This requires ring 0, so we just check basic VMX here
    return vmx;
}

// ============================================================================
// HicManualMapper Implementation
// ============================================================================
HicManualMapper::HicManualMapper() {
    m_defaultOptions.HideFromModuleList = TRUE;
    m_defaultOptions.SpoofDriverName = TRUE;
    m_defaultOptions.ClearUnloadedDrivers = TRUE;
    m_defaultOptions.FakeSignature = FALSE;
    wcscpy_s(m_defaultOptions.SpoofedName, L"Wdf01000.sys"); // Common Windows driver name
    m_defaultOptions.AllocationFlags = MEM_COMMIT | MEM_RESERVE;
}

HicManualMapper::~HicManualMapper() {}

HicManualMapper::MapResult HicManualMapper::MapDriver(const wchar_t* driverPath, const MapOptions* options) {
    MapResult result = {false, 0, 0, "Unknown error", false};
    MapOptions opts = options ? *options : m_defaultOptions;
    
    // Parse PE
    std::vector<uint8_t> image;
    uint64_t entryPoint = 0;
    uint32_t imageSize = 0;
    
    if (!ParseDriverPE(driverPath, image, &entryPoint, &imageSize)) {
        result.ErrorMessage = "Failed to parse driver PE";
        return result;
    }
    
    // Allocate kernel memory
    uint64_t baseAddress = 0;
    if (!AllocateKernelMemory(imageSize, &baseAddress)) {
        result.ErrorMessage = "Failed to allocate kernel memory";
        return result;
    }
    
    // Relocate image
    if (!RelocateImage(image, baseAddress)) {
        FreeKernelMemory(baseAddress, imageSize);
        result.ErrorMessage = "Failed to relocate image";
        return result;
    }
    
    // Resolve imports
    if (!ResolveImports(image)) {
        FreeKernelMemory(baseAddress, imageSize);
        result.ErrorMessage = "Failed to resolve imports";
        return result;
    }
    
    // Write to kernel memory
    if (!WriteKernelMemory(baseAddress, image.data(), imageSize)) {
        FreeKernelMemory(baseAddress, imageSize);
        result.ErrorMessage = "Failed to write driver to kernel memory";
        return result;
    }
    
    // Call DriverEntry
    if (!CallDriverEntry(baseAddress, entryPoint)) {
        // DriverEntry failed but driver might still be mapped
        result.ErrorMessage = "DriverEntry returned error (driver may still be loaded)";
    }
    
    // Anti-detection
    if (opts.HideFromModuleList) {
        HideDriverFromList(baseAddress);
    }
    if (opts.SpoofDriverName) {
        SpoofDriverEntry(baseAddress, opts.SpoofedName);
    }
    if (opts.ClearUnloadedDrivers) {
        ClearMmUnloadedDrivers();
        ClearPiDDBCache();
    }
    
    result.Success = true;
    result.DriverBase = baseAddress;
    result.DriverSize = imageSize;
    result.RequiresReboot = false;
    
    return result;
}

bool HicManualMapper::UnmapDriver(uint64_t driverBase, uint32_t driverSize) {
    // Call DriverUnload if possible (requires finding unload routine)
    // For now, just free memory
    return FreeKernelMemory(driverBase, driverSize);
}

bool HicManualMapper::HideDriverFromList(uint64_t driverBase) {
    // Patch PsLoadedModuleList to remove our entry
    // This is a simplified version - real implementation walks the list
    return PatchPsLoadedModuleList(driverBase);
}

bool HicManualMapper::SpoofDriverEntry(uint64_t driverBase, const wchar_t* fakeName) {
    // Modify the driver's BaseDllName in LDR_DATA_TABLE_ENTRY
    // Requires finding our entry in PsLoadedModuleList
    return true; // Placeholder
}

bool HicManualMapper::ClearPiDDBCache() {
    // Clear PiDDB cache (used by anti-cheat to detect mapped drivers)
    // Requires finding PiDDB table and removing our entry
    return true; // Placeholder
}

bool HicManualMapper::ClearMmUnloadedDrivers() {
    // Clear MmUnloadedDrivers list
    return true; // Placeholder
}

bool HicManualMapper::PatchPsLoadedModuleList(uint64_t driverBase) {
    // Remove our driver from PsLoadedModuleList
    return true; // Placeholder
}

bool HicManualMapper::IsDriverLoaded(const wchar_t* driverName, uint64_t* outBase) {
    // Check if driver is already loaded
    return false; // Placeholder
}

bool HicManualMapper::GetDriverInfo(const wchar_t* driverName, uint64_t* outBase, uint32_t* outSize) {
    return false; // Placeholder
}

bool HicManualMapper::AllocateKernelMemory(uint32_t size, uint64_t* outAddress) {
    // Requires kernel exploit or vulnerable driver
    // Placeholder - would use a kernel write primitive
    return false;
}

bool HicManualMapper::FreeKernelMemory(uint64_t address, uint32_t size) {
    return false; // Placeholder
}

bool HicManualMapper::WriteKernelMemory(uint64_t address, const void* buffer, uint32_t size) {
    return false; // Placeholder
}

bool HicManualMapper::ReadKernelMemory(uint64_t address, void* buffer, uint32_t size) {
    return false; // Placeholder
}

bool HicManualMapper::ParseDriverPE(const wchar_t* path, std::vector<uint8_t>& outImage, 
                                     uint64_t* outEntryPoint, uint32_t* outImageSize) {
    HANDLE hFile = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hFile == INVALID_HANDLE_VALUE) return false;
    
    DWORD fileSize = GetFileSize(hFile, NULL);
    if (fileSize == INVALID_FILE_SIZE) {
        CloseHandle(hFile);
        return false;
    }
    
    outImage.resize(fileSize);
    DWORD bytesRead = 0;
    if (!ReadFile(hFile, outImage.data(), fileSize, &bytesRead, NULL) || bytesRead != fileSize) {
        CloseHandle(hFile);
        return false;
    }
    CloseHandle(hFile);
    
    // Validate PE
    if (fileSize < sizeof(IMAGE_DOS_HEADER)) return false;
    IMAGE_DOS_HEADER* dos = (IMAGE_DOS_HEADER*)outImage.data();
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return false;
    
    if (fileSize < dos->e_lfanew + sizeof(IMAGE_NT_HEADERS64)) return false;
    IMAGE_NT_HEADERS64* nt = (IMAGE_NT_HEADERS64*)(outImage.data() + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return false;
    
    *outEntryPoint = nt->OptionalHeader.AddressOfEntryPoint + nt->OptionalHeader.ImageBase;
    *outImageSize = nt->OptionalHeader.SizeOfImage;
    
    return true;
}

bool HicManualMapper::RelocateImage(std::vector<uint8_t>& image, uint64_t newBase) {
    IMAGE_DOS_HEADER* dos = (IMAGE_DOS_HEADER*)image.data();
    IMAGE_NT_HEADERS64* nt = (IMAGE_NT_HEADERS64*)(image.data() + dos->e_lfanew);
    
    uint64_t oldBase = nt->OptionalHeader.ImageBase;
    int64_t delta = (int64_t)newBase - (int64_t)oldBase;
    
    if (delta == 0) return true; // No relocation needed
    
    IMAGE_DATA_DIRECTORY* relocDir = &nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_BASERELOC];
    if (relocDir->Size == 0 || relocDir->VirtualAddress == 0) return true; // No relocations
    
    IMAGE_BASE_RELOCATION* reloc = (IMAGE_BASE_RELOCATION*)(image.data() + relocDir->VirtualAddress);
    IMAGE_BASE_RELOCATION* end = (IMAGE_BASE_RELOCATION*)((uint8_t*)reloc + relocDir->Size);
    
    while (reloc < end) {
        uint32_t count = (reloc->SizeOfBlock - sizeof(IMAGE_BASE_RELOCATION)) / sizeof(WORD);
        WORD* entries = (WORD*)(reloc + 1);
        
        for (uint32_t i = 0; i < count; i++) {
            WORD entry = entries[i];
            WORD type = entry >> 12;
            WORD offset = entry & 0xFFF;
            
            if (type == IMAGE_REL_BASED_DIR64) {
                uint64_t* addr = (uint64_t*)(image.data() + reloc->VirtualAddress + offset);
                *addr += delta;
            } else if (type == IMAGE_REL_BASED_HIGHLOW) {
                uint32_t* addr = (uint32_t*)(image.data() + reloc->VirtualAddress + offset);
                *addr += (uint32_t)delta;
            }
        }
        
        reloc = (IMAGE_BASE_RELOCATION*)((uint8_t*)reloc + reloc->SizeOfBlock);
    }
    
    nt->OptionalHeader.ImageBase = newBase;
    return true;
}

bool HicManualMapper::ResolveImports(std::vector<uint8_t>& image) {
    IMAGE_DOS_HEADER* dos = (IMAGE_DOS_HEADER*)image.data();
    IMAGE_NT_HEADERS64* nt = (IMAGE_NT_HEADERS64*)(image.data() + dos->e_lfanew);
    
    IMAGE_DATA_DIRECTORY* importDir = &nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (importDir->Size == 0) return true;
    
    IMAGE_IMPORT_DESCRIPTOR* import = (IMAGE_IMPORT_DESCRIPTOR*)(image.data() + importDir->VirtualAddress);
    
    while (import->Name) {
        const char* dllName = (const char*)(image.data() + import->Name);
        HMODULE hDll = LoadLibraryA(dllName);
        if (!hDll) return false;
        
        IMAGE_THUNK_DATA64* thunk = (IMAGE_THUNK_DATA64*)(image.data() + import->FirstThunk);
        IMAGE_THUNK_DATA64* origThunk = import->OriginalFirstThunk ? 
            (IMAGE_THUNK_DATA64*)(image.data() + import->OriginalFirstThunk) : thunk;
        
        while (origThunk->u1.AddressOfData) {
            FARPROC proc = NULL;
            if (origThunk->u1.Ordinal & IMAGE_ORDINAL_FLAG64) {
                proc = GetProcAddress(hDll, (LPCSTR)(origThunk->u1.Ordinal & 0xFFFF));
            } else {
                IMAGE_IMPORT_BY_NAME* ibn = (IMAGE_IMPORT_BY_NAME*)(image.data() + origThunk->u1.AddressOfData);
                proc = GetProcAddress(hDll, ibn->Name);
            }
            
            if (!proc) return false;
            thunk->u1.Function = (uint64_t)proc;
            
            thunk++;
            origThunk++;
        }
        
        import++;
    }
    
    return true;
}

bool HicManualMapper::CallDriverEntry(uint64_t driverBase, uint64_t entryPoint) {
    // This requires executing code in kernel context
    // Typically done via a kernel exploit or vulnerable driver
    return false; // Placeholder
}

// ============================================================================
// HicDashboard Implementation
// ============================================================================
HicDashboard::HicDashboard() {}

HicDashboard::~HicDashboard() {
    Shutdown();
}

bool HicDashboard::Initialize() {
    if (m_initialized.load()) return true;
    
    m_logs.reserve(HICLOADER_MAX_LOG_ENTRIES);
    RtlZeroMemory(&m_currentMetrics, sizeof(m_currentMetrics));
    m_currentMetrics.LoaderState = HIC_LOADER_STATE_UNINITIALIZED;
    
    m_initialized.store(true);
    return true;
}

void HicDashboard::Shutdown() {
    StopStreaming();
    m_initialized.store(false);
}

bool HicDashboard::UpdateMetrics() {
    if (!m_initialized.load()) return false;
    
    CollectDriverMetrics();
    CollectMissionMetrics();
    CollectTelemetryMetrics();
    CollectIntegrityMetrics();
    
    return true;
}

bool HicDashboard::GetMetrics(HIC_DASHBOARD_METRICS* outMetrics) {
    if (!m_initialized.load() || !outMetrics) return false;
    *outMetrics = m_currentMetrics;
    return true;
}

void HicDashboard::StartStreaming(uint32_t intervalMs) {
    if (m_streaming.load()) return;
    
    m_streaming.store(true);
    m_streamThread = std::thread([this, intervalMs]() {
        while (m_streaming.load()) {
            UpdateMetrics();
            if (m_metricsCallback) {
                m_metricsCallback(&m_currentMetrics, m_callbackContext);
            }
            Sleep(intervalMs);
        }
    });
}

void HicDashboard::StopStreaming() {
    if (!m_streaming.load()) return;
    
    m_streaming.store(false);
    if (m_streamThread.joinable()) {
        m_streamThread.join();
    }
}

void HicDashboard::SetMetricsCallback(HIC_LOADER_METRICS_CALLBACK callback, void* context) {
    m_metricsCallback = callback;
    m_callbackContext = context;
}

void HicDashboard::Log(HIC_LOADER_LOG_LEVEL level, const char* component, const char* fmt, ...) {
    if (!m_initialized.load()) return;
    
    char buffer[512];
    va_list args;
    va_start(args, fmt);
    vsnprintf_s(buffer, sizeof(buffer), _TRUNCATE, fmt, args);
    va_end(args);
    
    HIC_LOADER_LOG_ENTRY entry = {0};
    entry.Timestamp = GetTimestampMs();
    entry.Level = level;
    strncpy_s(entry.Component, component, _TRUNCATE);
    strncpy_s(entry.Message, buffer, _TRUNCATE);
    entry.CorrelationId = GenerateCorrelationId();
    
    {
        std::lock_guard<std::mutex> lock(m_logsMutex);
        if (m_logs.size() >= HICLOADER_MAX_LOG_ENTRIES) {
            m_logs.erase(m_logs.begin());
        }
        m_logs.push_back(entry);
    }
    
    if (m_logCallback) {
        m_logCallback(&entry, m_callbackContext);
    }
}

bool HicDashboard::GetLogs(HIC_LOADER_LOG_ENTRY* outLogs, uint32_t maxEntries, uint32_t* outCount) {
    std::lock_guard<std::mutex> lock(m_logsMutex);
    uint32_t count = std::min(maxEntries, (uint32_t)m_logs.size());
    if (outLogs && count > 0) {
        memcpy(outLogs, m_logs.data() + (m_logs.size() - count), count * sizeof(HIC_LOADER_LOG_ENTRY));
    }
    if (outCount) *outCount = count;
    return true;
}

void HicDashboard::ClearLogs() {
    std::lock_guard<std::mutex> lock(m_logsMutex);
    m_logs.clear();
}

void HicDashboard::SetLogCallback(HIC_LOADER_LOG_CALLBACK callback, void* context) {
    m_logCallback = callback;
    m_callbackContext = context;
}

bool HicDashboard::ExportMetricsJson(const wchar_t* filePath) {
    // JSON export placeholder
    return false;
}

bool HicDashboard::ExportLogsJson(const wchar_t* filePath) {
    // JSON export placeholder
    return false;
}

void HicDashboard::StreamingThread() {
    // Implemented in StartStreaming lambda
}

void HicDashboard::CollectDriverMetrics() {
    // Query driver via IOCTL
    // Placeholder - would use HvcGetStatus or similar
}

void HicDashboard::CollectMissionMetrics() {
    // Query mission status
}

void HicDashboard::CollectTelemetryMetrics() {
    // Query telemetry
}

void HicDashboard::CollectIntegrityMetrics() {
    // Query integrity
}

// ============================================================================
// HicLoader Implementation
// ============================================================================
HicLoader::HicLoader() {
    m_sessionManager = std::make_unique<HicSessionManager>();
    m_envChecker = std::make_unique<HicEnvironmentChecker>();
    m_manualMapper = std::make_unique<HicManualMapper>();
    m_dashboard = std::make_unique<HicDashboard>();
}

HicLoader::~HicLoader() {
    Shutdown();
}

bool HicLoader::Configure(const HIC_LOADER_CONFIG* config) {
    if (!config) return false;
    m_config = *config;
    m_configured.store(true);
    
    // Apply config to components
    if (m_envChecker) {
        m_envChecker->SetConfidenceThreshold(0.7);
    }
    
    return true;
}

const HIC_LOADER_CONFIG* HicLoader::GetConfig() const {
    return m_configured.load() ? &m_config : nullptr;
}

bool HicLoader::Initialize() {
    if (!m_configured.load()) return false;
    if (m_state.load() != HIC_LOADER_STATE_UNINITIALIZED) return true;
    
    StateTransition(HIC_LOADER_STATE_INITIALIZING);
    
    // Initialize session manager
    if (!m_sessionManager->Initialize(nullptr, 0)) {
        StateTransition(HIC_LOADER_STATE_ERROR);
        return false;
    }
    
    // Initialize dashboard
    if (!m_dashboard->Initialize()) {
        StateTransition(HIC_LOADER_STATE_ERROR);
        return false;
    }
    
    m_dashboard->SetMetricsCallback([this](const HIC_DASHBOARD_METRICS* m, void*) {
        // Forward to user callback if set
    }, this);
    
    StateTransition(HIC_LOADER_STATE_ENV_CHECK);
    return true;
}

bool HicLoader::Start() {
    if (m_state.load() == HIC_LOADER_STATE_DRIVER_RUNNING || 
        m_state.load() == HIC_LOADER_STATE_MISSION_ACTIVE) {
        return true; // Already started
    }
    
    // Environment check
    if (m_config.RequireCleanEnvironment) {
        HIC_ENV_CHECK_RESULT envResult = RunEnvironmentCheck();
        if (envResult != HIC_ENV_CLEAN) {
            LogInternal(HIC_LOG_ERROR, "Loader", "Environment check failed", 0);
            StateTransition(HIC_LOADER_STATE_ERROR);
            return false;
        }
    }
    
    // Deploy driver
    StateTransition(HIC_LOADER_STATE_DRIVER_DEPLOY);
    if (!DeployDriver()) {
        StateTransition(HIC_LOADER_STATE_ERROR);
        return false;
    }
    
    // Start hypervisor
    if (!OpenDriverHandle()) {
        StateTransition(HIC_LOADER_STATE_ERROR);
        return false;
    }
    
    DWORD bytes = 0;
    if (!DeviceIoControl(m_driverHandle, IOCTL_HV_START, NULL, 0, NULL, 0, &bytes, NULL)) {
        CloseDriverHandle();
        StateTransition(HIC_LOADER_STATE_ERROR);
        return false;
    }
    
    StateTransition(HIC_LOADER_STATE_DRIVER_RUNNING);
    
    // Load default profile if configured
    if (strlen(m_config.DefaultProfileName) > 0) {
        ApplyProfile(m_config.DefaultProfileName);
    }
    
    // Start monitoring
    if (m_config.EnableTelemetryStreaming || m_config.EnableAutoMitigation) {
        StartMonitoring();
    }
    
    StateTransition(HIC_LOADER_STATE_MONITORING);
    return true;
}

bool HicLoader::Stop() {
    if (m_state.load() == HIC_LOADER_STATE_UNINITIALIZED ||
        m_state.load() == HIC_LOADER_STATE_ERROR) {
        return true;
    }
    
    StateTransition(HIC_LOADER_STATE_SHUTTING_DOWN);
    
    StopMonitoring();
    
    // Stop hypervisor
    if (m_driverHandle != INVALID_HANDLE_VALUE) {
        DWORD bytes = 0;
        DeviceIoControl(m_driverHandle, IOCTL_HV_STOP, NULL, 0, NULL, 0, &bytes, NULL);
        CloseDriverHandle();
    }
    
    // Unload driver if manual mapped
    if (m_driverBase != 0 && m_config.DeployMode != HIC_DEPLOY_MODE_SERVICE) {
        UnloadDriver();
    }
    
    StateTransition(HIC_LOADER_STATE_UNINITIALIZED);
    return true;
}

bool HicLoader::EmergencyStop() {
    LogInternal(HIC_LOG_CRITICAL, "Loader", "Emergency stop triggered", GenerateCorrelationId());
    
    // Emergency rollback mission
    uint64_t missionId = 0;
    SubmitMission("EmergencyRollback", &missionId);
    WaitForMission(missionId, 10000);
    
    // Force stop
    Stop();
    
    StateTransition(HIC_LOADER_STATE_EMERGENCY_STOP);
    return true;
}

void HicLoader::Shutdown() {
    if (m_state.load() != HIC_LOADER_STATE_UNINITIALIZED) {
        Stop();
    }
    
    m_sessionManager->Shutdown();
    m_dashboard->Shutdown();
}

HIC_LOADER_STATE HicLoader::GetState() const {
    return m_state.load();
}

void HicLoader::SetStateCallback(HIC_LOADER_STATE_CALLBACK callback, void* context) {
    m_stateCallback = callback;
    m_callbackContext = context;
}

void HicLoader::SetMissionCallback(HIC_LOADER_MISSION_CALLBACK callback, void* context) {
    m_missionCallback = callback;
}

void HicLoader::SetTelemetryCallback(HIC_LOADER_TELEMETRY_CALLBACK callback, void* context) {
    m_telemetryCallback = callback;
}

void HicLoader::SetThreatCallback(HIC_LOADER_THREAT_CALLBACK callback, void* context) {
    m_threatCallback = callback;
}

HIC_ENV_CHECK_RESULT HicLoader::RunEnvironmentCheck() {
    StateTransition(HIC_LOADER_STATE_ENV_CHECK);
    LogInternal(HIC_LOG_INFO, "Loader", "Running environment check", 0);
    
    auto result = m_envChecker->RunFullCheck(m_config.EnvCheckTimeoutMs);
    
    std::stringstream ss;
    ss << "Environment check: " << (int)result.Result << " (confidence: " << result.ConfidenceScore << ")";
    LogInternal(HIC_LOG_INFO, "Loader", ss.str().c_str(), 0);
    
    for (const auto& detail : result.Details) {
        LogInternal(HIC_LOG_DEBUG, "EnvCheck", detail.c_str(), 0);
    }
    
    return result.Result;
}

bool HicLoader::DeployDriver() {
    LogInternal(HIC_LOG_INFO, "Loader", "Deploying driver", 0);
    
    if (m_config.DeployMode == HIC_DEPLOY_MODE_SERVICE) {
        // Standard service install (SCM)
        // Placeholder
        return OpenDriverHandle();
    } else {
        // Manual mapping
        auto result = m_manualMapper->MapDriver(m_config.DriverPath, nullptr);
        if (!result.Success) {
            LogInternal(HIC_LOG_ERROR, "Loader", result.ErrorMessage.c_str(), 0);
            return false;
        }
        
        m_driverBase = result.DriverBase;
        m_driverSize = result.DriverSize;
        return OpenDriverHandle();
    }
}

bool HicLoader::UnloadDriver() {
    if (m_driverBase != 0) {
        m_manualMapper->UnmapDriver(m_driverBase, m_driverSize);
        m_driverBase = 0;
        m_driverSize = 0;
    }
    return true;
}

bool HicLoader::LoadProfile(const char* profileName) {
    // Load profile from disk
    // Placeholder
    return false;
}

bool HicLoader::SaveCurrentProfile() {
    // Save current profile to disk
    return false;
}

bool HicLoader::LoadPolicy(const char* policyPath) {
    // Load policy from disk
    m_activePolicyPath = policyPath;
    return true;
}

bool HicLoader::SaveCurrentPolicy() {
    return false;
}

bool HicLoader::ApplyProfile(const char* profileName) {
    if (!profileName) return false;
    
    LogInternal(HIC_LOG_INFO, "Loader", ("Applying profile: " + std::string(profileName)).c_str(), 0);
    
    // Build mission for profile switch
    uint64_t missionId = 0;
    return SubmitMission("StealthProfileSwitch", &missionId);
}

bool HicLoader::SwitchStealthLevel(int stealthLevel) {
    if (stealthLevel < 0 || stealthLevel > 3) return false;
    
    uint64_t missionId = 0;
    return SubmitMission("StealthProfileSwitch", &missionId);
}

bool HicLoader::SubmitMission(const char* missionType, uint64_t* outMissionId) {
    if (!missionType || m_driverHandle == INVALID_HANDLE_VALUE) return false;
    
    // Build mission request
    HIC_MISSION_REQUEST req = {0};
    req.CorrelationId = GenerateCorrelationId();
    req.Priority = 1; // Normal
    
    if (strcmp(missionType, "SpoofDeviceIdentity") == 0) {
        req.Type = HIC_MISSION_SPOOF_DEVICE_IDENTITY;
    } else if (strcmp(missionType, "SpoofNetworkStack") == 0) {
        req.Type = HIC_MISSION_SPOOF_NETWORK_STACK;
    } else if (strcmp(missionType, "SpoofStorageStack") == 0) {
        req.Type = HIC_MISSION_SPOOF_STORAGE_STACK;
    } else if (strcmp(missionType, "StealthProfileSwitch") == 0) {
        req.Type = HIC_MISSION_STEALTH_PROFILE_SWITCH;
        req.Profile = HIC_STEALTH_EXTREME;
    } else if (strcmp(missionType, "HardwareReprofile") == 0) {
        req.Type = HIC_MISSION_HARDWARE_REPROFILE;
    } else if (strcmp(missionType, "EmergencyRollback") == 0) {
        req.Type = HIC_MISSION_EMERGENCY_ROLLBACK;
        req.Priority = 3; // Critical
    } else {
        return false;
    }
    
    DWORD bytes = 0;
    uint64_t missionId = 0;
    if (!DeviceIoControl(m_driverHandle, IOCTL_HV_MISSION_SUBMIT, &req, sizeof(req), 
                         &missionId, sizeof(missionId), &bytes, NULL)) {
        return false;
    }
    
    m_currentMissionId.store(missionId);
    if (outMissionId) *outMissionId = missionId;
    
    StateTransition(HIC_LOADER_STATE_MISSION_ACTIVE);
    return true;
}

bool HicLoader::WaitForMission(uint64_t missionId, uint32_t timeoutMs) {
    if (m_driverHandle == INVALID_HANDLE_VALUE) return false;
    
    HIC_MISSION_WAIT_REQUEST waitReq = {0};
    waitReq.MissionId = missionId;
    waitReq.TimeoutMs = timeoutMs;
    
    HIC_MISSION_STATUS status = {0};
    DWORD bytes = 0;
    
    if (!DeviceIoControl(m_driverHandle, IOCTL_HV_MISSION_WAIT, &waitReq, sizeof(waitReq),
                         &status, sizeof(status), &bytes, NULL)) {
        return false;
    }
    
    if (m_missionCallback) {
        m_missionCallback(&status, m_callbackContext);
    }
    
    if (status.State == 5) { // COMMITTED
        StateTransition(HIC_LOADER_STATE_MONITORING);
        return true;
    }
    
    return false;
}

bool HicLoader::CancelMission(uint64_t missionId) {
    if (m_driverHandle == INVALID_HANDLE_VALUE) return false;
    
    DWORD bytes = 0;
    return DeviceIoControl(m_driverHandle, IOCTL_HV_MISSION_CANCEL, &missionId, sizeof(missionId),
                           NULL, 0, &bytes, NULL);
}

bool HicLoader::EmergencyRollback(uint32_t timeoutMs) {
    LogInternal(HIC_LOG_CRITICAL, "Loader", "Emergency rollback triggered", GenerateCorrelationId());
    
    uint64_t missionId = 0;
    if (!SubmitMission("EmergencyRollback", &missionId)) return false;
    
    return WaitForMission(missionId, timeoutMs);
}

bool HicLoader::StartMonitoring() {
    if (m_monitoring.load()) return true;
    
    m_monitoring.store(true);
    m_monitorThread = std::thread([this]() {
        MonitoringThread();
    });
    
    return true;
}

void HicLoader::StopMonitoring() {
    if (!m_monitoring.load()) return;
    
    m_monitoring.store(false);
    if (m_monitorThread.joinable()) {
        m_monitorThread.join();
    }
}

bool HicLoader::GetDashboardMetrics(HIC_DASHBOARD_METRICS* outMetrics) {
    return m_dashboard->GetMetrics(outMetrics);
}

bool HicLoader::EnableComponent(int componentType, bool enable) {
    // Component control via mission
    return true;
}

bool HicLoader::IsComponentActive(int componentType) const {
    return false;
}

bool HicLoader::PersistConfiguration() {
    // Save profile and policy to kernel persistence
    DWORD bytes = 0;
    return DeviceIoControl(m_driverHandle, IOCTL_HV_PERSISTENCE_SAVE_PROFILE, NULL, 0, NULL, 0, &bytes, NULL);
}

bool HicLoader::RestoreConfiguration() {
    DWORD bytes = 0;
    return DeviceIoControl(m_driverHandle, IOCTL_HV_PERSISTENCE_RESTORE_BOOT, NULL, 0, NULL, 0, &bytes, NULL);
}

void HicLoader::SetLogCallback(HIC_LOADER_LOG_CALLBACK callback, void* context) {
    m_logCallback = callback;
    m_dashboard->SetLogCallback(callback, context);
}

void HicLoader::GetVersion(int* major, int* minor, int* patch) {
    if (major) *major = HICLOADER_VERSION_MAJOR;
    if (minor) *minor = HICLOADER_VERSION_MINOR;
    if (patch) *patch = HICLOADER_VERSION_PATCH;
}

bool HicLoader::OpenDriverHandle() {
    m_driverHandle = CreateFileW(
        HICLOADER_DEVICE_PATH,
        GENERIC_READ | GENERIC_WRITE,
        0, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL
    );
    return m_driverHandle != INVALID_HANDLE_VALUE;
}

void HicLoader::CloseDriverHandle() {
    if (m_driverHandle != INVALID_HANDLE_VALUE) {
        CloseHandle(m_driverHandle);
        m_driverHandle = INVALID_HANDLE_VALUE;
    }
}

bool HicLoader::SendIoctl(DWORD ioctl, void* inBuf, DWORD inSize, void* outBuf, DWORD outSize, DWORD* outBytes) {
    if (m_driverHandle == INVALID_HANDLE_VALUE) return false;
    
    DWORD bytes = 0;
    bool result = DeviceIoControl(m_driverHandle, ioctl, inBuf, inSize, outBuf, outSize, &bytes, NULL);
    if (outBytes) *outBytes = bytes;
    return result;
}

void HicLoader::StateTransition(HIC_LOADER_STATE newState) {
    HIC_LOADER_STATE oldState = m_state.exchange(newState);
    if (oldState != newState && m_stateCallback) {
        m_stateCallback(oldState, newState, m_callbackContext);
    }
    LogInternal(HIC_LOG_INFO, "Loader", ("State: " + std::to_string(oldState) + " -> " + std::to_string(newState)).c_str(), 0);
}

void HicLoader::MonitoringThread() {
    while (m_monitoring.load()) {
        m_dashboard->UpdateMetrics();
        
        // Check for mission completion
        uint64_t currentMission = m_currentMissionId.load();
        if (currentMission != 0) {
            HIC_MISSION_STATUS status = {0};
            if (SendIoctl(IOCTL_HV_MISSION_GET_STATUS, &currentMission, sizeof(currentMission),
                          &status, sizeof(status))) {
                if (status.State >= 5) { // COMMITTED or later
                    if (m_missionCallback) m_missionCallback(&status, m_callbackContext);
                    m_currentMissionId.store(0);
                    if (m_state.load() == HIC_LOADER_STATE_MISSION_ACTIVE) {
                        StateTransition(HIC_LOADER_STATE_MONITORING);
                    }
                }
            }
        }
        
        // Check threat assessment
        // Query telemetry for threat data
        
        Sleep(m_config.HealthCheckIntervalMs);
    }
}

void HicLoader::OnMissionStatusUpdate(const HIC_MISSION_STATUS* status) {
    if (m_missionCallback) m_missionCallback(status, m_callbackContext);
}

void HicLoader::OnTelemetryEvent(const HIC_TELEMETRY_EVENT* event) {
    if (m_telemetryCallback) m_telemetryCallback(event, m_callbackContext);
}

void HicLoader::OnThreatAssessment(const HIC_THREAT_ASSESSMENT* assessment) {
    if (m_threatCallback) m_threatCallback(assessment, m_callbackContext);
}

void HicLoader::LogInternal(HIC_LOADER_LOG_LEVEL level, const char* component, const char* message, uint64_t correlationId) {
    m_dashboard->Log(level, component, "%s", message);
    if (m_logCallback) {
        HIC_LOADER_LOG_ENTRY entry = {0};
        entry.Timestamp = GetTimestampMs();
        entry.Level = level;
        strncpy_s(entry.Component, component, _TRUNCATE);
        strncpy_s(entry.Message, message, _TRUNCATE);
        entry.CorrelationId = correlationId;
        m_logCallback(&entry, m_callbackContext);
    }
}

// ============================================================================
// C-style API Implementation
// ============================================================================
extern "C" {
    void* HicLoader_Create() {
        return new HicLoader();
    }
    
    void HicLoader_Destroy(void* handle) {
        delete static_cast<HicLoader*>(handle);
    }
    
    bool HicLoader_Configure(void* handle, const HIC_LOADER_CONFIG* config) {
        return static_cast<HicLoader*>(handle)->Configure(config);
    }
    
    bool HicLoader_Initialize(void* handle) {
        return static_cast<HicLoader*>(handle)->Initialize();
    }
    
    bool HicLoader_Start(void* handle) {
        return static_cast<HicLoader*>(handle)->Start();
    }
    
    bool HicLoader_Stop(void* handle) {
        return static_cast<HicLoader*>(handle)->Stop();
    }
    
    bool HicLoader_EmergencyStop(void* handle) {
        return static_cast<HicLoader*>(handle)->EmergencyStop();
    }
    
    int HicLoader_GetState(void* handle) {
        return (int)static_cast<HicLoader*>(handle)->GetState();
    }
    
    bool HicLoader_RunEnvironmentCheck(void* handle, int* outResult) {
        HIC_ENV_CHECK_RESULT result = static_cast<HicLoader*>(handle)->RunEnvironmentCheck();
        if (outResult) *outResult = (int)result;
        return result == HIC_ENV_CLEAN;
    }
    
    bool HicLoader_DeployDriver(void* handle) {
        return static_cast<HicLoader*>(handle)->DeployDriver();
    }
    
    bool HicLoader_ApplyProfile(void* handle, const char* profileName) {
        return static_cast<HicLoader*>(handle)->ApplyProfile(profileName);
    }
    
    bool HicLoader_SubmitMission(void* handle, const char* missionType, uint64_t* outMissionId) {
        return static_cast<HicLoader*>(handle)->SubmitMission(missionType, outMissionId);
    }
    
    bool HicLoader_WaitForMission(void* handle, uint64_t missionId, uint32_t timeoutMs) {
        return static_cast<HicLoader*>(handle)->WaitForMission(missionId, timeoutMs);
    }
    
    bool HicLoader_EmergencyRollback(void* handle, uint32_t timeoutMs) {
        return static_cast<HicLoader*>(handle)->EmergencyRollback(timeoutMs);
    }
    
    bool HicLoader_GetDashboardMetrics(void* handle, HIC_DASHBOARD_METRICS* outMetrics) {
        return static_cast<HicLoader*>(handle)->GetDashboardMetrics(outMetrics);
    }
    
    void HicLoader_SetStateCallback(void* handle, HIC_LOADER_STATE_CALLBACK callback, void* context) {
        static_cast<HicLoader*>(handle)->SetStateCallback(callback, context);
    }
    
    void HicLoader_SetMissionCallback(void* handle, HIC_LOADER_MISSION_CALLBACK callback, void* context) {
        static_cast<HicLoader*>(handle)->SetMissionCallback(callback, context);
    }
    
    void HicLoader_GetVersion(int* major, int* minor, int* patch) {
        HicLoader::GetVersion(major, minor, patch);
    }
}