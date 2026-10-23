// ============================================================================
// hvctl_phaseC.c — Phase C user-mode validation and control client.
// Uses only the ABI already published by hvlab_ioctl.h.
// ============================================================================
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <wincrypt.h>
#include <winioctl.h>
#include <psapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <intrin.h>
#include <math.h>
#include <tbs.h>
#include <winsock2.h>
#include <iphlpapi.h>
#include "../hvcore/inc/abi/hvlab_ioctl.h"
#include "../macspoof/ms_control.h"

#pragma comment(lib, "Psapi.lib")

static VOID Usage(VOID);

// PROBE-PULL: drena o ring de observacao nested (NESTED_PROBE) via IOCTL pull
// e grava texto em C:\hvstack_v2\logs\probe-dump.txt. Loop ate Count==0.
static int CmdProbeDump(HANDLE device)
{
    static const char* kNames[] = {
        "?", "VMCB12_HDR", "VMCB12_FIELD", "INSTR",
        "MSR_READ", "MSR_WRITE", "CPUID", "VMRUN_SUMMARY", "MARKER"
    };
    // header (32B) + ring inteiro (256*48B)
    static unsigned char buf[sizeof(HVLAB_PROBE_DUMP_RESPONSE) + 256 * sizeof(HVLAB_PROBE_ENTRY)];
    FILE* f = NULL;
    UINT64 total = 0;
    int rounds = 0;

    if (fopen_s(&f, "C:\\hvstack_v2\\logs\\probe-dump.txt", "a") != 0 || !f) {
        fprintf(stderr, "probedump: nao abriu o log de destino\n");
        return 1;
    }

    for (;;) {
        HVLAB_PROBE_DUMP_RESPONSE* res = (HVLAB_PROBE_DUMP_RESPONSE*)buf;
        DWORD bytes = 0;
        UINT32 i;

        if (!DeviceIoControl(device, HVLAB_IOCTL_PROBE_DUMP, NULL, 0,
                             buf, sizeof(buf), &bytes, NULL)) {
            DWORD err = GetLastError();
            fprintf(stderr, "probedump: IOCTL falhou err=%lu%s\n", err,
                    err == 50 ? " (NOT_SUPPORTED: build sem NESTED_PROBE_ENABLE)" : "");
            fclose(f);
            return 1;
        }
        if (bytes < sizeof(HVLAB_PROBE_DUMP_RESPONSE))
            break;

        for (i = 0; i < res->Count; ++i) {
            const HVLAB_PROBE_ENTRY* e =
                (const HVLAB_PROBE_ENTRY*)(buf + sizeof(HVLAB_PROBE_DUMP_RESPONSE)) + i;
            const char* name = (e->Code < 9) ? kNames[e->Code] : "?";
            fprintf(f, "tsc=%llX cpu=%u %-14s A=%016llX B=%016llX C=%016llX D=%016llX\n",
                    e->Tsc, e->Cpu, name, e->A, e->B, e->C, e->D);
        }
        total += res->Count;
        rounds++;
        if (res->Overflow)
            fprintf(f, "; OVERFLOW: produtor passou do consumidor (perda de entradas)\n");
        if (res->Count == 0 || rounds > 64)
            break;
    }

    fclose(f);
    printf("probedump: %llu entradas drenadas em %d rounds -> C:\\hvstack_v2\\logs\\probe-dump.txt\n",
           (unsigned long long)total, rounds);
    return 0;
}

// PROBE-PULL: leitura fisica tardia (ex.: VMCB12 do vgk) em PASSIVE.
// Uso: proberead <gpa-hex> <size> -> C:\hvstack_v2\logs\probe-read.bin
static int CmdProbeRead(HANDLE device, UINT64 gpa, UINT32 size)
{
    static unsigned char buf[sizeof(HVLAB_PROBE_READPHYS_REQUEST) + HVLAB_PROBE_READPHYS_MAX];
    HVLAB_PROBE_READPHYS_REQUEST* req = (HVLAB_PROBE_READPHYS_REQUEST*)buf;
    HVLAB_PROBE_READPHYS_RESPONSE* res = (HVLAB_PROBE_READPHYS_RESPONSE*)buf;
    DWORD bytes = 0;
    FILE* f = NULL;
    UINT32 i;

    if (size == 0 || size > HVLAB_PROBE_READPHYS_MAX) {
        fprintf(stderr, "proberead: size 1..%u\n", HVLAB_PROBE_READPHYS_MAX);
        return 1;
    }
    ZeroMemory(buf, sizeof(buf));
    req->Gpa = gpa;
    req->Size = size;

    if (!DeviceIoControl(device, HVLAB_IOCTL_PROBE_READPHYS,
                         buf, sizeof(HVLAB_PROBE_READPHYS_REQUEST),
                         buf, sizeof(buf), &bytes, NULL)) {
        fprintf(stderr, "proberead: IOCTL falhou err=%lu\n", GetLastError());
        return 1;
    }
    if (bytes < sizeof(HVLAB_PROBE_READPHYS_RESPONSE) || res->Status != 0) {
        fprintf(stderr, "proberead: status kernel=%lu\n", res->Status);
        return 1;
    }
    if (fopen_s(&f, "C:\\hvstack_v2\\logs\\probe-read.bin", "wb") != 0 || !f) {
        fprintf(stderr, "proberead: nao abriu destino\n");
        return 1;
    }
    fwrite(buf + sizeof(HVLAB_PROBE_READPHYS_RESPONSE), 1, res->Size, f);
    fclose(f);

    printf("proberead: %lu bytes de GPA 0x%llX -> probe-read.bin\n  head:",
           res->Size, (unsigned long long)gpa);
    for (i = 0; i < res->Size && i < 32; ++i)
        printf(" %02X", buf[sizeof(HVLAB_PROBE_READPHYS_RESPONSE) + i]);
    printf("\n");
    return 0;
}

// DiskSpoof CDO interface (kept self-contained; matches diskspoof.c).
#define DS_WIN32_NAME          L"\\\\.\\DiskSpoofCtl"
#define DS_IOCTL_SET_SERIAL    CTL_CODE(FILE_DEVICE_UNKNOWN, 0x904, METHOD_BUFFERED, FILE_WRITE_DATA)
#define DS_IOCTL_ENABLE        CTL_CODE(FILE_DEVICE_UNKNOWN, 0x901, METHOD_BUFFERED, FILE_WRITE_DATA)
#define DS_IOCTL_DISABLE       CTL_CODE(FILE_DEVICE_UNKNOWN, 0x902, METHOD_BUFFERED, FILE_WRITE_DATA)
#define DS_IOCTL_STATUS        CTL_CODE(FILE_DEVICE_UNKNOWN, 0x903, METHOD_BUFFERED, FILE_READ_DATA)
#define DS_MAX_SERIAL_LEN      32

#pragma pack(push, 1)
typedef struct _DS_STATUS_OUTPUT {
    UINT32  VirtualizedCpus;
    UINT8   SpoofEnabled;
    UINT64  ExitCounts[64];
    UINT64  EptSwaps;
    UINT64  TscReads;
    UINT64  PatchCount[4];
    UINT64  NvmeArmFailures;
    UINT64  AddDeviceCalls;
    UINT64  AddDeviceOk;
    UINT64  AddDeviceFail;
    UINT32  LastAddDeviceStatus;
    UINT32  LastProfileValidateFail;
    UINT32  ProfileStructSize;
} DS_STATUS_OUTPUT, *PDS_STATUS_OUTPUT;
#pragma pack(pop)

#define HVLAB_PHASEC_DOS_PATH HVLAB_DOS_PATH
#define FIRMWARE_PROVIDER_RSMB 0x52534D42UL
#define HVLAB_SFW_TABLE_INFORMATION_CLASS 76
#define HVLAB_SFW_TABLE_GET 1
#define IDENTITY_SAMPLES 1000U
#ifndef NT_SUCCESS
#define NT_SUCCESS(Status) (((NTSTATUS)(Status)) >= 0)
#endif
#define CONCURRENCY_ITERATIONS 1000U

typedef NTSTATUS (NTAPI *PFN_NT_QUERY_SYSTEM_INFORMATION)(
    ULONG SystemInformationClass,
    PVOID SystemInformation,
    ULONG SystemInformationLength,
    PULONG ReturnLength);

typedef struct _HVLAB_SFW_TABLE_INFORMATION {
    ULONG ProviderSignature;
    ULONG Action;
    ULONG TableID;
    ULONG TableBufferLength;
    // UCHAR TableBuffer[ANYSIZE_ARRAY];
} HVLAB_SFW_TABLE_INFORMATION, *PHVLAB_SFW_TABLE_INFORMATION;

C_ASSERT(sizeof(HV_TACTICAL_INJECT_ANOMALY) == 20);
C_ASSERT(sizeof(HV_TACTICAL_INJECT_ANOMALY_RESULT) == 72);
C_ASSERT(sizeof(HV_TACTICAL_RESET_REQUEST) == 16);
C_ASSERT(sizeof(HV_TACTICAL_RESET_RESULT) == 56);
C_ASSERT(sizeof(HVLAB_CPUID_BATCH_REQUEST) == 520);
C_ASSERT(sizeof(HVLAB_CPUID_RESULT) == 32);
C_ASSERT(sizeof(HVLAB_CPUID_BATCH_RESULT) == 2056);
C_ASSERT(sizeof(HVLAB_SMBIOS_RESULT) == 32);
C_ASSERT(sizeof(HVLAB_PCI_RESULT) == 32);
C_ASSERT(sizeof(HVLAB_EDID_RESULT) == 32);
C_ASSERT(sizeof(HVLAB_MAC_STATUS) == 20);
C_ASSERT(sizeof(HVLAB_DISK_SPOOF_STATUS) == 48);
C_ASSERT(sizeof(HVLAB_MSR_TSC_REQUEST) == HVLAB_MSR_TSC_REQUEST_SIZE);
C_ASSERT(sizeof(HVLAB_MSR_TSC_RESULT) == HVLAB_MSR_TSC_RESULT_SIZE);
C_ASSERT(sizeof(HVLAB_NPT_REQUEST) == HVLAB_NPT_REQUEST_SIZE);
C_ASSERT(sizeof(HVLAB_NPT_RESULT) == HVLAB_NPT_RESULT_SIZE);
C_ASSERT(__alignof(HVLAB_NPT_REQUEST) == 64);
C_ASSERT(__alignof(HVLAB_NPT_RESULT) == 64);
C_ASSERT(sizeof(HVLAB_PHASEF_REQUEST) == HVLAB_PHASEF_REQUEST_SIZE);
C_ASSERT(sizeof(HVLAB_PHASEF_EVENT) == HVLAB_PHASEF_EVENT_SIZE);
C_ASSERT(sizeof(HVLAB_PHASEF_REPORT) == HVLAB_PHASEF_REPORT_SIZE);
C_ASSERT(sizeof(HVLAB_PHASEF_LOG_RESULT) == HVLAB_PHASEF_LOG_RESULT_SIZE);
C_ASSERT(sizeof(HVLAB_PHASEG_REQUEST) == HVLAB_PHASEG_REQUEST_SIZE);
C_ASSERT(sizeof(HVLAB_PHASEG_PATH_RESULT) == HVLAB_PHASEG_PATH_RESULT_SIZE);
C_ASSERT(sizeof(HVLAB_PHASEG_LOCK_RESULT) == HVLAB_PHASEG_LOCK_RESULT_SIZE);
C_ASSERT(sizeof(HVLAB_PHASEG_RESULT) == HVLAB_PHASEG_RESULT_SIZE);
C_ASSERT(sizeof(HVLAB_BOOT_STATUS) == HVLAB_BOOT_STATUS_SIZE);
C_ASSERT(__alignof(HVLAB_BOOT_STATUS) == 64);
C_ASSERT(sizeof(HVLAB_TPM_REQUEST) == HVLAB_TPM_REQUEST_SIZE);
C_ASSERT(sizeof(HVLAB_TPM_PCR_VALUE) == HVLAB_TPM_PCR_VALUE_SIZE);
C_ASSERT(sizeof(HVLAB_TPM_EXTEND_LOG_ENTRY) == HVLAB_TPM_EXTEND_LOG_ENTRY_SIZE);
C_ASSERT(sizeof(HVLAB_TPM_TELEMETRY) == HVLAB_TPM_TELEMETRY_SIZE);
C_ASSERT(__alignof(HVLAB_TPM_TELEMETRY) == 64);
C_ASSERT(sizeof(HVLAB_STATE_HEADER) == HVLAB_STATE_HEADER_SIZE);
C_ASSERT(sizeof(HVLAB_STATE_REQUEST) == HVLAB_STATE_REQUEST_SIZE);
C_ASSERT(sizeof(HVLAB_STATE_PROFILE) == HVLAB_STATE_PROFILE_SIZE);
C_ASSERT(sizeof(HVLAB_STATE_RESULT) == HVLAB_STATE_RESULT_SIZE);
C_ASSERT(__alignof(HVLAB_STATE_HEADER) == 64);
C_ASSERT(__alignof(HVLAB_STATE_REQUEST) == 64);
C_ASSERT(__alignof(HVLAB_STATE_PROFILE) == 64);
C_ASSERT(__alignof(HVLAB_STATE_RESULT) == 64);
C_ASSERT(sizeof(HVLAB_SECURE_BOOT_REQUEST) == HVLAB_SECURE_BOOT_REQUEST_SIZE);
C_ASSERT(sizeof(HVLAB_SECURE_BOOT_STATUS) == HVLAB_SECURE_BOOT_STATUS_SIZE);
C_ASSERT(sizeof(HVLAB_FIRMWARE_PCR_STATE) == HVLAB_FIRMWARE_PCR_STATE_SIZE);
C_ASSERT(__alignof(HVLAB_SECURE_BOOT_REQUEST) == 64);
C_ASSERT(__alignof(HVLAB_SECURE_BOOT_STATUS) == 64);
C_ASSERT(__alignof(HVLAB_FIRMWARE_PCR_STATE) == 64);
C_ASSERT(sizeof(HVLAB_WATCH_REQUEST) == 24);
C_ASSERT(sizeof(HVLAB_WATCH_RESULT) == 48);
C_ASSERT(sizeof(HVLAB_WATCH_ENTRY) == 48);
C_ASSERT(sizeof(HVLAB_WATCH_SNAPSHOT) == 3120);
C_ASSERT(sizeof(HVLAB_WATCH_RESOLVE_REQUEST) == 24);
C_ASSERT(sizeof(HVLAB_WATCH_RESOLVE_RESULT) == 96);

typedef struct _LATENCY_SUMMARY {
    double MinimumUs;
    double P50Us;
    double P99Us;
    double MaximumUs;
    double MeanUs;
    double JitterUs;
} LATENCY_SUMMARY;

typedef struct _TSC_LATENCY_SUMMARY {
    UINT64 MinimumCycles;
    UINT64 P50Cycles;
    UINT64 P99Cycles;
    UINT64 MaximumCycles;
} TSC_LATENCY_SUMMARY;

typedef struct _CONCURRENCY_CONTEXT {
    UINT32 Index;
    UINT32 Iterations;
    UINT32 Failures;
} CONCURRENCY_CONTEXT;

__declspec(align(64)) static volatile LONG64 g_ConcurrencyBootTimestamp;

static int CompareDouble(const void* left, const void* right)
{
    double a = *(const double*)left;
    double b = *(const double*)right;
    return (a > b) - (a < b);
}

static HANDLE OpenDevice(VOID)
{
    HANDLE device = CreateFileW(HVLAB_PHASEC_DOS_PATH,
                                GENERIC_READ | GENERIC_WRITE,
                                FILE_SHARE_READ | FILE_SHARE_WRITE,
                                NULL, OPEN_EXISTING, 0, NULL);
    if (device != INVALID_HANDLE_VALUE)
        return device;

    // Fallback: canal stealth (INTERCEPT_COMM). Driver mapeado via KDU nao
    // tem \\.\HvCoreR15; o modulo hooka IRP_MJ_DEVICE_CONTROL de \Device\Null.
    // \\.\NUL abre SEMPRE — validar com IOCTL_STATUS (Version==3 e tamanho
    // exato; o Null real completaria com Information=0).
    device = CreateFileW(L"\\\\.\\NUL",
                         GENERIC_READ | GENERIC_WRITE,
                         FILE_SHARE_READ | FILE_SHARE_WRITE,
                         NULL, OPEN_EXISTING, 0, NULL);
    if (device == INVALID_HANDLE_VALUE) {
        fprintf(stderr, "OpenDevice failed: %lu\n", GetLastError());
        return device;
    }
    {
        HVLAB_STATUS probe;
        DWORD bytes = 0;
        ZeroMemory(&probe, sizeof(probe));
        if (DeviceIoControl(device, HVLAB_IOCTL_STATUS, NULL, 0,
                            &probe, sizeof(probe), &bytes, NULL) &&
            bytes == sizeof(probe) && probe.Version == 3 && probe.DriverLoaded == 1) {
            fprintf(stderr, "[canal stealth via \\\\.\\NUL]\n");
            return device;
        }
    }
    CloseHandle(device);
    fprintf(stderr, "OpenDevice: canal stealth nao respondeu (hook ausente?)\n");
    return INVALID_HANDLE_VALUE;
}

static BOOL QueryStatus(HANDLE device, HVLAB_STATUS* status)
{
    DWORD bytes = 0;
    ZeroMemory(status, sizeof(*status));
    if (!DeviceIoControl(device, HVLAB_IOCTL_STATUS, NULL, 0,
                         status, sizeof(*status), &bytes, NULL)) {
        fprintf(stderr, "IOCTL_STATUS failed: %lu\n", GetLastError());
        return FALSE;
    }
    if (bytes != sizeof(*status)) {
        fprintf(stderr, "IOCTL_STATUS size mismatch: got %lu expected %zu\n",
                bytes, sizeof(*status));
        return FALSE;
    }
    return TRUE;
}

static BOOL QueryBootStatus(
    HANDLE device,
    DWORD controlCode,
    HVLAB_BOOT_STATUS* bootStatus)
{
    DWORD bytes = 0;

    ZeroMemory(bootStatus, sizeof(*bootStatus));
    if (!DeviceIoControl(device, controlCode, NULL, 0,
                         bootStatus, sizeof(*bootStatus), &bytes, NULL)) {
        fprintf(stderr, "boot status control failed: code=0x%08lX error=%lu\n",
                controlCode, GetLastError());
        return FALSE;
    }
    if (bytes != sizeof(*bootStatus) ||
        bootStatus->Version != HVLAB_BOOT_VERSION ||
        bootStatus->Size != sizeof(*bootStatus)) {
        fprintf(stderr,
                "boot status contract mismatch: bytes=%lu version=%u size=%u\n",
                bytes, bootStatus->Version, bootStatus->Size);
        return FALSE;
    }
    return TRUE;
}

static int CmdBootStatus(HANDLE device, DWORD controlCode)
{
    __declspec(align(64)) HVLAB_BOOT_STATUS bootStatus;
    BOOL ready;

    if (!QueryBootStatus(device, controlCode, &bootStatus))
        return 1;

    ready = bootStatus.Initialized && bootStatus.SVMEnabled &&
            bootStatus.NPTEnabled && bootStatus.NPTPoolReady &&
            bootStatus.FirstBootTimestamp != 0;
    printf("boot status: %s (version=%u size=%u initialized=%u "
           "svm_enabled=%u npt_enabled=%u npt_pool_ready=%u "
           "first_boot_timestamp=%llu)\n",
           ready ? "PASS" : "FAIL", bootStatus.Version, bootStatus.Size,
           (UINT32)bootStatus.Initialized, (UINT32)bootStatus.SVMEnabled,
           (UINT32)bootStatus.NPTEnabled, (UINT32)bootStatus.NPTPoolReady,
           (unsigned long long)bootStatus.FirstBootTimestamp);
    return ready ? 0 : 1;
}

static BOOL QueryCpuid(HANDLE device, UINT32 leaf, UINT32 subleaf,
                       HVLAB_CPUID_RESULT* result)
{
    DWORD bytes = 0;
    ZeroMemory(result, sizeof(*result));
    result->Leaf = leaf;
    result->Subleaf = subleaf;
    if (!DeviceIoControl(device, HVLAB_IOCTL_CPUID,
                         result, sizeof(*result), result, sizeof(*result),
                         &bytes, NULL)) {
        return FALSE;
    }
    return bytes == sizeof(*result);
}

static BOOL QueryCpuidBatch(HANDLE device, UINT32 count)
{
    HVLAB_CPUID_BATCH_REQUEST request;
    HVLAB_CPUID_BATCH_RESULT result;
    DWORD bytes = 0;

    if (count == 0 || count > HVLAB_CPUID_BATCH_MAX)
        return FALSE;
    ZeroMemory(&request, sizeof(request));
    ZeroMemory(&result, sizeof(result));
    request.Version = HVLAB_CPUID_BATCH_VERSION;
    request.Count = count;
    for (UINT32 i = 0; i < count; ++i) {
        request.Requests[i].Leaf = 1U;
        request.Requests[i].Subleaf = 0;
    }
    if (!DeviceIoControl(device, IOCTL_HV_CPUID_BATCH,
                         &request, sizeof(request), &result, sizeof(result),
                         &bytes, NULL)) {
        return FALSE;
    }
    if (bytes != sizeof(result) || result.Version != HVLAB_CPUID_BATCH_VERSION ||
        result.Count != count) {
        return FALSE;
    }
    for (UINT32 i = 0; i < count; ++i) {
        if (result.Results[i].Leaf != 1U || result.Results[i].Subleaf != 0)
            return FALSE;
    }
    return TRUE;
}

static BOOL GetIdentityProfile(HANDLE device, HVLAB_IDENTITY_PROFILE* profile)
{
    DWORD bytes = 0;
    ZeroMemory(profile, sizeof(*profile));
    if (!DeviceIoControl(device, HVLAB_IOCTL_GET_IDENTITY_PROFILE,
                         NULL, 0, profile, sizeof(*profile), &bytes, NULL)) {
        fprintf(stderr, "GET_IDENTITY_PROFILE failed: %lu\n", GetLastError());
        return FALSE;
    }
    return bytes == sizeof(*profile) &&
           profile->Version == HVLAB_IDENTITY_PROFILE_VERSION &&
           profile->Size == sizeof(*profile);
}

static BOOL SelectIdentityProfile(HANDLE device,
                                  const HVLAB_IDENTITY_PROFILE* profile)
{
    HVLAB_IDENTITY_PROFILE_RESULT result;
    DWORD bytes = 0;
    ZeroMemory(&result, sizeof(result));
    if (!DeviceIoControl(device, HVLAB_IOCTL_SELECT_IDENTITY_PROFILE,
                         (LPVOID)profile, sizeof(*profile),
                         &result, sizeof(result), &bytes, NULL)) {
        fprintf(stderr, "SELECT_IDENTITY_PROFILE failed: %lu\n", GetLastError());
        return FALSE;
    }
    return bytes == sizeof(result) && result.Status == 0 &&
           result.Version == HVLAB_IDENTITY_PROFILE_VERSION &&
           result.ActiveGeneration == profile->Generation;
}

static BOOL QueryIdentityValue(HANDLE device, DWORD code, UINT64 nativeValue,
                               HVLAB_SMBIOS_RESULT* result)
{
    DWORD bytes = 0;
    ZeroMemory(result, sizeof(*result));
    result->NativeValue = nativeValue;
    if (!DeviceIoControl(device, code, result, sizeof(*result),
                         result, sizeof(*result), &bytes, NULL)) {
        return FALSE;
    }
    return bytes == sizeof(*result);
}

static BOOL QueryTestSupport(HANDLE device, BOOL verbose)
{
    UINT32 supported = 0;
    DWORD bytes = 0;
    if (!DeviceIoControl(device, HVLAB_IOCTL_TEST_SUPPORT, NULL, 0,
                         &supported, sizeof(supported), &bytes, NULL)) {
        if (verbose)
            fprintf(stderr, "IOCTL_TEST_SUPPORT failed: %lu\n", GetLastError());
        return FALSE;
    }
    if (verbose)
        printf("IsSupported=%s\n", supported ? "True" : "False");
    return bytes == sizeof(supported) && supported != 0;
}

static const char* TacticalStateName(UINT32 state)
{
    static const char* names[] = { "DORMANT", "WARMING", "ARMED" };
    return state < ARRAYSIZE(names) ? names[state] : "INVALID";
}

static BOOL ParseUint64Argument(const char* text, UINT64* value)
{
    char* end = NULL;
    unsigned __int64 parsed;

    if (text == NULL || value == NULL || text[0] == '\0' || text[0] == '-')
        return FALSE;
    parsed = _strtoui64(text, &end, 0);
    if (end == text || *end != '\0')
        return FALSE;
    *value = (UINT64)parsed;
    return TRUE;
}

static BOOL TacticalInjectRaw(HANDLE device, UINT32 anomalyType, UINT64 value,
                              HV_TACTICAL_INJECT_ANOMALY_RESULT* result)
{
    HV_TACTICAL_INJECT_ANOMALY request;
    DWORD bytes = 0;

    if (result == NULL || anomalyType >= HV_TACTICAL_ANOMALY_TYPE_COUNT)
        return FALSE;
    ZeroMemory(&request, sizeof(request));
    ZeroMemory(result, sizeof(*result));
    request.Magic = HV_TACTICAL_MAGIC;
    request.Version = HV_TACTICAL_VERSION;
    request.AnomalyType = anomalyType;
    request.Value = value;

    if (!DeviceIoControl(device, IOCTL_HV_TACTICAL_INJECT_ANOMALY,
                         &request, sizeof(request), result, sizeof(*result),
                         &bytes, NULL)) {
        return FALSE;
    }
    return bytes == sizeof(*result) && result->Magic == HV_TACTICAL_MAGIC &&
           result->Version == HV_TACTICAL_VERSION && result->Status == 0 &&
           result->AnomalyType == anomalyType && result->Value == value;
}

static int CmdTacticalInjectAnomaly(HANDLE device, const char* typeText,
                                    const char* valueText)
{
    HV_TACTICAL_INJECT_ANOMALY_RESULT result;
    UINT64 parsedType;
    UINT64 value;

    if (!ParseUint64Argument(typeText, &parsedType) ||
        parsedType >= HV_TACTICAL_ANOMALY_TYPE_COUNT ||
        !ParseUint64Argument(valueText, &value)) {
        fprintf(stderr, "inject_anomaly: type must be 0..2 and value must be UINT64\n");
        return 1;
    }

    if (!TacticalInjectRaw(device, (UINT32)parsedType, value, &result)) {
        fprintf(stderr, "IOCTL_HV_TACTICAL_INJECT_ANOMALY failed: %lu\n",
                GetLastError());
        return 1;
    }

    printf("tactical inject_anomaly: SUCCESS type=%u value=%llu\n",
           result.AnomalyType, (unsigned long long)result.Value);
    printf("FSM: %s -> %s -> %s (transitions=%u)\n",
           TacticalStateName(result.InitialState),
           TacticalStateName(result.IntermediateState),
           TacticalStateName(result.FinalState), result.TransitionCount);
    printf("AnomalyCounters: EPT_VIOLATION=%llu MSR_ACCESS=%llu "
           "CPUID_ENUM=%llu Total=%llu\n",
           (unsigned long long)result.EptViolationCount,
           (unsigned long long)result.MsrAccessCount,
           (unsigned long long)result.CpuidEnumCount,
           (unsigned long long)result.TotalAnomalyCount);
    return 0;
}

static int CmdTacticalReset(HANDLE device, BOOL verbose)
{
    HV_TACTICAL_RESET_REQUEST request;
    HV_TACTICAL_RESET_RESULT result;
    DWORD bytes = 0;

    ZeroMemory(&request, sizeof(request));
    ZeroMemory(&result, sizeof(result));
    request.Magic = HV_TACTICAL_MAGIC;
    request.Version = HV_TACTICAL_VERSION;

    if (!DeviceIoControl(device, IOCTL_HV_TACTICAL_RESET,
                         &request, sizeof(request), &result, sizeof(result),
                         &bytes, NULL)) {
        if (verbose)
            fprintf(stderr, "IOCTL_HV_TACTICAL_RESET failed: %lu\n", GetLastError());
        return 1;
    }
    if (bytes != sizeof(result) || result.Magic != HV_TACTICAL_MAGIC ||
        result.Version != HV_TACTICAL_VERSION || result.Status != 0 ||
        result.FinalState != HV_TACTICAL_FSM_DORMANT ||
        result.TransitionCount != 0 || result.EptViolationCount != 0 ||
        result.MsrAccessCount != 0 || result.CpuidEnumCount != 0 ||
        result.TotalAnomalyCount != 0) {
        if (verbose)
            fprintf(stderr, "tactical reset: invalid result\n");
        return 1;
    }
    if (verbose) {
        printf("tactical reset: SUCCESS FSM=%s->%s transitions=%u counters=0\n",
               TacticalStateName(result.PreviousState),
               TacticalStateName(result.FinalState), result.TransitionCount);
    }
    return 0;
}

