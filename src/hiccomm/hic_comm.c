// ============================================================================
// hic_comm.c — HicCommunicationDriver (Ring 0)
// Minimal kernel driver bridging User-mode Loader ↔ Hypervisor (Ring -1)
// ============================================================================
#include "hic_comm.h"

// ============================================================================
// Global Driver Context
// ============================================================================
static PHIC_DRIVER_CONTEXT g_DriverContext = NULL;

// ============================================================================
// Crypto Stubs (Production: use Windows CNG / BCrypt)
// ============================================================================

VOID HicCryptoX25519(PUINT8 outPublic, PUINT8 privateKey, PUINT8 peerPublic)
{
    // Placeholder: In production, use BCrypt or libsodium
    // Simple key derivation for structure validation
    for (int i = 0; i < 32; i++) {
        outPublic[i] = privateKey[i] ^ peerPublic[i] ^ (UINT8)(i * 7);
    }
}

VOID HicCryptoHmacSha256(PUINT8 outMac, PUINT8 key, UINT32 keyLen, PUINT8 data, UINT32 dataLen)
{
    // Placeholder: In production, use BCrypt HMAC-SHA256
    // Simple XOR-based MAC for structure validation
    for (int i = 0; i < 32; i++) {
        outMac[i] = key[i % keyLen] ^ data[i % dataLen] ^ (UINT8)(dataLen >> (i % 8));
    }
}

VOID HicCryptoGenerateNonce(PUINT8 nonce, UINT32 len)
{
    // Use TSC + RDRAND if available
    UINT64 tsc = __rdtsc();
    for (UINT32 i = 0; i < len; i++) {
        nonce[i] = (UINT8)(tsc >> (i % 8)) ^ (UINT8)(i * 13);
    }
}

VOID HicCryptoDeriveSharedSecret(PUINT8 outSecret, PUINT8 myPrivate, PUINT8 peerPublic)
{
    // Placeholder: X25519 shared secret derivation
    for (int i = 0; i < 32; i++) {
        outSecret[i] = myPrivate[i] ^ peerPublic[i] ^ (UINT8)(i * 17);
    }
}

// ============================================================================
// Hypercall Execution (VMCALL/VMMCALL)
// ============================================================================

NTSTATUS HicExecuteHypercall(PHIC_HYPERCALL_PACKET packet, PHIC_HYPERCALL_PACKET response)
{
    if (!packet || !response) return STATUS_INVALID_PARAMETER;
    
    PHIC_DRIVER_CONTEXT ctx = g_DriverContext;
    if (!ctx) return STATUS_DEVICE_NOT_READY;
    
    UINT64 start = __rdtsc();
    
    // Copy packet to response buffer initially
    RtlCopyMemory(response, packet, sizeof(HIC_HYPERCALL_PACKET));
    
    // Execute VMCALL - this traps to our hypervisor
    // Guest convention: RAX = command, RCX = packet pointer
    // We need to map the user buffer to kernel VA for the hypercall
    // In a real implementation, we'd use MmMapLockedPagesSpecifyCache or similar
    
    __try {
        // Probe user buffer if needed (METHOD_BUFFERED already probes)
        
        // Execute hypercall via VMCALL
        // The hypervisor expects:
        // RAX = command ID
        // RCX = pointer to HIC_HYPERCALL_PACKET (host virtual address)
        // We need to use the physical address or a mapped VA
        
        // For VMCALL, the hypervisor expects the packet in guest physical memory
        // But since we're in kernel, we need to ensure the buffer is accessible
        // from the hypervisor's perspective
        
        // In our architecture, the hypercall packet is passed via RCX
        // The hypervisor uses EPT to translate guest PA -> host VA
        // We'll pass the kernel virtual address and let the hypervisor handle it
        
        UINT64 rax = packet->CommandId;
        UINT64 rcx = (UINT64)packet;
        
        // VMCALL instruction
        __vmx_vmcall();
        
        // If we reach here, VMCALL returned (not ejected)
        // The hypervisor will have modified the response packet
        // Actually, VMCALL never returns - it causes VM-exit
        // The hypervisor handles it and does VMRESUME
        
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return GetExceptionCode();
    }
    
    ctx->LastHypercallLatency = __rdtsc() - start;
    ctx->TotalHypercallAttempts++;
    
    // Check response
    if (response->Magic == HIC_HYPERCALL_MAGIC) {
        ctx->SuccessfulHypercalls++;
        return STATUS_SUCCESS;
    } else {
        ctx->FailedHypercalls++;
        return STATUS_UNSUCCESSFUL;
    }
}

