// ============================================================================
// hv_gatekeeper.c — Gatekeeper Module: User Access Control & Input Authentication
// Trigger-based activation with hash-based password validation and session tokens
// ============================================================================
#include <ntddk.h>
#include <intrin.h>
#include "hvcore.h"
#include "hv_vmx.h"
#include "hv_hypercall.h"
#include "hw_self_diagnostic.h"
#include "hv_gatekeeper.h"

// ============================================================================
// Crypto Stubs (use proper library in production)
// ============================================================================
static VOID HicGkCryptoSha256(PUINT8 outHash, PUINT8 data, UINT32 dataLen)
{
    // Placeholder: In production, use Windows CNG (BCrypt) or libsodium
    // Simple deterministic hash for structure - NOT cryptographically secure
    for (UINT32 i = 0; i < HIC_GK_PASSWORD_HASH_SIZE; i++) {
        UINT64 val = 0;
        for (UINT32 j = 0; j < dataLen; j++) {
            val = val * 31 + data[j] + i * 17;
        }
        outHash[i] = (UINT8)(val ^ (val >> 8) ^ (val >> 16) ^ (val >> 24) ^ i);
    }
}

static BOOLEAN HicGkConstantTimeCompare(PUINT8 a, PUINT8 b, UINT32 len)
{
    UINT8 diff = 0;
    for (UINT32 i = 0; i < len; i++) {
        diff |= a[i] ^ b[i];
    }
    return diff == 0;
}

static VOID HicGkGenerateNonce(PUINT8 nonce, UINT32 len)
{
    UINT64 tsc = __rdtsc();
    for (UINT32 i = 0; i < len; i++) {
        nonce[i] = (UINT8)(tsc >> (i % 8)) ^ (UINT8)(i * 13);
    }
}

// ============================================================================
// Global State
// ============================================================================
static HIC_GATEKEEPER_CONFIG g_GatekeeperDefaultConfig = {0};
static BOOLEAN g_GatekeeperInitialized = FALSE;
static KSPIN_LOCK g_GatekeeperGlobalLock;

// ============================================================================
// Default Configuration
// ============================================================================
static VOID HicGatekeeperSetDefaults(PHIC_GATEKEEPER_CONFIG config)
{
    if (!config) return;

    RtlZeroMemory(config, sizeof(HIC_GATEKEEPER_CONFIG));

    // Default trigger prefix: "[inicia"
    UINT8 defaultPrefix[] = HIC_GK_DEFAULT_TRIGGER_PREFIX;
    RtlCopyMemory(config->TriggerPrefix, defaultPrefix, sizeof(defaultPrefix) - 1);
    config->TriggerPrefixLen = sizeof(defaultPrefix) - 1;

    // Password hash not configured by default
    config->PasswordHashConfigured = FALSE;
    RtlZeroMemory(config->ExpectedPasswordHash, HIC_GK_PASSWORD_HASH_SIZE);

    // Security policy
    config->MaxAuthAttempts = HIC_GK_MAX_PASSWORD_ATTEMPTS;
    config->LockoutDurationCycles = HIC_GK_LOCKOUT_DURATION_MS * 10000; // Convert ms to ~cycles (approx)
    config->RequireSessionToken = TRUE;

    // Input monitoring
    config->InputBufferSize = 256;
    config->ListeningTimeoutCycles = 30000 * 1000000; // ~30 seconds at 1GHz TSC
}

// ============================================================================
// Per-vCPU Initialization
// ============================================================================
NTSTATUS HicGatekeeperVcpuInit(PVCPU vcpu)
{
    if (!vcpu) return STATUS_INVALID_PARAMETER;

    PHIC_GATEKEEPER_VCPU_STATE gk = &vcpu->Gatekeeper;
    RtlZeroMemory(gk, sizeof(HIC_GATEKEEPER_VCPU_STATE));

    gk->CurrentState = HIC_GK_STATE_IDLE;
    gk->TriggerMatchIndex = 0;
    gk->FailedAttempts = 0;
    gk->LockoutExpiresAt = 0;
    gk->SessionValidated = FALSE;

    // Copy default config
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_GatekeeperGlobalLock, &oldIrql);
    RtlCopyMemory(&gk->Config, &g_GatekeeperDefaultConfig, sizeof(HIC_GATEKEEPER_CONFIG));
    KeReleaseSpinLock(&g_GatekeeperGlobalLock, oldIrql);

    return STATUS_SUCCESS;
}

