// ============================================================================
// hal_phaseC.c — Phase C HAL with backend selection (AMD SVM).
// Replaces hal.c for root-mode build.
// ============================================================================
#include <ntddk.h>
#include <intrin.h>
#include "hardware/hv_hal.h"
#include "ept.h"
#include "abi/hvlab_ioctl.h"

PHV_HAL_OPS g_Hal = NULL;

// Forward decls from backends
extern HV_HAL_OPS g_SvmOps;  // svm_phaseC.c

#define HV_HAL_BOOT_MAX_CPUS        64UL
#define HV_HAL_MSR_EFER             0xC0000080UL
#define HV_HAL_MSR_STAR             0xC0000081UL
#define HV_HAL_MSR_LSTAR            0xC0000082UL
#define HV_HAL_MSR_CSTAR            0xC0000083UL
#define HV_HAL_EFER_NXE             (1ULL << 11)
#define HV_HAL_EFER_SVME            (1ULL << 12)
#define HV_HAL_BOOT_ENABLE          1ULL
#define HV_HAL_BOOT_RESTORE         2ULL

__declspec(align(64)) static volatile LONG g_HalBootState;
__declspec(align(64)) static volatile LONG g_HalBootSvmEnabled;
__declspec(align(64)) static volatile LONG g_HalBootNptEnabled;
__declspec(align(64)) static volatile LONG g_HalBootNptPoolReady;
__declspec(align(64)) static volatile LONG64 g_HalBootCpuMask;
__declspec(align(64)) static volatile LONG64 g_HalBootOriginalEfer[HV_HAL_BOOT_MAX_CPUS];
__declspec(align(64)) static volatile LONG64 g_HalBootStar[HV_HAL_BOOT_MAX_CPUS];
__declspec(align(64)) static volatile LONG64 g_HalBootLstar[HV_HAL_BOOT_MAX_CPUS];
__declspec(align(64)) static volatile LONG64 g_HalBootCstar[HV_HAL_BOOT_MAX_CPUS];

PEPT_STATE HvHalNptCreate(VOID);
VOID HvHalNptDestroy(PEPT_STATE publicState);
VOID HvSha256Buffer(
    _In_reads_bytes_(length) const UINT8* input,
    _In_ ULONG length,
    _Out_writes_(HVLAB_STATE_SHA256_SIZE) UINT8* digest);

// UEFI security-state validation. Firmware variables are read only at
// PASSIVE_LEVEL through the supported runtime-services wrapper. One scratch
// buffer is allocated during initialization and reused for every validation.
#define HV_HAL_SECURE_BOOT_POOL_TAG             'bSvH'
#define HV_HAL_SECURE_BOOT_SCRATCH_SIZE         (256UL * 1024UL)
#define HV_HAL_SECURE_BOOT_LOG_COUNT            32UL
#define HV_HAL_SECURE_BOOT_LATENCY_SAMPLES      128UL
#define HV_HAL_EFI_VARIABLE_NON_VOLATILE        0x00000001UL
#define HV_HAL_EFI_VARIABLE_BOOTSERVICE_ACCESS  0x00000002UL
#define HV_HAL_EFI_VARIABLE_RUNTIME_ACCESS      0x00000004UL
#define HV_HAL_EFI_VARIABLE_TIME_AUTH_WRITE     0x00000020UL
#define HV_HAL_EFI_REQUIRED_READ_ATTRIBUTES     \
    (HV_HAL_EFI_VARIABLE_BOOTSERVICE_ACCESS | HV_HAL_EFI_VARIABLE_RUNTIME_ACCESS)
#define HV_HAL_EFI_REQUIRED_KEY_ATTRIBUTES      \
    (HV_HAL_EFI_VARIABLE_NON_VOLATILE | HV_HAL_EFI_REQUIRED_READ_ATTRIBUTES)

typedef enum _HV_HAL_SECURE_BOOT_VARIABLE_ID {
    HvHalSecureBootVariableSecureBoot = 0,
    HvHalSecureBootVariableSetupMode = 1,
    HvHalSecureBootVariablePk = 2,
    HvHalSecureBootVariableKek = 3,
    HvHalSecureBootVariableDb = 4,
    HvHalSecureBootVariableDbx = 5
} HV_HAL_SECURE_BOOT_VARIABLE_ID;

#pragma warning(push)
#pragma warning(disable:4324)
#pragma pack(push, 1)
typedef __declspec(align(64)) struct _HV_HAL_SECURE_BOOT_EVENT {
    UINT32 Version;
    UINT32 Size;
    volatile LONG64 Sequence;
    UINT64 Timestamp;
    UINT32 VariableId;
    INT32 Status;
    UINT32 Attributes;
    UINT32 DataSize;
    UINT8 Digest[HVLAB_STATE_SHA256_SIZE];
} HV_HAL_SECURE_BOOT_EVENT, *PHV_HAL_SECURE_BOOT_EVENT;
#pragma pack(pop)
#pragma warning(pop)

C_ASSERT(sizeof(HV_HAL_SECURE_BOOT_EVENT) == 128);

static const GUID g_HvEfiGlobalVariableGuid =
    { 0x8BE4DF61UL, 0x93CAU, 0x11D2U,
      { 0xAAU, 0x0DU, 0x00U, 0xE0U, 0x98U, 0x03U, 0x2BU, 0x8CU } };
static const GUID g_HvEfiImageSecurityDatabaseGuid =
    { 0xD719B2CBUL, 0x3D3AU, 0x4596U,
      { 0xA3U, 0xBCU, 0xDAU, 0xD0U, 0x0EU, 0x67U, 0x65U, 0x6FU } };

__declspec(align(64)) static PVOID g_SecureBootScratch;
__declspec(align(64)) static HVLAB_SECURE_BOOT_STATUS g_SecureBootStatus[2];
__declspec(align(64)) static volatile LONG g_SecureBootActiveSlot;
__declspec(align(64)) static volatile LONG g_SecureBootOperationActive;
__declspec(align(64)) static volatile LONG64 g_SecureBootVariableReadCount;
__declspec(align(64)) static volatile LONG64 g_SecureBootValidationCount;
__declspec(align(64)) static volatile LONG64 g_SecureBootEventSequence;
__declspec(align(64)) static volatile LONG g_SecureBootLatencySequence;
__declspec(align(64)) static volatile LONG64
    g_SecureBootLatencySamples[HV_HAL_SECURE_BOOT_LATENCY_SAMPLES];
__declspec(align(64)) static HV_HAL_SECURE_BOOT_EVENT
    g_SecureBootEvents[HV_HAL_SECURE_BOOT_LOG_COUNT];

static VOID HvHalSecureBootLogAccess(
    _In_ UINT32 variableId,
    _In_ NTSTATUS status,
    _In_ UINT32 attributes,
    _In_ UINT32 dataSize,
    _In_reads_bytes_opt_(dataSize) const UINT8* data)
{
    LARGE_INTEGER timestamp;
    LONG64 sequence;
    ULONG slot;
    PHV_HAL_SECURE_BOOT_EVENT event;

    sequence = InterlockedIncrement64(&g_SecureBootEventSequence);
    slot = (ULONG)((sequence - 1) % HV_HAL_SECURE_BOOT_LOG_COUNT);
    event = &g_SecureBootEvents[slot];
    InterlockedExchange64(&event->Sequence, 0);
    RtlZeroMemory(event, sizeof(*event));
    event->Version = HVLAB_SECURE_BOOT_VERSION;
    event->Size = sizeof(*event);
    KeQuerySystemTimePrecise(&timestamp);
    event->Timestamp = (UINT64)timestamp.QuadPart;
    event->VariableId = variableId;
    event->Status = (INT32)status;
    event->Attributes = attributes;
    event->DataSize = dataSize;
    if (NT_SUCCESS(status) && data && dataSize != 0)
        HvSha256Buffer(data, dataSize, event->Digest);
    KeMemoryBarrier();
    InterlockedExchange64(&event->Sequence, sequence);
    InterlockedIncrement64(&g_SecureBootVariableReadCount);
    KdPrint(("HvCore firmware variable validation: id=%lu status=%08X size=%lu attributes=%08X\n",
             variableId, status, dataSize, attributes));
}

static NTSTATUS HvHalSecureBootReadVariable(
    _In_ UINT32 variableId,
    _In_ PCWSTR variableName,
    _In_ const GUID* vendorGuid,
    _Out_writes_bytes_(bufferCapacity) PVOID buffer,
    _In_ ULONG bufferCapacity,
    _Out_ PULONG dataSize,
    _Out_ PULONG attributes)
{
    UNICODE_STRING name;
    ULONG length;
    NTSTATUS status;

    if (!variableName || !vendorGuid || !buffer || !dataSize || !attributes)
        return STATUS_INVALID_PARAMETER;
    RtlInitUnicodeString(&name, variableName);
    length = bufferCapacity;
    *attributes = 0;
    status = ExGetFirmwareEnvironmentVariable(&name, (LPGUID)vendorGuid,
                                               buffer, &length, attributes);
    *dataSize = length;
    HvHalSecureBootLogAccess(variableId, status, *attributes,
                             NT_SUCCESS(status) ? length : 0,
                             NT_SUCCESS(status) ? (const UINT8*)buffer : NULL);
    return status;
}

static VOID HvHalSecureBootLatencyPercentiles(
    _Out_ PUINT64 p50,
    _Out_ PUINT64 p99)
{
    UINT64 samples[HV_HAL_SECURE_BOOT_LATENCY_SAMPLES];
    ULONG count = 0;
    LONG sequence;
    ULONG index;

    *p50 = 0;
    *p99 = 0;
    sequence = InterlockedCompareExchange(&g_SecureBootLatencySequence, 0, 0);
    if (sequence < 0)
        sequence = 0;
    for (index = 0;
         index < (ULONG)sequence && index < HV_HAL_SECURE_BOOT_LATENCY_SAMPLES;
         ++index) {
        UINT64 sample = (UINT64)InterlockedCompareExchange64(
            &g_SecureBootLatencySamples[index], 0, 0);
        if (sample != 0)
            samples[count++] = sample;
    }
    for (index = 1; index < count; ++index) {
        UINT64 value = samples[index];
        ULONG insert = index;
        while (insert != 0 && samples[insert - 1U] > value) {
            samples[insert] = samples[insert - 1U];
            --insert;
        }
        samples[insert] = value;
    }
    if (count != 0) {
        *p50 = samples[((count - 1U) * 50U) / 100U];
        *p99 = samples[((count - 1U) * 99U) / 100U];
    }
}

static VOID HvHalSecureBootInitializeStatus(
    _Out_ PHVLAB_SECURE_BOOT_STATUS status)
{
    RtlZeroMemory(status, sizeof(*status));
    status->Version = HVLAB_SECURE_BOOT_VERSION;
    status->Size = sizeof(*status);
    status->Status = STATUS_NOT_FOUND;
    status->Flags = HVLAB_SECURE_BOOT_FLAG_INITIALIZED;
    status->ValidationMask = HVLAB_SECURE_BOOT_VALIDATE_ABI;
}