static VOID PrintStatus(const HVLAB_STATUS* status)
{
    static const char* vendorNames[] = { "Unknown", "Intel", "AMD" };
    static const char* backendNames[] = { "None", "VMX", "SVM" };
    UINT32 vendor = status->VirtualizationVendor;
    UINT32 backend = status->Backend;

    printf("Version=%u DriverLoaded=%u CPUs=%u/%u\n",
           status->Version, status->DriverLoaded,
           status->ActiveProcessorCount, status->ProcessorCount);
    printf("Vendor=%s Virtualization=%u NestedPaging=%u Backend=%s\n",
           vendor < ARRAYSIZE(vendorNames) ? vendorNames[vendor] : "Invalid",
           status->VirtualizationSupported,
           status->NestedPagingSupported,
           backend < ARRAYSIZE(backendNames) ? backendNames[backend] : "Invalid");
    printf("TelemetryVersion=%u TscFrequencyHz=%llu\n",
           status->TelemetryVersion,
           (unsigned long long)status->TscFrequencyHz);
    printf("VmEntryCount=%llu VmExitCount=%llu EjectCount=%llu\n",
           (unsigned long long)status->VmEntryCount,
           (unsigned long long)status->VmExitCount,
           (unsigned long long)status->EjectCount);
    printf("HvStartLatencyCycles=%llu HvStopLatencyCycles=%llu\n",
           (unsigned long long)status->HvStartLatencyCycles,
           (unsigned long long)status->HvStopLatencyCycles);
    printf("VmExitLatencyMin=%llu VmExitLatencyMax=%llu VmExitLatencySum=%llu\n",
           (unsigned long long)status->VmExitLatencyMinCycles,
           (unsigned long long)status->VmExitLatencyMaxCycles,
           (unsigned long long)status->VmExitLatencySumCycles);
    printf("TacticalVersion=%u FSM=%s->%s->%s transitions=%u\n",
           status->TacticalVersion,
           TacticalStateName(status->TacticalInitialState),
           TacticalStateName(status->TacticalIntermediateState),
           TacticalStateName(status->TacticalFsmState),
           status->TacticalTransitionCount);
    printf("AnomalyCounters: EPT_VIOLATION=%llu MSR_ACCESS=%llu "
           "CPUID_ENUM=%llu Total=%llu\n",
           (unsigned long long)status->TacticalEptViolationCount,
           (unsigned long long)status->TacticalMsrAccessCount,
           (unsigned long long)status->TacticalCpuidEnumCount,
           (unsigned long long)status->TacticalTotalAnomalyCount);
    printf("SMBIOS firmware-table object=%016llX patched=%u patchStatus=%08X\n",
           (unsigned long long)status->SmbiosFirmwareTableObject,
           status->SmbiosFirmwareTablePatched,
           status->SmbiosFirmwareTablePatchStatus);
    printf("SMBIOS lengths: original=%u shadow=%u bufsize=%u\n",
           status->SmbiosFirmwareTableOriginalLength,
           status->SmbiosFirmwareTableShadowLength,
           status->SmbiosFirmwareTableBufferSize);
    printf("SMBIOS hook: installed=%u calls=%u target=%016llX prologue=",
           status->SmbiosHookInstalled,
           status->SmbiosHookCallCount,
           (unsigned long long)status->SmbiosHookTarget);
    for (int _i = 0; _i < 16; _i++) printf("%02X", (unsigned char)status->SmbiosHookPrologue[_i]);
    printf("\n");
    printf("SMBIOS scan: status=%08X base=%016llX size=%08X matches=%u sigHits=%u firstCandidate=%016llX\n",
           status->SmbiosFirmwareTableScanStatus,
           (unsigned long long)status->SmbiosFirmwareTableScanModuleBase,
           status->SmbiosFirmwareTableScanModuleSize,
           status->SmbiosFirmwareTableScanGuidMatches,
           status->SmbiosFirmwareTableScanSignatureHits,
           (unsigned long long)status->SmbiosFirmwareTableScanFirstCandidate);
    printf("SMBIOS scan: queryStatus=%08X moduleCount=%u\n",
           status->SmbiosFirmwareTableScanQueryStatus,
           status->SmbiosFirmwareTableScanModuleCount);
    printf("SMBIOS rdata base=%p size=0x%X guidOffset=0x%X\n",
           (void*)(UINT_PTR)status->SmbiosFirmwareTableScanRdataBase,
           status->SmbiosFirmwareTableScanRdataSize,
           status->SmbiosFirmwareTableScanGuidRdataOffset);
    printf("SMBIOS data base=%p size=0x%X\n",
           (void*)(UINT_PTR)status->SmbiosFirmwareTableScanDataBase,
           status->SmbiosFirmwareTableScanDataSize);
    printf("SMBIOS object snapshot=");
    for (int _i = 0; _i < 64; _i++) printf("%02X", (unsigned char)status->SmbiosFirmwareTableScanObjectSnapshot[_i]);
    printf("\nSMBIOS rdata first32=");
    for (int _i = 0; _i < 32; _i++) printf("%02X", (unsigned char)status->SmbiosFirmwareTableScanFirstName[_i]);
    printf("\nSMBIOS rdata guid32 =");
    for (int _i = 0; _i < 32; _i++) printf("%02X", (unsigned char)status->SmbiosFirmwareTableScanFoundName[_i]);
    printf("\n");

    for (UINT32 cpu = 0; cpu < HVLAB_PHASEC_MAX_CPUS; ++cpu) {
        if (status->PerCpuVmEntryCount[cpu] != 0 ||
            status->PerCpuVmExitCount[cpu] != 0) {
            printf("CPU%u entries=%llu exits=%llu min=%llu max=%llu sum=%llu last=0x%llX fl=%u b=%llu e=%llu\n",
                   cpu,
                   (unsigned long long)status->PerCpuVmEntryCount[cpu],
                   (unsigned long long)status->PerCpuVmExitCount[cpu],
                   (unsigned long long)status->PerCpuVmExitMinCycles[cpu],
                   (unsigned long long)status->PerCpuVmExitMaxCycles[cpu],
                   (unsigned long long)status->PerCpuVmExitSumCycles[cpu],
                   (unsigned long long)status->PerCpuLastExitCode[cpu],
                   status->PerCpuExitInFlight[cpu],
                   (unsigned long long)status->PerCpuLastExitBeginTsc[cpu],
                   (unsigned long long)status->PerCpuLastExitEndTsc[cpu]);
            printf("  rip=%llx rflags=%llx info1=%llx info2=%llx pfpend=%llu\n",
                   (unsigned long long)status->PerCpuLastGuestRip[cpu],
                   (unsigned long long)status->PerCpuLastGuestRflags[cpu],
                   (unsigned long long)status->PerCpuLastExitInfo1[cpu],
                   (unsigned long long)status->PerCpuLastExitInfo2[cpu],
                   (unsigned long long)status->PerCpuPfPendingEventCount[cpu]);
        }
    }

    // R3 write-watch: resumo + ultimos escritores (ring circular bruto).
    {
        const HVLAB_WATCH_SNAPSHOT* w = &status->Watch;
        printf("Watch: armed=%s gpa=%016llX hits=%llu rearms=%llu ring_total=%llu overflow=%u\n",
               w->ArmedGpa ? "yes" : "no",
               (unsigned long long)w->ArmedGpa,
               (unsigned long long)w->HitCount,
               (unsigned long long)w->RearmCount,
               (unsigned long long)w->RingTotal,
               w->Overflow);
        UINT64 total = w->RingTotal < HVLAB_WATCH_RING_CAPACITY ?
                       w->RingTotal : HVLAB_WATCH_RING_CAPACITY;
        if (total != 0) {
            // ultimos 'total' eventos em ordem cronologica
            UINT32 base = w->WriteIndex;   // proximo a sobrescrever
            for (UINT64 k = total; k > 0; --k) {
                UINT32 idx = (UINT32)((base + HVLAB_WATCH_RING_CAPACITY - k) &
                                      (HVLAB_WATCH_RING_CAPACITY - 1));
                const HVLAB_WATCH_ENTRY* e = &w->Ring[idx];
                printf("  [%02u] gpa=%016llX rip=%016llX cr3=%016llX err=%llX tsc=%016llX cpu=%u fl=%u\n",
                       idx,
                       (unsigned long long)e->Gpa,
                       (unsigned long long)e->GuestRip,
                       (unsigned long long)e->GuestCr3,
                       (unsigned long long)e->ErrorCode,
                       (unsigned long long)e->Tsc,
                       e->CpuIndex,
                       e->Flags);
            }
        }
    }
}

static BOOL PhaseFControl(HANDLE d, UINT32 op, UINT64 gen, UINT32 profile,
                          UINT32 log, UINT32 window, UINT32 repeat,
                          UINT32 rate, HVLAB_PHASEF_REPORT* result)
{
    HVLAB_PHASEF_REQUEST q;
    DWORD bytes = 0;
    ZeroMemory(&q, sizeof(q));
    ZeroMemory(result, sizeof(*result));
    q.Version = HVLAB_PHASEF_VERSION;
    q.Size = sizeof(q);
    q.Operation = op;
    q.ConfigGeneration = gen;
    q.Profile = profile;
    q.LogLevel = log;
    q.AnomalyWindowUs = window;
    q.RepeatThreshold = repeat;
    q.RateThreshold = rate;
    if (!DeviceIoControl(d, IOCTL_HV_PHASEF_CONTROL, &q, sizeof(q),
                         result, sizeof(*result), &bytes, NULL)) {
        fprintf(stderr, "IOCTL_HV_PHASEF_CONTROL failed: %lu\n", GetLastError());
        return FALSE;
    }
    return bytes == sizeof(*result) && result->Version == HVLAB_PHASEF_VERSION &&
           result->Size == sizeof(*result);
}

static VOID PrintPhaseFReport(const HVLAB_PHASEF_REPORT* r)
{
    printf("phasef health=%u status=%08X validation=%08X generation=%llu profile=%u log=%u\n",
           r->HealthState, (UINT32)r->Status, r->ValidationMask,
           (unsigned long long)r->ConfigGeneration, r->Profile, r->LogLevel);
    printf("npt permissions checks=%llu failures=%llu runs=%llu access R/W/X=%llu/%llu/%llu\n",
           (unsigned long long)r->NptPermissionChecks,
           (unsigned long long)r->NptPermissionFailures,
           (unsigned long long)r->NptTableValidationRuns,
           (unsigned long long)r->NpfReadCount,
           (unsigned long long)r->NpfWriteCount,
           (unsigned long long)r->NpfExecuteCount);
    printf("patterns sequential=%llu repeated=%llu rate=%llu total=%llu events=%llu dropped=%llu\n",
           (unsigned long long)r->SequentialAccessCount,
           (unsigned long long)r->RepeatedAccessCount,
           (unsigned long long)r->RateAnomalyCount,
           (unsigned long long)r->TotalAnomalyCount,
           (unsigned long long)r->StructuredEventsWritten,
           (unsigned long long)r->StructuredEventsDropped);
    printf("sync generation=%llu ack=%016llX failures=%llu teardown=%llu/%llu/%llu\n",
           (unsigned long long)r->BarrierGeneration,
           (unsigned long long)r->BarrierAckMask,
           (unsigned long long)r->BarrierFailureCount,
           (unsigned long long)r->TeardownAttemptCount,
           (unsigned long long)r->TeardownSuccessCount,
           (unsigned long long)r->TeardownFailureCount);
}

static BOOL PrintPhaseFEvents(HANDLE d, UINT64 after)
{
    HVLAB_PHASEF_REQUEST q;
    HVLAB_PHASEF_LOG_RESULT r;
    DWORD bytes = 0;
    UINT32 i;
    ZeroMemory(&q, sizeof(q));
    ZeroMemory(&r, sizeof(r));
    q.Version = HVLAB_PHASEF_VERSION;
    q.Size = sizeof(q);
    q.Operation = HVLAB_PHASEF_OPERATION_QUERY;
    q.ConfigGeneration = after;
    q.MaxEvents = HVLAB_PHASEF_MAX_EVENTS;
    if (!DeviceIoControl(d, IOCTL_HV_PHASEF_LOG_QUERY, &q, sizeof(q),
                         &r, sizeof(r), &bytes, NULL)) return FALSE;
    if (bytes != sizeof(r) || r.Version != HVLAB_PHASEF_VERSION ||
        r.Size != sizeof(r) || r.Status < 0) return FALSE;
    printf("phasef structured events count=%u next=%llu\n", r.Count,
           (unsigned long long)r.NextSequence);
    for (i = 0; i < r.Count; ++i) {
        const HVLAB_PHASEF_EVENT* e = &r.Events[i];
        printf("event seq=%llu tsc=%llu cpu=%u type=%u action=%u gpa=%016llX error=%016llX generation=%llu\n",
               (unsigned long long)e->Sequence, (unsigned long long)e->Tsc,
               e->CpuIndex, e->Type, e->Action,
               (unsigned long long)e->Gpa, (unsigned long long)e->ErrorCode,
               (unsigned long long)e->ConfigGeneration);
    }
    return TRUE;
}

static UINT64 ExitComponentP99Cycles(const HVLAB_STATUS* status,
                                     UINT32 cause, BOOL handler)
{
    UINT64 total = 0;
    UINT64 target;
    UINT64 cumulative = 0;

    for (UINT32 cpu = 0; cpu < HVLAB_PHASEC_MAX_CPUS; ++cpu) {
        for (UINT32 bucket = 0; bucket < HVLAB_PHASEC_TIMING_BUCKETS; ++bucket) {
            total += handler ?
                status->PerCpuExitCauseHandlerBucketCount[cpu][cause][bucket] :
                status->PerCpuExitCauseDispatchBucketCount[cpu][cause][bucket];
        }
    }
    if (total == 0)
        return 0;
    target = ((total * 99ULL) + 99ULL) / 100ULL;
    for (UINT32 bucket = 0; bucket < HVLAB_PHASEC_TIMING_BUCKETS; ++bucket) {
        for (UINT32 cpu = 0; cpu < HVLAB_PHASEC_MAX_CPUS; ++cpu) {
            cumulative += handler ?
                status->PerCpuExitCauseHandlerBucketCount[cpu][cause][bucket] :
                status->PerCpuExitCauseDispatchBucketCount[cpu][cause][bucket];
        }
        if (cumulative >= target)
            return status->TimingBucketUpperBounds[bucket];
    }
    return status->TimingBucketUpperBounds[HVLAB_PHASEC_TIMING_BUCKETS - 1U];
}

static VOID PrintExitProfile(const HVLAB_STATUS* status, UINT32 cause,
                             const char* name)
{
    UINT64 count = 0;
    UINT64 sum = 0;
    UINT64 minimum = ~0ULL;
    UINT64 maximum = 0;
    UINT64 dispatchP99;
    UINT64 handlerP99;
    double meanUs;

    for (UINT32 cpu = 0; cpu < HVLAB_PHASEC_MAX_CPUS; ++cpu) {
        UINT64 cpuCount = status->PerCpuExitCauseCount[cpu][cause];
        if (cpuCount == 0)
            continue;
        count += cpuCount;
        sum += status->PerCpuExitCauseLatencySumCycles[cpu][cause];
        if (status->PerCpuExitCauseLatencyMinCycles[cpu][cause] < minimum)
            minimum = status->PerCpuExitCauseLatencyMinCycles[cpu][cause];
        if (status->PerCpuExitCauseLatencyMaxCycles[cpu][cause] > maximum)
            maximum = status->PerCpuExitCauseLatencyMaxCycles[cpu][cause];
    }
    dispatchP99 = ExitComponentP99Cycles(status, cause, FALSE);
    handlerP99 = ExitComponentP99Cycles(status, cause, TRUE);
    meanUs = (count != 0 && status->TscFrequencyHz != 0) ?
        (((double)sum / (double)count) * 1000000.0 /
         (double)status->TscFrequencyHz) : 0.0;
    printf("hotpath %-7s count=%llu min=%llu mean=%.3fus max=%llu "
           "dispatch_p99<=%llu handler_p99<=%llu cycles\n",
           name, (unsigned long long)count,
           (unsigned long long)(count != 0 ? minimum : 0), meanUs,
           (unsigned long long)maximum,
           (unsigned long long)dispatchP99,
           (unsigned long long)handlerP99);
}

static int CmdProfile(HANDLE device)
{
    HVLAB_STATUS status;
    if (!QueryStatus(device, &status)) {
        fprintf(stderr, "IOCTL_STATUS failed: %lu\n", GetLastError());
        return 1;
    }
    PrintExitProfile(&status, HVLAB_EXIT_CAUSE_CPUID, "CPUID");
    PrintExitProfile(&status, HVLAB_EXIT_CAUSE_MSR, "MSR");
    PrintExitProfile(&status, HVLAB_EXIT_CAUSE_VMMCALL, "VMMCALL");
    return 0;
}

static BOOL ApplyConfigMode(HANDLE device, UINT64 generation, UINT32 mode,
                            HVLAB_CONFIG_RESULT* appliedResult)
{
    HVLAB_CONFIG_PROFILE request;
    HVLAB_CONFIG_RESULT result;
    DWORD bytes = 0;

    ZeroMemory(&request, sizeof(request));
    ZeroMemory(&result, sizeof(result));
    request.Version = HVLAB_CONFIG_PROFILE_VERSION;
    request.Size = sizeof(request);
    request.Generation = generation;
    request.Mode = mode;
    request.MsrRuleCount = 1;
    request.MsrRules[0].Msr = 0x10U;
    request.MsrRules[0].ReadAction = HVLAB_PROFILE_MSR_READ_NATIVE;
    request.MsrRules[0].WriteAction = HVLAB_PROFILE_MSR_WRITE_REJECT;
    if (!DeviceIoControl(device, HVLAB_IOCTL_CONFIG_PROFILE,
                         &request, sizeof(request), &result, sizeof(result),
                         &bytes, NULL)) {
        return FALSE;
    }
    if (appliedResult != NULL)
        *appliedResult = result;
    return bytes == sizeof(result) && result.Status == 0 &&
           result.ActiveGeneration == generation &&
           result.ActiveMode == mode;
}

static BOOL ApplyNativeTscProfile(HANDLE device, UINT64 generation)
{
    return ApplyConfigMode(device, generation,
                           HVLAB_CONFIG_MODE_NATIVE_PASSTHROUGH, NULL);
}

static int CmdConfig(HANDLE device, const char* profileName)
{
    HVLAB_STATUS status;
    HVLAB_CONFIG_RESULT result;
    UINT32 mode;

    if (_stricmp(profileName, "native") == 0) {
        mode = HVLAB_CONFIG_MODE_NATIVE_PASSTHROUGH;
    } else if (_stricmp(profileName, "strict") == 0) {
        mode = HVLAB_CONFIG_MODE_STRICT_NATIVE;
    } else if (_stricmp(profileName, "active") == 0) {
        mode = HVLAB_CONFIG_MODE_EMULATED_ACTIVE;
    } else {
        fprintf(stderr, "config profile must be native, strict, or active\n");
        return 1;
    }

    if (!QueryStatus(device, &status)) {
        fprintf(stderr, "IOCTL_STATUS failed: %lu\n", GetLastError());
        return 1;
    }
    if (!ApplyConfigMode(device, status.ConfigGeneration + 1ULL,
                         mode, &result)) {
        fprintf(stderr, "CONFIG_PROFILE failed: %lu\n", GetLastError());
        return 1;
    }
    printf("config profile=%s generation=%llu mode=%u: PASS\n",
           profileName, (unsigned long long)result.ActiveGeneration,
           result.ActiveMode);
    return 0;
}

static BOOL LaunchProbe(HANDLE device, UINT32 targetCpu, BOOL verbose)
{
    HVLAB_PHASEC_LAUNCH_REQUEST request;
    HVLAB_PHASEC_LAUNCH_RESULT result;
    DWORD bytes = 0;
    ZeroMemory(&request, sizeof(request));
    ZeroMemory(&result, sizeof(result));
    request.Version = HVLAB_PHASEC_LAUNCH_VERSION;
    request.Mode = HVLAB_PHASEC_MODE_PROBE_ONLY;
    request.TargetCpu = targetCpu;
    request.ArmToken = HVLAB_PHASEC_ARM_TOKEN;

    if (!DeviceIoControl(device, HVLAB_IOCTL_LAUNCH,
                         &request, sizeof(request), &result, sizeof(result),
                         &bytes, NULL)) {
        if (verbose)
            fprintf(stderr, "IOCTL_LAUNCH probe CPU%u failed: %lu\n",
                    targetCpu, GetLastError());
        return FALSE;
    }
    if (verbose) {
        printf("CPU%u status=0x%08X stage=%u worker=%u launchError=0x%08X "
               "exit=0x%llX\n",
               result.TargetCpu, result.FinalStatus, result.Stage,
               result.WorkerCode, result.LaunchError,
               (unsigned long long)result.ExitCode);
    }
    return bytes == sizeof(result) && result.FinalStatus == 0 &&
           result.WorkerCode == 0;
}

static BOOL LaunchBitmap(HANDLE device, UINT64 bitmap, UINT32 mode,
                         UINT32 wdEjectSeconds, BOOL verbose)
{
    HVLAB_PHASEC_LAUNCH_REQUEST_V2 request;
    HVLAB_PHASEC_LAUNCH_RESULT_V2 result;
    DWORD bytes = 0;
    ZeroMemory(&request, sizeof(request));
    ZeroMemory(&result, sizeof(result));
    request.Version = HVLAB_PHASEC_LAUNCH_VERSION;
    request.Mode = mode;
    request.TargetCpuBitmap = bitmap;
    request.ArmToken = HVLAB_PHASEC_ARM_TOKEN_V2;
    request.WatchdogEjectSeconds = wdEjectSeconds;

    if (!DeviceIoControl(device, HVLAB_IOCTL_LAUNCH,
                         &request, sizeof(request), &result, sizeof(result),
                         &bytes, NULL)) {
        if (verbose)
            fprintf(stderr, "IOCTL_LAUNCH bitmap 0x%llX failed: %lu\n",
                    (unsigned long long)bitmap, GetLastError());
        return FALSE;
    }
    if (verbose) {
        printf("Launch mode=%u bitmap=0x%llX count=%u status=0x%08X\n",
               mode,
               (unsigned long long)result.TargetCpuBitmap,
               result.TargetCpuCount, result.FinalStatus);
        for (UINT32 cpu = 0; cpu < HVLAB_PHASEC_MAX_CPUS; ++cpu) {
            if ((bitmap & (1ULL << cpu)) != 0) {
                printf("  CPU%u stage=%llu worker=%llu launchError=0x%llX "
                       "exit=0x%llX\n", cpu,
                       (unsigned long long)result.Stage[cpu],
                       (unsigned long long)result.WorkerCode[cpu],
                       (unsigned long long)result.LaunchError[cpu],
                       (unsigned long long)result.ExitCode[cpu]);
            }
        }
    }
    return bytes == sizeof(result) && result.FinalStatus == 0;
}

static BOOL NptControl(HANDLE device, DWORD ioctlCode, UINT32 operation,
                       UINT32 flags, HVLAB_NPT_RESULT* result)
{
    __declspec(align(64)) HVLAB_NPT_REQUEST request;
    DWORD bytes = 0;

    ZeroMemory(&request, sizeof(request));
    ZeroMemory(result, sizeof(*result));
    request.Version = HVLAB_NPT_VERSION;
    request.Size = sizeof(request);
    request.Operation = operation;
    request.Flags = flags;

    if (!DeviceIoControl(device, ioctlCode, &request, sizeof(request),
                         result, sizeof(*result), &bytes, NULL)) {
        fprintf(stderr, "NPT management IOCTL 0x%08lX failed: %lu\n",
                ioctlCode, GetLastError());
        return FALSE;
    }
    if (bytes != sizeof(*result) ||
        result->Version != HVLAB_NPT_VERSION ||
        result->Size != sizeof(*result)) {
        fprintf(stderr, "NPT management ABI mismatch: bytes=%lu version=%u size=%u\n",
                bytes, result->Version, result->Size);
        return FALSE;
    }
    return TRUE;
}

static void PrintNptReport(const HVLAB_NPT_RESULT* result)
{
    double p50Us = 0.0;
    double p99Us = 0.0;

    if (result->TscFrequencyHz != 0) {
        p50Us = ((double)result->NpfLatencyP50Cycles * 1000000.0) /
                  (double)result->TscFrequencyHz;
        p99Us = ((double)result->NpfLatencyP99Cycles * 1000000.0) /
                  (double)result->TscFrequencyHz;
    }

    printf("NPT status=0x%08X flags=0x%08X validation=0x%08X/%08X\n",
           (UINT32)result->Status, result->Flags, result->ValidationMask,
           HVLAB_NPT_VALIDATE_REQUIRED);
    printf("NPT pool: capacity=%llu inUse=%llu highWater=%llu "
           "acquire=%llu release=%llu outstanding=%llu buildFailures=%llu "
           "active=%llu created=%llu destroyed=%llu\n",
           (unsigned long long)result->PoolCapacityPages,
           (unsigned long long)result->PoolInUsePages,
           (unsigned long long)result->PoolHighWaterPages,
           (unsigned long long)result->PoolAcquireCount,
           (unsigned long long)result->PoolReleaseCount,
           (unsigned long long)result->PoolOutstandingPages,
           (unsigned long long)result->PoolBuildFailures,
           (unsigned long long)result->PoolActiveInstances,
           (unsigned long long)result->PoolCreatedInstances,
           (unsigned long long)result->PoolDestroyedInstances);
    printf("NPF: intercepts=%llu resumed=%llu failures=%llu read=%llu "
           "write=%llu execute=%llu samples=%u\n",
           (unsigned long long)result->NpfInterceptCount,
           (unsigned long long)result->NpfResumeCount,
           (unsigned long long)result->NpfFailureCount,
           (unsigned long long)result->NpfReadCount,
           (unsigned long long)result->NpfWriteCount,
           (unsigned long long)result->NpfExecuteCount,
           result->SampleCount);
    printf("NPF latency: min=%llu max=%llu p50=%llu (%.3f us) "
           "p99=%llu (%.3f us) tscHz=%llu lastCpu=%u lastGpa=0x%llX "
           "lastError=0x%llX action=%u\n",
           (unsigned long long)result->NpfLatencyMinCycles,
           (unsigned long long)result->NpfLatencyMaxCycles,
           (unsigned long long)result->NpfLatencyP50Cycles, p50Us,
           (unsigned long long)result->NpfLatencyP99Cycles, p99Us,
           (unsigned long long)result->TscFrequencyHz,
           result->NpfLastCpu,
           (unsigned long long)result->NpfLastGpa,
           (unsigned long long)result->NpfLastErrorCode,
           result->NpfLastAction);
}

static BOOL RunNptValidation(HANDLE device)
{
    HVLAB_STATUS status;
    __declspec(align(64)) HVLAB_NPT_RESULT result;
    UINT64 bitmap = 0;
    UINT32 cpu;
    UINT32 cpuLimit;

    if (!NptControl(device, IOCTL_HV_NPT_RESET,
                    HVLAB_NPT_OPERATION_RESET,
                    HVLAB_NPT_REQUEST_FLAG_ARM_NPF, &result) ||
        result.Status < 0) {
        PrintNptReport(&result);
        return FALSE;
    }
    if (!QueryStatus(device, &status))
        return FALSE;

    cpuLimit = status.ActiveProcessorCount;
    if (cpuLimit > HVLAB_PHASEC_MAX_CPUS)
        cpuLimit = HVLAB_PHASEC_MAX_CPUS;
    for (cpu = 1; cpu < cpuLimit; ++cpu)
        bitmap |= 1ULL << cpu;
    if (bitmap == 0 || !LaunchBitmap(device, bitmap,
                                     HVLAB_PHASEC_MODE_PERSISTENT, 0, TRUE))
        return FALSE;

    if (!NptControl(device, IOCTL_HV_NPT_VALIDATE,
                    HVLAB_NPT_OPERATION_VALIDATE, 0, &result))
        return FALSE;
    PrintNptReport(&result);
    return result.Status >= 0 &&
           (result.ValidationMask & HVLAB_NPT_VALIDATE_REQUIRED) ==
               HVLAB_NPT_VALIDATE_REQUIRED;
}

static BOOL ProbeSmbios(BOOL verbose)
{
    UINT size = GetSystemFirmwareTable(FIRMWARE_PROVIDER_RSMB, 0, NULL, 0);
    BYTE* table;
    UINT received;
    BOOL ok;
    if (size < 8U) {
        if (verbose) printf("SMBIOS runtime probe: FAIL (size=%u)\n", size);
        return FALSE;
    }
    table = (BYTE*)HeapAlloc(GetProcessHeap(), 0, size);
    if (table == NULL)
        return FALSE;
    received = GetSystemFirmwareTable(FIRMWARE_PROVIDER_RSMB, 0, table, size);
    ok = received == size;
    HeapFree(GetProcessHeap(), 0, table);
    if (verbose)
        printf("SMBIOS runtime probe: %s (%u bytes)\n", ok ? "PASS" : "FAIL", size);
    return ok;
}