VOID HicGatekeeperVcpuCleanup(PVCPU vcpu)
{
    if (!vcpu) return;
    PHIC_GATEKEEPER_VCPU_STATE gk = &vcpu->Gatekeeper;
    RtlZeroMemory(gk, sizeof(HIC_GATEKEEPER_VCPU_STATE));
}

// ============================================================================
// Global Initialization
// ============================================================================
NTSTATUS HicGatekeeperGlobalInit(VOID)
{
    if (g_GatekeeperInitialized) return STATUS_SUCCESS;

    KeInitializeSpinLock(&g_GatekeeperGlobalLock);
    HicGatekeeperSetDefaults(&g_GatekeeperDefaultConfig);
    g_GatekeeperInitialized = TRUE;

    KdPrint(("HIC Gatekeeper: Global init complete\n"));
    return STATUS_SUCCESS;
}

VOID HicGatekeeperGlobalCleanup(VOID)
{
    if (!g_GatekeeperInitialized) return;

    KIRQL oldIrql;
    KeAcquireSpinLock(&g_GatekeeperGlobalLock, &oldIrql);
    RtlZeroMemory(&g_GatekeeperDefaultConfig, sizeof(HIC_GATEKEEPER_CONFIG));
    g_GatekeeperInitialized = FALSE;
    KeReleaseSpinLock(&g_GatekeeperGlobalLock, oldIrql);

    KdPrint(("HIC Gatekeeper: Global cleanup complete\n"));
}

// ============================================================================
// Configuration API
// ============================================================================
NTSTATUS HicGatekeeperSetDefaultConfig(PHIC_GATEKEEPER_CONFIG config)
{
    if (!config) return STATUS_INVALID_PARAMETER;

    KIRQL oldIrql;
    KeAcquireSpinLock(&g_GatekeeperGlobalLock, &oldIrql);
    RtlCopyMemory(&g_GatekeeperDefaultConfig, config, sizeof(HIC_GATEKEEPER_CONFIG));
    KeReleaseSpinLock(&g_GatekeeperGlobalLock, oldIrql);

    return STATUS_SUCCESS;
}

NTSTATUS HicGatekeeperSetPasswordHash(PVCPU vcpu, PUINT8 hash)
{
    if (!vcpu || !hash) return STATUS_INVALID_PARAMETER;

    PHIC_GATEKEEPER_VCPU_STATE gk = &vcpu->Gatekeeper;
    RtlCopyMemory(gk->Config.ExpectedPasswordHash, hash, HIC_GK_PASSWORD_HASH_SIZE);
    gk->Config.PasswordHashConfigured = TRUE;

    KdPrint(("HIC Gatekeeper: Password hash configured for CPU %u\n", vcpu->CpuIndex));
    return STATUS_SUCCESS;
}

NTSTATUS HicGatekeeperSetTriggerPrefix(PVCPU vcpu, PUINT8 prefix, UINT32 len)
{
    if (!vcpu || !prefix || len == 0 || len > HIC_GK_MAX_TRIGGER_PREFIX_LEN) {
        return STATUS_INVALID_PARAMETER;
    }

    PHIC_GATEKEEPER_VCPU_STATE gk = &vcpu->Gatekeeper;
    RtlCopyMemory(gk->Config.TriggerPrefix, prefix, len);
    gk->Config.TriggerPrefixLen = len;
    gk->TriggerMatchIndex = 0; // Reset match state

    KdPrint(("HIC Gatekeeper: Trigger prefix updated for CPU %u (len=%u)\n", 
             vcpu->CpuIndex, len));
    return STATUS_SUCCESS;
}