NTSTATUS HicVerifyHypervisorPresence(VOID)
{
    // Quick check: try a simple hypercall (GET_STATUS)
    HIC_HYPERCALL_PACKET packet = {0};
    HIC_HYPERCALL_PACKET response = {0};
    
    packet.Magic = HIC_HYPERCALL_MAGIC;
    packet.Version = HIC_HYPERCALL_VERSION;
    packet.CommandId = HIC_HC_CMD_GET_STATUS;
    packet.PayloadSize = 0;
    packet.Flags = 0;
    packet.SequenceNumber = InterlockedIncrement64(&g_DriverContext->SequenceNumber);
    packet.Timestamp = __rdtsc();
    
    // Use current session token if available
    if (g_DriverContext->SessionActive) {
        RtlCopyMemory(packet.SessionToken, g_DriverContext->SessionToken, 
                      HIC_HYPERCALL_SESSION_TOKEN_SIZE);
    }
    
    // Compute MAC
    HicCryptoHmacSha256(packet.Mac, g_DriverContext->SharedSecret, 32,
                        (PUINT8)&packet, FIELD_OFFSET(HIC_HYPERCALL_PACKET, Mac));
    
    NTSTATUS st = HicExecuteHypercall(&packet, &response);
    if (NT_SUCCESS(st) && response.Magic == HIC_HYPERCALL_MAGIC) {
        g_DriverContext->HypervisorVerified = TRUE;
        g_DriverContext->LastVerificationTime = __rdtsc();
        return STATUS_SUCCESS;
    }
    
    g_DriverContext->HypervisorVerified = FALSE;
    return STATUS_DEVICE_NOT_CONNECTED;
}

// ============================================================================
// Buffer Validation Helpers
// ============================================================================

NTSTATUS HicValidateInputBuffer(PVOID Buffer, SIZE_T BufferSize, SIZE_T ExpectedSize)
{
    if (!Buffer) return STATUS_INVALID_PARAMETER;
    if (BufferSize < ExpectedSize) return STATUS_BUFFER_TOO_SMALL;
    
    // METHOD_BUFFERED already validates user buffer
    // Additional check: ensure it's not a kernel address
    if ((ULONG_PTR)Buffer >= 0xFFFF080000000000ULL) {
        return STATUS_INVALID_BUFFER_SIZE;
    }
    
    return STATUS_SUCCESS;
}

NTSTATUS HicValidateOutputBuffer(PVOID Buffer, SIZE_T BufferSize, SIZE_T ExpectedSize)
{
    if (!Buffer) return STATUS_INVALID_PARAMETER;
    if (BufferSize < ExpectedSize) return STATUS_BUFFER_TOO_SMALL;
    
    // METHOD_BUFFERED validates write access
    if ((ULONG_PTR)Buffer >= 0xFFFF080000000000ULL) {
        return STATUS_INVALID_BUFFER_SIZE;
    }
    
    return STATUS_SUCCESS;
}

