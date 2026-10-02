// ============================================================================

// VMCALL/VMMCALL-based communication between Guest and Hypervisor (Ring -1)
// ============================================================================
#include "hvcore.h"
#include "hv_vmx.h"
#include "hardware_identity.h"
#include "hv_interceptor.h"
#include "hv_peripheral_spoof.h"
#include "hv_network_spoof.h"
#include "vmm_transparency.h"
#include "hw_self_diagnostic.h"
#include "hv_hypercall.h"

// ============================================================================
// Global State
// ============================================================================
HIC_HYPERCALL_STATE g_HicHypercallState = {0};

// ============================================================================
// Internal Helpers
// ============================================================================

// X25519 / Ed25519 stubs - in production use proper crypto library
static VOID HicCryptoX25519(PUINT8 outPublic, PUINT8 privateKey, PUINT8 peerPublic)
{
    // Placeholder: In production, use libsodium or Windows CNG
    // For now, simple key derivation
    for (int i = 0; i < 32; i++) {
        outPublic[i] = privateKey[i] ^ peerPublic[i];
    }
}

static VOID HicCryptoHmacSha256(PUINT8 outMac, PUINT8 key, UINT32 keyLen, PUINT8 data, UINT32 dataLen)
{
    // Placeholder: In production, use proper HMAC-SHA256
    // Simple XOR-based MAC for structure validation
    for (int i = 0; i < 32; i++) {
        outMac[i] = key[i % keyLen] ^ data[i % dataLen] ^ (UINT8)(dataLen >> (i % 8));
    }
}

static VOID HicCryptoGenerateNonce(PUINT8 nonce, UINT32 len)
{
    // Use TSC + RDRAND if available
    UINT64 tsc = __rdtsc();
    for (UINT32 i = 0; i < len; i++) {
        nonce[i] = (UINT8)(tsc >> (i % 8));
    }
}

// Session Management
static PHIC_SESSION HicFindSessionByToken(PUINT8 token)
{
    for (UINT32 i = 0; i < HIC_MAX_SESSIONS; i++) {
        if (g_HicHypercallState.Sessions[i].Active &&
            RtlCompareMemory(g_HicHypercallState.Sessions[i].Token, token, HIC_HYPERCALL_SESSION_TOKEN_SIZE) == HIC_HYPERCALL_SESSION_TOKEN_SIZE) {
            return &g_HicHypercallState.Sessions[i];
        }
    }
    return NULL;
}

static PHIC_SESSION HicAllocateSession(PVCPU vcpu)
{
    for (UINT32 i = 0; i < HIC_MAX_SESSIONS; i++) {
        if (!g_HicHypercallState.Sessions[i].Active) {
            PHIC_SESSION s = &g_HicHypercallState.Sessions[i];
            RtlZeroMemory(s, sizeof(HIC_SESSION));
            HicCryptoGenerateNonce(s->Token, HIC_HYPERCALL_SESSION_TOKEN_SIZE);
            s->CreatedAt = __rdtsc();
            s->ExpiresAt = s->CreatedAt + (HIC_SESSION_TIMEOUT_MS * 10000); // Convert to cycles approx
            s->ClientCpuIndex = vcpu->CpuIndex;
            s->Active = TRUE;
            g_HicHypercallState.ActiveSessionCount++;
            return s;
        }
    }
    return NULL;
}

static VOID HicFreeSession(PHIC_SESSION session)
{
    if (session) {
        session->Active = FALSE;
        RtlZeroMemory(session->Token, HIC_HYPERCALL_SESSION_TOKEN_SIZE);
        RtlZeroMemory(session->SharedSecret, 32);
        g_HicHypercallState.ActiveSessionCount--;
    }
}

// ============================================================================
// Public API: Global Initialization
// ============================================================================
NTSTATUS HicHypercallGlobalInit(VOID)
{
    if (g_HicHypercallState.Initialized) {
        return STATUS_SUCCESS;
    }

    KdPrint(("HIC Hypercall: Global initialization...\n"));

    KeInitializeSpinLock(&g_HicHypercallState.GlobalLock);
    
    RtlZeroMemory(&g_HicHypercallState, sizeof(HIC_HYPERCALL_STATE));
    KeInitializeSpinLock(&g_HicHypercallState.GlobalLock);
    
    // Generate server key pair
    HicCryptoGenerateNonce(g_HicHypercallState.ServerPrivateKey, 32);
    HicCryptoX25519(g_HicHypercallState.ServerPublicKey, 
                     g_HicHypercallState.ServerPrivateKey, 
                     g_HicHypercallState.ServerPrivateKey); // Self for now
    
    g_HicHypercallState.GlobalSequenceNumber = 1;
    g_HicHypercallState.Initialized = TRUE;
    
    KdPrint(("HIC Hypercall: Global init complete\n"));
    return STATUS_SUCCESS;
}