// ============================================================================
// State Queries
// ============================================================================
HIC_GATEKEEPER_STATE HicGatekeeperGetState(PVCPU vcpu)
{
    if (!vcpu) return HIC_GK_STATE_IDLE;
    return vcpu->Gatekeeper.CurrentState;
}

BOOLEAN HicGatekeeperIsReady(PVCPU vcpu)
{
    if (!vcpu) return FALSE;
    return vcpu->Gatekeeper.CurrentState == HIC_GK_STATE_READY;
}

BOOLEAN HicGatekeeperIsListening(PVCPU vcpu)
{
    if (!vcpu) return FALSE;
    return vcpu->Gatekeeper.CurrentState == HIC_GK_STATE_LISTENING;
}

// ============================================================================
// Input Processing (called from keyboard/input interceptor)
// ============================================================================
BOOLEAN HicGatekeeperProcessInputByte(PVCPU vcpu, UINT8 inputByte)
{
    if (!vcpu) return FALSE;

    PHIC_GATEKEEPER_VCPU_STATE gk = &vcpu->Gatekeeper;
    UINT64 now = __rdtsc();

    // Check lockout
    if (gk->CurrentState == HIC_GK_STATE_LOCKED) {
        if (now >= gk->LockoutExpiresAt) {
            // Lockout expired, return to IDLE
            gk->CurrentState = HIC_GK_STATE_IDLE;
            gk->FailedAttempts = 0;
            gk->LockoutExpiresAt = 0;
            KdPrint(("HIC Gatekeeper: Lockout expired, returning to IDLE\n"));
        } else {
            return FALSE; // Still locked
        }
    }

    // Only process trigger matching in LISTENING state
    if (gk->CurrentState != HIC_GK_STATE_LISTENING) {
        return FALSE;
    }

    // Check listening timeout
    if (gk->LastInputTimestamp != 0) {
        UINT64 elapsed = now - gk->LastInputTimestamp;
        if (elapsed > gk->Config.ListeningTimeoutCycles) {
            // Timeout - disarm
            gk->CurrentState = HIC_GK_STATE_IDLE;
            gk->TriggerMatchIndex = 0;
            KdPrint(("HIC Gatekeeper: Listening timeout, disarmed\n"));
            return FALSE;
        }
    }

    gk->LastInputTimestamp = now;

    // Add to circular buffer
    gk->InputBuffer[gk->InputBufferHead] = inputByte;
    gk->InputBufferHead = (gk->InputBufferHead + 1) % gk->Config.InputBufferSize;
    if (gk->InputBufferCount < gk->Config.InputBufferSize) {
        gk->InputBufferCount++;
    }

    // Check trigger prefix match
    UINT8 expectedByte = gk->Config.TriggerPrefix[gk->TriggerMatchIndex];
    
    if (inputByte == expectedByte) {
        gk->TriggerMatchIndex++;
        
        if (gk->TriggerMatchIndex >= gk->Config.TriggerPrefixLen) {
            // Full trigger matched!
            gk->TotalTriggerMatches++;
            gk->TriggerMatchIndex = 0;
            
            KdPrint(("HIC Gatekeeper: Trigger matched! Awaiting HIC_HC_AUTH_PASSWORD\n"));
            
            // Stay in LISTENING - waiting for hypercall auth
            // The hypercall will validate the password hash
            return TRUE; // Indicate trigger matched
        }
    } else {
        // Mismatch - reset match index (could implement KMP for overlapping prefixes)
        gk->TriggerMatchIndex = 0;
        
        // Check if the mismatched byte could be start of new match
        if (inputByte == gk->Config.TriggerPrefix[0]) {
            gk->TriggerMatchIndex = 1;
        }
    }

    return FALSE;
}