NTSTATUS HicSanitizeHypercallPacket(PHIC_HYPERCALL_PACKET packet, SIZE_T packetSize)
{
    if (!packet) return STATUS_INVALID_PARAMETER;
    if (packetSize < FIELD_OFFSET(HIC_HYPERCALL_PACKET, Payload)) return STATUS_BUFFER_TOO_SMALL;
    if (packetSize > sizeof(HIC_HYPERCALL_PACKET)) return STATUS_BUFFER_TOO_SMALL;
    
    // Validate magic
    if (packet->Magic != HIC_HYPERCALL_MAGIC) {
        return STATUS_INVALID_PARAMETER;
    }
    
    // Validate version
    if (packet->Version != HIC_HYPERCALL_VERSION) {
        return STATUS_REVISION_MISMATCH;
    }
    
    // Validate command
    if (packet->CommandId == 0 || packet->CommandId >= HIC_HC_CMD_MAX) {
        return STATUS_INVALID_PARAMETER;
    }
    
    // Validate payload size
    if (packet->PayloadSize > HIC_HYPERCALL_MAX_PAYLOAD) {
        return STATUS_BUFFER_TOO_SMALL;
    }
    
    // Validate total size matches
    SIZE_T expectedSize = FIELD_OFFSET(HIC_HYPERCALL_PACKET, Payload) + packet->PayloadSize;
    if (packetSize != expectedSize && packetSize != sizeof(HIC_HYPERCALL_PACKET)) {
        // Allow full struct size for padded buffers
        if (packetSize < expectedSize) return STATUS_BUFFER_TOO_SMALL;
    }
    
    // Verify MAC if session active
    if (g_DriverContext && g_DriverContext->SessionActive) {
        UINT8 expectedMac[32];
        HicCryptoHmacSha256(expectedMac, g_DriverContext->SharedSecret, 32,
                            (PUINT8)packet, FIELD_OFFSET(HIC_HYPERCALL_PACKET, Mac));
        
        if (RtlCompareMemory(packet->Mac, expectedMac, 32) != 32) {
            return STATUS_DATA_ERROR; // MAC mismatch
        }
        
        // Verify session token matches
        if (RtlCompareMemory(packet->SessionToken, g_DriverContext->SessionToken, 
                             HIC_HYPERCALL_SESSION_TOKEN_SIZE) != HIC_HYPERCALL_SESSION_TOKEN_SIZE) {
            return STATUS_INVALID_TOKEN;
        }
    }
    
    return STATUS_SUCCESS;
}

// ============================================================================
// Handshake Protocol
// ============================================================================