VOID HicHypercallGlobalCleanup(VOID)
{
    if (!g_HicHypercallState.Initialized) return;

    KdPrint(("HIC Hypercall: Global cleanup...\n"));
    
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_HicHypercallState.GlobalLock, &oldIrql);
    
    // Close all sessions
    for (UINT32 i = 0; i < HIC_MAX_SESSIONS; i++) {
        if (g_HicHypercallState.Sessions[i].Active) {
            HicFreeSession(&g_HicHypercallState.Sessions[i]);
        }
    }
    
    RtlZeroMemory(g_HicHypercallState.ServerPrivateKey, 32);
    RtlZeroMemory(g_HicHypercallState.ServerPublicKey, 32);
    
    g_HicHypercallState.Initialized = FALSE;
    KeReleaseSpinLock(&g_HicHypercallState.GlobalLock, oldIrql);
}

// ============================================================================
// Security & Validation
// ============================================================================
BOOLEAN HicHypercallValidatePacket(PHIC_HYPERCALL_PACKET packet, UINT32 packetSize)
{
    if (!packet) return FALSE;
    
    // Check minimum size
    if (packetSize < FIELD_OFFSET(HIC_HYPERCALL_PACKET, Payload)) {
        return FALSE;
    }
    
    // Check magic
    if (packet->Magic != HIC_HYPERCALL_MAGIC) {
        KdPrint(("HIC Hypercall: Invalid magic 0x%llX\n", packet->Magic));
        return FALSE;
    }
    
    // Check version
    if (packet->Version != HIC_HYPERCALL_VERSION) {
        KdPrint(("HIC Hypercall: Invalid version %u\n", packet->Version));
        return FALSE;
    }
    
    // Check command ID
    if (packet->CommandId == 0 || packet->CommandId >= HIC_HC_CMD_MAX) {
        KdPrint(("HIC Hypercall: Invalid command %u\n", packet->CommandId));
        return FALSE;
    }
    
    // Check payload size
    if (packet->PayloadSize > HIC_HYPERCALL_MAX_PAYLOAD) {
        KdPrint(("HIC Hypercall: Payload too large %u\n", packet->PayloadSize));
        return FALSE;
    }
    
    // Verify total packet size matches
    UINT32 expectedSize = FIELD_OFFSET(HIC_HYPERCALL_PACKET, Payload) + packet->PayloadSize;
    if (packetSize != expectedSize) {
        KdPrint(("HIC Hypercall: Size mismatch: got %u, expected %u\n", packetSize, expectedSize));
        return FALSE;
    }
    
    return TRUE;
}

BOOLEAN HicHypercallVerifyMac(PHIC_HYPERCALL_PACKET packet, PUINT8 sharedSecret)
{
    if (packet->Flags & HIC_HC_FLAG_NO_MAC) {
        return TRUE; // Skip for session init
    }
    
    // Compute expected MAC
    UINT8 expectedMac[32];
    HicCryptoHmacSha256(expectedMac, sharedSecret, 32, 
                        (PUINT8)packet, FIELD_OFFSET(HIC_HYPERCALL_PACKET, Mac));
    
    return RtlCompareMemory(expectedMac, packet->Mac, 32) == 32;
}

VOID HicHypercallComputeMac(PHIC_HYPERCALL_PACKET packet, PUINT8 sharedSecret)
{
    HicCryptoHmacSha256(packet->Mac, sharedSecret, 32,
                        (PUINT8)packet, FIELD_OFFSET(HIC_HYPERCALL_PACKET, Mac));
}

NTSTATUS HicHypercallSanitizePayload(PHIC_HYPERCALL_PACKET packet)
{
    // Validate all pointers in payload are within bounds
    // This is a simplified version - in production, validate each command's payload structure
    
    if (packet->PayloadSize > HIC_HYPERCALL_MAX_PAYLOAD) {
        return STATUS_BUFFER_TOO_SMALL;
    }
    
    // Ensure payload is readable/writable
    // In Ring -1, we assume the guest memory is mapped and accessible
    // Real implementation would probe the guest pages
    
    return STATUS_SUCCESS;
}