// ============================================================================
// Hypercall Command Handlers
// ============================================================================

// HIC_HC_CMD_ARM_GATEKEEPER - Arm the gatekeeper (enter LISTENING state)
NTSTATUS HicGatekeeperHandleArm(PVCPU vcpu, PHIC_HYPERCALL_PACKET packet)
{
    if (!vcpu || !packet) return STATUS_INVALID_PARAMETER;

    PHIC_GATEKEEPER_VCPU_STATE gk = &vcpu->Gatekeeper;
    PHIC_HC_PAYLOAD_ARM_GATEKEEPER payload = (PHIC_HC_PAYLOAD_ARM_GATEKEEPER)packet->Payload;

    // Validate session if required
    if (gk->Config.RequireSessionToken) {
        PHIC_SESSION session = HicFindSessionByToken(packet->SessionToken);
        if (!session || session->ClientCpuIndex != vcpu->CpuIndex) {
            KdPrint(("HIC Gatekeeper: ARM failed - invalid session\n"));
            return STATUS_ACCESS_DENIED;
        }
        gk->SessionValidated = TRUE;
    }

    // Check if already armed or ready
    if (gk->CurrentState == HIC_GK_STATE_LISTENING || gk->CurrentState == HIC_GK_STATE_READY) {
        return STATUS_ALREADY_COMMITTED;
    }

    // Check lockout
    UINT64 now = __rdtsc();
    if (gk->CurrentState == HIC_GK_STATE_LOCKED && now < gk->LockoutExpiresAt) {
        return STATUS_ACCOUNT_LOCKED_OUT;
    }

    // Apply custom prefix if provided
    if (!payload->UseDefaultPrefix && payload->CustomPrefixLen > 0) {
        RtlCopyMemory(gk->Config.TriggerPrefix, payload->CustomPrefix, payload->CustomPrefixLen);
        gk->Config.TriggerPrefixLen = payload->CustomPrefixLen;
    } else {
        // Use default from config
        KIRQL oldIrql;
        KeAcquireSpinLock(&g_GatekeeperGlobalLock, &oldIrql);
        RtlCopyMemory(gk->Config.TriggerPrefix, g_GatekeeperDefaultConfig.TriggerPrefix, 
                      g_GatekeeperDefaultConfig.TriggerPrefixLen);
        gk->Config.TriggerPrefixLen = g_GatekeeperDefaultConfig.TriggerPrefixLen;
        KeReleaseSpinLock(&g_GatekeeperGlobalLock, oldIrql);
    }

    // Apply custom timeout
    if (payload->ListeningTimeoutMs > 0) {
        gk->Config.ListeningTimeoutCycles = payload->ListeningTimeoutMs * 10000;
    }

    // Reset state
    gk->TriggerMatchIndex = 0;
    gk->InputBufferCount = 0;
    gk->InputBufferHead = 0;
    gk->LastInputTimestamp = 0;
    gk->CurrentState = HIC_GK_STATE_LISTENING;

    KdPrint(("HIC Gatekeeper: ARMED (LISTENING) for CPU %u, prefix len=%u\n", 
             vcpu->CpuIndex, gk->Config.TriggerPrefixLen));

    return STATUS_SUCCESS;
}

// HIC_HC_CMD_DISARM_GATEKEEPER - Disarm gatekeeper (return to IDLE)
NTSTATUS HicGatekeeperHandleDisarm(PVCPU vcpu, PHIC_HYPERCALL_PACKET packet)
{
    if (!vcpu) return STATUS_INVALID_PARAMETER;

    PHIC_GATEKEEPER_VCPU_STATE gk = &vcpu->Gatekeeper;

    // Validate session
    PHIC_SESSION session = HicFindSessionByToken(packet->SessionToken);
    if (!session || session->ClientCpuIndex != vcpu->CpuIndex) {
        return STATUS_ACCESS_DENIED;
    }

    if (gk->CurrentState == HIC_GK_STATE_IDLE) {
        return STATUS_SUCCESS; // Already disarmed
    }

    gk->CurrentState = HIC_GK_STATE_IDLE;
    gk->TriggerMatchIndex = 0;
    gk->InputBufferCount = 0;
    gk->LastInputTimestamp = 0;
    gk->SessionValidated = FALSE;

    KdPrint(("HIC Gatekeeper: DISARMED (IDLE) for CPU %u\n", vcpu->CpuIndex));
    return STATUS_SUCCESS;
}