NTSTATUS HicPerformHandshake(PHIC_IOCTL_HANDSHAKE_IN input, PHIC_IOCTL_HANDSHAKE_OUT output)
{
    if (!input || !output) return STATUS_INVALID_PARAMETER;
    if (!g_DriverContext) return STATUS_DEVICE_NOT_READY;
    
    PHIC_DRIVER_CONTEXT ctx = g_DriverContext;
    
    // Generate server keys
    HicCryptoGenerateNonce(ctx->ServerPrivateKey, 32);
    HicCryptoX25519(ctx->ServerPublicKey, ctx->ServerPrivateKey, ctx->ServerPrivateKey);
    
    // Derive shared secret
    HicCryptoDeriveSharedSecret(ctx->SharedSecret, ctx->ServerPrivateKey, input->PublicKey);
    
    // Generate session token
    HicCryptoGenerateNonce(ctx->SessionToken, HIC_HYPERCALL_SESSION_TOKEN_SIZE);
    
    // Generate server nonce
    ctx->ServerNonce = __rdtsc();
    ctx->ClientNonce = input->ClientNonce;
    RtlCopyMemory(ctx->ClientPublicKey, input->PublicKey, 32);
    
    // Set session timing
    ctx->SessionCreatedAt = __rdtsc();
    ctx->SessionExpiresAt = ctx->SessionCreatedAt + (300000 * 10000); // 5 minutes in ~cycles
    ctx->SessionActive = TRUE;
    ctx->HandshakeCompleted = TRUE;
    
    // Build response
    output->Success = TRUE;
    output->ServerNonce = ctx->ServerNonce;
    RtlCopyMemory(output->SessionToken, ctx->SessionToken, HIC_HYPERCALL_SESSION_TOKEN_SIZE);
    RtlCopyMemory(output->ServerPublicKey, ctx->ServerPublicKey, 32);
    output->SessionExpiryMs = 300000; // 5 minutes
    
    // Fill supported commands
    output->SupportedCommands[0] = HIC_HC_ARM_GATEKEEPER;
    output->SupportedCommands[1] = HIC_HC_AUTH_PASSWORD;
    output->SupportedCommands[2] = HIC_HC_GATEKEEPER_STATUS;
    output->SupportedCommands[3] = HIC_HC_GATEKEEPER_LOCKDOWN;
    output->SupportedCommands[4] = HIC_HC_SET_PASSWORD_HASH;
    output->SupportedCommands[5] = HIC_HC_SET_TRIGGER_SEQUENCE;
    output->SupportedCommands[6] = HIC_HC_CMD_PROFILE_CHANGE;
    output->SupportedCommands[7] = HIC_HC_CMD_PROFILE_CREATE;
    output->SupportedCommands[8] = HIC_HC_CMD_PROFILE_DELETE;
    output->SupportedCommands[9] = HIC_HC_CMD_PROFILE_LIST;
    output->SupportedCommands[10] = HIC_HC_CMD_PROFILE_GET;
    output->SupportedCommands[11] = HIC_HC_CMD_PROFILE_SAVE;
    output->SupportedCommands[12] = HIC_HC_CMD_PROFILE_LOAD;
    output->SupportedCommands[13] = HIC_HC_CMD_GET_STATUS;
    output->SupportedCommands[14] = HIC_HC_CMD_GET_DIAGNOSTICS;
    output->SupportedCommands[15] = HIC_HC_CMD_GET_STATISTICS;
    output->SupportedCommands[16] = HIC_HC_CMD_DUMP_STATE;
    output->SupportedCommands[17] = HIC_HC_CMD_SYNC_CLOCK;
    output->SupportedCommands[18] = HIC_HC_CMD_TSC_CALIBRATE;
    output->SupportedCommands[19] = HIC_HC_CMD_TRIGGER_FAILCLOSED;
    output->SupportedCommands[20] = HIC_HC_CMD_SESSION_INIT;
    output->SupportedCommands[21] = HIC_HC_CMD_SESSION_CLOSE;
    output->SupportedCommands[22] = HIC_HC_CMD_GPU_OVERRIDE;
    output->SupportedCommands[23] = HIC_HC_CMD_MONITOR_OVERRIDE;
    output->SupportedCommands[24] = HIC_HC_CMD_NETWORK_OVERRIDE;
    output->SupportedCommands[25] = HIC_HC_CMD_MAC_ROTATE;
    output->SupportedCommandCount = 26;
    
    KdPrint(("HicComm: Handshake completed, session active\n"));
    return STATUS_SUCCESS;
}

// ============================================================================
// Hypercall Response Builder
// ============================================================================

NTSTATUS HicBuildHypercallResponse(PHIC_HYPERCALL_PACKET response, 
                                    HIC_HYPERCALL_RESULT result,
                                    PVOID payload, UINT32 payloadSize)
{
    if (!response) return STATUS_INVALID_PARAMETER;
    
    PHIC_DRIVER_CONTEXT ctx = g_DriverContext;
    if (!ctx) return STATUS_DEVICE_NOT_READY;
    
    RtlZeroMemory(response, sizeof(HIC_HYPERCALL_PACKET));
    
    response->Magic = HIC_HYPERCALL_MAGIC;
    response->Version = HIC_HYPERCALL_VERSION;
    response->Flags = HIC_HC_FLAG_RESPONSE;
    response->SequenceNumber = InterlockedIncrement64(&ctx->SequenceNumber);
    response->Timestamp = __rdtsc();
    
    if (ctx->SessionActive) {
        RtlCopyMemory(response->SessionToken, ctx->SessionToken, 
                      HIC_HYPERCALL_SESSION_TOKEN_SIZE);
    }
    
    if (payload && payloadSize > 0) {
        if (payloadSize > HIC_HYPERCALL_MAX_PAYLOAD) payloadSize = HIC_HYPERCALL_MAX_PAYLOAD;
        RtlCopyMemory(response->Payload, payload, payloadSize);
        response->PayloadSize = payloadSize;
    }
    
    // Compute MAC
    HicCryptoHmacSha256(response->Mac, ctx->SharedSecret, 32,
                        (PUINT8)response, FIELD_OFFSET(HIC_HYPERCALL_PACKET, Mac));
    
    return STATUS_SUCCESS;
}

