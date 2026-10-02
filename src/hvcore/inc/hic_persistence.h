// ============================================================================
// hic_persistence.h — Persistence Engine for Profile Configuration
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

#define HIC_MISSION_NAME_LEN 64

typedef enum _HIC_STEALTH_LEVEL {
    HIC_STEALTH_OFF           = 0,
    HIC_STEALTH_BALANCED      = 1,
    HIC_STEALTH_EXTREME       = 2,
    HIC_STEALTH_CUSTOM        = 3
} HIC_STEALTH_LEVEL;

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
    uint8_t Hmac[32];  // SHA-256 for integrity
} HIC_PROFILE_CONFIG, *PHIC_PROFILE_CONFIG;

// Persistence Engine API
#ifdef __cplusplus
extern "C" {
#endif

// Opaque handle
typedef void* HIC_PERSISTENCE_HANDLE;

HICCLIENT_API HIC_PERSISTENCE_HANDLE HicPersistence_Create();
HICCLIENT_API void HicPersistence_Destroy(HIC_PERSISTENCE_HANDLE handle);

// Initialization
HICCLIENT_API bool HicPersistence_Initialize(HIC_PERSISTENCE_HANDLE handle, const wchar_t* configDirectory);
HICCLIENT_API void HicPersistence_Shutdown(HIC_PERSISTENCE_HANDLE handle);

// Profile Management
HICCLIENT_API bool HicPersistence_SaveProfile(HIC_PERSISTENCE_HANDLE handle, const HIC_PROFILE_CONFIG* profile);
HICCLIENT_API bool HicPersistence_LoadProfile(HIC_PERSISTENCE_HANDLE handle, const char* name, HIC_PROFILE_CONFIG* outProfile);
HICCLIENT_API bool HicPersistence_DeleteProfile(HIC_PERSISTENCE_HANDLE handle, const char* name);
HICCLIENT_API uint32_t HicPersistence_ListProfiles(HIC_PERSISTENCE_HANDLE handle, char** outNames, uint32_t maxProfiles);
HICCLIENT_API bool HicPersistence_SetActiveProfile(HIC_PERSISTENCE_HANDLE handle, const char* name);
HICCLIENT_API bool HicPersistence_GetActiveProfile(HIC_PERSISTENCE_HANDLE handle, char* outName, uint32_t maxLen);

// Validation & Integrity
HICCLIENT_API bool HicPersistence_ValidateProfile(const HIC_PROFILE_CONFIG* profile);
HICCLIENT_API bool HicPersistence_VerifyIntegrity(HIC_PERSISTENCE_HANDLE handle, const char* name);

// Encryption
HICCLIENT_API bool HicPersistence_SetEncryptionKey(HIC_PERSISTENCE_HANDLE handle, const uint8_t* key, size_t keyLen);
HICCLIENT_API bool HicPersistence_DeriveKeyFromPassword(HIC_PERSISTENCE_HANDLE handle, const wchar_t* password);

// Export/Import (for backup/migration)
HICCLIENT_API bool HicPersistence_ExportProfile(HIC_PERSISTENCE_HANDLE handle, const char* name, const wchar_t* filePath);
HICCLIENT_API bool HicPersistence_ImportProfile(HIC_PERSISTENCE_HANDLE handle, const wchar_t* filePath, char* outName, uint32_t maxLen);

// Registry persistence (for auto-load on boot)
HICCLIENT_API bool HicPersistence_RegisterAutoLoad(HIC_PERSISTENCE_HANDLE handle, const char* profileName);
HICCLIENT_API bool HicPersistence_UnregisterAutoLoad(HIC_PERSISTENCE_HANDLE handle);
HICCLIENT_API bool HicPersistence_GetAutoLoadProfile(HIC_PERSISTENCE_HANDLE handle, char* outName, uint32_t maxLen);

#ifdef __cplusplus
}

// C++ Wrapper
#include <memory>
#include <functional>

namespace HicPersistence {

class HICCLIENT_API ProfileStore {
public:
    ProfileStore();
    ~ProfileStore();

    bool Initialize(const std::wstring& configDirectory = L"");
    void Shutdown();

    bool SaveProfile(const HIC_PROFILE_CONFIG& profile);
    bool LoadProfile(const std::string& name, HIC_PROFILE_CONFIG& outProfile);
    bool DeleteProfile(const std::string& name);
    std::vector<std::string> ListProfiles();
    bool SetActiveProfile(const std::string& name);
    std::string GetActiveProfile() const;

    bool ValidateProfile(const HIC_PROFILE_CONFIG& profile);
    bool VerifyIntegrity(const std::string& name);

    bool SetEncryptionKey(const uint8_t* key, size_t keyLen);
    bool DeriveKeyFromPassword(const std::wstring& password);

    bool ExportProfile(const std::string& name, const std::wstring& filePath);
    bool ImportProfile(const std::wstring& filePath, std::string& outName);

    bool RegisterAutoLoad(const std::string& profileName);
    bool UnregisterAutoLoad();
    std::string GetAutoLoadProfile() const;

private:
    HIC_PERSISTENCE_HANDLE m_handle;
};

} // namespace HicPersistence

#endif // __cplusplus