// HIC_HC_CMD_AUTH_PASSWORD - Submit password hash for authentication
NTSTATUS HicGatekeeperHandleAuthPassword(PVCPU vcpu, PHIC_HYPERCALL_PACKET packet)
{
    if (!vcpu || !packet) return STATUS_INVALID_PARAMETER;

    PHIC_GATEKEEPER_VCPU_STATE gk = &vcpu->Gatekeeper;
    PHIC_HC_PAYLOAD_AUTH_PASSWORD payload = (PHIC_HC_PAYLOAD_AUTH_PASSWORD)packet->Payload;
    PHIC_HC_PAYLOAD_AUTH_PASSWORD_RESP resp = (PHIC_HC_PAYLOAD_AUTH_PASSWORD_RESP)packet->Payload;

    // Must be in LISTENING state
    if (gk->CurrentState != HIC_GK_STATE_LISTENING) {
        KdPrint(("HIC Gatekeeper: AUTH failed - not in LISTENING state (state=%d)\n", 
                 gk->CurrentState));
        
        // Trigger fail-closed for invalid sequence
        HicGatekeeperTriggerFailClosed(vcpu, HW_DIAG_FAIL_AUTH_NOT_LISTENING, 
                                       "Auth attempted without arming gatekeeper");
        return STATUS_INVALID_DEVICE_STATE;
    }

    // Validate session token
    PHIC_SESSION session = HicFindSessionByToken(payload->SessionToken);
    if (!session || session->ClientCpuIndex != vcpu->CpuIndex) {
        gk->TotalAuthFailures++;
        KdPrint(("HIC Gatekeeper: AUTH failed - invalid session token\n"));
        
        HicGatekeeperTriggerFailClosed(vcpu, HW_DIAG_FAIL_AUTH_SESSION_INVALID,
                                       "Invalid session token in auth password");
        return STATUS_ACCESS_DENIED;
    }

    // Check if password hash is configured
    if (!gk->Config.PasswordHashConfigured) {
        KdPrint(("HIC Gatekeeper: AUTH failed - password hash not configured\n"));
        HicGatekeeperTriggerFailClosed(vcpu, HW_DIAG_FAIL_AUTH_INVALID_HASH,
                                       "Password hash not configured on hypervisor");
        return STATUS_NOT_CONFIGURED;
    }

    // Check lockout
    UINT64 now = __rdtsc();
    if (gk->CurrentState == HIC_GK_STATE_LOCKED && now < gk->LockoutExpiresAt) {
        resp->Success = FALSE;
        resp->NewState = HIC_GK_STATE_LOCKED;
        resp->RemainingAttempts = 0;
        resp->LockoutExpiresAt = gk->LockoutExpiresAt;
        return STATUS_ACCOUNT_LOCKED_OUT;
    }

    gk->TotalAuthAttempts++;

    // Verify password hash (constant-time comparison)
    BOOLEAN hashMatch = HicGkConstantTimeCompare(payload->PasswordHash, 
                                                  gk->Config.ExpectedPasswordHash,
                                                  HIC_GK_PASSWORD_HASH_SIZE);

    if (hashMatch) {
        // SUCCESS - transition to READY
        gk->CurrentState = HIC_GK_STATE_READY;
        gk->FailedAttempts = 0;
        gk->LockoutExpiresAt = 0;
        gk->SessionValidated = TRUE;

        // Generate new session token for rotation (optional)
        HicGkGenerateNonce(resp->SessionToken, HIC_HYPERCALL_SESSION_TOKEN_SIZE);

        resp->Success = TRUE;
        resp->NewState = HIC_GK_STATE_READY;
        resp->RemainingAttempts = gk->Config.MaxAuthAttempts;
        resp->LockoutExpiresAt = 0;

        KdPrint(("HIC Gatekeeper: AUTH SUCCESS - READY state for CPU %u\n", vcpu->CpuIndex));
        return STATUS_SUCCESS;
    } else {
        // FAILURE - increment attempts
        gk->FailedAttempts++;
        gk->TotalAuthFailures++;

        UINT32 remaining = (gk->FailedAttempts >= gk->Config.MaxAuthAttempts) ? 0 : 
                          (gk->Config.MaxAuthAttempts - gk->FailedAttempts);

        resp->Success = FALSE;
        resp->NewState = gk->CurrentState;
        resp->RemainingAttempts = remaining;
        resp->LockoutExpiresAt = 0;

        KdPrint(("HIC Gatekeeper: AUTH FAILED - attempt %u/%u for CPU %u\n", 
                 gk->FailedAttempts, gk->Config.MaxAuthAttempts, vcpu->CpuIndex));

        // Check brute-force limit
        if (gk->FailedAttempts >= gk->Config.MaxAuthAttempts) {
            gk->CurrentState = HIC_GK_STATE_LOCKED;
            gk->LockoutExpiresAt = now + gk->Config.LockoutDurationCycles;
            gk->TotalLockouts++;
            resp->NewState = HIC_GK_STATE_LOCKED;
            resp->LockoutExpiresAt = gk->LockoutExpiresAt;

            KdPrint(("HIC Gatekeeper: LOCKED OUT for CPU %u (max attempts reached)\n", 
                     vcpu->CpuIndex));

            HicGatekeeperTriggerFailClosed(vcpu, HW_DIAG_FAIL_AUTH_MAX_ATTEMPTS,
                                           "Maximum authentication attempts exceeded");
            return STATUS_ACCOUNT_LOCKED_OUT;
        }

        return STATUS_WRONG_PASSWORD;
    }
}