// ============================================================================
// IOCTL Handlers
// ============================================================================

VOID HicHandleSendCommand(WDFREQUEST Request, PHIC_DRIVER_CONTEXT ctx)
{
    NTSTATUS status = STATUS_SUCCESS;
    size_t inBufLen = 0, outBufLen = 0;
    PHIC_IOCTL_SEND_COMMAND_IN inBuf = NULL;
    PHIC_IOCTL_SEND_COMMAND_OUT outBuf = NULL;
    
    // Get input buffer
    status = WdfRequestRetrieveInputBuffer(Request, sizeof(HIC_IOCTL_SEND_COMMAND_IN), 
                                           (PVOID*)&inBuf, &inBufLen);
    if (!NT_SUCCESS(status)) {
        WdfRequestComplete(Request, status);
        return;
    }
    
    // Validate input
    status = HicValidateInputBuffer(inBuf, inBufLen, sizeof(HIC_IOCTL_SEND_COMMAND_IN));
    if (!NT_SUCCESS(status)) {
        WdfRequestComplete(Request, status);
        return;
    }
    
    // Sanitize hypercall packet
    status = HicSanitizeHypercallPacket(&inBuf->Packet, inBufLen);
    if (!NT_SUCCESS(status)) {
        WdfRequestComplete(Request, status);
        return;
    }
    
    // Get output buffer
    status = WdfRequestRetrieveOutputBuffer(Request, sizeof(HIC_IOCTL_SEND_COMMAND_OUT), 
                                            (PVOID*)&outBuf, &outBufLen);
    if (!NT_SUCCESS(status)) {
        WdfRequestComplete(Request, status);
        return;
    }
    
    // Verify hypervisor presence if not verified
    if (!ctx->HypervisorVerified) {
        status = HicVerifyHypervisorPresence();
        if (!NT_SUCCESS(status)) {
            outBuf->HypercallStatus = status;
            outBuf->ResponsePacket.Magic = HIC_HYPERCALL_MAGIC;
            outBuf->ResponsePacket.Version = HIC_HYPERCALL_VERSION;
            outBuf->ResponsePacket.Flags = HIC_HC_FLAG_RESPONSE;
            WdfRequestCompleteWithInformation(Request, status, sizeof(HIC_IOCTL_SEND_COMMAND_OUT));
            return;
        }
    }
    
    // Execute hypercall
    ctx->TotalHypercallAttempts++;
    status = HicExecuteHypercall(&inBuf->Packet, &outBuf->ResponsePacket);
    outBuf->HypercallStatus = status;
    
    if (NT_SUCCESS(status)) {
        ctx->SuccessfulIoctls++;
    } else {
        ctx->FailedIoctls++;
    }
    
    ctx->TotalIoctls++;
    WdfRequestCompleteWithInformation(Request, status, sizeof(HIC_IOCTL_SEND_COMMAND_OUT));
}