// Edge-case probe: ensure the kernel-mode provider hook is robust against
// size-query calls (TableBufferLength == 0) and never crashes or corrupts
// state.  This exercises the Action/Get + TableBufferLength guard.
static int CmdSmbiosEdge(void)
{
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    PFN_NT_QUERY_SYSTEM_INFORMATION NtQuerySystemInformation;
    HVLAB_SFW_TABLE_INFORMATION info;
    NTSTATUS status;
    UINT size;

    printf("SMBIOS edge cases:\n");

    // 1. GetSystemFirmwareTable with zero buffer (size query).
    size = GetSystemFirmwareTable(FIRMWARE_PROVIDER_RSMB, 0, NULL, 0);
    if (size == 0 || size == (UINT)-1) {
        printf("  GetSystemFirmwareTable size query: FAIL\n");
        return 1;
    }
    printf("  GetSystemFirmwareTable size query: PASS (%u bytes)\n", size);

    // 2. NtQuerySystemInformation(76) with zero buffer.
    if (ntdll == NULL) {
        printf("  ntdll not loaded\n");
        return 1;
    }
    NtQuerySystemInformation = (PFN_NT_QUERY_SYSTEM_INFORMATION)
        GetProcAddress(ntdll, "NtQuerySystemInformation");
    if (NtQuerySystemInformation == NULL) {
        printf("  NtQuerySystemInformation not found\n");
        return 1;
    }
    RtlZeroMemory(&info, sizeof(info));
    info.ProviderSignature = FIRMWARE_PROVIDER_RSMB;
    info.Action = HVLAB_SFW_TABLE_GET;
    info.TableID = 0;
    info.TableBufferLength = 0;
    status = NtQuerySystemInformation(HVLAB_SFW_TABLE_INFORMATION_CLASS,
                                      &info, sizeof(info), NULL);
    if (status != (NTSTATUS)0xC0000023L) { // STATUS_BUFFER_TOO_SMALL
        printf("  NtQuerySystemInformation(76) zero-buffer: FAIL (status 0x%08X)\n",
               (ULONG)status);
        return 1;
    }
    printf("  NtQuerySystemInformation(76) zero-buffer: PASS (STATUS_BUFFER_TOO_SMALL)\n");
    return 0;
}

static BOOL ProbePci(BOOL verbose)
{
    HKEY key = NULL;
    DWORD subkeys = 0;
    LONG status = RegOpenKeyExW(HKEY_LOCAL_MACHINE,
        L"SYSTEM\\CurrentControlSet\\Enum\\PCI", 0, KEY_READ, &key);
    BOOL ok = FALSE;
    if (status == ERROR_SUCCESS) {
        status = RegQueryInfoKeyW(key, NULL, NULL, NULL, &subkeys, NULL, NULL,
                                  NULL, NULL, NULL, NULL, NULL);
        ok = status == ERROR_SUCCESS && subkeys != 0;
        RegCloseKey(key);
    }
    if (verbose)
        printf("PCI runtime probe: %s (%lu enumerator keys)\n",
               ok ? "PASS" : "FAIL", subkeys);
    return ok;
}

static BOOL EdidBlockValid(const BYTE* edid, DWORD size)
{
    static const BYTE header[8] = { 0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x00 };
    UINT32 sum = 0;
    if (size < 128U || memcmp(edid, header, sizeof(header)) != 0)
        return FALSE;
    for (UINT32 i = 0; i < 128U; ++i)
        sum += edid[i];
    return (sum & 0xFFU) == 0;
}

static BOOL ProbeEdid(BOOL verbose)
{
    HKEY display = NULL;
    LONG status = RegOpenKeyExW(HKEY_LOCAL_MACHINE,
        L"SYSTEM\\CurrentControlSet\\Enum\\DISPLAY", 0, KEY_READ, &display);
    BOOL found = FALSE;
    DWORD vendorIndex = 0;
    if (status != ERROR_SUCCESS) {
        if (verbose) printf("EDID runtime probe: FAIL (DISPLAY key unavailable)\n");
        return FALSE;
    }

    while (!found) {
        WCHAR vendor[256];
        DWORD vendorLength = ARRAYSIZE(vendor);
        HKEY vendorKey = NULL;
        status = RegEnumKeyExW(display, vendorIndex++, vendor, &vendorLength,
                               NULL, NULL, NULL, NULL);
        if (status == ERROR_NO_MORE_ITEMS)
            break;
        if (status != ERROR_SUCCESS ||
            RegOpenKeyExW(display, vendor, 0, KEY_READ, &vendorKey) != ERROR_SUCCESS)
            continue;

        for (DWORD instanceIndex = 0; !found; ++instanceIndex) {
            WCHAR instance[256];
            DWORD instanceLength = ARRAYSIZE(instance);
            HKEY instanceKey = NULL;
            HKEY parametersKey = NULL;
            BYTE edid[1024];
            DWORD type = 0;
            DWORD size = sizeof(edid);
            status = RegEnumKeyExW(vendorKey, instanceIndex, instance,
                                   &instanceLength, NULL, NULL, NULL, NULL);
            if (status == ERROR_NO_MORE_ITEMS)
                break;
            if (status != ERROR_SUCCESS ||
                RegOpenKeyExW(vendorKey, instance, 0, KEY_READ,
                              &instanceKey) != ERROR_SUCCESS)
                continue;
            if (RegOpenKeyExW(instanceKey, L"Device Parameters", 0, KEY_READ,
                              &parametersKey) == ERROR_SUCCESS) {
                if (RegQueryValueExW(parametersKey, L"EDID", NULL, &type,
                                     edid, &size) == ERROR_SUCCESS &&
                    type == REG_BINARY && EdidBlockValid(edid, size))
                    found = TRUE;
                RegCloseKey(parametersKey);
            }
            RegCloseKey(instanceKey);
        }
        RegCloseKey(vendorKey);
    }
    RegCloseKey(display);
    if (verbose)
        printf("EDID runtime probe: %s\n", found ? "PASS" : "FAIL");
    return found;
}

static BOOL ProbeGuestVisibleIdentity(BOOL verbose)
{
    BOOL smbios = ProbeSmbios(verbose);
    BOOL pci = ProbePci(verbose);
    BOOL edid = ProbeEdid(verbose);
    if (verbose) {
        printf("Firmware and configuration paths: %s\n",
               smbios && pci && edid ? "PASS" : "FAIL");
    }
    return smbios && pci && edid;
}

static UINT64 HashIdentityBytes(UINT64 hash, const void* data, SIZE_T size)
{
    const BYTE* bytes = (const BYTE*)data;
    for (SIZE_T i = 0; i < size; ++i) {
        hash ^= bytes[i];
        hash *= 1099511628211ULL;
    }
    return hash;
}

static BOOL ReadSmbiosNativeValue(UINT64* value)
{
    const UINT size = GetSystemFirmwareTable(FIRMWARE_PROVIDER_RSMB, 0, NULL, 0);
    BYTE* table;
    UINT received;
    if (value == NULL || size < 8U)
        return FALSE;
    table = (BYTE*)HeapAlloc(GetProcessHeap(), 0, size);
    if (table == NULL)
        return FALSE;
    received = GetSystemFirmwareTable(FIRMWARE_PROVIDER_RSMB, 0, table, size);
    if (received != size) {
        HeapFree(GetProcessHeap(), 0, table);
        return FALSE;
    }
    *value = HashIdentityBytes(14695981039346656037ULL, table, size);
    HeapFree(GetProcessHeap(), 0, table);
    return TRUE;
}

static BOOL ReadSmbiosNativeValueViaSystemFirmwareTableInformation(UINT64* value)
{
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    PFN_NT_QUERY_SYSTEM_INFORMATION NtQuerySystemInformation;
    ULONG totalSize;
    PHVLAB_SFW_TABLE_INFORMATION info;
    NTSTATUS status;
    BOOL ok = FALSE;

    if (value == NULL)
        return FALSE;
    *value = 0;
    if (ntdll == NULL)
        return FALSE;
    NtQuerySystemInformation = (PFN_NT_QUERY_SYSTEM_INFORMATION)
        GetProcAddress(ntdll, "NtQuerySystemInformation");
    if (NtQuerySystemInformation == NULL)
        return FALSE;

    totalSize = sizeof(HVLAB_SFW_TABLE_INFORMATION) + 65536;
    info = (PHVLAB_SFW_TABLE_INFORMATION)
        HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, totalSize);
    if (info == NULL)
        return FALSE;

    info->ProviderSignature = FIRMWARE_PROVIDER_RSMB;
    info->Action = HVLAB_SFW_TABLE_GET;
    info->TableID = 0;
    info->TableBufferLength = totalSize - sizeof(HVLAB_SFW_TABLE_INFORMATION);

    status = NtQuerySystemInformation(HVLAB_SFW_TABLE_INFORMATION_CLASS,
                                      info, totalSize, NULL);
    if (NT_SUCCESS(status) && info->TableBufferLength >= 8U) {
        *value = HashIdentityBytes(14695981039346656037ULL,
            (PBYTE)(info + 1), info->TableBufferLength);
        ok = TRUE;
    }

    HeapFree(GetProcessHeap(), 0, info);
    return ok;
}

static BOOL ReadPciNativeValue(UINT64* value)
{
    HKEY key = NULL;
    DWORD index = 0;
    UINT64 hash = 14695981039346656037ULL;
    BOOL found = FALSE;
    if (value == NULL || RegOpenKeyExW(HKEY_LOCAL_MACHINE,
        L"SYSTEM\\CurrentControlSet\\Enum\\PCI", 0, KEY_READ, &key) != ERROR_SUCCESS) {
        return FALSE;
    }
    for (;;) {
        WCHAR name[256];
        DWORD length = ARRAYSIZE(name);
        LONG result = RegEnumKeyExW(key, index++, name, &length,
                                    NULL, NULL, NULL, NULL);
        if (result == ERROR_NO_MORE_ITEMS)
            break;
        if (result != ERROR_SUCCESS) {
            RegCloseKey(key);
            return FALSE;
        }
        hash = HashIdentityBytes(hash, name, (SIZE_T)length * sizeof(name[0]));
        found = TRUE;
    }
    RegCloseKey(key);
    if (!found)
        return FALSE;
    *value = hash;
    return TRUE;
}

static BOOL ReadEdidNativeValue(UINT64* value)
{
    HKEY display = NULL;
    LONG status;
    DWORD vendorIndex = 0;
    if (value == NULL || RegOpenKeyExW(HKEY_LOCAL_MACHINE,
        L"SYSTEM\\CurrentControlSet\\Enum\\DISPLAY", 0, KEY_READ,
        &display) != ERROR_SUCCESS) {
        return FALSE;
    }
    for (;;) {
        WCHAR vendor[256];
        DWORD vendorLength = ARRAYSIZE(vendor);
        HKEY vendorKey = NULL;
        status = RegEnumKeyExW(display, vendorIndex++, vendor, &vendorLength,
                               NULL, NULL, NULL, NULL);
        if (status == ERROR_NO_MORE_ITEMS)
            break;
        if (status != ERROR_SUCCESS ||
            RegOpenKeyExW(display, vendor, 0, KEY_READ, &vendorKey) != ERROR_SUCCESS) {
            continue;
        }
        for (DWORD instanceIndex = 0;; ++instanceIndex) {
            WCHAR instance[256];
            DWORD instanceLength = ARRAYSIZE(instance);
            HKEY instanceKey = NULL;
            HKEY parametersKey = NULL;
            BYTE edid[1024];
            DWORD type = 0;
            DWORD size = sizeof(edid);
            status = RegEnumKeyExW(vendorKey, instanceIndex, instance,
                                   &instanceLength, NULL, NULL, NULL, NULL);
            if (status == ERROR_NO_MORE_ITEMS)
                break;
            if (status != ERROR_SUCCESS ||
                RegOpenKeyExW(vendorKey, instance, 0, KEY_READ,
                              &instanceKey) != ERROR_SUCCESS) {
                continue;
            }
            if (RegOpenKeyExW(instanceKey, L"Device Parameters", 0, KEY_READ,
                              &parametersKey) == ERROR_SUCCESS) {
                if (RegQueryValueExW(parametersKey, L"EDID", NULL, &type,
                                     edid, &size) == ERROR_SUCCESS &&
                    type == REG_BINARY && EdidBlockValid(edid, size)) {
                    *value = HashIdentityBytes(14695981039346656037ULL,
                                               edid, size);
                    RegCloseKey(parametersKey);
                    RegCloseKey(instanceKey);
                    RegCloseKey(vendorKey);
                    RegCloseKey(display);
                    return TRUE;
                }
                RegCloseKey(parametersKey);
            }
            RegCloseKey(instanceKey);
        }
        RegCloseKey(vendorKey);
    }
    RegCloseKey(display);
    return FALSE;
}

static BOOL Summarize(double* samples, UINT32 count, LATENCY_SUMMARY* summary)
{
    double sum = 0.0;
    double variance = 0.0;
    if (samples == NULL || summary == NULL || count == 0)
        return FALSE;
    qsort(samples, count, sizeof(samples[0]), CompareDouble);
    for (UINT32 i = 0; i < count; ++i)
        sum += samples[i];
    summary->MinimumUs = samples[0];
    summary->P50Us = samples[count / 2U];
    summary->P99Us = samples[(count * 99U) / 100U];
    summary->MaximumUs = samples[count - 1U];
    summary->MeanUs = sum / (double)count;
    for (UINT32 i = 0; i < count; ++i) {
        double delta = samples[i] - summary->MeanUs;
        variance += delta * delta;
    }
    summary->JitterUs = sqrt(variance / (double)count);
    return TRUE;
}

static BOOL MeasureCpuidLatency(HANDLE device, double* samples, UINT32 count,
                                LARGE_INTEGER frequency)
{
    // Prefer the batch ABI when available.  Old drivers reject this IOCTL, so
    // the same client also provides a direct pre-optimization baseline.
    if (QueryCpuidBatch(device, HVLAB_CPUID_BATCH_MAX)) {
        UINT32 completed = 0;
        while (completed < count) {
            UINT32 batchCount = count - completed;
            LARGE_INTEGER begin;
            LARGE_INTEGER end;
            double perOperationUs;
            if (batchCount > HVLAB_CPUID_BATCH_MAX)
                batchCount = HVLAB_CPUID_BATCH_MAX;
            QueryPerformanceCounter(&begin);
            if (!QueryCpuidBatch(device, batchCount))
                return FALSE;
            QueryPerformanceCounter(&end);
            perOperationUs =
                (((double)(end.QuadPart - begin.QuadPart) * 1000000.0) /
                 (double)frequency.QuadPart) / (double)batchCount;
            for (UINT32 i = 0; i < batchCount; ++i)
                samples[completed + i] = perOperationUs;
            completed += batchCount;
        }
        return TRUE;
    }

    {
        HVLAB_CPUID_RESULT result;
        for (UINT32 i = 0; i < count; ++i) {
            LARGE_INTEGER begin;
            LARGE_INTEGER end;
            QueryPerformanceCounter(&begin);
            if (!QueryCpuid(device, 1, 0, &result))
                return FALSE;
            QueryPerformanceCounter(&end);
            samples[i] = ((double)(end.QuadPart - begin.QuadPart) * 1000000.0) /
                         (double)frequency.QuadPart;
        }
    }
    return TRUE;
}

static int CmdCpuidBench(HANDLE device, UINT32 count)
{
    LARGE_INTEGER frequency;
    LATENCY_SUMMARY summary;
    double* samples;
    BOOL measured;
    BOOL batchAvailable;

    if (count < 100U || count > 100000U || !QueryPerformanceFrequency(&frequency))
        return 1;
    ZeroMemory(&summary, sizeof(summary));
    batchAvailable = QueryCpuidBatch(device, HVLAB_CPUID_BATCH_MAX);
    samples = (double*)HeapAlloc(GetProcessHeap(), 0, count * sizeof(*samples));
    if (samples == NULL)
        return 1;
    measured = MeasureCpuidLatency(device, samples, count, frequency) &&
               Summarize(samples, count, &summary);
    HeapFree(GetProcessHeap(), 0, samples);
    if (!measured)
        return 1;
    printf("cpuidbench mode=%s count=%u min=%.3fus p50=%.3fus p99=%.3fus "
           "max=%.3fus mean=%.3fus jitter=%.3fus\n",
           batchAvailable ? "batch64" : "single", count,
           summary.MinimumUs, summary.P50Us, summary.P99Us,
           summary.MaximumUs, summary.MeanUs, summary.JitterUs);
    return summary.P99Us < 100.0 ? 0 : 2;
}

static BOOL QueryMsrTscControl(HANDLE device, UINT32 operation,
                               INT64 offset, PHVLAB_MSR_TSC_RESULT result)
{
    HVLAB_MSR_TSC_REQUEST request;
    DWORD returned = 0;

    ZeroMemory(&request, sizeof(request));
    ZeroMemory(result, sizeof(*result));
    request.Version = HVLAB_MSR_TSC_VERSION;
    request.Size = sizeof(request);
    request.Operation = operation;
    if (operation == HVLAB_MSR_TSC_OPERATION_SET_OFFSET) {
        request.Flags = HVLAB_MSR_TSC_FLAG_OFFSET_VALID;
        request.TscOffset = offset;
    }
    if (!DeviceIoControl(device, HVLAB_IOCTL_MSR_TSC_CONTROL,
                         &request, sizeof(request), result, sizeof(*result),
                         &returned, NULL)) {
        return FALSE;
    }
    return returned == sizeof(*result) &&
           result->Version == HVLAB_MSR_TSC_VERSION &&
           result->Size == sizeof(*result) && result->Status == 0;
}

static BOOL QueryMsrTransform(HANDLE device, UINT32 operation,
                              UINT32 msr, UINT64 value,
                              PHVLAB_MSR_TRANSFORM_REQUEST result)
{
    HVLAB_MSR_TRANSFORM_REQUEST request;
    DWORD returned = 0;

    ZeroMemory(&request, sizeof(request));
    request.Version = HVLAB_IDENTITY_PROFILE_VERSION;
    request.Operation = operation;
    request.Msr = msr;
    request.OriginalValue = value;
    if (!DeviceIoControl(device, HVLAB_IOCTL_MSR_TRANSFORM,
                         &request, sizeof(request), &request, sizeof(request),
                         &returned, NULL) || returned != sizeof(request)) {
        return FALSE;
    }
    *result = request;
    return TRUE;
}

static BOOL QueryMsrBatch(HANDLE device, UINT32 count)
{
    HVLAB_MSR_BATCH_REQUEST request;
    HVLAB_MSR_BATCH_RESULT result;
    DWORD returned = 0;

    if (count == 0U || count > HVLAB_MSR_BATCH_MAX)
        return FALSE;
    ZeroMemory(&request, sizeof(request));
    ZeroMemory(&result, sizeof(result));
    request.Version = HVLAB_MSR_BATCH_VERSION;
    request.Count = count;
    for (UINT32 i = 0; i < count; ++i) {
        request.Requests[i].Operation = HVLAB_MSR_TRANSFORM_READ;
        request.Requests[i].Msr = 0x10U;
        request.Requests[i].OriginalValue = (UINT64)i;
    }
    if (!DeviceIoControl(device, IOCTL_HV_MSR_BATCH,
                         &request, sizeof(request), &result, sizeof(result),
                         &returned, NULL)) {
        return FALSE;
    }
    if (returned != sizeof(result) ||
        result.Version != HVLAB_MSR_BATCH_VERSION ||
        result.Count != count) {
        return FALSE;
    }
    for (UINT32 i = 0; i < count; ++i) {
        if (result.Results[i].Operation != HVLAB_MSR_TRANSFORM_READ ||
            result.Results[i].Msr != 0x10U) {
            return FALSE;
        }
    }
    return TRUE;
}

static BOOL MeasureMsrLatency(HANDLE device, double* samples, UINT32 count,
                              LARGE_INTEGER frequency)
{
    if (QueryMsrBatch(device, HVLAB_MSR_BATCH_MAX)) {
        UINT32 completed = 0;
        while (completed < count) {
            UINT32 batchCount = count - completed;
            LARGE_INTEGER begin;
            LARGE_INTEGER end;
            double perOperationUs;

            if (batchCount > HVLAB_MSR_BATCH_MAX)
                batchCount = HVLAB_MSR_BATCH_MAX;
            QueryPerformanceCounter(&begin);
            if (!QueryMsrBatch(device, batchCount))
                return FALSE;
            QueryPerformanceCounter(&end);
            perOperationUs =
                (((double)(end.QuadPart - begin.QuadPart) * 1000000.0) /
                 (double)frequency.QuadPart) / (double)batchCount;
            for (UINT32 i = 0; i < batchCount; ++i)
                samples[completed + i] = perOperationUs;
            completed += batchCount;
        }
        return TRUE;
    }

    for (UINT32 i = 0; i < count; ++i) {
        HVLAB_MSR_TRANSFORM_REQUEST result;
        LARGE_INTEGER begin;
        LARGE_INTEGER end;

        QueryPerformanceCounter(&begin);
        if (!QueryMsrTransform(device, HVLAB_MSR_TRANSFORM_READ, 0x10U,
                               (UINT64)i, &result)) {
            return FALSE;
        }
        QueryPerformanceCounter(&end);
        samples[i] = ((double)(end.QuadPart - begin.QuadPart) * 1000000.0) /
                     (double)frequency.QuadPart;
    }
    return TRUE;
}

static int CmdMsrBench(HANDLE device, UINT32 count)
{
    LARGE_INTEGER frequency;
    LATENCY_SUMMARY summary;
    double* samples;
    BOOL measured;
    BOOL batchAvailable;

    if (count < 100U || count > 100000U ||
        !QueryPerformanceFrequency(&frequency)) {
        return 1;
    }
    ZeroMemory(&summary, sizeof(summary));
    batchAvailable = QueryMsrBatch(device, HVLAB_MSR_BATCH_MAX);
    samples = (double*)HeapAlloc(GetProcessHeap(), 0,
                                 count * sizeof(*samples));
    if (samples == NULL)
        return 1;
    measured = MeasureMsrLatency(device, samples, count, frequency) &&
               Summarize(samples, count, &summary);
    HeapFree(GetProcessHeap(), 0, samples);
    if (!measured)
        return 1;

    printf("msrbench mode=%s count=%u min=%.3fus p50=%.3fus p99=%.3fus "
           "max=%.3fus mean=%.3fus jitter=%.3fus\n",
           batchAvailable ? "batch64" : "single", count,
           summary.MinimumUs, summary.P50Us, summary.P99Us,
           summary.MaximumUs, summary.MeanUs, summary.JitterUs);
    return summary.P99Us < 50.0 ? 0 : 2;
}

static int CmdMsrTscTest(HANDLE device, UINT32 count)
{
    HVLAB_MSR_TSC_RESULT control;
    HVLAB_STATUS status;
    LATENCY_SUMMARY timing;
    double samples[HVLAB_MSR_TSC_MAX_SAMPLES];
    INT64 originalOffset;
    const INT64 testOffset = 250000;
    BOOL passed = TRUE;

    if (count < 8U || count > HVLAB_MSR_TSC_MAX_SAMPLES ||
        !QueryStatus(device, &status) || status.ActiveProcessorCount < 2U ||
        !QueryMsrTscControl(device, HVLAB_MSR_TSC_OPERATION_QUERY, 0,
                            &control)) {
        return 1;
    }
    originalOffset = control.TscOffset;
    if (!QueryMsrTscControl(device,
                            HVLAB_MSR_TSC_OPERATION_RESET_COUNTERS,
                            0, &control) ||
        !QueryMsrTscControl(device,
                            HVLAB_MSR_TSC_OPERATION_SET_OFFSET,
                            testOffset, &control)) {
        return 1;
    }
    for (UINT32 i = 0; i < count; ++i) {
        if (!LaunchProbe(device, 1U, FALSE)) {
            passed = FALSE;
            break;
        }
    }
    if (!QueryMsrTscControl(device, HVLAB_MSR_TSC_OPERATION_QUERY, 0,
                            &control)) {
        passed = FALSE;
    }

    ZeroMemory(&timing, sizeof(timing));
    if (passed) {
        if (control.InterceptMask != HVLAB_MSR_TSC_REQUIRED_INTERCEPTS ||
            (control.ValidationMask &
             (HVLAB_MSR_TSC_REQUIRED_INTERCEPTS |
              HVLAB_MSR_TSC_VALIDATE_ONLY_REQUIRED |
              HVLAB_MSR_TSC_VALIDATE_VMCB_OFFSET)) !=
             (HVLAB_MSR_TSC_REQUIRED_INTERCEPTS |
              HVLAB_MSR_TSC_VALIDATE_ONLY_REQUIRED |
              HVLAB_MSR_TSC_VALIDATE_VMCB_OFFSET) ||
            control.TscOffset != testOffset ||
            control.LastVmcbTscOffset != testOffset ||
            control.SampleCount < count) {
            passed = FALSE;
        }
    }
    if (passed) {
        UINT32 first = control.SampleCount - count;
        for (UINT32 i = 0; i < count; ++i)
            samples[i] = (double)control.VmcbProgramCycles[first + i];
        if (!Summarize(samples, count, &timing) ||
            timing.JitterUs >= (2.0 * timing.P50Us)) {
            passed = FALSE;
        }
    }

    printf("MSR intercepts EFER=%s APIC_BASE=%s TSC=%s only-required=%s\n",
           (control.InterceptMask & HVLAB_MSR_TSC_INTERCEPT_EFER) ? "PASS" : "FAIL",
           (control.InterceptMask & HVLAB_MSR_TSC_INTERCEPT_APIC_BASE) ? "PASS" : "FAIL",
           (control.InterceptMask & HVLAB_MSR_TSC_INTERCEPT_TSC) ? "PASS" : "FAIL",
           (control.ValidationMask & HVLAB_MSR_TSC_VALIDATE_ONLY_REQUIRED) ?
               "PASS" : "FAIL");
    printf("VMCB TSC offset requested=%lld programmed=%lld generation=%llu: %s\n",
           (long long)testOffset, (long long)control.LastVmcbTscOffset,
           (unsigned long long)control.Generation,
           control.LastVmcbTscOffset == testOffset ? "PASS" : "FAIL");
    printf("VMCB TSC-offset programming cycles: samples=%u min=%.0f p50=%.0f "
           "p99=%.0f max=%.0f jitter=%.3f threshold=%.0f: %s\n",
           count, timing.MinimumUs, timing.P50Us, timing.P99Us,
           timing.MaximumUs, timing.JitterUs, 2.0 * timing.P50Us,
           timing.JitterUs < (2.0 * timing.P50Us) ? "PASS" : "FAIL");
    printf("MSR counters reads=%llu writes=%llu tsc-writes=%llu prepares=%llu\n",
           (unsigned long long)control.MsrReadCount,
           (unsigned long long)control.MsrWriteCount,
           (unsigned long long)control.TscWriteCount,
           (unsigned long long)control.VcpuPrepareCount);

    if (!QueryMsrTscControl(device, HVLAB_MSR_TSC_OPERATION_SET_OFFSET,
                            originalOffset, &control)) {
        fprintf(stderr, "MSR/TSC test: failed to restore original offset\n");
        passed = FALSE;
    }
    printf("msrtsctest: %s\n", passed ? "PASS" : "FAIL");
    return passed ? 0 : 1;
}

static int CmdTscSpoof(HANDLE device, int argc, char* argv[])
{
    HVLAB_MSR_TSC_RESULT control;
    INT64 offset = 0;
    BOOL apply = FALSE;

    if (argc < 3) { Usage(); return 1; }
    if (_stricmp(argv[2], "apply") == 0) {
        apply = TRUE;
        if (argc != 4) { Usage(); return 1; }
        offset = (INT64)_strtoi64(argv[3], NULL, 0);
    } else if (_stricmp(argv[2], "disable") == 0) {
        apply = FALSE;
        if (argc != 3) { Usage(); return 1; }
    } else {
        Usage();
        return 1;
    }

    if (!QueryMsrTscControl(device, HVLAB_MSR_TSC_OPERATION_QUERY, 0, &control))
        return 1;

    if (apply) {
        if (!QueryMsrTscControl(device, HVLAB_MSR_TSC_OPERATION_SET_OFFSET,
                                offset, &control)) {
            fprintf(stderr, "tsc-spoof: failed to set offset %lld\n",
                    (long long)offset);
            return 1;
        }
        printf("TSC spoof applied: offset=%lld\n", (long long)offset);
        // Desabilitar time sync para evitar que o Windows puxe o relogio
        // para tras ao ver um TSC discontiguo.
        system("net stop w32time >nul 2>&1");
        system("sc config w32time start= disabled >nul 2>&1");
        printf("w32time disabled\n");
    } else {
        if (!QueryMsrTscControl(device, HVLAB_MSR_TSC_OPERATION_SET_OFFSET,
                                0, &control)) {
            fprintf(stderr, "tsc-spoof: failed to clear offset\n");
            return 1;
        }
        printf("TSC spoof disabled\n");
        system("sc config w32time start= demand >nul 2>&1");
        system("net start w32time >nul 2>&1");
        printf("w32time restored\n");
    }
    return 0;
}

static BOOL MeasureTscReadLatency(double* samples, UINT32 count, UINT64 tscHz)
{
    if (tscHz == 0)
        return FALSE;
    for (UINT32 i = 0; i < count; ++i) {
        UINT64 begin;
        UINT64 end;
        _mm_lfence();
        begin = __rdtsc();
        _mm_lfence();
        (void)__rdtsc();
        _mm_lfence();
        end = __rdtsc();
        _mm_lfence();
        samples[i] = ((double)(end - begin) * 1000000.0) / (double)tscHz;
    }
    return TRUE;
}