NTSTATUS HvHalSecureBootRefresh(_Out_ PHVLAB_SECURE_BOOT_STATUS result)
{
    __declspec(align(64)) HVLAB_SECURE_BOOT_STATUS status;
    PVOID scratch;
    NTSTATUS readStatus;
    UINT64 begin;
    UINT64 end;
    ULONG length;
    ULONG attributes;
    LONG activeSlot;
    LONG nextSlot;
    LONG sample;

    if (!result || KeGetCurrentIrql() != PASSIVE_LEVEL)
        return STATUS_INVALID_DEVICE_STATE;
    if (InterlockedCompareExchange(&g_SecureBootOperationActive, 1, 0) != 0)
        return STATUS_DEVICE_BUSY;
    scratch = InterlockedCompareExchangePointer(&g_SecureBootScratch, NULL, NULL);
    if (!scratch) {
        InterlockedExchange(&g_SecureBootOperationActive, 0);
        return STATUS_DEVICE_NOT_READY;
    }

    begin = __rdtsc();
    HvHalSecureBootInitializeStatus(&status);
    status.Flags |= HVLAB_SECURE_BOOT_FLAG_UEFI_AVAILABLE;

    readStatus = HvHalSecureBootReadVariable(
        HvHalSecureBootVariableSecureBoot, L"SecureBoot",
        &g_HvEfiGlobalVariableGuid, scratch, HV_HAL_SECURE_BOOT_SCRATCH_SIZE,
        &length, &attributes);
    status.VariableSizes[HvHalSecureBootVariableSecureBoot] = length;
    status.VariableAttributes[HvHalSecureBootVariableSecureBoot] = attributes;
    status.VariableAccessMask |= HVLAB_SECURE_BOOT_VARIABLE_SECURE_BOOT;
    if (NT_SUCCESS(readStatus) && length == 1U &&
        ((((PUCHAR)scratch)[0] == 0U) || (((PUCHAR)scratch)[0] == 1U)) &&
        (attributes & HV_HAL_EFI_REQUIRED_READ_ATTRIBUTES) ==
            HV_HAL_EFI_REQUIRED_READ_ATTRIBUTES) {
        status.SecureBootEnabled = ((PUCHAR)scratch)[0];
        status.ValidationMask |= HVLAB_SECURE_BOOT_VALIDATE_SECURE_BOOT;
        if (status.SecureBootEnabled != 0)
            status.Flags |= HVLAB_SECURE_BOOT_FLAG_ENABLED;
    }

    readStatus = HvHalSecureBootReadVariable(
        HvHalSecureBootVariableSetupMode, L"SetupMode",
        &g_HvEfiGlobalVariableGuid, scratch, HV_HAL_SECURE_BOOT_SCRATCH_SIZE,
        &length, &attributes);
    status.VariableSizes[HvHalSecureBootVariableSetupMode] = length;
    status.VariableAttributes[HvHalSecureBootVariableSetupMode] = attributes;
    status.VariableAccessMask |= HVLAB_SECURE_BOOT_VARIABLE_SETUP_MODE;
    if (NT_SUCCESS(readStatus) && length == 1U &&
        ((((PUCHAR)scratch)[0] == 0U) || (((PUCHAR)scratch)[0] == 1U)) &&
        (attributes & HV_HAL_EFI_REQUIRED_READ_ATTRIBUTES) ==
            HV_HAL_EFI_REQUIRED_READ_ATTRIBUTES) {
        status.SetupMode = ((PUCHAR)scratch)[0];
        status.ValidationMask |= HVLAB_SECURE_BOOT_VALIDATE_SETUP_MODE;
        if (status.SetupMode != 0)
            status.Flags |= HVLAB_SECURE_BOOT_FLAG_SETUP_MODE;
    }

#define HV_HAL_READ_KEY_VARIABLE(_id, _name, _guid, _mask, _validate, _hash)      \
    do {                                                                          \
        readStatus = HvHalSecureBootReadVariable(                                 \
            (_id), (_name), (_guid), scratch, HV_HAL_SECURE_BOOT_SCRATCH_SIZE,   \
            &length, &attributes);                                                 \
        status.VariableSizes[(_id)] = length;                                      \
        status.VariableAttributes[(_id)] = attributes;                            \
        status.VariableAccessMask |= (_mask);                                     \
        if (NT_SUCCESS(readStatus) && length != 0U &&                              \
            (attributes & HV_HAL_EFI_REQUIRED_KEY_ATTRIBUTES) ==                  \
                HV_HAL_EFI_REQUIRED_KEY_ATTRIBUTES) {                              \
            HvSha256Buffer((const UINT8*)scratch, length, (_hash));                \
            status.ValidationMask |= (_validate);                                 \
        }                                                                          \
    } while (0)

    HV_HAL_READ_KEY_VARIABLE(HvHalSecureBootVariablePk, L"PK",
        &g_HvEfiGlobalVariableGuid, HVLAB_SECURE_BOOT_VARIABLE_PK,
        HVLAB_SECURE_BOOT_VALIDATE_PK, status.PKHash);
    HV_HAL_READ_KEY_VARIABLE(HvHalSecureBootVariableKek, L"KEK",
        &g_HvEfiGlobalVariableGuid, HVLAB_SECURE_BOOT_VARIABLE_KEK,
        HVLAB_SECURE_BOOT_VALIDATE_KEK, status.KEKHash);
    HV_HAL_READ_KEY_VARIABLE(HvHalSecureBootVariableDb, L"db",
        &g_HvEfiImageSecurityDatabaseGuid, HVLAB_SECURE_BOOT_VARIABLE_DB,
        HVLAB_SECURE_BOOT_VALIDATE_DB, status.dbHash);
    HV_HAL_READ_KEY_VARIABLE(HvHalSecureBootVariableDbx, L"dbx",
        &g_HvEfiImageSecurityDatabaseGuid, HVLAB_SECURE_BOOT_VARIABLE_DBX,
        HVLAB_SECURE_BOOT_VALIDATE_DBX, status.dbxHash);
#undef HV_HAL_READ_KEY_VARIABLE

    if ((UINT64)InterlockedCompareExchange64(&g_SecureBootEventSequence, 0, 0) >=
            HVLAB_SECURE_BOOT_VARIABLE_COUNT) {
        status.Flags |= HVLAB_SECURE_BOOT_FLAG_ACCESS_LOGGED;
        status.ValidationMask |= HVLAB_SECURE_BOOT_VALIDATE_ACCESS_LOG;
    }
    if (status.SecureBootEnabled != 0 && status.SetupMode == 0 &&
        (status.ValidationMask &
         (HVLAB_SECURE_BOOT_VALIDATE_SECURE_BOOT |
          HVLAB_SECURE_BOOT_VALIDATE_SETUP_MODE |
          HVLAB_SECURE_BOOT_VALIDATE_PK |
          HVLAB_SECURE_BOOT_VALIDATE_KEK |
          HVLAB_SECURE_BOOT_VALIDATE_DB |
          HVLAB_SECURE_BOOT_VALIDATE_DBX)) ==
         (HVLAB_SECURE_BOOT_VALIDATE_SECURE_BOOT |
          HVLAB_SECURE_BOOT_VALIDATE_SETUP_MODE |
          HVLAB_SECURE_BOOT_VALIDATE_PK |
          HVLAB_SECURE_BOOT_VALIDATE_KEK |
          HVLAB_SECURE_BOOT_VALIDATE_DB |
          HVLAB_SECURE_BOOT_VALIDATE_DBX)) {
        status.Flags |= HVLAB_SECURE_BOOT_FLAG_CHAIN_VALID;
        status.ValidationMask |= HVLAB_SECURE_BOOT_VALIDATE_CHAIN;
    }

    status.VariableReadCount = (UINT64)InterlockedCompareExchange64(
        &g_SecureBootVariableReadCount, 0, 0);
    status.ValidationCount = (UINT64)InterlockedIncrement64(
        &g_SecureBootValidationCount);
    {
        LARGE_INTEGER timestamp;
        KeQuerySystemTimePrecise(&timestamp);
        status.LastTimestamp = (UINT64)timestamp.QuadPart;
    }
    status.Status = (status.ValidationMask & HVLAB_SECURE_BOOT_VALIDATE_REQUIRED) ==
        HVLAB_SECURE_BOOT_VALIDATE_REQUIRED ? STATUS_SUCCESS : STATUS_UNSUCCESSFUL;
    end = __rdtsc();
    sample = InterlockedIncrement(&g_SecureBootLatencySequence) - 1;
    InterlockedExchange64(
        &g_SecureBootLatencySamples[(ULONG)sample &
            (HV_HAL_SECURE_BOOT_LATENCY_SAMPLES - 1U)],
        (LONG64)(end - begin));
    HvHalSecureBootLatencyPercentiles(&status.ValidationLatencyP50Cycles,
                                      &status.ValidationLatencyP99Cycles);

    activeSlot = InterlockedCompareExchange(&g_SecureBootActiveSlot, 0, 0) & 1;
    nextSlot = activeSlot ^ 1;
    RtlCopyMemory(&g_SecureBootStatus[nextSlot], &status, sizeof(status));
    KeMemoryBarrier();
    InterlockedExchange(&g_SecureBootActiveSlot, nextSlot);
    RtlCopyMemory(result, &status, sizeof(*result));
    InterlockedExchange(&g_SecureBootOperationActive, 0);
    return STATUS_SUCCESS;
}

VOID HvHalSecureBootQueryStatus(_Out_ PHVLAB_SECURE_BOOT_STATUS result)
{
    LONG activeSlot;

    if (!result)
        return;
    activeSlot = InterlockedCompareExchange(&g_SecureBootActiveSlot, 0, 0) & 1;
    RtlCopyMemory(result, &g_SecureBootStatus[activeSlot], sizeof(*result));
}

NTSTATUS HvHalSecureBootInitialize(VOID)
{
    PVOID scratch;
    HVLAB_SECURE_BOOT_STATUS initialStatus;
    ULONG index;

    if (KeGetCurrentIrql() != PASSIVE_LEVEL)
        return STATUS_INVALID_DEVICE_STATE;
    if (InterlockedCompareExchangePointer(&g_SecureBootScratch, NULL, NULL) != NULL)
        return STATUS_SUCCESS;
    scratch = ExAllocatePool2(POOL_FLAG_NON_PAGED,
                              HV_HAL_SECURE_BOOT_SCRATCH_SIZE,
                              HV_HAL_SECURE_BOOT_POOL_TAG);
    if (!scratch)
        return STATUS_INSUFFICIENT_RESOURCES;
    RtlZeroMemory(scratch, HV_HAL_SECURE_BOOT_SCRATCH_SIZE);
    RtlZeroMemory(g_SecureBootStatus, sizeof(g_SecureBootStatus));
    RtlZeroMemory(g_SecureBootEvents, sizeof(g_SecureBootEvents));
    InterlockedExchangePointer(&g_SecureBootScratch, scratch);
    InterlockedExchange(&g_SecureBootActiveSlot, 0);
    InterlockedExchange(&g_SecureBootOperationActive, 0);
    InterlockedExchange64(&g_SecureBootVariableReadCount, 0);
    InterlockedExchange64(&g_SecureBootValidationCount, 0);
    InterlockedExchange64(&g_SecureBootEventSequence, 0);
    InterlockedExchange(&g_SecureBootLatencySequence, 0);
    for (index = 0; index < HV_HAL_SECURE_BOOT_LATENCY_SAMPLES; ++index)
        InterlockedExchange64(&g_SecureBootLatencySamples[index], 0);
    HvHalSecureBootInitializeStatus(&g_SecureBootStatus[0]);
    HvHalSecureBootInitializeStatus(&g_SecureBootStatus[1]);
    return HvHalSecureBootRefresh(&initialStatus);
}

VOID HvHalSecureBootShutdown(VOID)
{
    PVOID scratch;

    scratch = InterlockedExchangePointer(&g_SecureBootScratch, NULL);
    if (scratch) {
        RtlSecureZeroMemory(scratch, HV_HAL_SECURE_BOOT_SCRATCH_SIZE);
        ExFreePoolWithTag(scratch, HV_HAL_SECURE_BOOT_POOL_TAG);
    }
    InterlockedExchange(&g_SecureBootOperationActive, 0);
}

// TPM 2.0 ACPI CRB telemetry.  The mapping is established once at PASSIVE_LEVEL;
// VMEXIT observation is allocation-free and never writes a firmware register.
#define HV_HAL_TPM_MMIO_BASE              (HVLAB_TPM_CONTROL_AREA_PA & ~0xFFFULL)
#define HV_HAL_TPM_MMIO_SIZE              PAGE_SIZE
#define HV_HAL_TPM_INTERFACE_ID_PA         (HVLAB_TPM_CONTROL_AREA_PA - 0x10ULL)
#define HV_HAL_TPM_COMMAND_READY_PA        (HVLAB_TPM_CONTROL_AREA_PA + 0x00ULL)
#define HV_HAL_TPM_STS_PA                  (HVLAB_TPM_CONTROL_AREA_PA + 0x04ULL)
#define HV_HAL_TPM_START_PA                (HVLAB_TPM_CONTROL_AREA_PA + 0x0CULL)
#define HV_HAL_TPM_COMMAND_SIZE_PA         (HVLAB_TPM_CONTROL_AREA_PA + 0x18ULL)
#define HV_HAL_TPM_COMMAND_ADDRESS_PA      (HVLAB_TPM_CONTROL_AREA_PA + 0x1CULL)
#define HV_HAL_TPM_RESPONSE_SIZE_PA        (HVLAB_TPM_CONTROL_AREA_PA + 0x24ULL)
#define HV_HAL_TPM_RESPONSE_ADDRESS_PA     (HVLAB_TPM_CONTROL_AREA_PA + 0x28ULL)
#define HV_HAL_TPM_LATENCY_SAMPLES         256UL
#define HV_HAL_TPM_PENDING_DIGESTS         64UL
#define HV_HAL_TPM_MAX_COMMAND_BYTES       4096UL
#define HV_HAL_TPM_ST_NO_SESSIONS          0x8001U
#define HV_HAL_TPM_ST_SESSIONS             0x8002U

__declspec(align(64)) static PVOID g_TpmMmio;
__declspec(align(64)) static volatile LONG g_TpmMapped;
__declspec(align(64)) static HVLAB_TPM_TELEMETRY g_TpmTelemetry;
__declspec(align(64)) static volatile LONG64 g_TpmAccessCount;
__declspec(align(64)) static volatile LONG64 g_TpmReadAccessCount;
__declspec(align(64)) static volatile LONG64 g_TpmWriteAccessCount;
__declspec(align(64)) static volatile LONG64 g_TpmCommandCount;
__declspec(align(64)) static volatile LONG64 g_TpmExtendCount;
__declspec(align(64)) static volatile LONG64 g_TpmPcrReadCount;
__declspec(align(64)) static volatile LONG64 g_TpmStartupCount;
__declspec(align(64)) static volatile LONG64 g_TpmGetRandomCount;
__declspec(align(64)) static volatile LONG64 g_TpmLastTimestamp;
__declspec(align(64)) static volatile LONG64 g_TpmLastAccessPa;
__declspec(align(64)) static volatile LONG g_TpmLastCommand;
__declspec(align(64)) static volatile LONG g_TpmCommandSequence;
__declspec(align(64)) static volatile LONG g_TpmLatencySequence;
__declspec(align(64)) static volatile LONG64
    g_TpmLatencySamples[HV_HAL_TPM_LATENCY_SAMPLES];
__declspec(align(64)) static WORK_QUEUE_ITEM g_TpmResponseWorkItem;
__declspec(align(64)) static KEVENT g_TpmResponseWorkIdle;
__declspec(align(64)) static volatile LONG g_TpmResponseWorkPending;
__declspec(align(64)) static volatile LONG g_TpmPendingDigestCount;
__declspec(align(64)) static volatile LONG
    g_TpmPendingDigestOrder[HV_HAL_TPM_PENDING_DIGESTS];

static BOOLEAN HvHalTpmReadByte(UINT64 physicalAddress, PUCHAR value)
{
    UINT64 offset;
    PVOID mapping = InterlockedCompareExchangePointer(&g_TpmMmio, NULL, NULL);

    if (!mapping || !value || physicalAddress < HV_HAL_TPM_MMIO_BASE)
        return FALSE;
    offset = physicalAddress - HV_HAL_TPM_MMIO_BASE;
    if (offset >= HV_HAL_TPM_MMIO_SIZE)
        return FALSE;
    *value = READ_REGISTER_UCHAR((volatile UCHAR*)((PUCHAR)mapping + offset));
    return TRUE;
}

static BOOLEAN HvHalTpmReadLe32(UINT64 physicalAddress, PUINT32 value)
{
    UINT32 result = 0;
    UCHAR byteValue;
    ULONG index;

    if (!value)
        return FALSE;
    for (index = 0; index < sizeof(result); ++index) {
        if (!HvHalTpmReadByte(physicalAddress + index, &byteValue))
            return FALSE;
        result |= (UINT32)byteValue << (index * 8U);
    }
    *value = result;
    return TRUE;
}