VOID HicHandleGetStatus(WDFREQUEST Request, PHIC_DRIVER_CONTEXT ctx)
{
    NTSTATUS status = STATUS_SUCCESS;
    size_t outBufLen = 0;
    PHIC_IOCTL_GET_STATUS_OUT outBuf = NULL;
    
    status = WdfRequestRetrieveOutputBuffer(Request, sizeof(HIC_IOCTL_GET_STATUS_OUT), 
                                            (PVOID*)&outBuf, &outBufLen);
    if (!NT_SUCCESS(status)) {
        WdfRequestComplete(Request, status);
        return;
    }
    
    RtlZeroMemory(outBuf, sizeof(HIC_IOCTL_GET_STATUS_OUT));
    
    // Check hypervisor
    BOOLEAN hvPresent = FALSE, hvActive = FALSE;
    NTSTATUS st = HicVerifyHypervisorPresence();
    hvPresent = NT_SUCCESS(st);
    hvActive = ctx->HypervisorVerified;
    
    outBuf->HypervisorPresent = hvPresent;
    outBuf->HypervisorActive = hvActive;
    outBuf->HypervisorVersion = hvActive ? 1 : 0;
    outBuf->DriverVersion = 0x010000; // 1.0.0
    outBuf->TotalHypercalls = ctx->TotalHypercallAttempts;
    outBuf->SuccessfulHypercalls = ctx->SuccessfulHypercalls;
    outBuf->FailedHypercalls = ctx->FailedHypercalls;
    outBuf->RejectedHypercalls = ctx->FailedHypercalls;
    outBuf->SessionActive = ctx->SessionActive;
    
    if (ctx->SessionActive) {
        RtlCopyMemory(outBuf->SessionToken, ctx->SessionToken, 
                      HIC_HYPERCALL_SESSION_TOKEN_SIZE);
        outBuf->SessionExpiryMs = (ctx->SessionExpiresAt > ctx->SessionCreatedAt) ? 
                                  (ctx->SessionExpiresAt - ctx->SessionCreatedAt) / 10000 : 0;
    }
    
    ctx->TotalIoctls++;
    ctx->SuccessfulIoctls++;
    WdfRequestCompleteWithInformation(Request, STATUS_SUCCESS, sizeof(HIC_IOCTL_GET_STATUS_OUT));
}

VOID HicHandleHandshake(WDFREQUEST Request, PHIC_DRIVER_CONTEXT ctx)
{
    NTSTATUS status = STATUS_SUCCESS;
    size_t inBufLen = 0, outBufLen = 0;
    PHIC_IOCTL_HANDSHAKE_IN inBuf = NULL;
    PHIC_IOCTL_HANDSHAKE_OUT outBuf = NULL;
    
    status = WdfRequestRetrieveInputBuffer(Request, sizeof(HIC_IOCTL_HANDSHAKE_IN), 
                                           (PVOID*)&inBuf, &inBufLen);
    if (!NT_SUCCESS(status)) {
        WdfRequestComplete(Request, status);
        return;
    }
    
    status = HicValidateInputBuffer(inBuf, inBufLen, sizeof(HIC_IOCTL_HANDSHAKE_IN));
    if (!NT_SUCCESS(status)) {
        WdfRequestComplete(Request, status);
        return;
    }
    
    status = WdfRequestRetrieveOutputBuffer(Request, sizeof(HIC_IOCTL_HANDSHAKE_OUT), 
                                            (PVOID*)&outBuf, &outBufLen);
    if (!NT_SUCCESS(status)) {
        WdfRequestComplete(Request, status);
        return;
    }
    
    RtlZeroMemory(outBuf, sizeof(HIC_IOCTL_HANDSHAKE_OUT));
    
    status = HicPerformHandshake(inBuf, outBuf);
    
    ctx->TotalIoctls++;
    if (NT_SUCCESS(status)) {
        ctx->SuccessfulIoctls++;
    } else {
        ctx->FailedIoctls++;
    }
    
    WdfRequestCompleteWithInformation(Request, status, sizeof(HIC_IOCTL_HANDSHAKE_OUT));
}