// ============================================================================
// Session Management
// ============================================================================
NTSTATUS HicHypercallCreateSession(PVCPU vcpu, PHIC_HYPERCALL_PACKET packet)
{
    if (!g_HicHypercallState.Initialized) return STATUS_NOT_INITIALIZED;
    
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_HicHypercallState.GlobalLock, &oldIrql);
    
    PHIC_SESSION session = HicAllocateSession(vcpu);
    if (!session) {
        KeReleaseSpinLock(&g_HicHypercallState.GlobalLock, oldIrql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    
    // Derive shared secret from client public key
    PHIC_HC_PAYLOAD_SESSION_INIT initPayload = (PHIC_HC_PAYLOAD_SESSION_INIT)packet->Payload;
    HicCryptoX25519(session->SharedSecret, 
                     g_HicHypercallState.ServerPrivateKey,
                     initPayload->PublicKey);
    
    // Build response
    PHIC_HC_PAYLOAD_SESSION_INIT_RESP respPayload = (PHIC_HC_PAYLOAD_SESSION_INIT_RESP)packet->Payload;
    RtlCopyMemory(respPayload->SessionToken, session->Token, HIC_HYPERCALL_SESSION_TOKEN_SIZE);
    HicCryptoGenerateNonce((PUINT8)&respPayload->ServerNonce, 8);
    RtlCopyMemory(respPayload->ServerPublicKey, g_HicHypercallState.ServerPublicKey, 32);
    respPayload->SessionExpiryMs = HIC_SESSION_TIMEOUT_MS;
    
    packet->CommandId = HIC_HC_CMD_SESSION_INIT;
    packet->PayloadSize = sizeof(HIC_HC_PAYLOAD_SESSION_INIT_RESP);
    packet->Flags |= HIC_HC_FLAG_RESPONSE;
    packet->SequenceNumber = g_HicHypercallState.GlobalSequenceNumber++;
    
    // Compute MAC
    HicHypercallComputeMac(packet, session->SharedSecret);
    
    KeReleaseSpinLock(&g_HicHypercallState.GlobalLock, oldIrql);
    return STATUS_SUCCESS;
}

NTSTATUS HicHypercallValidateSession(PVCPU vcpu, PHIC_HYPERCALL_PACKET packet)
{
    if (!g_HicHypercallState.Initialized) return STATUS_NOT_INITIALIZED;
    
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_HicHypercallState.GlobalLock, &oldIrql);
    
    PHIC_SESSION session = HicFindSessionByToken(packet->SessionToken);
    if (!session) {
        KeReleaseSpinLock(&g_HicHypercallState.GlobalLock, oldIrql);
        g_HicHypercallState.AuthFailures++;
        return STATUS_ACCESS_DENIED;
    }
    
    // Check expiry
    UINT64 now = __rdtsc();
    if (now > session->ExpiresAt) {
        HicFreeSession(session);
        KeReleaseSpinLock(&g_HicHypercallState.GlobalLock, oldIrql);
        g_HicHypercallState.AuthFailures++;
        return STATUS_SESSION_EXPIRED;
    }
    
    // Check CPU binding
    if (session->ClientCpuIndex != vcpu->CpuIndex) {
        KeReleaseSpinLock(&g_HicHypercallState.GlobalLock, oldIrql);
        g_HicHypercallState.AuthFailures++;
        return STATUS_ACCESS_DENIED;
    }
    
    // Verify MAC
    if (!HicHypercallVerifyMac(packet, session->SharedSecret)) {
        KeReleaseSpinLock(&g_HicHypercallState.GlobalLock, oldIrql);
        g_HicHypercallState.AuthFailures++;
        return STATUS_DATA_INTEGRITY_CHECK_FAILED;
    }
    
    // Check sequence number (replay protection)
    if (packet->SequenceNumber <= session->CreatedAt) { // Using CreatedAt as last sequence
        KeReleaseSpinLock(&g_HicHypercallState.GlobalLock, oldIrql);
        g_HicHypercallState.RejectedHypercall++;
        return STATUS_REPLAY_ATTACK;
    }
    
    session->CreatedAt = packet->SequenceNumber; // Update last sequence
    
    KeReleaseSpinLock(&g_HicHypercallState.GlobalLock, oldIrql);
    return STATUS_SUCCESS;
}

VOID HicHypercallCloseSession(PVCPU vcpu, PHIC_HYPERCALL_PACKET packet)
{
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_HicHypercallState.GlobalLock, &oldIrql);
    
    PHIC_SESSION session = HicFindSessionByToken(packet->SessionToken);
    if (session) {
        HicFreeSession(session);
    }
    
    KeReleaseSpinLock(&g_HicHypercallState.GlobalLock, oldIrql);
}

// ============================================================================
// Response Helper
// ============================================================================
NTSTATUS HicHypercallBuildResponse(PHIC_HYPERCALL_PACKET packet, 
                                    HIC_HYPERCALL_RESULT result,
                                    PVOID responsePayload, UINT32 payloadSize,
                                    PUINT8 sharedSecret)
{
    packet->Flags |= HIC_HC_FLAG_RESPONSE;
    packet->CommandId = (UINT32)result; // Result in command ID for response
    packet->PayloadSize = payloadSize;
    packet->SequenceNumber = g_HicHypercallState.GlobalSequenceNumber++;
    
    if (responsePayload && payloadSize > 0) {
        RtlCopyMemory(packet->Payload, responsePayload, payloadSize);
    }
    
    HicHypercallComputeMac(packet, sharedSecret);
    return STATUS_SUCCESS;
}

