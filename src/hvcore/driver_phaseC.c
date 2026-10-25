// ============================================================================
// driver_phaseC.c — Phase C minimal driver entry.
// Replaces lab_driver.c for root-mode build.
// ============================================================================
#include <ntddk.h>
#include <ntstrsafe.h>
#include <intrin.h>
#include "abi/hvlab_ioctl.h"
#include "hardware/hv_hal.h"
#include "lifecycle/lifecycle_runtime_api.h"
#include "core/hvcore_types.h"
#include "hv_svm.h"

#if defined(HARDWARE_IDENTITY_ENABLE)
#include "hardware_identity.h"
#if defined(PCI_SPOOF_ENABLE)
#include "pci_spoof.h"
#endif
#endif

#if defined(NPT_SHADOW_ENABLE)
#include "svm/npt_shadow.h"
#endif

#if defined(SMBIOS_SPOOF_ENABLE)
#include "smbios.h"
#endif

#if defined(MO_VANGUARD_ENABLE)
#include "mo_vanguard_internal.h"
#endif

// Debug: print IOCTL codes at compile time
#define DBG_IOCTL_STATUS       HVLAB_IOCTL_STATUS
#define DBG_IOCTL_CPUID        HVLAB_IOCTL_CPUID
#define DBG_IOCTL_LAUNCH       HVLAB_IOCTL_LAUNCH
#define DBG_IOCTL_TEST_SUPPORT HVLAB_IOCTL_TEST_SUPPORT
#define DBG_IOCTL_CONFIG_PROFILE HVLAB_IOCTL_CONFIG_PROFILE
#define DBG_IOCTL_SELECT_IDENTITY_PROFILE HVLAB_IOCTL_SELECT_IDENTITY_PROFILE
#define DBG_IOCTL_MSR_TRANSFORM HVLAB_IOCTL_MSR_TRANSFORM

static UNICODE_STRING g_DeviceName;
static UNICODE_STRING g_DosName;
static PDRIVER_OBJECT g_DriverObject;
static PDEVICE_OBJECT g_DeviceObject;

__declspec(align(64)) static volatile LONG g_FirstBootDetected;
__declspec(align(64)) static volatile LONG g_BootInitialized;
__declspec(align(64)) static volatile LONG64 g_FirstBootTimestamp;

// Identity profiles are immutable while active. Resource readers take only
// the lock protecting the data they consume. The strict order for multi-lock
// operations is CPUID -> MSR -> firmware. Other locks are never nested.
#pragma warning(push)
#pragma warning(disable:4324)
#pragma pack(push, 1)
typedef __declspec(align(64)) struct _HV_IDENTITY_PROFILE_SLOT {
    UINT32 Version;
    UINT32 Size;
    HVLAB_IDENTITY_PROFILE Profile;
    UINT8 CacheLinePadding[56];
} HV_IDENTITY_PROFILE_SLOT, *PHV_IDENTITY_PROFILE_SLOT;

typedef __declspec(align(64)) struct _HV_MSR_TSC_POLICY_SLOT {
    UINT32 Version;
    UINT32 Size;
    HV_MSR_TSC_POLICY Policy;
    UINT8 CacheLinePadding[56];
} HV_MSR_TSC_POLICY_SLOT, *PHV_MSR_TSC_POLICY_SLOT;

typedef __declspec(align(64)) struct _HV_GENERATION_SLOT {
    UINT32 Version;
    UINT32 Size;
    volatile LONG64 Generation;
    UINT8 CacheLinePadding[48];
} HV_GENERATION_SLOT, *PHV_GENERATION_SLOT;
#pragma pack(pop)

C_ASSERT(__alignof(HV_IDENTITY_PROFILE_SLOT) == 64);
C_ASSERT((sizeof(HV_IDENTITY_PROFILE_SLOT) & 63U) == 0U);
C_ASSERT(__alignof(HV_MSR_TSC_POLICY_SLOT) == 64);
C_ASSERT((sizeof(HV_MSR_TSC_POLICY_SLOT) & 63U) == 0U);
C_ASSERT(sizeof(HV_GENERATION_SLOT) == 64);

__declspec(align(64)) static HV_IDENTITY_PROFILE_SLOT g_IdentityProfiles[2];
__declspec(align(64)) static volatile LONG g_IdentityActiveSlot;
__declspec(align(64)) static HV_GENERATION_SLOT g_IdentityVcpuGeneration[HV_MAX_CPUS];
__declspec(align(64)) static HV_MSR_TSC_POLICY_SLOT g_MsrTscPolicies[2];
__declspec(align(64)) static volatile LONG g_MsrTscActiveSlot;

// The global order is CPUID -> MSR -> Firmware -> Configuration -> Tactical
// -> NPT -> TPM -> State -> SecureBoot -> Audit. Audit has the highest rank
// and is never acquired before another resource lock. Single-resource
// operations acquire only their own lock.
#pragma pack(push, 1)
typedef __declspec(align(64)) struct _HV_PHASEG_LOCK_CELL {
    UINT32 Version;
    UINT32 Size;
    KSPIN_LOCK Lock;
    UINT8 CacheLinePadding[48];
} HV_PHASEG_LOCK_CELL, *PHV_PHASEG_LOCK_CELL;

typedef __declspec(align(64)) struct _HV_PHASEC_RESOURCE_LOCKS {
    UINT32 Version;
    UINT32 Size;
    UINT8 HeaderPadding[56];
    HV_PHASEG_LOCK_CELL Cpuid;
    HV_PHASEG_LOCK_CELL Msr;
    HV_PHASEG_LOCK_CELL Firmware;
    HV_PHASEG_LOCK_CELL Configuration;
    HV_PHASEG_LOCK_CELL Tactical;
    HV_PHASEG_LOCK_CELL Npt;
    HV_PHASEG_LOCK_CELL Tpm;
    HV_PHASEG_LOCK_CELL State;
    HV_PHASEG_LOCK_CELL SecureBoot;
    HV_PHASEG_LOCK_CELL Audit;
} HV_PHASEC_RESOURCE_LOCKS;

typedef __declspec(align(64)) struct _HV_PHASEG_LOCK_METRICS {
    UINT32 Version;
    UINT32 Size;
    UINT32 LockId;
    UINT32 Flags;
    volatile LONG64 AcquisitionCount;
    volatile LONG64 ContentionCount;
    volatile LONG64 WaitCycles;
    volatile LONG64 MaximumWaitCycles;
    UINT8 CacheLinePadding[16];
} HV_PHASEG_LOCK_METRICS, *PHV_PHASEG_LOCK_METRICS;

typedef __declspec(align(64)) struct _HV_PHASEG_PENDING_WAITS {
    UINT32 Version;
    UINT32 Size;
    UINT64 WaitCycles[HVLAB_PHASEG_LOCK_COUNT];
    UINT8 CacheLinePadding[40];
} HV_PHASEG_PENDING_WAITS, *PHV_PHASEG_PENDING_WAITS;
#pragma pack(pop)

C_ASSERT(sizeof(HV_PHASEG_LOCK_CELL) == 64);
C_ASSERT(sizeof(HV_PHASEC_RESOURCE_LOCKS) == 704);
C_ASSERT(FIELD_OFFSET(HV_PHASEC_RESOURCE_LOCKS, Cpuid) == 64);
C_ASSERT(FIELD_OFFSET(HV_PHASEC_RESOURCE_LOCKS, Msr) == 128);
C_ASSERT(FIELD_OFFSET(HV_PHASEC_RESOURCE_LOCKS, Firmware) == 192);
C_ASSERT(FIELD_OFFSET(HV_PHASEC_RESOURCE_LOCKS, Configuration) == 256);
C_ASSERT(FIELD_OFFSET(HV_PHASEC_RESOURCE_LOCKS, Tactical) == 320);
C_ASSERT(FIELD_OFFSET(HV_PHASEC_RESOURCE_LOCKS, Npt) == 384);
C_ASSERT(FIELD_OFFSET(HV_PHASEC_RESOURCE_LOCKS, Tpm) == 448);
C_ASSERT(FIELD_OFFSET(HV_PHASEC_RESOURCE_LOCKS, State) == 512);
C_ASSERT(FIELD_OFFSET(HV_PHASEC_RESOURCE_LOCKS, SecureBoot) == 576);
C_ASSERT(FIELD_OFFSET(HV_PHASEC_RESOURCE_LOCKS, Audit) == 640);
C_ASSERT(sizeof(HV_PHASEG_LOCK_METRICS) == 64);
C_ASSERT(sizeof(HV_PHASEG_PENDING_WAITS) == 128);

__declspec(align(64)) static HV_PHASEC_RESOURCE_LOCKS g_ResourceLocks;
__declspec(align(64)) static HV_PHASEG_LOCK_METRICS
    g_PhaseGLockMetrics[HVLAB_PHASEG_LOCK_COUNT];
__declspec(align(64)) static HV_PHASEG_PENDING_WAITS
    g_PhaseGPendingWaits[HV_MAX_CPUS];
__declspec(align(64)) static volatile LONG64 g_PhaseGControlSequence;
__declspec(align(64)) static volatile LONG64 g_AuditGeneration;
__declspec(align(64)) static volatile LONG g_ConfigUpdateActive;

#define HV_STATE_FILE_PATH L"\\SystemRoot\\System32\\drivers\\HvCore_v2.state"
#define HV_SHA256_BLOCK_SIZE 64U

#pragma pack(push, 1)
typedef __declspec(align(64)) struct _HV_STATE_FILE_BLOB {
    HVLAB_STATE_HEADER Header;
    HVLAB_STATE_PROFILE Profile;
} HV_STATE_FILE_BLOB, *PHV_STATE_FILE_BLOB;

typedef struct _HV_SHA256_CONTEXT {
    UINT32 State[8];
    UINT64 TotalBytes;
    UINT32 BufferLength;
    UINT8 Buffer[HV_SHA256_BLOCK_SIZE];
} HV_SHA256_CONTEXT, *PHV_SHA256_CONTEXT;
#pragma pack(pop)

C_ASSERT(sizeof(HV_STATE_FILE_BLOB) == HVLAB_STATE_FILE_SIZE);
C_ASSERT(__alignof(HV_STATE_FILE_BLOB) == 64);
C_ASSERT(sizeof(HV_SHA256_CONTEXT) == 108);

__declspec(align(64)) static HV_STATE_FILE_BLOB g_StateBlob;
__declspec(align(64)) static volatile LONG g_StateOperationActive;
__declspec(align(64)) static volatile LONG64 g_StateSaveCount;
__declspec(align(64)) static volatile LONG64 g_StateLoadCount;
__declspec(align(64)) static volatile LONG64 g_StateVerifyCount;
__declspec(align(64)) static volatile LONG g_StateBootRecovered;
__declspec(align(64)) static volatile LONG g_StateLastStatus;
__declspec(align(64)) static HVLAB_FIRMWARE_PCR_STATE g_FirmwarePcrState[2];
__declspec(align(64)) static volatile LONG g_FirmwarePcrActiveSlot;
__declspec(align(64)) static volatile LONG64 g_FirmwarePcrGeneration;
__declspec(align(64)) static volatile LONG64 g_FirmwarePcrTransitionCount;
__declspec(align(64)) static HVLAB_TPM_TELEMETRY g_FirmwarePcrTelemetryScratch;
__declspec(align(64)) static volatile LONG g_FirmwarePcrOperationActive;

#pragma pack(push, 1)
typedef __declspec(align(64)) struct _HV_TACTICAL_CACHELINE {
    UINT32 Version;
    UINT32 Size;
    UINT32 InitialState;
    UINT32 IntermediateState;
    UINT32 FsmState;
    UINT32 TransitionCount;
    volatile LONG64 EptViolationCount;
    volatile LONG64 MsrAccessCount;
    volatile LONG64 CpuidEnumCount;
    volatile LONG64 TotalAnomalyCount;
    UINT8 CacheLinePadding[8];
} HV_TACTICAL_CACHELINE;
#pragma pack(pop)
#pragma warning(pop)

__declspec(align(64)) static HV_TACTICAL_CACHELINE g_Tactical;

C_ASSERT(sizeof(HV_TACTICAL_CACHELINE) == 64);
C_ASSERT(sizeof(HV_TACTICAL_INJECT_ANOMALY) == 20);
C_ASSERT(sizeof(HV_TACTICAL_INJECT_ANOMALY_RESULT) == 72);
C_ASSERT(sizeof(HV_TACTICAL_RESET_REQUEST) == 16);
C_ASSERT(sizeof(HV_TACTICAL_RESET_RESULT) == 56);
C_ASSERT(sizeof(HVLAB_CPUID_BATCH_REQUEST) == HVLAB_CPUID_BATCH_REQUEST_SIZE);
C_ASSERT(sizeof(HVLAB_CPUID_BATCH_RESULT) == HVLAB_CPUID_BATCH_RESULT_SIZE);
C_ASSERT(sizeof(HVLAB_MSR_BATCH_REQUEST) == HVLAB_MSR_BATCH_REQUEST_SIZE);
C_ASSERT(sizeof(HVLAB_MSR_BATCH_RESULT) == HVLAB_MSR_BATCH_RESULT_SIZE);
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
C_ASSERT(sizeof(HVLAB_MEMORY_MAP_ENTRY) == HVLAB_MEMORY_MAP_ENTRY_SIZE);
C_ASSERT(sizeof(HVLAB_MEMORY_MAP_REPORT) == HVLAB_MEMORY_MAP_REPORT_SIZE);
C_ASSERT(sizeof(HVLAB_LATENCY_HISTOGRAM) == HVLAB_LATENCY_HISTOGRAM_SIZE);
C_ASSERT(sizeof(HVLAB_LATENCY_HISTOGRAM_REPORT) ==
         HVLAB_LATENCY_HISTOGRAM_REPORT_SIZE);
C_ASSERT(sizeof(HVLAB_AUDIT_REPORT) == HVLAB_AUDIT_REPORT_SIZE);
C_ASSERT(__alignof(HVLAB_MEMORY_MAP_ENTRY) == 64);
C_ASSERT(__alignof(HVLAB_MEMORY_MAP_REPORT) == 64);
C_ASSERT(__alignof(HVLAB_LATENCY_HISTOGRAM) == 64);
C_ASSERT(__alignof(HVLAB_LATENCY_HISTOGRAM_REPORT) == 64);
C_ASSERT(__alignof(HVLAB_AUDIT_REPORT) == 64);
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
C_ASSERT(__alignof(HVLAB_STATE_PROFILE) == 64);
C_ASSERT(sizeof(HVLAB_SECURE_BOOT_REQUEST) == HVLAB_SECURE_BOOT_REQUEST_SIZE);
C_ASSERT(sizeof(HVLAB_SECURE_BOOT_STATUS) == HVLAB_SECURE_BOOT_STATUS_SIZE);
C_ASSERT(sizeof(HVLAB_FIRMWARE_PCR_STATE) == HVLAB_FIRMWARE_PCR_STATE_SIZE);
C_ASSERT(__alignof(HVLAB_SECURE_BOOT_REQUEST) == 64);
C_ASSERT(__alignof(HVLAB_SECURE_BOOT_STATUS) == 64);
C_ASSERT(__alignof(HVLAB_FIRMWARE_PCR_STATE) == 64);
C_ASSERT(sizeof(HV_MSR_TSC_POLICY) == 32);

// Forward declarations
DRIVER_INITIALIZE HvCoreDriverEntry;
NTSTATUS HvPhaseCCreateClose(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp);
NTSTATUS HvPhaseCDispatch(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp);
VOID HvPhaseCUnload(_In_ PDRIVER_OBJECT DriverObject);

#if defined(MO_VANGUARD_ENABLE)
// v0.32: notify de image-load tambem no caminho SCM/BOOT_START (o caminho
// kdmapper registra em HvStealthInitialize). Necessario para o auto-
// neutralize disparar quando o vgk carregar apos o HvCoreR15 no boot.
static VOID HvStealthImageNotify(
    _In_opt_ PUNICODE_STRING FullImageName,
    _In_ HANDLE ProcessId,
    _In_ PIMAGE_INFO ImageInfo);
static BOOLEAN g_HvLoadImageNotifyRegistered = FALSE;
#endif
static VOID HvDumpMceBootState(VOID);
NTSTATUS HvHalStart(VOID);
VOID HvHalStop(VOID);
NTSTATUS HvHalSecureBootInitialize(VOID);
NTSTATUS HvHalSecureBootRefresh(_Out_ PHVLAB_SECURE_BOOT_STATUS result);
VOID HvHalSecureBootQueryStatus(_Out_ PHVLAB_SECURE_BOOT_STATUS result);
BOOLEAN HvHalBootSvmEnabled(VOID);
BOOLEAN HvHalBootNptEnabled(VOID);
BOOLEAN HvHalBootNptPoolReady(VOID);
NTSTATUS SvmRebuildMsrpmForAllVcpus(_In_ const HVLAB_CONFIG_PROFILE* profile);
NTSTATUS HvStartMultiCpu(const HVLAB_PHASEC_LAUNCH_REQUEST_V2* Request,
                          HVLAB_PHASEC_LAUNCH_RESULT_V2* Result);
// BENCH R1: heartbeat por CPU (definido em lifecycle_phaseC.c)
VOID HvBenchHeartbeatStart(VOID);
VOID HvBenchHeartbeatStop(VOID);
VOID HvHalNptQueryTelemetry(PHVLAB_NPT_RESULT result);
NTSTATUS HvHalNptResetTelemetry(VOID);
VOID SvmNptQueryTelemetry(PHVLAB_NPT_RESULT result);
NTSTATUS SvmNptResetTelemetry(VOID);
VOID SvmNptSetValidationMode(BOOLEAN enabled);
NTSTATUS SvmWatchArm(UINT64 gpa, ULONG flags, PULONG cpuSlotsArmed);
VOID SvmWatchDisarmAll(VOID);
VOID SvmWatchQuery(PHVLAB_WATCH_SNAPSHOT snap);
NTSTATUS SvmWatchResolve(
    UINT32 processId,
    UINT64 va,
    PHVLAB_WATCH_RESOLVE_RESULT result);
VOID HvHalPhaseFQuery(_Inout_ PHVLAB_PHASEF_REPORT result);
VOID HvHalPhaseFReset(VOID);
VOID SvmPhaseFInitialize(VOID);
NTSTATUS SvmPhaseFApplyConfig(_In_ const HVLAB_PHASEF_REQUEST* request);
NTSTATUS SvmPhaseFSynchronize(VOID);
VOID SvmPhaseFQuery(_Inout_ PHVLAB_PHASEF_REPORT result);
NTSTATUS SvmPhaseFQueryLog(
    _In_ const HVLAB_PHASEF_REQUEST* request,
    _Out_ PHVLAB_PHASEF_LOG_RESULT result);
VOID SvmPhaseFReset(VOID);
NTSTATUS SvmPhaseFSecureTeardown(VOID);
VOID SvmPhaseGInitialize(VOID);
NTSTATUS SvmPhaseGResetTelemetry(VOID);
VOID SvmPhaseGQuery(_Inout_ PHVLAB_PHASEG_RESULT result);
VOID SvmPhaseGRecordBenchmarkSample(_In_ ULONG path, _In_ UINT64 cycles);
BOOLEAN HvHalPhaseGAlignmentValid(VOID);
VOID HvHalAuditQueryLatency(
    _Out_ PHVLAB_LATENCY_HISTOGRAM histogram,
    _In_ UINT64 tscFrequencyHz);
BOOLEAN HvHalAuditAppendMemoryMap(_Inout_ PHVLAB_MEMORY_MAP_REPORT report);
VOID HvHalAuditIntegrityHash(
    _Out_writes_(HVLAB_AUDIT_INTEGRITY_HASH_SIZE) UINT8* digest,
    _Out_ UINT64* criticalBytes);
VOID SvmAuditQueryLatency(
    _In_ ULONG path,
    _Out_ PHVLAB_LATENCY_HISTOGRAM histogram,
    _In_ UINT64 tscFrequencyHz);
BOOLEAN SvmAuditAppendMemoryMap(_Inout_ PHVLAB_MEMORY_MAP_REPORT report);
VOID SvmAuditIntegrityHash(
    _Out_writes_(HVLAB_AUDIT_INTEGRITY_HASH_SIZE) UINT8* digest,
    _Out_ UINT64* criticalBytes);
VOID HvHalTpmQueryTelemetry(_Out_ PHVLAB_TPM_TELEMETRY result);
NTSTATUS HvHalTpmResetTelemetry(VOID);
NTSTATUS HvHalTpmRestoreTelemetry(
    _In_ const HVLAB_TPM_TELEMETRY* persistedTelemetry);
VOID SvmTpmSetValidationMode(BOOLEAN enabled);
#if defined(NESTED_PROBE_ENABLE)
// NESTED_PROBE (Fase 5 etapa 1): sonda de observacao do init do vgk.
// Implementacao em svm_phaseC.c. Init em PASSIVE (aloca work item + cache de
// ranges RAM); Shutdown faz flush final e libera o work item (bancada).
VOID SvmProbeInit(VOID);
VOID SvmProbeShutdown(VOID);
NTSTATUS SvmProbeDumpIoctl(_Inout_ PVOID Buffer, _In_ ULONG InLen, _In_ ULONG OutLen, _Out_ PULONG_PTR Info);
NTSTATUS SvmProbeReadPhysIoctl(_Inout_ PVOID Buffer, _In_ ULONG InLen, _In_ ULONG OutLen, _Out_ PULONG_PTR Info);
#endif
NTSTATUS SvmPhaseFRestoreConfig(
    _In_ const HVLAB_PHASEF_REQUEST* persistedConfig);
NTSTATUS SvmNptRestoreTelemetry(
    _In_ const HVLAB_NPT_RESULT* persistedTelemetry);
BOOLEAN HvHalTransformCpuid(
    _In_opt_ const HVLAB_IDENTITY_PROFILE* profile,
    _In_ UINT32 leaf,
    _In_ UINT32 subleaf,
    _Inout_ UINT32* eax,
    _Inout_ UINT32* ebx,
    _Inout_ UINT32* ecx,
    _Inout_ UINT32* edx);
BOOLEAN HvHalTransformMsrRead(
    _In_opt_ const HVLAB_IDENTITY_PROFILE* profile,
    _In_ UINT32 msr,
    _In_ UINT64 originalValue,
    _Out_ UINT64* transformedValue);
BOOLEAN HvHalTransformMsrWrite(
    _In_opt_ const HVLAB_IDENTITY_PROFILE* profile,
    _In_ UINT32 msr,
    _In_ UINT64 guestValue,
    _Out_ UINT64* hostValue);

static __forceinline VOID HvPhaseGUpdateMaximum(
    _Inout_ volatile LONG64* target,
    _In_ UINT64 value)
{
    LONG64 observed = InterlockedCompareExchange64(target, 0, 0);

    while (value > (UINT64)observed) {
        LONG64 previous = InterlockedCompareExchange64(
            target, (LONG64)value, observed);
        if (previous == observed)
            break;
        observed = previous;
    }
}

static __forceinline VOID HvPhaseGRecordLock(
    _In_ ULONG lockId,
    _In_ UINT64 waitCycles)
{
    PHV_PHASEG_LOCK_METRICS metrics;

    if (lockId >= HVLAB_PHASEG_LOCK_COUNT)
        return;
    metrics = &g_PhaseGLockMetrics[lockId];
    InterlockedIncrement64(&metrics->AcquisitionCount);
    InterlockedExchangeAdd64(&metrics->WaitCycles, (LONG64)waitCycles);
    if (waitCycles > 4096ULL)
        InterlockedIncrement64(&metrics->ContentionCount);
    HvPhaseGUpdateMaximum(&metrics->MaximumWaitCycles, waitCycles);
}

static __forceinline VOID HvPhaseGAcquireLock(
    _Inout_ PHV_PHASEG_LOCK_CELL cell,
    _In_ ULONG lockId,
    _Out_ PKIRQL oldIrql)
{
    UINT64 begin = HvTelemetryNowSerialized();
    UINT64 end;
    ULONG cpu;

    KeAcquireSpinLock(&cell->Lock, oldIrql);
    end = HvTelemetryNowSerialized();
    cpu = HvCurrentCpuIndex();
    if (cpu < HV_MAX_CPUS)
        g_PhaseGPendingWaits[cpu].WaitCycles[lockId] = end - begin;
}

static __forceinline VOID HvPhaseGAcquireLockAtDpcLevel(
    _Inout_ PHV_PHASEG_LOCK_CELL cell,
    _In_ ULONG lockId)
{
    UINT64 begin = HvTelemetryNowSerialized();
    UINT64 end;
    ULONG cpu;

    KeAcquireSpinLockAtDpcLevel(&cell->Lock);
    end = HvTelemetryNowSerialized();
    cpu = HvCurrentCpuIndex();
    if (cpu < HV_MAX_CPUS)
        g_PhaseGPendingWaits[cpu].WaitCycles[lockId] = end - begin;
}

static __forceinline VOID HvPhaseGReleaseLock(
    _Inout_ PHV_PHASEG_LOCK_CELL cell,
    _In_ ULONG lockId,
    _In_ KIRQL oldIrql)
{
    ULONG cpu = HvCurrentCpuIndex();
    UINT64 waitCycles = cpu < HV_MAX_CPUS
        ? g_PhaseGPendingWaits[cpu].WaitCycles[lockId] : 0;

    KeReleaseSpinLock(&cell->Lock, oldIrql);
    HvPhaseGRecordLock(lockId, waitCycles);
}

static __forceinline VOID HvPhaseGReleaseLockFromDpcLevel(
    _Inout_ PHV_PHASEG_LOCK_CELL cell,
    _In_ ULONG lockId)
{
    ULONG cpu = HvCurrentCpuIndex();
    UINT64 waitCycles = cpu < HV_MAX_CPUS
        ? g_PhaseGPendingWaits[cpu].WaitCycles[lockId] : 0;

    KeReleaseSpinLockFromDpcLevel(&cell->Lock);
    HvPhaseGRecordLock(lockId, waitCycles);
}

static VOID HvPhaseGResetLockMetrics(VOID)
{
    ULONG index;
    ULONG cpu;

    for (index = 0; index < HVLAB_PHASEG_LOCK_COUNT; ++index) {
        PHV_PHASEG_LOCK_METRICS metrics = &g_PhaseGLockMetrics[index];
        metrics->Version = HVLAB_PHASEG_VERSION;
        metrics->Size = sizeof(*metrics);
        metrics->LockId = index;
        metrics->Flags = 0;
        InterlockedExchange64(&metrics->AcquisitionCount, 0);
        InterlockedExchange64(&metrics->ContentionCount, 0);
        InterlockedExchange64(&metrics->WaitCycles, 0);
        InterlockedExchange64(&metrics->MaximumWaitCycles, 0);
    }
    for (cpu = 0; cpu < HV_MAX_CPUS; ++cpu) {
        g_PhaseGPendingWaits[cpu].Version = HVLAB_PHASEG_VERSION;
        g_PhaseGPendingWaits[cpu].Size = sizeof(g_PhaseGPendingWaits[cpu]);
        for (index = 0; index < HVLAB_PHASEG_LOCK_COUNT; ++index)
            g_PhaseGPendingWaits[cpu].WaitCycles[index] = 0;
    }
}

static const HVLAB_IDENTITY_PROFILE* HvIdentityActiveProfileNoLock(VOID)
{
    LONG slot = ReadNoFence(&g_IdentityActiveSlot) & 1;
    return &g_IdentityProfiles[slot].Profile;
}

VOID HvPhaseDReadMsrTscPolicy(_Out_ PHV_MSR_TSC_POLICY policy)
{
    LONG slot;
    UINT64 generation;

    if (!policy)
        return;

    for (;;) {
        slot = ReadNoFence(&g_MsrTscActiveSlot) & 1;
        generation = g_MsrTscPolicies[slot].Policy.Generation;
        KeMemoryBarrier();
        RtlCopyMemory(policy, &g_MsrTscPolicies[slot].Policy, sizeof(*policy));
        KeMemoryBarrier();
        if (slot == (ReadNoFence(&g_MsrTscActiveSlot) & 1) &&
            generation == g_MsrTscPolicies[slot].Policy.Generation &&
            generation == policy->Generation) {
            return;
        }
    }
}

static VOID HvPhaseDSetTscOffsetLocked(_In_ INT64 offset)
{
    LONG activeSlot = ReadNoFence(&g_MsrTscActiveSlot) & 1;
    LONG nextSlot = activeSlot ^ 1;
    HV_MSR_TSC_POLICY next = g_MsrTscPolicies[activeSlot].Policy;
    const INT64 maxOffset = (INT64)(1ULL << 47);

    // TSC-HARDEN: limitar offset para evitar underflow/overflow de 64 bits
    // quando somado ao host TSC. 2^47 ciclos ~ 140 anos a 3,9 GHz.
    if (offset > maxOffset)
        offset = maxOffset;
    else if (offset < -maxOffset)
        offset = -maxOffset;

    next.Generation++;
    next.TscOffset = offset;
    next.Flags = HVLAB_MSR_TSC_FLAG_OFFSET_VALID;
    RtlCopyMemory(&g_MsrTscPolicies[nextSlot].Policy, &next, sizeof(next));
    KeMemoryBarrier();
    InterlockedExchange(&g_MsrTscActiveSlot, nextSlot);
}

static VOID HvIdentityAcquireAll(_Out_ PKIRQL oldIrql)
{
    HvPhaseGAcquireLock(&g_ResourceLocks.Cpuid, HVLAB_PHASEG_LOCK_CPUID, oldIrql);
    HvPhaseGAcquireLockAtDpcLevel(&g_ResourceLocks.Msr, HVLAB_PHASEG_LOCK_MSR);
    HvPhaseGAcquireLockAtDpcLevel(&g_ResourceLocks.Firmware, HVLAB_PHASEG_LOCK_FIRMWARE);
}