VOID HicHandleTriggerReload(WDFREQUEST Request, PHIC_DRIVER_CONTEXT ctx)
{
    // Reset session state
    ctx->SessionActive = FALSE;
    ctx->HandshakeCompleted = FALSE;
    RtlZeroMemory(ctx->SessionToken, HIC_HYPERCALL_SESSION_TOKEN_SIZE);
    RtlZeroMemory(ctx->SharedSecret, 32);
    ctx->HypervisorVerified = FALSE;
    
    ctx->TotalIoctls++;
    ctx->SuccessfulIoctls++;
    WdfRequestComplete(Request, STATUS_SUCCESS);
}

VOID HicHandleGetVersion(WDFREQUEST Request, PHIC_DRIVER_CONTEXT ctx)
{
    NTSTATUS status = STATUS_SUCCESS;
    size_t outBufLen = 0;
    PHIC_IOCTL_GET_VERSION_OUT outBuf = NULL;
    
    status = WdfRequestRetrieveOutputBuffer(Request, sizeof(HIC_IOCTL_GET_VERSION_OUT), 
                                            (PVOID*)&outBuf, &outBufLen);
    if (!NT_SUCCESS(status)) {
        WdfRequestComplete(Request, status);
        return;
    }
    
    RtlZeroMemory(outBuf, sizeof(HIC_IOCTL_GET_VERSION_OUT));
    outBuf->DriverVersionMajor = 1;
    outBuf->DriverVersionMinor = 0;
    outBuf->DriverVersionBuild = 0;
    outBuf->ProtocolVersion = HIC_HYPERCALL_VERSION;
    outBuf->BuildTimestamp = __rdtsc();
    RtlStringCbPrintfA(outBuf->BuildInfo, sizeof(outBuf->BuildInfo), 
                       "HicComm Driver v1.0.0 - %s %s", __DATE__, __TIME__);
    
    ctx->TotalIoctls++;
    ctx->SuccessfulIoctls++;
    WdfRequestCompleteWithInformation(Request, STATUS_SUCCESS, sizeof(HIC_IOCTL_GET_VERSION_OUT));
}

// ============================================================================
// Main IOCTL Dispatcher
// ============================================================================

VOID HicEvtIoDeviceControl(WDFQUEUE Queue, WDFREQUEST Request, 
                            size_t OutputBufferLength, size_t InputBufferLength, 
                            ULONG IoControlCode)
{
    UNREFERENCED_PARAMETER(Queue);
    UNREFERENCED_PARAMETER(OutputBufferLength);
    UNREFERENCED_PARAMETER(InputBufferLength);
    
    PHIC_DRIVER_CONTEXT ctx = HicGetDriverContext(WdfIoQueueGetDevice(Queue));
    if (!ctx) {
        WdfRequestComplete(Request, STATUS_DEVICE_NOT_READY);
        return;
    }
    
    switch (IoControlCode) {
        case IOCTL_HIC_SEND_COMMAND:
            HicHandleSendCommand(Request, ctx);
            break;
            
        case IOCTL_HIC_GET_STATUS:
            HicHandleGetStatus(Request, ctx);
            break;
            
        case IOCTL_HIC_HANDSHAKE:
            HicHandleHandshake(Request, ctx);
            break;
            
        case IOCTL_HIC_TRIGGER_RELOAD:
            HicHandleTriggerReload(Request, ctx);
            break;
            
        case IOCTL_HIC_GET_VERSION:
            HicHandleGetVersion(Request, ctx);
            break;
            
        default:
            WdfRequestComplete(Request, STATUS_INVALID_DEVICE_REQUEST);
            break;
    }
}

// ============================================================================
// Driver Entry Points
// ============================================================================