// ============================================================================
// Command Handlers
// ============================================================================

NTSTATUS HicHypercallHandleProfileChange(PVCPU vcpu, PHIC_HYPERCALL_PACKET packet)
{
    PHIC_HC_PAYLOAD_PROFILE_CHANGE payload = (PHIC_HC_PAYLOAD_PROFILE_CHANGE)packet->Payload;
    
    NTSTATUS status = HicLoadProfile(payload->TargetEra);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    
    // Trigger peripheral & network sync
    HicPeripheralSpoofSyncProfile();
    HicNetworkSpoofSyncProfile();
    
    // Sync interceptors
    HicInterceptorSyncProfile(vcpu);
    
    return STATUS_SUCCESS;
}

NTSTATUS HicHypercallHandleProfileCreate(PVCPU vcpu, PHIC_HYPERCALL_PACKET packet)
{
    PHIC_HC_PAYLOAD_PROFILE_CREATE payload = (PHIC_HC_PAYLOAD_PROFILE_CREATE)packet->Payload;
    
    PHIC_HARDWARE_PROFILE newProfile = NULL;
    NTSTATUS status = HicCreateProfile(payload->Era, &newProfile);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    
    if (payload->CopyFromActive && g_HicState.ProfileActive) {
        PHIC_HARDWARE_PROFILE active = HicGetActiveProfile();
        if (active) {
            RtlCopyMemory(newProfile, active, sizeof(HIC_HARDWARE_PROFILE));
            RtlStringCchCopyA(newProfile->ProfileName, 64, payload->ProfileName);
        }
    }
    
    return STATUS_SUCCESS;
}