static VOID HvIdentityReleaseAll(_In_ KIRQL oldIrql)
{
    HvPhaseGReleaseLockFromDpcLevel(&g_ResourceLocks.Firmware, HVLAB_PHASEG_LOCK_FIRMWARE);
    HvPhaseGReleaseLockFromDpcLevel(&g_ResourceLocks.Msr, HVLAB_PHASEG_LOCK_MSR);
    HvPhaseGReleaseLock(&g_ResourceLocks.Cpuid, HVLAB_PHASEG_LOCK_CPUID, oldIrql);
}

static VOID HvIdentitySnapshotCpuid(_Out_ PHVLAB_IDENTITY_PROFILE snapshot)
{
    const HVLAB_IDENTITY_PROFILE* active;
    KIRQL oldIrql;

    HvPhaseGAcquireLock(&g_ResourceLocks.Cpuid, HVLAB_PHASEG_LOCK_CPUID, &oldIrql);
    active = HvIdentityActiveProfileNoLock();
    snapshot->Generation = active->Generation;
    snapshot->CpuidRuleCount = active->CpuidRuleCount;
    RtlCopyMemory(snapshot->CpuidRules, active->CpuidRules,
                  active->CpuidRuleCount * sizeof(active->CpuidRules[0]));
    HvPhaseGReleaseLock(&g_ResourceLocks.Cpuid, HVLAB_PHASEG_LOCK_CPUID, oldIrql);
}

static VOID HvIdentitySnapshotMsr(_Out_ PHVLAB_IDENTITY_PROFILE snapshot)
{
    const HVLAB_IDENTITY_PROFILE* active;
    KIRQL oldIrql;

    HvPhaseGAcquireLock(&g_ResourceLocks.Msr, HVLAB_PHASEG_LOCK_MSR, &oldIrql);
    active = HvIdentityActiveProfileNoLock();
    snapshot->Generation = active->Generation;
    snapshot->MsrRuleCount = active->MsrRuleCount;
    RtlCopyMemory(snapshot->MsrRules, active->MsrRules,
                  active->MsrRuleCount * sizeof(active->MsrRules[0]));
    HvPhaseGReleaseLock(&g_ResourceLocks.Msr, HVLAB_PHASEG_LOCK_MSR, oldIrql);
}

// Exportado para svm_phaseC.c: copia regras de MSR do perfil HIC ativo para
// armazenamento local por-vCPU.  Chamada apenas em PASSIVE_LEVEL.
VOID HvIdentityCopyMsrRulesForSvm(
    _Out_writes_(HVLAB_IDENTITY_MAX_MSR_RULES) HVLAB_IDENTITY_MSR_RULE* rules,
    _Out_ PULONG count)
{
    HVLAB_IDENTITY_PROFILE snapshot;

    HvIdentitySnapshotMsr(&snapshot);
    *count = snapshot.MsrRuleCount <= HVLAB_IDENTITY_MAX_MSR_RULES
        ? snapshot.MsrRuleCount : HVLAB_IDENTITY_MAX_MSR_RULES;
    RtlCopyMemory(rules, snapshot.MsrRules,
                  (*count) * sizeof(rules[0]));
}

static VOID HvIdentitySnapshotFirmware(_Out_ PHVLAB_IDENTITY_PROFILE snapshot)
{
    const HVLAB_IDENTITY_PROFILE* active;
    KIRQL oldIrql;

    HvPhaseGAcquireLock(&g_ResourceLocks.Firmware, HVLAB_PHASEG_LOCK_FIRMWARE, &oldIrql);
    active = HvIdentityActiveProfileNoLock();
    snapshot->Generation = active->Generation;
    snapshot->SmbiosRule = active->SmbiosRule;
    snapshot->PciRule = active->PciRule;
    snapshot->EdidRule = active->EdidRule;
    HvPhaseGReleaseLock(&g_ResourceLocks.Firmware, HVLAB_PHASEG_LOCK_FIRMWARE, oldIrql);
}

static VOID HvIdentitySnapshotAll(_Out_ PHVLAB_IDENTITY_PROFILE snapshot)
{
    KIRQL oldIrql;

    HvIdentityAcquireAll(&oldIrql);
    RtlCopyMemory(snapshot, HvIdentityActiveProfileNoLock(), sizeof(*snapshot));
    HvIdentityReleaseAll(oldIrql);
}

static VOID HvIdentityFillResult(
    _Out_ PHVLAB_IDENTITY_PROFILE_RESULT result,
    _In_ NTSTATUS status,
    _In_ const HVLAB_IDENTITY_PROFILE* profile)
{
    RtlZeroMemory(result, sizeof(*result));
    result->Version = HVLAB_IDENTITY_PROFILE_VERSION;
    result->Status = (INT32)status;
    result->ActiveGeneration = profile->Generation;
    result->ActiveProfileId = profile->ProfileId;
    result->CpuidRuleCount = profile->CpuidRuleCount;
    result->MsrRuleCount = profile->MsrRuleCount;
    result->SmbiosRuleActive =
        profile->SmbiosRule.Flags == HVLAB_IDENTITY_RULE_ENABLED ? 1U : 0U;
    result->PciRuleActive =
        profile->PciRule.Flags == HVLAB_IDENTITY_RULE_ENABLED ? 1U : 0U;
    result->EdidRuleActive =
        profile->EdidRule.Flags == HVLAB_IDENTITY_RULE_ENABLED ? 1U : 0U;
}

static NTSTATUS HvIdentityValidateProfile(
    _In_ const HVLAB_IDENTITY_PROFILE* profile)
{
    if (profile->Version != HVLAB_IDENTITY_PROFILE_VERSION ||
        profile->Size != sizeof(*profile)) {
        return STATUS_REVISION_MISMATCH;
    }
    if (profile->CpuidRuleCount > HVLAB_IDENTITY_MAX_CPUID_RULES ||
        profile->MsrRuleCount > HVLAB_IDENTITY_MAX_MSR_RULES ||
        profile->Reserved != 0) {
        return STATUS_INVALID_PARAMETER;
    }

    for (ULONG i = 0; i < profile->CpuidRuleCount; ++i) {
        const HVLAB_IDENTITY_CPUID_RULE* rule = &profile->CpuidRules[i];
        if (rule->Flags != HVLAB_IDENTITY_RULE_ENABLED || rule->Reserved != 0)
            return STATUS_INVALID_PARAMETER;
        for (ULONG j = 0; j < i; ++j) {
            const HVLAB_IDENTITY_CPUID_RULE* prior = &profile->CpuidRules[j];
            if (prior->Leaf == rule->Leaf && prior->Subleaf == rule->Subleaf)
                return STATUS_INVALID_PARAMETER;
        }
    }

    for (ULONG i = 0; i < profile->MsrRuleCount; ++i) {
        const HVLAB_IDENTITY_MSR_RULE* rule = &profile->MsrRules[i];
        const UINT32 allowed = HVLAB_IDENTITY_MSR_TRANSFORM_READ |
                               HVLAB_IDENTITY_MSR_TRANSFORM_WRITE;
        if (rule->Flags == 0 || (rule->Flags & ~allowed) != 0)
            return STATUS_INVALID_PARAMETER;
        for (ULONG j = 0; j < i; ++j) {
            if (profile->MsrRules[j].Msr == rule->Msr)
                return STATUS_INVALID_PARAMETER;
        }
    }

    {
        const HVLAB_IDENTITY_VALUE_RULE* valueRules[3] = {
            &profile->SmbiosRule, &profile->PciRule, &profile->EdidRule
        };
        for (ULONG i = 0; i < RTL_NUMBER_OF(valueRules); ++i) {
            const HVLAB_IDENTITY_VALUE_RULE* rule = valueRules[i];
            if ((rule->Flags != 0 && rule->Flags != HVLAB_IDENTITY_RULE_ENABLED) ||
                rule->Reserved != 0) {
                return STATUS_INVALID_PARAMETER;
            }
            if (rule->Flags == HVLAB_IDENTITY_RULE_ENABLED &&
                rule->NativeValue == rule->EmulatedValue) {
                return STATUS_INVALID_PARAMETER;
            }
        }
    }
    return STATUS_SUCCESS;
}

static NTSTATUS HvIdentitySelectProfile(
    _In_ const HVLAB_IDENTITY_PROFILE* request,
    _Out_ PHVLAB_IDENTITY_PROFILE_RESULT result)
{
    HVLAB_IDENTITY_PROFILE candidate;
    const HVLAB_IDENTITY_PROFILE* active;
    NTSTATUS status;
    LONG activeSlot;
    LONG nextSlot;
    KIRQL oldIrql;

    if (request == NULL || result == NULL)
        return STATUS_INVALID_PARAMETER;

    RtlCopyMemory(&candidate, request, sizeof(candidate));
    status = HvIdentityValidateProfile(&candidate);

    // Ensure a HIC hardware profile is loaded before entering the identity
    // locks.  HicLoadProfile allocates pool and touches the registry, so it
    // must run at PASSIVE_LEVEL and cannot run while we hold the identity
    // spin-locks at DISPATCH_LEVEL.
#if defined(SMBIOS_SPOOF_ENABLE) && defined(HARDWARE_IDENTITY_ENABLE)
    if (NT_SUCCESS(status) && candidate.SmbiosRule.Flags == HVLAB_IDENTITY_RULE_ENABLED &&
        HicGetActiveProfile() == NULL) {
        NTSTATUS loadStatus = HicLoadProfile(HIC_ERA_HIGH_END_2018);
        if (!NT_SUCCESS(loadStatus)) {
            DbgPrintEx(DPFLTR_IHVDRIVER_ID, DPFLTR_ERROR_LEVEL,
                       "HvCore/Identity: HicLoadProfile(default) failed status=%08X\n",
                       loadStatus);
        }
    }
#endif

    HvIdentityAcquireAll(&oldIrql);
    active = HvIdentityActiveProfileNoLock();
    if (NT_SUCCESS(status) && candidate.Generation <= active->Generation)
        status = STATUS_INVALID_PARAMETER;

    if (NT_SUCCESS(status)) {
        activeSlot = ReadNoFence(&g_IdentityActiveSlot) & 1;
        nextSlot = activeSlot ^ 1;
        RtlCopyMemory(&g_IdentityProfiles[nextSlot].Profile, &candidate,
                      sizeof(candidate));
        KeMemoryBarrier();
        InterlockedExchange(&g_IdentityActiveSlot, nextSlot);
        active = &g_IdentityProfiles[nextSlot].Profile;
    }
    HvIdentityFillResult(result, status, active);
    HvIdentityReleaseAll(oldIrql);

    // Install the SMBIOS shadow intercept after releasing the identity locks.
    // This path touches mssmbios.sys pages and allocates non-paged pool, so it
    // must remain at PASSIVE_LEVEL.
#if defined(SMBIOS_SPOOF_ENABLE) && defined(HARDWARE_IDENTITY_ENABLE)
    if (NT_SUCCESS(status) && candidate.SmbiosRule.Flags == HVLAB_IDENTITY_RULE_ENABLED) {
        PHIC_HARDWARE_PROFILE hicProfile = HicGetActiveProfile();
        if (hicProfile) {
            NTSTATUS ftStatus = SmbiosInstallInterceptFromProfile(hicProfile);
            if (!NT_SUCCESS(ftStatus)) {
                DbgPrintEx(DPFLTR_IHVDRIVER_ID, DPFLTR_ERROR_LEVEL,
                           "HvCore/Identity: SMBIOS intercept install failed status=%08X\n",
                           ftStatus);
            }
        } else {
            DbgPrintEx(DPFLTR_IHVDRIVER_ID, DPFLTR_ERROR_LEVEL,
                       "HvCore/Identity: no HIC profile, skipping SMBIOS firmware-table patch\n");
        }
    }
#endif

    return status;
}

// -----------------------------------------------------------------------------
// HIC hardware-era profile loader (gap #2: replaces hardcoded era).
// Only allowed while the hypervisor is DORMANT (no resident guest) because
// SMBIOS/PCI spoofing reconfigures NPT shadow regions and the PCI config cache.
// -----------------------------------------------------------------------------
static NTSTATUS HvLoadHicProfile(
    _In_ const HVLAB_LOAD_HIC_PROFILE_REQUEST* request,
    _Out_ PHVLAB_LOAD_HIC_PROFILE_RESULT result)
{
    NTSTATUS status = STATUS_SUCCESS;
    HIC_HARDWARE_ERA era;

    if (request == NULL || result == NULL)
        return STATUS_INVALID_PARAMETER;

    RtlZeroMemory(result, sizeof(*result));
    result->Version = HVLAB_IDENTITY_PROFILE_VERSION;

    if (request->Version != 1U ||
        request->Reserved0 != 0 ||
        request->Reserved1 != 0) {
        result->Status = (INT32)STATUS_INVALID_PARAMETER;
        result->ActiveEra = (UINT32)HIC_ERA_UNKNOWN;
        return STATUS_INVALID_PARAMETER;
    }

    // Only safe while no guest is resident.  NptShadowUnregisterAll touches
    // per-vCPU NPT page tables and must not race a running VMRUN.
    if (InterlockedCompareExchange((volatile LONG*)&g_Hv.State,
                                   HvStateOff, HvStateOff) != HvStateOff) {
        result->Status = (INT32)STATUS_DEVICE_BUSY;
        result->ActiveEra = (UINT32)HicGetActiveEra();
        return STATUS_DEVICE_BUSY;
    }

    era = (HIC_HARDWARE_ERA)request->Era;
    if (era >= HIC_MAX_PROFILES && era != HIC_ERA_CUSTOM) {
        result->Status = (INT32)STATUS_INVALID_PARAMETER;
        result->ActiveEra = (UINT32)HicGetActiveEra();
        return STATUS_INVALID_PARAMETER;
    }
    if (era == HIC_ERA_CUSTOM) {
        result->Status = (INT32)STATUS_NOT_IMPLEMENTED;
        result->ActiveEra = (UINT32)HicGetActiveEra();
        return STATUS_NOT_IMPLEMENTED;
    }

    HicUnloadProfile();
    status = HicLoadProfile(era);

    // Synchronize the HIC-derived MSR identity rules into the active
    // HVLAB_IDENTITY_PROFILE so the SVM MSRPM arms them on next launch.
    if (NT_SUCCESS(status)) {
        HVLAB_IDENTITY_PROFILE candidate;
        const HVLAB_IDENTITY_PROFILE* active;
        LONG activeSlot, nextSlot;
        KIRQL oldIrql;
        ULONG ruleCount;

        HvIdentityAcquireAll(&oldIrql);
        active = HvIdentityActiveProfileNoLock();
        RtlCopyMemory(&candidate, active, sizeof(candidate));
        candidate.Generation++;
        HicGetMsrRulesForEra(era, candidate.MsrRules, &ruleCount);
        candidate.MsrRuleCount = ruleCount;

        status = HvIdentityValidateProfile(&candidate);
        if (NT_SUCCESS(status)) {
            activeSlot = ReadNoFence(&g_IdentityActiveSlot) & 1;
            nextSlot = activeSlot ^ 1;
            RtlCopyMemory(&g_IdentityProfiles[nextSlot].Profile,
                          &candidate, sizeof(candidate));
            KeMemoryBarrier();
            InterlockedExchange(&g_IdentityActiveSlot, nextSlot);
        }
        HvIdentityReleaseAll(oldIrql);
    }

    result->Status = (INT32)status;
    result->ActiveEra = (UINT32)HicGetActiveEra();
    return status;
}

static HV_IDENTITY_STATUS HvIdentityTransformValueLocked(
    _In_ const HVLAB_IDENTITY_VALUE_RULE* rule,
    _In_ UINT64 nativeValue,
    _Out_ UINT64* value)
{
    *value = nativeValue;
    if (rule->Flags == 0)
        return HV_IDENTITY_STATUS_NATIVE;
    if (rule->Flags != HVLAB_IDENTITY_RULE_ENABLED ||
        rule->NativeValue != nativeValue ||
        rule->EmulatedValue == nativeValue) {
        return HV_IDENTITY_STATUS_UNKNOWN;
    }
    *value = rule->EmulatedValue;
    return HV_IDENTITY_STATUS_EMULATED;
}

static VOID HvPhaseCFillConfigResult(
    _Out_ PHVLAB_CONFIG_RESULT result,
    _In_ NTSTATUS status)
{
    HVLAB_CONFIG_PROFILE active;
    KIRQL oldIrql;

    HvPhaseGAcquireLock(&g_ResourceLocks.Configuration, HVLAB_PHASEG_LOCK_CONFIG, &oldIrql);
    RtlCopyMemory(&active, HvActiveConfigProfile(), sizeof(active));
    HvPhaseGReleaseLock(&g_ResourceLocks.Configuration, HVLAB_PHASEG_LOCK_CONFIG, oldIrql);

    RtlZeroMemory(result, sizeof(*result));
    result->Version = HVLAB_CONFIG_PROFILE_VERSION;
    result->Status = (INT32)status;
    result->ActiveGeneration = active.Generation;
    result->ActiveMode = active.Mode;
    result->ActiveMsrRuleCount = active.MsrRuleCount;
}

static NTSTATUS HvPhaseCApplyProfile(
    _In_ const HVLAB_CONFIG_PROFILE* request,
    _Out_ PHVLAB_CONFIG_RESULT result)
{
    HVLAB_CONFIG_PROFILE candidate;
    const HVLAB_CONFIG_PROFILE* active;
    ULONG activeSlot;
    ULONG nextSlot;
    NTSTATUS status;
    KIRQL oldIrql;

    if (request == NULL || result == NULL)
        return STATUS_INVALID_PARAMETER;

    RtlCopyMemory(&candidate, request, sizeof(candidate));
    RtlZeroMemory(result, sizeof(*result));
    result->Version = HVLAB_CONFIG_PROFILE_VERSION;

    if (candidate.Size != sizeof(HVLAB_CONFIG_PROFILE) ||
        candidate.Version != HVLAB_CONFIG_PROFILE_VERSION) {
        HvPhaseCFillConfigResult(result, STATUS_REVISION_MISMATCH);
        return STATUS_REVISION_MISMATCH;
    }
    if (candidate.Mode == HVLAB_CONFIG_MODE_EMULATED_STRICT) {
        HvPhaseCFillConfigResult(result, STATUS_NOT_SUPPORTED);
        return STATUS_NOT_SUPPORTED;
    }
    if (candidate.Mode != HVLAB_CONFIG_MODE_NATIVE_PASSTHROUGH &&
        candidate.Mode != HVLAB_CONFIG_MODE_STRICT_NATIVE &&
        candidate.Mode != HVLAB_CONFIG_MODE_EMULATED_ACTIVE) {
        HvPhaseCFillConfigResult(result, STATUS_INVALID_PARAMETER);
        return STATUS_INVALID_PARAMETER;
    }
    if (candidate.MsrRuleCount > HVLAB_CONFIG_MAX_MSR_RULES ||
        candidate.CpuidRuleCount > HVLAB_CONFIG_MAX_CPUID_RULES ||
        candidate.Flags != 0 || candidate.Reserved != 0) {
        HvPhaseCFillConfigResult(result, STATUS_INVALID_PARAMETER);
        return STATUS_INVALID_PARAMETER;
    }

    for (ULONG i = 0; i < candidate.MsrRuleCount; ++i) {
        if (candidate.MsrRules[i].Reserved != 0 ||
            candidate.MsrRules[i].Msr != 0x10U ||
            candidate.MsrRules[i].ReadAction != HVLAB_PROFILE_MSR_READ_NATIVE ||
            candidate.MsrRules[i].WriteAction != HVLAB_PROFILE_MSR_WRITE_REJECT) {
            HvPhaseCFillConfigResult(result, STATUS_INVALID_PARAMETER);
            return STATUS_INVALID_PARAMETER;
        }
        for (ULONG j = 0; j < i; ++j) {
            if (candidate.MsrRules[j].Msr == candidate.MsrRules[i].Msr) {
                HvPhaseCFillConfigResult(result, STATUS_INVALID_PARAMETER);
                return STATUS_INVALID_PARAMETER;
            }
        }
    }

    for (ULONG i = 0; i < candidate.CpuidRuleCount; ++i) {
        const HVLAB_CPUID_RULE* rule = &candidate.CpuidRules[i];

        if (rule->Reserved != 0 || rule->Enabled == 0) {
            HvPhaseCFillConfigResult(result, STATUS_INVALID_PARAMETER);
            return STATUS_INVALID_PARAMETER;
        }
        for (ULONG j = 0; j < i; ++j) {
            const HVLAB_CPUID_RULE* prior = &candidate.CpuidRules[j];
            if (prior->Leaf == rule->Leaf && prior->Subleaf == rule->Subleaf) {
                HvPhaseCFillConfigResult(result, STATUS_INVALID_PARAMETER);
                return STATUS_INVALID_PARAMETER;
            }
        }
    }

    if (InterlockedCompareExchange(&g_ConfigUpdateActive, 1, 0) != 0) {
        HvPhaseCFillConfigResult(result, STATUS_DEVICE_BUSY);
        return STATUS_DEVICE_BUSY;
    }

    status = STATUS_SUCCESS;
    if (g_Hv.State != HvStateOff) {
        status = STATUS_DEVICE_BUSY;
        goto Complete;
    }

    HvPhaseGAcquireLock(&g_ResourceLocks.Configuration, HVLAB_PHASEG_LOCK_CONFIG, &oldIrql);
    active = HvActiveConfigProfile();
    if (candidate.Generation <= active->Generation) {
        HvPhaseGReleaseLock(&g_ResourceLocks.Configuration, HVLAB_PHASEG_LOCK_CONFIG, oldIrql);
        status = STATUS_INVALID_PARAMETER;
        goto Complete;
    }
    activeSlot = (ULONG)(ReadNoFence(&g_Hv.ActiveConfigSlot) & 1);
    nextSlot = activeSlot ^ 1U;
    candidate.Size = sizeof(candidate);
    RtlCopyMemory(&g_Hv.ConfigProfiles[nextSlot], &candidate, sizeof(candidate));
    HvPhaseGReleaseLock(&g_ResourceLocks.Configuration, HVLAB_PHASEG_LOCK_CONFIG, oldIrql);

    status = SvmRebuildMsrpmForAllVcpus(&candidate);
    if (!NT_SUCCESS(status))
        goto Complete;

    HvPhaseGAcquireLock(&g_ResourceLocks.Configuration, HVLAB_PHASEG_LOCK_CONFIG, &oldIrql);
    KeMemoryBarrier();
    InterlockedExchange(&g_Hv.ActiveConfigSlot, (LONG)nextSlot);
    InterlockedExchange64(&g_Hv.ConfigGeneration, (LONG64)candidate.Generation);
    HvPhaseGReleaseLock(&g_ResourceLocks.Configuration, HVLAB_PHASEG_LOCK_CONFIG, oldIrql);

Complete:
    HvPhaseCFillConfigResult(result, status);
    InterlockedExchange(&g_ConfigUpdateActive, 0);
    return status;
}

static NTSTATUS HvTacticalRecord(
    _Inout_updates_bytes_(outputLength) PVOID buffer,
    _In_ ULONG inputLength,
    _In_ ULONG outputLength,
    _Out_ PULONG_PTR information)
{
    HV_TACTICAL_INJECT_ANOMALY request;
    HV_TACTICAL_INJECT_ANOMALY_RESULT result;
    KIRQL oldIrql;

    *information = 0;
    if (buffer == NULL || inputLength != sizeof(request))
        return STATUS_INVALID_PARAMETER;
    if (outputLength < sizeof(result))
        return STATUS_BUFFER_TOO_SMALL;

    RtlCopyMemory(&request, buffer, sizeof(request));
    if (request.Magic != HV_TACTICAL_MAGIC ||
        request.Version != HV_TACTICAL_VERSION ||
        request.AnomalyType >= HV_TACTICAL_ANOMALY_TYPE_COUNT) {
        return STATUS_INVALID_PARAMETER;
    }

    RtlZeroMemory(&result, sizeof(result));
    result.Magic = HV_TACTICAL_MAGIC;
    result.Version = HV_TACTICAL_VERSION;
    result.Status = (INT32)STATUS_SUCCESS;
    result.AnomalyType = request.AnomalyType;
    result.Value = request.Value;

    HvPhaseGAcquireLock(&g_ResourceLocks.Tactical, HVLAB_PHASEG_LOCK_TACTICAL, &oldIrql);
    switch (request.AnomalyType) {
    case HV_TACTICAL_ANOMALY_EPT_VIOLATION:
        (VOID)InterlockedAdd64(&g_Tactical.EptViolationCount,
                               (LONG64)request.Value);
        break;
    case HV_TACTICAL_ANOMALY_MSR_ACCESS:
        (VOID)InterlockedAdd64(&g_Tactical.MsrAccessCount,
                               (LONG64)request.Value);
        break;
    case HV_TACTICAL_ANOMALY_CPUID_ENUM:
        (VOID)InterlockedAdd64(&g_Tactical.CpuidEnumCount,
                               (LONG64)request.Value);
        break;
    default:
        NT_ASSERT(FALSE);
        break;
    }
    (VOID)InterlockedAdd64(&g_Tactical.TotalAnomalyCount,
                           (LONG64)request.Value);

    result.InitialState = g_Tactical.FsmState;
    result.IntermediateState = g_Tactical.FsmState;
    if (g_Tactical.FsmState == HV_TACTICAL_FSM_DORMANT) {
        g_Tactical.FsmState = HV_TACTICAL_FSM_WARMING;
        ++g_Tactical.TransitionCount;
        result.IntermediateState = g_Tactical.FsmState;
    }
    if (g_Tactical.FsmState == HV_TACTICAL_FSM_WARMING) {
        g_Tactical.FsmState = HV_TACTICAL_FSM_ARMED;
        ++g_Tactical.TransitionCount;
    }

    g_Tactical.InitialState = result.InitialState;
    g_Tactical.IntermediateState = result.IntermediateState;
    result.FinalState = g_Tactical.FsmState;
    result.TransitionCount = g_Tactical.TransitionCount;
    result.EptViolationCount = (UINT64)g_Tactical.EptViolationCount;
    result.MsrAccessCount = (UINT64)g_Tactical.MsrAccessCount;
    result.CpuidEnumCount = (UINT64)g_Tactical.CpuidEnumCount;
    result.TotalAnomalyCount = (UINT64)g_Tactical.TotalAnomalyCount;
    HvPhaseGReleaseLock(&g_ResourceLocks.Tactical, HVLAB_PHASEG_LOCK_TACTICAL, oldIrql);

    RtlCopyMemory(buffer, &result, sizeof(result));
    *information = sizeof(result);
    return STATUS_SUCCESS;
}

static NTSTATUS HvTacticalReset(
    _Inout_updates_bytes_(outputLength) PVOID buffer,
    _In_ ULONG inputLength,
    _In_ ULONG outputLength,
    _Out_ PULONG_PTR information)
{
    HV_TACTICAL_RESET_REQUEST request;
    HV_TACTICAL_RESET_RESULT result;
    KIRQL oldIrql;

    *information = 0;
    if (buffer == NULL || inputLength != sizeof(request))
        return STATUS_INVALID_PARAMETER;
    if (outputLength < sizeof(result))
        return STATUS_BUFFER_TOO_SMALL;

    RtlCopyMemory(&request, buffer, sizeof(request));
    if (request.Magic != HV_TACTICAL_MAGIC ||
        request.Version != HV_TACTICAL_VERSION ||
        request.Flags != 0 || request.Reserved != 0) {
        return STATUS_INVALID_PARAMETER;
    }

    RtlZeroMemory(&result, sizeof(result));
    result.Magic = HV_TACTICAL_MAGIC;
    result.Version = HV_TACTICAL_VERSION;
    result.Status = (INT32)STATUS_SUCCESS;

    HvPhaseGAcquireLock(&g_ResourceLocks.Tactical, HVLAB_PHASEG_LOCK_TACTICAL, &oldIrql);
    result.PreviousState = g_Tactical.FsmState;
    g_Tactical.InitialState = HV_TACTICAL_FSM_DORMANT;
    g_Tactical.IntermediateState = HV_TACTICAL_FSM_DORMANT;
    g_Tactical.FsmState = HV_TACTICAL_FSM_DORMANT;
    g_Tactical.TransitionCount = 0;
    (VOID)InterlockedExchange64(&g_Tactical.EptViolationCount, 0);
    (VOID)InterlockedExchange64(&g_Tactical.MsrAccessCount, 0);
    (VOID)InterlockedExchange64(&g_Tactical.CpuidEnumCount, 0);
    (VOID)InterlockedExchange64(&g_Tactical.TotalAnomalyCount, 0);
    result.FinalState = g_Tactical.FsmState;
    result.TransitionCount = g_Tactical.TransitionCount;
    HvPhaseGReleaseLock(&g_ResourceLocks.Tactical, HVLAB_PHASEG_LOCK_TACTICAL, oldIrql);

    RtlCopyMemory(buffer, &result, sizeof(result));
    *information = sizeof(result);
    return STATUS_SUCCESS;
}