static double MeasureCrossCoreDrift(HANDLE device, LARGE_INTEGER frequency)
{
    DWORD cpuCount = GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
    HANDLE thread = GetCurrentThread();
    DWORD_PTR originalMask = 0;
    double minimum = 1.0e30;
    double maximum = 0.0;
    BOOL sampled = FALSE;
    if (cpuCount > 64U)
        cpuCount = 64U;

    for (DWORD cpu = 0; cpu < cpuCount; ++cpu) {
        DWORD_PTR mask = ((DWORD_PTR)1) << cpu;
        DWORD_PTR previous = SetThreadAffinityMask(thread, mask);
        double coreSamples[32];
        LATENCY_SUMMARY coreSummary;
        BOOL coreValid = TRUE;

        if (previous == 0)
            continue;
        if (originalMask == 0)
            originalMask = previous;
        ZeroMemory(&coreSummary, sizeof(coreSummary));
        for (UINT32 sample = 0; sample < ARRAYSIZE(coreSamples); ++sample) {
            LARGE_INTEGER begin;
            LARGE_INTEGER end;
            HVLAB_CPUID_RESULT result;

            QueryPerformanceCounter(&begin);
            if (!QueryCpuid(device, 1, 0, &result)) {
                coreValid = FALSE;
                break;
            }
            QueryPerformanceCounter(&end);
            coreSamples[sample] =
                ((double)(end.QuadPart - begin.QuadPart) * 1000000.0) /
                (double)frequency.QuadPart;
        }
        if (coreValid &&
            Summarize(coreSamples, ARRAYSIZE(coreSamples), &coreSummary)) {
            if (coreSummary.P50Us < minimum) minimum = coreSummary.P50Us;
            if (coreSummary.P50Us > maximum) maximum = coreSummary.P50Us;
            sampled = TRUE;
        }
    }
    if (originalMask != 0)
        (void)SetThreadAffinityMask(thread, originalMask);
    return sampled ? maximum - minimum : 1.0e30;
}

static int CompareUint64(const void* left, const void* right)
{
    UINT64 a = *(const UINT64*)left;
    UINT64 b = *(const UINT64*)right;
    return (a > b) - (a < b);
}

static BOOL SummarizeTsc(UINT64* samples, UINT32 count,
                         TSC_LATENCY_SUMMARY* summary)
{
    if (samples == NULL || summary == NULL || count == 0)
        return FALSE;
    qsort(samples, count, sizeof(samples[0]), CompareUint64);
    summary->MinimumCycles = samples[0];
    summary->P50Cycles = samples[count / 2U];
    summary->P99Cycles = samples[(count * 99U) / 100U];
    summary->MaximumCycles = samples[count - 1U];
    return TRUE;
}

static UINT64 TscMeasurementBegin(VOID)
{
    _mm_lfence();
    return __rdtsc();
}

static UINT64 TscMeasurementEnd(VOID)
{
    unsigned int auxiliary = 0;
    UINT64 value = __rdtscp(&auxiliary);
    _mm_lfence();
    return value;
}

static const char* IdentityStatusName(HV_IDENTITY_STATUS status)
{
    switch (status) {
    case HV_IDENTITY_STATUS_NATIVE: return "NATIVE";
    case HV_IDENTITY_STATUS_EMULATED: return "EMULATED";
    default: return "UNKNOWN";
    }
}

static VOID ApplyCpuidRule(const HVLAB_IDENTITY_CPUID_RULE* rule,
                           const int nativeRegisters[4], UINT32 expected[4])
{
    expected[0] = ((UINT32)nativeRegisters[0] & ~rule->EaxMask) |
                  (rule->EaxReplace & rule->EaxMask);
    expected[1] = ((UINT32)nativeRegisters[1] & ~rule->EbxMask) |
                  (rule->EbxReplace & rule->EbxMask);
    expected[2] = ((UINT32)nativeRegisters[2] & ~rule->EcxMask) |
                  (rule->EcxReplace & rule->EcxMask);
    expected[3] = ((UINT32)nativeRegisters[3] & ~rule->EdxMask) |
                  (rule->EdxReplace & rule->EdxMask);
}

static VOID BuildValidationIdentityProfile(HVLAB_IDENTITY_PROFILE* profile,
                                           UINT64 generation,
                                           UINT64 smbiosNative,
                                           UINT64 pciNative,
                                           UINT64 edidNative)
{
    int leaf0[4];
    int leaf1[4];
    HVLAB_IDENTITY_CPUID_RULE* full;
    HVLAB_IDENTITY_CPUID_RULE* partial;

    __cpuidex(leaf0, 0, 0);
    __cpuidex(leaf1, 1, 0);
    ZeroMemory(profile, sizeof(*profile));
    profile->Version = HVLAB_IDENTITY_PROFILE_VERSION;
    profile->Size = sizeof(*profile);
    profile->Generation = generation;
    profile->ProfileId = 0x56414C32U;
    profile->CpuidRuleCount = 2U;

    full = &profile->CpuidRules[0];
    full->Leaf = 0U;
    full->Subleaf = 0U;
    full->EaxMask = 0xFFFFFFFFU;
    full->EbxMask = 0xFFFFFFFFU;
    full->EcxMask = 0xFFFFFFFFU;
    full->EdxMask = 0xFFFFFFFFU;
    full->EaxReplace = (UINT32)leaf0[0] ^ 0x01010101U;
    full->EbxReplace = (UINT32)leaf0[1] ^ 0x02020202U;
    full->EcxReplace = (UINT32)leaf0[2] ^ 0x04040404U;
    full->EdxReplace = (UINT32)leaf0[3] ^ 0x08080808U;
    full->Flags = HVLAB_IDENTITY_RULE_ENABLED;

    partial = &profile->CpuidRules[1];
    partial->Leaf = 1U;
    partial->Subleaf = 0U;
    partial->EcxMask = 0x80000000U;
    partial->EcxReplace = (UINT32)leaf1[2] ^ 0x80000000U;
    partial->Flags = HVLAB_IDENTITY_RULE_ENABLED;

    profile->SmbiosRule.Flags = HVLAB_IDENTITY_RULE_ENABLED;
    profile->SmbiosRule.NativeValue = smbiosNative;
    profile->SmbiosRule.EmulatedValue = smbiosNative ^ 0x534D42494F530001ULL;
    profile->PciRule.Flags = HVLAB_IDENTITY_RULE_ENABLED;
    profile->PciRule.NativeValue = pciNative;
    profile->PciRule.EmulatedValue = pciNative ^ 0x5043494346470001ULL;
    profile->EdidRule.Flags = HVLAB_IDENTITY_RULE_ENABLED;
    profile->EdidRule.NativeValue = edidNative;
    profile->EdidRule.EmulatedValue = edidNative ^ 0x4544494400000001ULL;
}

static BOOL ValidateCpuidProfile(HANDLE device,
                                 const HVLAB_IDENTITY_PROFILE* profile)
{
    BOOL passed = TRUE;
    for (UINT32 i = 0; i < profile->CpuidRuleCount; ++i) {
        const HVLAB_IDENTITY_CPUID_RULE* rule = &profile->CpuidRules[i];
        int nativeRegisters[4];
        UINT32 expected[4];
        HVLAB_CPUID_RESULT result;
        BOOL valuesMatch;
        BOOL differsFromNative;

        __cpuidex(nativeRegisters, (int)rule->Leaf, (int)rule->Subleaf);
        ApplyCpuidRule(rule, nativeRegisters, expected);
        if (!QueryCpuid(device, rule->Leaf, rule->Subleaf, &result)) {
            printf("CPUID[%u] query: FAIL\n", i);
            passed = FALSE;
            continue;
        }
        valuesMatch = result.Eax == expected[0] && result.Ebx == expected[1] &&
                      result.Ecx == expected[2] && result.Edx == expected[3];
        differsFromNative = result.Eax != (UINT32)nativeRegisters[0] ||
                            result.Ebx != (UINT32)nativeRegisters[1] ||
                            result.Ecx != (UINT32)nativeRegisters[2] ||
                            result.Edx != (UINT32)nativeRegisters[3];
        printf("CPUID[%u] leaf=0x%08X status=%s expected=%08X:%08X:%08X:%08X "
               "actual=%08X:%08X:%08X:%08X %s\n",
               i, rule->Leaf, IdentityStatusName(result.Status),
               expected[0], expected[1], expected[2], expected[3],
               result.Eax, result.Ebx, result.Ecx, result.Edx,
               valuesMatch && differsFromNative &&
               result.Status == HV_IDENTITY_STATUS_EMULATED ? "PASS" : "FAIL");
        if (!valuesMatch || !differsFromNative ||
            result.Status != HV_IDENTITY_STATUS_EMULATED) {
            passed = FALSE;
        }
    }
    {
        int nativeRegisters[4];
        HVLAB_CPUID_RESULT result;
        __cpuidex(nativeRegisters, 7, 0);
        if (!QueryCpuid(device, 7U, 0U, &result) ||
            result.Status != HV_IDENTITY_STATUS_NATIVE ||
            result.Eax != (UINT32)nativeRegisters[0] ||
            result.Ebx != (UINT32)nativeRegisters[1] ||
            result.Ecx != (UINT32)nativeRegisters[2] ||
            result.Edx != (UINT32)nativeRegisters[3]) {
            printf("CPUID no-rule status=NATIVE: FAIL\n");
            passed = FALSE;
        } else {
            printf("CPUID no-rule status=NATIVE: PASS\n");
        }
    }
    return passed;
}

static BOOL ValidateCpuidBatch(HANDLE device)
{
    HVLAB_CPUID_BATCH_REQUEST request;
    HVLAB_CPUID_BATCH_RESULT result;
    DWORD bytes = 0;
    ZeroMemory(&request, sizeof(request));
    ZeroMemory(&result, sizeof(result));
    request.Version = HVLAB_CPUID_BATCH_VERSION;
    request.Count = 3U;
    request.Requests[0].Leaf = 0U;
    request.Requests[1].Leaf = 1U;
    request.Requests[2].Leaf = 7U;
    if (!DeviceIoControl(device, IOCTL_HV_CPUID_BATCH,
                         &request, sizeof(request), &result, sizeof(result),
                         &bytes, NULL)) {
        return FALSE;
    }
    return bytes == sizeof(result) && result.Count == request.Count &&
           result.Results[0].Status == HV_IDENTITY_STATUS_EMULATED &&
           result.Results[1].Status == HV_IDENTITY_STATUS_EMULATED &&
           result.Results[2].Status == HV_IDENTITY_STATUS_NATIVE;
}

static BOOL ValidateIdentityValue(HANDLE device, DWORD code, const char* name,
                                  const HVLAB_IDENTITY_VALUE_RULE* rule)
{
    HVLAB_SMBIOS_RESULT result;
    BOOL passed = QueryIdentityValue(device, code, rule->NativeValue, &result) &&
                  result.Status == HV_IDENTITY_STATUS_EMULATED &&
                  result.Value == rule->EmulatedValue &&
                  result.Value != rule->NativeValue;
    printf("%s status=%s native=%016llX expected=%016llX actual=%016llX %s\n",
           name, IdentityStatusName(result.Status),
           (unsigned long long)rule->NativeValue,
           (unsigned long long)rule->EmulatedValue,
           (unsigned long long)result.Value, passed ? "PASS" : "FAIL");
    return passed;
}

static BOOL QueryHicMacStatus(HANDLE device, HVLAB_MAC_STATUS* status);

static BOOL ValidateUnknownIdentityStatus(
    HANDLE device, const HVLAB_IDENTITY_VALUE_RULE* rule)
{
    HVLAB_SMBIOS_RESULT result;
    const UINT64 unmatchedNative = rule->NativeValue ^ 1ULL;
    BOOL passed = QueryIdentityValue(device, HVLAB_IOCTL_SMBIOS,
                                     unmatchedNative, &result) &&
                  result.Status == HV_IDENTITY_STATUS_UNKNOWN &&
                  result.Value == unmatchedNative;
    printf("Handler baseline mismatch status=%s: %s\n",
           IdentityStatusName(result.Status), passed ? "PASS" : "FAIL");
    return passed;
}

static BOOL QueryHicDiskStatus(HANDLE device, HVLAB_DISK_SPOOF_STATUS* status);

static BOOL ValidateHicMac(HANDLE device)
{
    HVLAB_MAC_STATUS status;
    BOOL unicast;
    BOOL nonzero;

    if (!QueryHicMacStatus(device, &status)) {
        printf("HIC MAC status query: FAIL\n");
        return FALSE;
    }

    nonzero = status.MacAddress[0] != 0 || status.MacAddress[1] != 0 ||
              status.MacAddress[2] != 0 || status.MacAddress[3] != 0 ||
              status.MacAddress[4] != 0 || status.MacAddress[5] != 0;
    // Bit 0 of the first octet must be 0 (unicast) and bit 1 must be 0
    // (globally administered) for the vendor OUIs chosen by HIC.
    unicast = (status.MacAddress[0] & 0x03) == 0;

    printf("HIC MAC era=%u mac=%02X-%02X-%02X-%02X-%02X-%02X "
           "unicast=%s nonzero=%s: %s\n",
           status.Era,
           status.MacAddress[0], status.MacAddress[1], status.MacAddress[2],
           status.MacAddress[3], status.MacAddress[4], status.MacAddress[5],
           unicast ? "yes" : "no", nonzero ? "yes" : "no",
           (unicast && nonzero) ? "PASS" : "FAIL");
    return unicast && nonzero;
}

static BOOL ValidateHicDisk(HANDLE device)
{
    HVLAB_DISK_SPOOF_STATUS status;
    BOOL nonEmpty;

    if (!QueryHicDiskStatus(device, &status)) {
        printf("HIC disk status query: FAIL\n");
        return FALSE;
    }

    nonEmpty = status.DiskSerial[0] != '\0';
    printf("HIC disk era=%u serial=%.32s nonEmpty=%s: %s\n",
           status.Era, status.DiskSerial,
           nonEmpty ? "yes" : "no",
           nonEmpty ? "PASS" : "FAIL");
    return nonEmpty;
}

static BOOL MeasureTransformationLatency(HANDLE device, DWORD code,
                                         UINT32 leaf, UINT64 nativeValue,
                                         const char* name, UINT64* samples)
{
    TSC_LATENCY_SUMMARY summary;
    for (UINT32 i = 0; i < IDENTITY_SAMPLES; ++i) {
        UINT64 begin = TscMeasurementBegin();
        BOOL ok;
        if (code == HVLAB_IOCTL_CPUID) {
            HVLAB_CPUID_RESULT result;
            ok = QueryCpuid(device, leaf, 0U, &result);
        } else {
            HVLAB_SMBIOS_RESULT result;
            ok = QueryIdentityValue(device, code, nativeValue, &result);
        }
        samples[i] = TscMeasurementEnd() - begin;
        if (!ok)
            return FALSE;
    }
    if (!SummarizeTsc(samples, IDENTITY_SAMPLES, &summary))
        return FALSE;
    printf("%s transformation latency cycles: min=%llu p50=%llu p99=%llu max=%llu\n",
           name, (unsigned long long)summary.MinimumCycles,
           (unsigned long long)summary.P50Cycles,
           (unsigned long long)summary.P99Cycles,
           (unsigned long long)summary.MaximumCycles);
    return TRUE;
}

static int CmdIdentityTest(HANDLE device)
{
    HVLAB_STATUS driverStatus;
    HVLAB_IDENTITY_PROFILE activeProfile;
    HVLAB_IDENTITY_PROFILE validationProfile;
    LARGE_INTEGER frequency;
    LATENCY_SUMMARY cpuidUs;
    LATENCY_SUMMARY tscUs;
    double* cpuidSamples = NULL;
    double* tscSamples = NULL;
    UINT64* cycleSamples = NULL;
    UINT64 smbiosNative;
    UINT64 smbiosSystemInfo;
    UINT64 pciNative;
    UINT64 edidNative;
    double drift;
    BOOL passed = TRUE;

    if (!QueryStatus(device, &driverStatus) ||
        !QueryPerformanceFrequency(&frequency) ||
        !ReadSmbiosNativeValue(&smbiosNative) ||
        !ReadSmbiosNativeValueViaSystemFirmwareTableInformation(&smbiosSystemInfo) ||
        !ReadPciNativeValue(&pciNative) ||
        !ReadEdidNativeValue(&edidNative) ||
        !GetIdentityProfile(device, &activeProfile)) {
        fprintf(stderr, "identitytest: prerequisite query failed\n");
        return 1;
    }
    if (activeProfile.Generation == UINT64_MAX) {
        fprintf(stderr, "identitytest: profile generation exhausted\n");
        return 1;
    }

    BuildValidationIdentityProfile(&validationProfile,
                                   activeProfile.Generation + 1ULL,
                                   smbiosNative, pciNative, edidNative);
    if (!SelectIdentityProfile(device, &validationProfile) ||
        !GetIdentityProfile(device, &activeProfile)) {
        fprintf(stderr, "identitytest: profile activation/readback failed\n");
        return 1;
    }
    if (memcmp(&activeProfile, &validationProfile, sizeof(activeProfile)) != 0) {
        fprintf(stderr, "identitytest: active profile readback mismatch\n");
        return 1;
    }
    printf("Active profile id=0x%08X generation=%llu CPUID=%u "
           "SMBIOS=%u PCI=%u EDID=%u\n",
           activeProfile.ProfileId,
           (unsigned long long)activeProfile.Generation,
           activeProfile.CpuidRuleCount,
           activeProfile.SmbiosRule.Flags == HVLAB_IDENTITY_RULE_ENABLED,
           activeProfile.PciRule.Flags == HVLAB_IDENTITY_RULE_ENABLED,
           activeProfile.EdidRule.Flags == HVLAB_IDENTITY_RULE_ENABLED);

    passed = ValidateCpuidProfile(device, &activeProfile) && passed;
    {
        BOOL batchPassed = ValidateCpuidBatch(device);
        printf("CPUID batch status differentiation: %s\n",
               batchPassed ? "PASS" : "FAIL");
        passed = batchPassed && passed;
    }
    passed = ValidateIdentityValue(device, HVLAB_IOCTL_SMBIOS, "SMBIOS",
                                   &activeProfile.SmbiosRule) && passed;
    {
        UINT64 smbiosAfterGetSystemFirmwareTable = 0;
        UINT64 smbiosAfterSystemInfo = 0;
        BOOL systemInfoChanged = FALSE;
        BOOL systemInfoConsistent = FALSE;

        if (!ReadSmbiosNativeValue(&smbiosAfterGetSystemFirmwareTable) ||
            !ReadSmbiosNativeValueViaSystemFirmwareTableInformation(&smbiosAfterSystemInfo)) {
            printf("SMBIOS SystemFirmwareTableInformation status=UNKNOWN: post-profile read failed FAIL\n");
            passed = FALSE;
        } else {
            systemInfoChanged = (smbiosAfterSystemInfo != smbiosNative);
            systemInfoConsistent = (smbiosAfterSystemInfo == smbiosAfterGetSystemFirmwareTable);
            printf("SMBIOS SystemFirmwareTableInformation status=%s native=%016llX actual=%016llX getSystemFirmwareTable=%016llX %s\n",
                   systemInfoChanged ? "EMULATED" : "NATIVE",
                   (unsigned long long)smbiosNative,
                   (unsigned long long)smbiosAfterSystemInfo,
                   (unsigned long long)smbiosAfterGetSystemFirmwareTable,
                   (systemInfoChanged && systemInfoConsistent) ? "PASS" : "FAIL");
            if (!systemInfoChanged || !systemInfoConsistent)
                passed = FALSE;
        }
    }
    passed = ValidateIdentityValue(device, HVLAB_IOCTL_PCI, "PCI",
                                   &activeProfile.PciRule) && passed;
    passed = ValidateIdentityValue(device, HVLAB_IOCTL_EDID, "EDID",
                                   &activeProfile.EdidRule) && passed;
    passed = ValidateUnknownIdentityStatus(device, &activeProfile.SmbiosRule) &&
             passed;
    passed = ValidateHicMac(device) && passed;
    passed = ValidateHicDisk(device) && passed;

    cycleSamples = (UINT64*)HeapAlloc(GetProcessHeap(), 0,
                                      IDENTITY_SAMPLES * sizeof(cycleSamples[0]));
    cpuidSamples = (double*)HeapAlloc(GetProcessHeap(), 0,
                                      IDENTITY_SAMPLES * sizeof(cpuidSamples[0]));
    tscSamples = (double*)HeapAlloc(GetProcessHeap(), 0,
                                    IDENTITY_SAMPLES * sizeof(tscSamples[0]));
    if (cycleSamples == NULL || cpuidSamples == NULL || tscSamples == NULL) {
        passed = FALSE;
    } else {
        passed = MeasureTransformationLatency(device, HVLAB_IOCTL_CPUID, 1U, 0,
                                              "CPUID", cycleSamples) && passed;
        passed = MeasureTransformationLatency(device, HVLAB_IOCTL_SMBIOS, 0U,
                                              activeProfile.SmbiosRule.NativeValue,
                                              "SMBIOS", cycleSamples) && passed;
        passed = MeasureTransformationLatency(device, HVLAB_IOCTL_PCI, 0U,
                                              activeProfile.PciRule.NativeValue,
                                              "PCI", cycleSamples) && passed;
        passed = MeasureTransformationLatency(device, HVLAB_IOCTL_EDID, 0U,
                                              activeProfile.EdidRule.NativeValue,
                                              "EDID", cycleSamples) && passed;

        ZeroMemory(&cpuidUs, sizeof(cpuidUs));
        ZeroMemory(&tscUs, sizeof(tscUs));
        if (!MeasureCpuidLatency(device, cpuidSamples, IDENTITY_SAMPLES, frequency) ||
            !Summarize(cpuidSamples, IDENTITY_SAMPLES, &cpuidUs)) {
            passed = FALSE;
        } else {
            drift = MeasureCrossCoreDrift(device, frequency);
            if (driverStatus.TscFrequencyHz != 0) {
                if (!MeasureTscReadLatency(tscSamples, IDENTITY_SAMPLES,
                                          driverStatus.TscFrequencyHz) ||
                    !Summarize(tscSamples, IDENTITY_SAMPLES, &tscUs)) {
                    passed = FALSE;
                }
                printf("Control path us: p50=%.3f p99=%.3f; TSC-read us: "
                       "p50=%.3f p99=%.3f; cross-core drift us=%.3f\n",
                       cpuidUs.P50Us, cpuidUs.P99Us,
                       tscUs.P50Us, tscUs.P99Us, drift);
                if (tscUs.P99Us >= 500.0)
                    passed = FALSE;
            } else {
                printf("Control path us: p50=%.3f p99=%.3f; "
                       "TSC frequency unavailable; cross-core drift us=%.3f\n",
                       cpuidUs.P50Us, cpuidUs.P99Us, drift);
            }
            if (cpuidUs.P99Us >= 500.0 || drift >= 300.0)
                passed = FALSE;
        }
    }

    passed = ProbeGuestVisibleIdentity(TRUE) && passed;
    if (tscSamples != NULL) HeapFree(GetProcessHeap(), 0, tscSamples);
    if (cpuidSamples != NULL) HeapFree(GetProcessHeap(), 0, cpuidSamples);
    if (cycleSamples != NULL) HeapFree(GetProcessHeap(), 0, cycleSamples);
    printf("identitytest: %s\n", passed ? "PASS" : "FAIL");
    return passed ? 0 : 1;
}

static int CmdIdentityMutation(HANDLE device, UINT32 iterations)
{
    HVLAB_IDENTITY_PROFILE active;
    HVLAB_IDENTITY_PROFILE candidate;
    HVLAB_IDENTITY_PROFILE readback;
    UINT64 smbiosNative;
    UINT64 pciNative;
    UINT64 edidNative;

    if (iterations == 0U || iterations > 10000U ||
        !ReadSmbiosNativeValue(&smbiosNative) ||
        !ReadPciNativeValue(&pciNative) ||
        !ReadEdidNativeValue(&edidNative) ||
        !GetIdentityProfile(device, &active)) {
        return 1;
    }

    for (UINT32 i = 0; i < iterations; ++i) {
        if (active.Generation == UINT64_MAX)
            return 1;
        BuildValidationIdentityProfile(&candidate, active.Generation + 1ULL,
                                       smbiosNative, pciNative, edidNative);
        candidate.ProfileId ^= i + 1U;
        if (!SelectIdentityProfile(device, &candidate) ||
            !GetIdentityProfile(device, &readback) ||
            memcmp(&candidate, &readback, sizeof(candidate)) != 0) {
            fprintf(stderr, "identity mutation failed at iteration %u\n", i + 1U);
            return 1;
        }
        active = readback;
    }

    printf("identity mutation: PASS (transitions=%u failures=0 generation=%llu)\n",
           iterations, (unsigned long long)active.Generation);
    return 0;
}

static BOOL StressCpuid(HANDLE device, UINT32 iterations)
{
    HVLAB_CPUID_RESULT result;
    for (UINT32 i = 0; i < iterations; ++i) {
        if (!QueryCpuid(device, i & 1U, 0, &result))
            return FALSE;
    }
    return TRUE;
}

static BOOL StressMsrProfile(HANDLE device, UINT32 iterations)
{
    HVLAB_STATUS status;
    if (!QueryStatus(device, &status))
        return FALSE;
    for (UINT32 i = 0; i < iterations; ++i) {
        if (!ApplyNativeTscProfile(device, status.ConfigGeneration + i + 1ULL))
            return FALSE;
    }
    return TRUE;
}

static int CmdStress(HANDLE device, const char* target)
{
    BOOL ok = TRUE;
    if (_stricmp(target, "cpuid") == 0)
        ok = StressCpuid(device, 10000U);
    else if (_stricmp(target, "msr") == 0)
        ok = StressMsrProfile(device, 100U);
    else if (_stricmp(target, "pci") == 0) {
        for (UINT32 i = 0; ok && i < 100U; ++i) ok = ProbePci(FALSE);
    } else if (_stricmp(target, "smbios") == 0) {
        for (UINT32 i = 0; ok && i < 100U; ++i) ok = ProbeSmbios(FALSE);
    } else if (_stricmp(target, "edid") == 0) {
        for (UINT32 i = 0; ok && i < 100U; ++i) ok = ProbeEdid(FALSE);
    } else {
        fprintf(stderr, "Unknown stress target: %s\n", target);
        return 1;
    }
    printf("stress %s: %s\n", target, ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}

static int CmdPreflight(HANDLE device, UINT32 iterations)
{
    for (UINT32 i = 0; i < iterations; ++i) {
        HVLAB_STATUS status;
        HVLAB_CPUID_RESULT cpuid;
        if (!QueryTestSupport(device, FALSE) ||
            !QueryStatus(device, &status) ||
            !QueryCpuid(device, 1, 0, &cpuid) ||
            !ProbeGuestVisibleIdentity(FALSE)) {
            printf("preflight iteration %u: FAIL\n", i + 1U);
            return 1;
        }
    }
    printf("preflight %u: PASS\n", iterations);
    return 0;
}

static int CmdSmoke(HANDLE device, UINT32 iterations)
{
    HVLAB_STATUS status;
    if (!QueryStatus(device, &status) || status.ActiveProcessorCount < 2U)
        return 1;
    for (UINT32 i = 0; i < iterations; ++i) {
        UINT32 targetCpu = 1U + (i % (status.ActiveProcessorCount - 1U));
        if (!LaunchProbe(device, targetCpu, TRUE)) {
            printf("smoke iteration %u: FAIL\n", i + 1U);
            return 1;
        }
    }
    printf("smoke %u: PASS\n", iterations);
    return 0;
}

static DWORD WINAPI ConcurrencyWorker(LPVOID parameter)
{
    CONCURRENCY_CONTEXT* context = (CONCURRENCY_CONTEXT*)parameter;
    HANDLE device = OpenDevice();
    if (device == INVALID_HANDLE_VALUE) {
        context->Failures = context->Iterations;
        return 1;
    }
    for (UINT32 i = 0; i < context->Iterations; ++i) {
        UINT32 mode = context->Index % 4U;
        if (mode == 0U) {
            __declspec(align(64)) HVLAB_BOOT_STATUS bootStatus;
            LONG64 observedTimestamp;

            if (!QueryBootStatus(device, IOCTL_HV_BOOT_QUERY, &bootStatus) ||
                !bootStatus.Initialized || !bootStatus.SVMEnabled ||
                !bootStatus.NPTEnabled || !bootStatus.NPTPoolReady ||
                bootStatus.FirstBootTimestamp == 0) {
                ++context->Failures;
                continue;
            }
            observedTimestamp = InterlockedCompareExchange64(
                &g_ConcurrencyBootTimestamp,
                (LONG64)bootStatus.FirstBootTimestamp,
                0);
            if (observedTimestamp != 0 &&
                observedTimestamp != (LONG64)bootStatus.FirstBootTimestamp) {
                ++context->Failures;
            }
        } else if (mode == 1U) {
            HV_TACTICAL_INJECT_ANOMALY_RESULT tacticalResult;
            UINT32 type = (i + context->Index) % HV_TACTICAL_ANOMALY_TYPE_COUNT;
            if (!TacticalInjectRaw(device, type, 1, &tacticalResult))
                ++context->Failures;
        } else if (mode == 2U) {
            HVLAB_CPUID_RESULT result;
            if (!QueryCpuid(device, 1, 0, &result))
                ++context->Failures;
        } else {
            HVLAB_MSR_TSC_RESULT result;
            if (!QueryMsrTscControl(device, HVLAB_MSR_TSC_OPERATION_QUERY,
                                    0, &result)) {
                ++context->Failures;
            }
        }
    }
    CloseHandle(device);
    return context->Failures == 0 ? 0 : 1;
}

static int CmdConcurrency(UINT32 threadCount)
{
    HANDLE* threads;
    CONCURRENCY_CONTEXT* contexts;
    UINT32 failures = 0;
    if (threadCount == 0 || threadCount > 64U)
        return 1;
    InterlockedExchange64(&g_ConcurrencyBootTimestamp, 0);
    threads = (HANDLE*)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY,
                                 threadCount * sizeof(HANDLE));
    contexts = (CONCURRENCY_CONTEXT*)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY,
                          threadCount * sizeof(CONCURRENCY_CONTEXT));
    if (threads == NULL || contexts == NULL) {
        if (threads != NULL) HeapFree(GetProcessHeap(), 0, threads);
        if (contexts != NULL) HeapFree(GetProcessHeap(), 0, contexts);
        return 1;
    }
    for (UINT32 i = 0; i < threadCount; ++i) {
        contexts[i].Index = i;
        contexts[i].Iterations = CONCURRENCY_ITERATIONS;
        contexts[i].Failures = 0;
        threads[i] = CreateThread(NULL, 0, ConcurrencyWorker, &contexts[i], 0, NULL);
        if (threads[i] == NULL) {
            ++failures;
            contexts[i].Failures = contexts[i].Iterations;
        }
    }
    for (UINT32 i = 0; i < threadCount; ++i) {
        if (threads[i] != NULL && WaitForSingleObject(threads[i], 120000U) != WAIT_OBJECT_0)
            ++failures;
    }
    for (UINT32 i = 0; i < threadCount; ++i) {
        failures += contexts[i].Failures;
        if (threads[i] != NULL) CloseHandle(threads[i]);
    }
    HeapFree(GetProcessHeap(), 0, contexts);
    HeapFree(GetProcessHeap(), 0, threads);
    printf("concurrency %u: %s (boot+cpuid+msr+tactical, operations=%u failures=%u)\n",
           threadCount, failures == 0 ? "PASS" : "FAIL",
           threadCount * CONCURRENCY_ITERATIONS, failures);
    return failures == 0 ? 0 : 1;
}

