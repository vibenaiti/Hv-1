// ============================================================================
// hic_comm.c — HicCommunicationDriver (Ring 0)
// Pre-PKI user-mode bridge to the canonical Phase C kernel control plane
// ============================================================================
#include "hic_comm.h"
#include "../hvcore/inc/abi/hvlab_ioctl.h"

// ============================================================================
// Global Driver Context
// ============================================================================
static PHIC_DRIVER_CONTEXT g_DriverContext = NULL;

static VOID HicRecordInitStatus(_In_ ULONG stage, _In_ NTSTATUS status)
{
    UNICODE_STRING serviceKey = RTL_CONSTANT_STRING(
        L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\HicComm");
    UNICODE_STRING stageName = RTL_CONSTANT_STRING(L"LastInitStage");
    UNICODE_STRING statusName = RTL_CONSTANT_STRING(L"LastInitStatus");
    OBJECT_ATTRIBUTES attributes;
    HANDLE key = NULL;
    ULONG statusValue = (ULONG)status;

    InitializeObjectAttributes(&attributes, &serviceKey,
                               OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE,
                               NULL, NULL);
    if (NT_SUCCESS(ZwOpenKey(&key, KEY_SET_VALUE, &attributes))) {
        (VOID)ZwSetValueKey(key, &stageName, 0, REG_DWORD,
                            &stage, sizeof(stage));
        (VOID)ZwSetValueKey(key, &statusName, 0, REG_DWORD,
                            &statusValue, sizeof(statusValue));
        ZwClose(key);
    }
}

static NTSTATUS HicSendCoreIoctl(
    _In_ ULONG controlCode,
    _In_reads_bytes_opt_(inputLength) PVOID inputBuffer,
    _In_ ULONG inputLength,
    _Out_writes_bytes_opt_(outputLength) PVOID outputBuffer,
    _In_ ULONG outputLength,
    _Out_opt_ PULONG_PTR information)
{
    UNICODE_STRING deviceName = RTL_CONSTANT_STRING(HVLAB_DEVICE_NAME);
    PFILE_OBJECT fileObject = NULL;
    PDEVICE_OBJECT deviceObject = NULL;
    IO_STATUS_BLOCK ioStatus = {0};
    KEVENT event;
    PIRP irp;
    NTSTATUS status;

    if (KeGetCurrentIrql() != PASSIVE_LEVEL)
        return STATUS_INVALID_DEVICE_STATE;
    status = IoGetDeviceObjectPointer(&deviceName,
                                      FILE_READ_DATA | FILE_WRITE_DATA,
                                      &fileObject, &deviceObject);
    if (!NT_SUCCESS(status))
        return status;

    KeInitializeEvent(&event, NotificationEvent, FALSE);
    irp = IoBuildDeviceIoControlRequest(controlCode, deviceObject,
                                        inputBuffer, inputLength,
                                        outputBuffer, outputLength,
                                        FALSE, &event, &ioStatus);
    if (irp == NULL) {
        ObDereferenceObject(fileObject);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    status = IoCallDriver(deviceObject, irp);
    if (status == STATUS_PENDING) {
        (VOID)KeWaitForSingleObject(&event, Executive, KernelMode,
                                    FALSE, NULL);
        status = ioStatus.Status;
    }
    if (information != NULL)
        *information = NT_SUCCESS(status) ? ioStatus.Information : 0;
    ObDereferenceObject(fileObject);
    return status;
}

static NTSTATUS HicQueryCoreBridge(
    _Out_ PHVLAB_HIC_BRIDGE_STATUS bridge)
{
    ULONG_PTR information = 0;
    NTSTATUS status;

    RtlZeroMemory(bridge, sizeof(*bridge));
    status = HicSendCoreIoctl(IOCTL_HV_HIC_BRIDGE_STATUS,
                              NULL, 0, bridge, sizeof(*bridge),
                              &information);
    if (!NT_SUCCESS(status))
        return status;
    if (information != sizeof(*bridge) ||
        bridge->Version != HVLAB_HIC_BRIDGE_VERSION ||
        bridge->Size != sizeof(*bridge))
        return STATUS_REVISION_MISMATCH;
    return STATUS_SUCCESS;
}

// ============================================================================
// Crypto Stubs (Production: use Windows CNG / BCrypt)
// ============================================================================

VOID HicCryptoX25519(PUINT8 outPublic, PUINT8 privateKey, PUINT8 peerPublic)
{
    UNREFERENCED_PARAMETER(peerPublic);
    // Pre-PKI deterministic key-agreement model. Replaced by CNG in PKI phase.
    for (int i = 0; i < 32; i++) {
        outPublic[i] = privateKey[i] ^ (UINT8)(0xA5U + (UINT8)(i * 7));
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
    // Symmetric pre-PKI model: privateA^publicB == privateB^publicA.
    for (int i = 0; i < 32; i++) {
        outSecret[i] = myPrivate[i] ^ peerPublic[i];
    }
}

// ============================================================================
// Hypercall Execution (VMCALL/VMMCALL)
// ============================================================================

NTSTATUS HicExecuteHypercall(PHIC_HYPERCALL_PACKET packet, PHIC_HYPERCALL_PACKET response)
{
    HVLAB_HIC_BRIDGE_STATUS bridge;
    HIC_PHASEC_CLOCK_PAYLOAD clockPayload;
    HIC_HYPERCALL_RESULT result = HIC_HC_RESULT_SUCCESS;
    PVOID payload = &bridge;
    UINT32 payloadSize = sizeof(bridge);
    NTSTATUS status;
    UINT32 commandId;

    if (!packet || !response) return STATUS_INVALID_PARAMETER;
    if (g_DriverContext == NULL) return STATUS_DEVICE_NOT_READY;

    commandId = packet->CommandId;
    InterlockedIncrement64((volatile LONG64*)&g_DriverContext->TotalHypercallAttempts);
    status = HicQueryCoreBridge(&bridge);
    if (!NT_SUCCESS(status)) {
        InterlockedIncrement64((volatile LONG64*)&g_DriverContext->CoreQueryFailures);
        InterlockedIncrement64((volatile LONG64*)&g_DriverContext->FailedHypercalls);
        (VOID)HicBuildHypercallResponse(response,
                                        HIC_HC_RESULT_NOT_INITIALIZED,
                                        NULL, 0);
        return status;
    }

    switch (commandId) {
    case HIC_HC_CMD_GET_STATUS:
    case HIC_HC_CMD_GET_DIAGNOSTICS:
    case HIC_HC_CMD_GET_STATISTICS:
        if (packet->PayloadSize != 0) {
            result = HIC_HC_RESULT_INVALID_PAYLOAD;
            payload = NULL;
            payloadSize = 0;
        }
        break;
    case HIC_HC_CMD_SYNC_CLOCK:
        if (packet->PayloadSize != 0 &&
            packet->PayloadSize != sizeof(HIC_PHASEC_CLOCK_PAYLOAD)) {
            result = HIC_HC_RESULT_INVALID_PAYLOAD;
            payload = NULL;
            payloadSize = 0;
            break;
        }
        RtlZeroMemory(&clockPayload, sizeof(clockPayload));
        clockPayload.Version = 1U;
        clockPayload.Size = sizeof(clockPayload);
        clockPayload.GuestTsc = packet->PayloadSize == sizeof(clockPayload)
            ? ((PHIC_PHASEC_CLOCK_PAYLOAD)packet->Payload)->GuestTsc
            : packet->Timestamp;
        clockPayload.HostTsc = __rdtsc();
        clockPayload.TscFrequencyHz = bridge.TscFrequencyHz;
        clockPayload.TscOffset = (INT64)(clockPayload.HostTsc -
                                         clockPayload.GuestTsc);
        clockPayload.RoundTripCycles = clockPayload.HostTsc - packet->Timestamp;
        payload = &clockPayload;
        payloadSize = sizeof(clockPayload);
        break;
    case HIC_HC_CMD_TSC_CALIBRATE:
        if (packet->PayloadSize != 0) {
            result = HIC_HC_RESULT_INVALID_PAYLOAD;
            payload = NULL;
            payloadSize = 0;
            break;
        }
        RtlZeroMemory(&clockPayload, sizeof(clockPayload));
        clockPayload.Version = 1U;
        clockPayload.Size = sizeof(clockPayload);
        clockPayload.HostTsc = __rdtsc();
        clockPayload.TscFrequencyHz = bridge.TscFrequencyHz;
        payload = &clockPayload;
        payloadSize = sizeof(clockPayload);
        break;
    case HIC_HC_CMD_SESSION_CLOSE:
        if (packet->PayloadSize != 0) {
            result = HIC_HC_RESULT_INVALID_PAYLOAD;
        }
        payload = NULL;
        payloadSize = 0;
        break;
    default:
        result = HIC_HC_RESULT_INVALID_COMMAND;
        payload = NULL;
        payloadSize = 0;
        break;
    }

    status = HicBuildHypercallResponse(response, result, payload, payloadSize);
    if (!NT_SUCCESS(status)) {
        InterlockedIncrement64((volatile LONG64*)&g_DriverContext->FailedHypercalls);
        return status;
    }
    if (result == HIC_HC_RESULT_SUCCESS) {
        InterlockedIncrement64((volatile LONG64*)&g_DriverContext->SuccessfulHypercalls);
        if (commandId == HIC_HC_CMD_SESSION_CLOSE) {
            RtlSecureZeroMemory(g_DriverContext->SessionToken,
                                sizeof(g_DriverContext->SessionToken));
            RtlSecureZeroMemory(g_DriverContext->SharedSecret,
                                sizeof(g_DriverContext->SharedSecret));
            g_DriverContext->SessionActive = FALSE;
            g_DriverContext->HandshakeCompleted = FALSE;
        }
    } else {
        InterlockedIncrement64((volatile LONG64*)&g_DriverContext->RejectedHypercalls);
    }
    return STATUS_SUCCESS;
}

NTSTATUS HicVerifyHypervisorPresence(VOID)
{
    HVLAB_HIC_BRIDGE_STATUS bridge;
    NTSTATUS st;

    if (g_DriverContext == NULL)
        return STATUS_DEVICE_NOT_READY;
    st = HicQueryCoreBridge(&bridge);
    if (NT_SUCCESS(st) && bridge.DriverLoaded != 0 &&
        bridge.Initialized != 0 && bridge.VirtualizationSupported != 0) {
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
    // WDF returns a kernel SystemBuffer for METHOD_BUFFERED requests.
    return STATUS_SUCCESS;
}

NTSTATUS HicValidateOutputBuffer(PVOID Buffer, SIZE_T BufferSize, SIZE_T ExpectedSize)
{
    if (!Buffer) return STATUS_INVALID_PARAMETER;
    if (BufferSize < ExpectedSize) return STATUS_BUFFER_TOO_SMALL;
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
    
    if (g_DriverContext == NULL || !g_DriverContext->SessionActive)
        return STATUS_ACCESS_DENIED;

    if (KeQueryInterruptTime() >= g_DriverContext->SessionExpiresAt) {
        g_DriverContext->SessionActive = FALSE;
        g_DriverContext->HandshakeCompleted = FALSE;
        return STATUS_TIMEOUT;
    }

    // Verify MAC and session token for the negotiated session.
    {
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

        if (packet->SequenceNumber <= g_DriverContext->LastClientSequence)
            return STATUS_REQUEST_NOT_ACCEPTED;
        g_DriverContext->LastClientSequence = packet->SequenceNumber;
    }
    
    return STATUS_SUCCESS;
}

// ============================================================================
// Handshake Protocol
// ============================================================================

NTSTATUS HicPerformHandshake(PHIC_IOCTL_HANDSHAKE_IN input, PHIC_IOCTL_HANDSHAKE_OUT output)
{
    NTSTATUS status;

    if (!input || !output) return STATUS_INVALID_PARAMETER;
    if (!g_DriverContext) return STATUS_DEVICE_NOT_READY;
    if (input->ClientVersion != HIC_HYPERCALL_VERSION)
        return STATUS_REVISION_MISMATCH;

    status = HicVerifyHypervisorPresence();
    if (!NT_SUCCESS(status))
        return status;
    
    PHIC_DRIVER_CONTEXT ctx = g_DriverContext;
    
    // Generate server keys
    HicCryptoGenerateNonce(ctx->ServerPrivateKey, 32);
    HicCryptoX25519(ctx->ServerPublicKey, ctx->ServerPrivateKey, NULL);
    
    // Derive shared secret
    HicCryptoDeriveSharedSecret(ctx->SharedSecret, ctx->ServerPrivateKey, input->PublicKey);
    
    // Generate session token
    HicCryptoGenerateNonce(ctx->SessionToken, HIC_HYPERCALL_SESSION_TOKEN_SIZE);
    
    // Generate server nonce
    ctx->ServerNonce = __rdtsc();
    ctx->ClientNonce = input->ClientNonce;
    RtlCopyMemory(ctx->ClientPublicKey, input->PublicKey, 32);
    
    // Set session timing
    ctx->SessionCreatedAt = KeQueryInterruptTime();
    ctx->SessionExpiresAt = ctx->SessionCreatedAt +
                            (HIC_SESSION_TIMEOUT_MS * 10000ULL);
    ctx->LastClientSequence = 0;
    ctx->SessionActive = TRUE;
    ctx->HandshakeCompleted = TRUE;
    
    // Build response
    output->Success = TRUE;
    output->ServerNonce = ctx->ServerNonce;
    RtlCopyMemory(output->SessionToken, ctx->SessionToken, HIC_HYPERCALL_SESSION_TOKEN_SIZE);
    RtlCopyMemory(output->ServerPublicKey, ctx->ServerPublicKey, 32);
    output->SessionExpiryMs = HIC_SESSION_TIMEOUT_MS;
    
    // Fill supported commands
    output->SupportedCommands[0] = HIC_HC_CMD_GET_STATUS;
    output->SupportedCommands[1] = HIC_HC_CMD_GET_DIAGNOSTICS;
    output->SupportedCommands[2] = HIC_HC_CMD_GET_STATISTICS;
    output->SupportedCommands[3] = HIC_HC_CMD_SYNC_CLOCK;
    output->SupportedCommands[4] = HIC_HC_CMD_TSC_CALIBRATE;
    output->SupportedCommands[5] = HIC_HC_CMD_SESSION_CLOSE;
    output->SupportedCommandCount = HIC_SUPPORTED_COMMAND_COUNT;
    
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
    response->CommandId = (UINT32)result;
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
    
    // Verify the canonical Phase C control plane before forwarding.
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
    
    // Execute through the native kernel-to-kernel bridge.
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
    outBuf->HypervisorVersion = hvActive ? 3 : 0;
    outBuf->DriverVersion = 0x010102; // 1.1.2
    outBuf->TotalHypercalls = ctx->TotalHypercallAttempts;
    outBuf->SuccessfulHypercalls = ctx->SuccessfulHypercalls;
    outBuf->FailedHypercalls = ctx->FailedHypercalls;
    outBuf->RejectedHypercalls = ctx->RejectedHypercalls;
    outBuf->SessionActive = ctx->SessionActive;
    
    if (ctx->SessionActive) {
        RtlCopyMemory(outBuf->SessionToken, ctx->SessionToken, 
                      HIC_HYPERCALL_SESSION_TOKEN_SIZE);
        UINT64 now = KeQueryInterruptTime();
        outBuf->SessionExpiryMs = ctx->SessionExpiresAt > now
            ? (ctx->SessionExpiresAt - now) / 10000ULL : 0;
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
    HIC_IOCTL_HANDSHAKE_IN inputCopy;
    
    status = WdfRequestRetrieveInputBuffer(Request, sizeof(HIC_IOCTL_HANDSHAKE_IN), 
                                           (PVOID*)&inBuf, &inBufLen);
    if (!NT_SUCCESS(status)) {
        WdfRequestComplete(Request, status);
        return;
    }
    RtlCopyMemory(&inputCopy, inBuf, sizeof(inputCopy));
    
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
    
    status = HicPerformHandshake(&inputCopy, outBuf);
    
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
    outBuf->DriverVersionMinor = 1;
    outBuf->DriverVersionBuild = 2;
    outBuf->ProtocolVersion = HIC_HYPERCALL_VERSION;
    outBuf->BuildTimestamp = __rdtsc();
    RtlStringCbPrintfA(outBuf->BuildInfo, sizeof(outBuf->BuildInfo), 
                       "HicComm Driver v1.1.2 PhaseC bridge - %s %s", __DATE__, __TIME__);
    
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
    UNICODE_STRING deviceName = RTL_CONSTANT_STRING(HIC_DEVICE_NAME);
    UNICODE_STRING dosDeviceName = RTL_CONSTANT_STRING(HIC_DOS_DEVICE_NAME);

    HicRecordInitStatus(10, STATUS_SUCCESS);

    // The legacy-compatible DOS symbolic link requires a named device object.
    // Assign the NT name before WdfDeviceCreate; otherwise KMDF rejects the
    // symbolic-link creation with STATUS_INVALID_PARAMETER.
    status = WdfDeviceInitAssignName(DeviceInit, &deviceName);
    HicRecordInitStatus(11, status);
    if (!NT_SUCCESS(status)) {
        KdPrint(("HicComm: WdfDeviceInitAssignName failed 0x%X\n", status));
        return status;
    }
    WdfDeviceInitSetIoType(DeviceInit, WdfDeviceIoBuffered);
    
    // Configure device attributes
    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&deviceAttributes, HIC_DRIVER_CONTEXT);
    deviceAttributes.EvtCleanupCallback = HicEvtDriverContextCleanup;
    deviceAttributes.ExecutionLevel = WdfExecutionLevelPassive;
    
    // Create device
    status = WdfDeviceCreate(&DeviceInit, &deviceAttributes, &device);
    HicRecordInitStatus(12, status);
    if (!NT_SUCCESS(status)) {
        KdPrint(("HicComm: WdfDeviceCreate failed 0x%X\n", status));
        return status;
    }
    
    // Create symbolic link
    status = WdfDeviceCreateSymbolicLink(device, &dosDeviceName);
    HicRecordInitStatus(13, status);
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
    HicCryptoX25519(ctx->ServerPublicKey, ctx->ServerPrivateKey, NULL);
    
    g_DriverContext = ctx;
    
    // Configure default queue
    WDF_IO_QUEUE_CONFIG_INIT_DEFAULT_QUEUE(&queueConfig, WdfIoQueueDispatchSequential);
    queueConfig.EvtIoDeviceControl = HicEvtIoDeviceControl;
    
    status = WdfIoQueueCreate(device, &queueConfig, WDF_NO_OBJECT_ATTRIBUTES, &queue);
    HicRecordInitStatus(14, status);
    if (!NT_SUCCESS(status)) {
        KdPrint(("HicComm: WdfIoQueueCreate failed 0x%X\n", status));
        return status;
    }
    
    KdPrint(("HicComm: Device initialized successfully\n"));
    HicRecordInitStatus(100, STATUS_SUCCESS);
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
    HicRecordInitStatus(0, STATUS_PENDING);
    
    WDF_DRIVER_CONFIG_INIT(&config, HicEvtDeviceAdd);
    
    status = WdfDriverCreate(DriverObject, RegistryPath, WDF_NO_OBJECT_ATTRIBUTES, 
                             &config, WDF_NO_HANDLE);
    HicRecordInitStatus(1, status);
    if (!NT_SUCCESS(status)) {
        KdPrint(("HicComm: WdfDriverCreate failed 0x%X\n", status));
        return status;
    }
    
    KdPrint(("HicComm: Driver loaded successfully\n"));
    return STATUS_SUCCESS;
}
