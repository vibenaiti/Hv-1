// ============================================================================
// stealth_comm.c — Stealth Communication Layer Implementation
// Dynamic Command Dispatcher, Mimicry Protocol, Micro-Jitter
// ============================================================================
#include <ntddk.h>
#include <intrin.h>
#include "stealth_comm.h"
#include "ghost_mode_engine.h"
#include "hvcore.h"
#include "timing_comp.h"

// ============================================================================
// Global State
// ============================================================================
STEALTH_COMM_STATE g_StealthCommState = {0};

// ============================================================================
// Internal Constants & Helpers
// ============================================================================

// CRC32 polynomial (standard)
#define CRC32_POLY 0xEDB88320

static UINT32 Crc32Table[256];
static BOOLEAN Crc32TableInitialized = FALSE;

static VOID Crc32InitTable(VOID) {
    if (Crc32TableInitialized) return;
    for (UINT32 i = 0; i < 256; i++) {
        UINT32 c = i;
        for (int j = 0; j < 8; j++) {
            c = (c & 1) ? (CRC32_POLY ^ (c >> 1)) : (c >> 1);
        }
        Crc32Table[i] = c;
    }
    Crc32TableInitialized = TRUE;
}

static UINT32 Crc32Compute(const UINT8* data, UINT32 length, UINT32 crc) {
    Crc32InitTable();
    crc = ~crc;
    for (UINT32 i = 0; i < length; i++) {
        crc = Crc32Table[(crc ^ data[i]) & 0xFF] ^ (crc >> 8);
    }
    return ~crc;
}

// Xorshift64* for fast PRNG
static __forceinline UINT64 StealthXorshift64(UINT64* state) {
    UINT64 x = *state;
    x ^= x >> 12;
    x ^= x << 25;
    x ^= x >> 27;
    *state = x;
    return x * 0x2545F4914F6CDD1DULL;
}

// Simple XOR-based encryption (in production: AES-GCM via CNG)
static VOID StealthXorEncrypt(const UINT8* key, UINT32 keyLen, UINT8* data, UINT32 dataLen, UINT64 sequence) {
    for (UINT32 i = 0; i < dataLen; i++) {
        UINT8 k = key[i % keyLen] ^ (UINT8)(sequence >> ((i % 8) * 8));
        data[i] ^= k;
    }
}

// Generate random bytes using RDRAND if available, else XORSHIFT
static VOID StealthGenerateRandom(UINT8* buffer, UINT32 length) {
    for (UINT32 i = 0; i < length; i += 4) {
        UINT32 val = 0;
        // Try RDRAND
        unsigned char rdrand_ok = 0;
        __asm {
            rdrand eax
            setc rdrand_ok
            mov val, eax
        }
        if (!rdrand_ok) {
            // Fallback to XORSHIFT with timestamp entropy
            static UINT64 fallbackState = 0;
            if (fallbackState == 0) fallbackState = __rdtsc() ^ KeQueryInterruptTimePrecise(NULL);
            val = (UINT32)StealthXorshift64(&fallbackState);
        }
        UINT32 copyLen = min(4, length - i);
        RtlCopyMemory(buffer + i, &val, copyLen);
    }
}

// ============================================================================
// Mimicry Context Initialization
// ============================================================================