NTSTATUS HicEvtDeviceAdd(WDFDRIVER Driver, PWDFDEVICE_INIT DeviceInit)
{
    UNREFERENCED_PARAMETER(Driver);
    
    NTSTATUS status;
    WDFDEVICE device;
    WDF_OBJECT_ATTRIBUTES deviceAttributes;
    WDF_IO_QUEUE_CONFIG queueConfig;
    WDFQUEUE queue;
    DECLARE_CONST_UNICODE_STRING(deviceName, HIC_DEVICE_NAME);
    DECLARE_CONST_UNICODE_STRING(dosDeviceName, HIC_DOS_DEVICE_NAME);
    
    // Configure device attributes
    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&deviceAttributes, HIC_DRIVER_CONTEXT);
    deviceAttributes.EvtCleanupCallback = HicEvtDriverContextCleanup;
    
    // Create device
    status = WdfDeviceCreate(&DeviceInit, &deviceAttributes, &device);
    if (!NT_SUCCESS(status)) {
        KdPrint(("HicComm: WdfDeviceCreate failed 0x%X\n", status));
        return status;
    }
    
    // Create symbolic link
    status = WdfDeviceCreateSymbolicLink(device, &dosDeviceName);
    if (!NT_SUCCESS(status)) {
        KdPrint(("HicComm: WdfDeviceCreateSymbolicLink failed 0x%X\n", status));
        return status;
    }
    
    // Get driver context
    PHIC_DRIVER_CONTEXT ctx = HicGetDriverContext(device);
    RtlZeroMemory(ctx, sizeof(HIC_DRIVER_CONTEXT));
    ctx->Device = device;
    KeInitializeSpinLock(&ctx->RequestLock);
    
    // Generate server keys
    HicCryptoGenerateNonce(ctx->ServerPrivateKey, 32);
    HicCryptoX25519(ctx->ServerPublicKey, ctx->ServerPrivateKey, ctx->ServerPrivateKey);
    
    g_DriverContext = ctx;
    
    // Configure default queue
    WDF_IO_QUEUE_CONFIG_INIT_DEFAULT_QUEUE(&queueConfig, WdfIoQueueDispatchSequential);
    queueConfig.EvtIoDeviceControl = HicEvtIoDeviceControl;
    
    status = WdfIoQueueCreate(device, &queueConfig, WDF_NO_OBJECT_ATTRIBUTES, &queue);
    if (!NT_SUCCESS(status)) {
        KdPrint(("HicComm: WdfIoQueueCreate failed 0x%X\n", status));
        return status;
    }
    
    KdPrint(("HicComm: Device initialized successfully\n"));
    return STATUS_SUCCESS;
}

VOID HicEvtDriverContextCleanup(WDFOBJECT DriverObject)
{
    UNREFERENCED_PARAMETER(DriverObject);
    
    if (g_DriverContext) {
        // Clear session
        RtlZeroMemory(g_DriverContext->SessionToken, HIC_HYPERCALL_SESSION_TOKEN_SIZE);
        RtlZeroMemory(g_DriverContext->SharedSecret, 32);
        RtlZeroMemory(g_DriverContext->ServerPrivateKey, 32);
        g_DriverContext->SessionActive = FALSE;
        g_DriverContext = NULL;
    }
    
    KdPrint(("HicComm: Driver cleanup complete\n"));
}

NTSTATUS DriverEntry(PDRIVER_OBJECT DriverObject, PUNICODE_STRING RegistryPath)
{
    UNREFERENCED_PARAMETER(RegistryPath);
    
    WDF_DRIVER_CONFIG config;
    NTSTATUS status;
    
    KdPrint(("HicComm: DriverEntry - Loading HicCommunicationDriver\n"));
    
    WDF_DRIVER_CONFIG_INIT(&config, HicEvtDeviceAdd);
    config.DriverPoolTag = HIC_TAG;
    config.EvtDriverUnload = NULL; // KMDF handles unload
    
    status = WdfDriverCreate(DriverObject, RegistryPath, WDF_NO_OBJECT_ATTRIBUTES, 
                             &config, WDF_NO_HANDLE);
    if (!NT_SUCCESS(status)) {
        KdPrint(("HicComm: WdfDriverCreate failed 0x%X\n", status));
        return status;
    }
    
    KdPrint(("HicComm: Driver loaded successfully\n"));
    return STATUS_SUCCESS;
}