// ============================================================================
// hic_persistence_kernel.c — Sprint 10: Kernel-Side Persistence Layer
// Secure storage of profiles/policies in kernel using AES-256 + HMAC
// ============================================================================
#include "hic_persistence_kernel.h"
#include "hvcore.h"
#include "hv_integrity_monitor.h"

#include <ntstrsafe.h>
#include <bcrypt.h>


// -----------------------------------------------------------------------------
// Global State
// -----------------------------------------------------------------------------
static HIC_PERSIST_STATE g_PersistState = {0};

// -----------------------------------------------------------------------------
// Crypto Helpers (using CNG/BCrypt)
// -----------------------------------------------------------------------------

static NTSTATUS HicPersistDeriveKeys(VOID) {
    if (g_PersistState.KeysDerived) return STATUS_SUCCESS;
    
    // Generate random salt if not set
    if (RtlCompareMemory(g_PersistState.Salt, "\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0", 16) == 16) {
        for (int i = 0; i < 16; i += 8) {
            UINT64 rand = 0;
            if (!_rdrand64_step(&rand)) {
                rand = __rdtsc() ^ (i * 0x9E3779B97F4A7C15ULL);
            }
            *(PUINT64)(g_PersistState.Salt + i) = rand;
        }
    }
    
    // Use a fixed passphrase + salt for key derivation
    // In production: use TPM-sealed key or DPAPI
    const CHAR* passphrase = "HvCore-Persist-Key-v1";
    SIZE_T passLen = strlen(passphrase);
    
    // Simple PBKDF2-like derivation (in production use BCryptDeriveKeyPBKDF2)
    BCRYPT_ALG_HANDLE hashAlg = NULL;
    NTSTATUS status = BCryptOpenAlgorithmProvider(&hashAlg, BCRYPT_SHA256_ALGORITHM, NULL, 0);
    if (!NT_SUCCESS(status)) return status;
    
    BCRYPT_HASH_HANDLE hash = NULL;
    status = BCryptCreateHash(hashAlg, &hash, NULL, 0, NULL, 0, 0);
    if (!NT_SUCCESS(status)) {
        BCryptCloseAlgorithmProvider(hashAlg, 0);
        return status;
    }
    
    // Hash passphrase + salt
    BCryptHashData(hash, (PUCHAR)passphrase, (ULONG)passLen, 0);
    BCryptHashData(hash, g_PersistState.Salt, 16, 0);
    
    UINT8 derived[64] = {0};
    status = BCryptFinishHash(hash, derived, 64, 0);
    BCryptDestroyHash(hash);
    BCryptCloseAlgorithmProvider(hashAlg, 0);
    
    if (!NT_SUCCESS(status)) return status;
    
    // Split: first 32 bytes = AES key, next 32 = HMAC key
    RtlCopyMemory(g_PersistState.AesKeyRaw, derived, 32);
    RtlCopyMemory(g_PersistState.HmacKeyRaw, derived + 32, 32);
    
    // Create AES key handle
    BCRYPT_ALG_HANDLE aesAlg = NULL;
    status = BCryptOpenAlgorithmProvider(&aesAlg, BCRYPT_AES_ALGORITHM, NULL, 0);
    if (!NT_SUCCESS(status)) return status;
    
    status = BCryptSetProperty(aesAlg, BCRYPT_CHAINING_MODE, (PUCHAR)BCRYPT_CHAIN_MODE_CBC, sizeof(BCRYPT_CHAIN_MODE_CBC), 0);
    if (!NT_SUCCESS(status)) {
        BCryptCloseAlgorithmProvider(aesAlg, 0);
        return status;
    }
    
    status = BCryptGenerateSymmetricKey(aesAlg, &g_PersistState.AesKey, NULL, 0, g_PersistState.AesKeyRaw, 32, 0);
    BCryptCloseAlgorithmProvider(aesAlg, 0);
    if (!NT_SUCCESS(status)) return status;
    
    // Create HMAC key handle
    BCRYPT_ALG_HANDLE hmacAlg = NULL;
    status = BCryptOpenAlgorithmProvider(&hmacAlg, BCRYPT_SHA256_ALGORITHM, NULL, BCRYPT_ALG_HANDLE_HMAC_FLAG);
    if (!NT_SUCCESS(status)) {
        BCryptDestroyKey(g_PersistState.AesKey);
        g_PersistState.AesKey = NULL;
        return status;
    }
    
    status = BCryptGenerateSymmetricKey(hmacAlg, &g_PersistState.HmacKey, NULL, 0, g_PersistState.HmacKeyRaw, 32, 0);
    BCryptCloseAlgorithmProvider(hmacAlg, 0);
    if (!NT_SUCCESS(status)) {
        BCryptDestroyKey(g_PersistState.AesKey);
        g_PersistState.AesKey = NULL;
        return status;
    }
    
    g_PersistState.KeysDerived = TRUE;
    return STATUS_SUCCESS;
}