static BOOLEAN HvHalTpmReadLe64(UINT64 physicalAddress, PUINT64 value)
{
    UINT64 result = 0;
    UCHAR byteValue;
    ULONG index;

    if (!value)
        return FALSE;
    for (index = 0; index < sizeof(result); ++index) {
        if (!HvHalTpmReadByte(physicalAddress + index, &byteValue))
            return FALSE;
        result |= (UINT64)byteValue << (index * 8U);
    }
    *value = result;
    return TRUE;
}

static BOOLEAN HvHalTpmReadBe16(UINT64 physicalAddress, PUINT16 value)
{
    UCHAR bytes[2];

    if (!value || !HvHalTpmReadByte(physicalAddress, &bytes[0]) ||
        !HvHalTpmReadByte(physicalAddress + 1ULL, &bytes[1]))
        return FALSE;
    *value = ((UINT16)bytes[0] << 8) | bytes[1];
    return TRUE;
}

static BOOLEAN HvHalTpmReadBe32(UINT64 physicalAddress, PUINT32 value)
{
    UCHAR bytes[4];
    ULONG index;

    if (!value)
        return FALSE;
    for (index = 0; index < RTL_NUMBER_OF(bytes); ++index) {
        if (!HvHalTpmReadByte(physicalAddress + index, &bytes[index]))
            return FALSE;
    }
    *value = ((UINT32)bytes[0] << 24) | ((UINT32)bytes[1] << 16) |
             ((UINT32)bytes[2] << 8) | bytes[3];
    return TRUE;
}

static VOID HvHalTpmResetState(VOID)
{
    ULONG index;

    RtlZeroMemory(&g_TpmTelemetry, sizeof(g_TpmTelemetry));
    g_TpmTelemetry.Version = HVLAB_TPM_TELEMETRY_VERSION;
    g_TpmTelemetry.Size = sizeof(g_TpmTelemetry);
    g_TpmTelemetry.TPMVersion = HVLAB_TPM_VERSION_20;
    g_TpmTelemetry.ControlAreaPa = HVLAB_TPM_CONTROL_AREA_PA;
    if (InterlockedCompareExchange(&g_TpmMapped, 0, 0) != 0)
        g_TpmTelemetry.Flags = HVLAB_TPM_FLAG_CRB_MAPPED;
    for (index = 0; index < HVLAB_TPM_PCR_COUNT; ++index) {
        g_TpmTelemetry.PCRValues[index].Version = HVLAB_TPM_TELEMETRY_VERSION;
        g_TpmTelemetry.PCRValues[index].Size = sizeof(HVLAB_TPM_PCR_VALUE);
        g_TpmTelemetry.PCRValues[index].PcrIndex = index;
        g_TpmTelemetry.PCRValues[index].Algorithm = HVLAB_TPM2_ALG_SHA256;
    }
    for (index = 0; index < HVLAB_TPM_EXTEND_LOG_COUNT; ++index) {
        g_TpmTelemetry.ExtendLog[index].Version = HVLAB_TPM_TELEMETRY_VERSION;
        g_TpmTelemetry.ExtendLog[index].Size =
            sizeof(HVLAB_TPM_EXTEND_LOG_ENTRY);
        g_TpmTelemetry.ExtendLog[index].PcrIndex = MAXULONG;
    }
    InterlockedExchange64(&g_TpmAccessCount, 0);
    InterlockedExchange64(&g_TpmReadAccessCount, 0);
    InterlockedExchange64(&g_TpmWriteAccessCount, 0);
    InterlockedExchange64(&g_TpmCommandCount, 0);
    InterlockedExchange64(&g_TpmExtendCount, 0);
    InterlockedExchange64(&g_TpmPcrReadCount, 0);
    InterlockedExchange64(&g_TpmStartupCount, 0);
    InterlockedExchange64(&g_TpmGetRandomCount, 0);
    InterlockedExchange64(&g_TpmLastTimestamp, 0);
    InterlockedExchange64(&g_TpmLastAccessPa, 0);
    InterlockedExchange(&g_TpmLastCommand, 0);
    InterlockedExchange(&g_TpmCommandSequence, 0);
    InterlockedExchange(&g_TpmLatencySequence, 0);
    InterlockedExchange(&g_TpmPendingDigestCount, 0);
    for (index = 0; index < HV_HAL_TPM_LATENCY_SAMPLES; ++index)
        InterlockedExchange64(&g_TpmLatencySamples[index], 0);
    for (index = 0; index < HV_HAL_TPM_PENDING_DIGESTS; ++index)
        InterlockedExchange(&g_TpmPendingDigestOrder[index], 0);
}

static VOID HvHalTpmPublishPcr(
    ULONG pcrIndex,
    UINT64 timestamp,
    UINT64 digestAddress,
    UINT16 digestSize)
{
    PHVLAB_TPM_PCR_VALUE pcr;
    ULONG index;

    if (pcrIndex >= HVLAB_TPM_PCR_COUNT || digestSize != HVLAB_TPM_DIGEST_SIZE)
        return;
    pcr = &g_TpmTelemetry.PCRValues[pcrIndex];
    InterlockedExchange((volatile LONG*)&pcr->Valid, 0);
    pcr->Version = HVLAB_TPM_TELEMETRY_VERSION;
    pcr->Size = sizeof(*pcr);
    pcr->PcrIndex = pcrIndex;
    pcr->Algorithm = HVLAB_TPM2_ALG_SHA256;
    pcr->DigestSize = digestSize;
    pcr->Timestamp = timestamp;
    for (index = 0; index < digestSize; ++index) {
        if (!HvHalTpmReadByte(digestAddress + index, &pcr->Digest[index])) {
            RtlZeroMemory(pcr->Digest, sizeof(pcr->Digest));
            pcr->DigestSize = 0;
            return;
        }
    }
    KeMemoryBarrier();
    InterlockedExchange((volatile LONG*)&pcr->Valid, 1);
    InterlockedOr((volatile LONG*)&g_TpmTelemetry.Flags,
                  HVLAB_TPM_FLAG_PCR_VALUES_PRESENT);
}

static VOID HvHalTpmParsePcrResponse(UINT64 timestamp)
{
    UINT32 responseSize;
    UINT64 responseAddress;
    UINT32 packetSize;
    UINT32 responseCode;
    UINT32 selectionCount;
    UINT32 digestCount;
    UINT64 cursor;
    ULONG index;
    LONG pendingCount;

    if (!HvHalTpmReadLe32(HV_HAL_TPM_RESPONSE_SIZE_PA, &responseSize) ||
        !HvHalTpmReadLe64(HV_HAL_TPM_RESPONSE_ADDRESS_PA, &responseAddress) ||
        responseSize < 18U || responseSize > HV_HAL_TPM_MAX_COMMAND_BYTES ||
        !HvHalTpmReadBe32(responseAddress + 2ULL, &packetSize) ||
        !HvHalTpmReadBe32(responseAddress + 6ULL, &responseCode) ||
        responseCode != 0 || packetSize > responseSize || packetSize < 18U)
        return;

    cursor = responseAddress + 14ULL; // header + updateCounter
    if (!HvHalTpmReadBe32(cursor, &selectionCount) || selectionCount > 16U)
        return;
    cursor += 4ULL;
    for (index = 0; index < selectionCount; ++index) {
        UCHAR selectSize;
        if (!HvHalTpmReadByte(cursor + 2ULL, &selectSize) || selectSize > 8U)
            return;
        cursor += 3ULL + selectSize;
        if (cursor > responseAddress + packetSize)
            return;
    }
    if (!HvHalTpmReadBe32(cursor, &digestCount) ||
        digestCount > HV_HAL_TPM_PENDING_DIGESTS)
        return;
    cursor += 4ULL;
    pendingCount = InterlockedCompareExchange(&g_TpmPendingDigestCount, 0, 0);
    if (pendingCount < 0 || (ULONG)pendingCount > HV_HAL_TPM_PENDING_DIGESTS)
        return;

    for (index = 0; index < digestCount; ++index) {
        UINT16 digestSize;
        LONG descriptor;
        UINT32 algorithm;
        UINT32 pcrIndex;

        if (!HvHalTpmReadBe16(cursor, &digestSize) || digestSize > 64U)
            return;
        cursor += 2ULL;
        if (cursor + digestSize > responseAddress + packetSize)
            return;
        descriptor = index < (ULONG)pendingCount
            ? InterlockedCompareExchange(&g_TpmPendingDigestOrder[index], 0, 0)
            : 0;
        algorithm = ((UINT32)descriptor >> 16) & 0xFFFFU;
        pcrIndex = (UINT32)descriptor & 0xFFFFU;
        if (algorithm == HVLAB_TPM2_ALG_SHA256)
            HvHalTpmPublishPcr(pcrIndex, timestamp, cursor, digestSize);
        cursor += digestSize;
    }
}

static VOID HvHalTpmResponseWorker(_In_opt_ PVOID context)
{
    LARGE_INTEGER interval;
    UINT32 startValue = 1;
    ULONG attempt;
    UINT64 timestamp;

    UNREFERENCED_PARAMETER(context);
    interval.QuadPart = -10000LL; // 1 ms, relative 100 ns units
    for (attempt = 0; attempt < 100U; ++attempt) {
        (VOID)KeDelayExecutionThread(KernelMode, FALSE, &interval);
        if (!HvHalTpmReadLe32(HV_HAL_TPM_START_PA, &startValue))
            break;
        if ((startValue & 1U) == 0U) {
            _mm_lfence();
            timestamp = __rdtsc();
            HvHalTpmParsePcrResponse(timestamp);
            break;
        }
    }
    InterlockedExchange(&g_TpmPendingDigestCount, 0);
    InterlockedExchange(&g_TpmResponseWorkPending, 0);
    KeSetEvent(&g_TpmResponseWorkIdle, IO_NO_INCREMENT, FALSE);
}

static ULONG HvHalTpmParsePcrReadSelection(UINT64 commandAddress, UINT32 commandSize)
{
    UINT32 selectionCount;
    UINT64 cursor = commandAddress + 10ULL;
    ULONG orderCount = 0;
    ULONG selectionIndex;

    if (commandSize < 20U || !HvHalTpmReadBe32(cursor, &selectionCount) ||
        selectionCount > 16U)
        return 0;
    cursor += 4ULL;
    for (selectionIndex = 0; selectionIndex < selectionCount; ++selectionIndex) {
        UINT16 algorithm;
        UCHAR selectSize;
        ULONG byteIndex;

        if (!HvHalTpmReadBe16(cursor, &algorithm) ||
            !HvHalTpmReadByte(cursor + 2ULL, &selectSize) || selectSize > 8U)
            return 0;
        cursor += 3ULL;
        for (byteIndex = 0; byteIndex < selectSize; ++byteIndex) {
            UCHAR bits;
            ULONG bitIndex;
            if (!HvHalTpmReadByte(cursor + byteIndex, &bits))
                return 0;
            for (bitIndex = 0; bitIndex < 8U; ++bitIndex) {
                if ((bits & (1U << bitIndex)) != 0U &&
                    orderCount < HV_HAL_TPM_PENDING_DIGESTS) {
                    UINT32 pcrIndex = byteIndex * 8U + bitIndex;
                    InterlockedExchange(
                        &g_TpmPendingDigestOrder[orderCount++],
                        (LONG)(((UINT32)algorithm << 16) | pcrIndex));
                }
            }
        }
        cursor += selectSize;
        if (cursor > commandAddress + commandSize)
            return 0;
    }
    return orderCount;
}