static DWORD WINAPI PhaseFConcurrencyWorker(LPVOID parameter)
{
    CONCURRENCY_CONTEXT* c = (CONCURRENCY_CONTEXT*)parameter;
    HANDLE d = OpenDevice();
    UINT32 i;
    if (d == INVALID_HANDLE_VALUE) { c->Failures = c->Iterations; return 1; }
    for (i = 0; i < c->Iterations; ++i) {
        HVLAB_PHASEF_REPORT r;
        if (!PhaseFControl(d, HVLAB_PHASEF_OPERATION_QUERY, 0, 0, 0, 0, 0, 0, &r)) ++c->Failures;
    }
    CloseHandle(d);
    return c->Failures == 0 ? 0 : 1;
}

static int CmdPhaseFConcurrency(VOID)
{
    HANDLE threads[8] = {0};
    CONCURRENCY_CONTEXT c[8] = {0};
    UINT32 failures = 0;
    UINT32 i;
    for (i = 0; i < 8; ++i) {
        c[i].Iterations = CONCURRENCY_ITERATIONS;
        threads[i] = CreateThread(NULL, 0, PhaseFConcurrencyWorker, &c[i], 0, NULL);
        if (!threads[i]) c[i].Failures = c[i].Iterations;
    }
    for (i = 0; i < 8; ++i) {
        if (threads[i] && WaitForSingleObject(threads[i], 120000U) != WAIT_OBJECT_0) ++failures;
    }
    for (i = 0; i < 8; ++i) {
        failures += c[i].Failures;
        if (threads[i]) CloseHandle(threads[i]);
    }
    printf("phasef concurrency: %s (threads=8 operations=8000 failures=%u)\n",
           failures ? "FAIL" : "PASS", failures);
    return failures ? 1 : 0;
}

static BOOL PhaseFEdgeGuards(HANDLE device)
{
    HVLAB_PHASEF_REQUEST q;
    HVLAB_PHASEF_REPORT r;
    DWORD bytes = 0;
    DWORD error;
    BOOL ok;
    ZeroMemory(&q, sizeof(q));
    q.Version = HVLAB_PHASEF_VERSION + 1U;
    q.Size = sizeof(q);
    q.Operation = HVLAB_PHASEF_OPERATION_QUERY;
    ok = DeviceIoControl(device, IOCTL_HV_PHASEF_CONTROL, &q, sizeof(q),
                         &r, sizeof(r), &bytes, NULL);
    if (ok || GetLastError() != ERROR_INVALID_PARAMETER) return FALSE;
    q.Version = HVLAB_PHASEF_VERSION;
    q.Size--;
    ok = DeviceIoControl(device, IOCTL_HV_PHASEF_CONTROL, &q, sizeof(q),
                         &r, sizeof(r), &bytes, NULL);
    error = ok ? ERROR_SUCCESS : GetLastError();
    printf("phasef edge guards: %s\n",
           (!ok && error == ERROR_INVALID_PARAMETER) ? "PASS" : "FAIL");
    return !ok && error == ERROR_INVALID_PARAMETER;
}

static int CmdPhaseFValidate(HANDLE device)
{
    HVLAB_PHASEF_REPORT r;
    UINT32 i;
    int failures = 0;
    if (!PhaseFControl(device, HVLAB_PHASEF_OPERATION_QUERY, 0, 0, 0, 0, 0, 0, &r)) return 1;
    if (!PhaseFControl(device, HVLAB_PHASEF_OPERATION_APPLY_CONFIG,
                       r.ConfigGeneration + 1, HVLAB_PHASEF_PROFILE_DIAGNOSTIC,
                       HVLAB_PHASEF_LOG_ALL_NPF, 10, 2, 2, &r)) return 1;
    if (!PhaseFControl(device, HVLAB_PHASEF_OPERATION_RESET_TELEMETRY,
                       0, 0, 0, 0, 0, 0, &r)) return 1;
    for (i = 0; i < 3; ++i) if (!RunNptValidation(device)) ++failures;
    if (!PhaseFEdgeGuards(device)) ++failures;
    failures += CmdPhaseFConcurrency();
    if (!PhaseFControl(device, HVLAB_PHASEF_OPERATION_VALIDATE,
                       0, 0, 0, 0, 0, 0, &r)) ++failures;
    PrintPhaseFReport(&r);
    if (r.Status < 0 || r.ValidationMask != HVLAB_PHASEF_VALIDATE_REQUIRED) ++failures;
    if (!PrintPhaseFEvents(device, 0)) ++failures;
    printf("phasef validation: %s (failures=%d)\n", failures ? "FAIL" : "PASS", failures);
    return failures ? 1 : 0;
}

static int CmdPhaseFStress(HANDLE device, UINT32 seconds)
{
    ULONGLONG deadline;
    UINT64 operations = 0;
    UINT32 failures = 0;
    HVLAB_PHASEF_REPORT r;
    if (seconds == 0 || seconds > 3600) return 1;
    failures += (UINT32)CmdPhaseFConcurrency();
    deadline = GetTickCount64() + ((ULONGLONG)seconds * 1000ULL);
    do {
        if (!PhaseFControl(device, HVLAB_PHASEF_OPERATION_QUERY,
                           0, 0, 0, 0, 0, 0, &r)) ++failures;
        ++operations;
    } while (GetTickCount64() < deadline);
    if (!PhaseFControl(device, HVLAB_PHASEF_OPERATION_SYNCHRONIZE,
                       0, 0, 0, 0, 0, 0, &r)) ++failures;
    PrintPhaseFReport(&r);
    printf("phasef stress: %s (seconds=%u queries=%llu failures=%u)\n",
           failures ? "FAIL" : "PASS", seconds,
           (unsigned long long)operations, failures);
    return failures ? 1 : 0;
}

static int CmdPhaseF(HANDLE d, int argc, char** argv)
{
    HVLAB_PHASEF_REPORT r;
    UINT32 op = HVLAB_PHASEF_OPERATION_QUERY;
    if (argc < 3) return 1;
    if (_stricmp(argv[2], "validate") == 0 && argc == 3) return CmdPhaseFValidate(d);
    if (_stricmp(argv[2], "events") == 0 && argc == 3) return PrintPhaseFEvents(d, 0) ? 0 : 1;
    if (_stricmp(argv[2], "stress") == 0 && argc == 4)
        return CmdPhaseFStress(d, (UINT32)strtoul(argv[3], NULL, 0));
    if (_stricmp(argv[2], "config") == 0 && argc == 8) {
        if (!PhaseFControl(d, HVLAB_PHASEF_OPERATION_QUERY, 0, 0, 0, 0, 0, 0, &r)) return 1;
        if (!PhaseFControl(d, HVLAB_PHASEF_OPERATION_APPLY_CONFIG, r.ConfigGeneration + 1,
                           (UINT32)strtoul(argv[3], NULL, 0),
                           (UINT32)strtoul(argv[4], NULL, 0),
                           (UINT32)strtoul(argv[5], NULL, 0),
                           (UINT32)strtoul(argv[6], NULL, 0),
                           (UINT32)strtoul(argv[7], NULL, 0), &r)) return 1;
        PrintPhaseFReport(&r);
        return r.Status < 0 ? 1 : 0;
    }
    if (argc != 3) return 1;
    if (_stricmp(argv[2], "sync") == 0) op = HVLAB_PHASEF_OPERATION_SYNCHRONIZE;
    else if (_stricmp(argv[2], "teardown") == 0) op = HVLAB_PHASEF_OPERATION_SECURE_TEARDOWN;
    else if (_stricmp(argv[2], "query") != 0) return 1;
    if (!PhaseFControl(d, op, 0, 0, 0, 0, 0, 0, &r)) return 1;
    PrintPhaseFReport(&r);
    return r.Status < 0 ? 1 : 0;
}

static BOOL PhaseGControl(
    HANDLE device,
    UINT32 operation,
    UINT32 path,
    UINT32 sampleCount,
    HVLAB_PHASEG_RESULT* result)
{
    HVLAB_PHASEG_REQUEST request;
    DWORD bytes = 0;

    ZeroMemory(&request, sizeof(request));
    ZeroMemory(result, sizeof(*result));
    request.Version = HVLAB_PHASEG_VERSION;
    request.Size = sizeof(request);
    request.Operation = operation;
    request.Path = path;
    request.SampleCount = sampleCount;
    if (!DeviceIoControl(device, IOCTL_HV_PHASEG_PERFORMANCE,
                         &request, sizeof(request), result, sizeof(*result),
                         &bytes, NULL)) {
        fprintf(stderr, "phaseg control failed: operation=%u error=%lu\n",
                operation, GetLastError());
        return FALSE;
    }
    if (bytes != sizeof(*result) ||
        result->Version != HVLAB_PHASEG_VERSION ||
        result->Size != sizeof(*result)) {
        fprintf(stderr, "phaseg result contract mismatch: bytes=%lu version=%u size=%u\n",
                bytes, result->Version, result->Size);
        return FALSE;
    }
    return TRUE;
}

static double PhaseGCyclesToUs(UINT64 cycles, UINT64 frequency)
{
    if (frequency == 0)
        return 0.0;
    return ((double)cycles * 1000000.0) / (double)frequency;
}

static VOID PrintPhaseGReport(const HVLAB_PHASEG_RESULT* result)
{
    UINT32 path;
    UINT32 lockId;

    printf("{\"event\":\"performance_monitoring\",\"status\":%ld,"
           "\"tsc_hz\":%llu,\"alignment_mask\":\"0x%llX\","
           "\"alignment_required\":\"0x%llX\",\"alignment_ok\":%s}\n",
           (long)result->Status,
           (unsigned long long)result->TscFrequencyHz,
           (unsigned long long)result->CacheAlignmentMask,
           (unsigned long long)result->CacheAlignmentRequiredMask,
           result->CacheAlignmentMask == result->CacheAlignmentRequiredMask
               ? "true" : "false");
    for (path = 0; path < HVLAB_PHASEG_PATH_COUNT; ++path) {
        const HVLAB_PHASEG_PATH_RESULT* telemetry = &result->Paths[path];
        printf("{\"event\":\"latency_distribution\",\"path\":\"%s\","
               "\"samples\":%llu,\"p50_cycles\":%llu,"
               "\"p95_cycles\":%llu,\"p99_cycles\":%llu,"
               "\"p50_us\":%.6f,\"p95_us\":%.6f,\"p99_us\":%.6f,"
               "\"min_cycles\":%llu,\"max_cycles\":%llu,"
               "\"snapshot_flags\":%u}\n",
               path == HVLAB_PHASEG_PATH_CPUID ? "cpuid" : "msr",
               (unsigned long long)telemetry->SampleCount,
               (unsigned long long)telemetry->P50Cycles,
               (unsigned long long)telemetry->P95Cycles,
               (unsigned long long)telemetry->P99Cycles,
               PhaseGCyclesToUs(telemetry->P50Cycles,
                                result->TscFrequencyHz),
               PhaseGCyclesToUs(telemetry->P95Cycles,
                                result->TscFrequencyHz),
               PhaseGCyclesToUs(telemetry->P99Cycles,
                                result->TscFrequencyHz),
               (unsigned long long)telemetry->MinimumCycles,
               (unsigned long long)telemetry->MaximumCycles,
               telemetry->Flags);
    }
    for (lockId = 0; lockId < HVLAB_PHASEG_LOCK_COUNT; ++lockId) {
        const HVLAB_PHASEG_LOCK_RESULT* lock = &result->Locks[lockId];
        printf("{\"event\":\"lock_optimization\",\"lock_id\":%u,"
               "\"acquisitions\":%llu,\"contentions\":%llu,"
               "\"wait_cycles\":%llu,\"max_wait_cycles\":%llu}\n",
               lockId,
               (unsigned long long)lock->AcquisitionCount,
               (unsigned long long)lock->ContentionCount,
               (unsigned long long)lock->WaitCycles,
               (unsigned long long)lock->MaximumWaitCycles);
    }
}

static int CmdPhaseGBench(HANDLE device, UINT32 trials, UINT32 samples)
{
    UINT32 path;
    UINT32 trial;
    UINT32 failures = 0;
    double worstCpuidP99Us = 0.0;
    double worstMsrP99Us = 0.0;

    if (trials < 10U || trials > 100U || samples < 10000U ||
        samples > HVLAB_PHASEG_MAX_SAMPLES) {
        fprintf(stderr, "phaseg bench requires 10..100 trials and 10000..100000 samples\n");
        return 1;
    }

    for (path = 0; path < HVLAB_PHASEG_PATH_COUNT; ++path) {
        for (trial = 1; trial <= trials; ++trial) {
            HVLAB_PHASEG_RESULT before;
            HVLAB_PHASEG_RESULT after;
            const HVLAB_PHASEG_PATH_RESULT* telemetry;
            double p50Us;
            double p95Us;
            double p99Us;
            double limitUs = path == HVLAB_PHASEG_PATH_CPUID ? 100.0 : 50.0;

            if (!PhaseGControl(device, HVLAB_PHASEG_OPERATION_RESET,
                               0, 0, &before) || before.Status < 0) {
                ++failures;
                continue;
            }
            if (!PhaseGControl(device, HVLAB_PHASEG_OPERATION_RUN,
                               path, samples, &after) || after.Status < 0) {
                ++failures;
                continue;
            }
            telemetry = &after.Paths[path];
            p50Us = PhaseGCyclesToUs(telemetry->P50Cycles,
                                     after.TscFrequencyHz);
            p95Us = PhaseGCyclesToUs(telemetry->P95Cycles,
                                     after.TscFrequencyHz);
            p99Us = PhaseGCyclesToUs(telemetry->P99Cycles,
                                     after.TscFrequencyHz);
            if (telemetry->SampleCount < samples || telemetry->Flags != 0 ||
                after.TscFrequencyHz == 0 ||
                after.CacheAlignmentMask != after.CacheAlignmentRequiredMask ||
                p99Us >= limitUs) {
                ++failures;
            }
            if (path == HVLAB_PHASEG_PATH_CPUID && p99Us > worstCpuidP99Us)
                worstCpuidP99Us = p99Us;
            if (path == HVLAB_PHASEG_PATH_MSR && p99Us > worstMsrP99Us)
                worstMsrP99Us = p99Us;

            printf("{\"event\":\"latency_trial\",\"path\":\"%s\","
                   "\"trial\":%u,\"requested_samples\":%u,"
                   "\"observed_samples\":%llu,\"p50_us\":%.6f,"
                   "\"p95_us\":%.6f,\"p99_us\":%.6f,"
                   "\"sla_us\":%.3f,\"result\":\"%s\"}\n",
                   path == HVLAB_PHASEG_PATH_CPUID ? "cpuid" : "msr",
                   trial, samples,
                   (unsigned long long)telemetry->SampleCount,
                   p50Us, p95Us, p99Us, limitUs,
                   p99Us < limitUs && telemetry->SampleCount >= samples &&
                   telemetry->Flags == 0 ? "PASS" : "FAIL");
        }
    }

    {
        HVLAB_PHASEG_RESULT finalResult;
        HVLAB_PHASEG_RESULT scratchResult;
        BOOLEAN populated = PhaseGControl(
            device, HVLAB_PHASEG_OPERATION_RESET, 0, 0, &scratchResult) &&
            scratchResult.Status >= 0 &&
            PhaseGControl(device, HVLAB_PHASEG_OPERATION_RUN,
                          HVLAB_PHASEG_PATH_CPUID, samples, &scratchResult) &&
            scratchResult.Status >= 0 &&
            PhaseGControl(device, HVLAB_PHASEG_OPERATION_RUN,
                          HVLAB_PHASEG_PATH_MSR, samples, &finalResult) &&
            finalResult.Status >= 0;
        if (populated) {
            if (finalResult.Paths[HVLAB_PHASEG_PATH_CPUID].SampleCount < samples ||
                finalResult.Paths[HVLAB_PHASEG_PATH_MSR].SampleCount < samples)
                ++failures;
            PrintPhaseGReport(&finalResult);
        } else {
            ++failures;
        }
    }
    printf("phaseg latency benchmark: %s (trials=%u samples_per_trial=%u "
           "cpuid_worst_p99_us=%.6f msr_worst_p99_us=%.6f failures=%u)\n",
           failures == 0 ? "PASS" : "FAIL", trials, samples,
           worstCpuidP99Us, worstMsrP99Us, failures);
    return failures == 0 ? 0 : 1;
}

static int CmdPhaseG(HANDLE device, int argc, char** argv)
{
    HVLAB_PHASEG_RESULT result;

    if (argc < 3)
        return 1;
    if (_stricmp(argv[2], "query") == 0 && argc == 3) {
        if (!PhaseGControl(device, HVLAB_PHASEG_OPERATION_QUERY,
                           0, 0, &result))
            return 1;
        PrintPhaseGReport(&result);
        return result.Status < 0 ? 1 : 0;
    }
    if (_stricmp(argv[2], "reset") == 0 && argc == 3) {
        if (!PhaseGControl(device, HVLAB_PHASEG_OPERATION_RESET,
                           0, 0, &result))
            return 1;
        PrintPhaseGReport(&result);
        return result.Status < 0 ? 1 : 0;
    }
    if (_stricmp(argv[2], "bench") == 0) {
        UINT32 trials = argc >= 4 ? (UINT32)strtoul(argv[3], NULL, 0) : 10U;
        UINT32 samples = argc >= 5 ? (UINT32)strtoul(argv[4], NULL, 0) : 10000U;
        if (argc > 5)
            return 1;
        return CmdPhaseGBench(device, trials, samples);
    }
    return 1;
}

static int CmdPhaseCStress(HANDLE device)
{
    HVLAB_STATUS before;
    HVLAB_STATUS after;
    int failures = 0;

    if (CmdTacticalReset(device, TRUE) != 0)
        return 1;
    if (!QueryStatus(device, &before) || before.TscFrequencyHz == 0) {
        fprintf(stderr, "phasec stress: telemetry precondition failed\n");
        return 1;
    }

    failures += CmdConcurrency(8U);
    failures += CmdPreflight(device, 25U);
    failures += CmdSmoke(device, 10U);

    if (!QueryStatus(device, &after) || after.VmExitCount <= before.VmExitCount) {
        fprintf(stderr, "phasec stress: VmExitCount did not advance\n");
        ++failures;
    } else {
        printf("phasec stress: VmExitCount %llu -> %llu\n",
               (unsigned long long)before.VmExitCount,
               (unsigned long long)after.VmExitCount);
    }
    if (CmdTacticalReset(device, TRUE) != 0)
        ++failures;
    if (!QueryStatus(device, &after) ||
        after.TacticalFsmState != HV_TACTICAL_FSM_DORMANT ||
        after.TacticalTotalAnomalyCount != 0) {
        fprintf(stderr, "phasec stress: final DORMANT baseline validation failed\n");
        ++failures;
    }

    printf("phasec stress: %s (failures=%d)\n",
           failures == 0 ? "PASS" : "FAIL", failures);
    return failures == 0 ? 0 : 1;
}

static UINT64 DefaultLaunchBitmap(UINT32 cpuCount)
{
    UINT64 bitmap = 0;
    if (cpuCount > 64U) cpuCount = 64U;
    for (UINT32 cpu = 1; cpu < cpuCount; ++cpu)
        bitmap |= 1ULL << cpu;
    return bitmap;
}

static UINT16 TpmReadBe16(const BYTE* value)
{
    return (UINT16)(((UINT16)value[0] << 8) | value[1]);
}

static UINT32 TpmReadBe32(const BYTE* value)
{
    return ((UINT32)value[0] << 24) | ((UINT32)value[1] << 16) |
           ((UINT32)value[2] << 8) | value[3];
}

static const char* TpmCommandName(UINT32 commandCode)
{
    switch (commandCode) {
    case HVLAB_TPM2_CC_STARTUP: return "TPM2_Startup";
    case HVLAB_TPM2_CC_PCR_EXTEND: return "TPM2_Extend";
    case HVLAB_TPM2_CC_PCR_READ: return "TPM2_ReadPCR";
    case HVLAB_TPM2_CC_GET_RANDOM: return "TPM2_GetRandom";
    default: return "unknown";
    }
}

static BOOL TpmControl(
    HANDLE device,
    DWORD controlCode,
    UINT32 operation,
    UINT32 flags,
    HVLAB_TPM_TELEMETRY* telemetry)
{
    __declspec(align(64)) HVLAB_TPM_REQUEST request;
    DWORD bytes = 0;

    ZeroMemory(&request, sizeof(request));
    ZeroMemory(telemetry, sizeof(*telemetry));
    request.Version = HVLAB_TPM_TELEMETRY_VERSION;
    request.Size = sizeof(request);
    request.Operation = operation;
    request.Flags = flags;
    if (!DeviceIoControl(device, controlCode, &request, sizeof(request),
                         telemetry, sizeof(*telemetry), &bytes, NULL)) {
        fprintf(stderr, "TPM telemetry IOCTL 0x%08lX failed: %lu\n",
                controlCode, GetLastError());
        return FALSE;
    }
    if (bytes != sizeof(*telemetry) ||
        telemetry->Version != HVLAB_TPM_TELEMETRY_VERSION ||
        telemetry->Size != sizeof(*telemetry)) {
        fprintf(stderr, "TPM telemetry ABI mismatch: bytes=%lu version=%u size=%u\n",
                bytes, telemetry->Version, telemetry->Size);
        return FALSE;
    }
    return TRUE;
}

static VOID PrintDigest(const UINT8* digest, UINT32 digestSize)
{
    UINT32 index;
    for (index = 0; index < digestSize; ++index)
        printf("%02X", digest[index]);
}

static VOID PrintTpmReport(const HVLAB_TPM_TELEMETRY* telemetry)
{
    UINT32 index;
    UINT32 validPcrs = 0;
    UINT32 validAuditEntries = 0;
    double p50Us = 0.0;
    double p99Us = 0.0;

    if (telemetry->TscFrequencyHz != 0) {
        p50Us = (double)telemetry->MonitoringLatencyP50Cycles * 1000000.0 /
                  (double)telemetry->TscFrequencyHz;
        p99Us = (double)telemetry->MonitoringLatencyP99Cycles * 1000000.0 /
                  (double)telemetry->TscFrequencyHz;
    }
    for (index = 0; index < HVLAB_TPM_PCR_COUNT; ++index) {
        if (telemetry->PCRValues[index].Valid != 0)
            ++validPcrs;
    }
    for (index = 0; index < HVLAB_TPM_EXTEND_LOG_COUNT; ++index) {
        if (telemetry->ExtendLog[index].Sequence != 0)
            ++validAuditEntries;
    }

    printf("TPM_TELEMETRY version=%u size=%u status=0x%08X tpm=%u ",
           telemetry->Version, telemetry->Size, (UINT32)telemetry->Status,
           telemetry->TPMVersion);
    printf("control_area=0x%016llX locality=%u flags=0x%08X validation=0x%08X\n",
           (unsigned long long)telemetry->ControlAreaPa, telemetry->Locality,
           telemetry->Flags, telemetry->ValidationMask);
    printf("CRB access=%llu read=%llu write=%llu last_pa=0x%016llX ",
           (unsigned long long)telemetry->AccessCount,
           (unsigned long long)telemetry->ReadAccessCount,
           (unsigned long long)telemetry->WriteAccessCount,
           (unsigned long long)telemetry->LastAccessPa);
    printf("last_tsc=%llu latency_p50=%.4f us latency_p99=%.4f us\n",
           (unsigned long long)telemetry->LastTimestamp, p50Us, p99Us);
    printf("COMMAND_AUDIT total=%llu startup=%llu extend=%llu pcr_read=%llu ",
           (unsigned long long)telemetry->CommandCount,
           (unsigned long long)telemetry->StartupCount,
           (unsigned long long)telemetry->ExtendCount,
           (unsigned long long)telemetry->PcrReadCount);
    printf("get_random=%llu last=0x%08X(%s) entries=%u\n",
           (unsigned long long)telemetry->GetRandomCount,
           telemetry->LastCommand, TpmCommandName(telemetry->LastCommand),
           validAuditEntries);

    for (index = 0; index < HVLAB_TPM_PCR_COUNT; ++index) {
        const HVLAB_TPM_PCR_VALUE* pcr = &telemetry->PCRValues[index];
        if (pcr->Valid == 0)
            continue;
        printf("PCR[%02u] alg=0x%04X tsc=%llu value=", pcr->PcrIndex,
               pcr->Algorithm, (unsigned long long)pcr->Timestamp);
        PrintDigest(pcr->Digest, pcr->DigestSize);
        printf("\n");
    }
    for (index = 0; index < HVLAB_TPM_EXTEND_LOG_COUNT; ++index) {
        const HVLAB_TPM_EXTEND_LOG_ENTRY* entry = &telemetry->ExtendLog[index];
        if (entry->Sequence == 0)
            continue;
        printf("AUDIT seq=%u tsc=%llu command=0x%08X(%s) pcr=%u flags=0x%08X\n",
               entry->Sequence, (unsigned long long)entry->Timestamp,
               entry->CommandCode, TpmCommandName(entry->CommandCode),
               entry->PcrIndex, entry->Flags);
    }
    printf("PCR_COVERAGE valid=%u/24\n", validPcrs);
}

typedef TBS_RESULT (WINAPI *PFN_TBS_CONTEXT_CREATE)(
    PCTBS_CONTEXT_PARAMS, PTBS_HCONTEXT);
typedef TBS_RESULT (WINAPI *PFN_TBS_CONTEXT_CLOSE)(TBS_HCONTEXT);
typedef TBS_RESULT (WINAPI *PFN_TBS_SUBMIT_COMMAND)(
    TBS_HCONTEXT, TBS_COMMAND_LOCALITY, TBS_COMMAND_PRIORITY,
    PCBYTE, UINT32, PBYTE, PUINT32);