// HIC_HC_CMD_GET_GATEKEEPER_STATUS - Get gatekeeper status
NTSTATUS HicGatekeeperHandleGetStatus(PVCPU vcpu, PHIC_HYPERCALL_PACKET packet)
{
    if (!vcpu || !packet) return STATUS_INVALID_PARAMETER;

    PHIC_GATEKEEPER_VCPU_STATE gk = &vcpu->Gatekeeper;
    PHIC_HC_PAYLOAD_GET_GATEKEEPER_STATUS resp = 
        (PHIC_HC_PAYLOAD_GET_GATEKEEPER_STATUS)packet->Payload;

    resp->CurrentState = gk->CurrentState;
    resp->FailedAttempts = gk->FailedAttempts;
    resp->MaxAttempts = gk->Config.MaxAuthAttempts;
    resp->LockoutExpiresAt = gk->LockoutExpiresAt;
    RtlCopyMemory(resp->TriggerPrefix, gk->Config.TriggerPrefix, gk->Config.TriggerPrefixLen);
    resp->TriggerPrefixLen = gk->Config.TriggerPrefixLen;
    resp->PasswordHashConfigured = gk->Config.PasswordHashConfigured;
    resp->TotalTriggerMatches = gk->TotalTriggerMatches;
    resp->TotalAuthAttempts = gk->TotalAuthAttempts;
    resp->TotalAuthFailures = gk->TotalAuthFailures;
    resp->TotalLockouts = gk->TotalLockouts;

    packet->PayloadSize = sizeof(HIC_HC_PAYLOAD_GET_GATEKEEPER_STATUS);
    return STATUS_SUCCESS;
}