static VOID HvHalTpmRecordCommand(UINT64 timestamp)
{
    UINT32 commandSize;
    UINT64 commandAddress;
    UINT16 tag;
    UINT32 packetSize;
    UINT32 commandCode;
    UINT32 pcrIndex = MAXULONG;
    UCHAR digest[HVLAB_TPM_DIGEST_SIZE] = {0};
    LONG sequence;
    ULONG slot;
    PHVLAB_TPM_EXTEND_LOG_ENTRY entry;

    if (!HvHalTpmReadLe32(HV_HAL_TPM_COMMAND_SIZE_PA, &commandSize) ||
        !HvHalTpmReadLe64(HV_HAL_TPM_COMMAND_ADDRESS_PA, &commandAddress) ||
        commandSize < 10U || commandSize > HV_HAL_TPM_MAX_COMMAND_BYTES ||
        !HvHalTpmReadBe16(commandAddress, &tag) ||
        !HvHalTpmReadBe32(commandAddress + 2ULL, &packetSize) ||
        !HvHalTpmReadBe32(commandAddress + 6ULL, &commandCode) ||
        packetSize < 10U || packetSize > commandSize ||
        (tag != HV_HAL_TPM_ST_NO_SESSIONS && tag != HV_HAL_TPM_ST_SESSIONS))
        return;

    if (commandCode != HVLAB_TPM2_CC_STARTUP &&
        commandCode != HVLAB_TPM2_CC_PCR_EXTEND &&
        commandCode != HVLAB_TPM2_CC_PCR_READ &&
        commandCode != HVLAB_TPM2_CC_GET_RANDOM)
        return;

    if (commandCode == HVLAB_TPM2_CC_PCR_EXTEND && packetSize >= 14U) {
        UINT32 handle;
        UINT64 cursor = commandAddress + 14ULL;
        if (HvHalTpmReadBe32(commandAddress + 10ULL, &handle))
            pcrIndex = handle;
        if (tag == HV_HAL_TPM_ST_SESSIONS) {
            UINT32 authorizationSize;
            if (HvHalTpmReadBe32(cursor, &authorizationSize) &&
                authorizationSize <= packetSize - 18U)
                cursor += 4ULL + authorizationSize;
            else
                cursor = commandAddress + packetSize;
        }
        if (cursor + 6ULL <= commandAddress + packetSize) {
            UINT32 digestCount;
            UINT16 algorithm;
            if (HvHalTpmReadBe32(cursor, &digestCount) && digestCount != 0U &&
                HvHalTpmReadBe16(cursor + 4ULL, &algorithm) &&
                algorithm == HVLAB_TPM2_ALG_SHA256 &&
                cursor + 6ULL + sizeof(digest) <= commandAddress + packetSize) {
                ULONG digestIndex;
                for (digestIndex = 0; digestIndex < sizeof(digest); ++digestIndex) {
                    if (!HvHalTpmReadByte(cursor + 6ULL + digestIndex,
                                          &digest[digestIndex])) {
                        RtlZeroMemory(digest, sizeof(digest));
                        break;
                    }
                }
            }
        }
        InterlockedIncrement64(&g_TpmExtendCount);
    } else if (commandCode == HVLAB_TPM2_CC_PCR_READ) {
        ULONG pendingCount = HvHalTpmParsePcrReadSelection(commandAddress,
                                                           packetSize);
        InterlockedIncrement64(&g_TpmPcrReadCount);
        if (pendingCount != 0U &&
            InterlockedCompareExchange(&g_TpmResponseWorkPending, 1, 0) == 0) {
            InterlockedExchange(&g_TpmPendingDigestCount, (LONG)pendingCount);
            KeClearEvent(&g_TpmResponseWorkIdle);
            ExQueueWorkItem(&g_TpmResponseWorkItem, DelayedWorkQueue);
        }
    } else if (commandCode == HVLAB_TPM2_CC_STARTUP) {
        InterlockedIncrement64(&g_TpmStartupCount);
    } else {
        InterlockedIncrement64(&g_TpmGetRandomCount);
    }

    sequence = InterlockedIncrement(&g_TpmCommandSequence);
    slot = ((ULONG)sequence - 1U) % HVLAB_TPM_EXTEND_LOG_COUNT;
    entry = &g_TpmTelemetry.ExtendLog[slot];
    InterlockedExchange((volatile LONG*)&entry->Sequence, 0);
    entry->Version = HVLAB_TPM_TELEMETRY_VERSION;
    entry->Size = sizeof(*entry);
    entry->Timestamp = timestamp;
    entry->CommandCode = commandCode;
    entry->PcrIndex = pcrIndex;
    RtlCopyMemory(entry->Digest, digest, sizeof(entry->Digest));
    entry->Flags = HVLAB_TPM_ENTRY_VALID;
    KeMemoryBarrier();
    InterlockedExchange((volatile LONG*)&entry->Sequence, sequence);
    InterlockedExchange(&g_TpmLastCommand, (LONG)commandCode);
    InterlockedIncrement64(&g_TpmCommandCount);
    InterlockedOr((volatile LONG*)&g_TpmTelemetry.Flags,
                  HVLAB_TPM_FLAG_COMMAND_AUDIT_PRESENT);
}

NTSTATUS HvHalTpmInitialize(VOID)
{
    PHYSICAL_ADDRESS physicalAddress;
    PVOID mapping;

    if (InterlockedCompareExchange(&g_TpmMapped, 0, 0) != 0)
        return STATUS_SUCCESS;
    physicalAddress.QuadPart = HV_HAL_TPM_MMIO_BASE;
    mapping = MmMapIoSpaceEx(physicalAddress, HV_HAL_TPM_MMIO_SIZE,
                             PAGE_READWRITE | PAGE_NOCACHE);
    if (!mapping)
        return STATUS_INSUFFICIENT_RESOURCES;
    InterlockedExchangePointer(&g_TpmMmio, mapping);
    InterlockedExchange(&g_TpmMapped, 1);
    InterlockedExchange(&g_TpmResponseWorkPending, 0);
    KeInitializeEvent(&g_TpmResponseWorkIdle, NotificationEvent, TRUE);
    ExInitializeWorkItem(&g_TpmResponseWorkItem, HvHalTpmResponseWorker, NULL);
    HvHalTpmResetState();
    return STATUS_SUCCESS;
}

VOID HvHalTpmShutdown(VOID)
{
    PVOID mapping;

    if (InterlockedCompareExchange(&g_TpmResponseWorkPending, 0, 0) != 0)
        (VOID)KeWaitForSingleObject(&g_TpmResponseWorkIdle, Executive,
                                    KernelMode, FALSE, NULL);
    InterlockedExchange(&g_TpmMapped, 0);
    mapping = InterlockedExchangePointer(&g_TpmMmio, NULL);
    if (mapping)
        MmUnmapIoSpace(mapping, HV_HAL_TPM_MMIO_SIZE);
    HvHalTpmResetState();
}

BOOLEAN HvHalTpmMonitoringEnabled(VOID)
{
    return InterlockedCompareExchange(&g_TpmMapped, 0, 0) != 0;
}

UINT64 HvHalTpmControlAreaPa(VOID)
{
    return HVLAB_TPM_CONTROL_AREA_PA;
}

__declspec(noinline) UINT32 HvHalTpmProbeRead(VOID)
{
    UINT32 interfaceId = 0;
    (VOID)HvHalTpmReadLe32(HV_HAL_TPM_INTERFACE_ID_PA, &interfaceId);
    return interfaceId;
}

BOOLEAN HvHalTpmClassifyCrbAccess(UINT64 gpa, PUINT32 registerId)
{
    if (!registerId)
        return FALSE;
    if (gpa >= HV_HAL_TPM_INTERFACE_ID_PA &&
        gpa < HV_HAL_TPM_INTERFACE_ID_PA + 8ULL) {
        *registerId = HVLAB_TPM_REGISTER_INTERFACE_ID;
    } else if (gpa >= HV_HAL_TPM_COMMAND_READY_PA &&
               gpa < HV_HAL_TPM_COMMAND_READY_PA + 4ULL) {
        *registerId = HVLAB_TPM_REGISTER_COMMAND_READY;
    } else if (gpa >= HV_HAL_TPM_STS_PA &&
               gpa < HV_HAL_TPM_STS_PA + 4ULL) {
        *registerId = HVLAB_TPM_REGISTER_STS;
    } else if (gpa >= HV_HAL_TPM_START_PA &&
               gpa < HV_HAL_TPM_START_PA + 4ULL) {
        *registerId = HVLAB_TPM_REGISTER_START;
    } else if (gpa >= HVLAB_TPM_CONTROL_AREA_PA &&
               gpa < HVLAB_TPM_CONTROL_AREA_PA + 0x30ULL) {
        *registerId = HVLAB_TPM_REGISTER_CONTROL_AREA;
    } else {
        return FALSE;
    }
    return TRUE;
}

VOID HvHalTpmObserveCrbAccess(
    UINT64 gpa,
    BOOLEAN write,
    UINT32 cpuIndex,
    UINT64 timestamp)
{
    UINT64 begin = __rdtsc();
    UINT64 end;
    UINT32 registerId;
    LONG sampleIndex;

    UNREFERENCED_PARAMETER(cpuIndex);
    if (!HvHalTpmClassifyCrbAccess(gpa, &registerId))
        return;
    InterlockedIncrement64(&g_TpmAccessCount);
    if (write)
        InterlockedIncrement64(&g_TpmWriteAccessCount);
    else
        InterlockedIncrement64(&g_TpmReadAccessCount);
    InterlockedExchange64(&g_TpmLastTimestamp, (LONG64)timestamp);
    InterlockedExchange64(&g_TpmLastAccessPa, (LONG64)gpa);
    InterlockedOr((volatile LONG*)&g_TpmTelemetry.Flags,
                  HVLAB_TPM_FLAG_NPT_ACCESS_OBSERVED);
    if (write && registerId == HVLAB_TPM_REGISTER_START)
        HvHalTpmRecordCommand(timestamp);
    _mm_lfence();
    end = __rdtsc();
    sampleIndex = InterlockedIncrement(&g_TpmLatencySequence) - 1;
    InterlockedExchange64(
        &g_TpmLatencySamples[(ULONG)sampleIndex % HV_HAL_TPM_LATENCY_SAMPLES],
        (LONG64)(end - begin));
}

NTSTATUS HvHalTpmResetTelemetry(VOID)
{
    if (InterlockedCompareExchange(&g_TpmResponseWorkPending, 0, 0) != 0)
        return STATUS_DEVICE_BUSY;
    HvHalTpmResetState();
    return STATUS_SUCCESS;
}

NTSTATUS HvHalTpmRestoreTelemetry(
    _In_ const HVLAB_TPM_TELEMETRY* persistedTelemetry)
{
    ULONG index;
    LONG commandSequence;

    if (!persistedTelemetry ||
        persistedTelemetry->Version != HVLAB_TPM_TELEMETRY_VERSION ||
        persistedTelemetry->Size != sizeof(*persistedTelemetry) ||
        persistedTelemetry->TPMVersion != HVLAB_TPM_VERSION_20 ||
        persistedTelemetry->ControlAreaPa != HVLAB_TPM_CONTROL_AREA_PA ||
        InterlockedCompareExchange(&g_TpmResponseWorkPending, 0, 0) != 0)
        return STATUS_INVALID_PARAMETER;
    for (index = 0; index < HVLAB_TPM_PCR_COUNT; ++index) {
        const HVLAB_TPM_PCR_VALUE* value =
            &persistedTelemetry->PCRValues[index];
        if (value->Version != HVLAB_TPM_TELEMETRY_VERSION ||
            value->Size != sizeof(*value) || value->PcrIndex != index ||
            value->Algorithm != HVLAB_TPM2_ALG_SHA256 ||
            (value->Valid != 0 &&
             value->DigestSize != HVLAB_TPM_DIGEST_SIZE))
            return STATUS_INVALID_PARAMETER;
    }
    for (index = 0; index < HVLAB_TPM_EXTEND_LOG_COUNT; ++index) {
        if (persistedTelemetry->ExtendLog[index].Version !=
                HVLAB_TPM_TELEMETRY_VERSION ||
            persistedTelemetry->ExtendLog[index].Size !=
                sizeof(HVLAB_TPM_EXTEND_LOG_ENTRY))
            return STATUS_INVALID_PARAMETER;
    }

    RtlCopyMemory(&g_TpmTelemetry, persistedTelemetry,
                  sizeof(g_TpmTelemetry));
    g_TpmTelemetry.Flags &= ~HVLAB_TPM_FLAG_CRB_MAPPED;
    if (InterlockedCompareExchange(&g_TpmMapped, 0, 0) != 0)
        g_TpmTelemetry.Flags |= HVLAB_TPM_FLAG_CRB_MAPPED;
    InterlockedExchange64(&g_TpmAccessCount,
                          (LONG64)persistedTelemetry->AccessCount);
    InterlockedExchange64(&g_TpmReadAccessCount,
                          (LONG64)persistedTelemetry->ReadAccessCount);
    InterlockedExchange64(&g_TpmWriteAccessCount,
                          (LONG64)persistedTelemetry->WriteAccessCount);
    InterlockedExchange64(&g_TpmCommandCount,
                          (LONG64)persistedTelemetry->CommandCount);
    InterlockedExchange64(&g_TpmExtendCount,
                          (LONG64)persistedTelemetry->ExtendCount);
    InterlockedExchange64(&g_TpmPcrReadCount,
                          (LONG64)persistedTelemetry->PcrReadCount);
    InterlockedExchange64(&g_TpmStartupCount,
                          (LONG64)persistedTelemetry->StartupCount);
    InterlockedExchange64(&g_TpmGetRandomCount,
                          (LONG64)persistedTelemetry->GetRandomCount);
    InterlockedExchange64(&g_TpmLastTimestamp,
                          (LONG64)persistedTelemetry->LastTimestamp);
    InterlockedExchange64(&g_TpmLastAccessPa,
                          (LONG64)persistedTelemetry->LastAccessPa);
    InterlockedExchange(&g_TpmLastCommand,
                        (LONG)persistedTelemetry->LastCommand);
    commandSequence = persistedTelemetry->CommandCount > MAXLONG
        ? MAXLONG : (LONG)persistedTelemetry->CommandCount;
    InterlockedExchange(&g_TpmCommandSequence, commandSequence);
    InterlockedExchange(&g_TpmLatencySequence, 0);
    RtlZeroMemory((PVOID)g_TpmLatencySamples, sizeof(g_TpmLatencySamples));
    InterlockedExchange(&g_TpmPendingDigestCount, 0);
    return STATUS_SUCCESS;
}