static BOOL TpmReadPcrsViaTbs(HVLAB_TPM_TELEMETRY* telemetry)
{
    HMODULE module = LoadLibraryW(L"tbs.dll");
    PFN_TBS_CONTEXT_CREATE contextCreate;
    PFN_TBS_CONTEXT_CLOSE contextClose;
    PFN_TBS_SUBMIT_COMMAND submitCommand;
    TBS_CONTEXT_PARAMS2 parameters;
    TBS_HCONTEXT context = NULL;
    TBS_RESULT tbsStatus;
    UINT32 pcrIndex;
    BOOL success = FALSE;
    FARPROC procedure;

    if (!module) {
        fprintf(stderr, "LoadLibrary(tbs.dll) failed: %lu\n", GetLastError());
        return FALSE;
    }
    procedure = GetProcAddress(module, "Tbsi_Context_Create");
    CopyMemory(&contextCreate, &procedure, sizeof(contextCreate));
    procedure = GetProcAddress(module, "Tbsip_Context_Close");
    CopyMemory(&contextClose, &procedure, sizeof(contextClose));
    procedure = GetProcAddress(module, "Tbsip_Submit_Command");
    CopyMemory(&submitCommand, &procedure, sizeof(submitCommand));
    if (!contextCreate || !contextClose || !submitCommand) {
        fprintf(stderr, "tbs.dll API resolution failed\n");
        goto Exit;
    }

    ZeroMemory(&parameters, sizeof(parameters));
    parameters.version = TBS_CONTEXT_VERSION_TWO;
    parameters.includeTpm20 = 1;
    tbsStatus = contextCreate((PCTBS_CONTEXT_PARAMS)&parameters, &context);
    if (tbsStatus != TBS_SUCCESS) {
        fprintf(stderr, "Tbsi_Context_Create failed: 0x%08X\n", tbsStatus);
        goto Exit;
    }

    ZeroMemory(telemetry, sizeof(*telemetry));
    telemetry->Version = HVLAB_TPM_TELEMETRY_VERSION;
    telemetry->Size = sizeof(*telemetry);
    telemetry->TPMVersion = HVLAB_TPM_VERSION_20;
    telemetry->ControlAreaPa = HVLAB_TPM_CONTROL_AREA_PA;
    telemetry->Locality = TBS_COMMAND_LOCALITY_ZERO;
    for (pcrIndex = 0; pcrIndex < HVLAB_TPM_PCR_COUNT; ++pcrIndex) {
        BYTE command[20] = {
            0x80, 0x01, 0x00, 0x00, 0x00, 0x14, 0x00, 0x00, 0x01, 0x7E,
            0x00, 0x00, 0x00, 0x01, 0x00, 0x0B, 0x03, 0x00, 0x00, 0x00
        };
        BYTE response[256];
        UINT32 responseSize = sizeof(response);
        UINT32 packetSize;
        UINT32 responseCode;
        UINT32 selectionCount;
        UINT32 digestCount;
        UINT32 cursor;
        UINT32 selectionIndex;
        UINT16 digestSize;
        LARGE_INTEGER timestamp;
        HVLAB_TPM_PCR_VALUE* pcr = &telemetry->PCRValues[pcrIndex];

        command[17U + (pcrIndex / 8U)] = (BYTE)(1U << (pcrIndex % 8U));
        ZeroMemory(response, sizeof(response));
        tbsStatus = submitCommand(context, TBS_COMMAND_LOCALITY_ZERO,
                                  TBS_COMMAND_PRIORITY_NORMAL,
                                  command, sizeof(command), response,
                                  &responseSize);
        if (tbsStatus != TBS_SUCCESS || responseSize < 22U) {
            fprintf(stderr, "TPM2_PCR_Read PCR %u submit failed: tbs=0x%08X size=%u\n",
                    pcrIndex, tbsStatus, responseSize);
            goto CloseContext;
        }
        packetSize = TpmReadBe32(&response[2]);
        responseCode = TpmReadBe32(&response[6]);
        if (responseCode != 0 || packetSize > responseSize || packetSize < 22U) {
            fprintf(stderr, "TPM2_PCR_Read PCR %u response failed: rc=0x%08X\n",
                    pcrIndex, responseCode);
            goto CloseContext;
        }

        cursor = 14U;
        selectionCount = TpmReadBe32(&response[cursor]);
        cursor += 4U;
        if (selectionCount > 16U)
            goto CloseContext;
        for (selectionIndex = 0; selectionIndex < selectionCount; ++selectionIndex) {
            UINT32 selectSize;
            if (cursor + 3U > packetSize)
                goto CloseContext;
            selectSize = response[cursor + 2U];
            cursor += 3U + selectSize;
            if (cursor > packetSize)
                goto CloseContext;
        }
        if (cursor + 6U > packetSize)
            goto CloseContext;
        digestCount = TpmReadBe32(&response[cursor]);
        cursor += 4U;
        digestSize = TpmReadBe16(&response[cursor]);
        cursor += 2U;
        if (digestCount != 1U || digestSize != HVLAB_TPM_DIGEST_SIZE ||
            cursor + digestSize > packetSize)
            goto CloseContext;

        QueryPerformanceCounter(&timestamp);
        pcr->Version = HVLAB_TPM_TELEMETRY_VERSION;
        pcr->Size = sizeof(*pcr);
        pcr->PcrIndex = pcrIndex;
        pcr->Algorithm = HVLAB_TPM2_ALG_SHA256;
        pcr->DigestSize = digestSize;
        pcr->Timestamp = (UINT64)timestamp.QuadPart;
        CopyMemory(pcr->Digest, &response[cursor], digestSize);
        pcr->Valid = 1;
        telemetry->ExtendLog[pcrIndex].Version = HVLAB_TPM_TELEMETRY_VERSION;
        telemetry->ExtendLog[pcrIndex].Size =
            sizeof(telemetry->ExtendLog[pcrIndex]);
        telemetry->ExtendLog[pcrIndex].Timestamp = (UINT64)timestamp.QuadPart;
        telemetry->ExtendLog[pcrIndex].CommandCode = HVLAB_TPM2_CC_PCR_READ;
        telemetry->ExtendLog[pcrIndex].PcrIndex = pcrIndex;
        telemetry->ExtendLog[pcrIndex].Sequence = pcrIndex + 1U;
        telemetry->ExtendLog[pcrIndex].Flags = HVLAB_TPM_ENTRY_VALID;
        ++telemetry->PcrReadCount;
        ++telemetry->CommandCount;
        telemetry->LastCommand = HVLAB_TPM2_CC_PCR_READ;
    }
    telemetry->Flags = HVLAB_TPM_FLAG_PCR_VALUES_PRESENT |
                       HVLAB_TPM_FLAG_COMMAND_AUDIT_PRESENT;
    telemetry->ValidationMask = HVLAB_TPM_VALIDATE_ABI |
                                HVLAB_TPM_VALIDATE_CRB |
                                HVLAB_TPM_VALIDATE_PCR_0_23 |
                                HVLAB_TPM_VALIDATE_AUDIT_TRAIL;
    telemetry->Status = 0;
    success = TRUE;

CloseContext:
    if (context)
        (VOID)contextClose(context);
Exit:
    FreeLibrary(module);
    return success;
}

static int CmdTpm(HANDLE device, int argc, char** argv)
{
    __declspec(align(64)) HVLAB_TPM_TELEMETRY telemetry;

    if (argc != 3)
        return 1;
    if (_stricmp(argv[2], "query") == 0) {
        if (!TpmControl(device, IOCTL_HV_TPM_TELEMETRY,
                        HVLAB_TPM_OPERATION_QUERY, 0, &telemetry))
            return 1;
        PrintTpmReport(&telemetry);
        return telemetry.Status >= 0 ? 0 : 1;
    }
    if (_stricmp(argv[2], "reset") == 0) {
        if (!TpmControl(device, IOCTL_HV_TPM_RESET,
                        HVLAB_TPM_OPERATION_RESET, 0, &telemetry))
            return 1;
        PrintTpmReport(&telemetry);
        return telemetry.Status >= 0 ? 0 : 1;
    }
    if (_stricmp(argv[2], "validate") == 0) {
        HVLAB_STATUS driverStatus;
        UINT64 bitmap;
        if (!TpmControl(device, IOCTL_HV_TPM_RESET,
                        HVLAB_TPM_OPERATION_RESET,
                        HVLAB_TPM_REQUEST_ARM_VALIDATION, &telemetry))
            return 1;
        if (!QueryStatus(device, &driverStatus))
            return 1;
        bitmap = DefaultLaunchBitmap(driverStatus.ActiveProcessorCount);
        if (bitmap == 0 || !LaunchBitmap(device, bitmap,
                                         HVLAB_PHASEC_MODE_PERSISTENT, 0, TRUE))
            return 1;
        if (!TpmControl(device, IOCTL_HV_TPM_VALIDATE,
                        HVLAB_TPM_OPERATION_VALIDATE, 0, &telemetry))
            return 1;
        PrintTpmReport(&telemetry);
        return telemetry.Status >= 0 ? 0 : 1;
    }
    if (_stricmp(argv[2], "pcr") == 0) {
        if (!TpmReadPcrsViaTbs(&telemetry))
            return 1;
        PrintTpmReport(&telemetry);
        return 0;
    }
    return 1;
}

static VOID PrintSha256(const UINT8* digest)
{
    UINT32 index;
    for (index = 0; index < HVLAB_STATE_SHA256_SIZE; ++index)
        printf("%02X", digest[index]);
}

static BOOL SecureBootControl(
    HANDLE device,
    DWORD controlCode,
    UINT32 operation,
    PVOID output,
    DWORD outputSize)
{
    __declspec(align(64)) HVLAB_SECURE_BOOT_REQUEST request;
    DWORD bytes = 0;

    ZeroMemory(&request, sizeof(request));
    ZeroMemory(output, outputSize);
    request.Version = HVLAB_SECURE_BOOT_VERSION;
    request.Size = sizeof(request);
    request.Operation = operation;
    if (!DeviceIoControl(device, controlCode, &request, sizeof(request),
                         output, outputSize, &bytes, NULL)) {
        fprintf(stderr, "Secure Boot integration IOCTL 0x%08lX failed: %lu\n",
                controlCode, GetLastError());
        return FALSE;
    }
    if (bytes != outputSize) {
        fprintf(stderr, "Secure Boot integration ABI mismatch: got %lu expected %lu\n",
                bytes, outputSize);
        return FALSE;
    }
    return TRUE;
}

static VOID PrintSecureBootReport(const HVLAB_SECURE_BOOT_STATUS* status)
{
    static const char* names[HVLAB_SECURE_BOOT_VARIABLE_COUNT] = {
        "SecureBoot", "SetupMode", "PK", "KEK", "db", "dbx"
    };
    UINT32 index;
    double p50Us = 0.0;
    double p99Us = 0.0;

    if (status->TscFrequencyHz != 0) {
        p50Us = ((double)status->ValidationLatencyP50Cycles * 1000000.0) /
                (double)status->TscFrequencyHz;
        p99Us = ((double)status->ValidationLatencyP99Cycles * 1000000.0) /
                (double)status->TscFrequencyHz;
    }
    printf("secure_boot status=0x%08X enabled=%u setup_mode=%u flags=0x%08X validation=0x%08X\n",
           (UINT32)status->Status, status->SecureBootEnabled, status->SetupMode,
           status->Flags, status->ValidationMask);
    printf("firmware_variable_access mask=0x%08X reads=%llu validations=%llu\n",
           status->VariableAccessMask,
           (unsigned long long)status->VariableReadCount,
           (unsigned long long)status->ValidationCount);
    for (index = 0; index < HVLAB_SECURE_BOOT_VARIABLE_COUNT; ++index) {
        printf("firmware_variable name=%s size=%u attributes=0x%08X logged=%s\n",
               names[index], status->VariableSizes[index],
               status->VariableAttributes[index],
               (status->VariableAccessMask & (1U << index)) != 0 ? "yes" : "no");
    }
    printf("PK_sha256=");
    PrintSha256(status->PKHash);
    printf("\nKEK_sha256=");
    PrintSha256(status->KEKHash);
    printf("\ndb_sha256=");
    PrintSha256(status->dbHash);
    printf("\ndbx_sha256=");
    PrintSha256(status->dbxHash);
    printf("\nsecure_boot_latency p50_cycles=%llu p99_cycles=%llu p50_us=%.3f p99_us=%.3f\n",
           (unsigned long long)status->ValidationLatencyP50Cycles,
           (unsigned long long)status->ValidationLatencyP99Cycles,
           p50Us, p99Us);
}

static int CmdSecureBoot(HANDLE device, int argc, char** argv)
{
    __declspec(align(64)) HVLAB_SECURE_BOOT_STATUS status;
    DWORD controlCode;
    UINT32 operation;

    if (argc != 3)
        return 1;
    if (_stricmp(argv[2], "status") == 0) {
        controlCode = IOCTL_HV_SECURE_BOOT_STATUS;
        operation = HVLAB_SECURE_BOOT_OPERATION_STATUS;
    } else if (_stricmp(argv[2], "verify") == 0) {
        controlCode = IOCTL_HV_SECURE_BOOT_VERIFY;
        operation = HVLAB_SECURE_BOOT_OPERATION_VERIFY;
    } else {
        return 1;
    }
    if (!SecureBootControl(device, controlCode, operation,
                           &status, sizeof(status)))
        return 1;
    PrintSecureBootReport(&status);
    return status.Status >= 0 ? 0 : 1;
}

static VOID PrintFirmwarePcrReport(const HVLAB_FIRMWARE_PCR_STATE* state)
{
    UINT32 index;

    printf("firmware_pcr status=0x%08X flags=0x%08X validation=0x%08X valid_mask=0x%02X extend_count=%u generation=%llu transitions=%llu\n",
           (UINT32)state->Status, state->Flags, state->ValidationMask,
           state->PcrValidMask, state->ExtendCount,
           (unsigned long long)state->Generation,
           (unsigned long long)state->TransitionCount);
    for (index = 0; index < HVLAB_FIRMWARE_PCR_COUNT; ++index) {
        const HVLAB_TPM_PCR_VALUE* pcr = &state->PCRValues[index];
        printf("firmware_pcr index=%u valid=%u digest=", index, pcr->Valid);
        PrintSha256(pcr->Digest);
        printf("\n");
    }
    for (index = 0; index < state->ExtendCount &&
                    index < HVLAB_TPM_EXTEND_LOG_COUNT; ++index) {
        const HVLAB_TPM_EXTEND_LOG_ENTRY* entry = &state->ExtendLog[index];
        printf("boot_measurement sequence=%llu pcr=%u command=0x%08X flags=0x%08X\n",
               (unsigned long long)entry->Sequence, entry->PcrIndex,
               entry->CommandCode, entry->Flags);
    }
}

static BOOL HashSha256(
    const BYTE* first,
    DWORD firstSize,
    const BYTE* second,
    DWORD secondSize,
    BYTE digest[HVLAB_TPM_DIGEST_SIZE])
{
    HCRYPTPROV provider = 0;
    HCRYPTHASH hash = 0;
    DWORD digestSize = HVLAB_TPM_DIGEST_SIZE;
    BOOL success = FALSE;

    if (!CryptAcquireContextW(&provider, NULL, NULL, PROV_RSA_AES,
                              CRYPT_VERIFYCONTEXT))
        goto Exit;
    if (!CryptCreateHash(provider, CALG_SHA_256, 0, 0, &hash))
        goto Exit;
    if ((firstSize != 0 && !CryptHashData(hash, first, firstSize, 0)) ||
        (secondSize != 0 && !CryptHashData(hash, second, secondSize, 0)))
        goto Exit;
    if (!CryptGetHashParam(hash, HP_HASHVAL, digest, &digestSize, 0) ||
        digestSize != HVLAB_TPM_DIGEST_SIZE)
        goto Exit;
    success = TRUE;
Exit:
    if (hash)
        CryptDestroyHash(hash);
    if (provider)
        CryptReleaseContext(provider, 0);
    return success;
}

static BOOL ReplayMeasuredBootLog(
    const HVLAB_TPM_TELEMETRY* livePcrs,
    UINT32* eventCount)
{
    typedef TBS_RESULT (WINAPI *PFN_TBSI_GET_TCG_LOG_EX)(
        UINT32, PBYTE, PUINT32);
    typedef struct _TCG_ALGORITHM_SIZE {
        UINT16 Algorithm;
        UINT16 DigestSize;
    } TCG_ALGORITHM_SIZE;
    HMODULE module = NULL;
    PFN_TBSI_GET_TCG_LOG_EX getLog = NULL;
    BYTE* log = NULL;
    UINT32 logSize = 0;
    UINT32 cursor;
    UINT32 firstEventSize;
    UINT32 algorithmCount;
    UINT32 algorithmCursor;
    TCG_ALGORITHM_SIZE algorithms[32];
    BYTE replay[HVLAB_FIRMWARE_PCR_COUNT][HVLAB_TPM_DIGEST_SIZE];
    UINT32 replayCount = 0;
    BOOL success = FALSE;

    *eventCount = 0;
    ZeroMemory(algorithms, sizeof(algorithms));
    ZeroMemory(replay, sizeof(replay));
    module = LoadLibraryW(L"tbs.dll");
    if (!module)
        goto Exit;
    getLog = (PFN_TBSI_GET_TCG_LOG_EX)GetProcAddress(
        module, "Tbsi_Get_TCG_Log_Ex");
    if (!getLog)
        goto Exit;
    (VOID)getLog(TBS_TCGLOG_SRTM_BOOT, NULL, &logSize);
    if (logSize < 32U || logSize > (16U * 1024U * 1024U))
        goto Exit;
    log = (BYTE*)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, logSize);
    if (!log)
        goto Exit;
    if (getLog(TBS_TCGLOG_SRTM_BOOT, log, &logSize) != TBS_SUCCESS)
        goto Exit;

    // The first record uses the legacy TCG_PCR_EVENT layout and carries the
    // Spec ID Event03 algorithm table used to parse all following Event2 data.
    if (logSize < 32U)
        goto Exit;
    CopyMemory(&firstEventSize, &log[28], sizeof(firstEventSize));
    if (firstEventSize < 29U || firstEventSize > logSize - 32U)
        goto Exit;
    if (memcmp(&log[32], "Spec ID Event03", 15) != 0)
        goto Exit;
    CopyMemory(&algorithmCount, &log[32U + 24U], sizeof(algorithmCount));
    if (algorithmCount == 0 || algorithmCount > ARRAYSIZE(algorithms))
        goto Exit;
    algorithmCursor = 32U + 28U;
    if (algorithmCursor + algorithmCount * 4U > 32U + firstEventSize)
        goto Exit;
    for (cursor = 0; cursor < algorithmCount; ++cursor) {
        CopyMemory(&algorithms[cursor].Algorithm,
                   &log[algorithmCursor], sizeof(UINT16));
        CopyMemory(&algorithms[cursor].DigestSize,
                   &log[algorithmCursor + 2U], sizeof(UINT16));
        algorithmCursor += 4U;
    }
    cursor = 32U + firstEventSize;
    while (cursor + 12U <= logSize) {
        UINT32 pcrIndex;
        UINT32 eventType;
        UINT32 digestCount;
        UINT32 digestIndex;
        UINT32 eventDataSize;
        const BYTE* sha256Digest = NULL;

        CopyMemory(&pcrIndex, &log[cursor], sizeof(pcrIndex));
        CopyMemory(&eventType, &log[cursor + 4U], sizeof(eventType));
        CopyMemory(&digestCount, &log[cursor + 8U], sizeof(digestCount));
        cursor += 12U;
        if (digestCount == 0 || digestCount > 32U)
            goto Exit;
        for (digestIndex = 0; digestIndex < digestCount; ++digestIndex) {
            UINT16 algorithm;
            UINT16 digestSize = 0;
            UINT32 tableIndex;

            if (cursor + 2U > logSize)
                goto Exit;
            CopyMemory(&algorithm, &log[cursor], sizeof(algorithm));
            cursor += 2U;
            for (tableIndex = 0; tableIndex < algorithmCount; ++tableIndex) {
                if (algorithms[tableIndex].Algorithm == algorithm) {
                    digestSize = algorithms[tableIndex].DigestSize;
                    break;
                }
            }
            if (digestSize == 0 || cursor + digestSize > logSize)
                goto Exit;
            if (algorithm == HVLAB_TPM2_ALG_SHA256 &&
                digestSize == HVLAB_TPM_DIGEST_SIZE)
                sha256Digest = &log[cursor];
            cursor += digestSize;
        }
        if (cursor + 4U > logSize)
            goto Exit;
        CopyMemory(&eventDataSize, &log[cursor], sizeof(eventDataSize));
        cursor += 4U;
        if (eventDataSize > logSize - cursor)
            goto Exit;
        cursor += eventDataSize;

        if (pcrIndex < HVLAB_FIRMWARE_PCR_COUNT &&
            eventType != 0x00000003U && sha256Digest) {
            BYTE next[HVLAB_TPM_DIGEST_SIZE];
            if (!HashSha256(replay[pcrIndex], HVLAB_TPM_DIGEST_SIZE,
                            sha256Digest, HVLAB_TPM_DIGEST_SIZE, next))
                goto Exit;
            CopyMemory(replay[pcrIndex], next, sizeof(next));
            ++replayCount;
        }
    }
    for (cursor = 0; cursor < HVLAB_FIRMWARE_PCR_COUNT; ++cursor) {
        if (livePcrs->PCRValues[cursor].Valid == 0 ||
            memcmp(replay[cursor], livePcrs->PCRValues[cursor].Digest,
                   HVLAB_TPM_DIGEST_SIZE) != 0)
            goto Exit;
    }
    *eventCount = replayCount;
    success = TRUE;
Exit:
    if (log)
        HeapFree(GetProcessHeap(), 0, log);
    if (module)
        FreeLibrary(module);
    return success;
}

static int CmdFirmwarePcr(HANDLE device, int argc, char** argv)
{
    __declspec(align(64)) HVLAB_FIRMWARE_PCR_STATE state;
    __declspec(align(64)) HVLAB_TPM_TELEMETRY livePcrs;
    UINT32 index;
    UINT32 measuredEventCount = 0;
    BOOL measuredBootValid;

    if (argc != 3 || _stricmp(argv[2], "query") != 0)
        return 1;
    if (!SecureBootControl(device, IOCTL_HV_FIRMWARE_PCR_QUERY,
                           HVLAB_SECURE_BOOT_OPERATION_PCR_QUERY,
                           &state, sizeof(state)))
        return 1;
    PrintFirmwarePcrReport(&state);
    if (TpmReadPcrsViaTbs(&livePcrs)) {
        for (index = 0; index < HVLAB_FIRMWARE_PCR_COUNT; ++index) {
            printf("live_pcr index=%u digest=", index);
            PrintSha256(livePcrs.PCRValues[index].Digest);
            printf("\n");
        }
    } else {
        fprintf(stderr, "live PCR 0-7 query through Windows TPM services failed\n");
        return 1;
    }
    measuredBootValid = ReplayMeasuredBootLog(&livePcrs, &measuredEventCount);
    printf("measured_boot_chain valid=%s replayed_events=%u\n",
           measuredBootValid ? "yes" : "no", measuredEventCount);
    return measuredBootValid ? 0 : 1;
}

static int CmdState(HANDLE device, int argc, char** argv)
{
    __declspec(align(64)) HVLAB_STATE_REQUEST request;
    __declspec(align(64)) HVLAB_STATE_RESULT result;
    DWORD controlCode;
    DWORD bytes = 0;
    UINT32 operation;
    UINT32 index;

    if (argc != 3)
        return 1;
    if (_stricmp(argv[2], "save") == 0) {
        operation = HVLAB_STATE_OPERATION_SAVE;
        controlCode = IOCTL_HV_STATE_SAVE;
    } else if (_stricmp(argv[2], "load") == 0) {
        operation = HVLAB_STATE_OPERATION_LOAD;
        controlCode = IOCTL_HV_STATE_LOAD;
    } else if (_stricmp(argv[2], "verify") == 0) {
        operation = HVLAB_STATE_OPERATION_VERIFY;
        controlCode = IOCTL_HV_STATE_VERIFY;
    } else {
        return 1;
    }

    ZeroMemory(&request, sizeof(request));
    ZeroMemory(&result, sizeof(result));
    request.Version = HVLAB_STATE_VERSION;
    request.Size = sizeof(request);
    request.Operation = operation;
    if (!DeviceIoControl(device, controlCode, &request, sizeof(request),
                         &result, sizeof(result), &bytes, NULL)) {
        fprintf(stderr, "state %s failed: %lu\n", argv[2], GetLastError());
        return 1;
    }
    if (bytes != sizeof(result) || result.Version != HVLAB_STATE_VERSION ||
        result.Size != sizeof(result) || result.Operation != operation) {
        fprintf(stderr,
                "state %s ABI mismatch: bytes=%lu version=%u size=%u operation=%u\n",
                argv[2], bytes, result.Version, result.Size,
                result.Operation);
        return 1;
    }

    printf("state operation=%s status=0x%08X validation=0x%08X flags=0x%08X\n",
           argv[2], (UINT32)result.Status, result.ValidationMask, result.Flags);
    printf("state file=C:\\Windows\\System32\\drivers\\HvCore_v2.state size=%llu timestamp=%llu\n",
           (unsigned long long)result.FileSize,
           (unsigned long long)result.Timestamp);
    printf("state sha256=");
    for (index = 0; index < HVLAB_STATE_SHA256_SIZE; ++index)
        printf("%02X", result.SHA256[index]);
    printf("\nstate counters save=%llu load=%llu verify=%llu\n",
           (unsigned long long)result.SaveCount,
           (unsigned long long)result.LoadCount,
           (unsigned long long)result.VerifyCount);

    if (result.Status < 0 ||
        (result.ValidationMask & HVLAB_STATE_VALIDATE_REQUIRED) !=
            HVLAB_STATE_VALIDATE_REQUIRED)
        return 1;
    if (operation == HVLAB_STATE_OPERATION_LOAD &&
        (result.Flags & HVLAB_STATE_FLAG_PROFILE_APPLIED) == 0)
        return 1;
    return 0;
}

static const char* AuditMemoryTypeName(UINT32 type)
{
    switch (type) {
    case HVLAB_MEMORY_TYPE_DRIVER_IMAGE: return "driver_image";
    case HVLAB_MEMORY_TYPE_DRIVER_OBJECT: return "driver_object";
    case HVLAB_MEMORY_TYPE_DEVICE_OBJECT: return "device_object";
    case HVLAB_MEMORY_TYPE_CORE_STATE: return "core_state";
    case HVLAB_MEMORY_TYPE_RESOURCE_LOCKS: return "resource_locks";
    case HVLAB_MEMORY_TYPE_CONFIGURATION: return "configuration";
    case HVLAB_MEMORY_TYPE_TELEMETRY: return "telemetry";
    case HVLAB_MEMORY_TYPE_STATE_CACHE: return "state_cache";
    case HVLAB_MEMORY_TYPE_AUDIT_STATE: return "audit_state";
    case HVLAB_MEMORY_TYPE_HAL_STATE: return "hal_state";
    case HVLAB_MEMORY_TYPE_SVM_STATE: return "svm_state";
    case HVLAB_MEMORY_TYPE_VCPU_CONTEXT: return "vcpu_context";
    default: return "unknown";
    }
}

static const char* AuditPathName(UINT32 path)
{
    switch (path) {
    case HVLAB_AUDIT_PATH_CPUID: return "CPUID";
    case HVLAB_AUDIT_PATH_MSR: return "MSR";
    case HVLAB_AUDIT_PATH_TPM: return "TPM";
    case HVLAB_AUDIT_PATH_NPT: return "NPT";
    default: return "UNKNOWN";
    }
}

static VOID PrintAuditMemoryMap(const HVLAB_MEMORY_MAP_REPORT* report)
{
    UINT32 index;

    printf("memory_map version=%u size=%u status=0x%08X generation=%llu entries=%u complete=%s\n",
           report->Version, report->Size, (UINT32)report->Status,
           (unsigned long long)report->Generation, report->EntryCount,
           (report->Flags & HVLAB_MEMORY_MAP_FLAG_COMPLETE) ? "yes" : "no");
    for (index = 0; index < report->EntryCount &&
                    index < HVLAB_MEMORY_MAP_MAX_ENTRIES; ++index) {
        const HVLAB_MEMORY_MAP_ENTRY* entry = &report->Entries[index];
        char permissions[4];
        permissions[0] = (entry->Permissions & HVLAB_MEMORY_PERMISSION_READ) ? 'R' : '-';
        permissions[1] = (entry->Permissions & HVLAB_MEMORY_PERMISSION_WRITE) ? 'W' : '-';
        permissions[2] = (entry->Permissions & HVLAB_MEMORY_PERMISSION_EXECUTE) ? 'X' : '-';
        permissions[3] = '\0';
        printf("memory_region index=%u base=0x%016llX size=%llu type=%s(%u) permissions=%s flags=0x%016llX\n",
               index, (unsigned long long)entry->Base,
               (unsigned long long)entry->RegionSize,
               AuditMemoryTypeName(entry->Type), entry->Type, permissions,
               (unsigned long long)entry->Flags);
    }
}

static VOID PrintAuditHistogram(const HVLAB_LATENCY_HISTOGRAM* histogram)
{
    UINT32 index;
    double p50Us = PhaseGCyclesToUs(histogram->P50Cycles,
                                    histogram->TscFrequencyHz);
    double p95Us = PhaseGCyclesToUs(histogram->P95Cycles,
                                    histogram->TscFrequencyHz);
    double p99Us = PhaseGCyclesToUs(histogram->P99Cycles,
                                    histogram->TscFrequencyHz);

    printf("latency_histogram path=%s samples=%llu min_cycles=%llu max_cycles=%llu total_cycles=%llu p50_cycles=%llu p95_cycles=%llu p99_cycles=%llu p50_us=%.3f p95_us=%.3f p99_us=%.3f flags=0x%08X\n",
           AuditPathName(histogram->Path),
           (unsigned long long)histogram->SampleCount,
           (unsigned long long)histogram->MinimumCycles,
           (unsigned long long)histogram->MaximumCycles,
           (unsigned long long)histogram->TotalCycles,
           (unsigned long long)histogram->P50Cycles,
           (unsigned long long)histogram->P95Cycles,
           (unsigned long long)histogram->P99Cycles,
           p50Us, p95Us, p99Us, histogram->Flags);
    for (index = 0; index < HVLAB_AUDIT_BUCKET_COUNT; ++index) {
        printf("latency_bucket path=%s index=%u upper_cycles=%llu count=%llu\n",
               AuditPathName(histogram->Path), index,
               (unsigned long long)histogram->BucketUpperBounds[index],
               (unsigned long long)histogram->Buckets[index]);
    }
}