// HIC_HC_CMD_CONFIG_GATEKEEPER - Configure gatekeeper (privileged)
NTSTATUS HicGatekeeperHandleConfig(PVCPU vcpu, PHIC_HYPERCALL_PACKET packet)
{
    if (!vcpu || !packet) return STATUS_INVALID_PARAMETER;

    PHIC_GATEKEEPER_VCPU_STATE gk = &vcpu->Gatekeeper;
    PHIC_HC_PAYLOAD_CONFIG_GATEKEEPER payload = (PHIC_HC_PAYLOAD_CONFIG_GATEKEEPER)packet->Payload;

    // Must have privileged session
    PHIC_SESSION session = HicFindSessionByToken(packet->SessionToken);
    if (!session || !session->Privileged) {
        return STATUS_PRIVILEGE_NOT_HELD;
    }

    if (payload->SetPasswordHash) {
        RtlCopyMemory(gk->Config.ExpectedPasswordHash, payload->NewPasswordHash, 
                      HIC_GK_PASSWORD_HASH_SIZE);
        gk->Config.PasswordHashConfigured = TRUE;
        KdPrint(("HIC Gatekeeper: Password hash updated via config (CPU %u)\n", vcpu->CpuIndex));
    }

    if (payload->SetTriggerPrefix) {
        if (payload->NewTriggerPrefixLen > 0 && 
            payload->NewTriggerPrefixLen <= HIC_GK_MAX_TRIGGER_PREFIX_LEN) {
            RtlCopyMemory(gk->Config.TriggerPrefix, payload->NewTriggerPrefix, 
                          payload->NewTriggerPrefixLen);
            gk->Config.TriggerPrefixLen = payload->NewTriggerPrefixLen;
            gk->TriggerMatchIndex = 0;
            KdPrint(("HIC Gatekeeper: Trigger prefix updated via config (CPU %u)\n", 
                     vcpu->CpuIndex));
        }
    }

    if (payload->SetMaxAttempts) {
        gk->Config.MaxAuthAttempts = payload->NewMaxAttempts;
    }

    if (payload->SetLockoutDuration) {
        gk->Config.LockoutDurationCycles = payload->NewLockoutDurationMs * 10000;
    }

    return STATUS_SUCCESS;
}

// ============================================================================
// Internal Accessor Functions
// ============================================================================
PHIC_GATEKEEPER_VCPU_STATE HicGatekeeperGetInternalStatePtr(PVCPU vcpu)
{
    if (!vcpu) return NULL;
    return &vcpu->Gatekeeper;
}

PHIC_GATEKEEPER_STATE* HicGatekeeperGetStatePtr(PVCPU vcpu)
{
    if (!vcpu) return NULL;
    return &vcpu->Gatekeeper.CurrentState;
}

// ============================================================================
// Statistics
// ============================================================================
VOID HicGatekeeperGetStatistics(PVCPU vcpu, 
                                 PUINT64 triggerMatches,
                                 PUINT64 authAttempts,
                                 PUINT64 authFailures,
                                 PUINT64 lockouts)
{
    if (!vcpu) return;

    PHIC_GATEKEEPER_VCPU_STATE gk = &vcpu->Gatekeeper;

    if (triggerMatches) *triggerMatches = gk->TotalTriggerMatches;
    if (authAttempts) *authAttempts = gk->TotalAuthAttempts;
    if (authFailures) *authFailures = gk->TotalAuthFailures;
    if (lockouts) *lockouts = gk->TotalLockouts;
}

// ============================================================================
// Fail-Closed Trigger
// ============================================================================
VOID HicGatekeeperTriggerFailClosed(PVCPU vcpu, UINT32 errorCode, PCSTR reason)
{
    CHAR fullReason[512];
    RtlStringCbPrintfA(fullReason, sizeof(fullReason), 
                       "GATEKEEPER AUTH FAILURE [0x%X]: %s (CPU %u)", 
                       errorCode, reason, vcpu ? vcpu->CpuIndex : 0xFF);
    
    KdPrint(("HIC Gatekeeper: %s\n", fullReason));
    HwDiagEnterFailClosed(fullReason);
}