static const UINT32 g_HvSha256Constants[64] = {
    0x428A2F98U, 0x71374491U, 0xB5C0FBCFU, 0xE9B5DBA5U,
    0x3956C25BU, 0x59F111F1U, 0x923F82A4U, 0xAB1C5ED5U,
    0xD807AA98U, 0x12835B01U, 0x243185BEU, 0x550C7DC3U,
    0x72BE5D74U, 0x80DEB1FEU, 0x9BDC06A7U, 0xC19BF174U,
    0xE49B69C1U, 0xEFBE4786U, 0x0FC19DC6U, 0x240CA1CCU,
    0x2DE92C6FU, 0x4A7484AAU, 0x5CB0A9DCU, 0x76F988DAU,
    0x983E5152U, 0xA831C66DU, 0xB00327C8U, 0xBF597FC7U,
    0xC6E00BF3U, 0xD5A79147U, 0x06CA6351U, 0x14292967U,
    0x27B70A85U, 0x2E1B2138U, 0x4D2C6DFCU, 0x53380D13U,
    0x650A7354U, 0x766A0ABBU, 0x81C2C92EU, 0x92722C85U,
    0xA2BFE8A1U, 0xA81A664BU, 0xC24B8B70U, 0xC76C51A3U,
    0xD192E819U, 0xD6990624U, 0xF40E3585U, 0x106AA070U,
    0x19A4C116U, 0x1E376C08U, 0x2748774CU, 0x34B0BCB5U,
    0x391C0CB3U, 0x4ED8AA4AU, 0x5B9CCA4FU, 0x682E6FF3U,
    0x748F82EEU, 0x78A5636FU, 0x84C87814U, 0x8CC70208U,
    0x90BEFFFAU, 0xA4506CEBU, 0xBEF9A3F7U, 0xC67178F2U
};

static __forceinline UINT32 HvSha256RotateRight(UINT32 value, UINT32 count)
{
    return (value >> count) | (value << (32U - count));
}

static VOID HvSha256Transform(
    _Inout_ PHV_SHA256_CONTEXT context,
    _In_reads_(HV_SHA256_BLOCK_SIZE) const UINT8* block)
{
    UINT32 words[64];
    UINT32 a;
    UINT32 b;
    UINT32 c;
    UINT32 d;
    UINT32 e;
    UINT32 f;
    UINT32 g;
    UINT32 h;
    ULONG index;

    for (index = 0; index < 16; ++index) {
        ULONG offset = index * 4U;
        words[index] = ((UINT32)block[offset] << 24) |
                       ((UINT32)block[offset + 1U] << 16) |
                       ((UINT32)block[offset + 2U] << 8) |
                       (UINT32)block[offset + 3U];
    }
    for (index = 16; index < 64; ++index) {
        UINT32 s0 = HvSha256RotateRight(words[index - 15U], 7U) ^
                    HvSha256RotateRight(words[index - 15U], 18U) ^
                    (words[index - 15U] >> 3);
        UINT32 s1 = HvSha256RotateRight(words[index - 2U], 17U) ^
                    HvSha256RotateRight(words[index - 2U], 19U) ^
                    (words[index - 2U] >> 10);
        words[index] = words[index - 16U] + s0 + words[index - 7U] + s1;
    }

    a = context->State[0];
    b = context->State[1];
    c = context->State[2];
    d = context->State[3];
    e = context->State[4];
    f = context->State[5];
    g = context->State[6];
    h = context->State[7];
    for (index = 0; index < 64; ++index) {
        UINT32 sum1 = HvSha256RotateRight(e, 6U) ^
                      HvSha256RotateRight(e, 11U) ^
                      HvSha256RotateRight(e, 25U);
        UINT32 choose = (e & f) ^ ((~e) & g);
        UINT32 temporary1 = h + sum1 + choose +
                            g_HvSha256Constants[index] + words[index];
        UINT32 sum0 = HvSha256RotateRight(a, 2U) ^
                      HvSha256RotateRight(a, 13U) ^
                      HvSha256RotateRight(a, 22U);
        UINT32 majority = (a & b) ^ (a & c) ^ (b & c);
        UINT32 temporary2 = sum0 + majority;

        h = g;
        g = f;
        f = e;
        e = d + temporary1;
        d = c;
        c = b;
        b = a;
        a = temporary1 + temporary2;
    }
    context->State[0] += a;
    context->State[1] += b;
    context->State[2] += c;
    context->State[3] += d;
    context->State[4] += e;
    context->State[5] += f;
    context->State[6] += g;
    context->State[7] += h;
    RtlSecureZeroMemory(words, sizeof(words));
}

static VOID HvSha256Initialize(_Out_ PHV_SHA256_CONTEXT context)
{
    RtlZeroMemory(context, sizeof(*context));
    context->State[0] = 0x6A09E667U;
    context->State[1] = 0xBB67AE85U;
    context->State[2] = 0x3C6EF372U;
    context->State[3] = 0xA54FF53AU;
    context->State[4] = 0x510E527FU;
    context->State[5] = 0x9B05688CU;
    context->State[6] = 0x1F83D9ABU;
    context->State[7] = 0x5BE0CD19U;
}

static VOID HvSha256Update(
    _Inout_ PHV_SHA256_CONTEXT context,
    _In_reads_bytes_(length) const UINT8* input,
    _In_ ULONG length)
{
    ULONG consumed = 0;

    context->TotalBytes += length;
    while (consumed < length) {
        ULONG available = HV_SHA256_BLOCK_SIZE - context->BufferLength;
        ULONG remaining = length - consumed;
        ULONG copyLength = remaining < available ? remaining : available;

        RtlCopyMemory(&context->Buffer[context->BufferLength],
                      &input[consumed], copyLength);
        context->BufferLength += copyLength;
        consumed += copyLength;
        if (context->BufferLength == HV_SHA256_BLOCK_SIZE) {
            HvSha256Transform(context, context->Buffer);
            context->BufferLength = 0;
        }
    }
}

static VOID HvSha256Finalize(
    _Inout_ PHV_SHA256_CONTEXT context,
    _Out_writes_(HVLAB_STATE_SHA256_SIZE) UINT8* digest)
{
    UINT64 bitLength = context->TotalBytes * 8ULL;
    ULONG index;

    context->Buffer[context->BufferLength++] = 0x80U;
    if (context->BufferLength > 56U) {
        RtlZeroMemory(&context->Buffer[context->BufferLength],
                      HV_SHA256_BLOCK_SIZE - context->BufferLength);
        HvSha256Transform(context, context->Buffer);
        context->BufferLength = 0;
    }
    RtlZeroMemory(&context->Buffer[context->BufferLength],
                  56U - context->BufferLength);
    for (index = 0; index < 8U; ++index) {
        context->Buffer[63U - index] = (UINT8)(bitLength & 0xFFU);
        bitLength >>= 8;
    }
    HvSha256Transform(context, context->Buffer);
    for (index = 0; index < 8U; ++index) {
        digest[index * 4U] = (UINT8)(context->State[index] >> 24);
        digest[index * 4U + 1U] = (UINT8)(context->State[index] >> 16);
        digest[index * 4U + 2U] = (UINT8)(context->State[index] >> 8);
        digest[index * 4U + 3U] = (UINT8)context->State[index];
    }
    RtlSecureZeroMemory(context, sizeof(*context));
}

VOID HvSha256Buffer(
    _In_reads_bytes_(length) const UINT8* input,
    _In_ ULONG length,
    _Out_writes_(HVLAB_STATE_SHA256_SIZE) UINT8* digest)
{
    HV_SHA256_CONTEXT context;

    if (!input || !digest)
        return;
    HvSha256Initialize(&context);
    HvSha256Update(&context, input, length);
    HvSha256Finalize(&context, digest);
}

static VOID HvStateComputeDigest(
    _Inout_ PHV_STATE_FILE_BLOB blob,
    _Out_writes_(HVLAB_STATE_SHA256_SIZE) UINT8* digest)
{
    HV_SHA256_CONTEXT context;

    RtlZeroMemory(blob->Header.SHA256, sizeof(blob->Header.SHA256));
    HvSha256Initialize(&context);
    HvSha256Update(&context, (const UINT8*)blob, sizeof(*blob));
    HvSha256Finalize(&context, digest);
}

static BOOLEAN HvStateDigestValid(_Inout_ PHV_STATE_FILE_BLOB blob)
{
    UINT8 expected[HVLAB_STATE_SHA256_SIZE];
    UINT8 actual[HVLAB_STATE_SHA256_SIZE];
    UINT8 difference = 0;
    ULONG index;

    RtlCopyMemory(expected, blob->Header.SHA256, sizeof(expected));
    HvStateComputeDigest(blob, actual);
    RtlCopyMemory(blob->Header.SHA256, expected, sizeof(expected));
    for (index = 0; index < sizeof(expected); ++index)
        difference |= expected[index] ^ actual[index];
    RtlSecureZeroMemory(actual, sizeof(actual));
    RtlSecureZeroMemory(expected, sizeof(expected));
    return difference == 0;
}

static VOID HvStateAcquireAll(_Out_ PKIRQL oldIrql)
{
    HvPhaseGAcquireLock(&g_ResourceLocks.Cpuid,
                        HVLAB_PHASEG_LOCK_CPUID, oldIrql);
    HvPhaseGAcquireLockAtDpcLevel(&g_ResourceLocks.Msr,
                                  HVLAB_PHASEG_LOCK_MSR);
    HvPhaseGAcquireLockAtDpcLevel(&g_ResourceLocks.Firmware,
                                  HVLAB_PHASEG_LOCK_FIRMWARE);
    HvPhaseGAcquireLockAtDpcLevel(&g_ResourceLocks.Configuration,
                                  HVLAB_PHASEG_LOCK_CONFIG);
    HvPhaseGAcquireLockAtDpcLevel(&g_ResourceLocks.Tactical,
                                  HVLAB_PHASEG_LOCK_TACTICAL);
    HvPhaseGAcquireLockAtDpcLevel(&g_ResourceLocks.Npt,
                                  HVLAB_PHASEG_LOCK_NPT);
    HvPhaseGAcquireLockAtDpcLevel(&g_ResourceLocks.Tpm,
                                  HVLAB_PHASEG_LOCK_TPM);
    HvPhaseGAcquireLockAtDpcLevel(&g_ResourceLocks.State,
                                  HVLAB_PHASEG_LOCK_STATE);
    HvPhaseGAcquireLockAtDpcLevel(&g_ResourceLocks.SecureBoot,
                                  HVLAB_PHASEG_LOCK_SECURE_BOOT);
}

static VOID HvStateReleaseAll(_In_ KIRQL oldIrql)
{
    HvPhaseGReleaseLockFromDpcLevel(&g_ResourceLocks.SecureBoot,
                                    HVLAB_PHASEG_LOCK_SECURE_BOOT);
    HvPhaseGReleaseLockFromDpcLevel(&g_ResourceLocks.State,
                                    HVLAB_PHASEG_LOCK_STATE);
    HvPhaseGReleaseLockFromDpcLevel(&g_ResourceLocks.Tpm,
                                    HVLAB_PHASEG_LOCK_TPM);
    HvPhaseGReleaseLockFromDpcLevel(&g_ResourceLocks.Npt,
                                    HVLAB_PHASEG_LOCK_NPT);
    HvPhaseGReleaseLockFromDpcLevel(&g_ResourceLocks.Tactical,
                                    HVLAB_PHASEG_LOCK_TACTICAL);
    HvPhaseGReleaseLockFromDpcLevel(&g_ResourceLocks.Configuration,
                                    HVLAB_PHASEG_LOCK_CONFIG);
    HvPhaseGReleaseLockFromDpcLevel(&g_ResourceLocks.Firmware,
                                    HVLAB_PHASEG_LOCK_FIRMWARE);
    HvPhaseGReleaseLockFromDpcLevel(&g_ResourceLocks.Msr,
                                    HVLAB_PHASEG_LOCK_MSR);
    HvPhaseGReleaseLock(&g_ResourceLocks.Cpuid,
                        HVLAB_PHASEG_LOCK_CPUID, oldIrql);
}

static NTSTATUS HvStateValidateConfiguration(
    _In_ const HVLAB_CONFIG_PROFILE* profile)
{
    ULONG index;
    ULONG prior;

    if (profile->Version != HVLAB_CONFIG_PROFILE_VERSION ||
        profile->Size != sizeof(*profile))
        return STATUS_REVISION_MISMATCH;
    if (profile->Generation == 0 ||
        (profile->Mode != HVLAB_CONFIG_MODE_NATIVE_PASSTHROUGH &&
         profile->Mode != HVLAB_CONFIG_MODE_STRICT_NATIVE &&
         profile->Mode != HVLAB_CONFIG_MODE_EMULATED_ACTIVE) ||
        profile->MsrRuleCount > HVLAB_CONFIG_MAX_MSR_RULES ||
        profile->CpuidRuleCount > HVLAB_CONFIG_MAX_CPUID_RULES ||
        profile->Flags != 0 || profile->Reserved != 0)
        return STATUS_INVALID_PARAMETER;
    for (index = 0; index < profile->MsrRuleCount; ++index) {
        const HVLAB_MSR_RULE* rule = &profile->MsrRules[index];
        if (rule->Reserved != 0 || rule->Msr != 0x10U ||
            rule->ReadAction != HVLAB_PROFILE_MSR_READ_NATIVE ||
            rule->WriteAction != HVLAB_PROFILE_MSR_WRITE_REJECT)
            return STATUS_INVALID_PARAMETER;
        for (prior = 0; prior < index; ++prior) {
            if (profile->MsrRules[prior].Msr == rule->Msr)
                return STATUS_INVALID_PARAMETER;
        }
    }
    for (index = 0; index < profile->CpuidRuleCount; ++index) {
        const HVLAB_CPUID_RULE* rule = &profile->CpuidRules[index];
        if (rule->Reserved != 0 || rule->Enabled == 0)
            return STATUS_INVALID_PARAMETER;
        for (prior = 0; prior < index; ++prior) {
            if (profile->CpuidRules[prior].Leaf == rule->Leaf &&
                profile->CpuidRules[prior].Subleaf == rule->Subleaf)
                return STATUS_INVALID_PARAMETER;
        }
    }
    return STATUS_SUCCESS;
}

static NTSTATUS HvStateValidateTpm(
    _In_ const HVLAB_TPM_TELEMETRY* telemetry)
{
    ULONG index;

    if (telemetry->Version != HVLAB_TPM_TELEMETRY_VERSION ||
        telemetry->Size != sizeof(*telemetry) ||
        telemetry->TPMVersion != HVLAB_TPM_VERSION_20 ||
        telemetry->ControlAreaPa != HVLAB_TPM_CONTROL_AREA_PA)
        return STATUS_REVISION_MISMATCH;
    for (index = 0; index < HVLAB_TPM_PCR_COUNT; ++index) {
        const HVLAB_TPM_PCR_VALUE* value = &telemetry->PCRValues[index];
        if (value->Version != HVLAB_TPM_TELEMETRY_VERSION ||
            value->Size != sizeof(*value) || value->PcrIndex != index ||
            value->Algorithm != HVLAB_TPM2_ALG_SHA256 ||
            (value->Valid != 0 &&
             value->DigestSize != HVLAB_TPM_DIGEST_SIZE))
            return STATUS_INVALID_PARAMETER;
    }
    for (index = 0; index < HVLAB_TPM_EXTEND_LOG_COUNT; ++index) {
        const HVLAB_TPM_EXTEND_LOG_ENTRY* entry =
            &telemetry->ExtendLog[index];
        if (entry->Version != HVLAB_TPM_TELEMETRY_VERSION ||
            entry->Size != sizeof(*entry))
            return STATUS_INVALID_PARAMETER;
    }
    return STATUS_SUCCESS;
}

static NTSTATUS HvStateValidateNptConfiguration(
    _In_ const HVLAB_PHASEF_REQUEST* configuration)
{
    if (configuration->Version != HVLAB_PHASEF_VERSION ||
        configuration->Size != sizeof(*configuration) ||
        configuration->Operation != HVLAB_PHASEF_OPERATION_APPLY_CONFIG ||
        configuration->Flags != 0 || configuration->ConfigGeneration == 0 ||
        configuration->Profile > HVLAB_PHASEF_PROFILE_DIAGNOSTIC ||
        configuration->LogLevel > HVLAB_PHASEF_LOG_ALL_NPF ||
        configuration->AnomalyWindowUs < HVLAB_PHASEF_MIN_WINDOW_US ||
        configuration->AnomalyWindowUs > HVLAB_PHASEF_MAX_WINDOW_US ||
        configuration->RepeatThreshold < HVLAB_PHASEF_MIN_REPEAT_THRESHOLD ||
        configuration->RepeatThreshold > HVLAB_PHASEF_MAX_REPEAT_THRESHOLD ||
        configuration->RateThreshold < HVLAB_PHASEF_MIN_RATE_THRESHOLD ||
        configuration->RateThreshold > HVLAB_PHASEF_MAX_RATE_THRESHOLD ||
        configuration->MaxEvents != 0 || configuration->Reserved[0] != 0 ||
        configuration->Reserved[1] != 0)
        return STATUS_INVALID_PARAMETER;
    return STATUS_SUCCESS;
}

static NTSTATUS HvStateValidateProfile(
    _In_ const HVLAB_STATE_PROFILE* profile)
{
    NTSTATUS status;

    if (profile->Version != HVLAB_STATE_VERSION ||
        profile->Size != sizeof(*profile))
        return STATUS_REVISION_MISMATCH;
    if (profile->Generation == 0 || profile->Reserved != 0 ||
        (profile->Flags & ~HVLAB_STATE_PROFILE_FLAG_TPM_HISTORY) != 0 ||
        profile->Npt.Version != HVLAB_NPT_VERSION ||
        profile->Npt.Size != sizeof(profile->Npt) ||
        profile->TscGeneration == 0 ||
        profile->TscFlags != HVLAB_MSR_TSC_FLAG_OFFSET_VALID)
        return STATUS_INVALID_PARAMETER;
    status = HvIdentityValidateProfile(&profile->Identity);
    if (!NT_SUCCESS(status))
        return status;
    status = HvStateValidateConfiguration(&profile->Configuration);
    if (!NT_SUCCESS(status))
        return status;
    status = HvStateValidateTpm(&profile->Tpm);
    if (!NT_SUCCESS(status))
        return status;
    return HvStateValidateNptConfiguration(&profile->NptConfiguration);
}

static NTSTATUS HvStateValidateBlob(
    _Inout_ PHV_STATE_FILE_BLOB blob,
    _Out_ PUINT32 validationMask)
{
    NTSTATUS status;
    UINT32 mask = 0;

    if (blob->Header.Size == sizeof(blob->Header) &&
        blob->Header.ProfileSize == sizeof(blob->Profile) &&
        blob->Header.Reserved == 0 && blob->Header.Flags == 0)
        mask |= HVLAB_STATE_VALIDATE_HEADER;
    else {
        *validationMask = mask;
        return STATUS_INFO_LENGTH_MISMATCH;
    }
    if (blob->Header.Version == HVLAB_STATE_VERSION &&
        blob->Profile.Version == HVLAB_STATE_VERSION)
        mask |= HVLAB_STATE_VALIDATE_VERSION;
    else {
        *validationMask = mask;
        return STATUS_REVISION_MISMATCH;
    }
    if (blob->Profile.Size == sizeof(blob->Profile))
        mask |= HVLAB_STATE_VALIDATE_SIZE;
    else {
        *validationMask = mask;
        return STATUS_INFO_LENGTH_MISMATCH;
    }
    if (HvStateDigestValid(blob))
        mask |= HVLAB_STATE_VALIDATE_SHA256;
    else {
        *validationMask = mask;
        return STATUS_DATA_ERROR;
    }
    status = HvStateValidateProfile(&blob->Profile);
    if (NT_SUCCESS(status))
        mask |= HVLAB_STATE_VALIDATE_PROFILE;
    *validationMask = mask;
    return status;
}

static NTSTATUS HvStateReadFile(_Out_ PHV_STATE_FILE_BLOB blob)
{
    UNICODE_STRING fileName;
    OBJECT_ATTRIBUTES attributes;
    IO_STATUS_BLOCK ioStatus;
    FILE_STANDARD_INFORMATION fileInformation;
    HANDLE fileHandle = NULL;
    NTSTATUS status;

    if (KeGetCurrentIrql() != PASSIVE_LEVEL)
        return STATUS_INVALID_DEVICE_STATE;
    RtlInitUnicodeString(&fileName, HV_STATE_FILE_PATH);
    InitializeObjectAttributes(&attributes, &fileName,
                               OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE,
                               NULL, NULL);
    status = ZwCreateFile(&fileHandle, FILE_GENERIC_READ | SYNCHRONIZE,
                          &attributes, &ioStatus, NULL, FILE_ATTRIBUTE_NORMAL,
                          FILE_SHARE_READ, FILE_OPEN,
                          FILE_NON_DIRECTORY_FILE |
                          FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0);
    if (!NT_SUCCESS(status))
        return status;
    status = ZwQueryInformationFile(fileHandle, &ioStatus, &fileInformation,
                                    sizeof(fileInformation),
                                    FileStandardInformation);
    if (NT_SUCCESS(status) &&
        (fileInformation.EndOfFile.QuadPart != sizeof(*blob) ||
         fileInformation.Directory != FALSE))
        status = STATUS_INFO_LENGTH_MISMATCH;
    if (NT_SUCCESS(status)) {
        RtlZeroMemory(blob, sizeof(*blob));
        status = ZwReadFile(fileHandle, NULL, NULL, NULL, &ioStatus, blob,
                            sizeof(*blob), NULL, NULL);
        if (NT_SUCCESS(status) && ioStatus.Information != sizeof(*blob))
            status = STATUS_END_OF_FILE;
    }
    ZwClose(fileHandle);
    return status;
}

static NTSTATUS HvStateWriteFile(_In_ const HV_STATE_FILE_BLOB* blob)
{
    UNICODE_STRING fileName;
    OBJECT_ATTRIBUTES attributes;
    IO_STATUS_BLOCK ioStatus;
    HANDLE fileHandle = NULL;
    NTSTATUS status;

    if (KeGetCurrentIrql() != PASSIVE_LEVEL)
        return STATUS_INVALID_DEVICE_STATE;
    RtlInitUnicodeString(&fileName, HV_STATE_FILE_PATH);
    InitializeObjectAttributes(&attributes, &fileName,
                               OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE,
                               NULL, NULL);
    status = ZwCreateFile(&fileHandle,
                          FILE_GENERIC_WRITE | SYNCHRONIZE,
                          &attributes, &ioStatus, NULL, FILE_ATTRIBUTE_NORMAL,
                          FILE_SHARE_READ, FILE_OVERWRITE_IF,
                          FILE_NON_DIRECTORY_FILE |
                          FILE_SYNCHRONOUS_IO_NONALERT |
                          FILE_WRITE_THROUGH, NULL, 0);
    if (!NT_SUCCESS(status))
        return status;
    status = ZwWriteFile(fileHandle, NULL, NULL, NULL, &ioStatus,
                         (PVOID)blob, sizeof(*blob), NULL, NULL);
    if (NT_SUCCESS(status) && ioStatus.Information != sizeof(*blob))
        status = STATUS_DISK_FULL;
    ZwClose(fileHandle);
    return status;
}

static VOID HvFirmwarePcrPublishNoLock(
    _In_ const HVLAB_TPM_TELEMETRY* telemetry,
    _In_ BOOLEAN persisted)
{
    PHVLAB_FIRMWARE_PCR_STATE state;
    LARGE_INTEGER timestamp;
    LONG activeSlot;
    LONG nextSlot;
    ULONG index;
    ULONG logIndex;
    BOOLEAN indicesValid = TRUE;

    activeSlot = ReadNoFence(&g_FirmwarePcrActiveSlot) & 1;
    nextSlot = activeSlot ^ 1;
    state = &g_FirmwarePcrState[nextSlot];
    RtlZeroMemory(state, sizeof(*state));
    state->Version = HVLAB_SECURE_BOOT_VERSION;
    state->Size = sizeof(*state);
    state->Flags = HVLAB_FIRMWARE_PCR_FLAG_INITIALIZED;
    state->ValidationMask = HVLAB_FIRMWARE_PCR_VALIDATE_ABI;
    state->Generation = (UINT64)InterlockedIncrement64(&g_FirmwarePcrGeneration);
    if (persisted) {
        state->Flags |= HVLAB_FIRMWARE_PCR_FLAG_PERSISTED;
        state->TransitionCount = (UINT64)InterlockedIncrement64(
            &g_FirmwarePcrTransitionCount);
    } else {
        state->TransitionCount = (UINT64)InterlockedCompareExchange64(
            &g_FirmwarePcrTransitionCount, 0, 0);
    }
    KeQuerySystemTimePrecise(&timestamp);
    state->LastTimestamp = (UINT64)timestamp.QuadPart;

    for (index = 0; index < HVLAB_FIRMWARE_PCR_COUNT; ++index) {
        const HVLAB_TPM_PCR_VALUE* source = &telemetry->PCRValues[index];
        PHVLAB_TPM_PCR_VALUE destination = &state->PCRValues[index];

        destination->Version = HVLAB_TPM_TELEMETRY_VERSION;
        destination->Size = sizeof(*destination);
        destination->PcrIndex = index;
        destination->Algorithm = HVLAB_TPM2_ALG_SHA256;
        if (source->Version != HVLAB_TPM_TELEMETRY_VERSION ||
            source->Size != sizeof(*source) || source->PcrIndex != index ||
            source->Algorithm != HVLAB_TPM2_ALG_SHA256) {
            indicesValid = FALSE;
            continue;
        }
        if (source->Valid != 0 &&
            source->DigestSize == HVLAB_TPM_DIGEST_SIZE) {
            RtlCopyMemory(destination, source, sizeof(*destination));
            state->PcrValidMask |= 1U << index;
        }
    }
    if (indicesValid)
        state->ValidationMask |= HVLAB_FIRMWARE_PCR_VALIDATE_INDICES;
    if (state->PcrValidMask == ((1U << HVLAB_FIRMWARE_PCR_COUNT) - 1U)) {
        state->Flags |= HVLAB_FIRMWARE_PCR_FLAG_VALUES_PRESENT;
        state->ValidationMask |= HVLAB_FIRMWARE_PCR_VALIDATE_PCR_0_7;
    }

    for (index = 0; index < HVLAB_TPM_EXTEND_LOG_COUNT; ++index) {
        const HVLAB_TPM_EXTEND_LOG_ENTRY* source = &telemetry->ExtendLog[index];
        if (source->Sequence == 0 ||
            source->CommandCode != HVLAB_TPM2_CC_PCR_EXTEND ||
            source->PcrIndex >= HVLAB_FIRMWARE_PCR_COUNT)
            continue;
        logIndex = state->ExtendCount;
        if (logIndex >= HVLAB_TPM_EXTEND_LOG_COUNT)
            break;
        RtlCopyMemory(&state->ExtendLog[logIndex], source,
                      sizeof(state->ExtendLog[logIndex]));
        ++state->ExtendCount;
    }
    for (index = state->ExtendCount;
         index < HVLAB_TPM_EXTEND_LOG_COUNT; ++index) {
        state->ExtendLog[index].Version = HVLAB_TPM_TELEMETRY_VERSION;
        state->ExtendLog[index].Size = sizeof(state->ExtendLog[index]);
        state->ExtendLog[index].PcrIndex = MAXULONG;
    }
    if (state->ExtendCount != 0) {
        state->Flags |= HVLAB_FIRMWARE_PCR_FLAG_EXTEND_LOG_PRESENT;
        state->ValidationMask |= HVLAB_FIRMWARE_PCR_VALIDATE_EXTEND_LOG;
    }
    if ((state->ValidationMask &
         (HVLAB_FIRMWARE_PCR_VALIDATE_PCR_0_7 |
          HVLAB_FIRMWARE_PCR_VALIDATE_EXTEND_LOG |
          HVLAB_FIRMWARE_PCR_VALIDATE_INDICES)) ==
        (HVLAB_FIRMWARE_PCR_VALIDATE_PCR_0_7 |
         HVLAB_FIRMWARE_PCR_VALIDATE_EXTEND_LOG |
         HVLAB_FIRMWARE_PCR_VALIDATE_INDICES)) {
        state->Flags |= HVLAB_FIRMWARE_PCR_FLAG_CHAIN_VALID;
        state->ValidationMask |= HVLAB_FIRMWARE_PCR_VALIDATE_CHAIN;
    }
    state->Status = (state->ValidationMask &
                     HVLAB_FIRMWARE_PCR_VALIDATE_REQUIRED) ==
                    HVLAB_FIRMWARE_PCR_VALIDATE_REQUIRED
        ? STATUS_SUCCESS
        : STATUS_UNSUCCESSFUL;
    KeMemoryBarrier();
    InterlockedExchange(&g_FirmwarePcrActiveSlot, nextSlot);
}

static NTSTATUS HvFirmwarePcrSynchronize(
    _In_ BOOLEAN persisted,
    _Out_opt_ PHVLAB_FIRMWARE_PCR_STATE result)
{
    KIRQL oldIrql;
    LONG activeSlot;

    if (InterlockedCompareExchange(&g_FirmwarePcrOperationActive, 1, 0) != 0)
        return STATUS_DEVICE_BUSY;
    HvPhaseGAcquireLock(&g_ResourceLocks.Tpm, HVLAB_PHASEG_LOCK_TPM, &oldIrql);
    HvHalTpmQueryTelemetry(&g_FirmwarePcrTelemetryScratch);
    HvPhaseGReleaseLock(&g_ResourceLocks.Tpm, HVLAB_PHASEG_LOCK_TPM, oldIrql);

    HvPhaseGAcquireLock(&g_ResourceLocks.SecureBoot,
                        HVLAB_PHASEG_LOCK_SECURE_BOOT, &oldIrql);
    HvFirmwarePcrPublishNoLock(&g_FirmwarePcrTelemetryScratch, persisted);
    activeSlot = ReadNoFence(&g_FirmwarePcrActiveSlot) & 1;
    if (result)
        RtlCopyMemory(result, &g_FirmwarePcrState[activeSlot], sizeof(*result));
    HvPhaseGReleaseLock(&g_ResourceLocks.SecureBoot,
                        HVLAB_PHASEG_LOCK_SECURE_BOOT, oldIrql);
    InterlockedExchange(&g_FirmwarePcrOperationActive, 0);
    return STATUS_SUCCESS;
}