static BOOL AuditIoctl(
    HANDLE device,
    DWORD controlCode,
    PVOID output,
    DWORD outputSize)
{
    DWORD bytes = 0;

    ZeroMemory(output, outputSize);
    if (!DeviceIoControl(device, controlCode, NULL, 0, output, outputSize,
                         &bytes, NULL)) {
        fprintf(stderr, "engineering audit IOCTL 0x%08lX failed: %lu\n",
                controlCode, GetLastError());
        return FALSE;
    }
    if (bytes != outputSize) {
        fprintf(stderr,
                "engineering audit ABI mismatch: code=0x%08lX bytes=%lu expected=%lu\n",
                controlCode, bytes, outputSize);
        return FALSE;
    }
    return TRUE;
}

static int CmdAudit(HANDLE device, int argc, char** argv)
{
    int result = 1;

    if (argc != 3)
        return 1;
    if (_stricmp(argv[2], "memory-map") == 0) {
        HVLAB_MEMORY_MAP_REPORT* report = (HVLAB_MEMORY_MAP_REPORT*)HeapAlloc(
            GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*report));
        if (!report)
            return 1;
        if (AuditIoctl(device, IOCTL_HV_MEMORY_MAP, report, sizeof(*report)) &&
            report->Version == HVLAB_AUDIT_VERSION &&
            report->Size == sizeof(*report)) {
            PrintAuditMemoryMap(report);
            result = report->Status >= 0 &&
                     (report->Flags & HVLAB_MEMORY_MAP_FLAG_COMPLETE) != 0 ? 0 : 1;
        }
        HeapFree(GetProcessHeap(), 0, report);
        return result;
    }
    if (_stricmp(argv[2], "latency-histogram") == 0) {
        HVLAB_LATENCY_HISTOGRAM_REPORT* report =
            (HVLAB_LATENCY_HISTOGRAM_REPORT*)HeapAlloc(
                GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*report));
        UINT32 index;
        if (!report)
            return 1;
        if (AuditIoctl(device, IOCTL_HV_LATENCY_HISTOGRAM,
                       report, sizeof(*report)) &&
            report->Version == HVLAB_AUDIT_VERSION &&
            report->Size == sizeof(*report) &&
            report->HistogramCount == HVLAB_AUDIT_PATH_COUNT) {
            printf("latency_report status=0x%08X generation=%llu tsc_hz=%llu histograms=%u\n",
                   (UINT32)report->Status,
                   (unsigned long long)report->Generation,
                   (unsigned long long)report->TscFrequencyHz,
                   report->HistogramCount);
            for (index = 0; index < report->HistogramCount; ++index)
                PrintAuditHistogram(&report->Histograms[index]);
            result = report->Status >= 0 ? 0 : 1;
        }
        HeapFree(GetProcessHeap(), 0, report);
        return result;
    }
    if (_stricmp(argv[2], "report") == 0) {
        HVLAB_AUDIT_REPORT* report = (HVLAB_AUDIT_REPORT*)HeapAlloc(
            GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*report));
        if (!report)
            return 1;
        if (AuditIoctl(device, IOCTL_HV_AUDIT_REPORT,
                       report, sizeof(*report)) &&
            report->Version == HVLAB_AUDIT_VERSION &&
            report->Size == sizeof(*report)) {
            printf("audit_report status=0x%08X generation=%llu timestamp_tsc=%llu tsc_hz=%llu validation=0x%08X required=0x%08X config_valid=%u critical_bytes=%llu\n",
                   (UINT32)report->Status,
                   (unsigned long long)report->Generation,
                   (unsigned long long)report->TimestampTsc,
                   (unsigned long long)report->TscFrequencyHz,
                   report->ValidationMask, HVLAB_AUDIT_VALIDATE_REQUIRED,
                   report->ConfigurationValid,
                   (unsigned long long)report->CriticalStructureBytes);
            printf("integrity_sha256=");
            PrintSha256(report->IntegrityHash);
            printf("\n");
            PrintAuditMemoryMap(&report->MemoryMap);
            PrintAuditHistogram(&report->LatencyHistogramCPUID);
            PrintAuditHistogram(&report->LatencyHistogramMSR);
            PrintAuditHistogram(&report->LatencyHistogramTPM);
            PrintAuditHistogram(&report->LatencyHistogramNPT);
            result = report->Status >= 0 &&
                     (report->ValidationMask & HVLAB_AUDIT_VALIDATE_REQUIRED) ==
                         HVLAB_AUDIT_VALIDATE_REQUIRED ? 0 : 1;
        }
        HeapFree(GetProcessHeap(), 0, report);
        return result;
    }
    return 1;
}

static BOOL WatchIoctl(HANDLE device, UINT32 op, UINT64 gpa, ULONG flags,
                       HVLAB_WATCH_RESULT* res)
{
    HVLAB_WATCH_REQUEST req;
    DWORD bytes = 0;
    ZeroMemory(&req, sizeof(req));
    ZeroMemory(res, sizeof(*res));
    req.Version = 1;
    req.Operation = op;
    req.Flags = flags;
    req.Gpa = gpa;
    if (!DeviceIoControl(device, HVLAB_IOCTL_WATCH, &req, sizeof(req),
                         res, sizeof(*res), &bytes, NULL)) {
        fprintf(stderr, "HVLAB_IOCTL_WATCH failed: %lu\n", GetLastError());
        return FALSE;
    }
    if (bytes != sizeof(*res)) {
        fprintf(stderr, "watch: result size mismatch bytes=%lu\n", bytes);
        return FALSE;
    }
    return TRUE;
}

static BOOL WatchResolveIoctl(HANDLE device, UINT32 pid, UINT64 va,
                              HVLAB_WATCH_RESOLVE_RESULT* res)
{
    HVLAB_WATCH_RESOLVE_REQUEST req;
    DWORD bytes = 0;
    ZeroMemory(&req, sizeof(req));
    ZeroMemory(res, sizeof(*res));
    req.Version = 1;
    req.ProcessId = pid;
    req.Va = va;
    if (!DeviceIoControl(device, HVLAB_IOCTL_WATCH_RESOLVE, &req, sizeof(req),
                         res, sizeof(*res), &bytes, NULL)) {
        fprintf(stderr, "HVLAB_IOCTL_WATCH_RESOLVE failed: %lu (driver status=%08X translated=%u)\n",
                GetLastError(), res->Status, res->Translated);
        return FALSE;
    }
    if (bytes != sizeof(*res)) {
        fprintf(stderr, "watch resolve: result size mismatch bytes=%lu\n", bytes);
        return FALSE;
    }
    if (res->Status != 0) {
        fprintf(stderr, "watch resolve: driver status=%08X translated=%u va=%016llX\n"
                "  dbg: j=%llX pxeb=%016llX pxe=%016llX ppe=%016llX pde=%016llX pte=%016llX\n",
                res->Status, res->Translated,
                (unsigned long long)res->Va,
                (unsigned long long)res->DbgSelfRefJ,
                (unsigned long long)res->DbgPxeBase,
                (unsigned long long)res->DbgPxe,
                (unsigned long long)res->DbgPpe,
                (unsigned long long)res->DbgPde,
                (unsigned long long)res->DbgPte);
        return FALSE;
    }
    return TRUE;
}

static ULONG WatchFlagsFromArgs(int argc, char** argv)
{
    ULONG i;
    for (i = 0; i < (ULONG)argc; ++i) {
        if (_stricmp(argv[i], "freeze") == 0)
            return HVLAB_WATCH_FLAG_FREEZE_ON_HIT;
    }
    return 0;
}

static VOID WatchPrintArmResult(const char* what, const HVLAB_WATCH_RESULT* res)
{
    if (res->Status != 0) {
        fprintf(stderr, "watch %s failed: status=%08X\n", what, res->Status);
        return;
    }
    printf("watch %s: armed=%u slots=%u gpa=%016llX hits=%llu rearms=%llu ring=%llu\n",
           what, res->Armed, res->CpuSlotsArmed,
           (unsigned long long)res->Gpa,
           (unsigned long long)res->HitCount,
           (unsigned long long)res->RearmCount,
           (unsigned long long)res->RingTotal);
}

// Autoteste do instrumento: aloca buffer, resolve VA->GPA, arma, escreve e
// confere o ring. Com 'freeze' espera bugcheck HVR3 no write (a maquina
// congela — validado no dump depois).
static BOOL CmdWatchSelftest(HANDLE device, ULONG flags)
{
    volatile char* target;
    HVLAB_WATCH_RESOLVE_RESULT rr;
    HVLAB_WATCH_RESULT wr;
    HVLAB_STATUS st;
    BOOL pass;

    target = (volatile char*)VirtualAlloc(NULL, 0x10000,
                                          MEM_COMMIT | MEM_RESERVE,
                                          PAGE_READWRITE);
    if (!target) {
        fprintf(stderr, "selftest: VirtualAlloc failed: %lu\n", GetLastError());
        return FALSE;
    }
    target += 0x8000;
    target[0] = 1;   // garante pagina presente

    if (!WatchResolveIoctl(device, 0, (UINT64)target, &rr)) {
        VirtualFree((LPVOID)(target - 0x8000), 0, MEM_RELEASE);
        return FALSE;
    }
    printf("selftest resolve: va=%p rrv=%016llX translated=%u target=%016llX pte=%016llX ptevalue=%016llX\n"
           "  dbg: j=%llX pxeb=%016llX pxe=%016llX ppe=%016llX pde=%016llX pte=%016llX\n",
           (void*)target, (unsigned long long)rr.Va, rr.Translated,
           (unsigned long long)rr.TargetGpa,
           (unsigned long long)rr.PteGpa,
           (unsigned long long)rr.PteValue,
           (unsigned long long)rr.DbgSelfRefJ,
           (unsigned long long)rr.DbgPxeBase,
           (unsigned long long)rr.DbgPxe,
           (unsigned long long)rr.DbgPpe,
           (unsigned long long)rr.DbgPde,
           (unsigned long long)rr.DbgPte);
    if (!rr.Translated || rr.TargetGpa == 0) {
        fprintf(stderr, "selftest: VA nao traduzido\n");
        VirtualFree((LPVOID)(target - 0x8000), 0, MEM_RELEASE);
        return FALSE;
    }

    if (!WatchIoctl(device, HVLAB_WATCH_OPERATION_ARM, rr.TargetGpa, flags, &wr)) {
        VirtualFree((LPVOID)(target - 0x8000), 0, MEM_RELEASE);
        return FALSE;
    }
    WatchPrintArmResult("arm", &wr);
    if (wr.Status != 0) {
        VirtualFree((LPVOID)(target - 0x8000), 0, MEM_RELEASE);
        return FALSE;
    }

    printf("selftest: write no alvo (freeze=%u)...\n",
           (flags & HVLAB_WATCH_FLAG_FREEZE_ON_HIT) ? 1u : 0u);
    // O write PRECISA sair de uma vCPU sob o hipervisor (bitmap 0x3E =
    // CPUs 1-5; CPU0 fica nativa fora da NPT — write de la nunca gera NPF).
    DWORD_PTR prevMask = SetThreadAffinityMask(GetCurrentThread(), 2);
    Sleep(1);   // deixa a thread migrar para CPU1
    target[0] = (char)(target[0] ^ 0x5A);
    if (prevMask)
        SetThreadAffinityMask(GetCurrentThread(), prevMask);

    if (flags & HVLAB_WATCH_FLAG_FREEZE_ON_HIT) {
        Sleep(3000);
        fprintf(stderr, "selftest FALHOU: freeze armado mas a maquina sobreviveu ao write\n");
        WatchIoctl(device, HVLAB_WATCH_OPERATION_DISARM, 0, 0, &wr);
        VirtualFree((LPVOID)(target - 0x8000), 0, MEM_RELEASE);
        return FALSE;
    }

    Sleep(300);
    if (!QueryStatus(device, &st)) {
        WatchIoctl(device, HVLAB_WATCH_OPERATION_DISARM, 0, 0, &wr);
        VirtualFree((LPVOID)(target - 0x8000), 0, MEM_RELEASE);
        return FALSE;
    }
    printf("selftest: hits=%llu rearms=%llu ring=%llu overflow=%u\n",
           (unsigned long long)st.Watch.HitCount,
           (unsigned long long)st.Watch.RearmCount,
           (unsigned long long)st.Watch.RingTotal,
           st.Watch.Overflow);
    pass = st.Watch.HitCount >= 1;
    if (pass && st.Watch.RingTotal > 0) {
        const HVLAB_WATCH_ENTRY* e;
        UINT32 idx = (st.Watch.WriteIndex + HVLAB_WATCH_RING_CAPACITY - 1) &
                     (HVLAB_WATCH_RING_CAPACITY - 1);
        e = &st.Watch.Ring[idx];
        printf("selftest ultimo evento: gpa=%016llX rip=%016llX cr3=%016llX err=%llX cpu=%u\n",
               (unsigned long long)e->Gpa,
               (unsigned long long)e->GuestRip,
               (unsigned long long)e->GuestCr3,
               (unsigned long long)e->ErrorCode,
               e->CpuIndex);
    }
    WatchIoctl(device, HVLAB_WATCH_OPERATION_DISARM, 0, 0, &wr);
    VirtualFree((LPVOID)(target - 0x8000), 0, MEM_RELEASE);
    printf("selftest %s\n", pass ? "PASS" : "FAIL");
    return pass;
}

static BOOL CmdWatch(HANDLE device, int argc, char** argv)
{
    HVLAB_WATCH_RESULT res;
    ULONG flags;

    if (argc < 3) {
        fprintf(stderr, "watch: falta argumento (off|arm|resolve|win32kfull|selftest|gpa)\n");
        return FALSE;
    }

    if (_stricmp(argv[2], "off") == 0) {
        if (!WatchIoctl(device, HVLAB_WATCH_OPERATION_DISARM, 0, 0, &res))
            return FALSE;
        WatchPrintArmResult("off", &res);
        return res.Status == 0;
    }

    if (_stricmp(argv[2], "selftest") == 0) {
        flags = WatchFlagsFromArgs(argc - 3, argv + 3);
        return CmdWatchSelftest(device, flags);
    }

    if (_stricmp(argv[2], "arm") == 0) {
        UINT64 gpa;
        if (argc < 4) {
            fprintf(stderr, "watch arm: falta gpa\n");
            return FALSE;
        }
        gpa = _strtoui64(argv[3], NULL, 0);
        flags = WatchFlagsFromArgs(argc - 4, argv + 4);
        if (!WatchIoctl(device, HVLAB_WATCH_OPERATION_ARM, gpa, flags, &res))
            return FALSE;
        WatchPrintArmResult("arm", &res);
        return res.Status == 0;
    }

    if (_stricmp(argv[2], "resolve") == 0) {
        UINT32 pid;
        UINT64 va, armGpa;
        HVLAB_WATCH_RESOLVE_RESULT rr;
        const char* qual = "pt";
        if (argc < 5) {
            fprintf(stderr, "watch resolve: falta <pid> <va> [pt|target] [freeze]\n");
            return FALSE;
        }
        pid = (UINT32)strtoul(argv[3], NULL, 0);
        va = _strtoui64(argv[4], NULL, 0);
        if (argc >= 6 && argv[5][0] != 0 && _stricmp(argv[5], "freeze") != 0)
            qual = argv[5];
        flags = WatchFlagsFromArgs(argc - 5, argv + 5);
        if (!WatchResolveIoctl(device, pid, va, &rr))
            return FALSE;
        printf("resolve: va=%016llX translated=%u target=%016llX pte=%016llX ptevalue=%016llX status=%08X\n",
               (unsigned long long)rr.Va, rr.Translated,
               (unsigned long long)rr.TargetGpa,
               (unsigned long long)rr.PteGpa,
               (unsigned long long)rr.PteValue,
               rr.Status);
        if (_stricmp(qual, "target") == 0)
            armGpa = rr.TargetGpa;
        else
            armGpa = rr.PteGpa;
        if (armGpa == 0) {
            fprintf(stderr, "watch resolve: gpa de arm invalido (qual=%s)\n", qual);
            return FALSE;
        }
        if (!WatchIoctl(device, HVLAB_WATCH_OPERATION_ARM, armGpa, flags, &res))
            return FALSE;
        WatchPrintArmResult("arm", &res);
        return res.Status == 0;
    }

    if (_stricmp(argv[2], "win32kfull") == 0 || _stricmp(argv[2], "win32kbase") == 0) {
        const char* modName = argv[2];
        UINT64 offset = (_stricmp(argv[2], "win32kbase") == 0) ? 0xA46BDULL : 0x1675E2ULL;
        UINT32 pid = 0;
        LPVOID drivers[1024];
        DWORD needed = 0;
        DWORD count, i;
        UINT64 base = 0, va, armGpa;
        char baseName[256];
        HVLAB_WATCH_RESOLVE_RESULT rr;
        if (argc >= 4 && argv[3][0] != 0)
            offset = _strtoui64(argv[3], NULL, 0);
        if (argc >= 5 && argv[4][0] != 0)
            pid = (UINT32)strtoul(argv[4], NULL, 0);
        flags = WatchFlagsFromArgs(argc - 3, argv + 3);
        if (!EnumDeviceDrivers(drivers, sizeof(drivers), &needed) || needed == 0) {
            fprintf(stderr, "watch %s: EnumDeviceDrivers failed: %lu\n", modName, GetLastError());
            return FALSE;
        }
        count = needed / sizeof(LPVOID);
        for (i = 0; i < count; ++i) {
            if (GetDeviceDriverBaseNameA(drivers[i], baseName, sizeof(baseName)) == 0)
                continue;
            if (_strnicmp(baseName, modName, strlen(modName)) == 0) {
                base = (UINT64)(ULONG_PTR)drivers[i];
                break;
            }
        }
        if (base == 0) {
            fprintf(stderr, "watch %s: modulo nao encontrado\n", modName);
            return FALSE;
        }
        va = base + offset;
        printf("%s base=%016llX va=%016llX pid=%u\n", modName,
               (unsigned long long)base, (unsigned long long)va, pid);
        if (!WatchResolveIoctl(device, pid, va, &rr))
            return FALSE;
        printf("resolve: translated=%u target=%016llX pte=%016llX ptevalue=%016llX\n",
               rr.Translated,
               (unsigned long long)rr.TargetGpa,
               (unsigned long long)rr.PteGpa,
               (unsigned long long)rr.PteValue);
        armGpa = rr.PteGpa ? rr.PteGpa : rr.TargetGpa;
        if (armGpa == 0) {
            fprintf(stderr, "watch win32kfull: nada para armar\n");
            return FALSE;
        }
        if (!WatchIoctl(device, HVLAB_WATCH_OPERATION_ARM, armGpa, flags, &res))
            return FALSE;
        WatchPrintArmResult("arm", &res);
        return res.Status == 0;
    }

    if (_stricmp(argv[2], "query") == 0) {
        // FIX-R3i: query real (snapshot + ring). Antes caia no back-compat
        // arm<gpa=0> e DESARMAVA o watch a cada poll.
        HVLAB_WATCH_REQUEST q;
        __declspec(align(64)) HVLAB_WATCH_SNAPSHOT snap;
        DWORD bytes = 0;
        ULONG i, shown = 0;
        memset(&q, 0, sizeof(q));
        q.Version = 1;
        q.Operation = HVLAB_WATCH_OPERATION_QUERY;
        memset(&snap, 0, sizeof(snap));
        if (!DeviceIoControl(device, HVLAB_IOCTL_WATCH, &q, sizeof(q),
                             &snap, sizeof(snap), &bytes, NULL)) {
            fprintf(stderr, "watch query: DeviceIoControl failed: %lu\n",
                    GetLastError());
            return FALSE;
        }
        printf("watch query: armed=%u gpa=%016llX hits=%llu rearms=%llu ring=%llu overflow=%u wi=%u\n",
               snap.ArmedGpa != 0 ? 1u : 0u,
               (unsigned long long)snap.ArmedGpa,
               (unsigned long long)snap.HitCount,
               (unsigned long long)snap.RearmCount,
               (unsigned long long)snap.RingTotal,
               snap.Overflow,
               snap.WriteIndex);
        for (i = 0; i < HVLAB_WATCH_RING_CAPACITY; ++i) {
            const HVLAB_WATCH_ENTRY* e = &snap.Ring[i];
            ULONG slot;
            if (e->GuestRip == 0 && e->Gpa == 0)
                continue;
            slot = (snap.WriteIndex == 0) ? 0
                 : (snap.WriteIndex - 1 - i) & (HVLAB_WATCH_RING_CAPACITY - 1);
            printf("ring[%u] gpa=%016llX rip=%016llX cr3=%016llX err=%016llX cpu=%u rehit=%u age=%u\n",
                   i,
                   (unsigned long long)e->Gpa,
                   (unsigned long long)e->GuestRip,
                   (unsigned long long)e->GuestCr3,
                   (unsigned long long)e->ErrorCode,
                   e->CpuIndex,
                   e->Flags & 1u,
                   slot);
            if (++shown >= 16)
                break;
        }
        return TRUE;
    }

    // back-compat: watch <gpa> == arm
    {
        UINT64 gpa = _strtoui64(argv[2], NULL, 0);
        if (!WatchIoctl(device, HVLAB_WATCH_OPERATION_ARM, gpa, 0, &res))
            return FALSE;
        WatchPrintArmResult("arm", &res);
        return res.Status == 0;
    }
}

static int CmdPciCfg(HANDLE device, int argc, char* argv[])
{
    HVLAB_PCI_CFG_REQUEST request;
    HVLAB_PCI_CFG_RESULT result;
    DWORD bytes = 0;
    if (argc < 7 || argc > 8) {
        fprintf(stderr,
            "pci-cfg <bus> <dev> <func> <offset> <width> [write-value]\n");
        return 1;
    }
    ZeroMemory(&request, sizeof(request));
    ZeroMemory(&result, sizeof(result));
    request.Bus     = (UINT32)strtoul(argv[2], NULL, 0);
    request.Device  = (UINT32)strtoul(argv[3], NULL, 0);
    request.Function = (UINT32)strtoul(argv[4], NULL, 0);
    request.Offset  = (UINT32)strtoul(argv[5], NULL, 0);
    request.Width   = (UINT32)strtoul(argv[6], NULL, 0);
    if (argc == 8) {
        request.Write = TRUE;
        request.WriteValue = (UINT32)strtoul(argv[7], NULL, 0);
    }
    if (!DeviceIoControl(device, HVLAB_IOCTL_PCI_CFG,
                         &request, sizeof(request),
                         &result, sizeof(result), &bytes, NULL) ||
        bytes != sizeof(result)) {
        fprintf(stderr, "pci-cfg: DeviceIoControl failed %lu\n", GetLastError());
        return 1;
    }
    if (result.Status != 0) {
        fprintf(stderr, "pci-cfg: invalid parameter\n");
        return 1;
    }
    printf("pci-cfg %02X:%02X.%X off=0x%02X width=%u: value=0x%08X\n",
           request.Bus, request.Device, request.Function,
           request.Offset, request.Width, result.Value);
    return 0;
}

static int CmdPciSpoofStatus(HANDLE device)
{
    HVLAB_PCI_SPOOF_STATUS status;
    DWORD bytes = 0;
    ZeroMemory(&status, sizeof(status));
    if (!DeviceIoControl(device, HVLAB_IOCTL_PCI_SPOOF_STATUS,
                         NULL, 0, &status, sizeof(status), &bytes, NULL) ||
        bytes != sizeof(status) || status.Version != 1 ||
        status.Size != sizeof(status)) {
        fprintf(stderr, "pci-status: DeviceIoControl failed %lu\n", GetLastError());
        return 1;
    }
    printf("pci-spoof enabled=%u target=%02X:%02X.%X\n",
           status.Enabled, status.TargetBus, status.TargetDevice,
           status.TargetFunction);
    printf("  real=%04X:%04X spoof=%04X:%04X profile=%04X:%04X scan=%u\n",
           status.RealVendorId, status.RealDeviceId,
           status.SpoofVendorId, status.SpoofDeviceId,
           status.ProfileVendorId, status.ProfileDeviceId,
           status.ScanResult);
    printf("  intercepts=%llu reads=%llu writes=%llu sync=%llu init=%llu cache=%u era=%u\n",
           (unsigned long long)status.InterceptCount,
           (unsigned long long)status.SpoofReadCount,
           (unsigned long long)status.SpoofWriteCount,
           (unsigned long long)status.SyncCount,
           (unsigned long long)status.InitCount,
           status.ConfigSpaceValid ? 1 : 0,
           status.ProfileEra);
    printf("  ecam base=0x%llX gpa=0x%llX active=%u\n",
           (unsigned long long)status.EcamBase,
           (unsigned long long)status.EcamGpa,
           status.EcamShadowActive);
    return 0;
}

static int CmdPciEcamRead(HANDLE device, int argc, char** argv)
{
    HVLAB_PCI_ECAM_READ_RESULT result;
    HVLAB_PCI_ECAM_READ_REQUEST req = {0};
    DWORD bytes = 0;
    if (argc != 3) {
        fprintf(stderr, "usage: pci-ecam-read <offset>\n");
        return 1;
    }
    req.Version = 1;
    req.Size = sizeof(req);
    req.Offset = (UINT32)strtoul(argv[2], NULL, 0);
    ZeroMemory(&result, sizeof(result));
    if (!DeviceIoControl(device, HVLAB_IOCTL_PCI_ECAM_READ,
                         &req, sizeof(req), &result, sizeof(result), &bytes, NULL) ||
        bytes != sizeof(result) || result.Version != 1 || result.Size != sizeof(result)) {
        fprintf(stderr, "pci-ecam-read: DeviceIoControl failed %lu\n", GetLastError());
        return 1;
    }
    if (result.Status != 0 || !result.Valid) {
        printf("pci-ecam-read offset=0x%X status=%ld valid=%u\n",
               req.Offset, (long)result.Status, result.Valid);
        return 1;
    }
    printf("pci-ecam-read offset=0x%X value=0x%08X base=0x%llX gpa=0x%llX\n",
           req.Offset, result.Value,
           (unsigned long long)result.EcamBase,
           (unsigned long long)result.EcamGpa);
    return 0;
}

static BOOL QueryHicMacStatus(HANDLE device, HVLAB_MAC_STATUS* status)
{
    DWORD bytes = 0;
    ZeroMemory(status, sizeof(*status));
    if (!DeviceIoControl(device, HVLAB_IOCTL_MAC_STATUS,
                         NULL, 0, status, sizeof(*status), &bytes, NULL)) {
        fprintf(stderr, "HVLAB_IOCTL_MAC_STATUS failed: %lu\n", GetLastError());
        return FALSE;
    }
    return bytes == sizeof(*status) &&
           status->Size == sizeof(*status) &&
           status->Version == HVLAB_MAC_STATUS_VERSION;
}

/*
 * MAC spoof hardening helpers: find the physical Ethernet adapter and
 * persist/restore its NetworkAddress registry value. This is done in
 * user-mode (not the kernel driver) to keep the LWF fail-closed: if the
 * driver crashes or is unloaded, the registry is left in a clean state.
 */
static const WCHAR g_NetClassKey[] =
    L"SYSTEM\\CurrentControlSet\\Control\\Class\\"
    L"{4D36E972-E325-11CE-BFC1-08002BE10318}";

static BOOL MsFindPhysicalAdapterGuid(CHAR guid[64], WCHAR friendly[256])
{
    ULONG size = 0;
    PIP_ADAPTER_ADDRESSES buf = NULL;
    BOOL found = FALSE;

    if (GetAdaptersAddresses(AF_UNSPEC, 0, NULL, NULL, &size) != ERROR_BUFFER_OVERFLOW)
        return FALSE;
    buf = (PIP_ADAPTER_ADDRESSES)HeapAlloc(GetProcessHeap(), 0, size);
    if (!buf)
        return FALSE;
    if (GetAdaptersAddresses(AF_UNSPEC, 0, NULL, buf, &size) == NO_ERROR) {
        for (PIP_ADAPTER_ADDRESSES a = buf; a != NULL; a = a->Next) {
            if (a->IfType != IF_TYPE_ETHERNET_CSMACD)
                continue;
            if (wcsstr(a->FriendlyName, L"vEthernet") != NULL)
                continue;
            strncpy_s(guid, 64, a->AdapterName, _TRUNCATE);
            wcsncpy_s(friendly, 256, a->FriendlyName, _TRUNCATE);
            found = TRUE;
            break;
        }
    }
    HeapFree(GetProcessHeap(), 0, buf);
    return found;
}