static VOID HicPersistCleanupKeys(VOID) {
    if (g_PersistState.AesKey) {
        BCryptDestroyKey(g_PersistState.AesKey);
        g_PersistState.AesKey = NULL;
    }
    if (g_PersistState.HmacKey) {
        BCryptDestroyKey(g_PersistState.HmacKey);
        g_PersistState.HmacKey = NULL;
    }
    g_PersistState.KeysDerived = FALSE;
    RtlZeroMemory(g_PersistState.AesKeyRaw, 32);
    RtlZeroMemory(g_PersistState.HmacKeyRaw, 32);
}

static NTSTATUS HicPersistEncrypt(const UINT8* plaintext, SIZE_T plainLen, 
                                   const UINT8* iv, UINT8* ciphertext, SIZE_T* cipherLen) {
    if (!g_PersistState.KeysDerived) return STATUS_NOT_INITIALIZED;
    
    ULONG resultLen = 0;
    NTSTATUS status = BCryptEncrypt(g_PersistState.AesKey, 
                                     (PUCHAR)plaintext, (ULONG)plainLen,
                                     NULL, (PUCHAR)iv, 16,
                                     ciphertext, (ULONG)*cipherLen, &resultLen, 0);
    if (NT_SUCCESS(status)) *cipherLen = resultLen;
    return status;
}

static NTSTATUS HicPersistDecrypt(const UINT8* ciphertext, SIZE_T cipherLen,
                                   const UINT8* iv, UINT8* plaintext, SIZE_T* plainLen) {
    if (!g_PersistState.KeysDerived) return STATUS_NOT_INITIALIZED;
    
    ULONG resultLen = 0;
    NTSTATUS status = BCryptDecrypt(g_PersistState.AesKey,
                                     (PUCHAR)ciphertext, (ULONG)cipherLen,
                                     NULL, (PUCHAR)iv, 16,
                                     plaintext, (ULONG)*plainLen, &resultLen, 0);
    if (NT_SUCCESS(status)) *plainLen = resultLen;
    return status;
}

static NTSTATUS HicPersistComputeHmac(const UINT8* data, SIZE_T dataLen, UINT8* outHmac) {
    if (!g_PersistState.KeysDerived) return STATUS_NOT_INITIALIZED;
    
    ULONG resultLen = 0;
    NTSTATUS status = BCryptSignHash(g_PersistState.HmacKey, NULL, 
                                      (PUCHAR)data, (ULONG)dataLen,
                                      outHmac, HIC_PERSIST_TAG_SIZE, &resultLen, 0);
    return status;
}

static BOOLEAN HicPersistVerifyHmac(const UINT8* data, SIZE_T dataLen, const UINT8* expectedHmac) {
    UINT8 computed[HIC_PERSIST_TAG_SIZE];
    if (!NT_SUCCESS(HicPersistComputeHmac(data, dataLen, computed))) return FALSE;
    return RtlCompareMemory(computed, expectedHmac, HIC_PERSIST_TAG_SIZE) == HIC_PERSIST_TAG_SIZE;
}

// -----------------------------------------------------------------------------
// Registry I/O
// -----------------------------------------------------------------------------

static NTSTATUS HicPersistOpenKey(PHANDLE keyHandle, BOOLEAN create) {
    UNICODE_STRING keyPath;
    RtlInitUnicodeString(&keyPath, HIC_PERSIST_REG_KEY_PATH);
    
    OBJECT_ATTRIBUTES objAttr = {0};
    InitializeObjectAttributes(&objAttr, &keyPath, OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE, NULL, NULL);
    
    ULONG disposition = 0;
    ULONG options = create ? (REG_OPTION_NON_VOLATILE | KEY_ALL_ACCESS) : KEY_READ;
    
    return ZwCreateKey(keyHandle, options, &objAttr, 0, NULL, create ? REG_OPTION_NON_VOLATILE : 0, &disposition);
}

