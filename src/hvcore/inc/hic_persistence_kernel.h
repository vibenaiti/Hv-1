// ============================================================================
// hic_persistence_kernel.h — Sprint 10: Kernel-Side Persistence Layer
// Secure storage of profiles/policies in kernel using AES-256 + HMAC
// ============================================================================
#pragma once

#include <ntddk.h>
#include <bcrypt.h>

// -----------------------------------------------------------------------------
// Constants
// -----------------------------------------------------------------------------
#define HIC_PERSIST_REG_KEY_PATH      L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\HvCore\\Persisted"
#define HIC_PERSIST_FILE_PATH         L"\\SystemRoot\\System32\\drivers\\HvCorePersisted.bin"
#define HIC_PERSIST_MAGIC             0x48494350  // "HICP"
#define HIC_PERSIST_VERSION           1
#define HIC_PERSIST_AES_KEY_SIZE      32
#define HIC_PERSIST_HMAC_KEY_SIZE     32
#define HIC_PERSIST_IV_SIZE           16
#define HIC_PERSIST_TAG_SIZE          32  // HMAC-SHA256
#define HIC_PERSIST_MAX_PROFILES      32
#define HIC_PERSIST_MAX_POLICIES      16

// -----------------------------------------------------------------------------
// Structures (kernel-mode, no C++)
// -----------------------------------------------------------------------------
typedef struct _HIC_PERSIST_HEADER {
    UINT32  Magic;              // HIC_PERSIST_MAGIC
    UINT32  Version;            // HIC_PERSIST_VERSION
    UINT64  Timestamp;          // Creation timestamp
    UINT32  ProfileCount;
    UINT32  PolicyCount;
    UINT8   Salt[16];           // For key derivation
    UINT8   Reserved[44];
} HIC_PERSIST_HEADER, *PHIC_PERSIST_HEADER;

typedef struct _HIC_PERSIST_ENTRY {
    UINT32  Type;               // 0=Profile, 1=Policy
    UINT32  NameLength;
    UINT32  DataLength;
    UINT64  Timestamp;
    UINT8   Iv[HIC_PERSIST_IV_SIZE];
    // Followed by: Name (NameLength), Encrypted Data (DataLength), HMAC Tag (32 bytes)
} HIC_PERSIST_ENTRY, *PHIC_PERSIST_ENTRY;

typedef struct _HIC_PERSIST_STATE {
    KSPIN_LOCK    Lock;
    BOOLEAN       Initialized;
    BOOLEAN       KeysDerived;
    BCRYPT_KEY_HANDLE  AesKey;
    BCRYPT_KEY_HANDLE  HmacKey;
    UINT8         AesKeyRaw[HIC_PERSIST_AES_KEY_SIZE];
    UINT8         HmacKeyRaw[HIC_PERSIST_HMAC_KEY_SIZE];
    UINT8         Salt[16];
} HIC_PERSIST_STATE, *PHIC_PERSIST_STATE;

// -----------------------------------------------------------------------------
// Profile/Policy Structures (kernel-compatible)
// -----------------------------------------------------------------------------
#define HIC_MISSION_NAME_LEN 64

typedef enum _HIC_STEALTH_LEVEL {
    HIC_STEALTH_OFF           = 0,
    HIC_STEALTH_BALANCED      = 1,
    HIC_STEALTH_EXTREME       = 2,
    HIC_STEALTH_CUSTOM        = 3
} HIC_STEALTH_LEVEL;

typedef struct _HIC_PROFILE_CONFIG {
    CHAR    Name[HIC_MISSION_NAME_LEN];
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
    UINT32  LatencyBudgetUs;
    UINT32  VerificationTimeoutMs;
    UINT8   Hmac[32];  // SHA-256 for integrity
} HIC_PROFILE_CONFIG, *PHIC_PROFILE_CONFIG;

// Policy DSL structures (minimal for persistence)
typedef struct _HIC_POLICY_CONFIG {
    CHAR    Name[HIC_MISSION_NAME_LEN];
    UINT32  RuleCount;
    UINT8   Data[1024];  // Serialized policy rules
} HIC_POLICY_CONFIG, *PHIC_POLICY_CONFIG;

// -----------------------------------------------------------------------------
// Public API (Kernel)
// -----------------------------------------------------------------------------
NTSTATUS HicPersistenceKernelInit(VOID);
VOID HicPersistenceKernelCleanup(VOID);

NTSTATUS HicPersistenceKernelSaveProfile(const HIC_PROFILE_CONFIG* Profile);
NTSTATUS HicPersistenceKernelLoadProfile(const CHAR* Name, HIC_PROFILE_CONFIG* OutProfile);
NTSTATUS HicPersistenceKernelDeleteProfile(const CHAR* Name);
NTSTATUS HicPersistenceKernelListProfiles(CHAR** OutNames, UINT32 MaxProfiles, UINT32* OutCount);
NTSTATUS HicPersistenceKernelSetActiveProfile(const CHAR* Name);
NTSTATUS HicPersistenceKernelGetActiveProfile(CHAR* OutName, UINT32 MaxLen);

NTSTATUS HicPersistenceKernelSavePolicy(const HIC_POLICY_CONFIG* Policy);
NTSTATUS HicPersistenceKernelLoadPolicy(const CHAR* Name, HIC_POLICY_CONFIG* OutPolicy);
NTSTATUS HicPersistenceKernelDeletePolicy(const CHAR* Name);
NTSTATUS HicPersistenceKernelListPolicies(CHAR** OutNames, UINT32 MaxPolicies, UINT32* OutCount);

NTSTATUS HicPersistenceKernelValidateProfile(const HIC_PROFILE_CONFIG* Profile);
NTSTATUS HicPersistenceKernelVerifyIntegrity(const CHAR* Name);

NTSTATUS HicPersistenceKernelSetEncryptionKey(const UINT8* Key, SIZE_T KeyLen);
NTSTATUS HicPersistenceKernelDeriveKeyFromPassword(const WCHAR* Password);

NTSTATUS HicPersistenceKernelExportProfile(const CHAR* Name, const WCHAR* FilePath);
NTSTATUS HicPersistenceKernelImportProfile(const WCHAR* FilePath, CHAR* OutName, UINT32 MaxLen);

NTSTATUS HicPersistenceKernelRegisterAutoLoad(const CHAR* ProfileName);
NTSTATUS HicPersistenceKernelUnregisterAutoLoad(VOID);
NTSTATUS HicPersistenceKernelGetAutoLoadProfile(CHAR* OutName, UINT32 MaxLen);

// Boot-time restore
NTSTATUS HicPersistenceKernelRestoreBootProfile(VOID);