static BOOL MsSetNativeMac(const CHAR* guid, const UINT8 mac[6])
{
    HKEY cls = NULL;
    BOOL done = FALSE;
    DWORD i;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, g_NetClassKey, 0,
                      KEY_READ | KEY_SET_VALUE, &cls) != ERROR_SUCCESS)
        return FALSE;

    for (i = 0; ; i++) {
        WCHAR sub[64];
        DWORD subLen = _countof(sub);
        HKEY inst = NULL;
        WCHAR instGuid[64] = {0};
        DWORD cb = sizeof(instGuid);
        DWORD type = 0;
        LONG qr;

        if (RegEnumKeyExW(cls, i, sub, &subLen, NULL, NULL, NULL, NULL) != ERROR_SUCCESS)
            break;
        if (RegOpenKeyExW(cls, sub, 0, KEY_READ | KEY_SET_VALUE, &inst) != ERROR_SUCCESS)
            continue;
        qr = RegQueryValueExW(inst, L"NetCfgInstanceId", NULL, &type,
                              (LPBYTE)instGuid, &cb);
        if (qr == ERROR_SUCCESS && type == REG_SZ) {
            CHAR g[64] = {0};
            WideCharToMultiByte(CP_ACP, 0, instGuid, -1, g, sizeof(g), NULL, NULL);
            if (!_stricmp(g, guid)) {
                WCHAR macStr[13];
                _snwprintf_s(macStr, _countof(macStr), _TRUNCATE,
                             L"%02X%02X%02X%02X%02X%02X",
                             mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
                LONG wr = RegSetValueExW(inst, L"NetworkAddress", 0, REG_SZ,
                                         (const BYTE*)macStr,
                                         (DWORD)((wcslen(macStr) + 1) * sizeof(WCHAR)));
                done = (wr == ERROR_SUCCESS);
            }
        }
        RegCloseKey(inst);
        if (done)
            break;
    }
    RegCloseKey(cls);
    return done;
}

static BOOL MsClearNativeMac(const CHAR* guid)
{
    HKEY cls = NULL;
    BOOL done = FALSE;
    DWORD i;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, g_NetClassKey, 0,
                      KEY_READ | KEY_SET_VALUE, &cls) != ERROR_SUCCESS)
        return FALSE;

    for (i = 0; ; i++) {
        WCHAR sub[64];
        DWORD subLen = _countof(sub);
        HKEY inst = NULL;
        WCHAR instGuid[64] = {0};
        DWORD cb = sizeof(instGuid);
        DWORD type = 0;
        LONG qr;

        if (RegEnumKeyExW(cls, i, sub, &subLen, NULL, NULL, NULL, NULL) != ERROR_SUCCESS)
            break;
        if (RegOpenKeyExW(cls, sub, 0, KEY_READ | KEY_SET_VALUE, &inst) != ERROR_SUCCESS)
            continue;
        qr = RegQueryValueExW(inst, L"NetCfgInstanceId", NULL, &type,
                              (LPBYTE)instGuid, &cb);
        if (qr == ERROR_SUCCESS && type == REG_SZ) {
            CHAR g[64] = {0};
            WideCharToMultiByte(CP_ACP, 0, instGuid, -1, g, sizeof(g), NULL, NULL);
            if (!_stricmp(g, guid)) {
                LONG wr = RegDeleteValueW(inst, L"NetworkAddress");
                if (wr == ERROR_FILE_NOT_FOUND)
                    wr = ERROR_SUCCESS;
                done = (wr == ERROR_SUCCESS);
            }
        }
        RegCloseKey(inst);
        if (done)
            break;
    }
    RegCloseKey(cls);
    return done;
}

static void MsRebindAdapter(const WCHAR* friendly)
{
    WCHAR cmd[512];
    _snwprintf_s(cmd, _countof(cmd), _TRUNCATE,
                 L"powershell -NoProfile -Command \"Restart-NetAdapter -Name '%ls' -Confirm:$false\"",
                 friendly);
    _wsystem(cmd);
}

static HANDLE OpenMacSpoofDevice(VOID)
{
    return CreateFileW(MS_WIN32_NAME,
                       GENERIC_READ | GENERIC_WRITE,
                       FILE_SHARE_READ | FILE_SHARE_WRITE,
                       NULL, OPEN_EXISTING, 0, NULL);
}

static int CmdHicMac(HANDLE device)
{
    HVLAB_MAC_STATUS status;
    if (!QueryHicMacStatus(device, &status)) {
        fprintf(stderr, "hic-mac: failed to query HIC MAC status\n");
        return 1;
    }
    printf("hic-mac: era=%u mac=%02X-%02X-%02X-%02X-%02X-%02X status=%08X\n",
           status.Era,
           status.MacAddress[0], status.MacAddress[1], status.MacAddress[2],
           status.MacAddress[3], status.MacAddress[4], status.MacAddress[5],
           status.Status);
    return 0;
}

static int CmdMacSpoof(HANDLE device, int argc, char* argv[])
{
    const char* sub = (argc >= 3) ? argv[2] : "apply";
    HANDLE ms = INVALID_HANDLE_VALUE;
    DWORD bytes = 0;
    int rc = 0;

    ms = OpenMacSpoofDevice();
    if (ms == INVALID_HANDLE_VALUE) {
        fprintf(stderr, "mac-spoof: failed to open %S (error=%lu). "
                "Is the MacSpoof service installed and running?\n",
                MS_WIN32_NAME, GetLastError());
        return 1;
    }

    if (_stricmp(sub, "status") == 0) {
        MS_STATUS_OUTPUT status;
        ZeroMemory(&status, sizeof(status));
        if (!DeviceIoControl(ms, MS_IOCTL_GET_STATUS,
                             NULL, 0, &status, sizeof(status), &bytes, NULL) ||
            bytes != sizeof(status)) {
            fprintf(stderr, "mac-spoof status: DeviceIoControl failed %lu\n",
                    GetLastError());
            rc = 1;
        } else {
            printf("mac-spoof status: enabled=%u callbackActive=%u "
                   "ndisHook=%u spoofed=%02X-%02X-%02X-%02X-%02X-%02X "
                   "interceptCount=%lu\n",
                   status.Enabled, status.RegistryCallbackActive,
                   status.NdisHookActive,
                   status.SpoofedMac[0], status.SpoofedMac[1],
                   status.SpoofedMac[2], status.SpoofedMac[3],
                   status.SpoofedMac[4], status.SpoofedMac[5],
                   status.InterceptCount);
        }
    } else if (_stricmp(sub, "disable") == 0) {
        MS_ENABLE_INPUT input;
        CHAR guid[64] = {0};
        WCHAR friendly[256] = {0};
        ZeroMemory(&input, sizeof(input));
        input.Enable = FALSE;
        if (!DeviceIoControl(ms, MS_IOCTL_ENABLE,
                             &input, sizeof(input), NULL, 0, &bytes, NULL)) {
            fprintf(stderr, "mac-spoof disable: DeviceIoControl failed %lu\n",
                    GetLastError());
            rc = 1;
        } else if (MsFindPhysicalAdapterGuid(guid, friendly) &&
                   MsClearNativeMac(guid)) {
            printf("mac-spoof: disabled; native NetworkAddress cleared for %S\n",
                   friendly);
            MsRebindAdapter(friendly);
        } else {
            printf("mac-spoof: disabled (no native NetworkAddress to clear)\n");
        }
    } else if (_stricmp(sub, "apply") == 0) {
        HVLAB_MAC_STATUS hic;
        MS_SET_MAC_INPUT setMac;
        MS_ENABLE_INPUT enable;
        CHAR guid[64] = {0};
        WCHAR friendly[256] = {0};
        BOOL foundAdapter = MsFindPhysicalAdapterGuid(guid, friendly);
        if (!QueryHicMacStatus(device, &hic)) {
            fprintf(stderr, "mac-spoof apply: failed to query HIC MAC status\n");
            rc = 1;
            goto Cleanup;
        }
        ZeroMemory(&setMac, sizeof(setMac));
        RtlCopyMemory(setMac.MacAddress, hic.MacAddress, MS_MAC_ADDR_LEN);
        if (!DeviceIoControl(ms, MS_IOCTL_SET_MAC,
                             &setMac, sizeof(setMac), NULL, 0, &bytes, NULL)) {
            fprintf(stderr, "mac-spoof apply: MS_IOCTL_SET_MAC failed %lu\n",
                    GetLastError());
            rc = 1;
            goto Cleanup;
        }
        ZeroMemory(&enable, sizeof(enable));
        enable.Enable = TRUE;
        RtlZeroMemory(enable.TargetAdapter, MS_MAC_ADDR_LEN);
        if (!DeviceIoControl(ms, MS_IOCTL_ENABLE,
                             &enable, sizeof(enable), NULL, 0, &bytes, NULL)) {
            fprintf(stderr, "mac-spoof apply: MS_IOCTL_ENABLE failed %lu\n",
                    GetLastError());
            rc = 1;
            goto Cleanup;
        }
        if (foundAdapter && MsSetNativeMac(guid, hic.MacAddress)) {
            printf("mac-spoof: applied HIC era=%u mac=%02X-%02X-%02X-%02X-%02X-%02X; "
                   "native NetworkAddress set for %S; restarting adapter...\n",
                   hic.Era,
                   hic.MacAddress[0], hic.MacAddress[1], hic.MacAddress[2],
                   hic.MacAddress[3], hic.MacAddress[4], hic.MacAddress[5],
                   friendly);
            MsRebindAdapter(friendly);
        } else {
            printf("mac-spoof: applied HIC era=%u mac=%02X-%02X-%02X-%02X-%02X-%02X "
                   "(runtime-only; no native NetworkAddress set)\n",
                   hic.Era,
                   hic.MacAddress[0], hic.MacAddress[1], hic.MacAddress[2],
                   hic.MacAddress[3], hic.MacAddress[4], hic.MacAddress[5]);
        }
    } else {
        fprintf(stderr, "mac-spoof: unknown subcommand '%s'\n", sub);
        rc = 1;
    }

Cleanup:
    CloseHandle(ms);
    return rc;
}

static BOOL QueryHicDiskStatus(HANDLE device, HVLAB_DISK_SPOOF_STATUS* status)
{
    DWORD bytes = 0;
    ZeroMemory(status, sizeof(*status));
    if (!DeviceIoControl(device, HVLAB_IOCTL_DISK_SPOOF_STATUS,
                         NULL, 0, status, sizeof(*status), &bytes, NULL)) {
        fprintf(stderr, "HVLAB_IOCTL_DISK_SPOOF_STATUS failed: %lu\n",
                GetLastError());
        return FALSE;
    }
    return bytes == sizeof(*status) &&
           status->Size == sizeof(*status) &&
           status->Version == HVLAB_DISK_SPOOF_STATUS_VERSION;
}

static HANDLE OpenDiskSpoofDevice(VOID)
{
    return CreateFileW(DS_WIN32_NAME,
                       GENERIC_READ | GENERIC_WRITE,
                       FILE_SHARE_READ | FILE_SHARE_WRITE,
                       NULL, OPEN_EXISTING, 0, NULL);
}

static int CmdHicDisk(HANDLE device)
{
    HVLAB_DISK_SPOOF_STATUS status;
    if (!QueryHicDiskStatus(device, &status)) {
        fprintf(stderr, "hic-disk: failed to query HIC disk status\n");
        return 1;
    }
    printf("hic-disk: era=%u serial=%.32s status=%08X\n",
           status.Era, status.DiskSerial, status.Status);
    return 0;
}

static int CmdDiskSpoof(HANDLE device, int argc, char* argv[])
{
    const char* sub = (argc >= 3) ? argv[2] : "apply";
    HANDLE ds = INVALID_HANDLE_VALUE;
    DWORD bytes = 0;
    int rc = 0;

    ds = OpenDiskSpoofDevice();
    if (ds == INVALID_HANDLE_VALUE) {
        fprintf(stderr, "disk-spoof: failed to open %S (error=%lu). "
                "Is the DiskSpoof service installed and running?\n",
                DS_WIN32_NAME, GetLastError());
        return 1;
    }

    if (_stricmp(sub, "status") == 0) {
        DS_STATUS_OUTPUT status;
        ZeroMemory(&status, sizeof(status));
        if (!DeviceIoControl(ds, DS_IOCTL_STATUS,
                             NULL, 0, &status, sizeof(status), &bytes, NULL) ||
            bytes != sizeof(status)) {
            fprintf(stderr, "disk-spoof status: DeviceIoControl failed %lu\n",
                    GetLastError());
            rc = 1;
        } else {
            printf("disk-spoof status: enabled=%u addDeviceCalls=%llu "
                   "addDeviceOk=%llu addDeviceFail=%llu "
                   "patch[QPROP/ATA/NVMe/SMART]=%llu/%llu/%llu/%llu\n",
                   status.SpoofEnabled,
                   (unsigned long long)status.AddDeviceCalls,
                   (unsigned long long)status.AddDeviceOk,
                   (unsigned long long)status.AddDeviceFail,
                   (unsigned long long)status.PatchCount[0],
                   (unsigned long long)status.PatchCount[1],
                   (unsigned long long)status.PatchCount[2],
                   (unsigned long long)status.PatchCount[3]);
        }
    } else if (_stricmp(sub, "disable") == 0) {
        if (!DeviceIoControl(ds, DS_IOCTL_DISABLE,
                             NULL, 0, NULL, 0, &bytes, NULL)) {
            fprintf(stderr, "disk-spoof disable: DeviceIoControl failed %lu\n",
                    GetLastError());
            rc = 1;
        } else {
            printf("disk-spoof: disabled\n");
        }
    } else if (_stricmp(sub, "apply") == 0) {
        HVLAB_DISK_SPOOF_STATUS hic;
        CHAR serial[DS_MAX_SERIAL_LEN];
        if (!QueryHicDiskStatus(device, &hic)) {
            fprintf(stderr, "disk-spoof apply: failed to query HIC disk status\n");
            rc = 1;
            goto Cleanup;
        }
        ZeroMemory(serial, sizeof(serial));
        RtlCopyMemory(serial, hic.DiskSerial, DS_MAX_SERIAL_LEN);
        if (!DeviceIoControl(ds, DS_IOCTL_SET_SERIAL,
                             serial, sizeof(serial), NULL, 0, &bytes, NULL)) {
            fprintf(stderr, "disk-spoof apply: DS_IOCTL_SET_SERIAL failed %lu\n",
                    GetLastError());
            rc = 1;
            goto Cleanup;
        }
        if (!DeviceIoControl(ds, DS_IOCTL_ENABLE,
                             NULL, 0, NULL, 0, &bytes, NULL)) {
            fprintf(stderr, "disk-spoof apply: DS_IOCTL_ENABLE failed %lu\n",
                    GetLastError());
            rc = 1;
            goto Cleanup;
        }
        printf("disk-spoof: applied HIC era=%u serial=%.32s\n",
               hic.Era, hic.DiskSerial);
    } else {
        fprintf(stderr, "disk-spoof: unknown subcommand '%s'\n", sub);
        rc = 1;
    }

Cleanup:
    CloseHandle(ds);
    return rc;
}

static int CmdHicEra(HANDLE device, const char* eraArg)
{
    HVLAB_LOAD_HIC_PROFILE_REQUEST request;
    HVLAB_LOAD_HIC_PROFILE_RESULT result;
    DWORD bytes = 0;
    ULONG era = strtoul(eraArg, NULL, 0);

    if (era > 5 && era != 0xFF) {
        fprintf(stderr, "hic-era: era must be 0..5 or 0xFF (custom not yet supported)\n");
        return 1;
    }

    ZeroMemory(&request, sizeof(request));
    request.Version = 1U;
    request.Era = (UINT32)era;

    if (!DeviceIoControl(device, HVLAB_IOCTL_LOAD_HIC_PROFILE,
                         &request, sizeof(request),
                         &result, sizeof(result), &bytes, NULL) ||
        bytes != sizeof(result)) {
        fprintf(stderr, "hic-era: DeviceIoControl failed %lu\n", GetLastError());
        return 1;
    }

    printf("hic-era: requested=%u active=%u status=0x%08X (%s)\n",
           request.Era, result.ActiveEra, (UINT32)result.Status,
           result.Status == 0 ? "SUCCESS" : "FAILED");
    return result.Status == 0 ? 0 : 1;
}

static VOID Usage(VOID)
{
    fprintf(stderr,
        "Usage: hvctl_phaseC <command> [args]\n"
        "  status | boot-status | boot-query | profile | test-support | cpuid <leaf> [subleaf]\n"
        "  cpuidbench <100..100000 samples> | msrbench <100..100000 samples>\n"
        "  msrtsctest <8..256 samples> | tsc-spoof apply <offset> | tsc-spoof disable\n"
        "  config <native|strict|active> | identitymutation <1..10000>\n"
        "  launch [cpu-bitmap] | launch resident [cpu-bitmap]\n"
        "  probe <nonzero-cpu> | identitytest\n"
        "  pci-cfg <bus> <dev> <func> <offset> <width> [write-value]\n"
        "  pci-status\n"
        "  pci-ecam-read <offset>\n"
        "  hic-era <0..5|0xFF>\n"
        "  hic-mac\n"
        "  hic-disk\n"
        "  probedump  (drena o ring NESTED_PROBE para C:\\hvstack_v2\\logs\\probe-dump.txt)\n"
        "  proberead <gpa-hex> <size>  (leitura fisica tardia -> probe-read.bin)\n"
        "  mac-spoof [apply|status|disable]\n"
        "  disk-spoof [apply|status|disable]\n"
        "  npt <query|reset|validate>\n"
        "  watch <off|arm <gpa> [freeze]|resolve <pid> <va> [pt|target] [freeze]\n"
        "        |win32kfull [off] [pid] [freeze]|selftest [freeze]>\n"
        "  tpm <query|reset|validate|pcr>\n"
        "  secureboot <status|verify> | firmware-pcr <query>\n"
        "  state <save|load|verify>\n"
        "  audit <report|memory-map|latency-histogram>\n"
        "  phasef <query|validate|sync|events|teardown>\n"
        "  phasef config <0..2> <0..2> <window-us> <repeat> <rate>\n"
        "  phasef stress <1..3600 seconds>\n"
        "  phaseg <query|reset|bench [10..100 trials] [10000..100000 samples]>\n"
        "  stress <phasec|cpuid|msr|pci|smbios|edid>\n"
        "  preflight <iterations> | smoke <iterations> | concurrency <threads>\n"
        "  tactical reset | tactical inject_anomaly <0|1|2> <value>\n"
        "    0=EPT_VIOLATION 1=MSR_ACCESS 2=CPUID_ENUM\n"
        "  shadowcheck | smbios | pci | edid\n");
}

int main(int argc, char* argv[])
{
    HANDLE device;
    int result = 1;
    if (argc < 2) {
        Usage();
        return 1;
    }
    if (_stricmp(argv[1], "concurrency") == 0) {
        if (argc != 3) { Usage(); return 1; }
        return CmdConcurrency((UINT32)strtoul(argv[2], NULL, 0));
    }

    device = OpenDevice();
    if (device == INVALID_HANDLE_VALUE)
        return 1;

    if (_stricmp(argv[1], "status") == 0) {
        HVLAB_STATUS status;
        if (QueryStatus(device, &status)) { PrintStatus(&status); result = 0; }
    } else if (_stricmp(argv[1], "boot-status") == 0) {
        if (argc != 2) { Usage(); goto Exit; }
        result = CmdBootStatus(device, IOCTL_HV_BOOT_STATUS);
    } else if (_stricmp(argv[1], "boot-query") == 0) {
        if (argc != 2) { Usage(); goto Exit; }
        result = CmdBootStatus(device, IOCTL_HV_BOOT_QUERY);
    } else if (_stricmp(argv[1], "profile") == 0) {
        if (argc != 2) { Usage(); goto Exit; }
        result = CmdProfile(device);
    } else if (_stricmp(argv[1], "test-support") == 0) {
        result = QueryTestSupport(device, TRUE) ? 0 : 1;
    } else if (_stricmp(argv[1], "cpuid") == 0) {
        HVLAB_CPUID_RESULT cpuid;
        UINT32 leaf;
        UINT32 subleaf;
        if (argc < 3 || argc > 4) { Usage(); goto Exit; }
        leaf = (UINT32)strtoul(argv[2], NULL, 0);
        subleaf = argc == 4 ? (UINT32)strtoul(argv[3], NULL, 0) : 0;
        if (QueryCpuid(device, leaf, subleaf, &cpuid)) {
            printf("CPUID %08X:%08X EAX=%08X EBX=%08X ECX=%08X EDX=%08X\n",
                   leaf, subleaf, cpuid.Eax, cpuid.Ebx, cpuid.Ecx, cpuid.Edx);
            result = 0;
        }
    } else if (_stricmp(argv[1], "cpuidbench") == 0) {
        if (argc != 3) { Usage(); goto Exit; }
        result = CmdCpuidBench(device, (UINT32)strtoul(argv[2], NULL, 0));
    } else if (_stricmp(argv[1], "msrbench") == 0) {
        if (argc != 3) { Usage(); goto Exit; }
        result = CmdMsrBench(device, (UINT32)strtoul(argv[2], NULL, 0));
    } else if (_stricmp(argv[1], "msrtsctest") == 0) {
        if (argc != 3) { Usage(); goto Exit; }
        result = CmdMsrTscTest(device, (UINT32)strtoul(argv[2], NULL, 0));
    } else if (_stricmp(argv[1], "tsc-spoof") == 0) {
        result = CmdTscSpoof(device, argc, argv);
    } else if (_stricmp(argv[1], "config") == 0) {
        if (argc != 3) { Usage(); goto Exit; }
        result = CmdConfig(device, argv[2]);
    } else if (_stricmp(argv[1], "identitymutation") == 0) {
        if (argc != 3) { Usage(); goto Exit; }
        result = CmdIdentityMutation(device,
                                     (UINT32)strtoul(argv[2], NULL, 0));
    } else if (_stricmp(argv[1], "probe") == 0) {
        if (argc != 3) { Usage(); goto Exit; }
        result = LaunchProbe(device, (UINT32)strtoul(argv[2], NULL, 0), TRUE) ? 0 : 1;
    } else if (_stricmp(argv[1], "probedump") == 0) {
        result = CmdProbeDump(device);
    } else if (_stricmp(argv[1], "proberead") == 0) {
        if (argc != 4) { Usage(); goto Exit; }
        result = CmdProbeRead(device, _strtoui64(argv[2], NULL, 0),
                              (UINT32)strtoul(argv[3], NULL, 0));
    } else if (_stricmp(argv[1], "launch") == 0) {
        HVLAB_STATUS status;
        UINT64 bitmap;
        UINT32 mode = HVLAB_PHASEC_MODE_PERSISTENT;
        UINT32 wdEjectSeconds = 0; // 0 = driver default (45s)
        int bitmapArg = 2;
        int maxArgc;
        if (argc >= 3 && _stricmp(argv[2], "resident") == 0) {
            mode = HVLAB_PHASEC_MODE_RESIDENT;
            bitmapArg = 3;
        }
        // launch [resident] <bitmap> [wdEjectSeconds]
        maxArgc = (mode == HVLAB_PHASEC_MODE_RESIDENT) ? bitmapArg + 2
                                                       : bitmapArg + 1;
        if (argc > maxArgc || !QueryStatus(device, &status)) {
            Usage();
            goto Exit;
        }
        bitmap = argc >= bitmapArg + 1 ? _strtoui64(argv[bitmapArg], NULL, 0) :
                            DefaultLaunchBitmap(status.ActiveProcessorCount);
        if (mode == HVLAB_PHASEC_MODE_RESIDENT && argc == bitmapArg + 2)
            wdEjectSeconds = (UINT32)strtoul(argv[bitmapArg + 1], NULL, 0);
        if (bitmap == 0 || (bitmap & 1ULL) != 0) {
            fprintf(stderr, "launch bitmap must select APs and exclude CPU0\n");
            goto Exit;
        }
        result = LaunchBitmap(device, bitmap, mode, wdEjectSeconds, TRUE) ? 0 : 1;
    } else if (_stricmp(argv[1], "npt") == 0) {
        __declspec(align(64)) HVLAB_NPT_RESULT nptResult;
        if (argc != 3) { Usage(); goto Exit; }
        if (_stricmp(argv[2], "validate") == 0) {
            result = RunNptValidation(device) ? 0 : 1;
        } else if (_stricmp(argv[2], "query") == 0) {
            if (NptControl(device, IOCTL_HV_NPT_QUERY,
                           HVLAB_NPT_OPERATION_QUERY, 0, &nptResult)) {
                PrintNptReport(&nptResult);
                result = nptResult.Status >= 0 ? 0 : 1;
            }
        } else if (_stricmp(argv[2], "reset") == 0) {
            if (NptControl(device, IOCTL_HV_NPT_RESET,
                           HVLAB_NPT_OPERATION_RESET, 0, &nptResult)) {
                PrintNptReport(&nptResult);
                result = nptResult.Status >= 0 ? 0 : 1;
            }
        } else {
            Usage();
            goto Exit;
        }
    } else if (_stricmp(argv[1], "watch") == 0) {
        result = CmdWatch(device, argc, argv) ? 0 : 1;
    } else if (_stricmp(argv[1], "tpm") == 0) {
        result = CmdTpm(device, argc, argv);
        if (result != 0 && argc != 3)
            Usage();
    } else if (_stricmp(argv[1], "secureboot") == 0) {
        result = CmdSecureBoot(device, argc, argv);
        if (result != 0 && argc != 3)
            Usage();
    } else if (_stricmp(argv[1], "firmware-pcr") == 0) {
        result = CmdFirmwarePcr(device, argc, argv);
        if (result != 0 && argc != 3)
            Usage();
    } else if (_stricmp(argv[1], "state") == 0) {
        result = CmdState(device, argc, argv);
        if (result != 0 && argc != 3)
            Usage();
    } else if (_stricmp(argv[1], "audit") == 0) {
        result = CmdAudit(device, argc, argv);
        if (result != 0 && argc != 3)
            Usage();
    } else if (_stricmp(argv[1], "phasef") == 0) {
        result = CmdPhaseF(device, argc, argv);
    } else if (_stricmp(argv[1], "phaseg") == 0) {
        result = CmdPhaseG(device, argc, argv);
    } else if (_stricmp(argv[1], "identitytest") == 0) {
        result = CmdIdentityTest(device);
    } else if (_stricmp(argv[1], "tactical") == 0) {
        if (argc == 3 && _stricmp(argv[2], "reset") == 0) {
            result = CmdTacticalReset(device, TRUE);
        } else if (argc == 5 && _stricmp(argv[2], "inject_anomaly") == 0) {
            result = CmdTacticalInjectAnomaly(device, argv[3], argv[4]);
        } else {
            Usage();
            goto Exit;
        }
    } else if (_stricmp(argv[1], "stress") == 0) {
        if (argc != 3) { Usage(); goto Exit; }
        result = _stricmp(argv[2], "phasec") == 0 ?
                     CmdPhaseCStress(device) : CmdStress(device, argv[2]);
    } else if (_stricmp(argv[1], "preflight") == 0) {
        if (argc != 3) { Usage(); goto Exit; }
        result = CmdPreflight(device, (UINT32)strtoul(argv[2], NULL, 0));
    } else if (_stricmp(argv[1], "smoke") == 0) {
        if (argc != 3) { Usage(); goto Exit; }
        result = CmdSmoke(device, (UINT32)strtoul(argv[2], NULL, 0));
    } else if (_stricmp(argv[1], "shadowcheck") == 0) {
        result = ProbeGuestVisibleIdentity(TRUE) ? 0 : 1;
    } else if (_stricmp(argv[1], "smbios") == 0) {
        if (argc >= 3 && _stricmp(argv[2], "edge") == 0) {
            result = CmdSmbiosEdge();
        } else {
            result = ProbeSmbios(TRUE) ? 0 : 1;
        }
    } else if (_stricmp(argv[1], "pci") == 0) {
        result = ProbePci(TRUE) ? 0 : 1;
    } else if (_stricmp(argv[1], "pci-cfg") == 0) {
        result = CmdPciCfg(device, argc, argv);
    } else if (_stricmp(argv[1], "pci-status") == 0) {
        if (argc != 2) { Usage(); goto Exit; }
        result = CmdPciSpoofStatus(device);
    } else if (_stricmp(argv[1], "pci-ecam-read") == 0) {
        result = CmdPciEcamRead(device, argc, argv);
    } else if (_stricmp(argv[1], "hic-era") == 0) {
        if (argc != 3) { Usage(); goto Exit; }
        result = CmdHicEra(device, argv[2]);
    } else if (_stricmp(argv[1], "hic-mac") == 0) {
        if (argc != 2) { Usage(); goto Exit; }
        result = CmdHicMac(device);
    } else if (_stricmp(argv[1], "hic-disk") == 0) {
        if (argc != 2) { Usage(); goto Exit; }
        result = CmdHicDisk(device);
    } else if (_stricmp(argv[1], "mac-spoof") == 0) {
        if (argc > 3) { Usage(); goto Exit; }
        result = CmdMacSpoof(device, argc, argv);
    } else if (_stricmp(argv[1], "disk-spoof") == 0) {
        if (argc > 3) { Usage(); goto Exit; }
        result = CmdDiskSpoof(device, argc, argv);
    } else if (_stricmp(argv[1], "edid") == 0) {
        result = ProbeEdid(TRUE) ? 0 : 1;
    } else {
        fprintf(stderr, "Unknown command: %s\n", argv[1]);
        Usage();
        result = 1;
    }

Exit:
    CloseHandle(device);
    return result;
}