static NTSTATUS HvFirmwarePcrInitialize(VOID)
{
    RtlZeroMemory(g_FirmwarePcrState, sizeof(g_FirmwarePcrState));
    RtlZeroMemory(&g_FirmwarePcrTelemetryScratch,
                  sizeof(g_FirmwarePcrTelemetryScratch));
    InterlockedExchange(&g_FirmwarePcrActiveSlot, 0);
    InterlockedExchange64(&g_FirmwarePcrGeneration, 0);
    InterlockedExchange64(&g_FirmwarePcrTransitionCount, 0);
    InterlockedExchange(&g_FirmwarePcrOperationActive, 0);
    return HvFirmwarePcrSynchronize(FALSE, NULL);
}

static NTSTATUS HvStateCaptureProfile(VOID)
{
    __declspec(align(64)) HVLAB_PHASEF_REPORT nptConfiguration;
    HV_MSR_TSC_POLICY tscPolicy;
    LARGE_INTEGER timestamp;
    KIRQL oldIrql;
    LONG identitySlot;
    LONG configurationSlot;

    if (KeGetCurrentIrql() != PASSIVE_LEVEL)
        return STATUS_INVALID_DEVICE_STATE;
    if (InterlockedCompareExchange(&g_Hv.State, HvStateOff,
                                   HvStateOff) != HvStateOff)
        return STATUS_DEVICE_BUSY;

    RtlZeroMemory(&nptConfiguration, sizeof(nptConfiguration));
    SvmPhaseFQuery(&nptConfiguration);
    KeQuerySystemTimePrecise(&timestamp);
    HvStateAcquireAll(&oldIrql);
    RtlZeroMemory(&g_StateBlob, sizeof(g_StateBlob));
    g_StateBlob.Header.Version = HVLAB_STATE_VERSION;
    g_StateBlob.Header.Size = sizeof(g_StateBlob.Header);
    g_StateBlob.Header.Timestamp = (UINT64)timestamp.QuadPart;
    g_StateBlob.Header.ProfileSize = sizeof(g_StateBlob.Profile);
    g_StateBlob.Profile.Version = HVLAB_STATE_VERSION;
    g_StateBlob.Profile.Size = sizeof(g_StateBlob.Profile);
    g_StateBlob.Profile.Generation = (UINT64)timestamp.QuadPart;

    identitySlot = ReadNoFence(&g_IdentityActiveSlot) & 1;
    RtlCopyMemory(&g_StateBlob.Profile.Identity,
                  &g_IdentityProfiles[identitySlot].Profile,
                  sizeof(g_StateBlob.Profile.Identity));
    configurationSlot = ReadNoFence(&g_Hv.ActiveConfigSlot) & 1;
    RtlCopyMemory(&g_StateBlob.Profile.Configuration,
                  &g_Hv.ConfigProfiles[configurationSlot],
                  sizeof(g_StateBlob.Profile.Configuration));
    HvHalTpmQueryTelemetry(&g_StateBlob.Profile.Tpm);
    g_StateBlob.Profile.Flags = HVLAB_STATE_PROFILE_FLAG_TPM_HISTORY;
    RtlZeroMemory(&g_StateBlob.Profile.Npt, sizeof(g_StateBlob.Profile.Npt));
    g_StateBlob.Profile.Npt.Version = HVLAB_NPT_VERSION;
    g_StateBlob.Profile.Npt.Size = sizeof(g_StateBlob.Profile.Npt);
    g_StateBlob.Profile.Npt.Status = STATUS_SUCCESS;
    HvHalNptQueryTelemetry(&g_StateBlob.Profile.Npt);
    SvmNptQueryTelemetry(&g_StateBlob.Profile.Npt);

    g_StateBlob.Profile.NptConfiguration.Version = HVLAB_PHASEF_VERSION;
    g_StateBlob.Profile.NptConfiguration.Size =
        sizeof(g_StateBlob.Profile.NptConfiguration);
    g_StateBlob.Profile.NptConfiguration.Operation =
        HVLAB_PHASEF_OPERATION_APPLY_CONFIG;
    g_StateBlob.Profile.NptConfiguration.ConfigGeneration =
        nptConfiguration.ConfigGeneration;
    g_StateBlob.Profile.NptConfiguration.Profile = nptConfiguration.Profile;
    g_StateBlob.Profile.NptConfiguration.LogLevel = nptConfiguration.LogLevel;
    g_StateBlob.Profile.NptConfiguration.AnomalyWindowUs =
        nptConfiguration.AnomalyWindowUs;
    g_StateBlob.Profile.NptConfiguration.RepeatThreshold =
        nptConfiguration.RepeatThreshold;
    g_StateBlob.Profile.NptConfiguration.RateThreshold =
        nptConfiguration.RateThreshold;

    tscPolicy = g_MsrTscPolicies[ReadNoFence(&g_MsrTscActiveSlot) & 1].Policy;
    g_StateBlob.Profile.TscOffset = tscPolicy.TscOffset;
    g_StateBlob.Profile.TscGeneration = tscPolicy.Generation;
    g_StateBlob.Profile.TscFlags = tscPolicy.Flags;
    HvStateReleaseAll(oldIrql);

    HvStateComputeDigest(&g_StateBlob, g_StateBlob.Header.SHA256);
    return STATUS_SUCCESS;
}

static NTSTATUS HvStateApplyProfile(_In_ const HVLAB_STATE_PROFILE* profile)
{
    NTSTATUS status;
    KIRQL oldIrql;
    LONG activeSlot;
    LONG nextSlot;

    if (KeGetCurrentIrql() != PASSIVE_LEVEL)
        return STATUS_INVALID_DEVICE_STATE;
    if (InterlockedCompareExchange(&g_Hv.State, HvStateOff,
                                   HvStateOff) != HvStateOff)
        return STATUS_DEVICE_BUSY;
    status = HvStateValidateProfile(profile);
    if (!NT_SUCCESS(status))
        return status;

    HvStateAcquireAll(&oldIrql);
    activeSlot = ReadNoFence(&g_IdentityActiveSlot) & 1;
    nextSlot = activeSlot ^ 1;
    RtlCopyMemory(&g_IdentityProfiles[nextSlot].Profile,
                  &profile->Identity, sizeof(profile->Identity));
    KeMemoryBarrier();
    InterlockedExchange(&g_IdentityActiveSlot, nextSlot);

    activeSlot = ReadNoFence(&g_Hv.ActiveConfigSlot) & 1;
    nextSlot = activeSlot ^ 1;
    RtlCopyMemory(&g_Hv.ConfigProfiles[nextSlot], &profile->Configuration,
                  sizeof(profile->Configuration));
    KeMemoryBarrier();
    InterlockedExchange(&g_Hv.ActiveConfigSlot, nextSlot);
    InterlockedExchange64(&g_Hv.ConfigGeneration,
                          (LONG64)profile->Configuration.Generation);

    activeSlot = ReadNoFence(&g_MsrTscActiveSlot) & 1;
    nextSlot = activeSlot ^ 1;
    g_MsrTscPolicies[nextSlot].Policy.Version = HV_MSR_TSC_POLICY_VERSION;
    g_MsrTscPolicies[nextSlot].Policy.Size = sizeof(HV_MSR_TSC_POLICY);
    g_MsrTscPolicies[nextSlot].Policy.Generation = profile->TscGeneration;
    g_MsrTscPolicies[nextSlot].Policy.TscOffset = profile->TscOffset;
    g_MsrTscPolicies[nextSlot].Policy.Flags = profile->TscFlags;
    KeMemoryBarrier();
    InterlockedExchange(&g_MsrTscActiveSlot, nextSlot);

    status = HvHalTpmRestoreTelemetry(&profile->Tpm);
    if (NT_SUCCESS(status))
        HvFirmwarePcrPublishNoLock(&profile->Tpm, TRUE);
    if (NT_SUCCESS(status))
        status = SvmNptRestoreTelemetry(&profile->Npt);
    HvStateReleaseAll(oldIrql);
    if (!NT_SUCCESS(status))
        return status;

    status = SvmPhaseFRestoreConfig(&profile->NptConfiguration);
    if (!NT_SUCCESS(status))
        return status;
    return SvmRebuildMsrpmForAllVcpus(&profile->Configuration);
}

static VOID HvStateFillResult(
    _Out_ PHVLAB_STATE_RESULT result,
    _In_ UINT32 operation,
    _In_ NTSTATUS status,
    _In_ UINT32 validationMask,
    _In_ UINT32 flags)
{
    RtlZeroMemory(result, sizeof(*result));
    result->Version = HVLAB_STATE_VERSION;
    result->Size = sizeof(*result);
    result->Status = (INT32)status;
    result->Operation = operation;
    result->ValidationMask = validationMask;
    result->Flags = flags;
    if ((flags & HVLAB_STATE_FLAG_FILE_PRESENT) != 0) {
        result->Timestamp = g_StateBlob.Header.Timestamp;
        result->FileSize = sizeof(g_StateBlob);
        RtlCopyMemory(result->SHA256, g_StateBlob.Header.SHA256,
                      sizeof(result->SHA256));
    }
    result->SaveCount = (UINT64)InterlockedCompareExchange64(
        &g_StateSaveCount, 0, 0);
    result->LoadCount = (UINT64)InterlockedCompareExchange64(
        &g_StateLoadCount, 0, 0);
    result->VerifyCount = (UINT64)InterlockedCompareExchange64(
        &g_StateVerifyCount, 0, 0);
}

static NTSTATUS HvStateExecute(
    _In_ UINT32 operation,
    _In_ BOOLEAN bootRecovery,
    _Out_opt_ PHVLAB_STATE_RESULT result)
{
    NTSTATUS status;
    UINT32 validationMask = 0;
    UINT32 flags = 0;

    if (KeGetCurrentIrql() != PASSIVE_LEVEL)
        status = STATUS_INVALID_DEVICE_STATE;
    else if (operation == HVLAB_STATE_OPERATION_SAVE) {
        status = HvStateCaptureProfile();
        if (NT_SUCCESS(status)) {
            status = HvStateWriteFile(&g_StateBlob);
            if (NT_SUCCESS(status)) {
                InterlockedIncrement64(&g_StateSaveCount);
                flags |= HVLAB_STATE_FLAG_FILE_PRESENT;
                status = HvStateValidateBlob(&g_StateBlob, &validationMask);
            }
        }
    } else if (operation == HVLAB_STATE_OPERATION_LOAD ||
               operation == HVLAB_STATE_OPERATION_VERIFY) {
        status = HvStateReadFile(&g_StateBlob);
        if (NT_SUCCESS(status)) {
            flags |= HVLAB_STATE_FLAG_FILE_PRESENT;
            status = HvStateValidateBlob(&g_StateBlob, &validationMask);
        }
        if (operation == HVLAB_STATE_OPERATION_VERIFY) {
            InterlockedIncrement64(&g_StateVerifyCount);
        } else if (NT_SUCCESS(status)) {
            status = HvStateApplyProfile(&g_StateBlob.Profile);
            if (NT_SUCCESS(status)) {
                InterlockedIncrement64(&g_StateLoadCount);
                flags |= HVLAB_STATE_FLAG_PROFILE_APPLIED;
                if (bootRecovery) {
                    InterlockedExchange(&g_StateBootRecovered, 1);
                    flags |= HVLAB_STATE_FLAG_BOOT_RECOVERED;
                }
            }
        }
    } else {
        status = STATUS_INVALID_PARAMETER;
    }
    InterlockedExchange(&g_StateLastStatus, status);
    if (InterlockedCompareExchange(&g_StateBootRecovered, 0, 0) != 0)
        flags |= HVLAB_STATE_FLAG_BOOT_RECOVERED;
    if (result)
        HvStateFillResult(result, operation, status, validationMask, flags);
    return status;
}

static NTSTATUS HvStateControl(
    _In_ const HVLAB_STATE_REQUEST* request,
    _Out_ PHVLAB_STATE_RESULT result)
{
    NTSTATUS status;
    ULONG index;

    if (!request || !result || request->Version != HVLAB_STATE_VERSION ||
        request->Size != sizeof(*request) || request->Flags != 0 ||
        request->Operation > HVLAB_STATE_OPERATION_VERIFY)
        return STATUS_INVALID_PARAMETER;
    for (index = 0; index < RTL_NUMBER_OF(request->Reserved); ++index) {
        if (request->Reserved[index] != 0)
            return STATUS_INVALID_PARAMETER;
    }
    if (InterlockedCompareExchange(&g_StateOperationActive, 1, 0) != 0) {
        HvStateFillResult(result, request->Operation, STATUS_DEVICE_BUSY,
                          0, 0);
        return STATUS_SUCCESS;
    }
    status = HvStateExecute(request->Operation, FALSE, result);
    InterlockedExchange(&g_StateOperationActive, 0);
    UNREFERENCED_PARAMETER(status);
    return STATUS_SUCCESS;
}