NTSTATUS HicHypercallHandleProfileDelete(PVCPU vcpu, PHIC_HYPERCALL_PACKET packet)
{
    // Not implemented - would require shifting array
    return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS HicHypercallHandleProfileList(PVCPU vcpu, PHIC_HYPERCALL_PACKET packet)
{
    // Build response with profile list
    // Simplified for now
    return STATUS_SUCCESS;
}

NTSTATUS HicHypercallHandleProfileGet(PVCPU vcpu, PHIC_HYPERCALL_PACKET packet)
{
    PHIC_HARDWARE_PROFILE profile = HicGetActiveProfile();
    if (!profile) return STATUS_NOT_FOUND;
    
    // Copy profile to packet payload (truncated if needed)
    UINT32 copySize = min(packet->PayloadSize, sizeof(HIC_HARDWARE_PROFILE));
    RtlCopyMemory(packet->Payload, profile, copySize);
    packet->PayloadSize = copySize;
    
    return STATUS_SUCCESS;
}

NTSTATUS HicHypercallHandleGetStatus(PVCPU vcpu, PHIC_HYPERCALL_PACKET packet)
{
    HIC_HC_PAYLOAD_GET_STATUS status = {0};
    
    status.Initialized = g_HicState.Initialized;
    status.ProfileActive = g_HicState.ProfileActive;
    status.ActiveEra = g_HicState.ProfileActive ? 
        g_HicState.Profiles[g_HicState.ActiveProfileIndex].Era : HIC_ERA_MODERN_HIGH_END_2022;
    status.ActiveProfileIndex = g_HicState.ActiveProfileIndex;
    status.ProfileCount = g_HicState.ProfileCount;
    status.UptimeMs = 0; // Would need system time
    status.IntegrationFlags = (g_HicState.SecurityEmulationIntegrated ? 1 : 0) |
                              (g_HicState.TimingCompIntegrated ? 2 : 0) |
                              (g_HicState.ResilienceIntegrated ? 4 : 0);
    status.CoherenceFailures = g_HicState.CoherenceFailures;
    
    RtlCopyMemory(packet->Payload, &status, sizeof(status));
    packet->PayloadSize = sizeof(status);
    
    return STATUS_SUCCESS;
}

NTSTATUS HicHypercallHandleGetDiagnostics(PVCPU vcpu, PHIC_HYPERCALL_PACKET packet)
{
    HIC_HC_PAYLOAD_GET_DIAGNOSTICS diag = {0};
    
    RtlCopyMemory(diag.CoherenceChecks, g_HicState.LastValidation, 
                  sizeof(HIC_COHERENCE_RESULT) * HIC_CHECK_MAX);
    
    RtlStringCchCopyA(diag.LastError, 256, "No error");
    diag.LastErrorCode = 0;
    diag.FailClosedArmed = FALSE; // Would check fail-closed state
    diag.FailClosedTriggered = FALSE;
    
    RtlCopyMemory(packet->Payload, &diag, sizeof(diag));
    packet->PayloadSize = sizeof(diag);
    
    return STATUS_SUCCESS;
}

NTSTATUS HicHypercallHandleGetStatistics(PVCPU vcpu, PHIC_HYPERCALL_PACKET packet)
{
    HIC_HC_PAYLOAD_GET_STATISTICS stats = {0};
    
    stats.MacIntercepts = g_HicState.MacIntercepts;
    stats.EdidIntercepts = g_HicState.EdidIntercepts;
    stats.SmbiosIntercepts = g_HicState.SmbiosIntercepts;
    stats.TcpParamIntercepts = g_HicState.TcpParamIntercepts;
    
    // Get peripheral stats
    UINT64 pciR, pciW, mmioR, mmioW, edidR, edidW, viol;
    HicPeripheralSpoofGetStatistics(&pciR, &pciW, &mmioR, &mmioW, &edidR, &edidW, &viol);
    stats.PciConfigIntercepts = pciR + pciW;
    stats.MmioIntercepts = mmioR + mmioW;
    stats.CoherenceViolations = viol;
    
    // Get network stats
    UINT64 macR, macW, oidQ, oidS, tcpP, regQ, netViol;
    HicNetworkSpoofGetStatistics(&macR, &macW, &oidQ, &oidS, &tcpP, &regQ, &netViol);
    stats.CoherenceViolations += netViol;
    
    // Get VM exit stats from vcpu
    if (vcpu) {
        stats.VmExitsTotal = 0;
        stats.VmExitCyclesTotal = vcpu->TimingComp.VmExitCyclesTotal;
        stats.AvgVmExitCycles = vcpu->TimingComp.VmExitCount > 0 ? 
            vcpu->TimingComp.VmExitCyclesTotal / vcpu->TimingComp.VmExitCount : 0;
    }
    
    RtlCopyMemory(packet->Payload, &stats, sizeof(stats));
    packet->PayloadSize = sizeof(stats);
    
    return STATUS_SUCCESS;
}

NTSTATUS HicHypercallHandleSyncClock(PVCPU vcpu, PHIC_HYPERCALL_PACKET packet)
{
    HIC_HC_PAYLOAD_SYNC_CLOCK sync = {0};
    
    sync.GuestTsc = ((PHIC_HC_PAYLOAD_SYNC_CLOCK)packet->Payload)->GuestTsc;
    sync.HostTsc = __rdtsc();
    sync.TscOffset = (INT64)(sync.HostTsc - sync.GuestTsc);
    sync.LatencyCycles = sync.HostTsc - sync.GuestTsc;
    
    // Update TSC offset in timing compensator
    vcpu->TimingComp.TscOffset = sync.TscOffset;
    
    RtlCopyMemory(packet->Payload, &sync, sizeof(sync));
    packet->PayloadSize = sizeof(sync);
    
    return STATUS_SUCCESS;
}

NTSTATUS HicHypercallHandleTriggerFailClosed(PVCPU vcpu, PHIC_HYPERCALL_PACKET packet)
{
    HwDiagEnterFailClosed("HIC Hypercall: Manual fail-closed triggered by authorized client");
    return STATUS_SUCCESS; // Never returns actually
}

NTSTATUS HicHypercallHandleSessionInit(PVCPU vcpu, PHIC_HYPERCALL_PACKET packet)
{
    return HicHypercallCreateSession(vcpu, packet);
}

NTSTATUS HicHypercallHandleGpuOverride(PVCPU vcpu, PHIC_HYPERCALL_PACKET packet)
{
    PHIC_HC_PAYLOAD_GPU_OVERRIDE payload = (PHIC_HC_PAYLOAD_GPU_OVERRIDE)packet->Payload;
    
    if (!g_HicState.ProfileActive) return STATUS_NOT_FOUND;
    
    PHIC_HARDWARE_PROFILE profile = &g_HicState.Profiles[g_HicState.ActiveProfileIndex];
    profile->Gpu.PciVendorId = payload->VendorId;
    profile->Gpu.PciDeviceId = payload->DeviceId;
    profile->Gpu.VideoMemoryMb = payload->VideoMemoryMb;
    profile->Gpu.CoreClockMhz = payload->CoreClockMhz;
    profile->Gpu.MemoryClockMhz = payload->MemoryClockMhz;
    profile->Gpu.CudaCores = payload->CudaCores;
    

    HicPeripheralSpoofSyncProfile();
    
    return STATUS_SUCCESS;
}

NTSTATUS HicHypercallHandleMonitorOverride(PVCPU vcpu, PHIC_HYPERCALL_PACKET packet)
{
    PHIC_HC_PAYLOAD_MONITOR_OVERRIDE payload = (PHIC_HC_PAYLOAD_MONITOR_OVERRIDE)packet->Payload;
    
    if (!g_HicState.ProfileActive) return STATUS_NOT_FOUND;
    
    PHIC_HARDWARE_PROFILE profile = &g_HicState.Profiles[g_HicState.ActiveProfileIndex];
    profile->Monitor.HActive = payload->HActive;
    profile->Monitor.VActive = payload->VActive;
    profile->Monitor.PixelClockKhz = payload->PixelClockKhz;
    profile->Monitor.PreferredRefreshRateHz = payload->RefreshRateHz;
    profile->Monitor.MaxSupportedRefreshHz = payload->RefreshRateHz;
    

    HicPeripheralSpoofSyncProfile();
    
    return STATUS_SUCCESS;
}

NTSTATUS HicHypercallHandleNetworkOverride(PVCPU vcpu, PHIC_HYPERCALL_PACKET packet)
{
    PHIC_HC_PAYLOAD_NETWORK_OVERRIDE payload = (PHIC_HC_PAYLOAD_NETWORK_OVERRIDE)packet->Payload;
    
    if (!g_HicState.ProfileActive) return STATUS_NOT_FOUND;
    
    PHIC_HARDWARE_PROFILE profile = &g_HicState.Profiles[g_HicState.ActiveProfileIndex];
    RtlCopyMemory(profile->Network.MacAddress, payload->MacAddress, 6);
    profile->Network.TtlDefault = payload->TtlDefault;
    profile->Network.TcpWindowSize = payload->TcpWindowSize;
    profile->Network.Mtu = payload->Mtu;
    profile->Network.TcpWindowScale = payload->TcpWindowScale;
    profile->Network.TcpSackPermitted = payload->TcpSackPermitted;
    profile->Network.TcpTimestamps = payload->TcpTimestamps;
    

    HicNetworkSpoofSyncProfile();
    
    return STATUS_SUCCESS;
}

NTSTATUS HicHypercallHandleMacRotate(PVCPU vcpu, PHIC_HYPERCALL_PACKET packet)
{
    // Generate new MAC with same OUI
    UINT8 newMac[6];
    if (!g_HicState.ProfileActive) return STATUS_NOT_FOUND;
    
    PHIC_HARDWARE_PROFILE profile = &g_HicState.Profiles[g_HicState.ActiveProfileIndex];
    newMac[0] = profile->Network.MacAddress[0];
    newMac[1] = profile->Network.MacAddress[1];
    newMac[2] = profile->Network.MacAddress[2];
    
    // Randomize last 3 bytes
    UINT64 rand = __rdtsc();
    newMac[3] = (UINT8)(rand >> 16);
    newMac[4] = (UINT8)(rand >> 8);
    newMac[5] = (UINT8)rand;
    
    HicNetworkSpoofSetMacAddress(newMac);
    
    return STATUS_SUCCESS;
}

// ============================================================================
// Gatekeeper Module Handlers (Task 7)
// ============================================================================

NTSTATUS HicHypercallHandleArmGatekeeper(PVCPU vcpu, PHIC_HYPERCALL_PACKET packet)
{
    if (!vcpu || !packet) return STATUS_INVALID_PARAMETER;
    return HicGatekeeperHandleArm(vcpu, packet);
}

NTSTATUS HicHypercallHandleAuthPassword(PVCPU vcpu, PHIC_HYPERCALL_PACKET packet)
{
    if (!vcpu || !packet) return STATUS_INVALID_PARAMETER;
    return HicGatekeeperHandleAuthPassword(vcpu, packet);
}

NTSTATUS HicHypercallHandleGatekeeperStatus(PVCPU vcpu, PHIC_HYPERCALL_PACKET packet)
{
    if (!vcpu || !packet) return STATUS_INVALID_PARAMETER;
    return HicGatekeeperHandleGetStatus(vcpu, packet);
}

NTSTATUS HicHypercallHandleGatekeeperLockdown(PVCPU vcpu, PHIC_HYPERCALL_PACKET packet)
{
    if (!vcpu || !packet) return STATUS_INVALID_PARAMETER;
    return HicGatekeeperHandleConfig(vcpu, packet);
}

NTSTATUS HicHypercallHandleSetPasswordHash(PVCPU vcpu, PHIC_HYPERCALL_PACKET packet)
{
    if (!vcpu || !packet) return STATUS_INVALID_PARAMETER;
    return HicGatekeeperHandleConfig(vcpu, packet);
}

NTSTATUS HicHypercallHandleSetTriggerSequence(PVCPU vcpu, PHIC_HYPERCALL_PACKET packet)
{
    if (!vcpu || !packet) return STATUS_INVALID_PARAMETER;
    return HicGatekeeperHandleConfig(vcpu, packet);
}

// ============================================================================
// Main Dispatch Entry
// ============================================================================
ULONG HicHypercallDispatch(PVCPU vcpu, PGUEST_REGS regs)
{
    if (!g_HicHypercallState.Initialized) {
        return HV_ACTION_RESUME;
    }
    
    // Hypercall convention: RAX = command, RCX = packet pointer
    // Guest passes packet in RAX (command) and RCX (packet address)
    // We need to map the guest pointer to host VA
    
    PHIC_HYPERCALL_PACKET packet = (PHIC_HYPERCALL_PACKET)regs->Rcx;
    UINT32 commandId = (UINT32)regs->Rax;
    
    // Basic validation - check if packet is in canonical address range
    if (!packet || ((UINT64)packet & 0xFFFF000000000000ULL) != 0 && 
        ((UINT64)packet & 0xFFFF000000000000ULL) != 0xFFFF000000000000ULL) {
        KdPrint(("HIC Hypercall: Invalid packet pointer 0x%llX\n", packet));
        regs->Rax = HIC_HC_RESULT_INVALID_PAYLOAD;
        HvAdvanceRip();
        return HV_ACTION_RESUME;
    }
    
    // In real implementation, would need to translate guest PA to host VA
    // For now, assume direct mapping or use EPT to translate
    
    // Validate packet structure
    UINT32 packetSize = FIELD_OFFSET(HIC_HYPERCALL_PACKET, Payload) + packet->PayloadSize;
    if (!HicHypercallValidatePacket(packet, packetSize)) {
        regs->Rax = HIC_HC_RESULT_INVALID_PAYLOAD;
        g_HicHypercallState.FailedHypercall++;
        HvAdvanceRip();
        return HV_ACTION_RESUME;
    }
    
    // Update stats
    g_HicHypercallState.TotalHypercall++;
    
    // Handle session init (no auth required)
    if (commandId == HIC_HC_CMD_SESSION_INIT) {
        NTSTATUS status = HicHypercallHandleSessionInit(vcpu, packet);
        if (NT_SUCCESS(status)) {
            g_HicHypercallState.SuccessfulHypercall++;
            regs->Rax = HIC_HC_RESULT_SUCCESS;
        } else {
            g_HicHypercallState.FailedHypercall++;
            regs->Rax = HIC_HC_RESULT_INTERNAL_ERROR;
        }
        HvAdvanceRip();
        return HV_ACTION_RESUME;
    }
    
    // Validate session for all other commands
    NTSTATUS authStatus = HicHypercallValidateSession(vcpu, packet);
    if (!NT_SUCCESS(authStatus)) {
        regs->Rax = (authStatus == STATUS_SESSION_EXPIRED) ? HIC_HC_RESULT_SESSION_EXPIRED :
                  (authStatus == STATUS_REPLAY_ATTACK) ? HIC_HC_RESULT_INVALID_TOKEN :
                  HIC_HC_RESULT_ACCESS_DENIED;
        g_HicHypercallState.RejectedHypercall++;
        HvAdvanceRip();
        return HV_ACTION_RESUME;
    }
    
    PHIC_SESSION session = HicFindSessionByToken(packet->SessionToken);
    if (!session) {
        regs->Rax = HIC_HC_RESULT_INVALID_TOKEN;
        g_HicHypercallState.RejectedHypercall++;
        HvAdvanceRip();
        return HV_ACTION_RESUME;
    }
    
    // Sanitize payload
    if (!NT_SUCCESS(HicHypercallSanitizePayload(packet))) {
        regs->Rax = HIC_HC_RESULT_INVALID_PAYLOAD;
        g_HicHypercallState.FailedHypercall++;
        HvAdvanceRip();
        return HV_ACTION_RESUME;
    }
    
    // Check privileged commands
    if ((packet->Flags & HIC_HC_FLAG_PRIVILEGED) && !session->Privileged) {
        regs->Rax = HIC_HC_RESULT_ACCESS_DENIED;
        g_HicHypercallState.RejectedHypercall++;
        HvAdvanceRip();
        return HV_ACTION_RESUME;
    }
    
    // Route command
    NTSTATUS status = STATUS_NOT_IMPLEMENTED;
    
    switch (commandId) {
        // Gatekeeper Module (Task 7) - These commands don't require privileged session, just valid session
        case HIC_HC_ARM_GATEKEEPER:
            status = HicHypercallHandleArmGatekeeper(vcpu, packet);
            break;
        case HIC_HC_AUTH_PASSWORD:
            status = HicHypercallHandleAuthPassword(vcpu, packet);
            break;
        case HIC_HC_GATEKEEPER_STATUS:
            status = HicHypercallHandleGatekeeperStatus(vcpu, packet);
            break;
        case HIC_HC_GATEKEEPER_LOCKDOWN:
            status = HicHypercallHandleGatekeeperLockdown(vcpu, packet);
            break;
        case HIC_HC_SET_PASSWORD_HASH:
            status = HicHypercallHandleSetPasswordHash(vcpu, packet);
            break;
        case HIC_HC_SET_TRIGGER_SEQUENCE:
            status = HicHypercallHandleSetTriggerSequence(vcpu, packet);
            break;
            
        // Profile Management
        case HIC_HC_CMD_PROFILE_CHANGE:
            status = HicHypercallHandleProfileChange(vcpu, packet);
            break;
        case HIC_HC_CMD_PROFILE_CREATE:
            status = HicHypercallHandleProfileCreate(vcpu, packet);
            break;
        case HIC_HC_CMD_PROFILE_DELETE:
            status = HicHypercallHandleProfileDelete(vcpu, packet);
            break;
        case HIC_HC_CMD_PROFILE_LIST:
            status = HicHypercallHandleProfileList(vcpu, packet);
            break;
        case HIC_HC_CMD_PROFILE_GET:
            status = HicHypercallHandleProfileGet(vcpu, packet);
            break;
        case HIC_HC_CMD_GET_STATUS:
            status = HicHypercallHandleGetStatus(vcpu, packet);
            break;
        case HIC_HC_CMD_GET_DIAGNOSTICS:
            status = HicHypercallHandleGetDiagnostics(vcpu, packet);
            break;
        case HIC_HC_CMD_GET_STATISTICS:
            status = HicHypercallHandleGetStatistics(vcpu, packet);
            break;
        case HIC_HC_CMD_SYNC_CLOCK:
            status = HicHypercallHandleSyncClock(vcpu, packet);
            break;
        case HIC_HC_CMD_TRIGGER_FAILCLOSED:
            status = HicHypercallHandleTriggerFailClosed(vcpu, packet);
            break;
        case HIC_HC_CMD_SESSION_CLOSE:
            HicHypercallCloseSession(vcpu, packet);
            status = STATUS_SUCCESS;
            break;
        case HIC_HC_CMD_GPU_OVERRIDE:
            status = HicHypercallHandleGpuOverride(vcpu, packet);
            break;
        case HIC_HC_CMD_MONITOR_OVERRIDE:
            status = HicHypercallHandleMonitorOverride(vcpu, packet);
            break;
        case HIC_HC_CMD_NETWORK_OVERRIDE:
            status = HicHypercallHandleNetworkOverride(vcpu, packet);
            break;
        case HIC_HC_CMD_MAC_ROTATE:
            status = HicHypercallHandleMacRotate(vcpu, packet);
            break;
        default:
            status = STATUS_INVALID_PARAMETER;
            break;
    }
    
    if (NT_SUCCESS(status)) {
        g_HicHypercallState.SuccessfulHypercall++;
        HicHypercallBuildResponse(packet, HIC_HC_RESULT_SUCCESS, 
                                   packet->Payload, packet->PayloadSize,
                                   session->SharedSecret);
        regs->Rax = HIC_HC_RESULT_SUCCESS;
    } else {
        g_HicHypercallState.FailedHypercall++;
        HicHypercallBuildResponse(packet, (HIC_HYPERCALL_RESULT)status, 
                                   NULL, 0, session->SharedSecret);
        regs->Rax = (UINT32)status;
    }
    
    HvAdvanceRip();
    return HV_ACTION_RESUME;
}

// ============================================================================
// Statistics
// ============================================================================
VOID HicHypercallGetStatistics(PUINT64 total, PUINT64 success, 
                                PUINT64 failed, PUINT64 rejected, PUINT64 authFail)
{
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_HicHypercallState.GlobalLock, &oldIrql);
    
    if (total) *total = g_HicHypercallState.TotalHypercalls;
    if (success) *success = g_HicHypercallState.SuccessfulHypercall;
    if (failed) *failed = g_HicHypercallState.FailedHypercall;
    if (rejected) *rejected = g_HicHypercallState.RejectedHypercall;
    if (authFail) *authFail = g_HicHypercallState.AuthFailures;
    
    KeReleaseSpinLock(&g_HicHypercallState.GlobalLock, oldIrql);
}

// ============================================================================
// Implementation wrapper functions for hardware_identity.c integration
// ============================================================================
NTSTATUS HicHypercallGlobalInit_Impl(VOID)
{
    return HicHypercallGlobalInit();
}

VOID HicHypercallGlobalCleanup_Impl(VOID)
{
    HicHypercallGlobalCleanup();
}

#endif // HV_HYPERCALL_C