VOID HvHalTpmQueryTelemetry(_Out_ PHVLAB_TPM_TELEMETRY result)
{
    UINT64 samples[HV_HAL_TPM_LATENCY_SAMPLES];
    ULONG sampleCount = 0;
    ULONG validPcrCount = 0;
    ULONG validLogCount = 0;
    ULONG index;
    LONG totalSamples;

    if (!result)
        return;
    RtlCopyMemory(result, &g_TpmTelemetry, sizeof(*result));
    result->Version = HVLAB_TPM_TELEMETRY_VERSION;
    result->Size = sizeof(*result);
    result->TPMVersion = HVLAB_TPM_VERSION_20;
    result->ControlAreaPa = HVLAB_TPM_CONTROL_AREA_PA;
    result->AccessCount = (UINT64)InterlockedCompareExchange64(
        &g_TpmAccessCount, 0, 0);
    result->ReadAccessCount = (UINT64)InterlockedCompareExchange64(
        &g_TpmReadAccessCount, 0, 0);
    result->WriteAccessCount = (UINT64)InterlockedCompareExchange64(
        &g_TpmWriteAccessCount, 0, 0);
    result->CommandCount = (UINT64)InterlockedCompareExchange64(
        &g_TpmCommandCount, 0, 0);
    result->ExtendCount = (UINT64)InterlockedCompareExchange64(
        &g_TpmExtendCount, 0, 0);
    result->PcrReadCount = (UINT64)InterlockedCompareExchange64(
        &g_TpmPcrReadCount, 0, 0);
    result->StartupCount = (UINT64)InterlockedCompareExchange64(
        &g_TpmStartupCount, 0, 0);
    result->GetRandomCount = (UINT64)InterlockedCompareExchange64(
        &g_TpmGetRandomCount, 0, 0);
    result->LastTimestamp = (UINT64)InterlockedCompareExchange64(
        &g_TpmLastTimestamp, 0, 0);
    result->LastAccessPa = (UINT64)InterlockedCompareExchange64(
        &g_TpmLastAccessPa, 0, 0);
    result->LastCommand = (UINT32)InterlockedCompareExchange(
        &g_TpmLastCommand, 0, 0);
    result->Locality = 0;
    result->ValidationMask = HVLAB_TPM_VALIDATE_ABI;
    if (InterlockedCompareExchange(&g_TpmMapped, 0, 0) != 0) {
        result->Flags |= HVLAB_TPM_FLAG_CRB_MAPPED;
        result->ValidationMask |= HVLAB_TPM_VALIDATE_CRB;
    }
    if (result->AccessCount != 0)
        result->ValidationMask |= HVLAB_TPM_VALIDATE_NPT_ACCESS;

    for (index = 0; index < HVLAB_TPM_PCR_COUNT; ++index) {
        if (InterlockedCompareExchange(
                (volatile LONG*)&result->PCRValues[index].Valid, 0, 0) != 0)
            ++validPcrCount;
    }
    if (validPcrCount == HVLAB_TPM_PCR_COUNT)
        result->ValidationMask |= HVLAB_TPM_VALIDATE_PCR_0_23;
    for (index = 0; index < HVLAB_TPM_EXTEND_LOG_COUNT; ++index) {
        if (result->ExtendLog[index].Sequence != 0)
            ++validLogCount;
    }
    if (validLogCount != 0)
        result->ValidationMask |= HVLAB_TPM_VALIDATE_AUDIT_TRAIL;

    totalSamples = InterlockedCompareExchange(&g_TpmLatencySequence, 0, 0);
    if (totalSamples < 0)
        totalSamples = 0;
    for (index = 0;
         index < (ULONG)totalSamples && index < HV_HAL_TPM_LATENCY_SAMPLES;
         ++index) {
        UINT64 value = (UINT64)InterlockedCompareExchange64(
            &g_TpmLatencySamples[index], 0, 0);
        if (value != 0)
            samples[sampleCount++] = value;
    }
    for (index = 1; index < sampleCount; ++index) {
        UINT64 value = samples[index];
        ULONG insert = index;
        while (insert != 0 && samples[insert - 1] > value) {
            samples[insert] = samples[insert - 1];
            --insert;
        }
        samples[insert] = value;
    }
    if (sampleCount != 0) {
        result->MonitoringLatencyP50Cycles =
            samples[((sampleCount - 1U) * 50U) / 100U];
        result->MonitoringLatencyP99Cycles =
            samples[((sampleCount - 1U) * 99U) / 100U];
    }
    result->Status = STATUS_SUCCESS;
}

static ULONG_PTR HvHalBootProcessorCallback(_In_ ULONG_PTR operation)
{
    PROCESSOR_NUMBER processorNumber;
    ULONG processorIndex;
    UINT64 mask;

    KeGetCurrentProcessorNumberEx(&processorNumber);
    processorIndex = KeGetProcessorIndexFromNumber(&processorNumber);
    if (processorIndex >= HV_HAL_BOOT_MAX_CPUS)
        return 0;

    mask = 1ULL << processorIndex;
    if (operation == HV_HAL_BOOT_ENABLE) {
        UINT64 originalEfer = __readmsr(HV_HAL_MSR_EFER);
        UINT64 enabledEfer = originalEfer | HV_HAL_EFER_SVME | HV_HAL_EFER_NXE;

        InterlockedExchange64(&g_HalBootOriginalEfer[processorIndex],
                              (LONG64)originalEfer);
        InterlockedExchange64(&g_HalBootStar[processorIndex],
                              (LONG64)__readmsr(HV_HAL_MSR_STAR));
        InterlockedExchange64(&g_HalBootLstar[processorIndex],
                              (LONG64)__readmsr(HV_HAL_MSR_LSTAR));
        InterlockedExchange64(&g_HalBootCstar[processorIndex],
                              (LONG64)__readmsr(HV_HAL_MSR_CSTAR));

        __writemsr(HV_HAL_MSR_EFER, enabledEfer);
        if ((__readmsr(HV_HAL_MSR_EFER) &
             (HV_HAL_EFER_SVME | HV_HAL_EFER_NXE)) ==
            (HV_HAL_EFER_SVME | HV_HAL_EFER_NXE)) {
            InterlockedOr64(&g_HalBootCpuMask, (LONG64)mask);
            return 1;
        }
        return 0;
    }

    if (operation == HV_HAL_BOOT_RESTORE &&
        ((UINT64)InterlockedCompareExchange64(&g_HalBootCpuMask, 0, 0) & mask) != 0) {
        UINT64 originalEfer = (UINT64)InterlockedCompareExchange64(
            &g_HalBootOriginalEfer[processorIndex], 0, 0);
        __writemsr(HV_HAL_MSR_EFER, originalEfer);
    }
    return 1;
}

static VOID HvHalResetBootState(VOID)
{
    ULONG index;

    InterlockedExchange(&g_HalBootSvmEnabled, 0);
    InterlockedExchange(&g_HalBootNptEnabled, 0);
    InterlockedExchange(&g_HalBootNptPoolReady, 0);
    InterlockedExchange64(&g_HalBootCpuMask, 0);
    for (index = 0; index < HV_HAL_BOOT_MAX_CPUS; ++index) {
        InterlockedExchange64(&g_HalBootOriginalEfer[index], 0);
        InterlockedExchange64(&g_HalBootStar[index], 0);
        InterlockedExchange64(&g_HalBootLstar[index], 0);
        InterlockedExchange64(&g_HalBootCstar[index], 0);
    }
}

// Vendor via CPUID.0
UINT32 HvHalVendor(VOID)
{
    int info[4] = {0};
    __cpuid(info, 0);
    UINT32 ebx = (UINT32)info[1], edx = (UINT32)info[3], ecx = (UINT32)info[2];
    if (ebx == 0x756E6547 && edx == 0x49656E69 && ecx == 0x6C65746E)
        return HV_VENDOR_INTEL;
    if (ebx == 0x68747541 && edx == 0x69746E65 && ecx == 0x444D4163) {
        KdPrint(("HvCore Phase C: HvHalVendor=AMD\n"));
        return HV_VENDOR_AMD;
    }
    KdPrint(("HvCore: vendor desconhecido %08X %08X %08X\n", ebx, edx, ecx));
    return HV_VENDOR_UNKNOWN;
}

// Phase C: return backend for detected vendor
PHV_HAL_OPS HvHalSelect(VOID)
{
    UINT32 vendor = HvHalVendor();
    if (vendor == HV_VENDOR_AMD) {
        PHV_HAL_OPS selected = &g_SvmOps;
        KdPrint(("HvCore Phase C: HvHalSelect SVM=%p IsSupported=%p\n",
                 selected, selected->IsSupported));
        return selected;
    }
    KdPrint(("HvCore Phase C: HvHalSelect no backend for vendor=%u\n", vendor));
    return NULL;
}

// Shared: 4KB zeroed page + PA
PVOID HvHalAllocPage(UINT64* paOut, ULONG tag)
{
    PVOID va = ExAllocatePool2(POOL_FLAG_NON_PAGED, PAGE_SIZE, tag);
    if (!va) return NULL;
    RtlZeroMemory(va, PAGE_SIZE);
    *paOut = (UINT64)MmGetPhysicalAddress(va).QuadPart;
    return va;
}