static VOID StealthInitMimicryContexts(PSTEALTH_COMM_STATE state) {
    // NDIS (Network)
    state->MimicryContexts[STEALTH_MIMICRY_NDIS].DriverType = STEALTH_MIMICRY_NDIS;
    UINT8 ndisSig[16] = {0x4E, 0x44, 0x49, 0x53, 0x5F, 0x44, 0x52, 0x56, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
    RtlCopyMemory(state->MimicryContexts[STEALTH_MIMICRY_NDIS].Signature, ndisSig, 16);
    state->MimicryContexts[STEALTH_MIMICRY_NDIS].SignatureSize = 16;
    state->MimicryContexts[STEALTH_MIMICRY_NDIS].MinMessageSize = 64;
    state->MimicryContexts[STEALTH_MIMICRY_NDIS].MaxMessageSize = 1514;
    state->MimicryContexts[STEALTH_MIMICRY_NDIS].TypicalIoctlCode = 0x00170003; // IOCTL_NDIS_QUERY_GLOBAL_STATS
    UINT8 ndisPad[8] = {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
    RtlCopyMemory(state->MimicryContexts[STEALTH_MIMICRY_NDIS].PaddingPattern, ndisPad, 8);

    // Storport (Storage)
    state->MimicryContexts[STEALTH_MIMICRY_STORPORT].DriverType = STEALTH_MIMICRY_STORPORT;
    UINT8 storSig[16] = {0x53, 0x54, 0x4F, 0x52, 0x50, 0x4F, 0x52, 0x54, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
    RtlCopyMemory(state->MimicryContexts[STEALTH_MIMICRY_STORPORT].Signature, storSig, 16);
    state->MimicryContexts[STEALTH_MIMICRY_STORPORT].SignatureSize = 16;
    state->MimicryContexts[STEALTH_MIMICRY_STORPORT].MinMessageSize = 512;
    state->MimicryContexts[STEALTH_MIMICRY_STORPORT].MaxMessageSize = 4096;
    state->MimicryContexts[STEALTH_MIMICRY_STORPORT].TypicalIoctlCode = 0x0004D008; // IOCTL_STORAGE_QUERY_PROPERTY
    UINT8 storPad[8] = {0x55, 0xAA, 0x55, 0xAA, 0x55, 0xAA, 0x55, 0xAA};
    RtlCopyMemory(state->MimicryContexts[STEALTH_MIMICRY_STORPORT].PaddingPattern, storPad, 8);

    // USB
    state->MimicryContexts[STEALTH_MIMICRY_USBPORT].DriverType = STEALTH_MIMICRY_USBPORT;
    UINT8 usbSig[16] = {0x55, 0x53, 0x42, 0x50, 0x4F, 0x52, 0x54, 0x5F, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
    RtlCopyMemory(state->MimicryContexts[STEALTH_MIMICRY_USBPORT].Signature, usbSig, 16);
    state->MimicryContexts[STEALTH_MIMICRY_USBPORT].SignatureSize = 16;
    state->MimicryContexts[STEALTH_MIMICRY_USBPORT].MinMessageSize = 32;
    state->MimicryContexts[STEALTH_MIMICRY_USBPORT].MaxMessageSize = 1024;
    state->MimicryContexts[STEALTH_MIMICRY_USBPORT].TypicalIoctlCode = 0x00220017; // IOCTL_USB_GET_DESCRIPTOR
    UINT8 usbPad[8] = {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
    RtlCopyMemory(state->MimicryContexts[STEALTH_MIMICRY_USBPORT].PaddingPattern, usbPad, 8);

    // HID
    state->MimicryContexts[STEALTH_MIMICRY_HIDCLASS].DriverType = STEALTH_MIMICRY_HIDCLASS;
    UINT8 hidSig[16] = {0x48, 0x49, 0x44, 0x43, 0x4C, 0x41, 0x53, 0x53, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
    RtlCopyMemory(state->MimicryContexts[STEALTH_MIMICRY_HIDCLASS].Signature, hidSig, 16);
    state->MimicryContexts[STEALTH_MIMICRY_HIDCLASS].SignatureSize = 16;
    state->MimicryContexts[STEALTH_MIMICRY_HIDCLASS].MinMessageSize = 8;
    state->MimicryContexts[STEALTH_MIMICRY_HIDCLASS].MaxMessageSize = 256;
    state->MimicryContexts[STEALTH_MIMICRY_HIDCLASS].TypicalIoctlCode = 0x0000B001; // IOCTL_HID_GET_FEATURE
    UINT8 hidPad[8] = {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
    RtlCopyMemory(state->MimicryContexts[STEALTH_MIMICRY_HIDCLASS].PaddingPattern, hidPad, 8);

    // ACPI
    state->MimicryContexts[STEALTH_MIMICRY_ACPI].DriverType = STEALTH_MIMICRY_ACPI;
    UINT8 acpiSig[16] = {0x41, 0x43, 0x50, 0x49, 0x5F, 0x44, 0x52, 0x56, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
    RtlCopyMemory(state->MimicryContexts[STEALTH_MIMICRY_ACPI].Signature, acpiSig, 16);
    state->MimicryContexts[STEALTH_MIMICRY_ACPI].SignatureSize = 16;
    state->MimicryContexts[STEALTH_MIMICRY_ACPI].MinMessageSize = 16;
    state->MimicryContexts[STEALTH_MIMICRY_ACPI].MaxMessageSize = 512;
    state->MimicryContexts[STEALTH_MIMICRY_ACPI].TypicalIoctlCode = 0x00140003; // IOCTL_ACPI_EVAL_METHOD
    UINT8 acpiPad[8] = {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
    RtlCopyMemory(state->MimicryContexts[STEALTH_MIMICRY_ACPI].PaddingPattern, acpiPad, 8);

    // WMI
    state->MimicryContexts[STEALTH_MIMICRY_WMI].DriverType = STEALTH_MIMICRY_WMI;
    UINT8 wmiSig[16] = {0x57, 0x4D, 0x49, 0x5F, 0x50, 0x52, 0x4F, 0x56, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
    RtlCopyMemory(state->MimicryContexts[STEALTH_MIMICRY_WMI].Signature, wmiSig, 16);
    state->MimicryContexts[STEALTH_MIMICRY_WMI].SignatureSize = 16;
    state->MimicryContexts[STEALTH_MIMICRY_WMI].MinMessageSize = 32;
    state->MimicryContexts[STEALTH_MIMICRY_WMI].MaxMessageSize = 1024.
    state->MimicryContexts[STEALTH_MIMICRY_WMI].TypicalIoctlCode = 0x001B0003; // IOCTL_WMI_QUERY_ALL_DATA
    UINT8 wmiPad[8] = {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
    RtlCopyMemory(state->MimicryContexts[STEALTH_MIMICRY_WMI].PaddingPattern, wmiPad, 8);

    // KSensor
    state->MimicryContexts[STEALTH_MIMICRY_KSENSOR].DriverType = STEALTH_MIMICRY_KSENSOR;
    UINT8 ksSig[16] = {0x4B, 0x53, 0x45, 0x4E, 0x53, 0x4F, 0x52, 0x5F, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
    RtlCopyMemory(state->MimicryContexts[STEALTH_MIMICRY_KSENSOR].Signature, ksSig, 16);
    state->MimicryContexts[STEALTH_MIMICRY_KSENSOR].SignatureSize = 16;
    state->MimicryContexts[STEALTH_MIMICRY_KSENSOR].MinMessageSize = 64;
    state->MimicryContexts[STEALTH_MIMICRY_KSENSOR].MaxMessageSize = 2048;
    state->MimicryContexts[STEALTH_MIMICRY_KSENSOR].TypicalIoctlCode = 0x002B0001; // IOCTL_KSENSOR_GET_DATA
    UINT8 ksPad[8] = {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
    RtlCopyMemory(state->MimicryContexts[STEALTH_MIMICRY_KSENSOR].PaddingPattern, ksPad, 8);

    // Filesystem filter
    state->MimicryContexts[STEALTH_MIMICRY_FILESYS].DriverType = STEALTH_MIMICRY_FILESYS;
    UINT8 fsSig[16] = {0x46, 0x4C, 0x54, 0x4D, 0x47, 0x52, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
    RtlCopyMemory(state->MimicryContexts[STEALTH_MIMICRY_FILESYS].Signature, fsSig, 16);
    state->MimicryContexts[STEALTH_MIMICRY_FILESYS].SignatureSize = 16;
    state->MimicryContexts[STEALTH_MIMICRY_FILESYS].MinMessageSize = 128;
    state->MimicryContexts[STEALTH_MIMICRY_FILESYS].MaxMessageSize = 4096;
    state->MimicryContexts[STEALTH_MIMICRY_FILESYS].TypicalIoctlCode = 0x00090000; // FSCTL_REQUEST_OPLOCK
    UINT8 fsPad[8] = {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
    RtlCopyMemory(state->MimicryContexts[STEALTH_MIMICRY_FILESYS].PaddingPattern, fsPad, 8);

    state->MimicryInitialized = TRUE;
}

// Select mimicry driver based on payload size
static STEALTH_MIMICRY_DRIVER StealthSelectMimicryDriver(PSTEALTH_COMM_STATE state, UINT32 payloadSize) {
    STEALTH_MIMICRY_DRIVER best = STEALTH_MIMICRY_NDIS;
    UINT32 bestDiff = 0xFFFFFFFF;
    
    for (int i = 0; i < 8; i++) {
        PSTEALTH_MIMICRY_CONTEXT ctx = &state->MimicryContexts[i];
        if (payloadSize >= ctx->MinMessageSize && payloadSize <= ctx->MaxMessageSize) {
            UINT32 diff = (payloadSize > ctx->TypicalIoctlCode) ? 
                payloadSize - ctx->TypicalIoctlCode : ctx->TypicalIoctlCode - payloadSize;
            if (diff < bestDiff) {
                bestDiff = diff;
                best = ctx->DriverType;
            }
        }
    }
    return best;
}

// ============================================================================
// Initialization / Cleanup
// ============================================================================

NTSTATUS StealthCommInit(VOID) {
    PSTEALTH_COMM_STATE state = &g_StealthCommState;
    
    KIRQL oldIrql;
    KeAcquireSpinLock(&state->GlobalLock, &oldIrql);
    
    if (state->Initialized) {
        KeReleaseSpinLock(&state->GlobalLock, oldIrql);
        return STATUS_ALREADY_INITIALIZED;
    }
    
    RtlZeroMemory(state, sizeof(*state));
    
    // Initialize spin locks
    KeInitializeSpinLock(&state->SessionsLock);
    KeInitializeSpinLock(&state->GlobalLock);
    
    // Generate master key
    StealthGenerateRandom(state->MasterKey, 32);
    state->MasterKeyRotationTime = KeQueryInterruptTimePrecise(NULL);
    
    // Generate global XOR key
    state->GlobalXorKey = (UINT32)(__rdtsc() ^ KeQueryInterruptTimePrecise(NULL) ^ 0x9E3779B9);
    state->GlobalKeyRotationTime = KeQueryInterruptTimePrecise(NULL);
    
    // Initialize mimicry contexts
    StealthInitMimicryContexts(state);
    
    // Default configuration
    state->EncryptionEnabled = TRUE;
    state->AntiReplayEnabled = TRUE;
    state->MimicryEnabled = TRUE;
    state->JitterEnabled = TRUE;
    state->JitterMinUs = 5;
    state->JitterMaxUs = 50;
    
    state->Initialized = TRUE;
    KeReleaseSpinLock(&state->GlobalLock, oldIrql);
    
    KdPrint(("StealthComm: Initialized\n"));
    return STATUS_SUCCESS;
}

VOID StealthCommCleanup(VOID) {
    PSTEALTH_COMM_STATE state = &g_StealthCommState;
    
    KIRQL oldIrql;
    KeAcquireSpinLock(&state->GlobalLock, &oldIrql);
    
    if (!state->Initialized) {
        KeReleaseSpinLock(&state->GlobalLock, oldIrql);
        return;
    }
    
    // Cleanup all sessions
    for (int i = 0; i < STEALTH_COMM_MAX_SESSIONS; i++) {
        if (state->Sessions[i].State != STEALTH_SESSION_FREE) {
            StealthCommDestroySession(state->Sessions[i].SessionId);
        }
    }
    
    state->Initialized = FALSE;
    KeReleaseSpinLock(&state->GlobalLock, oldIrql);
    
    KdPrint(("StealthComm: Cleaned up\n"));
}

// ============================================================================
// Session Management
// ============================================================================

NTSTATUS StealthCommCreateSession(
    BOOLEAN isInitiator,
    PSTEALTH_SESSION* outSession
) {
    PSTEALTH_COMM_STATE state = &g_StealthCommState;
    
    if (!state->Initialized || !outSession)
        return STATUS_INVALID_PARAMETER;
    
    KIRQL oldIrql;
    KeAcquireSpinLock(&state->SessionsLock, &oldIrql);
    
    // Find free slot
    int slot = -1;
    for (int i = 0; i < STEALTH_COMM_MAX_SESSIONS; i++) {
        if (state->Sessions[i].State == STEALTH_SESSION_FREE) {
            slot = i;
            break;
        }
    }
    
    if (slot == -1) {
        KeReleaseSpinLock(&state->SessionsLock, oldIrql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    
    PSTEALTH_SESSION session = &state->Sessions[slot];
    RtlZeroMemory(session, sizeof(*session));
    
    // Generate session ID
    session->SessionId = (__rdtsc() << 32) | (UINT32)KeQueryInterruptTimePrecise(NULL);
    session->State = STEALTH_SESSION_HANDSHAKE;
    session->CreatedTimestamp = KeQueryInterruptTimePrecise(NULL);
    session->LastActivityTimestamp = session->CreatedTimestamp;
    session->SequenceNumber = 0;
    session->ExpectedSequence = 0;
    session->IsInitiator = isInitiator;
    
    // Generate session-specific keys
    StealthGenerateRandom(session->HmacKey, STEALTH_COMM_HMAC_KEY_SIZE);
    StealthGenerateRandom(session->EncryptionKey, 32);
    session->CurrentXorKey = state->GlobalXorKey ^ (UINT32)session->SessionId;
    session->KeyRotationTimestamp = session->CreatedTimestamp;
    
    KeInitializeSpinLock(&session->SessionLock);
    
    state->ActiveSessionCount++;
    *outSession = session;
    
    KeReleaseSpinLock(&state->SessionsLock, oldIrql);
    
    KdPrint(("StealthComm: Session created ID=%llu (initiator=%d)\n", session->SessionId, isInitiator));
    return STATUS_SUCCESS;
}

NTSTATUS StealthCommDestroySession(UINT64 sessionId) {
    PSTEALTH_COMM_STATE state = &g_StealthCommState;
    
    KIRQL oldIrql;
    KeAcquireSpinLock(&state->SessionsLock, &oldIrql);
    
    for (int i = 0; i < STEALTH_COMM_MAX_SESSIONS; i++) {
        if (state->Sessions[i].SessionId == sessionId &&
            state->Sessions[i].State != STEALTH_SESSION_FREE) {
            
            KIRQL sessIrql;
            KeAcquireSpinLock(&state->Sessions[i].SessionLock, &sessIrql);
            state->Sessions[i].State = STEALTH_SESSION_FREE;
            state->Sessions[i].SessionId = 0;
            KeReleaseSpinLock(&state->Sessions[i].SessionLock, sessIrql);
            
            state->ActiveSessionCount--;
            KeReleaseSpinLock(&state->SessionsLock, oldIrql);
            
            KdPrint(("StealthComm: Session destroyed ID=%llu\n", sessionId));
            return STATUS_SUCCESS;
        }
    }
    
    KeReleaseSpinLock(&state->SessionsLock, oldIrql);
    return STATUS_NOT_FOUND;
}

PSTEALTH_SESSION StealthCommFindSession(UINT64 sessionId) {
    PSTEALTH_COMM_STATE state = &g_StealthCommState;
    
    KIRQL oldIrql;
    KeAcquireSpinLock(&state->SessionsLock, &oldIrql);
    
    for (int i = 0; i < STEALTH_COMM_MAX_SESSIONS; i++) {
        if (state->Sessions[i].SessionId == sessionId &&
            state->Sessions[i].State != STEALTH_SESSION_FREE) {
            
            PSTEALTH_SESSION session = &state->Sessions[i];
            KeReleaseSpinLock(&state->SessionsLock, oldIrql);
            return session;
        }
    }
    
    KeReleaseSpinLock(&state->SessionsLock, oldIrql);
    return NULL;
}

VOID StealthCommCleanupExpiredSessions(VOID) {
    PSTEALTH_COMM_STATE state = &g_StealthCommState;
    UINT64 now = KeQueryInterruptTimePrecise(NULL);
    
    KIRQL oldIrql;
    KeAcquireSpinLock(&state->SessionsLock, &oldIrql);
    
    for (int i = 0; i < STEALTH_COMM_MAX_SESSIONS; i++) {
        if (state->Sessions[i].State != STEALTH_SESSION_FREE) {
            UINT64 elapsedMs = (now - state->Sessions[i].LastActivityTimestamp) / 10000;
            if (elapsedMs > STEALTH_COMM_SESSION_TIMEOUT_MS) {
                KIRQL sessIrql;
                KeAcquireSpinLock(&state->Sessions[i].SessionLock, &sessIrql);
                state->Sessions[i].State = STEALTH_SESSION_FREE;
                state->Sessions[i].SessionId = 0;
                KeReleaseSpinLock(&state->Sessions[i].SessionLock, sessIrql);
                state->ActiveSessionCount--;
                KdPrint(("StealthComm: Session expired ID=%llu\n", state->Sessions[i].SessionId));
            }
        }
    }
    
    KeReleaseSpinLock(&state->SessionsLock, oldIrql);
}

// ============================================================================
// Key Management
// ============================================================================

VOID StealthCommRotateSessionKeys(PSTEALTH_SESSION session) {
    if (!session) return;
    
    KIRQL oldIrql;
    KeAcquireSpinLock(&session->SessionLock, &oldIrql);
    
    // Generate new keys
    StealthGenerateRandom(session->HmacKey, STEALTH_COMM_HMAC_KEY_SIZE);
    StealthGenerateRandom(session->EncryptionKey, 32);
    session->CurrentXorKey = g_StealthCommState.GlobalXorKey ^ (UINT32)(session->SessionId >> 32) ^ (UINT32)__rdtsc();
    session->KeyRotationTimestamp = KeQueryInterruptTimePrecise(NULL);
    session->State = STEALTH_SESSION_REKEYING;
    
    KeReleaseSpinLock(&session->SessionLock, oldIrql);
    
    g_StealthCommState.KeyRotations++;
}

VOID StealthCommRotateGlobalKeys(VOID) {
    PSTEALTH_COMM_STATE state = &g_StealthCommState;
    
    KIRQL oldIrql;
    KeAcquireSpinLock(&state->GlobalLock, &oldIrql);
    
    StealthGenerateRandom(state->MasterKey, 32);
    state->MasterKeyRotationTime = KeQueryInterruptTimePrecise(NULL);
    state->GlobalXorKey = (UINT32)(__rdtsc() ^ KeQueryInterruptTimePrecise(NULL) ^ 0x9E3779B9);
    state->GlobalKeyRotationTime = KeQueryInterruptTimePrecise(NULL);
    
    // Rotate all active session keys
    for (int i = 0; i < STEALTH_COMM_MAX_SESSIONS; i++) {
        if (state->Sessions[i].State != STEALTH_SESSION_FREE) {
            StealthCommRotateSessionKeys(&state->Sessions[i]);
        }
    }
    
    KeReleaseSpinLock(&state->GlobalLock, oldIrql);
    KdPrint(("StealthComm: Global keys rotated\n"));
}

NTSTATUS StealthCommDeriveSessionKeys(
    PSTEALTH_SESSION session,
    const UINT8* clientNonce,
    const UINT8* serverNonce
) {
    if (!session || !clientNonce || !serverNonce)
        return STATUS_INVALID_PARAMETER;
    
    // Simple key derivation: HMAC(master, clientNonce || serverNonce)
    // In production: use HKDF with SHA-256 via CNG
    
    UINT8 combined[64];
    RtlCopyMemory(combined, clientNonce, 32);
    RtlCopyMemory(combined + 32, serverNonce, 32);
    
    // XOR-based derivation (simplified)
    for (int i = 0; i < 32; i++) {
        session->EncryptionKey[i] = g_StealthCommState.MasterKey[i] ^ combined[i] ^ combined[i + 32];
    }
    for (int i = 0; i < STEALTH_COMM_HMAC_KEY_SIZE; i++) {
        session->HmacKey[i] = g_StealthCommState.MasterKey[i % 32] ^ combined[(i * 2) % 64] ^ combined[(i * 3) % 64];
    }
    
    session->CurrentXorKey = g_StealthCommState.GlobalXorKey ^ (UINT32)session->SessionId;
    session->KeyRotationTimestamp = KeQueryInterruptTimePrecise(NULL);
    session->State = STEALTH_SESSION_ACTIVE;
    
    return STATUS_SUCCESS;
}

// ============================================================================
// Message Processing
// ============================================================================

NTSTATUS StealthCommProcessInbound(
    PVOID buffer,
    UINT32 length,
    PVOID* outPayload,
    PUINT32 outPayloadSize,
    PUINT64 outSessionId
) {
    PSTEALTH_COMM_STATE state = &g_StealthCommState;
    
    if (!state->Initialized || !buffer || length < sizeof(STEALTH_MSG_HEADER) || !outPayload || !outPayloadSize || !outSessionId)
        return STATUS_INVALID_PARAMETER;
    
    PSTEALTH_MSG_HEADER header = (PSTEALTH_MSG_HEADER)buffer;
    
    // Validate checksum
    UINT32 calcChecksum = Crc32Compute((UINT8*)buffer, length, 0);
    if (calcChecksum != header->Checksum) {
        return STATUS_DATA_ERROR;
    }
    
    // Find session
    UINT64 sessionId = ((UINT64)header->SequenceNumber << 32) | header->SessionIdLow;
    PSTEALTH_SESSION session = StealthCommFindSession(sessionId);
    if (!session) {
        state->HandshakeFailures++;
        return STATUS_NOT_FOUND;
    }
    
    KIRQL oldIrql;
    KeAcquireSpinLock(&session->SessionLock, &oldIrql);
    
    // Anti-replay check
    if (state->AntiReplayEnabled) {
        UINT32 seq = header->SequenceNumber ^ session->CurrentXorKey;
        if (seq <= session->ExpectedSequence && session->ExpectedSequence - seq < STEALTH_COMM_REPLAY_WINDOW) {
            state->ReplayAttemptsBlocked++;
            KeReleaseSpinLock(&session->SessionLock, oldIrql);
            return STATUS_REPLAY_ATTACK;
        }
        session->ExpectedSequence = seq + 1;
    }
    
    // Decrypt payload
    UINT8* payload = (UINT8*)buffer + sizeof(STEALTH_MSG_HEADER);
    UINT32 payloadLen = header->PayloadLength;
    
    if (state->EncryptionEnabled && payloadLen > 0) {
        StealthXorEncrypt(session->EncryptionKey, 32, payload, payloadLen, session->SequenceNumber);
    }
    
    // Strip mimicry if enabled
    if (state->MimicryEnabled) {
        // Find mimicry context by signature
        STEALTH_MIMICRY_DRIVER driver = STEALTH_MIMICRY_NDIS;
        for (int i = 0; i < 8; i++) {
            if (RtlCompareMemory(header->MimicrySignature, state->MimicryContexts[i].Signature, 
                                 state->MimicryContexts[i].SignatureSize) == state->MimicryContexts[i].SignatureSize) {
                driver = i;
                break;
            }
        }
        // In production: strip driver-specific header
    }
    
    // Update session activity
    session->LastActivityTimestamp = KeQueryInterruptTimePrecise(NULL);
    session->SequenceNumber++;
    
    // Return payload
    *outPayload = payload;
    *outPayloadSize = payloadLen;
    *outSessionId = sessionId;
    
    state->TotalMessagesReceived++;
    state->TotalBytesDecrypted += payloadLen;
    
    KeReleaseSpinLock(&session->SessionLock, oldIrql);
    return STATUS_SUCCESS;
}

NTSTATUS StealthCommBuildOutbound(
    PSTEALTH_SESSION session,
    STEALTH_MSG_TYPE msgType,
    PVOID payload,
    UINT32 payloadSize,
    PVOID outBuffer,
    PUINT32 outBufferSize
) {
    PSTEALTH_COMM_STATE state = &g_StealthCommState;
    
    if (!state->Initialized || !session || !outBuffer || !outBufferSize)
        return STATUS_INVALID_PARAMETER;
    
    KIRQL oldIrql;
    KeAcquireSpinLock(&session->SessionLock, &oldIrql);
    
    // Select mimicry driver
    STEALTH_MIMICRY_DRIVER driver = STEALTH_MIMICRY_NDIS;
    if (state->MimicryEnabled) {
        driver = StealthSelectMimicryDriver(state, payloadSize + sizeof(STEALTH_MSG_HEADER));
    }
    
    PSTEALTH_MIMICRY_CONTEXT mimicry = &state->MimicryContexts[driver];
    
    // Calculate total size
    UINT32 totalSize = sizeof(STEALTH_MSG_HEADER) + mimicry->SignatureSize + payloadSize;
    
    // Pad to fragment boundary
    UINT32 paddedSize = ((totalSize + STEALTH_COMM_FRAGMENT_SIZE - 1) / STEALTH_COMM_FRAGMENT_SIZE) * STEALTH_COMM_FRAGMENT_SIZE;
    
    if (paddedSize > *outBufferSize) {
        *outBufferSize = paddedSize;
        KeReleaseSpinLock(&session->SessionLock, oldIrql);
        return STATUS_BUFFER_TOO_SMALL;
    }
    
    // Build header
    PSTEALTH_MSG_HEADER header = (PSTEALTH_MSG_HEADER)outBuffer;
    RtlCopyMemory(header->MimicrySignature, mimicry->Signature, mimicry->SignatureSize);
    header->MessageType = msgType ^ session->CurrentXorKey;
    header->PayloadLength = payloadSize;
    header->SequenceNumber = session->SequenceNumber ^ session->CurrentXorKey;
    header->SessionIdLow = (UINT32)session->SessionId;
    
    // Generate IV
    StealthGenerateRandom(header->Iv, 16);
    
    // Encrypt payload if enabled
    UINT8* payloadOut = (UINT8*)outBuffer + sizeof(STEALTH_MSG_HEADER) + mimicry->SignatureSize;
    if (payload && payloadSize > 0) {
        RtlCopyMemory(payloadOut, payload, payloadSize);
        if (state->EncryptionEnabled) {
            StealthXorEncrypt(session->EncryptionKey, 32, payloadOut, payloadSize, session->SequenceNumber);
        }
    }
    
    // Pad remaining with pattern
    UINT32 usedSize = sizeof(STEALTH_MSG_HEADER) + mimicry->SignatureSize + payloadSize;
    if (paddedSize > usedSize) {
        UINT8* padStart = (UINT8*)outBuffer + usedSize;
        for (UINT32 i = 0; i < paddedSize - usedSize; i++) {
            padStart[i] = mimicry->PaddingPattern[i % 8];
        }
    }
    
    // Compute checksum
    header->Checksum = Crc32Compute((UINT8*)outBuffer, paddedSize, 0);
    
    // Update sequence
    session->SequenceNumber++;
    session->LastActivityTimestamp = KeQueryInterruptTimePrecise(NULL);
    
    *outBufferSize = paddedSize;
    
    state->TotalMessagesSent++;
    state->TotalBytesEncrypted += payloadSize;
    
    KeReleaseSpinLock(&session->SessionLock, oldIrql);
    
    return STATUS_SUCCESS;
}

// ============================================================================
// IOCTL Masking
// ============================================================================

UINT32 StealthCommMaskIoctlCode(UINT32 baseFunctionCode, PSTEALTH_SESSION session) {
    if (!session) {
        // Use global key
        return baseFunctionCode ^ g_StealthCommState.GlobalXorKey;
    }
    
    KIRQL oldIrql;
    KeAcquireSpinLock(&session->SessionLock, &oldIrql);
    
    // Check if key rotation needed
    UINT64 now = KeQueryInterruptTimePrecise(NULL);
    if ((now - session->KeyRotationTimestamp) / 10000 > 50) { // 50ms
        session->CurrentXorKey = g_StealthCommState.GlobalXorKey ^ (UINT32)(session->SessionId >> 32) ^ (UINT32)__rdtsc();
        session->KeyRotationTimestamp = now;
    }
    
    UINT32 masked = baseFunctionCode ^ session->CurrentXorKey;
    
    KeReleaseSpinLock(&session->SessionLock, oldIrql);
    return masked;
}

UINT32 StealthCommUnmaskIoctlCode(UINT32 maskedCode, PSTEALTH_SESSION session) {
    if (!session) {
        return maskedCode ^ g_StealthCommState.GlobalXorKey;
    }
    
    KIRQL oldIrql;
    KeAcquireSpinLock(&session->SessionLock, &oldIrql);
    UINT32 base = maskedCode ^ session->CurrentXorKey;
    KeReleaseSpinLock(&session->SessionLock, oldIrql);
    return base;
}

// ============================================================================
// Mimicry
// ============================================================================

NTSTATUS StealthCommApplyMimicry(
    PSTEALTH_SESSION session,
    PVOID buffer,
    UINT32 bufferSize,
    PUINT32 outSize
) {
    PSTEALTH_COMM_STATE state = &g_StealthCommState;
    
    if (!state->MimicryEnabled || !buffer || !outSize)
        return STATUS_INVALID_PARAMETER;
    
    // Select driver based on buffer size
    STEALTH_MIMICRY_DRIVER driver = StealthSelectMimicryDriver(state, bufferSize);
    PSTEALTH_MIMICRY_CONTEXT mimicry = &state->MimicryContexts[driver];
    
    if (bufferSize + mimicry->SignatureSize > *outSize)
        return STATUS_BUFFER_TOO_SMALL;
    
    // Prepend mimicry signature
    RtlMoveMemory((UINT8*)buffer + mimicry->SignatureSize, buffer, bufferSize);
    RtlCopyMemory(buffer, mimicry->Signature, mimicry->SignatureSize);
    
    *outSize = bufferSize + mimicry->SignatureSize;
    return STATUS_SUCCESS;
}

NTSTATUS StealthCommStripMimicry(
    PVOID buffer,
    UINT32 bufferSize,
    PVOID outBuffer,
    PUINT32 outSize
) {
    PSTEALTH_COMM_STATE state = &g_StealthCommState;
    
    if (!state->MimicryEnabled || !buffer || !outBuffer || !outSize || bufferSize < 8)
        return STATUS_INVALID_PARAMETER;
    
    // Detect mimicry type
    STEALTH_MIMICRY_DRIVER driver = STEALTH_MIMICRY_NDIS;
    UINT32 sigSize = 0;
    
    for (int i = 0; i < 8; i++) {
        if (bufferSize >= state->MimicryContexts[i].SignatureSize &&
            RtlCompareMemory(buffer, state->MimicryContexts[i].Signature, 
                             state->MimicryContexts[i].SignatureSize) == state->MimicryContexts[i].SignatureSize) {
            driver = i;
            sigSize = state->MimicryContexts[i].SignatureSize;
            break;
        }
    }
    
    if (sigSize == 0 || bufferSize <= sigSize)
        return STATUS_DATA_ERROR;
    
    UINT32 payloadSize = bufferSize - sigSize;
    if (payloadSize > *outSize)
        return STATUS_BUFFER_TOO_SMALL;
    
    RtlCopyMemory(outBuffer, (UINT8*)buffer + sigSize, payloadSize);
    *outSize = payloadSize;
    return STATUS_SUCCESS;
}

// ============================================================================
// Jitter
// ============================================================================

VOID StealthCommApplyJitter(VOID) {
    if (!g_StealthCommState.JitterEnabled)
        return;
    
    UINT32 jitterUs = StealthCommGenerateJitterUs();
    if (jitterUs > 0) {
        KeStallExecutionProcessor(jitterUs);
    }
}

UINT32 StealthCommGenerateJitterUs(VOID) {
    PSTEALTH_COMM_STATE state = &g_StealthCommState;
    
    // Use session-independent PRNG for global jitter
    static UINT64 jitterState = 0;
    if (jitterState == 0) jitterState = __rdtsc() ^ KeQueryInterruptTimePrecise(NULL);
    
    UINT64 jitter = StealthXorshift64(&jitterState);
    UINT32 range = state->JitterMaxUs - state->JitterMinUs;
    UINT32 result = state->JitterMinUs + (UINT32)(jitter % range);
    
    return result;
}

// ============================================================================
// Diagnostics
// ============================================================================

VOID StealthCommDumpState(PVOID buffer, UINT32 bufferSize, PUINT32 outSize) {
    PSTEALTH_COMM_STATE state = &g_StealthCommState;
    
    if (!buffer || !outSize || bufferSize < sizeof(STEALTH_COMM_STATE)) {
        *outSize = sizeof(STEALTH_COMM_STATE);
        return;
    }
    
    KIRQL oldIrql;
    KeAcquireSpinLock(&state->GlobalLock, &oldIrql);
    
    RtlCopyMemory(buffer, state, sizeof(STEALTH_COMM_STATE));
    *outSize = sizeof(STEALTH_COMM_STATE);
    
    KeReleaseSpinLock(&state->GlobalLock, oldIrql);
}

NTSTATUS StealthCommGetStatistics(
    PUINT64 sent, PUINT64 received, PUINT64 encrypted, PUINT64 decrypted
) {
    PSTEALTH_COMM_STATE state = &g_StealthCommState;
    
    if (sent) *sent = state->TotalMessagesSent;
    if (received) *received = state->TotalMessagesReceived;
    if (encrypted) *encrypted = state->TotalBytesEncrypted;
    if (decrypted) *decrypted = state->TotalBytesDecrypted;
    
    return STATUS_SUCCESS;
}