static VOID HvEntryLog(const char* msg, NTSTATUS status)
{
    UNICODE_STRING path = RTL_CONSTANT_STRING(L"\\??\\C:\\hvstack_v2\\logs\\hvcore-entry.log");
    OBJECT_ATTRIBUTES oa;
    IO_STATUS_BLOCK iosb;
    HANDLE hFile;
    char line[256];
    size_t len;
    LARGE_INTEGER offset;
    offset.QuadPart = -1; // FILE_WRITE_TO_END_OF_FILE

    InitializeObjectAttributes(&oa, &path, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    if (!NT_SUCCESS(ZwCreateFile(&hFile, FILE_APPEND_DATA | SYNCHRONIZE, &oa, &iosb,
                                  NULL, FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ,
                                  FILE_OPEN_IF, FILE_NON_DIRECTORY_FILE, NULL, 0)))
        return;

    RtlStringCbPrintfA(line, sizeof(line), "%s: 0x%08X\n", msg, status);
    RtlStringCbLengthA(line, sizeof(line), &len);
    ZwWriteFile(hFile, NULL, NULL, NULL, &iosb, line, (ULONG)len, &offset, NULL);
    ZwClose(hFile);
}

// ---------------------------------------------------------------------------
// v0.37 stealth: unlink do PsLoadedModuleList.
// Evidencia 2026-10-22 (bancada, vgk 1.19.1-18): EfiGuard ativo SEM HvCore =
// vgc RUNNING + Valorant abre; com HvCore carregado = vgc exit 128 (VAN -79).
// Vetor de deteccao = o modulo HvCore visivel (driver nao-WHQL listado).
// Unlink das 3 listas esconde o modulo de NtQuerySystemInformation /
// EnumDrivers / walks manuais de PsLoadedModuleList. PatchGuard NAO verifica
// a lista de modulos (seguro em 19045). DriverSection continua valido para o
// IO manager; so a enumeracao some.
// Gate: Parameters!StealthModuleUnlink (DWORD, default 1; 0 = desliga).
// ---------------------------------------------------------------------------
typedef struct _HV_LDR_ENTRY_MINI {
    LIST_ENTRY InLoadOrderLinks;
    LIST_ENTRY InMemoryOrderLinks;
    LIST_ENTRY InInitializationOrderLinks;
} HV_LDR_ENTRY_MINI, *PHV_LDR_ENTRY_MINI;

static LONG g_HvStealthUnlinked = 0;

// ---------------------------------------------------------------------------
// v0.37b stealth: spoof do Secure Boot state para o Vanguard.
// Evidencia 2026-10-22: flip manual de UEFISecureBootEnabled mudou o erro do
// jogo (VAN "secure boot off" -> VAN 57) => vgk LE a chave de registry
// HKLM\SYSTEM\CCS\Control\SecureBoot\State!UEFISecureBootEnabled. O winload
// regrava o valor real (0) a cada boot; como o HvCore e' BOOT_START e o vgk e'
// SYSTEM_START, escrever 1 aqui no DriverEntry faz o vgk ler SB=on.
// Gate: Parameters!StealthSecureBootSpoof (DWORD, default 1; 0 desliga).
// ---------------------------------------------------------------------------
static VOID HvStealthSpoofSecureBootState(VOID)
{
    ULONG gate = 1;
    RTL_QUERY_REGISTRY_TABLE table[2];
    NTSTATUS st;
    HANDLE hKey = NULL;
    OBJECT_ATTRIBUTES oa;
    UNICODE_STRING keyPath, valName;
    ULONG one = 1;

    RtlZeroMemory(table, sizeof(table));
    table[0].Flags = RTL_QUERY_REGISTRY_DIRECT;
    table[0].Name = L"StealthSecureBootSpoof";
    table[0].EntryContext = &gate;
    table[0].DefaultType = REG_DWORD;
    table[0].DefaultData = &gate;
    table[0].DefaultLength = sizeof(gate);
    st = RtlQueryRegistryValues(RTL_REGISTRY_ABSOLUTE,
        L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Services\\HvCoreR15\\Parameters",
        table, NULL, NULL);
    if (!NT_SUCCESS(st))
        gate = 1;
    if (!gate)
        return;

    RtlInitUnicodeString(&keyPath,
        L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Control\\SecureBoot\\State");
    InitializeObjectAttributes(&oa, &keyPath, OBJ_CASE_INSENSITIVE |
                               OBJ_KERNEL_HANDLE, NULL, NULL);
    st = ZwOpenKey(&hKey, KEY_SET_VALUE, &oa);
    if (!NT_SUCCESS(st)) {
        KdPrint(("HvCore: SB spoof - abertura da chave falhou 0x%08X\n", st));
        return;
    }
    RtlInitUnicodeString(&valName, L"UEFISecureBootEnabled");
    st = ZwSetValueKey(hKey, &valName, 0, REG_DWORD, &one, sizeof(one));
    ZwClose(hKey);
    if (NT_SUCCESS(st)) {
        HvEntryLog("stealth: SecureBoot state spoof=1 pre-vgk", STATUS_SUCCESS);
        KdPrint(("HvCore: SB spoof OK (UEFISecureBootEnabled=1 antes do vgk)\n"));
    } else {
        KdPrint(("HvCore: SB spoof - escrita falhou 0x%08X\n", st));
    }
}

static VOID HvStealthUnlinkModuleList(_In_ PDRIVER_OBJECT DriverObject)
{
    ULONG gate = 1;
    RTL_QUERY_REGISTRY_TABLE table[2];
    NTSTATUS st;
    int i;

    RtlZeroMemory(table, sizeof(table));
    table[0].Flags = RTL_QUERY_REGISTRY_DIRECT;
    table[0].Name = L"StealthModuleUnlink";
    table[0].EntryContext = &gate;
    table[0].DefaultType = REG_DWORD;
    table[0].DefaultData = &gate;
    table[0].DefaultLength = sizeof(gate);
    st = RtlQueryRegistryValues(RTL_REGISTRY_ABSOLUTE,
        L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Services\\HvCoreR15\\Parameters",
        table, NULL, NULL);
    if (!NT_SUCCESS(st))
        gate = 1;
    if (!gate) {
        KdPrint(("HvCore: stealth unlink DESLIGADO via registry\n"));
        return;
    }
    if (InterlockedCompareExchange(&g_HvStealthUnlinked, 1, 0) != 0)
        return;

    __try {
        PHV_LDR_ENTRY_MINI e =
            (PHV_LDR_ENTRY_MINI)DriverObject->DriverSection;
        if (e && MmIsAddressValid(e)) {
            PLIST_ENTRY lists[3];
            lists[0] = &e->InLoadOrderLinks;
            lists[1] = &e->InMemoryOrderLinks;
            lists[2] = &e->InInitializationOrderLinks;
            for (i = 0; i < 3; i++) {
                PLIST_ENTRY l = lists[i];
                if (MmIsAddressValid(l->Flink) && MmIsAddressValid(l->Blink) &&
                    l->Flink->Blink == l && l->Blink->Flink == l) {
                    RemoveEntryList(l);
                    l->Flink = l;
                    l->Blink = l;
                }
            }
            HvEntryLog("stealth: modulo fora de PsLoadedModuleList", STATUS_SUCCESS);
            KdPrint(("HvCore: stealth unlink OK (modulo invisivel a enumeracao)\n"));
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        KdPrint(("HvCore: stealth unlink FALHOU (excecao) - modulo segue visivel\n"));
    }
}

NTSTATUS HvCoreDriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    NTSTATUS status;
    LARGE_INTEGER firstBootTime;

    UNREFERENCED_PARAMETER(RegistryPath);

    g_DriverObject = DriverObject;
    InterlockedExchange(&g_BootInitialized, 0);
    if (InterlockedCompareExchange(&g_FirstBootDetected, 1, 0) != 0)
        return STATUS_ALREADY_REGISTERED;

    // v0.37b: spoof SB o mais cedo possivel — vgk (SYSTEM_START) le a chave
    // no proprio DriverEntry; temos que escrever antes dele existir.
    HvStealthSpoofSecureBootState();

    KeQuerySystemTimePrecise(&firstBootTime);
    InterlockedExchange64(&g_FirstBootTimestamp, firstBootTime.QuadPart);

    status = HvHalStart();
    if (!NT_SUCCESS(status)) {
        InterlockedExchange(&g_FirstBootDetected, 0);
        InterlockedExchange64(&g_FirstBootTimestamp, 0);
        return status;
    }

#if defined(HARDWARE_IDENTITY_ENABLE)
    status = HicInit();
    if (!NT_SUCCESS(status)) {
        HvHalStop();
        InterlockedExchange(&g_FirstBootDetected, 0);
        InterlockedExchange64(&g_FirstBootTimestamp, 0);
        return status;
    }
#endif

#if defined(SMBIOS_SPOOF_ENABLE)
    status = HicSmbiosGlobalInit();
    if (!NT_SUCCESS(status)) {
#if defined(HARDWARE_IDENTITY_ENABLE)
        HicCleanup();
#endif
        HvHalStop();
        InterlockedExchange(&g_FirstBootDetected, 0);
        InterlockedExchange64(&g_FirstBootTimestamp, 0);
        return status;
    }
#endif

#if defined(NPT_SHADOW_ENABLE)
    status = NptShadowInitialize();
    if (!NT_SUCCESS(status)) {
#if defined(HARDWARE_IDENTITY_ENABLE)
        HicCleanup();
#endif
        HvHalStop();
        InterlockedExchange(&g_FirstBootDetected, 0);
        InterlockedExchange64(&g_FirstBootTimestamp, 0);
        return status;
    }
#endif

#if defined(SMBIOS_SPOOF_ENABLE) && defined(SMBIOS_KERNEL_HOOK_ENABLE)
    status = SmbiosHookInit();
    if (!NT_SUCCESS(status)) {
        KdPrint(("HvCore/SMBIOS-HOOK: init failed 0x%08X\n", status));
        // Non-fatal: NPT shadow intercept still works.
    }
#endif

    RtlZeroMemory(&g_ResourceLocks, sizeof(g_ResourceLocks));
    g_ResourceLocks.Version = HVLAB_PHASEG_VERSION;
    g_ResourceLocks.Size = sizeof(g_ResourceLocks);
    g_ResourceLocks.Cpuid.Version = HVLAB_PHASEG_VERSION;
    g_ResourceLocks.Cpuid.Size = sizeof(g_ResourceLocks.Cpuid);
    g_ResourceLocks.Msr.Version = HVLAB_PHASEG_VERSION;
    g_ResourceLocks.Msr.Size = sizeof(g_ResourceLocks.Msr);
    g_ResourceLocks.Firmware.Version = HVLAB_PHASEG_VERSION;
    g_ResourceLocks.Firmware.Size = sizeof(g_ResourceLocks.Firmware);
    g_ResourceLocks.Configuration.Version = HVLAB_PHASEG_VERSION;
    g_ResourceLocks.Configuration.Size = sizeof(g_ResourceLocks.Configuration);
    g_ResourceLocks.Tactical.Version = HVLAB_PHASEG_VERSION;
    g_ResourceLocks.Tactical.Size = sizeof(g_ResourceLocks.Tactical);
    g_ResourceLocks.Npt.Version = HVLAB_PHASEG_VERSION;
    g_ResourceLocks.Npt.Size = sizeof(g_ResourceLocks.Npt);
    g_ResourceLocks.Tpm.Version = HVLAB_PHASEG_VERSION;
    g_ResourceLocks.Tpm.Size = sizeof(g_ResourceLocks.Tpm);
    g_ResourceLocks.State.Version = HVLAB_PHASEG_VERSION;
    g_ResourceLocks.State.Size = sizeof(g_ResourceLocks.State);
    g_ResourceLocks.SecureBoot.Version = HVLAB_PHASEG_VERSION;
    g_ResourceLocks.SecureBoot.Size = sizeof(g_ResourceLocks.SecureBoot);
    g_ResourceLocks.Audit.Version = HVLAB_PHASEG_VERSION;
    g_ResourceLocks.Audit.Size = sizeof(g_ResourceLocks.Audit);
    KeInitializeSpinLock(&g_ResourceLocks.Cpuid.Lock);
    KeInitializeSpinLock(&g_ResourceLocks.Msr.Lock);
    KeInitializeSpinLock(&g_ResourceLocks.Firmware.Lock);
    KeInitializeSpinLock(&g_ResourceLocks.Configuration.Lock);
    KeInitializeSpinLock(&g_ResourceLocks.Tactical.Lock);
    KeInitializeSpinLock(&g_ResourceLocks.Npt.Lock);
    KeInitializeSpinLock(&g_ResourceLocks.Tpm.Lock);
    KeInitializeSpinLock(&g_ResourceLocks.State.Lock);
    KeInitializeSpinLock(&g_ResourceLocks.SecureBoot.Lock);
    KeInitializeSpinLock(&g_ResourceLocks.Audit.Lock);
    HvPhaseGResetLockMetrics();
    InterlockedExchange64(&g_PhaseGControlSequence, 0);
    InterlockedExchange64(&g_AuditGeneration, 0);
    InterlockedExchange(&g_ConfigUpdateActive, 0);
    InterlockedExchange(&g_StateOperationActive, 0);
    InterlockedExchange64(&g_StateSaveCount, 0);
    InterlockedExchange64(&g_StateLoadCount, 0);
    InterlockedExchange64(&g_StateVerifyCount, 0);
    InterlockedExchange(&g_StateBootRecovered, 0);
    InterlockedExchange(&g_StateLastStatus, STATUS_NOT_FOUND);

    RtlZeroMemory(g_MsrTscPolicies, sizeof(g_MsrTscPolicies));
    g_MsrTscPolicies[0].Version = HVLAB_PHASEG_VERSION;
    g_MsrTscPolicies[0].Size = sizeof(g_MsrTscPolicies[0]);
    g_MsrTscPolicies[1].Version = HVLAB_PHASEG_VERSION;
    g_MsrTscPolicies[1].Size = sizeof(g_MsrTscPolicies[1]);
    g_MsrTscPolicies[0].Policy.Version = HV_MSR_TSC_POLICY_VERSION;
    g_MsrTscPolicies[0].Policy.Size = sizeof(HV_MSR_TSC_POLICY);
    g_MsrTscPolicies[0].Policy.Generation = 1;
    g_MsrTscPolicies[0].Policy.Flags = HVLAB_MSR_TSC_FLAG_OFFSET_VALID;
    InterlockedExchange(&g_MsrTscActiveSlot, 0);
    SvmPhaseDResetCounters();
    SvmPhaseFInitialize();
    SvmPhaseGInitialize();
    status = HvHalSecureBootInitialize();
    if (!NT_SUCCESS(status)) {
        HvHalStop();
        InterlockedExchange(&g_FirstBootDetected, 0);
        InterlockedExchange64(&g_FirstBootTimestamp, 0);
        return status;
    }
    status = HvFirmwarePcrInitialize();
    if (!NT_SUCCESS(status)) {
        HvHalStop();
        InterlockedExchange(&g_FirstBootDetected, 0);
        InterlockedExchange64(&g_FirstBootTimestamp, 0);
        return status;
    }

    RtlZeroMemory(&g_Tactical, sizeof(g_Tactical));
    g_Tactical.Version = HVLAB_PHASEG_VERSION;
    g_Tactical.Size = sizeof(g_Tactical);
    g_Tactical.InitialState = HV_TACTICAL_FSM_DORMANT;
    g_Tactical.IntermediateState = HV_TACTICAL_FSM_DORMANT;
    g_Tactical.FsmState = HV_TACTICAL_FSM_DORMANT;

    RtlZeroMemory(g_IdentityProfiles, sizeof(g_IdentityProfiles));
    RtlZeroMemory((PVOID)g_IdentityVcpuGeneration,
                  sizeof(g_IdentityVcpuGeneration));
    for (ULONG slot = 0; slot < 2; ++slot) {
        g_IdentityProfiles[slot].Version = HVLAB_PHASEG_VERSION;
        g_IdentityProfiles[slot].Size = sizeof(g_IdentityProfiles[slot]);
    }
    for (ULONG cpu = 0; cpu < HV_MAX_CPUS; ++cpu) {
        g_IdentityVcpuGeneration[cpu].Version = HVLAB_PHASEG_VERSION;
        g_IdentityVcpuGeneration[cpu].Size = sizeof(g_IdentityVcpuGeneration[cpu]);
    }
    g_IdentityProfiles[0].Profile.Version = HVLAB_IDENTITY_PROFILE_VERSION;
    g_IdentityProfiles[0].Profile.Size = sizeof(HVLAB_IDENTITY_PROFILE);
    g_IdentityProfiles[0].Profile.Generation = 1;
    g_IdentityProfiles[0].Profile.ProfileId = 0;
    InterlockedExchange(&g_IdentityActiveSlot, 0);

    RtlZeroMemory(g_Hv.ConfigProfiles, sizeof(g_Hv.ConfigProfiles));
    g_Hv.ConfigProfiles[0].Version = HVLAB_CONFIG_PROFILE_VERSION;
    g_Hv.ConfigProfiles[0].Size = sizeof(HVLAB_CONFIG_PROFILE);
    g_Hv.ConfigProfiles[0].Generation = 1;
    g_Hv.ConfigProfiles[0].Mode = HVLAB_CONFIG_MODE_NATIVE_PASSTHROUGH;
    g_Hv.ConfigProfiles[0].MsrRuleCount = 1;
    g_Hv.ConfigProfiles[0].MsrRules[0].Msr = 0x10U;
    g_Hv.ConfigProfiles[0].MsrRules[0].ReadAction = HVLAB_PROFILE_MSR_READ_NATIVE;
    g_Hv.ConfigProfiles[0].MsrRules[0].WriteAction = HVLAB_PROFILE_MSR_WRITE_REJECT;
    InterlockedExchange(&g_Hv.ActiveConfigSlot, 0);
    InterlockedExchange64(&g_Hv.ConfigGeneration, 1);
    g_Hv.DriverEntryBeginTsc = HvTelemetryNow();
    HV_TELEMETRY_INIT_MIN_MAX(g_Hv.VmExitLatencyMinCycles, g_Hv.VmExitLatencyMaxCycles, g_Hv.VmExitLatencySumCycles);

    status = HvStateExecute(HVLAB_STATE_OPERATION_LOAD, TRUE, NULL);
    if (!NT_SUCCESS(status) && status != STATUS_OBJECT_NAME_NOT_FOUND &&
        status != STATUS_OBJECT_PATH_NOT_FOUND) {
        KdPrint(("HvCore state recovery: status=%08X; defaults retained\n",
                 status));
    }

    RtlInitUnicodeString(&g_DeviceName, HVLAB_DEVICE_NAME);
    RtlInitUnicodeString(&g_DosName, HVLAB_DOS_NAME);

    HvEntryLog("before IoCreateDevice", 0);
    {
        char nameBuf[128];
        ANSI_STRING ansi;
        ansi.Buffer = nameBuf;
        ansi.MaximumLength = sizeof(nameBuf);
        if (NT_SUCCESS(RtlUnicodeStringToAnsiString(&ansi, &g_DeviceName, FALSE))) {
            HvEntryLog(nameBuf, 0);
        }
    }
    status = IoCreateDevice(DriverObject, 0, &g_DeviceName, FILE_DEVICE_UNKNOWN,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &g_DeviceObject);
    HvEntryLog("IoCreateDevice", status);
    if (!NT_SUCCESS(status)) {
        HvHalStop();
        InterlockedExchange(&g_FirstBootDetected, 0);
        InterlockedExchange64(&g_FirstBootTimestamp, 0);
        return status;
    }

    g_DeviceObject->Flags |= DO_BUFFERED_IO;
    DriverObject->MajorFunction[IRP_MJ_CREATE] = HvPhaseCCreateClose;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = HvPhaseCCreateClose;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = HvPhaseCDispatch;
    DriverObject->DriverUnload = HvPhaseCUnload;

    status = IoCreateSymbolicLink(&g_DosName, &g_DeviceName);
    HvEntryLog("IoCreateSymbolicLink", status);
    if (!NT_SUCCESS(status)) {
        IoDeleteDevice(g_DeviceObject);
        g_DeviceObject = NULL;
        HvHalStop();
        InterlockedExchange(&g_FirstBootDetected, 0);
        InterlockedExchange64(&g_FirstBootTimestamp, 0);
        return status;
    }

#if defined(NESTED_PROBE_ENABLE)
    // NESTED_PROBE: init nao-fatal (cache de ranges de RAM; drain por IOCTL).
    SvmProbeInit();
#endif

#if defined(MO_VANGUARD_ENABLE)
    status = MoVanguardInitialize(DriverObject, g_DeviceObject);
    if (!NT_SUCCESS(status)) {
        KdPrint(("HvCore: M+O Vanguard initialization failed 0x%08X\n", status));
        IoDeleteSymbolicLink(&g_DosName);
        IoDeleteDevice(g_DeviceObject);
        g_DeviceObject = NULL;
        HvHalStop();
        InterlockedExchange(&g_FirstBootDetected, 0);
        InterlockedExchange64(&g_FirstBootTimestamp, 0);
        return status;
    }
    // v0.32: auto-neutralize no boot — registra o notify tambem neste caminho.
    // Nao-fatal: falha deixa o dry-run via IOCTL disponivel.
    status = PsSetLoadImageNotifyRoutine(HvStealthImageNotify);
    if (NT_SUCCESS(status)) {
        g_HvLoadImageNotifyRegistered = TRUE;
    } else {
        KdPrint(("HvCore: PsSetLoadImageNotifyRoutine failed 0x%08X\n", status));
    }
#endif

    g_Hv.TscFrequencyHz = HvHalQueryTscFrequency();
    InterlockedExchange(&g_BootInitialized, 1);
    // v0.37: por ultimo — depois do unlink o modulo nao aparece mais em
    // enumeracoes (inclusive as nossas; MoKiller acha o vgk, nao a si mesmo).
    HvStealthUnlinkModuleList(DriverObject);
    HvDumpMceBootState();  // R1 MCE hunt: banks AMD sobrevivem warm reset
    HvEntryLog("DriverEntry complete", STATUS_SUCCESS);
    KdPrint(("HvCore Phase C: DriverEntry complete, TSC freq=%llu Hz\n", g_Hv.TscFrequencyHz));
    return STATUS_SUCCESS;
}

// ---------------------------------------------------------------------------
// R1 MCE hunt: despeja MCG_CAP/MCG_STATUS + todos os banks MCi_* para arquivo.
// Motivacao: freezes silenciosos (BC=0, sem dump) podem ser Machine Check que
// reseta a plataforma antes de qualquer handler. Em AMD, MCG_STATUS e
// MCi_STATUS sobrevivem a warm reset — lidos no primeiro load pos-freeze,
// indicam bank/tipo (bit 63 VAL). Roda em PASSIVE (DriverEntry).
// ---------------------------------------------------------------------------
#define HV_MSR_MCG_CAP     0x00000179
#define HV_MSR_MCG_STATUS  0x0000017A
#define HV_MSR_MC0_CTL     0x00000400

static VOID HvMceLogLine(_In_ HANDLE file, _In_ const char* text)
{
    IO_STATUS_BLOCK iosb;
    SIZE_T len = strlen(text);
    ZwWriteFile(file, NULL, NULL, NULL, &iosb, (PVOID)text, (ULONG)len, NULL, NULL);
}

static VOID HvDumpMceBootState(VOID)
{
    UNICODE_STRING path;
    OBJECT_ATTRIBUTES oa;
    HANDLE file = NULL;
    IO_STATUS_BLOCK iosb;
    NTSTATUS st;
    UINT64 mcgCap, mcgStatus;
    ULONG banks, i;
    char line[192];

    RtlInitUnicodeString(&path, L"\\??\\C:\\hv_mce_boot.log");
    InitializeObjectAttributes(&oa, &path, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    st = ZwCreateFile(&file, FILE_APPEND_DATA | SYNCHRONIZE, &oa, &iosb,
                      NULL, FILE_ATTRIBUTE_NORMAL, 0, FILE_OPEN_IF,
                      FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0);
    if (!NT_SUCCESS(st)) {
        KdPrint(("HvCore MCE: log open failed %08X\n", st));
        return;
    }

    mcgCap = __readmsr(HV_MSR_MCG_CAP);
    mcgStatus = __readmsr(HV_MSR_MCG_STATUS);
    banks = (ULONG)(mcgCap & 0xFF);

    RtlStringCchPrintfA(line, sizeof(line),
                        "=== MCE dump TSC=%llu MCG_CAP=0x%llx MCG_STATUS=0x%llx banks=%lu ===\n",
                        __rdtsc(), mcgCap, mcgStatus, banks);
    HvMceLogLine(file, line);
    KdPrint(("HvCore MCE: CAP=%llx STATUS=%llx banks=%lu\n", mcgCap, mcgStatus, banks));

    for (i = 0; i < banks && i < 32; i++) {
        UINT64 mcStatus = __readmsr(HV_MSR_MC0_CTL + (i * 4) + 1);
        UINT64 mcAddr = __readmsr(HV_MSR_MC0_CTL + (i * 4) + 2);
        UINT64 mcMisc = __readmsr(HV_MSR_MC0_CTL + (i * 4) + 3);
        if (mcStatus != 0) {
            RtlStringCchPrintfA(line, sizeof(line),
                                "bank%02lu STATUS=0x%llx ADDR=0x%llx MISC=0x%llx%s\n",
                                i, mcStatus, mcAddr, mcMisc,
                                (mcStatus & (1ULL << 63)) ? " VAL" : "");
            HvMceLogLine(file, line);
            KdPrint(("HvCore MCE: bank%lu STATUS=%llx ADDR=%llx\n", i, mcStatus, mcAddr));
        }
    }
    RtlStringCchPrintfA(line, sizeof(line), "=== fim MCE dump ===\n");
    HvMceLogLine(file, line);
    ZwClose(file);
}

NTSTATUS HvPhaseCCreateClose(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    UNREFERENCED_PARAMETER(DeviceObject);
    Irp->IoStatus.Status = STATUS_SUCCESS;
    Irp->IoStatus.Information = 0;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

VOID HvPhaseCUnload(_In_ PDRIVER_OBJECT DriverObject)
{
    NTSTATUS stopStatus;
    NTSTATUS teardownStatus;

    UNREFERENCED_PARAMETER(DriverObject);
    HvBenchHeartbeatStop(); // antes de qualquer teardown: timers fora da imagem
    stopStatus = HvStopMultiCpu();
    teardownStatus = SvmPhaseFSecureTeardown();
    if (!NT_SUCCESS(stopStatus) || !NT_SUCCESS(teardownStatus)) {
        KdPrint(("HvCore Phase F: secure teardown verification failed stop=%08X teardown=%08X\n",
                 stopStatus, teardownStatus));
    }
    SvmTpmSetValidationMode(FALSE);
    SvmWatchDisarmAll();   // R3: restaura PTEs antes do HAL derrubar os NPTs
    InterlockedExchange(&g_BootInitialized, 0);

#if defined(NPT_SHADOW_ENABLE)
    NptShadowCleanup();
#endif

#if defined(SMBIOS_SPOOF_ENABLE) && defined(SMBIOS_KERNEL_HOOK_ENABLE)
    SmbiosHookCleanup();
#endif
#if defined(SMBIOS_SPOOF_ENABLE)
    HicSmbiosGlobalCleanup();
#endif

#if defined(HARDWARE_IDENTITY_ENABLE)
    HicCleanup();
#endif

#if defined(MO_VANGUARD_ENABLE)
    if (g_HvLoadImageNotifyRegistered) {
        NTSTATUS rmStatus = PsRemoveLoadImageNotifyRoutine(HvStealthImageNotify);
        if (!NT_SUCCESS(rmStatus)) {
            KdPrint(("HvCore: PsRemoveLoadImageNotifyRoutine failed 0x%08X\n", rmStatus));
        }
        g_HvLoadImageNotifyRegistered = FALSE;
    }
    MoVanguardCleanup(DriverObject);
#endif

    HvHalStop();
#if defined(NESTED_PROBE_ENABLE)
    // NESTED_PROBE: flush final sincrono + drena/libera o work item.
    // DEVE rodar antes de IoDeleteDevice (dono do work item).
    SvmProbeShutdown();
#endif
    InterlockedExchange(&g_FirstBootDetected, 0);
    InterlockedExchange64(&g_FirstBootTimestamp, 0);
    IoDeleteSymbolicLink(&g_DosName);
    if (g_DeviceObject) {
        IoDeleteDevice(g_DeviceObject);
        g_DeviceObject = NULL;
    }
    g_DriverObject = NULL;
}

static VOID HvNptSnapshot(
    _Out_ PHVLAB_NPT_RESULT result,
    _In_ BOOLEAN validate)
{
    KIRQL oldIrql;
    UINT32 validationMask = 0;

    RtlZeroMemory(result, sizeof(*result));
    result->Version = HVLAB_NPT_VERSION;
    result->Size = sizeof(*result);
    result->Status = STATUS_SUCCESS;

    HvPhaseGAcquireLock(&g_ResourceLocks.Npt, HVLAB_PHASEG_LOCK_NPT, &oldIrql);
    HvHalNptQueryTelemetry(result);
    SvmNptQueryTelemetry(result);

    if (result->PoolOutstandingPages == 0 &&
        result->PoolInUsePages == 0 &&
        result->PoolActiveInstances == 0 &&
        result->PoolCreatedInstances == result->PoolDestroyedInstances)
        validationMask |= HVLAB_NPT_VALIDATE_POOL_BALANCED;
    if (result->PoolBuildFailures == 0)
        validationMask |= HVLAB_NPT_VALIDATE_POOL_NO_FAILURES;
    if (result->NpfInterceptCount != 0 &&
        result->NpfResumeCount == result->NpfInterceptCount)
        validationMask |= HVLAB_NPT_VALIDATE_NPF_RESUMED;
    if (result->NpfFailureCount == 0)
        validationMask |= HVLAB_NPT_VALIDATE_NPF_NO_FAILURES;
    if (result->SampleCount != 0 &&
        result->NpfLatencyP50Cycles != 0 &&
        result->NpfLatencyP99Cycles >= result->NpfLatencyP50Cycles)
        validationMask |= HVLAB_NPT_VALIDATE_NPF_LATENCY;

    result->ValidationMask = validationMask;
    if (validate &&
        (validationMask & HVLAB_NPT_VALIDATE_REQUIRED) !=
            HVLAB_NPT_VALIDATE_REQUIRED)
        result->Status = STATUS_UNSUCCESSFUL;
    if (validate)
        SvmNptSetValidationMode(FALSE);
    HvPhaseGReleaseLock(&g_ResourceLocks.Npt, HVLAB_PHASEG_LOCK_NPT, oldIrql);
}

static NTSTATUS HvNptReset(BOOLEAN armValidation)
{
    KIRQL oldIrql;
    NTSTATUS status;

    if (g_Hv.State != HvStateOff)
        return STATUS_DEVICE_BUSY;

    HvPhaseGAcquireLock(&g_ResourceLocks.Npt, HVLAB_PHASEG_LOCK_NPT, &oldIrql);
    status = SvmNptResetTelemetry();
    if (NT_SUCCESS(status))
        status = HvHalNptResetTelemetry();
    if (NT_SUCCESS(status) && armValidation)
        SvmNptSetValidationMode(TRUE);
    HvPhaseGReleaseLock(&g_ResourceLocks.Npt, HVLAB_PHASEG_LOCK_NPT, oldIrql);
    return status;
}

static VOID HvTpmSnapshot(
    _Out_ PHVLAB_TPM_TELEMETRY result,
    _In_ BOOLEAN validate)
{
    KIRQL oldIrql;
    const UINT32 required = HVLAB_TPM_VALIDATE_ABI |
                            HVLAB_TPM_VALIDATE_CRB |
                            HVLAB_TPM_VALIDATE_NPT_ACCESS;

    HvPhaseGAcquireLock(&g_ResourceLocks.Tpm, HVLAB_PHASEG_LOCK_TPM, &oldIrql);
    HvHalTpmQueryTelemetry(result);
    result->TscFrequencyHz = g_Hv.TscFrequencyHz;
    if (validate) {
        SvmTpmSetValidationMode(FALSE);
        if ((result->ValidationMask & required) != required)
            result->Status = STATUS_UNSUCCESSFUL;
    }
    HvPhaseGReleaseLock(&g_ResourceLocks.Tpm, HVLAB_PHASEG_LOCK_TPM, oldIrql);
}

static NTSTATUS HvTpmReset(BOOLEAN armValidation)
{
    KIRQL oldIrql;
    NTSTATUS status;

    if (g_Hv.State != HvStateOff)
        return STATUS_DEVICE_BUSY;
    HvPhaseGAcquireLock(&g_ResourceLocks.Tpm, HVLAB_PHASEG_LOCK_TPM, &oldIrql);
    status = HvHalTpmResetTelemetry();
    if (NT_SUCCESS(status))
        SvmTpmSetValidationMode(armValidation);
    HvPhaseGReleaseLock(&g_ResourceLocks.Tpm, HVLAB_PHASEG_LOCK_TPM, oldIrql);
    return status;
}

static VOID HvPhaseFSnapshot(
    _Out_ PHVLAB_PHASEF_REPORT report,
    _In_ BOOLEAN validate)
{
    HVLAB_NPT_RESULT npt;
    ULONG processorCount;
    UINT64 expectedMask = 0;
    UINT32 mask = 0;

    RtlZeroMemory(report, sizeof(*report));
    report->Version = HVLAB_PHASEF_VERSION;
    report->Size = sizeof(*report);
    report->Status = STATUS_SUCCESS;
    SvmPhaseFQuery(report);
    HvHalPhaseFQuery(report);
    HvNptSnapshot(&npt, FALSE);

    if (report->NptPermissionChecks != 0 &&
        report->NptTableValidationRuns != 0 &&
        report->NptPermissionFailures == 0)
        mask |= HVLAB_PHASEF_VALIDATE_PERMISSIONS;
    if (npt.PoolOutstandingPages == 0 && npt.PoolInUsePages == 0 &&
        npt.PoolActiveInstances == 0 &&
        npt.PoolCreatedInstances == npt.PoolDestroyedInstances)
        mask |= HVLAB_PHASEF_VALIDATE_POOL_BALANCED;
    if (npt.NpfFailureCount == 0)
        mask |= HVLAB_PHASEF_VALIDATE_NO_NPF_FAILURES;

    processorCount = KeQueryActiveProcessorCountEx(ALL_PROCESSOR_GROUPS);
    if (processorCount != 0 && processorCount <= 64) {
        expectedMask = processorCount == 64
            ? ~0ULL : ((1ULL << processorCount) - 1ULL);
        if (report->BarrierGeneration != 0 &&
            (report->BarrierAckMask & expectedMask) == expectedMask &&
            report->BarrierFailureCount == 0)
            mask |= HVLAB_PHASEF_VALIDATE_SYNCHRONIZED;
    }
    if (report->ConfigGeneration != 0 &&
        report->Profile <= HVLAB_PHASEF_PROFILE_DIAGNOSTIC &&
        report->LogLevel <= HVLAB_PHASEF_LOG_ALL_NPF &&
        report->AnomalyWindowUs >= HVLAB_PHASEF_MIN_WINDOW_US &&
        report->AnomalyWindowUs <= HVLAB_PHASEF_MAX_WINDOW_US &&
        report->RepeatThreshold >= HVLAB_PHASEF_MIN_REPEAT_THRESHOLD &&
        report->RateThreshold >= HVLAB_PHASEF_MIN_RATE_THRESHOLD)
        mask |= HVLAB_PHASEF_VALIDATE_CONFIG;
    if (report->TeardownAttemptCount != 0 &&
        report->TeardownAttemptCount == report->TeardownSuccessCount &&
        report->TeardownFailureCount == 0 && report->ActiveVcpuCount == 0)
        mask |= HVLAB_PHASEF_VALIDATE_TEARDOWN;

    report->ValidationMask = mask;
    if (report->NptPermissionFailures != 0 || npt.NpfFailureCount != 0 ||
        npt.PoolOutstandingPages != 0 || report->BarrierFailureCount != 0 ||
        report->TeardownFailureCount != 0) {
        report->HealthState = HVLAB_PHASEF_HEALTH_UNHEALTHY;
    } else if ((mask & HVLAB_PHASEF_VALIDATE_REQUIRED) !=
               HVLAB_PHASEF_VALIDATE_REQUIRED) {
        report->HealthState = HVLAB_PHASEF_HEALTH_DEGRADED;
    } else {
        report->HealthState = HVLAB_PHASEF_HEALTH_HEALTHY;
    }

    if (validate &&
        (mask & HVLAB_PHASEF_VALIDATE_REQUIRED) !=
            HVLAB_PHASEF_VALIDATE_REQUIRED)
        report->Status = STATUS_UNSUCCESSFUL;
}

static NTSTATUS HvPhaseFControl(
    _In_ const HVLAB_PHASEF_REQUEST* request,
    _Out_ PHVLAB_PHASEF_REPORT report)
{
    NTSTATUS operationStatus = STATUS_SUCCESS;
    NTSTATUS stopStatus;
    KIRQL oldIrql;

    if (!request || !report || request->Version != HVLAB_PHASEF_VERSION ||
        request->Size != sizeof(*request) || request->Flags != 0 ||
        request->Reserved[0] != 0 || request->Reserved[1] != 0 ||
        request->Operation > HVLAB_PHASEF_OPERATION_SECURE_TEARDOWN)
        return STATUS_INVALID_PARAMETER;

    switch (request->Operation) {
    case HVLAB_PHASEF_OPERATION_QUERY:
        break;
    case HVLAB_PHASEF_OPERATION_APPLY_CONFIG:
        HvPhaseGAcquireLock(&g_ResourceLocks.Configuration, HVLAB_PHASEG_LOCK_CONFIG, &oldIrql);
        operationStatus = SvmPhaseFApplyConfig(request);
        HvPhaseGReleaseLock(&g_ResourceLocks.Configuration, HVLAB_PHASEG_LOCK_CONFIG, oldIrql);
        if (NT_SUCCESS(operationStatus))
            operationStatus = SvmPhaseFSynchronize();
        break;
    case HVLAB_PHASEF_OPERATION_SYNCHRONIZE:
        operationStatus = SvmPhaseFSynchronize();
        break;
    case HVLAB_PHASEF_OPERATION_RESET_TELEMETRY:
        if (g_Hv.State != HvStateOff) {
            operationStatus = STATUS_DEVICE_BUSY;
            break;
        }
        operationStatus = HvNptReset(FALSE);
        if (NT_SUCCESS(operationStatus)) {
            SvmPhaseFReset();
            HvHalPhaseFReset();
        }
        break;
    case HVLAB_PHASEF_OPERATION_VALIDATE:
        operationStatus = SvmPhaseFSynchronize();
        stopStatus = HvStopMultiCpu();
        if (NT_SUCCESS(operationStatus) && !NT_SUCCESS(stopStatus))
            operationStatus = stopStatus;
        if (NT_SUCCESS(operationStatus))
            operationStatus = SvmPhaseFSecureTeardown();
        break;
    case HVLAB_PHASEF_OPERATION_SECURE_TEARDOWN:
        operationStatus = HvStopMultiCpu();
        if (NT_SUCCESS(operationStatus))
            operationStatus = SvmPhaseFSecureTeardown();
        break;
    default:
        operationStatus = STATUS_INVALID_PARAMETER;
        break;
    }

    HvPhaseFSnapshot(report,
                     request->Operation == HVLAB_PHASEF_OPERATION_VALIDATE);
    if (!NT_SUCCESS(operationStatus))
        report->Status = (INT32)operationStatus;
    return STATUS_SUCCESS;
}

static UINT64 HvPhaseGReadMetric(_In_ volatile LONG64* value)
{
    return (UINT64)InterlockedCompareExchange64(value, 0, 0);
}

static VOID HvPhaseGSnapshotLockMetrics(
    _Inout_ PHVLAB_PHASEG_RESULT result)
{
    ULONG index;

    for (index = 0; index < HVLAB_PHASEG_LOCK_COUNT; ++index) {
        PHVLAB_PHASEG_LOCK_RESULT output = &result->Locks[index];
        PHV_PHASEG_LOCK_METRICS metrics = &g_PhaseGLockMetrics[index];

        output->Version = HVLAB_PHASEG_VERSION;
        output->Size = sizeof(*output);
        output->LockId = index;
        output->Flags = metrics->Flags;
        output->AcquisitionCount = HvPhaseGReadMetric(
            &metrics->AcquisitionCount);
        output->ContentionCount = HvPhaseGReadMetric(
            &metrics->ContentionCount);
        output->WaitCycles = HvPhaseGReadMetric(&metrics->WaitCycles);
        output->MaximumWaitCycles = HvPhaseGReadMetric(
            &metrics->MaximumWaitCycles);
    }
}

static UINT64 HvPhaseGCacheAlignmentMask(VOID)
{
    UINT64 mask = 0;
    ULONG index;
    BOOLEAN lockMetricsAligned = TRUE;

    if ((((ULONG_PTR)&g_ResourceLocks.Cpuid) & 63ULL) == 0)
        mask |= HVLAB_PHASEG_ALIGN_CPUID_LOCK;
    if ((((ULONG_PTR)&g_ResourceLocks.Msr) & 63ULL) == 0)
        mask |= HVLAB_PHASEG_ALIGN_MSR_LOCK;
    if ((((ULONG_PTR)&g_ResourceLocks.Firmware) & 63ULL) == 0)
        mask |= HVLAB_PHASEG_ALIGN_FIRMWARE_LOCK;
    if ((((ULONG_PTR)&g_ResourceLocks.Configuration) & 63ULL) == 0)
        mask |= HVLAB_PHASEG_ALIGN_CONFIG_LOCK;
    if ((((ULONG_PTR)&g_ResourceLocks.Tactical) & 63ULL) == 0)
        mask |= HVLAB_PHASEG_ALIGN_TACTICAL_LOCK;
    if ((((ULONG_PTR)&g_ResourceLocks.Npt) & 63ULL) == 0)
        mask |= HVLAB_PHASEG_ALIGN_NPT_LOCK;
    if ((((ULONG_PTR)&g_ResourceLocks.Tpm) & 63ULL) == 0)
        mask |= HVLAB_PHASEG_ALIGN_TPM_LOCK;
    if ((((ULONG_PTR)&g_ResourceLocks.State) & 63ULL) == 0)
        mask |= HVLAB_PHASEG_ALIGN_STATE_LOCK;
    if ((((ULONG_PTR)&g_ResourceLocks.SecureBoot) & 63ULL) == 0)
        mask |= HVLAB_PHASEG_ALIGN_SECURE_BOOT_LOCK;
    if ((((ULONG_PTR)&g_ResourceLocks.Audit) & 63ULL) == 0)
        mask |= HVLAB_PHASEG_ALIGN_AUDIT_LOCK;
    if ((((ULONG_PTR)&g_Tactical) & 63ULL) == 0)
        mask |= HVLAB_PHASEG_ALIGN_TACTICAL_STATE;
    for (index = 0; index < HVLAB_PHASEG_LOCK_COUNT; ++index) {
        if ((((ULONG_PTR)&g_PhaseGLockMetrics[index]) & 63ULL) != 0) {
            lockMetricsAligned = FALSE;
            break;
        }
    }
    if (lockMetricsAligned) {
        for (index = 0; index < HV_MAX_CPUS; ++index) {
            if ((((ULONG_PTR)&g_PhaseGPendingWaits[index]) & 63ULL) != 0) {
                lockMetricsAligned = FALSE;
                break;
            }
        }
    }
    if (lockMetricsAligned)
        mask |= HVLAB_PHASEG_ALIGN_LOCK_METRICS;
    if (HvHalPhaseGAlignmentValid())
        mask |= HVLAB_PHASEG_ALIGN_HAL_STATE;
    return mask;
}

static NTSTATUS HvPhaseGRunSamples(
    _In_ UINT32 path,
    _In_ UINT32 sampleCount)
{
    HVLAB_IDENTITY_PROFILE profile;
    volatile UINT64 sink = 0;
    UINT32 index;

    RtlZeroMemory(&profile, sizeof(profile));
    if (path == HVLAB_PHASEG_PATH_CPUID) {
        HvIdentitySnapshotCpuid(&profile);
        for (index = 0; index < sampleCount; ++index) {
            int registers[4];
            UINT32 eax;
            UINT32 ebx;
            UINT32 ecx;
            UINT32 edx;
            UINT64 begin = HvTelemetryNowSerialized();
            UINT64 end;

            __cpuidex(registers, 1, 0);
            eax = (UINT32)registers[0];
            ebx = (UINT32)registers[1];
            ecx = (UINT32)registers[2];
            edx = (UINT32)registers[3];
            (VOID)HvHalTransformCpuid(&profile, 1U, 0U,
                                      &eax, &ebx, &ecx, &edx);
            end = HvTelemetryNowSerialized();
            SvmPhaseGRecordBenchmarkSample(path, end - begin);
            sink ^= (UINT64)eax | ((UINT64)edx << 32);
        }
    } else if (path == HVLAB_PHASEG_PATH_MSR) {
        HvIdentitySnapshotMsr(&profile);
        for (index = 0; index < sampleCount; ++index) {
            UINT64 transformed = 0;
            UINT64 begin = HvTelemetryNowSerialized();
            UINT64 end;

            (VOID)HvHalTransformMsrRead(&profile, MSR_IA32_APIC_BASE,
                                        0xFEE00900ULL, &transformed);
            end = HvTelemetryNowSerialized();
            SvmPhaseGRecordBenchmarkSample(path, end - begin);
            sink ^= transformed;
        }
    } else {
        return STATUS_INVALID_PARAMETER;
    }

    KeMemoryBarrier();
    if (sink == ~0ULL)
        InterlockedIncrement64(&g_PhaseGControlSequence);
    return STATUS_SUCCESS;
}

static NTSTATUS HvPhaseGControl(
    _In_ const HVLAB_PHASEG_REQUEST* request,
    _Out_ PHVLAB_PHASEG_RESULT result)
{
    NTSTATUS operationStatus = STATUS_SUCCESS;

    if (!request || !result ||
        request->Version != HVLAB_PHASEG_VERSION ||
        request->Size != sizeof(*request) || request->Flags != 0 ||
        request->Reserved != 0 ||
        request->Operation > HVLAB_PHASEG_OPERATION_RUN) {
        return STATUS_INVALID_PARAMETER;
    }
    if (request->Operation == HVLAB_PHASEG_OPERATION_RUN &&
        (request->Path >= HVLAB_PHASEG_PATH_COUNT ||
         request->SampleCount < HVLAB_PHASEG_MIN_SAMPLES ||
         request->SampleCount > HVLAB_PHASEG_MAX_SAMPLES)) {
        return STATUS_INVALID_PARAMETER;
    }

    if (request->Operation == HVLAB_PHASEG_OPERATION_RESET) {
        operationStatus = SvmPhaseGResetTelemetry();
        HvPhaseGResetLockMetrics();
        InterlockedExchange64(&g_PhaseGControlSequence, 0);
    } else if (request->Operation == HVLAB_PHASEG_OPERATION_RUN) {
        operationStatus = HvPhaseGRunSamples(request->Path,
                                             request->SampleCount);
    }

    RtlZeroMemory(result, sizeof(*result));
    result->Version = HVLAB_PHASEG_VERSION;
    result->Size = sizeof(*result);
    result->Status = (INT32)operationStatus;
    result->Operation = request->Operation;
    result->TscFrequencyHz = g_Hv.TscFrequencyHz;
    result->CacheAlignmentRequiredMask = HVLAB_PHASEG_ALIGN_REQUIRED;
    result->CacheAlignmentMask = HvPhaseGCacheAlignmentMask();
    SvmPhaseGQuery(result);
    HvPhaseGSnapshotLockMetrics(result);
    result->Reserved[0] = (UINT64)InterlockedIncrement64(
        &g_PhaseGControlSequence);

    KdPrint(("HvCore performance_monitoring op=%u path=%u samples=%u "
             "status=%08X cpuid_p99_cycles=%llu msr_p99_cycles=%llu "
             "alignment=%llX/%llX\n",
             request->Operation, request->Path, request->SampleCount,
             operationStatus, result->Paths[HVLAB_PHASEG_PATH_CPUID].P99Cycles,
             result->Paths[HVLAB_PHASEG_PATH_MSR].P99Cycles,
             result->CacheAlignmentMask,
             result->CacheAlignmentRequiredMask));
    return STATUS_SUCCESS;
}

static BOOLEAN HvAuditAppendMemoryRegion(
    _Inout_ PHVLAB_MEMORY_MAP_REPORT report,
    _In_opt_ const volatile VOID* base,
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

static VOID HvAuditBuildMemoryMap(
    _Out_ PHVLAB_MEMORY_MAP_REPORT report,
    _In_ UINT64 generation)
{
    BOOLEAN complete = TRUE;
    ULONG cpu;

    RtlZeroMemory(report, sizeof(*report));
    report->Version = HVLAB_AUDIT_VERSION;
    report->Size = sizeof(*report);
    report->Status = STATUS_SUCCESS;
    report->Generation = generation;

    if (g_DriverObject && g_DriverObject->DriverStart &&
        g_DriverObject->DriverSize != 0) {
        complete = HvAuditAppendMemoryRegion(
            report, g_DriverObject->DriverStart, g_DriverObject->DriverSize,
            HVLAB_MEMORY_TYPE_DRIVER_IMAGE,
            HVLAB_MEMORY_PERMISSION_READ | HVLAB_MEMORY_PERMISSION_EXECUTE,
            0) && complete;
    } else {
        complete = FALSE;
    }
    complete = HvAuditAppendMemoryRegion(
        report, g_DriverObject, sizeof(*g_DriverObject),
        HVLAB_MEMORY_TYPE_DRIVER_OBJECT,
        HVLAB_MEMORY_PERMISSION_READ | HVLAB_MEMORY_PERMISSION_WRITE,
        0) && complete;
    complete = HvAuditAppendMemoryRegion(
        report, g_DeviceObject, g_DeviceObject ? sizeof(*g_DeviceObject) : 0,
        HVLAB_MEMORY_TYPE_DEVICE_OBJECT,
        HVLAB_MEMORY_PERMISSION_READ | HVLAB_MEMORY_PERMISSION_WRITE,
        0) && complete;
    complete = HvAuditAppendMemoryRegion(
        report, &g_Hv, sizeof(g_Hv), HVLAB_MEMORY_TYPE_CORE_STATE,
        HVLAB_MEMORY_PERMISSION_READ | HVLAB_MEMORY_PERMISSION_WRITE,
        0) && complete;
    complete = HvAuditAppendMemoryRegion(
        report, &g_ResourceLocks, sizeof(g_ResourceLocks),
        HVLAB_MEMORY_TYPE_RESOURCE_LOCKS,
        HVLAB_MEMORY_PERMISSION_READ | HVLAB_MEMORY_PERMISSION_WRITE,
        0) && complete;
    complete = HvAuditAppendMemoryRegion(
        report, g_IdentityProfiles, sizeof(g_IdentityProfiles),
        HVLAB_MEMORY_TYPE_CONFIGURATION,
        HVLAB_MEMORY_PERMISSION_READ | HVLAB_MEMORY_PERMISSION_WRITE,
        0) && complete;
    complete = HvAuditAppendMemoryRegion(
        report, g_MsrTscPolicies, sizeof(g_MsrTscPolicies),
        HVLAB_MEMORY_TYPE_CONFIGURATION,
        HVLAB_MEMORY_PERMISSION_READ | HVLAB_MEMORY_PERMISSION_WRITE,
        0) && complete;
    complete = HvAuditAppendMemoryRegion(
        report, &g_StateBlob, sizeof(g_StateBlob),
        HVLAB_MEMORY_TYPE_STATE_CACHE,
        HVLAB_MEMORY_PERMISSION_READ | HVLAB_MEMORY_PERMISSION_WRITE,
        0) && complete;
    complete = HvAuditAppendMemoryRegion(
        report, g_FirmwarePcrState, sizeof(g_FirmwarePcrState),
        HVLAB_MEMORY_TYPE_STATE_CACHE,
        HVLAB_MEMORY_PERMISSION_READ | HVLAB_MEMORY_PERMISSION_WRITE,
        0) && complete;
    complete = HvAuditAppendMemoryRegion(
        report, &g_Tactical, sizeof(g_Tactical),
        HVLAB_MEMORY_TYPE_TELEMETRY,
        HVLAB_MEMORY_PERMISSION_READ | HVLAB_MEMORY_PERMISSION_WRITE,
        0) && complete;
    complete = HvAuditAppendMemoryRegion(
        report, g_PhaseGLockMetrics, sizeof(g_PhaseGLockMetrics),
        HVLAB_MEMORY_TYPE_TELEMETRY,
        HVLAB_MEMORY_PERMISSION_READ | HVLAB_MEMORY_PERMISSION_WRITE,
        0) && complete;
    complete = HvAuditAppendMemoryRegion(
        report, &g_AuditGeneration, sizeof(g_AuditGeneration),
        HVLAB_MEMORY_TYPE_AUDIT_STATE,
        HVLAB_MEMORY_PERMISSION_READ | HVLAB_MEMORY_PERMISSION_WRITE,
        0) && complete;
    complete = HvHalAuditAppendMemoryMap(report) && complete;
    complete = SvmAuditAppendMemoryMap(report) && complete;

    for (cpu = 0; cpu < HV_MAX_CPUS; ++cpu) {
        PVCPU vcpu = g_Hv.Vcpus[cpu];
        if (!vcpu)
            continue;
        complete = HvAuditAppendMemoryRegion(
            report, vcpu, sizeof(*vcpu), HVLAB_MEMORY_TYPE_VCPU_CONTEXT,
            HVLAB_MEMORY_PERMISSION_READ | HVLAB_MEMORY_PERMISSION_WRITE,
            HVLAB_MEMORY_ENTRY_FLAG_DYNAMIC) && complete;
    }
    if (complete)
        report->Flags |= HVLAB_MEMORY_MAP_FLAG_COMPLETE;
    else
        report->Status = STATUS_BUFFER_OVERFLOW;
}

static VOID HvAuditBuildLatencyReport(
    _Out_ PHVLAB_LATENCY_HISTOGRAM_REPORT report,
    _In_ UINT64 generation)
{
    RtlZeroMemory(report, sizeof(*report));
    report->Version = HVLAB_AUDIT_VERSION;
    report->Size = sizeof(*report);
    report->Status = STATUS_SUCCESS;
    report->HistogramCount = HVLAB_AUDIT_PATH_COUNT;
    report->Generation = generation;
    report->TscFrequencyHz = g_Hv.TscFrequencyHz;
    SvmAuditQueryLatency(HVLAB_AUDIT_PATH_CPUID, &report->Histograms[0],
                         g_Hv.TscFrequencyHz);
    SvmAuditQueryLatency(HVLAB_AUDIT_PATH_MSR, &report->Histograms[1],
                         g_Hv.TscFrequencyHz);
    HvHalAuditQueryLatency(&report->Histograms[2], g_Hv.TscFrequencyHz);
    SvmAuditQueryLatency(HVLAB_AUDIT_PATH_NPT, &report->Histograms[3],
                         g_Hv.TscFrequencyHz);
}

static BOOLEAN HvAuditConfigurationAndIntegrity(
    _Out_writes_(HVLAB_AUDIT_INTEGRITY_HASH_SIZE) UINT8* integrityHash,
    _Out_ UINT64* criticalBytes)
{
    UINT8 componentDigests[10][HVLAB_AUDIT_INTEGRITY_HASH_SIZE];
    UINT64 halBytes = 0;
    UINT64 svmBytes = 0;
    UINT64 totalBytes = 0;
    BOOLEAN configurationValid = TRUE;
    LONG slot;
    KIRQL oldIrql;

    RtlZeroMemory(componentDigests, sizeof(componentDigests));

    HvPhaseGAcquireLock(&g_ResourceLocks.Cpuid,
                        HVLAB_PHASEG_LOCK_CPUID, &oldIrql);
    slot = ReadNoFence(&g_IdentityActiveSlot);
    if (slot < 0 || slot > 1 ||
        !NT_SUCCESS(HvIdentityValidateProfile(&g_IdentityProfiles[slot & 1].Profile)))
        configurationValid = FALSE;
    HvSha256Buffer((const UINT8*)g_IdentityProfiles,
                   sizeof(g_IdentityProfiles), componentDigests[0]);
    totalBytes += sizeof(g_IdentityProfiles);
    HvPhaseGReleaseLock(&g_ResourceLocks.Cpuid,
                        HVLAB_PHASEG_LOCK_CPUID, oldIrql);

    HvPhaseGAcquireLock(&g_ResourceLocks.Msr,
                        HVLAB_PHASEG_LOCK_MSR, &oldIrql);
    slot = ReadNoFence(&g_MsrTscActiveSlot);
    if (slot < 0 || slot > 1)
        configurationValid = FALSE;
    HvSha256Buffer((const UINT8*)g_MsrTscPolicies,
                   sizeof(g_MsrTscPolicies), componentDigests[1]);
    totalBytes += sizeof(g_MsrTscPolicies);
    HvPhaseGReleaseLock(&g_ResourceLocks.Msr,
                        HVLAB_PHASEG_LOCK_MSR, oldIrql);

    HvPhaseGAcquireLock(&g_ResourceLocks.Firmware,
                        HVLAB_PHASEG_LOCK_FIRMWARE, &oldIrql);
    HvSha256Buffer((const UINT8*)g_FirmwarePcrState,
                   sizeof(g_FirmwarePcrState), componentDigests[2]);
    totalBytes += sizeof(g_FirmwarePcrState);
    HvPhaseGReleaseLock(&g_ResourceLocks.Firmware,
                        HVLAB_PHASEG_LOCK_FIRMWARE, oldIrql);

    HvPhaseGAcquireLock(&g_ResourceLocks.Configuration,
                        HVLAB_PHASEG_LOCK_CONFIG, &oldIrql);
    slot = ReadNoFence(&g_Hv.ActiveConfigSlot);
    if (slot < 0 || slot > 1 ||
        !NT_SUCCESS(HvStateValidateConfiguration(&g_Hv.ConfigProfiles[slot & 1])))
        configurationValid = FALSE;
    HvSha256Buffer((const UINT8*)g_Hv.ConfigProfiles,
                   sizeof(g_Hv.ConfigProfiles), componentDigests[3]);
    totalBytes += sizeof(g_Hv.ConfigProfiles);
    HvPhaseGReleaseLock(&g_ResourceLocks.Configuration,
                        HVLAB_PHASEG_LOCK_CONFIG, oldIrql);

    HvPhaseGAcquireLock(&g_ResourceLocks.Tactical,
                        HVLAB_PHASEG_LOCK_TACTICAL, &oldIrql);
    if (g_Tactical.Version != HVLAB_PHASEG_VERSION ||
        g_Tactical.Size != sizeof(g_Tactical))
        configurationValid = FALSE;
    HvSha256Buffer((const UINT8*)&g_Tactical,
                   sizeof(g_Tactical), componentDigests[4]);
    totalBytes += sizeof(g_Tactical);
    HvPhaseGReleaseLock(&g_ResourceLocks.Tactical,
                        HVLAB_PHASEG_LOCK_TACTICAL, oldIrql);

    HvPhaseGAcquireLock(&g_ResourceLocks.Npt,
                        HVLAB_PHASEG_LOCK_NPT, &oldIrql);
    SvmAuditIntegrityHash(componentDigests[5], &svmBytes);
    totalBytes += svmBytes;
    HvPhaseGReleaseLock(&g_ResourceLocks.Npt,
                        HVLAB_PHASEG_LOCK_NPT, oldIrql);

    HvPhaseGAcquireLock(&g_ResourceLocks.Tpm,
                        HVLAB_PHASEG_LOCK_TPM, &oldIrql);
    HvHalAuditIntegrityHash(componentDigests[6], &halBytes);
    totalBytes += halBytes;
    HvPhaseGReleaseLock(&g_ResourceLocks.Tpm,
                        HVLAB_PHASEG_LOCK_TPM, oldIrql);

    HvPhaseGAcquireLock(&g_ResourceLocks.State,
                        HVLAB_PHASEG_LOCK_STATE, &oldIrql);
    HvSha256Buffer((const UINT8*)&g_StateBlob,
                   sizeof(g_StateBlob), componentDigests[7]);
    totalBytes += sizeof(g_StateBlob);
    HvPhaseGReleaseLock(&g_ResourceLocks.State,
                        HVLAB_PHASEG_LOCK_STATE, oldIrql);

    HvPhaseGAcquireLock(&g_ResourceLocks.SecureBoot,
                        HVLAB_PHASEG_LOCK_SECURE_BOOT, &oldIrql);
    HvSha256Buffer((const UINT8*)&g_FirmwarePcrTelemetryScratch,
                   sizeof(g_FirmwarePcrTelemetryScratch), componentDigests[8]);
    totalBytes += sizeof(g_FirmwarePcrTelemetryScratch);
    HvPhaseGReleaseLock(&g_ResourceLocks.SecureBoot,
                        HVLAB_PHASEG_LOCK_SECURE_BOOT, oldIrql);

    HvSha256Buffer((const UINT8*)&g_Hv,
                   sizeof(g_Hv), componentDigests[9]);
    totalBytes += sizeof(g_Hv);
    HvSha256Buffer((const UINT8*)componentDigests,
                   sizeof(componentDigests), integrityHash);
    *criticalBytes = totalBytes;
    RtlSecureZeroMemory(componentDigests, sizeof(componentDigests));
    return configurationValid;
}

static VOID HvAuditBuildReport(_Out_ PHVLAB_AUDIT_REPORT report)
{
    UINT8 criticalDigest[HVLAB_AUDIT_INTEGRITY_HASH_SIZE];
    UINT8 reportDigest[HVLAB_AUDIT_INTEGRITY_HASH_SIZE];
    UINT8 combinedDigest[HVLAB_AUDIT_INTEGRITY_HASH_SIZE * 2U];
    UINT64 criticalBytes = 0;
    UINT64 generation;
    BOOLEAN configurationValid;
    KIRQL oldIrql;

    configurationValid = HvAuditConfigurationAndIntegrity(
        criticalDigest, &criticalBytes);
    HvPhaseGAcquireLock(&g_ResourceLocks.Audit,
                        HVLAB_PHASEG_LOCK_AUDIT, &oldIrql);
    generation = (UINT64)InterlockedIncrement64(&g_AuditGeneration);
    RtlZeroMemory(report, sizeof(*report));
    report->Version = HVLAB_AUDIT_VERSION;
    report->Size = sizeof(*report);
    report->Status = STATUS_SUCCESS;
    report->TimestampTsc = HvTelemetryNowSerialized();
    report->TscFrequencyHz = g_Hv.TscFrequencyHz;
    report->Generation = generation;
    report->ConfigurationValid = configurationValid ? 1U : 0U;
    report->CriticalStructureBytes = criticalBytes;
    HvAuditBuildMemoryMap(&report->MemoryMap, generation);
    report->MemoryMapEntryCount = report->MemoryMap.EntryCount;
    SvmAuditQueryLatency(HVLAB_AUDIT_PATH_CPUID,
                         &report->LatencyHistogramCPUID,
                         g_Hv.TscFrequencyHz);
    SvmAuditQueryLatency(HVLAB_AUDIT_PATH_MSR,
                         &report->LatencyHistogramMSR,
                         g_Hv.TscFrequencyHz);
    HvHalAuditQueryLatency(&report->LatencyHistogramTPM,
                           g_Hv.TscFrequencyHz);
    SvmAuditQueryLatency(HVLAB_AUDIT_PATH_NPT,
                         &report->LatencyHistogramNPT,
                         g_Hv.TscFrequencyHz);

    report->ValidationMask = HVLAB_AUDIT_VALIDATE_ABI |
                             HVLAB_AUDIT_VALIDATE_LATENCY |
                             HVLAB_AUDIT_VALIDATE_LOCK_HIERARCHY;
    if ((report->MemoryMap.Flags & HVLAB_MEMORY_MAP_FLAG_COMPLETE) != 0)
        report->ValidationMask |= HVLAB_AUDIT_VALIDATE_MEMORY_MAP;
    if (configurationValid)
        report->ValidationMask |= HVLAB_AUDIT_VALIDATE_CONFIGURATION;
    HvSha256Buffer((const UINT8*)report,
                   FIELD_OFFSET(HVLAB_AUDIT_REPORT, IntegrityHash),
                   reportDigest);
    RtlCopyMemory(combinedDigest, criticalDigest, sizeof(criticalDigest));
    RtlCopyMemory(combinedDigest + sizeof(criticalDigest),
                  reportDigest, sizeof(reportDigest));
    HvSha256Buffer(combinedDigest, sizeof(combinedDigest),
                   report->IntegrityHash);
    report->CriticalStructureBytes +=
        FIELD_OFFSET(HVLAB_AUDIT_REPORT, IntegrityHash);
    report->ValidationMask |= HVLAB_AUDIT_VALIDATE_INTEGRITY;
    if ((report->ValidationMask & HVLAB_AUDIT_VALIDATE_REQUIRED) !=
        HVLAB_AUDIT_VALIDATE_REQUIRED)
        report->Status = STATUS_DATA_ERROR;
    HvPhaseGReleaseLock(&g_ResourceLocks.Audit,
                        HVLAB_PHASEG_LOCK_AUDIT, oldIrql);
    RtlSecureZeroMemory(criticalDigest, sizeof(criticalDigest));
    RtlSecureZeroMemory(reportDigest, sizeof(reportDigest));
    RtlSecureZeroMemory(combinedDigest, sizeof(combinedDigest));
}

NTSTATUS
HvPhaseCDispatch(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp
    )
{
    UNREFERENCED_PARAMETER(DeviceObject);
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(Irp);
    ULONG code = stack->Parameters.DeviceIoControl.IoControlCode;
    PVOID buffer = Irp->AssociatedIrp.SystemBuffer;
    ULONG inLen = stack->Parameters.DeviceIoControl.InputBufferLength;
    ULONG outLen = stack->Parameters.DeviceIoControl.OutputBufferLength;
    NTSTATUS status = STATUS_INVALID_DEVICE_REQUEST;

#if defined(MO_VANGUARD_ENABLE)
    // Encaminha IOCTIs do produto M+O (function 0xC00-0xCFF) para o dispatch
    // dedicado. Máscara cobre os 4 bits altos do campo Function (bits 10-13).
    if ((code & 0x00003C00) == (MO_IOCTL_BASE << 2)) {
        return MoVanguardDispatchIoctl(DeviceObject, Irp);
    }
#endif

    switch (code) {
    case IOCTL_HV_HIC_BRIDGE_STATUS: {
        __declspec(align(64)) HVLAB_HIC_BRIDGE_STATUS bridge;
        PHV_HAL_OPS hal;

        if (buffer == NULL || inLen != 0 || outLen < sizeof(bridge)) {
            status = STATUS_BUFFER_TOO_SMALL;
            break;
        }
        RtlZeroMemory(&bridge, sizeof(bridge));
        bridge.Version = HVLAB_HIC_BRIDGE_VERSION;
        bridge.Size = sizeof(bridge);
        bridge.CoreVersion = 3U;
        bridge.DriverLoaded = 1U;
        bridge.Initialized =
            InterlockedCompareExchange(&g_BootInitialized, 0, 0) != 0;
        bridge.SvmEnabled = HvHalBootSvmEnabled() ? 1U : 0U;
        bridge.NptEnabled = HvHalBootNptEnabled() ? 1U : 0U;
        bridge.NptPoolReady = HvHalBootNptPoolReady() ? 1U : 0U;
        hal = HvHalSelect();
        bridge.VirtualizationSupported =
            (hal != NULL && hal->IsSupported != NULL && hal->IsSupported())
                ? 1U : 0U;
        bridge.Backend = (UINT32)HvHalVendor();
        bridge.ActiveProcessorCount =
            KeQueryActiveProcessorCountEx(ALL_PROCESSOR_GROUPS);
        bridge.TacticalState = g_Tactical.FsmState;
        bridge.TscFrequencyHz = g_Hv.TscFrequencyHz;
        bridge.VmEntryCount = (UINT64)InterlockedCompareExchange64(
            &g_Hv.VmEntryCount, 0, 0);
        bridge.VmExitCount = (UINT64)InterlockedCompareExchange64(
            &g_Hv.VmExitCount, 0, 0);
        bridge.EjectCount = (UINT64)InterlockedCompareExchange64(
            &g_Hv.EjectCount, 0, 0);
        bridge.ConfigGeneration = (UINT64)InterlockedCompareExchange64(
            &g_Hv.ConfigGeneration, 0, 0);
        bridge.TacticalTotalAnomalyCount =
            (UINT64)InterlockedCompareExchange64(
                &g_Tactical.TotalAnomalyCount, 0, 0);
        RtlCopyMemory(buffer, &bridge, sizeof(bridge));
        Irp->IoStatus.Information = sizeof(bridge);
        status = STATUS_SUCCESS;
        break;
    }

#if defined(NPT_SHADOW_ENABLE)
    case IOCTL_HV_NPT_SHADOW_STATS: {
        __declspec(align(64)) HVLAB_NPT_SHADOW_STATS result;
        NPT_SHADOW_STATS stats;
        if (buffer == NULL || inLen != 0 || outLen < sizeof(result)) {
            status = STATUS_BUFFER_TOO_SMALL;
            break;
        }
        NptShadowGetStats(&stats);
        RtlZeroMemory(&result, sizeof(result));
        result.Version = 1;
        result.Size = sizeof(result);
        result.Magic = stats.Magic;
        result.Initialized =
            InterlockedCompareExchange(&g_NptShadowInitialized, 0, 0) != 0;
        result.TotalViolations = stats.TotalViolations;
        result.ReadViolations = stats.ReadViolations;
        result.WriteViolations = stats.WriteViolations;
        result.ExecViolations = stats.ExecViolations;
        result.ShadowSwaps = stats.ShadowSwaps;
        result.ShadowRestores = stats.ShadowRestores;
        result.TlbFlushes = stats.TlbFlushes;
        result.DecoyInjections = stats.DecoyInjections;
        result.PageCount = stats.PageCount;
        result.RegionCount = stats.RegionCount;
        result.TotalIntercepts = stats.TotalIntercepts;
        {
            NPT_SHADOW_REGION region;
            if (NT_SUCCESS(NptShadowGetFirstRegion(&region))) {
                result.Reserved[0] = region.GpaBase;
                result.Reserved[1] =
                    ((UINT64)region.Pages << 32) |
                    (UINT64)region.Type;
            }
        }
        RtlCopyMemory(buffer, &result, sizeof(result));
        Irp->IoStatus.Information = sizeof(result);
        status = STATUS_SUCCESS;
        break;
    }

    case IOCTL_HV_NPT_SHADOW_PEEK: {
        HVLAB_NPT_SHADOW_PEEK result;
        UINT64 gpa;
        if (buffer == NULL || inLen != sizeof(UINT64) ||
            outLen < sizeof(result)) {
            status = STATUS_BUFFER_TOO_SMALL;
            break;
        }
        gpa = *(UINT64*)buffer;
        status = NptShadowPeekPage(gpa, result.Data, sizeof(result.Data));
        if (!NT_SUCCESS(status))
            break;
        result.Gpa = gpa & ~0xFFFULL;
        RtlCopyMemory(buffer, &result, sizeof(result));
        Irp->IoStatus.Information = sizeof(result);
        status = STATUS_SUCCESS;
        break;
    }
#endif

    case IOCTL_HV_BOOT_STATUS:
    case IOCTL_HV_BOOT_QUERY: {
        __declspec(align(64)) HVLAB_BOOT_STATUS bootStatus;

        if (buffer == NULL || outLen < sizeof(bootStatus)) {
            status = STATUS_BUFFER_TOO_SMALL;
            break;
        }

        RtlZeroMemory(&bootStatus, sizeof(bootStatus));
        bootStatus.Version = HVLAB_BOOT_VERSION;
        bootStatus.Size = sizeof(bootStatus);
        bootStatus.Initialized =
            InterlockedCompareExchange(&g_BootInitialized, 0, 0) != 0;
        bootStatus.SVMEnabled = HvHalBootSvmEnabled();
        bootStatus.NPTEnabled = HvHalBootNptEnabled();
        bootStatus.FirstBootTimestamp = (UINT64)InterlockedCompareExchange64(
            &g_FirstBootTimestamp, 0, 0);
        bootStatus.NPTPoolReady = HvHalBootNptPoolReady();

        RtlCopyMemory(buffer, &bootStatus, sizeof(bootStatus));
        Irp->IoStatus.Information = sizeof(bootStatus);
        status = STATUS_SUCCESS;
        break;
    }
    case HVLAB_IOCTL_STATUS: {
        if (outLen < sizeof(HVLAB_STATUS)) {
            status = STATUS_BUFFER_TOO_SMALL;
            break;
        }
        PHVLAB_STATUS st = (PHVLAB_STATUS)buffer;
        RtlZeroMemory(st, sizeof(*st));
        st->Version = 3;  // Phase C
        st->DriverLoaded = 1;
        st->ActiveProcessorCount = KeQueryActiveProcessorCountEx(ALL_PROCESSOR_GROUPS);
        st->ProcessorCount = KeQueryActiveProcessorCountEx(ALL_PROCESSOR_GROUPS);

        int regs[4];
        __cpuidex(regs, 0, 0);
        UINT32 maxBasic = (UINT32)regs[0];
        UINT32 vendor = 0;
        if (maxBasic >= 1) {
            __cpuidex(regs, 1, 0);
            // Check SVM bit in CPUID leaf 0x80000001 ECX bit 2
            __cpuidex(regs, 0x80000001, 0);
            if (((UINT32)regs[2] >> 2) & 1U) vendor = 2; // AMD SVM
        }
        // Also check CPUID.0 for vendor string
        if (vendor == 0) {
            __cpuidex(regs, 0, 0);
            UINT32 ebx = (UINT32)regs[1], edx = (UINT32)regs[3], ecx = (UINT32)regs[2];
            if (ebx == 0x68747541 && edx == 0x69746E65 && ecx == 0x444D4163) // "AuthenticAMD"
                vendor = 2;
        }
        st->VirtualizationVendor = vendor;
        st->VirtualizationSupported = vendor ? 1 : 0;
        st->NestedPagingSupported = 1;
        st->Backend = 2; // SVM

        // Phase C telemetry
        HvTelemetrySnapshot(st);
        SvmWatchQuery(&st->Watch);   // R3: ring write-watch

        // v0.14 SystemFirmwareTableInformation patch diagnostics
        st->SmbiosFirmwareTablePatched = HicSmbiosIsFirmwareTablePatched() ? 1 : 0;
        st->SmbiosFirmwareTableObject = HicSmbiosGetFirmwareTableObjectAddress();
        st->SmbiosFirmwareTablePatchStatus = HicSmbiosGetFirmwareTablePatchStatus();
        st->SmbiosFirmwareTableOriginalLength = HicSmbiosGetFirmwareTableOriginalLength();
        st->SmbiosFirmwareTableShadowLength = HicSmbiosGetFirmwareTableShadowLength();
        st->SmbiosFirmwareTableBufferSize = HicSmbiosGetFirmwareTableBufferSize();
        st->SmbiosHookInstalled = HicSmbiosHookIsInstalled();
        st->SmbiosHookCallCount = HicSmbiosHookGetCallCount();
        st->SmbiosHookTarget = HicSmbiosHookGetTarget();
        {
            const UINT8* pro = HicSmbiosHookGetPrologue();
            if (pro)
                RtlCopyMemory(st->SmbiosHookPrologue, pro,
                              sizeof(st->SmbiosHookPrologue));
            else
                RtlZeroMemory(st->SmbiosHookPrologue,
                              sizeof(st->SmbiosHookPrologue));
        }
        st->SmbiosFirmwareTableScanStatus = HicSmbiosGetFirmwareTableScanStatus();
        st->SmbiosFirmwareTableScanModuleBase = HicSmbiosGetFirmwareTableScanModuleBase();
        st->SmbiosFirmwareTableScanModuleSize = HicSmbiosGetFirmwareTableScanModuleSize();
        st->SmbiosFirmwareTableScanGuidMatches = HicSmbiosGetFirmwareTableScanGuidMatches();
        st->SmbiosFirmwareTableScanSignatureHits = HicSmbiosGetFirmwareTableScanSignatureHits();
        st->SmbiosFirmwareTableScanFirstCandidate = HicSmbiosGetFirmwareTableScanFirstCandidate();
        st->SmbiosFirmwareTableScanQueryStatus = (INT32)HicSmbiosGetFirmwareTableScanQueryStatus();
        st->SmbiosFirmwareTableScanModuleCount = HicSmbiosGetFirmwareTableScanModuleCount();
        st->SmbiosFirmwareTableScanRdataBase = HicSmbiosGetFirmwareTableScanRdataBase();
        st->SmbiosFirmwareTableScanRdataSize = HicSmbiosGetFirmwareTableScanRdataSize();
        st->SmbiosFirmwareTableScanGuidRdataOffset = HicSmbiosGetFirmwareTableScanGuidRdataOffset();
        st->SmbiosFirmwareTableScanDataBase = HicSmbiosGetFirmwareTableScanDataBase();
        st->SmbiosFirmwareTableScanDataSize = HicSmbiosGetFirmwareTableScanDataSize();
        {
            const UINT8* snap = HicSmbiosGetFirmwareTableScanObjectSnapshot();
            if (snap)
                RtlCopyMemory(st->SmbiosFirmwareTableScanObjectSnapshot,
                              snap, sizeof(st->SmbiosFirmwareTableScanObjectSnapshot));
            else
                RtlZeroMemory(st->SmbiosFirmwareTableScanObjectSnapshot,
                              sizeof(st->SmbiosFirmwareTableScanObjectSnapshot));
        }
        {
            const CHAR* fn = HicSmbiosGetFirmwareTableScanFirstName();
            if (fn)
                RtlCopyMemory(st->SmbiosFirmwareTableScanFirstName,
                              fn, sizeof(st->SmbiosFirmwareTableScanFirstName));
            else
                st->SmbiosFirmwareTableScanFirstName[0] = '\0';

            fn = HicSmbiosGetFirmwareTableScanFoundName();
            if (fn)
                RtlCopyMemory(st->SmbiosFirmwareTableScanFoundName,
                              fn, sizeof(st->SmbiosFirmwareTableScanFoundName));
            else
                st->SmbiosFirmwareTableScanFoundName[0] = '\0';
        }

        status = STATUS_SUCCESS;
        Irp->IoStatus.Information = sizeof(HVLAB_STATUS);
        break;
    }
    case HVLAB_IOCTL_WATCH: {
        PHVLAB_WATCH_REQUEST req;
        PHVLAB_WATCH_RESULT res;
        ULONG slotsArmed = 0;
        NTSTATUS watchStatus = STATUS_SUCCESS;

        if (inLen < sizeof(HVLAB_WATCH_REQUEST) ||
            outLen < sizeof(HVLAB_WATCH_RESULT)) {
            status = STATUS_BUFFER_TOO_SMALL;
            break;
        }
        req = (PHVLAB_WATCH_REQUEST)buffer;
        res = (PHVLAB_WATCH_RESULT)buffer;
        if (req->Operation == HVLAB_WATCH_OPERATION_ARM) {
            watchStatus = SvmWatchArm(req->Gpa, req->Flags, &slotsArmed);
        } else if (req->Operation == HVLAB_WATCH_OPERATION_DISARM) {
            SvmWatchDisarmAll();
            slotsArmed = 0;
        } else if (req->Operation == HVLAB_WATCH_OPERATION_QUERY) {
            // FIX-R3i: query REAL (o hvctl caia no back-compat arm<gpa> e
            // DISARMAVA o watch ao vivo). Devolve o snapshot completo
            // (inclui ring) quando o buffer de saida comporta.
            if (outLen >= sizeof(HVLAB_WATCH_SNAPSHOT)) {
                PHVLAB_WATCH_SNAPSHOT snapOut = (PHVLAB_WATCH_SNAPSHOT)buffer;
                SvmWatchQuery(snapOut);
                status = STATUS_SUCCESS;
                Irp->IoStatus.Information = sizeof(HVLAB_WATCH_SNAPSHOT);
                break;
            }
            watchStatus = STATUS_SUCCESS;   // cai no preenchimento pequeno
        } else {
            status = STATUS_INVALID_PARAMETER;
            break;
        }
        {
            HVLAB_WATCH_SNAPSHOT snap;
            SvmWatchQuery(&snap);
            res->Status = NT_SUCCESS(watchStatus) ? 0 : (UINT32)watchStatus;
            res->Armed = snap.ArmedGpa != 0 ? 1 : 0;
            res->CpuSlotsArmed = slotsArmed;
            res->Reserved = 0;
            res->Gpa = snap.ArmedGpa;
            res->HitCount = snap.HitCount;
            res->RearmCount = snap.RearmCount;
            res->RingTotal = snap.RingTotal;
        }
        status = NT_SUCCESS(watchStatus) ? STATUS_SUCCESS : watchStatus;
        Irp->IoStatus.Information = sizeof(HVLAB_WATCH_RESULT);
        break;
    }
    case HVLAB_IOCTL_WATCH_RESOLVE: {
        PHVLAB_WATCH_RESOLVE_REQUEST req;
        PHVLAB_WATCH_RESOLVE_RESULT res;

        if (inLen < sizeof(HVLAB_WATCH_RESOLVE_REQUEST) ||
            outLen < sizeof(HVLAB_WATCH_RESOLVE_RESULT)) {
            status = STATUS_BUFFER_TOO_SMALL;
            break;
        }
        req = (PHVLAB_WATCH_RESOLVE_REQUEST)buffer;
        res = (PHVLAB_WATCH_RESOLVE_RESULT)buffer;
        {
            HVLAB_WATCH_RESOLVE_RESULT tmp;
            NTSTATUS resolveStatus;
            resolveStatus = SvmWatchResolve(req->ProcessId, req->Va, &tmp);
            *res = tmp;   // 24-byte request sobrescrita pelo resultado: tmp isolado
            // ioctl sempre SUCCESS; status semantico no payload (o I/O
            // manager nao copia o buffer de volta quando o status e erro)
            status = STATUS_SUCCESS;
        }
        Irp->IoStatus.Information = sizeof(HVLAB_WATCH_RESOLVE_RESULT);
        break;
    }
    case HVLAB_IOCTL_CPUID: {
        HVLAB_IDENTITY_PROFILE profile;
        BOOLEAN applied;
        ULONG cpu;
        UINT32 leaf;
        UINT32 subleaf;
        if (inLen < sizeof(HVLAB_CPUID_RESULT) || outLen < sizeof(HVLAB_CPUID_RESULT)) {
            status = STATUS_BUFFER_TOO_SMALL;
            break;
        }
        PHVLAB_CPUID_RESULT r = (PHVLAB_CPUID_RESULT)buffer;
        int regs[4];
        leaf = r->Leaf;
        subleaf = r->Subleaf;
        r->Status = HV_IDENTITY_STATUS_UNKNOWN;
        r->Reserved = 0;
        __cpuidex(regs, (int)leaf, (int)subleaf);
        r->Eax = (UINT32)regs[0];
        r->Ebx = (UINT32)regs[1];
        r->Ecx = (UINT32)regs[2];
        r->Edx = (UINT32)regs[3];

        HvIdentitySnapshotCpuid(&profile);
        applied = HvHalTransformCpuid(&profile, leaf, subleaf,
                                      &r->Eax, &r->Ebx, &r->Ecx, &r->Edx);
        r->Status = applied ? HV_IDENTITY_STATUS_EMULATED :
                              HV_IDENTITY_STATUS_NATIVE;
        cpu = HvCurrentCpuIndex();
        if (cpu < HV_MAX_CPUS) {
            InterlockedExchange64(&g_IdentityVcpuGeneration[cpu].Generation,
                                  (LONG64)profile.Generation);
        }

        status = STATUS_SUCCESS;
        Irp->IoStatus.Information = sizeof(HVLAB_CPUID_RESULT);
        break;
    }
    case IOCTL_HV_CPUID_BATCH: {
        PHVLAB_CPUID_BATCH_REQUEST request;
        PHVLAB_CPUID_BATCH_RESULT result;
        HVLAB_IDENTITY_PROFILE profile;
        UINT32 count;
        LONG index;

        if (buffer == NULL || inLen != sizeof(HVLAB_CPUID_BATCH_REQUEST) ||
            outLen < sizeof(HVLAB_CPUID_BATCH_RESULT)) {
            status = STATUS_INVALID_PARAMETER;
            break;
        }
        request = (PHVLAB_CPUID_BATCH_REQUEST)buffer;
        count = request->Count;
        if (request->Version != HVLAB_CPUID_BATCH_VERSION ||
            count == 0 || count > HVLAB_CPUID_BATCH_MAX) {
            status = STATUS_INVALID_PARAMETER;
            break;
        }

        result = (PHVLAB_CPUID_BATCH_RESULT)buffer;
        HvIdentitySnapshotCpuid(&profile);
        // CPUID already serializes execution. Walking backwards consumes every
        // compact request before the wider result can overwrite it.
        for (index = (LONG)count - 1; index >= 0; --index) {
            UINT32 leaf = request->Requests[index].Leaf;
            UINT32 subleaf = request->Requests[index].Subleaf;
            PHVLAB_CPUID_RESULT item = &result->Results[index];
            BOOLEAN applied;
            int regs[4];

            item->Status = HV_IDENTITY_STATUS_UNKNOWN;
            item->Reserved = 0;
            __cpuidex(regs, (int)leaf, (int)subleaf);
            item->Leaf = leaf;
            item->Subleaf = subleaf;
            item->Eax = (UINT32)regs[0];
            item->Ebx = (UINT32)regs[1];
            item->Ecx = (UINT32)regs[2];
            item->Edx = (UINT32)regs[3];
            applied = HvHalTransformCpuid(&profile, leaf, subleaf,
                                          &item->Eax, &item->Ebx,
                                          &item->Ecx, &item->Edx);
            item->Status = applied ? HV_IDENTITY_STATUS_EMULATED :
                                     HV_IDENTITY_STATUS_NATIVE;
        }
        result->Version = HVLAB_CPUID_BATCH_VERSION;
        result->Count = count;
        status = STATUS_SUCCESS;
        Irp->IoStatus.Information = sizeof(HVLAB_CPUID_BATCH_RESULT);
        break;
    }
    case HVLAB_IOCTL_CONFIG_PROFILE: {
        HVLAB_CONFIG_PROFILE request;
        HVLAB_CONFIG_RESULT result;

        if (!buffer || inLen != sizeof(HVLAB_CONFIG_PROFILE) ||
            outLen < sizeof(HVLAB_CONFIG_RESULT)) {
            status = STATUS_INVALID_PARAMETER;
            break;
        }
        // METHOD_BUFFERED aliases input/output; validate from a private copy
        // before publishing or overwriting the caller's buffer.
        RtlCopyMemory(&request, buffer, sizeof(request));
        status = HvPhaseCApplyProfile(&request, &result);
        RtlCopyMemory(buffer, &result, sizeof(result));
        Irp->IoStatus.Information = sizeof(result);
        break;
    }
    case HVLAB_IOCTL_SELECT_IDENTITY_PROFILE: {
        HVLAB_IDENTITY_PROFILE request;
        HVLAB_IDENTITY_PROFILE_RESULT result;

        if (!buffer || inLen != sizeof(request) || outLen < sizeof(result)) {
            status = STATUS_INVALID_PARAMETER;
            break;
        }
        RtlCopyMemory(&request, buffer, sizeof(request));
        status = HvIdentitySelectProfile(&request, &result);
        RtlCopyMemory(buffer, &result, sizeof(result));
        Irp->IoStatus.Information = sizeof(result);
        break;
    }
    case HVLAB_IOCTL_GET_IDENTITY_PROFILE: {
        HVLAB_IDENTITY_PROFILE profile;

        if (buffer == NULL || inLen != 0 ||
            outLen < sizeof(HVLAB_IDENTITY_PROFILE)) {
            status = STATUS_INVALID_PARAMETER;
            break;
        }
        HvIdentitySnapshotAll(&profile);
        RtlCopyMemory(buffer, &profile, sizeof(profile));
        status = STATUS_SUCCESS;
        Irp->IoStatus.Information = sizeof(profile);
        break;
    }
    case HVLAB_IOCTL_SMBIOS:
    case HVLAB_IOCTL_PCI:
    case HVLAB_IOCTL_EDID: {
        PHVLAB_SMBIOS_RESULT result = (PHVLAB_SMBIOS_RESULT)buffer;
        HVLAB_IDENTITY_PROFILE profile;
        const HVLAB_IDENTITY_VALUE_RULE* rule;
        UINT64 nativeValue;

        C_ASSERT(sizeof(HVLAB_SMBIOS_RESULT) == sizeof(HVLAB_PCI_RESULT));
        C_ASSERT(sizeof(HVLAB_SMBIOS_RESULT) == sizeof(HVLAB_EDID_RESULT));
        if (!buffer || inLen != sizeof(*result) || outLen < sizeof(*result)) {
            status = STATUS_INVALID_PARAMETER;
            break;
        }

        nativeValue = result->NativeValue;
        result->Value = nativeValue;
        result->ProfileGeneration = 0;
        result->Status = HV_IDENTITY_STATUS_UNKNOWN;
        result->Reserved = 0;

        HvIdentitySnapshotFirmware(&profile);
        if (code == HVLAB_IOCTL_SMBIOS)
            rule = &profile.SmbiosRule;
        else if (code == HVLAB_IOCTL_PCI)
            rule = &profile.PciRule;
        else
            rule = &profile.EdidRule;
        result->ProfileGeneration = profile.Generation;
        result->Status = HvIdentityTransformValueLocked(rule, nativeValue,
                                                        &result->Value);

        status = STATUS_SUCCESS;
        Irp->IoStatus.Information = sizeof(*result);
        break;
    }
    case HVLAB_IOCTL_MSR_TRANSFORM: {
        HVLAB_MSR_TRANSFORM_REQUEST request;
        HVLAB_IDENTITY_PROFILE profile;
        BOOLEAN applied;
        ULONG cpu;

        if (!buffer || inLen != sizeof(request) || outLen < sizeof(request)) {
            status = STATUS_INVALID_PARAMETER;
            break;
        }
        RtlCopyMemory(&request, buffer, sizeof(request));
        if (request.Version != HVLAB_IDENTITY_PROFILE_VERSION ||
            (request.Operation != HVLAB_MSR_TRANSFORM_READ &&
             request.Operation != HVLAB_MSR_TRANSFORM_WRITE)) {
            status = STATUS_INVALID_PARAMETER;
            break;
        }

        HvIdentitySnapshotMsr(&profile);
        if (request.Operation == HVLAB_MSR_TRANSFORM_READ) {
            applied = HvHalTransformMsrRead(&profile, request.Msr,
                                            request.OriginalValue,
                                            &request.TransformedValue);
        } else {
            applied = HvHalTransformMsrWrite(&profile, request.Msr,
                                             request.OriginalValue,
                                             &request.TransformedValue);
        }
        request.Applied = applied ? 1U : 0U;
        request.ProfileGeneration = profile.Generation;
        cpu = HvCurrentCpuIndex();
        if (cpu < HV_MAX_CPUS) {
            InterlockedExchange64(&g_IdentityVcpuGeneration[cpu].Generation,
                                  (LONG64)profile.Generation);
        }

        RtlCopyMemory(buffer, &request, sizeof(request));
        status = STATUS_SUCCESS;
        Irp->IoStatus.Information = sizeof(request);
        break;
    }
    case IOCTL_HV_MSR_BATCH: {
        PHVLAB_MSR_BATCH_REQUEST request;
        PHVLAB_MSR_BATCH_RESULT result;
        HVLAB_IDENTITY_PROFILE profile;
        UINT32 count;
        LONG index;
        ULONG cpu;

        if (buffer == NULL || inLen != sizeof(HVLAB_MSR_BATCH_REQUEST) ||
            outLen < sizeof(HVLAB_MSR_BATCH_RESULT)) {
            status = STATUS_BUFFER_TOO_SMALL;
            break;
        }
        request = (PHVLAB_MSR_BATCH_REQUEST)buffer;
        if (request->Version != HVLAB_MSR_BATCH_VERSION ||
            request->Count == 0U || request->Count > HVLAB_MSR_BATCH_MAX) {
            status = STATUS_INVALID_PARAMETER;
            break;
        }
        count = request->Count;
        status = STATUS_SUCCESS;
        for (UINT32 i = 0; i < count; ++i) {
            if (request->Requests[i].Operation != HVLAB_MSR_TRANSFORM_READ &&
                request->Requests[i].Operation != HVLAB_MSR_TRANSFORM_WRITE) {
                status = STATUS_INVALID_PARAMETER;
                break;
            }
        }
        if (!NT_SUCCESS(status))
            break;

        result = (PHVLAB_MSR_BATCH_RESULT)buffer;
        HvIdentitySnapshotMsr(&profile);
        for (index = (LONG)count - 1; index >= 0; --index) {
            UINT32 operation = request->Requests[index].Operation;
            UINT32 msr = request->Requests[index].Msr;
            UINT64 originalValue = request->Requests[index].OriginalValue;
            PHVLAB_MSR_TRANSFORM_REQUEST item = &result->Results[index];
            BOOLEAN applied;

            item->Version = HVLAB_IDENTITY_PROFILE_VERSION;
            item->Operation = operation;
            item->Msr = msr;
            item->OriginalValue = originalValue;
            if (operation == HVLAB_MSR_TRANSFORM_READ) {
                applied = HvHalTransformMsrRead(&profile, msr, originalValue,
                                                &item->TransformedValue);
            } else {
                applied = HvHalTransformMsrWrite(&profile, msr, originalValue,
                                                 &item->TransformedValue);
            }
            item->Applied = applied ? 1U : 0U;
            item->ProfileGeneration = profile.Generation;
        }
        result->Version = HVLAB_MSR_BATCH_VERSION;
        result->Count = count;
        cpu = HvCurrentCpuIndex();
        if (cpu < HV_MAX_CPUS) {
            InterlockedExchange64(&g_IdentityVcpuGeneration[cpu].Generation,
                                  (LONG64)profile.Generation);
        }
        status = STATUS_SUCCESS;
        Irp->IoStatus.Information = sizeof(*result);
        break;
    }
    case HVLAB_IOCTL_MSR_TSC_CONTROL: {
        HVLAB_MSR_TSC_REQUEST request;
        PHVLAB_MSR_TSC_RESULT result;
        HV_MSR_TSC_POLICY policy;
        KIRQL oldIrql;

        if (!buffer || inLen != sizeof(request) ||
            outLen < sizeof(HVLAB_MSR_TSC_RESULT)) {
            status = STATUS_BUFFER_TOO_SMALL;
            break;
        }
        RtlCopyMemory(&request, buffer, sizeof(request));
        if (request.Version != HVLAB_MSR_TSC_VERSION ||
            request.Size != sizeof(request) || request.Reserved != 0 ||
            request.Operation > HVLAB_MSR_TSC_OPERATION_RESET_COUNTERS) {
            status = STATUS_INVALID_PARAMETER;
            break;
        }
        if (request.Operation == HVLAB_MSR_TSC_OPERATION_SET_OFFSET &&
            request.Flags != HVLAB_MSR_TSC_FLAG_OFFSET_VALID) {
            status = STATUS_INVALID_PARAMETER;
            break;
        }
        if (request.Operation != HVLAB_MSR_TSC_OPERATION_SET_OFFSET &&
            request.Flags != 0U) {
            status = STATUS_INVALID_PARAMETER;
            break;
        }

        status = STATUS_SUCCESS;
        if (request.Operation != HVLAB_MSR_TSC_OPERATION_QUERY) {
            HvPhaseGAcquireLock(&g_ResourceLocks.Msr, HVLAB_PHASEG_LOCK_MSR, &oldIrql);
            if (g_Hv.State != HvStateOff) {
                status = STATUS_DEVICE_BUSY;
            } else if (request.Operation == HVLAB_MSR_TSC_OPERATION_SET_OFFSET) {
                HvPhaseDSetTscOffsetLocked(request.TscOffset);
            } else {
                SvmPhaseDResetCounters();
            }
            HvPhaseGReleaseLock(&g_ResourceLocks.Msr, HVLAB_PHASEG_LOCK_MSR, oldIrql);
        }

        result = (PHVLAB_MSR_TSC_RESULT)buffer;
        RtlZeroMemory(result, sizeof(*result));
        result->Version = HVLAB_MSR_TSC_VERSION;
        result->Size = sizeof(*result);
        result->Status = (INT32)status;
        HvPhaseDReadMsrTscPolicy(&policy);
        result->Flags = policy.Flags;
        result->Generation = policy.Generation;
        result->TscOffset = policy.TscOffset;
        SvmPhaseDQuery(result);
        Irp->IoStatus.Information = sizeof(*result);
        break;
    }
    case HVLAB_IOCTL_LOAD_HIC_PROFILE: {
        HVLAB_LOAD_HIC_PROFILE_REQUEST request;
        HVLAB_LOAD_HIC_PROFILE_RESULT result;

        if (!buffer || inLen != sizeof(request) ||
            outLen < sizeof(result)) {
            status = STATUS_BUFFER_TOO_SMALL;
            break;
        }
        RtlCopyMemory(&request, buffer, sizeof(request));
        status = HvLoadHicProfile(&request, &result);
        RtlCopyMemory(buffer, &result, sizeof(result));
        Irp->IoStatus.Information = sizeof(result);
        break;
    }
    case HVLAB_IOCTL_MAC_STATUS: {
        PHVLAB_MAC_STATUS result = (PHVLAB_MAC_STATUS)buffer;
        PHIC_NETWORK_PROFILE network = HicGetNetworkProfile();

        if (!buffer || outLen < sizeof(HVLAB_MAC_STATUS)) {
            status = STATUS_BUFFER_TOO_SMALL;
            break;
        }

        RtlZeroMemory(result, sizeof(*result));
        result->Size = sizeof(*result);
        result->Version = HVLAB_MAC_STATUS_VERSION;
        result->Era = (UINT16)HicGetActiveEra();

        if (!network) {
            result->Status = (UINT32)STATUS_NO_SUCH_DEVICE;
            status = STATUS_NO_SUCH_DEVICE;
        } else {
            RtlCopyMemory(result->MacAddress, network->MacAddress,
                          sizeof(result->MacAddress));
            result->Status = 0;
            status = STATUS_SUCCESS;
        }

        Irp->IoStatus.Information = sizeof(*result);
        break;
    }
    case HVLAB_IOCTL_DISK_SPOOF_STATUS: {
        PHVLAB_DISK_SPOOF_STATUS result = (PHVLAB_DISK_SPOOF_STATUS)buffer;

        if (!buffer || outLen < sizeof(HVLAB_DISK_SPOOF_STATUS)) {
            status = STATUS_BUFFER_TOO_SMALL;
            break;
        }

        RtlZeroMemory(result, sizeof(*result));
        result->Size = sizeof(*result);
        result->Version = HVLAB_DISK_SPOOF_STATUS_VERSION;
        result->Era = (UINT32)HicGetActiveEra();

        if (!HicGetActiveProfile()) {
            result->Status = (UINT32)STATUS_NO_SUCH_DEVICE;
            status = STATUS_NO_SUCH_DEVICE;
        } else {
            status = HicGenerateDiskSerial((HIC_HARDWARE_ERA)result->Era,
                                           result->DiskSerial,
                                           RTL_NUMBER_OF(result->DiskSerial));
            result->Status = NT_SUCCESS(status) ? 1 : 0;
        }

        Irp->IoStatus.Information = sizeof(*result);
        break;
    }
    case IOCTL_HV_TACTICAL_INJECT_ANOMALY:
        status = HvTacticalRecord(buffer, inLen, outLen,
                                  &Irp->IoStatus.Information);
        break;
    case IOCTL_HV_TACTICAL_RESET:
        status = HvTacticalReset(buffer, inLen, outLen,
                                 &Irp->IoStatus.Information);
        break;
    case HVLAB_IOCTL_LAUNCH: {
        // Determine request version by input buffer size
        if (buffer == NULL) {
            status = STATUS_INVALID_PARAMETER;
            break;
        }

        // LAUNCH v2 (multi-CPU persistent) — larger input buffer
        if (inLen >= sizeof(HVLAB_PHASEC_LAUNCH_REQUEST_V2)) {
            HVLAB_PHASEC_LAUNCH_REQUEST_V2 request;
            HVLAB_PHASEC_LAUNCH_RESULT_V2 result;

            if (inLen != sizeof(HVLAB_PHASEC_LAUNCH_REQUEST_V2) ||
                outLen < sizeof(HVLAB_PHASEC_LAUNCH_RESULT_V2)) {
                status = STATUS_INVALID_PARAMETER;
                break;
            }

            RtlCopyMemory(&request, buffer, sizeof(request));
            if (request.Version != HVLAB_PHASEC_LAUNCH_VERSION ||
                (request.Mode != HVLAB_PHASEC_MODE_PERSISTENT &&
                 request.Mode != HVLAB_PHASEC_MODE_RESIDENT) ||
                request.ArmToken != HVLAB_PHASEC_ARM_TOKEN_V2 ||
                request.TargetCpuBitmap == 0) {
                status = STATUS_INVALID_PARAMETER;
                break;
            }

            RtlZeroMemory(&result, sizeof(result));
            result.Version = HVLAB_PHASEC_LAUNCH_VERSION;
            result.TargetCpuBitmap = request.TargetCpuBitmap;

            status = HvStartMultiCpu(&request, &result);
            RtlCopyMemory(buffer, &result, sizeof(result));
            Irp->IoStatus.Information = sizeof(result);
            break;
        }

        // LAUNCH v1 (single-CPU probe) — original
        HVLAB_PHASEC_LAUNCH_REQUEST request;
        HVLAB_PHASEC_LAUNCH_RESULT result;

        if (inLen != sizeof(HVLAB_PHASEC_LAUNCH_REQUEST) ||
            outLen < sizeof(HVLAB_PHASEC_LAUNCH_RESULT)) {
            status = STATUS_INVALID_PARAMETER;
            break;
        }

        RtlCopyMemory(&request, buffer, sizeof(request));
        if (request.Version != HVLAB_PHASEC_LAUNCH_VERSION ||
            request.Mode != HVLAB_PHASEC_MODE_PROBE_ONLY ||
            request.ArmToken != HVLAB_PHASEC_ARM_TOKEN) {
            status = STATUS_INVALID_PARAMETER;
            break;
        }

        RtlZeroMemory(&result, sizeof(result));
        status = HvProbeCpu(request.TargetCpu, &result);
        RtlCopyMemory(buffer, &result, sizeof(result));
        Irp->IoStatus.Information = sizeof(result);
        break;
    }
    case HVLAB_IOCTL_TEST_SUPPORT: {
        BOOLEAN supported = FALSE;
        PHV_HAL_OPS hal;

        // This IOCTL is a capability query.  A valid query completes
        // successfully and returns 0/1 in the output; lack of a backend or an
        // unsupported CPU is data, not an IRP transport failure.
        KdPrint(("HvCore Phase C: IOCTL_TEST_SUPPORT received in=0x%08X out=0x%08X\n",
                 inLen, outLen));
        if (buffer == NULL || outLen < sizeof(UINT32)) {
            KdPrint(("HvCore Phase C: TEST_SUPPORT output buffer is too small\n"));
            status = STATUS_BUFFER_TOO_SMALL;
            break;
        }

        KdPrint(("HvCore Phase C: HvHalVendor=%u\n", HvHalVendor()));
        hal = HvHalSelect();
        if (!hal) {
            KdPrint(("HvCore Phase C: HvHalSelect returned NULL\n"));
        } else if (hal->IsSupported == NULL) {
            KdPrint(("HvCore Phase C: selected HAL has NULL IsSupported\n"));
        } else {
            KdPrint(("HvCore Phase C: hal=%p selected, calling IsSupported=%p\n",
                     hal, hal->IsSupported));
            supported = hal->IsSupported();
            KdPrint(("HvCore Phase C: IsSupported returned %u\n", supported));
        }

        *(UINT32*)buffer = supported ? 1 : 0;
        Irp->IoStatus.Information = sizeof(UINT32);
        status = STATUS_SUCCESS;
        break;
    }
    case HVLAB_IOCTL_GET_PROFILE_BUFFER: {
        KdPrint(("HvCore Phase C: IOCTL_GET_PROFILE_BUFFER received in=0x%08X out=0x%08X\\n",
                 inLen, outLen));
        if (buffer == NULL || inLen < sizeof(HVLAB_PROFILE_BUFFER_REQUEST) ||
            outLen < sizeof(HVLAB_PROFILE_BUFFER_RESULT)) {
            KdPrint(("HvCore Phase C: GET_PROFILE_BUFFER buffer too small\\n"));
            status = STATUS_BUFFER_TOO_SMALL;
            break;
        }
        PHVLAB_PROFILE_BUFFER_REQUEST req = (PHVLAB_PROFILE_BUFFER_REQUEST)buffer;
        PHVLAB_PROFILE_BUFFER_RESULT result = (PHVLAB_PROFILE_BUFFER_RESULT)buffer;

        if (req->Version != HVLAB_PROFILE_BUFFER_VERSION) {
            status = STATUS_REVISION_MISMATCH;
            break;
        }
        if (req->CpuIndex >= HV_MAX_CPUS) {
            status = STATUS_INVALID_PARAMETER;
            break;
        }

        PVCPU vcpu = g_Hv.Vcpus[req->CpuIndex];
        if (!vcpu) {
            status = STATUS_NOT_FOUND;
            break;
        }
        PSVM_VCPU p = SVM_PRIV(vcpu);
        if (!p || !p->Profile) {
            status = STATUS_NOT_FOUND;
            break;
        }

        // Copy profile data. PublishedCount is the release-publication point.
        PSVM_PROFILE_BUFFER profile = p->Profile;
        LONG count = profile->PublishedCount;
        if (count > SVM_PROFILE_SAMPLE_LIMIT) count = SVM_PROFILE_SAMPLE_LIMIT;

        RtlZeroMemory(result, sizeof(*result));
        result->Version = HVLAB_PROFILE_BUFFER_VERSION;
        result->CpuIndex = req->CpuIndex;
        result->PublishedCount = (ULONG)count;
        result->Capacity = SVM_PROFILE_SAMPLE_LIMIT;
        for (LONG i = 0; i < count; i++) {
            result->Samples[i].T0 = profile->Samples[i].T0;
            result->Samples[i].T1 = profile->Samples[i].T1;
            result->Samples[i].T2 = profile->Samples[i].T2;
            result->Samples[i].T3 = profile->Samples[i].T3;
        }
        Irp->IoStatus.Information = sizeof(*result);
        status = STATUS_SUCCESS;
        break;
    }
    case IOCTL_HV_PHASEF_CONTROL: {
        HVLAB_PHASEF_REQUEST request;
        HVLAB_PHASEF_REPORT result;

        if (buffer == NULL || inLen != sizeof(request) ||
            outLen < sizeof(result)) {
            status = STATUS_BUFFER_TOO_SMALL;
            break;
        }
        RtlCopyMemory(&request, buffer, sizeof(request));
        status = HvPhaseFControl(&request, &result);
        if (NT_SUCCESS(status)) {
            RtlCopyMemory(buffer, &result, sizeof(result));
            Irp->IoStatus.Information = sizeof(result);
        }
        break;
    }
    case IOCTL_HV_PHASEF_LOG_QUERY: {
        HVLAB_PHASEF_REQUEST request;
        HVLAB_PHASEF_LOG_RESULT result;

        if (buffer == NULL || inLen != sizeof(request) ||
            outLen < sizeof(result)) {
            status = STATUS_BUFFER_TOO_SMALL;
            break;
        }
        RtlCopyMemory(&request, buffer, sizeof(request));
        if (request.Version != HVLAB_PHASEF_VERSION ||
            request.Size != sizeof(request) ||
            request.Operation != HVLAB_PHASEF_OPERATION_QUERY ||
            request.Flags != 0 || request.Profile != 0 ||
            request.LogLevel != 0 || request.AnomalyWindowUs != 0 ||
            request.RepeatThreshold != 0 || request.RateThreshold != 0 ||
            request.Reserved[0] != 0 || request.Reserved[1] != 0) {
            status = STATUS_INVALID_PARAMETER;
            break;
        }
        status = SvmPhaseFQueryLog(&request, &result);
        if (NT_SUCCESS(status)) {
            RtlCopyMemory(buffer, &result, sizeof(result));
            Irp->IoStatus.Information = sizeof(result);
        }
        break;
    }
    case IOCTL_HV_TPM_TELEMETRY:
    case IOCTL_HV_TPM_RESET:
    case IOCTL_HV_TPM_VALIDATE: {
        HVLAB_TPM_REQUEST request;
        __declspec(align(64)) HVLAB_TPM_TELEMETRY result;
        UINT32 expectedOperation;
        ULONG index;

        if (buffer == NULL || inLen != sizeof(request) ||
            outLen < sizeof(result)) {
            status = STATUS_BUFFER_TOO_SMALL;
            break;
        }
        RtlCopyMemory(&request, buffer, sizeof(request));
        expectedOperation = code == IOCTL_HV_TPM_TELEMETRY
            ? HVLAB_TPM_OPERATION_QUERY
            : (code == IOCTL_HV_TPM_RESET
                ? HVLAB_TPM_OPERATION_RESET
                : HVLAB_TPM_OPERATION_VALIDATE);
        if (request.Version != HVLAB_TPM_TELEMETRY_VERSION ||
            request.Size != sizeof(request) ||
            request.Operation != expectedOperation ||
            (request.Flags & ~HVLAB_TPM_REQUEST_ARM_VALIDATION) != 0 ||
            (code != IOCTL_HV_TPM_RESET && request.Flags != 0)) {
            status = STATUS_INVALID_PARAMETER;
            break;
        }
        for (index = 0; index < RTL_NUMBER_OF(request.Reserved); ++index) {
            if (request.Reserved[index] != 0) {
                status = STATUS_INVALID_PARAMETER;
                break;
            }
        }
        if (!NT_SUCCESS(status) && status != STATUS_INVALID_DEVICE_REQUEST)
            break;

        RtlZeroMemory(&result, sizeof(result));
        if (code == IOCTL_HV_TPM_RESET) {
            status = HvTpmReset(
                (request.Flags & HVLAB_TPM_REQUEST_ARM_VALIDATION) != 0);
            if (!NT_SUCCESS(status))
                break;
            HvTpmSnapshot(&result, FALSE);
        } else {
            HvTpmSnapshot(&result, code == IOCTL_HV_TPM_VALIDATE);
            status = STATUS_SUCCESS;
        }
        RtlCopyMemory(buffer, &result, sizeof(result));
        Irp->IoStatus.Information = sizeof(result);
        break;
    }
    case IOCTL_HV_PHASEG_PERFORMANCE: {
        HVLAB_PHASEG_REQUEST request;
        HVLAB_PHASEG_RESULT result;

        if (buffer == NULL || inLen != sizeof(request) ||
            outLen < sizeof(result)) {
            status = STATUS_BUFFER_TOO_SMALL;
            break;
        }
        RtlCopyMemory(&request, buffer, sizeof(request));
        status = HvPhaseGControl(&request, &result);
        if (NT_SUCCESS(status)) {
            RtlCopyMemory(buffer, &result, sizeof(result));
            Irp->IoStatus.Information = sizeof(result);
        }
        break;
    }
    case IOCTL_HV_NPT_QUERY:
    case IOCTL_HV_NPT_RESET:
    case IOCTL_HV_NPT_VALIDATE: {
        __declspec(align(64)) HVLAB_NPT_REQUEST request;
        __declspec(align(64)) HVLAB_NPT_RESULT result;
        UINT32 expectedOperation;
        NTSTATUS operationStatus = STATUS_SUCCESS;

        if (buffer == NULL || inLen != sizeof(request) ||
            outLen < sizeof(result)) {
            status = STATUS_BUFFER_TOO_SMALL;
            break;
        }

        RtlCopyMemory(&request, buffer, sizeof(request));
        expectedOperation = code == IOCTL_HV_NPT_QUERY
            ? HVLAB_NPT_OPERATION_QUERY
            : (code == IOCTL_HV_NPT_RESET
                ? HVLAB_NPT_OPERATION_RESET
                : HVLAB_NPT_OPERATION_VALIDATE);
        if (request.Version != HVLAB_NPT_VERSION ||
            request.Size != sizeof(request) ||
            request.Operation != expectedOperation) {
            status = STATUS_INVALID_PARAMETER;
            break;
        }
        if ((code == IOCTL_HV_NPT_RESET &&
             (request.Flags & ~HVLAB_NPT_REQUEST_FLAG_ARM_NPF) != 0U) ||
            (code != IOCTL_HV_NPT_RESET && request.Flags != 0U)) {
            status = STATUS_INVALID_PARAMETER;
            break;
        }

        if (code == IOCTL_HV_NPT_RESET) {
            operationStatus = HvNptReset(
                (request.Flags & HVLAB_NPT_REQUEST_FLAG_ARM_NPF) != 0U);
        }
        HvNptSnapshot(&result, code == IOCTL_HV_NPT_VALIDATE);
        if (!NT_SUCCESS(operationStatus))
            result.Status = (INT32)operationStatus;
        RtlCopyMemory(buffer, &result, sizeof(result));
        Irp->IoStatus.Information = sizeof(result);
        status = STATUS_SUCCESS;
        break;
    }
    case IOCTL_HV_SECURE_BOOT_STATUS:
    case IOCTL_HV_SECURE_BOOT_VERIFY:
    case IOCTL_HV_FIRMWARE_PCR_QUERY: {
        __declspec(align(64)) HVLAB_SECURE_BOOT_REQUEST request;
        UINT32 expectedOperation;
        ULONG index;
        BOOLEAN requestValid = TRUE;

        if (buffer == NULL || inLen != sizeof(request)) {
            status = STATUS_BUFFER_TOO_SMALL;
            break;
        }
        if ((code == IOCTL_HV_FIRMWARE_PCR_QUERY &&
             outLen < sizeof(HVLAB_FIRMWARE_PCR_STATE)) ||
            (code != IOCTL_HV_FIRMWARE_PCR_QUERY &&
             outLen < sizeof(HVLAB_SECURE_BOOT_STATUS))) {
            status = STATUS_BUFFER_TOO_SMALL;
            break;
        }
        RtlCopyMemory(&request, buffer, sizeof(request));
        expectedOperation = code == IOCTL_HV_SECURE_BOOT_STATUS
            ? HVLAB_SECURE_BOOT_OPERATION_STATUS
            : (code == IOCTL_HV_SECURE_BOOT_VERIFY
                ? HVLAB_SECURE_BOOT_OPERATION_VERIFY
                : HVLAB_SECURE_BOOT_OPERATION_PCR_QUERY);
        if (request.Version != HVLAB_SECURE_BOOT_VERSION ||
            request.Size != sizeof(request) ||
            request.Operation != expectedOperation || request.Flags != 0) {
            status = STATUS_INVALID_PARAMETER;
            break;
        }
        for (index = 0; index < RTL_NUMBER_OF(request.Reserved); ++index) {
            if (request.Reserved[index] != 0) {
                requestValid = FALSE;
                break;
            }
        }
        if (!requestValid) {
            status = STATUS_INVALID_PARAMETER;
            break;
        }

        if (code == IOCTL_HV_FIRMWARE_PCR_QUERY) {
            __declspec(align(64)) HVLAB_FIRMWARE_PCR_STATE result;
            status = HvFirmwarePcrSynchronize(FALSE, &result);
            if (NT_SUCCESS(status)) {
                RtlCopyMemory(buffer, &result, sizeof(result));
                Irp->IoStatus.Information = sizeof(result);
            }
        } else {
            __declspec(align(64)) HVLAB_SECURE_BOOT_STATUS result;
            KIRQL oldIrql;

            if (code == IOCTL_HV_SECURE_BOOT_VERIFY) {
                status = HvHalSecureBootRefresh(&result);
            } else {
                HvPhaseGAcquireLock(&g_ResourceLocks.SecureBoot,
                                    HVLAB_PHASEG_LOCK_SECURE_BOOT, &oldIrql);
                HvHalSecureBootQueryStatus(&result);
                HvPhaseGReleaseLock(&g_ResourceLocks.SecureBoot,
                                    HVLAB_PHASEG_LOCK_SECURE_BOOT, oldIrql);
                status = STATUS_SUCCESS;
            }
            if (NT_SUCCESS(status)) {
                result.TscFrequencyHz = g_Hv.TscFrequencyHz;
                RtlCopyMemory(buffer, &result, sizeof(result));
                Irp->IoStatus.Information = sizeof(result);
            }
        }
        break;
    }
    case IOCTL_HV_AUDIT_REPORT: {
        PHVLAB_AUDIT_REPORT result;

        if (buffer == NULL || inLen != 0 || outLen < sizeof(*result)) {
            status = STATUS_BUFFER_TOO_SMALL;
            break;
        }
        result = (PHVLAB_AUDIT_REPORT)buffer;
        HvAuditBuildReport(result);
        Irp->IoStatus.Information = sizeof(*result);
        status = STATUS_SUCCESS;
        break;
    }
    case IOCTL_HV_MEMORY_MAP: {
        PHVLAB_MEMORY_MAP_REPORT result;
        UINT64 generation;
        KIRQL oldIrql;

        if (buffer == NULL || inLen != 0 || outLen < sizeof(*result)) {
            status = STATUS_BUFFER_TOO_SMALL;
            break;
        }
        result = (PHVLAB_MEMORY_MAP_REPORT)buffer;
        HvPhaseGAcquireLock(&g_ResourceLocks.Audit,
                            HVLAB_PHASEG_LOCK_AUDIT, &oldIrql);
        generation = (UINT64)InterlockedIncrement64(&g_AuditGeneration);
        HvAuditBuildMemoryMap(result, generation);
        HvPhaseGReleaseLock(&g_ResourceLocks.Audit,
                            HVLAB_PHASEG_LOCK_AUDIT, oldIrql);
        Irp->IoStatus.Information = sizeof(*result);
        status = STATUS_SUCCESS;
        break;
    }
    case IOCTL_HV_LATENCY_HISTOGRAM: {
        PHVLAB_LATENCY_HISTOGRAM_REPORT result;
        UINT64 generation;
        KIRQL oldIrql;

        if (buffer == NULL || inLen != 0 || outLen < sizeof(*result)) {
            status = STATUS_BUFFER_TOO_SMALL;
            break;
        }
        result = (PHVLAB_LATENCY_HISTOGRAM_REPORT)buffer;
        HvPhaseGAcquireLock(&g_ResourceLocks.Audit,
                            HVLAB_PHASEG_LOCK_AUDIT, &oldIrql);
        generation = (UINT64)InterlockedIncrement64(&g_AuditGeneration);
        HvAuditBuildLatencyReport(result, generation);
        HvPhaseGReleaseLock(&g_ResourceLocks.Audit,
                            HVLAB_PHASEG_LOCK_AUDIT, oldIrql);
        Irp->IoStatus.Information = sizeof(*result);
        status = STATUS_SUCCESS;
        break;
    }
    case IOCTL_HV_STATE_SAVE:
    case IOCTL_HV_STATE_LOAD:
    case IOCTL_HV_STATE_VERIFY: {
        __declspec(align(64)) HVLAB_STATE_REQUEST request;
        __declspec(align(64)) HVLAB_STATE_RESULT result;
        UINT32 expectedOperation;

        if (buffer == NULL || inLen != sizeof(request) ||
            outLen < sizeof(result)) {
            status = STATUS_BUFFER_TOO_SMALL;
            break;
        }
        RtlCopyMemory(&request, buffer, sizeof(request));
        expectedOperation = code == IOCTL_HV_STATE_SAVE
            ? HVLAB_STATE_OPERATION_SAVE
            : (code == IOCTL_HV_STATE_LOAD
                ? HVLAB_STATE_OPERATION_LOAD
                : HVLAB_STATE_OPERATION_VERIFY);
        if (request.Operation != expectedOperation) {
            status = STATUS_INVALID_PARAMETER;
            break;
        }
        status = HvStateControl(&request, &result);
        if (NT_SUCCESS(status)) {
            RtlCopyMemory(buffer, &result, sizeof(result));
            Irp->IoStatus.Information = sizeof(result);
        }
        break;
    }
    case HVLAB_IOCTL_PCI_CFG: {
        HVLAB_PCI_CFG_REQUEST request;
        HVLAB_PCI_CFG_RESULT result = {0};
        if (!buffer || inLen != sizeof(request) || outLen != sizeof(result)) {
            status = STATUS_INVALID_PARAMETER;
            break;
        }
        RtlCopyMemory(&request, buffer, sizeof(request));
        if (request.Bus > 0xFF || request.Device > 31 || request.Function > 7 ||
            request.Offset > 0xFF || (request.Offset & (request.Width - 1)) != 0 ||
            (request.Width != 1 && request.Width != 2 && request.Width != 4)) {
            result.Status = 1;
        } else {
            UINT32 address = 0x80000000u
                           | ((request.Bus & 0xFFu) << 16)
                           | ((request.Device & 0x1Fu) << 11)
                           | ((request.Function & 0x07u) << 8)
                           | (request.Offset & 0xFCu);
            __outdword(0xCF8u, address);
            _mm_mfence();
            if (request.Write) {
                switch (request.Width) {
                case 1: __outbyte(0xCFCu + (request.Offset & 3), (UCHAR)request.WriteValue); break;
                case 2: __outword(0xCFCu + (request.Offset & 2), (USHORT)request.WriteValue); break;
                case 4: __outdword(0xCFCu, request.WriteValue); break;
                }
                result.Value = request.WriteValue;
            } else {
                switch (request.Width) {
                case 1: result.Value = __inbyte(0xCFCu + (request.Offset & 3)); break;
                case 2: result.Value = __inword(0xCFCu + (request.Offset & 2)); break;
                case 4: result.Value = __indword(0xCFCu); break;
                }
            }
            result.Status = 0;
        }
        RtlCopyMemory(buffer, &result, sizeof(result));
        Irp->IoStatus.Information = sizeof(result);
        status = STATUS_SUCCESS;
        break;
    }
    case HVLAB_IOCTL_PCI_SPOOF_STATUS: {
        HVLAB_PCI_SPOOF_STATUS out = {0};
        if (!buffer || outLen < sizeof(out)) {
            status = STATUS_BUFFER_TOO_SMALL;
            break;
        }
        out.Version = 1;
        out.Size = sizeof(out);
#if defined(PCI_SPOOF_ENABLE)
        {
            HIC_PCI_SPOOF_STATUS st;
            HicPciSpoofQueryStatus(&st);
            out.Enabled = st.Enabled ? 1 : 0;
            out.TargetBus = st.TargetBus;
            out.TargetDevice = st.TargetDevice;
            out.TargetFunction = st.TargetFunction;
            out.RealVendorId = st.RealVendorId;
            out.RealDeviceId = st.RealDeviceId;
            out.SpoofVendorId = st.SpoofVendorId;
            out.SpoofDeviceId = st.SpoofDeviceId;
            out.ProfileVendorId = st.ProfileVendorId;
            out.ProfileDeviceId = st.ProfileDeviceId;
            out.ScanResult = st.ScanResult;
            out.InterceptCount = st.InterceptCount;
            out.SpoofReadCount = st.SpoofReadCount;
            out.SpoofWriteCount = st.SpoofWriteCount;
            out.SyncCount = st.SyncCount;
            out.InitCount = st.InitCount;
            out.ConfigSpaceValid = st.ConfigSpaceValid;
            out.ProfileEra = st.ProfileEra;
            out.EcamBase = st.EcamBase;
            out.EcamGpa = st.EcamGpa;
            out.EcamShadowActive = st.EcamShadowActive;
        }
#else
        out.Enabled = 0;
#endif
        RtlCopyMemory(buffer, &out, sizeof(out));
        Irp->IoStatus.Information = sizeof(out);
        status = STATUS_SUCCESS;
        break;
    }
    case HVLAB_IOCTL_PCI_ECAM_READ: {
        HVLAB_PCI_ECAM_READ_RESULT out = {0};
        if (!buffer || outLen < sizeof(out)) {
            status = STATUS_BUFFER_TOO_SMALL;
            break;
        }
        out.Version = 1;
        out.Size = sizeof(out);
#if defined(PCI_SPOOF_ENABLE)
        {
            HIC_PCI_ECAM_READ_REQUEST req = {0};
            HIC_PCI_ECAM_READ_RESULT kr = {0};
            RtlCopyMemory(&req, buffer, sizeof(req));
            kr.Status = HicPciSpoofEcamRead(&req, &kr);
            out.Status = kr.Status;
            out.Value = kr.Value;
            out.Valid = kr.Valid;
            out.EcamBase = kr.EcamBase;
            out.EcamGpa = kr.EcamGpa;
        }
#else
        out.Status = STATUS_NOT_SUPPORTED;
#endif
        RtlCopyMemory(buffer, &out, sizeof(out));
        Irp->IoStatus.Information = sizeof(out);
        status = STATUS_SUCCESS;
        break;
    }

    case HVLAB_IOCTL_PROBE_DUMP: {
#if defined(NESTED_PROBE_ENABLE)
        status = SvmProbeDumpIoctl(buffer, inLen, outLen, &Irp->IoStatus.Information);
#else
        status = STATUS_NOT_SUPPORTED;
#endif
        break;
    }
    case HVLAB_IOCTL_PROBE_READPHYS: {
#if defined(NESTED_PROBE_ENABLE)
        status = SvmProbeReadPhysIoctl(buffer, inLen, outLen, &Irp->IoStatus.Information);
#else
        status = STATUS_NOT_SUPPORTED;
#endif
        break;
    }

    default:
        KdPrint(("HvCore Phase C: Unknown IOCTL=0x%08X, expected: STATUS=0x%08X, CPUID=0x%08X, LAUNCH=0x%08X, TEST=0x%08X\\n",
                 code, HVLAB_IOCTL_STATUS, HVLAB_IOCTL_CPUID, HVLAB_IOCTL_LAUNCH, HVLAB_IOCTL_TEST_SUPPORT));
        status = STATUS_INVALID_DEVICE_REQUEST;
        break;
    }

    Irp->IoStatus.Status = status;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return status;
}

static VOID HvWrapperLog(const char* msg)
{
    UNICODE_STRING path = RTL_CONSTANT_STRING(L"\\??\\C:\\Windows\\Temp\\wrapper.log");
    OBJECT_ATTRIBUTES oa;
    IO_STATUS_BLOCK iosb;
    HANDLE hFile;
    SIZE_T len = strlen(msg);
    LARGE_INTEGER offset;
    offset.QuadPart = -1; // FILE_WRITE_TO_END_OF_FILE
    InitializeObjectAttributes(&oa, &path, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    if (NT_SUCCESS(ZwCreateFile(&hFile, FILE_APPEND_DATA | SYNCHRONIZE, &oa, &iosb,
                                 NULL, FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ,
                                 FILE_OPEN_IF, FILE_NON_DIRECTORY_FILE, NULL, 0))) {
        ZwWriteFile(hFile, NULL, NULL, NULL, &iosb, (PVOID)msg, (ULONG)len, &offset, NULL);
        ZwClose(hFile);
    }
}

static VOID HvWrapperLog2(const char* msg, NTSTATUS status)
{
    UNICODE_STRING path = RTL_CONSTANT_STRING(L"\\??\\C:\\Windows\\Temp\\wrapper.log");
    OBJECT_ATTRIBUTES oa;
    IO_STATUS_BLOCK iosb;
    HANDLE hFile;
    char line[256];
    SIZE_T len;
    LARGE_INTEGER offset;
    offset.QuadPart = -1;
    if (!NT_SUCCESS(RtlStringCbPrintfA(line, sizeof(line), "%s 0x%08X\n", msg, status)) ||
        !NT_SUCCESS(RtlStringCbLengthA(line, sizeof(line), &len)))
        return;
    InitializeObjectAttributes(&oa, &path, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    if (NT_SUCCESS(ZwCreateFile(&hFile, FILE_APPEND_DATA | SYNCHRONIZE, &oa, &iosb,
                                 NULL, FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ,
                                 FILE_OPEN_IF, FILE_NON_DIRECTORY_FILE, NULL, 0))) {
        ZwWriteFile(hFile, NULL, NULL, NULL, &iosb, (PVOID)line, (ULONG)len, &offset, NULL);
        ZwClose(hFile);
    }
}

// Stealth entry for manual mapping (kdmapper/KDU).  The temporary DRIVER_OBJECT
// supplied by the loader is destroyed after DriverEntry returns, so creating a
// device object here is useless (it is torn down with the driver object).  The
// hypervisor and the image-load notify routine persist because they live in the
// manually mapped image and in global kernel lists, respectively.
static VOID HvStealthImageNotify(
    _In_opt_ PUNICODE_STRING FullImageName,
    _In_ HANDLE ProcessId,
    _In_ PIMAGE_INFO ImageInfo)
{
    UNREFERENCED_PARAMETER(ProcessId);

    if (!FullImageName || !FullImageName->Buffer || !ImageInfo)
        return;

    // Trigger on vgk.sys being mapped.  The notify fires before the driver's
    // entry point runs, so we can strip its callbacks before Vanguard starts.
    if (FullImageName->Length < 14 * sizeof(WCHAR))
        return;

    PCWSTR tail = FullImageName->Buffer +
                  (FullImageName->Length / sizeof(WCHAR)) - 7;
    if (tail < FullImageName->Buffer)
        return;

    // case-insensitive compare for "vgk.sys" (Unicode lower/upper)
    if ((tail[0] == L'v' || tail[0] == L'V') &&
        (tail[1] == L'g' || tail[1] == L'G') &&
        (tail[2] == L'k' || tail[2] == L'K') &&
        tail[3] == L'.' &&
        (tail[4] == L's' || tail[4] == L'S') &&
        (tail[5] == L'y' || tail[5] == L'Y') &&
        (tail[6] == L's' || tail[6] == L'S'))
    {
        KdPrint(("HvCore Stealth: vgk.sys load detected, auto-neutralizing\n"));
#if defined(MO_VANGUARD_ENABLE)
        MoKillerAutoNeutralize(FullImageName, ProcessId, ImageInfo);
#endif
    }
}

static NTSTATUS HvStealthInitialize(VOID)
{
    NTSTATUS status;

    HvWrapperLog("HvStealthInitialize enter\n");

    status = HvHalStart();
    if (!NT_SUCCESS(status)) {
        HvWrapperLog2("HvStealthInitialize HvHalStart failed", status);
        return status;
    }

#if defined(MO_VANGUARD_ENABLE)
    // Stealth/kdmapper path: sem device object proprio -> work item do
    // auto-neutralize fica indisponivel (schedule loga e nao agenda).
    status = MoKillerInitialize(NULL);
    if (!NT_SUCCESS(status)) {
        HvWrapperLog2("HvStealthInitialize MoKillerInitialize failed", status);
        HvHalStop();
        return status;
    }

    // Canal de controle: hook de IRP_MJ_DEVICE_CONTROL em \Device\Null
    // (nao ha device proprio no caminho mapeado). Nao-fatal: hv e neutralize
    // continuam funcionais sem o canal.
    status = MoStealthChannelInstall();
    if (!NT_SUCCESS(status)) {
        HvWrapperLog2("HvStealthInitialize MoStealthChannelInstall failed", status);
    } else {
        HvWrapperLog("HvStealthInitialize stealth channel ok\n");
    }
#endif

#if defined(NESTED_PROBE_ENABLE)
    // Sonda de observacao nested: init no caminho mapeado tambem (sem work
    // item — drain exclusivo por IOCTL HVLAB_IOCTL_PROBE_DUMP).
    SvmProbeInit();
    HvWrapperLog("HvStealthInitialize probe init ok\n");
#endif

    // PG-SAFE (SB-on, 2026-10-23): PatchGuard vigia os arrays de notify
    // routines — callback apontando para imagem NAO-listada (mapeada via
    // KDU) e' flagrado como 0x109 Arg4=0x18 (kernel notification callout
    // modification), observado em bancada ~25min apos o map. No caminho
    // mapeado o notify NAO e' registrado por default; a observacao de carga
    // do vgk fica a cargo de poll/timer (MoKiller ja degrada sem workitem
    // no mapeado mesmo). Gate de diagnostico: Parameters!StealthImageNotify
    // (DWORD) = 1 religa (bench apenas — vai derrubar via PG em minutos).
    {
        ULONG notifyGate = 0;
        RTL_QUERY_REGISTRY_TABLE gateTable[2];
        RtlZeroMemory(gateTable, sizeof(gateTable));
        gateTable[0].Flags = RTL_QUERY_REGISTRY_DIRECT;
        gateTable[0].Name = L"StealthImageNotify";
        gateTable[0].EntryContext = &notifyGate;
        gateTable[0].DefaultType = REG_DWORD;
        gateTable[0].DefaultData = &notifyGate;
        gateTable[0].DefaultLength = sizeof(notifyGate);
        (VOID)RtlQueryRegistryValues(RTL_REGISTRY_ABSOLUTE,
            L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Services\\HvCoreR15\\Parameters",
            gateTable, NULL, NULL);

        if (notifyGate != 0) {
            status = PsSetLoadImageNotifyRoutine(HvStealthImageNotify);
            if (!NT_SUCCESS(status)) {
                HvWrapperLog2("HvStealthInitialize PsSetLoadImageNotifyRoutine failed", status);
#if defined(MO_VANGUARD_ENABLE)
                MoKillerCleanup();
#endif
                HvHalStop();
                return status;
            }
        } else {
            HvWrapperLog("HvStealthInitialize image-notify SKIPPED (PG-safe default)\n");
        }
    }

    // Neutralize Vanguard if it is already loaded (SYSTEM_START) before the
    // image-load notify routine fires for subsequent loads.
#if defined(MO_VANGUARD_ENABLE)
    MoKillerAutoNeutralize(NULL, NULL, NULL);
#endif

    InterlockedExchange(&g_BootInitialized, 1);
    HvWrapperLog("HvStealthInitialize complete\n");
    return STATUS_SUCCESS;
}

// Wrapper entry point: if manually mapped (kdmapper/KDU), DriverObject is invalid.
// Use the stealth path that does not rely on a surviving DRIVER_OBJECT.
NTSTATUS DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    NTSTATUS status;

    HvWrapperLog("DriverEntry enter\n");

    // Heuristic: a valid SCM-loaded driver object has Type == IO_TYPE_DRIVER and Size set.
    if (DriverObject != NULL &&
        DriverObject->Type == IO_TYPE_DRIVER &&
        DriverObject->Size == sizeof(DRIVER_OBJECT))
    {
        status = HvCoreDriverEntry(DriverObject, RegistryPath);
        HvWrapperLog("DriverEntry SCM exit\n");
        return status;
    }

    status = HvStealthInitialize();
    HvWrapperLog2("DriverEntry mapped exit status=", status);
    return status;
}