// HAL Runtime API (SafeLab extension)
NTSTATUS HvHalStart(VOID)
{
    PHV_HAL_OPS selected;
    PEPT_STATE bootNpt;
    ULONG processorCount;
    UINT64 expectedMask;
    UINT64 enabledMask;

    if (InterlockedCompareExchange(&g_HalBootState, 1, 0) != 0) {
        return InterlockedCompareExchange(&g_HalBootState, 0, 0) == 2
            ? STATUS_SUCCESS
            : STATUS_DEVICE_BUSY;
    }

    HvHalResetBootState();
    selected = HvHalSelect();
    if (selected == NULL || selected->IsSupported == NULL ||
        !selected->IsSupported()) {
        InterlockedExchange(&g_HalBootState, 0);
        return STATUS_NOT_SUPPORTED;
    }

    processorCount = KeQueryActiveProcessorCountEx(ALL_PROCESSOR_GROUPS);
    if (processorCount == 0 || processorCount > HV_HAL_BOOT_MAX_CPUS) {
        InterlockedExchange(&g_HalBootState, 0);
        return STATUS_NOT_SUPPORTED;
    }

    KeIpiGenericCall(HvHalBootProcessorCallback, HV_HAL_BOOT_ENABLE);
    expectedMask = processorCount == HV_HAL_BOOT_MAX_CPUS
        ? ~0ULL
        : ((1ULL << processorCount) - 1ULL);
    enabledMask = (UINT64)InterlockedCompareExchange64(&g_HalBootCpuMask, 0, 0);
    if ((enabledMask & expectedMask) != expectedMask) {
        KeIpiGenericCall(HvHalBootProcessorCallback, HV_HAL_BOOT_RESTORE);
        HvHalResetBootState();
        InterlockedExchange(&g_HalBootState, 0);
        return STATUS_HV_FEATURE_UNAVAILABLE;
    }
    InterlockedExchange(&g_HalBootSvmEnabled, 1);

    bootNpt = HvHalNptCreate();
    if (bootNpt == NULL || bootNpt->Pml4Pa == 0 ||
        (bootNpt->Pml4Pa & (PAGE_SIZE - 1ULL)) != 0) {
        if (bootNpt != NULL)
            HvHalNptDestroy(bootNpt);
        KeIpiGenericCall(HvHalBootProcessorCallback, HV_HAL_BOOT_RESTORE);
        HvHalResetBootState();
        InterlockedExchange(&g_HalBootState, 0);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    HvHalNptDestroy(bootNpt);
    if (!NT_SUCCESS(HvHalTpmInitialize())) {
        KeIpiGenericCall(HvHalBootProcessorCallback, HV_HAL_BOOT_RESTORE);
        HvHalResetBootState();
        InterlockedExchange(&g_HalBootState, 0);
        return STATUS_DEVICE_HARDWARE_ERROR;
    }
    InterlockedExchange(&g_HalBootNptPoolReady, 1);
    InterlockedExchange(&g_HalBootNptEnabled, 1);
    g_Hal = selected;
    InterlockedExchange(&g_HalBootState, 2);
    return STATUS_SUCCESS;
}

VOID HvHalStop(VOID)
{
    if (InterlockedCompareExchange(&g_HalBootState, 3, 2) != 2)
        return;

    InterlockedExchange(&g_HalBootNptEnabled, 0);
    InterlockedExchange(&g_HalBootNptPoolReady, 0);
    HvHalSecureBootShutdown();
    KeIpiGenericCall(HvHalBootProcessorCallback, HV_HAL_BOOT_RESTORE);
    InterlockedExchange(&g_HalBootSvmEnabled, 0);
    HvHalTpmShutdown();
    g_Hal = NULL;
    HvHalResetBootState();
    InterlockedExchange(&g_HalBootState, 0);
}

BOOLEAN HvHalBootSvmEnabled(VOID)
{
    return InterlockedCompareExchange(&g_HalBootSvmEnabled, 0, 0) != 0;
}

BOOLEAN HvHalBootNptEnabled(VOID)
{
    return InterlockedCompareExchange(&g_HalBootNptEnabled, 0, 0) != 0;
}

BOOLEAN HvHalBootNptPoolReady(VOID)
{
    return InterlockedCompareExchange(&g_HalBootNptPoolReady, 0, 0) != 0;
}

NTSTATUS HvHalQuery(PVOID buffer, ULONG bufferLength, PULONG returnedLength)
{
    if (!buffer || bufferLength < sizeof(UINT32)) {
        if (returnedLength) *returnedLength = sizeof(UINT32);
        return STATUS_BUFFER_TOO_SMALL;
    }
    UINT32* out = (UINT32*)buffer;
    *out = HvHalVendor();
    if (returnedLength) *returnedLength = sizeof(UINT32);
    return STATUS_SUCCESS;
}

static __forceinline UINT64 HvHalReadTscSerialized(VOID)
{
    UINT64 value;
    _mm_lfence();
    value = __rdtsc();
    _mm_lfence();
    return value;
}

UINT64 HvHalReadTscOffset(_In_ INT64 offset)
{
    // A adicao em 64 bits sem sinal implementa wrap-around, o que e exatamente
    // o comportamento desejado para offsets negativos (guest TSC atrasado em
    // relacao ao host).
    return HvHalReadTscSerialized() + (UINT64)offset;
}

INT64 HvHalComputeTscOffset(_In_ UINT64 hostTsc, _In_ UINT64 guestTsc)
{
    return (INT64)(guestTsc - hostTsc);
}

// Architectural TSC frequency.  QPC frequency is not the TSC frequency on
// Windows (it is commonly the 10 MHz QPC abstraction), so never label it as
// cycles/second.
UINT64 HvHalQueryTscFrequency(VOID)
{
    int regs[4] = {0};
    __cpuid(regs, 0);
    UINT32 maxBasic = (UINT32)regs[0];

    if (maxBasic >= 0x15) {
        __cpuidex(regs, 0x15, 0);
        UINT32 denominator = (UINT32)regs[0];
        UINT32 numerator = (UINT32)regs[1];
        UINT32 crystalHz = (UINT32)regs[2];
        if (denominator != 0 && numerator != 0 && crystalHz != 0) {
            return ((UINT64)crystalHz * numerator) / denominator;
        }
    }

    if (maxBasic >= 0x16) {
        __cpuidex(regs, 0x16, 0);
        if ((UINT32)regs[0] != 0)
            return (UINT64)(UINT32)regs[0] * 1000000ULL;
    }

    // AMD commonly reports zero in CPUID.15H/16H.  Calibrate invariant TSC
    // against QPC over a bounded PASSIVE_LEVEL delay.  QPC supplies the
    // elapsed-time reference; its own frequency is never reported as TSC Hz.
    // DriverEntry invokes this once, so the delay is outside every hot path.
    {
        LARGE_INTEGER qpcFrequency;
        LARGE_INTEGER qpcBegin;
        LARGE_INTEGER qpcEnd;
        LARGE_INTEGER interval;
        NTSTATUS delayStatus;
        UINT64 tscBegin;
        UINT64 tscEnd;
        UINT64 elapsedQpc;
        UINT64 elapsedTsc;

        qpcBegin = KeQueryPerformanceCounter(&qpcFrequency);
        tscBegin = HvHalReadTscSerialized();
        interval.QuadPart = -100000LL; // 10 ms, in relative 100 ns units.
        delayStatus = KeDelayExecutionThread(KernelMode, FALSE, &interval);
        tscEnd = HvHalReadTscSerialized();
        qpcEnd = KeQueryPerformanceCounter(NULL);

        elapsedQpc = (UINT64)(qpcEnd.QuadPart - qpcBegin.QuadPart);
        elapsedTsc = tscEnd - tscBegin;
        if (NT_SUCCESS(delayStatus) && qpcFrequency.QuadPart > 0 &&
            elapsedQpc != 0 && elapsedTsc != 0 &&
            elapsedTsc <= (~0ULL / (UINT64)qpcFrequency.QuadPart)) {
            return (elapsedTsc * (UINT64)qpcFrequency.QuadPart +
                    (elapsedQpc / 2ULL)) / elapsedQpc;
        }
    }

    return 0;
}

BOOLEAN HvHalTransformCpuid(
    _In_opt_ const HVLAB_IDENTITY_PROFILE* profile,
    _In_ UINT32 leaf,
    _In_ UINT32 subleaf,
    _Inout_ UINT32* eax,
    _Inout_ UINT32* ebx,
    _Inout_ UINT32* ecx,
    _Inout_ UINT32* edx)
{
    ULONG count;

    if (profile == NULL || eax == NULL || ebx == NULL || ecx == NULL ||
        edx == NULL) {
        return FALSE;
    }

    count = profile->CpuidRuleCount;
    if (count == 0U)
        return FALSE;

    for (ULONG i = 0; i < count; ++i) {
        const HVLAB_IDENTITY_CPUID_RULE* rule = &profile->CpuidRules[i];

        if (rule->Leaf != leaf)
            continue;
        if (rule->Subleaf != HVLAB_IDENTITY_CPUID_ANY_SUBLEAF &&
            rule->Subleaf != subleaf) {
            continue;
        }
        if ((rule->Flags & HVLAB_IDENTITY_RULE_ENABLED) == 0U)
            continue;

        *eax = (*eax & ~rule->EaxMask) | (rule->EaxReplace & rule->EaxMask);
        *ebx = (*ebx & ~rule->EbxMask) | (rule->EbxReplace & rule->EbxMask);
        *ecx = (*ecx & ~rule->EcxMask) | (rule->EcxReplace & rule->EcxMask);
        *edx = (*edx & ~rule->EdxMask) | (rule->EdxReplace & rule->EdxMask);
        return TRUE;
    }
    return FALSE;
}

BOOLEAN HvHalTransformMsrRead(
    _In_opt_ const HVLAB_IDENTITY_PROFILE* profile,
    _In_ UINT32 msr,
    _In_ UINT64 originalValue,
    _Out_ UINT64* transformedValue)
{
    ULONG count;

    if (transformedValue == NULL)
        return FALSE;
    *transformedValue = originalValue;
    if (profile == NULL)
        return FALSE;

    count = profile->MsrRuleCount;
    if (count == 0U)
        return FALSE;

    for (ULONG i = 0; i < count; ++i) {
        const HVLAB_IDENTITY_MSR_RULE* rule = &profile->MsrRules[i];

        if (rule->Msr != msr)
            continue;
        if ((rule->Flags & HVLAB_IDENTITY_MSR_TRANSFORM_READ) == 0U)
            return FALSE;

        *transformedValue = (originalValue & ~rule->ReadMask) |
                            (rule->ReadReplace & rule->ReadMask);
        return TRUE;
    }
    return FALSE;
}

BOOLEAN HvHalTransformMsrWrite(
    _In_opt_ const HVLAB_IDENTITY_PROFILE* profile,
    _In_ UINT32 msr,
    _In_ UINT64 guestValue,
    _Out_ UINT64* hostValue)
{
    ULONG count;

    if (hostValue == NULL)
        return FALSE;
    *hostValue = guestValue;
    if (profile == NULL)
        return FALSE;

    count = profile->MsrRuleCount;
    if (count == 0U)
        return FALSE;

    for (ULONG i = 0; i < count; ++i) {
        const HVLAB_IDENTITY_MSR_RULE* rule = &profile->MsrRules[i];

        if (rule->Msr != msr)
            continue;
        if ((rule->Flags & HVLAB_IDENTITY_MSR_TRANSFORM_WRITE) == 0U)
            return FALSE;

        *hostValue = (guestValue & ~rule->WriteMask) |
                     (rule->WriteReplace & rule->WriteMask);
        return TRUE;
    }
    return FALSE;
}

// ============================================================================
// NPT page table manager
//
// Every table page is reserved while the vCPU is created at PASSIVE_LEVEL.
// Runtime NPF handling only restores precomputed entries and never allocates.
// ============================================================================
#define HV_HAL_NPT_SIGNATURE       0x3254504EU
#define HV_HAL_NPT_MAX_GPA         (1ULL << 40)
#define HV_HAL_NPT_RESERVE_PAGES   16UL
#define HV_HAL_NPT_P               (1ULL << 0)
#define HV_HAL_NPT_RW              (1ULL << 1)
#define HV_HAL_NPT_US              (1ULL << 2)
#define HV_HAL_NPT_PWT             (1ULL << 3)
#define HV_HAL_NPT_PCD             (1ULL << 4)
#define HV_HAL_NPT_PS              (1ULL << 7)
#define HV_HAL_NPT_NX              (1ULL << 63)
#define HV_HAL_NPT_ADDR_MASK       0x000FFFFFFFFFF000ULL
#define HV_HAL_NPT_2MB             (2ULL * 1024ULL * 1024ULL)
#define HV_HAL_NPT_1GB             (1ULL << 30)
#define HV_HAL_NPT_512GB           (1ULL << 39)
#define HV_HAL_NPT_TAG             '2tpN'

#pragma warning(push)
#pragma warning(disable:4324)
#pragma pack(push, 1)
typedef __declspec(align(64)) struct _HV_HAL_NPT_STATE {
    EPT_STATE PublicState;
    UINT32 Version;
    UINT32 Size;
    UINT32 Signature;
    UINT32 Published;
    ULONG PoolCapacity;
    volatile LONG PoolNext;
    PVOID Allocation;
    SIZE_T AllocationBytes;
    PUCHAR PoolBase;
} HV_HAL_NPT_STATE, *PHV_HAL_NPT_STATE;
#pragma pack(pop)
#pragma warning(pop)

C_ASSERT(__alignof(HV_HAL_NPT_STATE) == 64);
C_ASSERT((sizeof(HV_HAL_NPT_STATE) & 63U) == 0U);

__declspec(align(64)) static volatile LONG64 g_NptPoolCapacityPages;
__declspec(align(64)) static volatile LONG64 g_NptPoolInUsePages;
__declspec(align(64)) static volatile LONG64 g_NptPoolHighWaterPages;
__declspec(align(64)) static volatile LONG64 g_NptPoolAcquireCount;
__declspec(align(64)) static volatile LONG64 g_NptPoolReleaseCount;
__declspec(align(64)) static volatile LONG64 g_NptPoolBuildFailures;
__declspec(align(64)) static volatile LONG64 g_NptPoolActiveInstances;
__declspec(align(64)) static volatile LONG64 g_NptPoolCreatedInstances;
__declspec(align(64)) static volatile LONG64 g_NptPoolDestroyedInstances;
__declspec(align(64)) static volatile LONG64 g_NptPermissionChecks;
__declspec(align(64)) static volatile LONG64 g_NptPermissionFailures;
__declspec(align(64)) static volatile LONG64 g_NptTableValidationRuns;

static VOID HvHalNptUpdateHighWater(LONG64 current)
{
    LONG64 observed = InterlockedCompareExchange64(&g_NptPoolHighWaterPages,
                                                   0, 0);

    while (current > observed) {
        LONG64 previous = InterlockedCompareExchange64(
            &g_NptPoolHighWaterPages, current, observed);
        if (previous == observed)
            break;
        observed = previous;
    }
}

static UINT64 HvHalNptMemoryTypeBits(
    UINT64 gpa,
    PPHYSICAL_MEMORY_RANGE ranges)
{
    ULONG i;

    if (gpa >= 0xF0000000ULL && gpa < 0x100000000ULL)
        return HV_HAL_NPT_PCD;

    for (i = 0; ranges[i].NumberOfBytes.QuadPart != 0; ++i) {
        UINT64 base = (UINT64)ranges[i].BaseAddress.QuadPart;
        UINT64 end = base + (UINT64)ranges[i].NumberOfBytes.QuadPart;
        if (gpa >= base && gpa < end)
            return 0;
    }

    return HV_HAL_NPT_PCD;
}

static PVOID HvHalNptPoolTake(
    PHV_HAL_NPT_STATE state,
    UINT64* physicalAddress)
{
    LONG index;
    PVOID page;
    PHYSICAL_ADDRESS pa;
    LONG64 current;

    if (!state || !physicalAddress)
        return NULL;

    index = InterlockedIncrement(&state->PoolNext) - 1;
    if (index < 0 || (ULONG)index >= state->PoolCapacity) {
        InterlockedDecrement(&state->PoolNext);
        InterlockedIncrement64(&g_NptPoolBuildFailures);
        return NULL;
    }

    page = state->PoolBase + ((SIZE_T)(ULONG)index * PAGE_SIZE);
    RtlZeroMemory(page, PAGE_SIZE);
    pa = MmGetPhysicalAddress(page);
    if (((UINT64)pa.QuadPart & (PAGE_SIZE - 1ULL)) != 0) {
        InterlockedDecrement(&state->PoolNext);
        InterlockedIncrement64(&g_NptPoolBuildFailures);
        return NULL;
    }

    state->PublicState.Registry[index].Pa = (UINT64)pa.QuadPart;
    state->PublicState.Registry[index].Va = page;
    InterlockedExchange((volatile LONG*)&state->PublicState.RegistryCount,
                        index + 1);

    InterlockedIncrement64(&g_NptPoolAcquireCount);
    current = InterlockedIncrement64(&g_NptPoolInUsePages);
    HvHalNptUpdateHighWater(current);
    *physicalAddress = (UINT64)pa.QuadPart;
    return page;
}

static PVOID HvHalNptLookupPage(
    PHV_HAL_NPT_STATE state,
    UINT64 physicalAddress)
{
    ULONG i;
    ULONG count;
    UINT64 pagePa = physicalAddress & HV_HAL_NPT_ADDR_MASK;

    if (!state)
        return NULL;

    count = state->PublicState.RegistryCount;
    for (i = 0; i < count; ++i) {
        if (state->PublicState.Registry[i].Pa == pagePa)
            return state->PublicState.Registry[i].Va;
    }
    return NULL;
}

static BOOLEAN HvHalNptValidatePermissions(PHV_HAL_NPT_STATE state)
{
    const UINT64 tableRequired = HV_HAL_NPT_P | HV_HAL_NPT_RW | HV_HAL_NPT_US;
    const UINT64 tableAllowed = HV_HAL_NPT_ADDR_MASK | tableRequired |
                                HV_HAL_NPT_PWT | HV_HAL_NPT_PCD | HV_HAL_NPT_NX;
    const UINT64 leafAllowed = tableAllowed | HV_HAL_NPT_PS;
    LONG64 checks = 0;
    LONG64 failures = 0;
    ULONG pml4Count;
    ULONG pml4Index;
    ULONG pdPageIndex = 0;

    InterlockedIncrement64(&g_NptTableValidationRuns);
    if (!state || state->Signature != HV_HAL_NPT_SIGNATURE ||
        !state->PublicState.Pml4 || state->PublicState.MaxGpa == 0 ||
        (state->PublicState.MaxGpa & (HV_HAL_NPT_1GB - 1ULL)) != 0) {
        InterlockedIncrement64(&g_NptPermissionChecks);
        InterlockedIncrement64(&g_NptPermissionFailures);
        return FALSE;
    }

    pml4Count = (ULONG)((state->PublicState.MaxGpa + HV_HAL_NPT_512GB - 1ULL) /
                        HV_HAL_NPT_512GB);
    for (pml4Index = 0; pml4Index < pml4Count; ++pml4Index) {
        PUINT64 pml4 = (PUINT64)state->PublicState.Pml4;
        UINT64 pml4e = pml4[pml4Index];
        PUINT64 pdpt;
        ULONG pdptIndex;

        ++checks;
        if ((pml4e & tableRequired) != tableRequired ||
            (pml4e & ~tableAllowed) != 0 || (pml4e & HV_HAL_NPT_PS) != 0) {
            ++failures;
            continue;
        }
        pdpt = (PUINT64)HvHalNptLookupPage(state, pml4e);
        if (!pdpt) {
            ++failures;
            continue;
        }

        for (pdptIndex = 0;
             pdptIndex < 512 &&
             ((UINT64)pdPageIndex * HV_HAL_NPT_1GB) < state->PublicState.MaxGpa;
             ++pdptIndex, ++pdPageIndex) {
            UINT64 pdpte = pdpt[pdptIndex];
            PUINT64 pd;
            ULONG pdeIndex;

            ++checks;
            if ((pdpte & tableRequired) != tableRequired ||
                (pdpte & ~tableAllowed) != 0 || (pdpte & HV_HAL_NPT_PS) != 0) {
                ++failures;
                continue;
            }
            pd = (PUINT64)HvHalNptLookupPage(state, pdpte);
            if (!pd) {
                ++failures;
                continue;
            }

            for (pdeIndex = 0; pdeIndex < 512; ++pdeIndex) {
                UINT64 entry = pd[pdeIndex];
                UINT64 expectedGpa = ((UINT64)pdPageIndex * HV_HAL_NPT_1GB) +
                                     ((UINT64)pdeIndex * HV_HAL_NPT_2MB);
                ++checks;
                if ((entry & (tableRequired | HV_HAL_NPT_PS)) !=
                        (tableRequired | HV_HAL_NPT_PS) ||
                    (entry & ~leafAllowed) != 0 ||
                    (entry & 0x000FFFFFFFE00000ULL) != expectedGpa) {
                    ++failures;
                }
            }
        }
    }

    InterlockedExchangeAdd64(&g_NptPermissionChecks, checks);
    if (failures != 0)
        InterlockedExchangeAdd64(&g_NptPermissionFailures, failures);
    return failures == 0;
}

static BOOLEAN HvHalNptBuildTables(
    PHV_HAL_NPT_STATE state,
    PPHYSICAL_MEMORY_RANGE ranges,
    UINT64 maxGpa)
{
    UINT64 pml4Pa;
    PUINT64 pml4;
    ULONG pml4Index;
    ULONG pdPageIndex = 0;
    ULONG pdPageCount = (ULONG)(maxGpa / HV_HAL_NPT_1GB);
    ULONG pdptPageCount = (ULONG)((maxGpa + HV_HAL_NPT_512GB - 1ULL) /
                                  HV_HAL_NPT_512GB);

    pml4 = (PUINT64)HvHalNptPoolTake(state, &pml4Pa);
    if (!pml4)
        return FALSE;

    state->PublicState.Pml4 = pml4;
    state->PublicState.Pml4Pa = pml4Pa;
    state->PublicState.MaxGpa = maxGpa;

    for (pml4Index = 0; pml4Index < pdptPageCount; ++pml4Index) {
        UINT64 pdptPa;
        PUINT64 pdpt = (PUINT64)HvHalNptPoolTake(state, &pdptPa);
        ULONG pdptIndex;

        if (!pdpt)
            return FALSE;
        pml4[pml4Index] = pdptPa | HV_HAL_NPT_P | HV_HAL_NPT_RW | HV_HAL_NPT_US;

        for (pdptIndex = 0;
             pdptIndex < 512 && pdPageIndex < pdPageCount;
             ++pdptIndex, ++pdPageIndex) {
            UINT64 pdPa;
            PUINT64 pd = (PUINT64)HvHalNptPoolTake(state, &pdPa);
            ULONG pdeIndex;

            if (!pd)
                return FALSE;
            pdpt[pdptIndex] = pdPa | HV_HAL_NPT_P | HV_HAL_NPT_RW | HV_HAL_NPT_US;

            for (pdeIndex = 0; pdeIndex < 512; ++pdeIndex) {
                UINT64 gpa = ((UINT64)pdPageIndex * HV_HAL_NPT_1GB) +
                             ((UINT64)pdeIndex * HV_HAL_NPT_2MB);
                pd[pdeIndex] = (gpa & HV_HAL_NPT_ADDR_MASK) |
                               HV_HAL_NPT_P | HV_HAL_NPT_RW | HV_HAL_NPT_US |
                               HV_HAL_NPT_PS |
                               HvHalNptMemoryTypeBits(gpa, ranges);
            }
        }
    }

    return TRUE;
}

PEPT_STATE HvHalNptCreate(VOID)
{
    PPHYSICAL_MEMORY_RANGE ranges;
    UINT64 maxEnd = 0;
    UINT64 maxGpa;
    ULONG pdPages;
    ULONG pdptPages;
    ULONG capacity;
    SIZE_T registryBytes;
    SIZE_T allocationBytes;
    PVOID allocation;
    PHV_HAL_NPT_STATE state;
    PUCHAR cursor;
    ULONG i;

    NT_ASSERT(KeGetCurrentIrql() == PASSIVE_LEVEL);

    ranges = MmGetPhysicalMemoryRanges();
    if (!ranges) {
        InterlockedIncrement64(&g_NptPoolBuildFailures);
        return NULL;
    }

    for (i = 0; ranges[i].NumberOfBytes.QuadPart != 0; ++i) {
        UINT64 base = (UINT64)ranges[i].BaseAddress.QuadPart;
        UINT64 length = (UINT64)ranges[i].NumberOfBytes.QuadPart;
        UINT64 end = (length > ~0ULL - base) ? ~0ULL : base + length;
        if (end > maxEnd)
            maxEnd = end;
    }

    // Fase R1: MMIO alto (BARs de firmware/GPU acima do topo da RAM) precisa
    // estar coberto — um NPF nao-presente em GPA 0xFBFFFE0090 (BAR ~1TiB)
    // derrubou o CPU1 residente (bugcheck 0x48565231). Estende a cobertura
    // ate a largura fisica efetiva da CPU, com cap em HV_HAL_NPT_MAX_GPA.
    // Regioes fora de RAM recebem memtype UC em HvHalNptMemoryTypeBits.
    {
        int cpuInfo[4] = {0};
        UINT32 physBits;
        UINT64 physTop;
        __cpuid(cpuInfo, 0x80000008);
        physBits = (UINT32)cpuInfo[0] & 0xFF;
        if (physBits >= 32 && physBits < 64) {
            physTop = 1ULL << physBits;
            if (physTop > HV_HAL_NPT_MAX_GPA)
                physTop = HV_HAL_NPT_MAX_GPA;
            if (physTop > maxEnd)
                maxEnd = physTop;
        }
    }

    if (maxEnd == 0)
        maxEnd = 4ULL * HV_HAL_NPT_1GB;
    if (maxEnd > HV_HAL_NPT_MAX_GPA)
        maxEnd = HV_HAL_NPT_MAX_GPA;

    maxGpa = (maxEnd + HV_HAL_NPT_1GB - 1ULL) &
             ~(HV_HAL_NPT_1GB - 1ULL);
    pdPages = (ULONG)(maxGpa / HV_HAL_NPT_1GB);
    pdptPages = (ULONG)((maxGpa + HV_HAL_NPT_512GB - 1ULL) /
                        HV_HAL_NPT_512GB);
    capacity = 1UL + pdptPages + pdPages + HV_HAL_NPT_RESERVE_PAGES;
    registryBytes = (SIZE_T)capacity * sizeof(*state->PublicState.Registry);
    allocationBytes = sizeof(*state) + 63ULL + registryBytes + PAGE_SIZE - 1ULL +
                      ((SIZE_T)capacity * PAGE_SIZE);

    allocation = ExAllocatePool2(POOL_FLAG_NON_PAGED, allocationBytes,
                                 HV_HAL_NPT_TAG);
    if (!allocation) {
        ExFreePool(ranges);
        InterlockedIncrement64(&g_NptPoolBuildFailures);
        return NULL;
    }

    RtlZeroMemory(allocation, allocationBytes);
    state = (PHV_HAL_NPT_STATE)(((ULONG_PTR)allocation + 63ULL) &
                                ~((ULONG_PTR)63ULL));
    state->Version = HVLAB_PHASEG_VERSION;
    state->Size = sizeof(*state);
    state->Signature = HV_HAL_NPT_SIGNATURE;
    state->PoolCapacity = capacity;
    state->Allocation = allocation;
    state->AllocationBytes = allocationBytes;
    state->PublicState.Registry = (struct _EPT_PAGE_REC*)(state + 1);
    state->PublicState.RegistryCap = capacity;
    cursor = (PUCHAR)state->PublicState.Registry + registryBytes;
    state->PoolBase = (PUCHAR)(((ULONG_PTR)cursor + PAGE_SIZE - 1ULL) &
                               ~((ULONG_PTR)PAGE_SIZE - 1ULL));

    InterlockedExchangeAdd64(&g_NptPoolCapacityPages, (LONG64)capacity);
    if (!HvHalNptBuildTables(state, ranges, maxGpa) ||
        !HvHalNptValidatePermissions(state)) {
        LONG used = InterlockedCompareExchange(&state->PoolNext, 0, 0);
        if (used > 0) {
            InterlockedExchangeAdd64(&g_NptPoolReleaseCount, used);
            InterlockedExchangeAdd64(&g_NptPoolInUsePages, -used);
        }
        state->Signature = 0;
        ExFreePoolWithTag(allocation, HV_HAL_NPT_TAG);
        ExFreePool(ranges);
        InterlockedIncrement64(&g_NptPoolBuildFailures);
        return NULL;
    }

    ExFreePool(ranges);
    state->Published = 1;
    InterlockedIncrement64(&g_NptPoolActiveInstances);
    InterlockedIncrement64(&g_NptPoolCreatedInstances);
    return &state->PublicState;
}

VOID HvHalNptDestroy(PEPT_STATE publicState)
{
    PHV_HAL_NPT_STATE state;
    PVOID allocation;
    SIZE_T allocationBytes;
    LONG used;

    if (!publicState)
        return;

    state = CONTAINING_RECORD(publicState, HV_HAL_NPT_STATE, PublicState);
    if (state->Signature != HV_HAL_NPT_SIGNATURE) {
        InterlockedIncrement64(&g_NptPoolBuildFailures);
        return;
    }

    used = InterlockedCompareExchange(&state->PoolNext, 0, 0);
    if (used > 0) {
        InterlockedExchangeAdd64(&g_NptPoolReleaseCount, used);
        InterlockedExchangeAdd64(&g_NptPoolInUsePages, -used);
    }
    if (state->Published != 0) {
        InterlockedDecrement64(&g_NptPoolActiveInstances);
        InterlockedIncrement64(&g_NptPoolDestroyedInstances);
    }

    allocation = state->Allocation;
    allocationBytes = state->AllocationBytes;
    state->Signature = 0;
    RtlSecureZeroMemory(allocation, allocationBytes);
    ExFreePoolWithTag(allocation, HV_HAL_NPT_TAG);
}

BOOLEAN HvHalNptPrepareValidationPage(
    PEPT_STATE publicState,
    UINT64 gpa,
    volatile LONG64** pteOut,
    UINT64* entryOut)
{
    PHV_HAL_NPT_STATE state;
    PUINT64 pml4;
    PUINT64 pdpt;
    PUINT64 pd;
    PUINT64 pt;
    UINT64 pml4e;
    UINT64 pdpte;
    UINT64 pde;
    UINT64 ptPa;
    ULONG i;

    if (!publicState || !pteOut || !entryOut)
        return FALSE;
    state = CONTAINING_RECORD(publicState, HV_HAL_NPT_STATE, PublicState);
    if (state->Signature != HV_HAL_NPT_SIGNATURE ||
        gpa >= publicState->MaxGpa)
        return FALSE;

    pml4 = (PUINT64)publicState->Pml4;
    pml4e = pml4[(gpa >> 39) & 0x1FFULL];
    if ((pml4e & HV_HAL_NPT_P) == 0)
        return FALSE;
    pdpt = (PUINT64)HvHalNptLookupPage(state, pml4e);
    if (!pdpt)
        return FALSE;

    pdpte = pdpt[(gpa >> 30) & 0x1FFULL];
    if ((pdpte & HV_HAL_NPT_P) == 0)
        return FALSE;
    pd = (PUINT64)HvHalNptLookupPage(state, pdpte);
    if (!pd)
        return FALSE;

    pde = pd[(gpa >> 21) & 0x1FFULL];
    if ((pde & HV_HAL_NPT_P) == 0)
        return FALSE;

    if ((pde & HV_HAL_NPT_PS) != 0) {
        UINT64 pageBase = pde & 0x000FFFFFFFE00000ULL;
        UINT64 leafFlags = pde & (HV_HAL_NPT_P | HV_HAL_NPT_RW | HV_HAL_NPT_US |
                                  HV_HAL_NPT_PWT | HV_HAL_NPT_PCD |
                                  HV_HAL_NPT_NX);
        pt = (PUINT64)HvHalNptPoolTake(state, &ptPa);
        if (!pt)
            return FALSE;
        for (i = 0; i < 512; ++i)
            pt[i] = (pageBase + ((UINT64)i * PAGE_SIZE)) | leafFlags;

        pd[(gpa >> 21) & 0x1FFULL] = ptPa | HV_HAL_NPT_P | HV_HAL_NPT_RW | HV_HAL_NPT_US;
        InterlockedIncrement64((volatile LONG64*)&publicState->SplitCount);
    } else {
        pt = (PUINT64)HvHalNptLookupPage(state, pde);
        if (!pt)
            return FALSE;
    }

    *pteOut = (volatile LONG64*)&pt[(gpa >> 12) & 0x1FFULL];
    *entryOut = (UINT64)InterlockedCompareExchange64(*pteOut, 0, 0);
    InterlockedIncrement64(&g_NptPermissionChecks);
    if (((*entryOut & (HV_HAL_NPT_P | HV_HAL_NPT_RW | HV_HAL_NPT_US)) !=
            (HV_HAL_NPT_P | HV_HAL_NPT_RW | HV_HAL_NPT_US)) ||
        ((*entryOut & HV_HAL_NPT_PS) != 0) ||
        ((*entryOut & HV_HAL_NPT_ADDR_MASK) != (gpa & HV_HAL_NPT_ADDR_MASK))) {
        InterlockedIncrement64(&g_NptPermissionFailures);
        return FALSE;
    }
    return TRUE;
}

VOID HvHalPhaseFQuery(_Inout_ PHVLAB_PHASEF_REPORT result)
{
    if (!result)
        return;
    result->NptPermissionChecks = (UINT64)InterlockedCompareExchange64(
        &g_NptPermissionChecks, 0, 0);
    result->NptPermissionFailures = (UINT64)InterlockedCompareExchange64(
        &g_NptPermissionFailures, 0, 0);
    result->NptTableValidationRuns = (UINT64)InterlockedCompareExchange64(
        &g_NptTableValidationRuns, 0, 0);
}

VOID HvHalPhaseFReset(VOID)
{
    InterlockedExchange64(&g_NptPermissionChecks, 0);
    InterlockedExchange64(&g_NptPermissionFailures, 0);
    InterlockedExchange64(&g_NptTableValidationRuns, 0);
}

BOOLEAN HvHalPhaseGAlignmentValid(VOID)
{
    return __alignof(HV_HAL_NPT_STATE) == 64 &&
           (sizeof(HV_HAL_NPT_STATE) & 63U) == 0U &&
           (((ULONG_PTR)&g_NptPoolCapacityPages & 63ULL) == 0) &&
           (((ULONG_PTR)&g_NptPoolInUsePages & 63ULL) == 0) &&
           (((ULONG_PTR)&g_NptPoolHighWaterPages & 63ULL) == 0) &&
           (((ULONG_PTR)&g_NptPoolAcquireCount & 63ULL) == 0) &&
           (((ULONG_PTR)&g_NptPoolReleaseCount & 63ULL) == 0) &&
           (((ULONG_PTR)&g_NptPoolBuildFailures & 63ULL) == 0);
}

VOID HvHalNptQueryTelemetry(PHVLAB_NPT_RESULT result)
{
    if (!result)
        return;

    result->PoolCapacityPages = (UINT64)InterlockedCompareExchange64(
        &g_NptPoolCapacityPages, 0, 0);
    result->PoolInUsePages = (UINT64)InterlockedCompareExchange64(
        &g_NptPoolInUsePages, 0, 0);
    result->PoolHighWaterPages = (UINT64)InterlockedCompareExchange64(
        &g_NptPoolHighWaterPages, 0, 0);
    result->PoolAcquireCount = (UINT64)InterlockedCompareExchange64(
        &g_NptPoolAcquireCount, 0, 0);
    result->PoolReleaseCount = (UINT64)InterlockedCompareExchange64(
        &g_NptPoolReleaseCount, 0, 0);
    result->PoolBuildFailures = (UINT64)InterlockedCompareExchange64(
        &g_NptPoolBuildFailures, 0, 0);
    result->PoolActiveInstances = (UINT64)InterlockedCompareExchange64(
        &g_NptPoolActiveInstances, 0, 0);
    result->PoolCreatedInstances = (UINT64)InterlockedCompareExchange64(
        &g_NptPoolCreatedInstances, 0, 0);
    result->PoolDestroyedInstances = (UINT64)InterlockedCompareExchange64(
        &g_NptPoolDestroyedInstances, 0, 0);
    result->PoolOutstandingPages = result->PoolAcquireCount -
                                   result->PoolReleaseCount;
}

NTSTATUS HvHalNptResetTelemetry(VOID)
{
    if (InterlockedCompareExchange64(&g_NptPoolActiveInstances, 0, 0) != 0 ||
        InterlockedCompareExchange64(&g_NptPoolInUsePages, 0, 0) != 0)
        return STATUS_DEVICE_BUSY;

    InterlockedExchange64(&g_NptPoolCapacityPages, 0);
    InterlockedExchange64(&g_NptPoolHighWaterPages, 0);
    InterlockedExchange64(&g_NptPoolAcquireCount, 0);
    InterlockedExchange64(&g_NptPoolReleaseCount, 0);
    InterlockedExchange64(&g_NptPoolBuildFailures, 0);
    InterlockedExchange64(&g_NptPoolCreatedInstances, 0);
    InterlockedExchange64(&g_NptPoolDestroyedInstances, 0);
    return STATUS_SUCCESS;
}

static const UINT64 g_HalAuditBucketUpperBounds[HVLAB_AUDIT_BUCKET_COUNT] = {
    32ULL, 40ULL, 48ULL, 56ULL, 64ULL, 72ULL, 80ULL, 96ULL,
    112ULL, 128ULL, 160ULL, 192ULL, 256ULL, 384ULL, 512ULL, 768ULL,
    1024ULL, 1536ULL, 2048ULL, 3072ULL, 4096ULL, 8192ULL, 16384ULL,
    32768ULL, 65536ULL, 98304ULL, 131072ULL, 163840ULL, 196608ULL,
    262144ULL, 524288ULL, ~0ULL
};

static __forceinline ULONG HvHalAuditBucket(_In_ UINT64 cycles)
{
    ULONG low = 0;
    ULONG high = HVLAB_AUDIT_BUCKET_COUNT - 1U;

    while (low < high) {
        ULONG middle = low + ((high - low) >> 1);
        if (cycles <= g_HalAuditBucketUpperBounds[middle])
            high = middle;
        else
            low = middle + 1U;
    }
    return low;
}

static UINT64 HvHalAuditPercentile(
    _In_reads_(HVLAB_AUDIT_BUCKET_COUNT) const UINT64* buckets,
    _In_ UINT64 samples,
    _In_ UINT32 percentile)
{
    UINT64 target;
    UINT64 cumulative = 0;
    ULONG index;

    if (samples == 0)
        return 0;
    target = ((samples * percentile) + 99ULL) / 100ULL;
    for (index = 0; index < HVLAB_AUDIT_BUCKET_COUNT; ++index) {
        cumulative += buckets[index];
        if (cumulative >= target)
            return g_HalAuditBucketUpperBounds[index];
    }
    return g_HalAuditBucketUpperBounds[HVLAB_AUDIT_BUCKET_COUNT - 1U];
}

VOID HvHalAuditQueryLatency(
    _Out_ PHVLAB_LATENCY_HISTOGRAM histogram,
    _In_ UINT64 tscFrequencyHz)
{
    LONG sequenceBefore;
    LONG sequenceAfter;
    ULONG available;
    ULONG index;

    if (!histogram)
        return;
    RtlZeroMemory(histogram, sizeof(*histogram));
    histogram->Version = HVLAB_AUDIT_VERSION;
    histogram->Size = sizeof(*histogram);
    histogram->Path = HVLAB_AUDIT_PATH_TPM;
    histogram->TscFrequencyHz = tscFrequencyHz;
    for (index = 0; index < HVLAB_AUDIT_BUCKET_COUNT; ++index)
        histogram->BucketUpperBounds[index] = g_HalAuditBucketUpperBounds[index];

    sequenceBefore = InterlockedCompareExchange(&g_TpmLatencySequence, 0, 0);
    available = sequenceBefore > 0 ? (ULONG)sequenceBefore : 0U;
    if (available > HV_HAL_TPM_LATENCY_SAMPLES)
        available = HV_HAL_TPM_LATENCY_SAMPLES;
    histogram->MinimumCycles = ~0ULL;
    for (index = 0; index < available; ++index) {
        UINT64 cycles = (UINT64)InterlockedCompareExchange64(
            &g_TpmLatencySamples[index], 0, 0);
        if (cycles == 0)
            continue;
        if (cycles < histogram->MinimumCycles)
            histogram->MinimumCycles = cycles;
        if (cycles > histogram->MaximumCycles)
            histogram->MaximumCycles = cycles;
        histogram->TotalCycles += cycles;
        ++histogram->SampleCount;
        ++histogram->Buckets[HvHalAuditBucket(cycles)];
    }
    sequenceAfter = InterlockedCompareExchange(&g_TpmLatencySequence, 0, 0);
    if (sequenceAfter != sequenceBefore)
        histogram->Flags |= HVLAB_HISTOGRAM_FLAG_SNAPSHOT_RACED;
    if (histogram->SampleCount == 0) {
        histogram->MinimumCycles = 0;
        histogram->Flags |= HVLAB_HISTOGRAM_FLAG_NO_SAMPLES;
    }
    histogram->P50Cycles = HvHalAuditPercentile(
        histogram->Buckets, histogram->SampleCount, 50U);
    histogram->P95Cycles = HvHalAuditPercentile(
        histogram->Buckets, histogram->SampleCount, 95U);
    histogram->P99Cycles = HvHalAuditPercentile(
        histogram->Buckets, histogram->SampleCount, 99U);
}

static BOOLEAN HvHalAuditAppendMemoryRegion(
    _Inout_ PHVLAB_MEMORY_MAP_REPORT report,
    _In_opt_ const VOID* base,
    _In_ UINT64 size,
    _In_ UINT32 type,
    _In_ UINT32 permissions,
    _In_ UINT64 flags)
{
    PHVLAB_MEMORY_MAP_ENTRY entry;

    if (!report || !base || size == 0 ||
        report->EntryCount >= HVLAB_MEMORY_MAP_MAX_ENTRIES)
        return FALSE;
    entry = &report->Entries[report->EntryCount++];
    RtlZeroMemory(entry, sizeof(*entry));
    entry->Version = HVLAB_AUDIT_VERSION;
    entry->Size = sizeof(*entry);
    entry->Base = (UINT64)(ULONG_PTR)base;
    entry->RegionSize = size;
    entry->Type = type;
    entry->Permissions = permissions;
    entry->Flags = flags;
    if ((((ULONG_PTR)base) & 63ULL) == 0)
        entry->Flags |= HVLAB_MEMORY_ENTRY_FLAG_CACHE_ALIGNED;
    return TRUE;
}

BOOLEAN HvHalAuditAppendMemoryMap(_Inout_ PHVLAB_MEMORY_MAP_REPORT report)
{
    BOOLEAN complete = TRUE;
    PVOID scratch = InterlockedCompareExchangePointer(
        &g_SecureBootScratch, NULL, NULL);
    PVOID tpmMmio = InterlockedCompareExchangePointer(&g_TpmMmio, NULL, NULL);

    complete = HvHalAuditAppendMemoryRegion(
        report, (const VOID*)g_HalBootOriginalEfer,
        sizeof(g_HalBootOriginalEfer), HVLAB_MEMORY_TYPE_HAL_STATE,
        HVLAB_MEMORY_PERMISSION_READ | HVLAB_MEMORY_PERMISSION_WRITE, 0) && complete;
    complete = HvHalAuditAppendMemoryRegion(
        report, (const VOID*)g_SecureBootStatus,
        sizeof(g_SecureBootStatus), HVLAB_MEMORY_TYPE_HAL_STATE,
        HVLAB_MEMORY_PERMISSION_READ | HVLAB_MEMORY_PERMISSION_WRITE, 0) && complete;
    complete = HvHalAuditAppendMemoryRegion(
        report, (const VOID*)&g_TpmTelemetry,
        sizeof(g_TpmTelemetry), HVLAB_MEMORY_TYPE_TELEMETRY,
        HVLAB_MEMORY_PERMISSION_READ | HVLAB_MEMORY_PERMISSION_WRITE, 0) && complete;
    complete = HvHalAuditAppendMemoryRegion(
        report, (const VOID*)g_TpmLatencySamples,
        sizeof(g_TpmLatencySamples), HVLAB_MEMORY_TYPE_TELEMETRY,
        HVLAB_MEMORY_PERMISSION_READ | HVLAB_MEMORY_PERMISSION_WRITE, 0) && complete;
    complete = HvHalAuditAppendMemoryRegion(
        report, (const VOID*)&g_NptPoolCapacityPages,
        sizeof(g_NptPoolCapacityPages), HVLAB_MEMORY_TYPE_TELEMETRY,
        HVLAB_MEMORY_PERMISSION_READ | HVLAB_MEMORY_PERMISSION_WRITE, 0) && complete;
    if (scratch) {
        complete = HvHalAuditAppendMemoryRegion(
            report, scratch, HV_HAL_SECURE_BOOT_SCRATCH_SIZE,
            HVLAB_MEMORY_TYPE_HAL_STATE,
            HVLAB_MEMORY_PERMISSION_READ | HVLAB_MEMORY_PERMISSION_WRITE,
            HVLAB_MEMORY_ENTRY_FLAG_DYNAMIC) && complete;
    }
    if (tpmMmio) {
        complete = HvHalAuditAppendMemoryRegion(
            report, tpmMmio, PAGE_SIZE, HVLAB_MEMORY_TYPE_HAL_STATE,
            HVLAB_MEMORY_PERMISSION_READ | HVLAB_MEMORY_PERMISSION_WRITE,
            HVLAB_MEMORY_ENTRY_FLAG_DYNAMIC) && complete;
    }
    return complete;
}

VOID HvHalAuditIntegrityHash(
    _Out_writes_(HVLAB_AUDIT_INTEGRITY_HASH_SIZE) UINT8* digest,
    _Out_ UINT64* criticalBytes)
{
    UINT8 componentDigests[5][HVLAB_AUDIT_INTEGRITY_HASH_SIZE];
    LONG secureBootSlot;

    if (!digest || !criticalBytes)
        return;
    secureBootSlot = InterlockedCompareExchange(&g_SecureBootActiveSlot, 0, 0);
    if (secureBootSlot < 0 || secureBootSlot > 1)
        secureBootSlot = 0;
    HvSha256Buffer((const UINT8*)g_HalBootOriginalEfer,
                   sizeof(g_HalBootOriginalEfer), componentDigests[0]);
    HvSha256Buffer((const UINT8*)&g_SecureBootStatus[secureBootSlot],
                   sizeof(g_SecureBootStatus[secureBootSlot]), componentDigests[1]);
    HvSha256Buffer((const UINT8*)&g_TpmTelemetry,
                   sizeof(g_TpmTelemetry), componentDigests[2]);
    HvSha256Buffer((const UINT8*)g_TpmLatencySamples,
                   sizeof(g_TpmLatencySamples), componentDigests[3]);
    HvSha256Buffer((const UINT8*)&g_NptPoolCapacityPages,
                   sizeof(g_NptPoolCapacityPages), componentDigests[4]);
    HvSha256Buffer((const UINT8*)componentDigests, sizeof(componentDigests), digest);
    *criticalBytes = sizeof(g_HalBootOriginalEfer) +
                     sizeof(g_SecureBootStatus[secureBootSlot]) +
                     sizeof(g_TpmTelemetry) + sizeof(g_TpmLatencySamples) +
                     sizeof(g_NptPoolCapacityPages);
    RtlSecureZeroMemory(componentDigests, sizeof(componentDigests));
}