static NTSTATUS HicPersistReadRegistry(PVOID* outBuffer, PULONG outSize) {
    HANDLE keyHandle = NULL;
    NTSTATUS status = HicPersistOpenKey(&keyHandle, FALSE);
    if (!NT_SUCCESS(status)) return status;
    
    UNICODE_STRING valueName;
    RtlInitUnicodeString(&valueName, L"Data");
    
    // First query size
    KEY_VALUE_PARTIAL_INFORMATION* info = NULL;
    ULONG infoSize = 0;
    status = ZwQueryValueKey(keyHandle, &valueName, KeyValuePartialInformation, NULL, 0, &infoSize);
    if (status != STATUS_BUFFER_OVERFLOW && status != STATUS_BUFFER_TOO_SMALL) {
        ZwClose(keyHandle);
        return status;
    }
    
    info = ExAllocatePool2(POOL_FLAG_PAGED, infoSize, 'HICP');
    if (!info) {
        ZwClose(keyHandle);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    
    status = ZwQueryValueKey(keyHandle, &valueName, KeyValuePartialInformation, info, infoSize, &infoSize);
    ZwClose(keyHandle);
    
    if (!NT_SUCCESS(status)) {
        ExFreePoolWithTag(info, 'HICP');
        return status;
    }
    
    *outBuffer = ExAllocatePool2(POOL_FLAG_PAGED, info->DataLength, 'HICP');
    if (!*outBuffer) {
        ExFreePoolWithTag(info, 'HICP');
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    
    RtlCopyMemory(*outBuffer, info->Data, info->DataLength);
    *outSize = info->DataLength;
    
    ExFreePoolWithTag(info, 'HICP');
    return STATUS_SUCCESS;
}

static NTSTATUS HicPersistWriteRegistry(const PVOID buffer, ULONG size) {
    HANDLE keyHandle = NULL;
    NTSTATUS status = HicPersistOpenKey(&keyHandle, TRUE);
    if (!NT_SUCCESS(status)) return status;
    
    UNICODE_STRING valueName;
    RtlInitUnicodeString(&valueName, L"Data");
    
    status = ZwSetValueKey(keyHandle, &valueName, 0, REG_BINARY, buffer, size);
    ZwClose(keyHandle);
    return status;
}

// -----------------------------------------------------------------------------
// Public API
// -----------------------------------------------------------------------------

NTSTATUS HicPersistInit(VOID) {
    if (g_PersistState.Initialized) return STATUS_SUCCESS;
    
    KeInitializeSpinLock(&g_PersistState.Lock);
    RtlZeroMemory(g_PersistState.Salt, 16);
    
    NTSTATUS status = HicPersistDeriveKeys();
    if (!NT_SUCCESS(status)) {
        KdPrint(("HIC Persist: Key derivation failed: 0x%X\n", status));
        return status;
    }
    
    g_PersistState.Initialized = TRUE;
    KdPrint(("HIC Persist: Initialized\n"));
    return STATUS_SUCCESS;
}

VOID HicPersistCleanup(VOID) {
    if (!g_PersistState.Initialized) return;
    
    HicPersistCleanupKeys();
    
    KIRQL irql;
    KeAcquireSpinLock(&g_PersistState.Lock, &irql);
    g_PersistState.Initialized = FALSE;
    KeReleaseSpinLock(&g_PersistState.Lock, irql);
    
    KdPrint(("HIC Persist: Cleaned up\n"));
}

NTSTATUS HicPersistSaveProfile(PCSTR name, const HIC_HARDWARE_PROFILE_ENTRY* profile) {
    if (!g_PersistState.Initialized || !name || !profile) return STATUS_INVALID_PARAMETER;
    
    NTSTATUS status = HicPersistDeriveKeys();
    if (!NT_SUCCESS(status)) return status;
    
    // Serialize profile to buffer
    SIZE_T nameLen = strlen(name) + 1;
    SIZE_T profileSize = sizeof(HIC_HARDWARE_PROFILE_ENTRY);
    SIZE_T totalPlainSize = nameLen + profileSize;
    
    PUCHAR plainBuffer = ExAllocatePool2(POOL_FLAG_PAGED, totalPlainSize, 'HICP');
    if (!plainBuffer) return STATUS_INSUFFICIENT_RESOURCES;
    
    RtlCopyMemory(plainBuffer, name, nameLen);
    RtlCopyMemory(plainBuffer + nameLen, profile, profileSize);
    
    // Generate random IV
    UINT8 iv[HIC_PERSIST_IV_SIZE];
    for (int i = 0; i < 16; i += 8) {
        UINT64 rand = 0;
        _rdrand64_step(&rand);
        *(PUINT64)(iv + i) = rand;
    }
    
    // Encrypt
    SIZE_T cipherSize = totalPlainSize + 32; // padding
    PUCHAR cipherBuffer = ExAllocatePool2(POOL_FLAG_PAGED, cipherSize, 'HICP');
    if (!cipherBuffer) {
        ExFreePoolWithTag(plainBuffer, 'HICP');
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    
    SIZE_T actualCipherSize = cipherSize;
    status = HicPersistEncrypt(plainBuffer, totalPlainSize, iv, cipherBuffer, &actualCipherSize);
    ExFreePoolWithTag(plainBuffer, 'HICP');
    
    if (!NT_SUCCESS(status)) {
        ExFreePoolWithTag(cipherBuffer, 'HICP');
        return status;
    }
    
    // Compute HMAC over IV + ciphertext
    SIZE_T hmacDataSize = 16 + actualCipherSize;
    PUCHAR hmacData = ExAllocatePool2(POOL_FLAG_PAGED, hmacDataSize, 'HICP');
    if (!hmacData) {
        ExFreePoolWithTag(cipherBuffer, 'HICP');
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    
    RtlCopyMemory(hmacData, iv, 16);
    RtlCopyMemory(hmacData + 16, cipherBuffer, actualCipherSize);
    
    UINT8 hmac[HIC_PERSIST_TAG_SIZE];
    status = HicPersistComputeHmac(hmacData, hmacDataSize, hmac);
    ExFreePoolWithTag(hmacData, 'HICP');
    
    if (!NT_SUCCESS(status)) {
        ExFreePoolWithTag(cipherBuffer, 'HICP');
        return status;
    }
    
    // Build full entry
    HIC_PERSIST_ENTRY entry = {0};
    entry.Type = 0; // Profile
    entry.NameLength = (UINT32)nameLen;
    entry.DataLength = (UINT32)actualCipherSize;
    entry.Timestamp = __rdtsc();
    RtlCopyMemory(entry.Iv, iv, 16);
    
    // Write to registry: Header + Entry + Name + Ciphertext + HMAC
    SIZE_T totalSize = sizeof(HIC_PERSIST_HEADER) + sizeof(HIC_PERSIST_ENTRY) + nameLen + actualCipherSize + 32;
    PUCHAR fullBuffer = ExAllocatePool2(POOL_FLAG_PAGED, totalSize, 'HICP');
    if (!fullBuffer) {
        ExFreePoolWithTag(cipherBuffer, 'HICP');
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    
    PUCHAR ptr = fullBuffer;
    
    // Header
    HIC_PERSIST_HEADER header = {0};
    header.Magic = HIC_PERSIST_MAGIC;
    header.Version = HIC_PERSIST_VERSION;
    header.Timestamp = __rdtsc();
    header.ProfileCount = 1;
    header.PolicyCount = 0;
    RtlCopyMemory(header.Salt, g_PersistState.Salt, 16);
    RtlCopyMemory(ptr, &header, sizeof(header));
    ptr += sizeof(header);
    
    // Entry
    RtlCopyMemory(ptr, &entry, sizeof(entry));
    ptr += sizeof(entry);
    
    // Name
    RtlCopyMemory(ptr, name, nameLen);
    ptr += nameLen;
    
    // Ciphertext
    RtlCopyMemory(ptr, cipherBuffer, actualCipherSize);
    ptr += actualCipherSize;
    ExFreePoolWithTag(cipherBuffer, 'HICP');
    
    // HMAC
    RtlCopyMemory(ptr, hmac, 32);
    
    status = HicPersistWriteRegistry(fullBuffer, (ULONG)totalSize);
    ExFreePoolWithTag(fullBuffer, 'HICP');
    
    if (NT_SUCCESS(status)) {
        KdPrint(("HIC Persist: Saved profile '%s' (%zu bytes)\n", name, totalSize));
    }
    
    return status;
}

NTSTATUS HicPersistLoadProfile(PCSTR name, PHIC_HARDWARE_PROFILE_ENTRY outProfile) {
    if (!g_PersistState.Initialized || !name || !outProfile) return STATUS_INVALID_PARAMETER;
    
    NTSTATUS status = HicPersistDeriveKeys();
    if (!NT_SUCCESS(status)) return status;
    
    PVOID buffer = NULL;
    ULONG bufferSize = 0;
    status = HicPersistReadRegistry(&buffer, &bufferSize);
    if (!NT_SUCCESS(status)) return status;
    
    if (bufferSize < sizeof(HIC_PERSIST_HEADER) + sizeof(HIC_PERSIST_ENTRY)) {
        ExFreePoolWithTag(buffer, 'HICP');
        return STATUS_DATA_ERROR;
    }
    
    PUCHAR ptr = (PUCHAR)buffer;
    PHIC_PERSIST_HEADER header = (PHIC_PERSIST_HEADER)ptr;
    ptr += sizeof(HIC_PERSIST_HEADER);
    
    if (header->Magic != HIC_PERSIST_MAGIC || header->Version != HIC_PERSIST_VERSION) {
        ExFreePoolWithTag(buffer, 'HICP');
        return STATUS_DATA_ERROR;
    }
    
    // Parse entries
    for (UINT32 i = 0; i < header->ProfileCount; i++) {
        if (ptr + sizeof(HIC_PERSIST_ENTRY) > (PUCHAR)buffer + bufferSize) break;
        
        PHIC_PERSIST_ENTRY entry = (PHIC_PERSIST_ENTRY)ptr;
        ptr += sizeof(HIC_PERSIST_ENTRY);
        
        if (entry->NameLength == 0 || ptr + entry->NameLength > (PUCHAR)buffer + bufferSize) break;
        
        PSTR entryName = (PSTR)ptr;
        ptr += entry->NameLength;
        
        if (strcmp(entryName, name) != 0) {
            // Skip this entry
            ptr += entry->DataLength + 32;
            continue;
        }
        
        // Found matching profile
        if (ptr + entry->DataLength + 32 > (PUCHAR)buffer + bufferSize) {
            ExFreePoolWithTag(buffer, 'HICP');
            return STATUS_DATA_ERROR;
        }
        
        PUCHAR ciphertext = ptr;
        ptr += entry->DataLength;
        PUCHAR hmac = ptr;
        
        // Verify HMAC over IV + ciphertext
        SIZE_T hmacDataSize = 16 + entry->DataLength;
        PUCHAR hmacData = ExAllocatePool2(POOL_FLAG_PAGED, hmacDataSize, 'HICP');
        if (!hmacData) {
            ExFreePoolWithTag(buffer, 'HICP');
            return STATUS_INSUFFICIENT_RESOURCES;
        }
        
        RtlCopyMemory(hmacData, entry->Iv, 16);
        RtlCopyMemory(hmacData + 16, ciphertext, entry->DataLength);
        
        if (!HicPersistVerifyHmac(hmacData, hmacDataSize, hmac)) {
            ExFreePoolWithTag(hmacData, 'HICP');
            ExFreePoolWithTag(buffer, 'HICP');
            KdPrint(("HIC Persist: HMAC verification FAILED for profile '%s'\n", name));
            return STATUS_DATA_ERROR;
        }
        ExFreePoolWithTag(hmacData, 'HICP');
        
        // Decrypt
        SIZE_T plainSize = entry->DataLength;
        PUCHAR plainBuffer = ExAllocatePool2(POOL_FLAG_PAGED, plainSize, 'HICP');
        if (!plainBuffer) {
            ExFreePoolWithTag(buffer, 'HICP');
            return STATUS_INSUFFICIENT_RESOURCES;
        }
        
        status = HicPersistDecrypt(ciphertext, entry->DataLength, entry->Iv, plainBuffer, &plainSize);
        
        if (NT_SUCCESS(status) && plainSize >= sizeof(HIC_HARDWARE_PROFILE_ENTRY) + entry->NameLength) {
            // Skip name, copy profile
            PHIC_HARDWARE_PROFILE_ENTRY profile = (PHIC_HARDWARE_PROFILE_ENTRY)(plainBuffer + entry->NameLength);
            RtlCopyMemory(outProfile, profile, sizeof(HIC_HARDWARE_PROFILE_ENTRY));
        }
        
        ExFreePoolWithTag(plainBuffer, 'HICP');
        ExFreePoolWithTag(buffer, 'HICP');
        return status;
    }
    
    ExFreePoolWithTag(buffer, 'HICP');
    return STATUS_NOT_FOUND;
}

NTSTATUS HicPersistSavePolicy(PCSTR name, PCSTR policyJson, SIZE_T jsonLen, const UINT8* hmac) {
    // Similar to SaveProfile but for policy documents
    // Implementation omitted for brevity - follows same pattern
    UNREFERENCED_PARAMETER(name);
    UNREFERENCED_PARAMETER(policyJson);
    UNREFERENCED_PARAMETER(jsonLen);
    UNREFERENCED_PARAMETER(hmac);
    return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS HicPersistLoadPolicy(PCSTR name, PSTR* outJson, PUINT32 outLen, UINT8* outHmac) {
    UNREFERENCED_PARAMETER(name);
    UNREFERENCED_PARAMETER(outJson);
    UNREFERENCED_PARAMETER(outLen);
    UNREFERENCED_PARAMETER(outHmac);
    return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS HicPersistSetActiveProfile(PCSTR name) {
    if (!g_PersistState.Initialized || !name) return STATUS_INVALID_PARAMETER;
    
    // Store active profile name in registry
    HANDLE keyHandle = NULL;
    NTSTATUS status = HicPersistOpenKey(&keyHandle, TRUE);
    if (!NT_SUCCESS(status)) return status;
    
    UNICODE_STRING valueName;
    RtlInitUnicodeString(&valueName, L"ActiveProfile");
    
    ANSI_STRING ansiName;
    RtlInitAnsiString(&ansiName, name);
    
    UNICODE_STRING unicodeName = {0};
    status = RtlAnsiStringToUnicodeString(&unicodeName, &ansiName, TRUE);
    if (NT_SUCCESS(status)) {
        status = ZwSetValueKey(keyHandle, &valueName, 0, REG_SZ, unicodeName.Buffer, unicodeName.Length);
        RtlFreeUnicodeString(&unicodeName);
    }
    
    ZwClose(keyHandle);
    return status;
}

NTSTATUS HicPersistGetActiveProfile(PSTR outName, UINT32 maxLen) {
    if (!g_PersistState.Initialized || !outName || maxLen == 0) return STATUS_INVALID_PARAMETER;
    
    HANDLE keyHandle = NULL;
    NTSTATUS status = HicPersistOpenKey(&keyHandle, FALSE);
    if (!NT_SUCCESS(status)) return status;
    
    UNICODE_STRING valueName;
    RtlInitUnicodeString(&valueName, L"ActiveProfile");
    
    KEY_VALUE_PARTIAL_INFORMATION* info = NULL;
    ULONG infoSize = 0;
    status = ZwQueryValueKey(keyHandle, &valueName, KeyValuePartialInformation, NULL, 0, &infoSize);
    if (status != STATUS_BUFFER_OVERFLOW && status != STATUS_BUFFER_TOO_SMALL) {
        ZwClose(keyHandle);
        return status;
    }
    
    info = ExAllocatePool2(POOL_FLAG_PAGED, infoSize, 'HICP');
    if (!info) {
        ZwClose(keyHandle);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    
    status = ZwQueryValueKey(keyHandle, &valueName, KeyValuePartialInformation, info, infoSize, &infoSize);
    ZwClose(keyHandle);
    
    if (!NT_SUCCESS(status)) {
        ExFreePoolWithTag(info, 'HICP');
        return status;
    }
    
    if (info->Type != REG_SZ) {
        ExFreePoolWithTag(info, 'HICP');
        return STATUS_DATA_ERROR;
    }
    
    UNICODE_STRING unicodeName;
    unicodeName.Length = (USHORT)(info->DataLength - sizeof(WCHAR)); // Exclude null
    unicodeName.MaximumLength = unicodeName.Length;
    unicodeName.Buffer = (PWSTR)info->Data;
    
    ANSI_STRING ansiName = {0};
    status = RtlUnicodeStringToAnsiString(&ansiName, &unicodeName, TRUE);
    ExFreePoolWithTag(info, 'HICP');
    
    if (NT_SUCCESS(status)) {
        size_t copyLen = min(ansiName.Length, maxLen - 1);
        RtlCopyMemory(outName, ansiName.Buffer, copyLen);
        outName[copyLen] = '\0';
        RtlFreeAnsiString(&ansiName);
    }
    
    return status;
}

NTSTATUS HicPersistBootRestore(VOID) {
    // Called during HvStart to restore active profile
    if (!g_PersistState.Initialized) return STATUS_NOT_INITIALIZED;
    
    CHAR activeName[256] = {0};
    NTSTATUS status = HicPersistGetActiveProfile(activeName, sizeof(activeName));
    if (!NT_SUCCESS(status)) return status;
    
    HIC_HARDWARE_PROFILE_ENTRY profile = {0};
    status = HicPersistLoadProfile(activeName, &profile);
    if (!NT_SUCCESS(status)) return status;
    


    KdPrint(("HIC Persist: Boot-restored profile '%s'\n", activeName));
    
    return STATUS_SUCCESS;
}