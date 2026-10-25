// ============================================================================
// svm_phaseC.c — SVM backend for Phase C (minimal, SafeLab-only).
// Uses existing HAL interface + svm_arch.asm + npt.c via runtime API.
// Uses types from hv_svm.h (SVM_VCPU, PSVM_VMCB, etc.)
// ============================================================================
#include <ntifs.h>
#include <intrin.h>
#if defined(NESTED_PROBE_ENABLE)
#include <ntstrsafe.h>
#endif
#include "hardware/hv_hal.h"
#include "hv_svm.h"
#include "abi/hvlab_ioctl.h"
#include "svm/svm_runtime_api.h"
#include "npt/npt_runtime_api.h"
#include "ept.h"

#if defined(NPT_SHADOW_ENABLE)
#include "svm/npt_shadow.h"
#endif

#if defined(PCI_SPOOF_ENABLE)
#include "pci_spoof.h"
#endif

#define HV_TAG_VMCB  'BMSH'
#define HV_TAG_HSAVE 'SMSH'
#define HV_TAG_SVM   'CVSH'
#define HV_TAG_PROFILE 'PVSH'

#define SVM_EFER_NXE              (1ULL << 11)
#define SVM_MSR_STAR              0xC0000081UL
#define SVM_MSR_LSTAR             0xC0000082UL
#define SVM_MSR_CSTAR             0xC0000083UL
#define SVM_MSR_SFMASK            0xC0000084UL
#define SVM_MSR_KERNEL_GS_BASE    0xC0000102UL
#define SVM_MSR_SYSENTER_CS       0x00000174UL
#define SVM_MSR_SYSENTER_ESP      0x00000175UL
#define SVM_MSR_SYSENTER_EIP      0x00000176UL

static volatile LONG64 g_PhaseDMsrReadCount;
static volatile LONG64 g_PhaseDMsrWriteCount;
static volatile LONG64 g_PhaseDTscWriteCount;
static volatile LONG64 g_PhaseDVcpuPrepareCount;
static volatile LONG64 g_PhaseDLastVmcbTscOffset;
static volatile LONG64 g_PhaseDLastShadowEfer;
static volatile LONG64 g_PhaseDLastShadowApicBase;
static volatile LONG64 g_PhaseDLastShadowVmCr;
static volatile LONG g_PhaseDInterceptMask;
static volatile LONG g_PhaseDValidationMask;
static volatile LONG g_PhaseDActiveCpuCount;
static volatile LONG g_PhaseDSampleCount;
static UINT64 g_PhaseDProgramCycles[HVLAB_MSR_TSC_MAX_SAMPLES];

#define SVM_PHASEG_COUNTER_VERSION 1U

#pragma warning(push)
#pragma warning(disable:4324)
#pragma pack(push, 1)
typedef __declspec(align(64)) struct _SVM_PHASEG_PATH_COUNTERS {
    UINT32 Version;
    UINT32 Size;
    UINT32 Path;
    UINT32 Flags;
    volatile LONG64 SampleCount;
    volatile LONG64 MinimumCycles;
    volatile LONG64 MaximumCycles;
    volatile LONG64 TotalCycles;
    volatile LONG64 Buckets[HVLAB_PHASEG_BUCKET_COUNT];
    UINT8 CacheLinePadding[80];
} SVM_PHASEG_PATH_COUNTERS, *PSVM_PHASEG_PATH_COUNTERS;
#pragma pack(pop)
#pragma warning(pop)

C_ASSERT(sizeof(SVM_PHASEG_PATH_COUNTERS) == 384);
C_ASSERT(__alignof(SVM_PHASEG_PATH_COUNTERS) == 64);
C_ASSERT(sizeof(HVLAB_SECURE_BOOT_STATUS) == HVLAB_SECURE_BOOT_STATUS_SIZE);
C_ASSERT(sizeof(HVLAB_FIRMWARE_PCR_STATE) == HVLAB_FIRMWARE_PCR_STATE_SIZE);
C_ASSERT(__alignof(HVLAB_SECURE_BOOT_STATUS) == 64);
C_ASSERT(__alignof(HVLAB_FIRMWARE_PCR_STATE) == 64);

__declspec(align(64)) static SVM_PHASEG_PATH_COUNTERS
    g_PhaseGPathCounters[HVLAB_PHASEG_PATH_COUNT];
__declspec(align(64)) static volatile LONG64 g_PhaseGSequence;

static const UINT64 g_PhaseGBucketUpperBounds[HVLAB_PHASEG_BUCKET_COUNT] = {
    32ULL, 40ULL, 48ULL, 56ULL, 64ULL, 72ULL, 80ULL, 96ULL,
    112ULL, 128ULL, 160ULL, 192ULL, 256ULL, 384ULL, 512ULL, 768ULL,
    1024ULL, 1536ULL, 2048ULL, 3072ULL, 4096ULL, 8192ULL, 16384ULL,
    32768ULL, 65536ULL, 98304ULL, 131072ULL, 163840ULL, 196608ULL,
    262144ULL, 393216ULL, ~0ULL
};

static __forceinline UINT64 SvmPhaseGReadTsc(VOID)
{
    _mm_lfence();
    return __rdtsc();
}
static __declspec(noinline) VOID SvmPhaseGRecordPath(
    _In_ ULONG path,
    _In_ UINT64 cycles);

// SVM_DTR is local to svm.c - duplicate here for Phase C
#pragma pack(push, 1)
typedef struct _SVM_DTR {
    UINT16 Limit;
    UINT64 Base;
} SVM_DTR;
#pragma pack(pop)

// Assembly entry points (svm_arch.asm)
BOOLEAN SvmAsmLaunchGuest(PVCPU vcpu);
BOOLEAN SvmAsmEject(PVCPU vcpu);
VOID SvmAsmProbeGuest(VOID);
ULONG HvSvmDispatchExitFast(PGUEST_REGS regs, PVCPU vcpu);
ULONG HvSvmDispatchExitFailure(PGUEST_REGS regs, PVCPU vcpu);
UINT64 SvmPrepareLaunch(PVCPU vcpu, UINT64 guestRsp, UINT64 guestRip);
BOOLEAN SvmPrepareNativeReturn(PVCPU vcpu);
__declspec(noreturn) VOID SvmRestorePanic(PVCPU vcpu, UINT64 hostRflags);
BOOLEAN SvmShadowHandleNpf(PVCPU vcpu, UINT64 gpa, UINT64 errCode);
static VOID SvmNptDisarmSlot(ULONG cpuIndex);
static VOID SvmNptDisarmTpmSlot(ULONG cpuIndex);
static VOID SvmWatchDisarmSlot(ULONG cpuIndex);

// R3 write-watch publicos (driver_phaseC.c ioctls). Arm so em PASSIVE.
NTSTATUS SvmWatchArm(UINT64 gpa, ULONG flags, PULONG cpuSlotsArmed);
VOID SvmWatchDisarmAll(VOID);
VOID SvmWatchQuery(PHVLAB_WATCH_SNAPSHOT snap);
NTSTATUS SvmWatchResolve(
    UINT32 processId,
    UINT64 va,
    PHVLAB_WATCH_RESOLVE_RESULT result);

// HAL NPT page manager.  Runtime NPF handling only restores entries that were
// prepared during vCPU allocation and performs no memory allocation.
PEPT_STATE HvHalNptCreate(VOID);
VOID HvHalNptDestroy(PEPT_STATE publicState);
BOOLEAN HvHalNptPrepareValidationPage(
    PEPT_STATE publicState,
    UINT64 gpa,
    volatile LONG64** pteOut,
    UINT64* entryOut);
BOOLEAN HvHalTpmMonitoringEnabled(VOID);
UINT64 HvHalTpmControlAreaPa(VOID);
UINT32 HvHalTpmProbeRead(VOID);
BOOLEAN HvHalTpmClassifyCrbAccess(UINT64 gpa, PUINT32 registerId);
VOID HvHalTpmObserveCrbAccess(
    UINT64 gpa,
    BOOLEAN write,
    UINT32 cpuIndex,
    UINT64 timestamp);
VOID HvSha256Buffer(
    _In_reads_bytes_(length) const UINT8* input,
    _In_ ULONG length,
    _Out_writes_(HVLAB_AUDIT_INTEGRITY_HASH_SIZE) UINT8* digest);

#define SVM_NPF_SAMPLE_COUNT 256UL
#define SVM_NPF_WRITE        (1ULL << 1)
#define SVM_NPF_EXECUTE      (1ULL << 4)
#define SVM_NPT_PRESENT      (1ULL << 0)

typedef struct _SVM_NPT_VALIDATION_SLOT {
    PVOID volatile Pte;
    volatile LONG64 Entry;
    volatile LONG64 Gpa;
    volatile LONG Armed;
} SVM_NPT_VALIDATION_SLOT, *PSVM_NPT_VALIDATION_SLOT;

static SVM_NPT_VALIDATION_SLOT g_NptValidation[HV_MAX_CPUS];
static SVM_NPT_VALIDATION_SLOT g_TpmMonitoring[HV_MAX_CPUS];
__declspec(align(64)) static volatile LONG g_TpmValidationMode;

// ---------------------------------------------------------------------------
// R3 NPT write-watch: um GPA por vez, armado em TODOS os NPTs per-vCPU. Slot
// per-CPU espelha g_NptValidation: Pte/Entry/Gpa/Armed + Rearm (TF/#DB
// pendente neste vCPU). Ring circular estatico; sem alloc/lock no exit path.
// ---------------------------------------------------------------------------
#define SVM_NPT_RW              (1ULL << 1)
#define SVM_WATCH_RING_CAPACITY HVLAB_WATCH_RING_CAPACITY

typedef struct _SVM_NPT_WATCH_SLOT {
    PVOID volatile    Pte;
    volatile LONG64   Entry;
    volatile LONG64   Gpa;
    volatile LONG     Armed;
    volatile LONG     Rearm;   // re-arm via TF/#DB pendente neste vCPU
} SVM_NPT_WATCH_SLOT, *PSVM_NPT_WATCH_SLOT;

static SVM_NPT_WATCH_SLOT g_WatchSlots[HV_MAX_CPUS];
static HVLAB_WATCH_ENTRY g_WatchRing[SVM_WATCH_RING_CAPACITY];
static volatile LONG64 g_WatchRingWriteIndex;
static volatile LONG64 g_WatchRingTotal;
static volatile LONG   g_WatchRingOverflow;
static volatile LONG64 g_WatchHitCount;
static volatile LONG64 g_WatchRearmCount;
static volatile LONG64 g_WatchDbgDbDropped;  // FIX-R3f: #DB dropados (TF=0+armado)
static volatile LONG64 g_WatchArmedGpa;   // 0 = desarmado
static volatile LONG   g_WatchFreezeOnHit; // HVLAB_WATCH_FLAG_FREEZE_ON_HIT armado
static volatile LONG64 g_NpfInterceptCount;
static volatile LONG64 g_NpfResumeCount;
static volatile LONG64 g_NpfFailureCount;
static volatile LONG64 g_NpfReadCount;
static volatile LONG64 g_NpfWriteCount;
static volatile LONG64 g_NpfExecuteCount;
static volatile LONG64 g_NpfLatencyMinCycles;
static volatile LONG64 g_NpfLatencyMaxCycles;
static volatile LONG64 g_NpfLatencyTotalCycles;
static volatile LONG64 g_NpfLastGpa;
static volatile LONG64 g_NpfLastErrorCode;
static volatile LONG g_NpfLastCpu;
static volatile LONG g_NpfLastAction;
static volatile LONG g_NpfSampleSequence;
static volatile LONG g_NpfValidationMode;
static volatile LONG64 g_NpfLatencySamples[SVM_NPF_SAMPLE_COUNT];

static __declspec(noreturn) VOID SvmTpmProbeGuest(VOID)
{
    (VOID)HvHalTpmProbeRead();
    SvmAsmProbeGuest();
    __assume(0);
}

VOID SvmTpmSetValidationMode(BOOLEAN enabled)
{
    InterlockedExchange(&g_TpmValidationMode, enabled ? 1 : 0);
}

#define SVM_PHASEF_EVENT_CAPACITY 128UL
#define SVM_PHASEF_EVENT_MASK (SVM_PHASEF_EVENT_CAPACITY - 1UL)

#pragma pack(push, 1)
typedef struct _SVM_PHASEF_CONFIG {
    UINT32 Version;
    UINT32 Size;
    UINT64 Generation;
    UINT32 Profile;
    UINT32 LogLevel;
    UINT32 AnomalyWindowUs;
    UINT32 RepeatThreshold;
    UINT32 RateThreshold;
    UINT32 Reserved;
} SVM_PHASEF_CONFIG, *PSVM_PHASEF_CONFIG;

typedef struct _SVM_PHASEF_ACCESS_STATE {
    UINT32 Version;
    UINT32 Size;
    volatile LONG64 LastGpa;
    volatile LONG64 LastTsc;
    volatile LONG64 WindowStartTsc;
    volatile LONG WindowAccessCount;
    volatile LONG RepeatCount;
} SVM_PHASEF_ACCESS_STATE, *PSVM_PHASEF_ACCESS_STATE;
#pragma pack(pop)

C_ASSERT(sizeof(SVM_PHASEF_CONFIG) == 40);
C_ASSERT(sizeof(SVM_PHASEF_ACCESS_STATE) == 40);

__declspec(align(64)) static SVM_PHASEF_CONFIG g_PhaseFConfigs[2];
static volatile LONG g_PhaseFActiveConfigSlot;
__declspec(align(64)) static SVM_PHASEF_ACCESS_STATE g_PhaseFAccess[HV_MAX_CPUS];
__declspec(align(64)) static HVLAB_PHASEF_EVENT g_PhaseFEvents[SVM_PHASEF_EVENT_CAPACITY];
static volatile LONG64 g_PhaseFEventSequence;
static volatile LONG64 g_PhaseFEventsWritten;
static volatile LONG64 g_PhaseFEventsDropped;
static volatile LONG64 g_PhaseFSequentialAccessCount;
static volatile LONG64 g_PhaseFRepeatedAccessCount;
static volatile LONG64 g_PhaseFRateAnomalyCount;
static volatile LONG64 g_PhaseFPermissionAnomalyCount;
static volatile LONG64 g_PhaseFTotalAnomalyCount;
static volatile LONG64 g_PhaseFConfigSwitchCount;
static volatile LONG64 g_PhaseFBarrierGeneration;
static volatile LONG64 g_PhaseFBarrierAckMask;
static volatile LONG64 g_PhaseFBarrierFailureCount;
static volatile LONG64 g_PhaseFHealthQueryCount;
static volatile LONG64 g_PhaseFTeardownAttemptCount;
static volatile LONG64 g_PhaseFTeardownSuccessCount;
static volatile LONG64 g_PhaseFTeardownFailureCount;
static volatile LONG64 g_PhaseFLastHeartbeatTsc;

static VOID SvmPhaseFReadConfig(_Out_ PSVM_PHASEF_CONFIG config)
{
    LONG slot;
    UINT64 generation;

    for (;;) {
        slot = ReadNoFence(&g_PhaseFActiveConfigSlot) & 1;
        generation = g_PhaseFConfigs[slot].Generation;
        KeMemoryBarrier();
        RtlCopyMemory(config, &g_PhaseFConfigs[slot], sizeof(*config));
        KeMemoryBarrier();
        if (slot == (ReadNoFence(&g_PhaseFActiveConfigSlot) & 1) &&
            generation == config->Generation &&
            generation == g_PhaseFConfigs[slot].Generation)
            return;
    }
}

static VOID SvmPhaseFWriteEvent(
    UINT32 type,
    UINT32 cpuIndex,
    UINT64 gpa,
    UINT64 errorCode,
    UINT32 action,
    UINT64 configGeneration)
{
    LONG64 sequence = InterlockedIncrement64(&g_PhaseFEventSequence);
    ULONG index = (ULONG)(sequence - 1) & SVM_PHASEF_EVENT_MASK;
    PHVLAB_PHASEF_EVENT event = &g_PhaseFEvents[index];

    InterlockedExchange64((volatile LONG64*)&event->Sequence, 0);
    event->Version = HVLAB_PHASEF_VERSION;
    event->Size = sizeof(*event);
    event->Tsc = HvTelemetryNow();
    event->Gpa = gpa;
    event->ErrorCode = errorCode;
    event->ConfigGeneration = configGeneration;
    event->CpuIndex = cpuIndex;
    event->Type = type;
    event->Action = action;
    event->Flags = 0;
    KeMemoryBarrier();
    InterlockedExchange64((volatile LONG64*)&event->Sequence, sequence);
    InterlockedIncrement64(&g_PhaseFEventsWritten);
    if ((UINT64)sequence > SVM_PHASEF_EVENT_CAPACITY)
        InterlockedIncrement64(&g_PhaseFEventsDropped);
}

static __forceinline VOID SvmPhaseFObserveNpf(
    PVCPU vcpu,
    UINT64 gpa,
    UINT64 errorCode)
{
    SVM_PHASEF_CONFIG config;
    PSVM_PHASEF_ACCESS_STATE state;
    UINT64 now;
    UINT64 previousGpa;
    UINT64 previousTsc;
    UINT64 windowStart;
    UINT64 windowCycles;
    LONG repeatCount;
    LONG windowCount;
    UINT32 eventType = HVLAB_PHASEF_EVENT_NPF_ACCESS;
    BOOLEAN anomaly = FALSE;

    if (!vcpu || vcpu->CpuIndex >= HV_MAX_CPUS)
        return;
    SvmPhaseFReadConfig(&config);
    state = &g_PhaseFAccess[vcpu->CpuIndex];
    now = HvTelemetryNow();
    previousGpa = (UINT64)InterlockedExchange64(&state->LastGpa,
                                                (LONG64)(gpa & ~0xFFFULL));
    previousTsc = (UINT64)InterlockedExchange64(&state->LastTsc, (LONG64)now);

    if (previousGpa != 0 && (gpa & ~0xFFFULL) == previousGpa + 0x1000ULL)
        InterlockedIncrement64(&g_PhaseFSequentialAccessCount);

    if (previousGpa != 0 && (gpa & ~0xFFFULL) == previousGpa) {
        InterlockedIncrement64(&g_PhaseFRepeatedAccessCount);
        repeatCount = InterlockedIncrement(&state->RepeatCount);
        if ((UINT32)repeatCount >= config.RepeatThreshold) {
            anomaly = TRUE;
            eventType = HVLAB_PHASEF_EVENT_REPEAT_ANOMALY;
        }
    } else {
        InterlockedExchange(&state->RepeatCount, 1);
    }

    windowCycles = ((UINT64)config.AnomalyWindowUs * g_Hv.TscFrequencyHz) /
                   1000000ULL;
    windowStart = (UINT64)InterlockedCompareExchange64(&state->WindowStartTsc,
                                                       0, 0);
    if (windowStart == 0 || now < windowStart || now - windowStart > windowCycles) {
        InterlockedExchange64(&state->WindowStartTsc, (LONG64)now);
        InterlockedExchange(&state->WindowAccessCount, 1);
    } else {
        windowCount = InterlockedIncrement(&state->WindowAccessCount);
        if ((UINT32)windowCount >= config.RateThreshold) {
            InterlockedIncrement64(&g_PhaseFRateAnomalyCount);
            anomaly = TRUE;
            eventType = HVLAB_PHASEF_EVENT_RATE_ANOMALY;
        }
    }

    if (anomaly)
        InterlockedIncrement64(&g_PhaseFTotalAnomalyCount);
    InterlockedExchange64(&g_PhaseFLastHeartbeatTsc, (LONG64)now);
    if (config.LogLevel == HVLAB_PHASEF_LOG_ALL_NPF ||
        (config.LogLevel == HVLAB_PHASEF_LOG_ANOMALIES && anomaly)) {
        SvmPhaseFWriteEvent(eventType, vcpu->CpuIndex, gpa, errorCode,
                            HVLAB_NPT_ACTION_NONE, config.Generation);
    }
    UNREFERENCED_PARAMETER(previousTsc);
}

VOID SvmPhaseFInitialize(VOID)
{
    ULONG i;

    RtlZeroMemory(g_PhaseFConfigs, sizeof(g_PhaseFConfigs));
    g_PhaseFConfigs[0].Version = HVLAB_PHASEF_VERSION;
    g_PhaseFConfigs[0].Size = sizeof(SVM_PHASEF_CONFIG);
    g_PhaseFConfigs[0].Generation = 1;
    g_PhaseFConfigs[0].Profile = HVLAB_PHASEF_PROFILE_BALANCED;
    g_PhaseFConfigs[0].LogLevel = HVLAB_PHASEF_LOG_ANOMALIES;
    g_PhaseFConfigs[0].AnomalyWindowUs = 1000;
    g_PhaseFConfigs[0].RepeatThreshold = 64;
    g_PhaseFConfigs[0].RateThreshold = 4096;
    InterlockedExchange(&g_PhaseFActiveConfigSlot, 0);
    RtlZeroMemory(g_PhaseFAccess, sizeof(g_PhaseFAccess));
    for (i = 0; i < HV_MAX_CPUS; ++i) {
        g_PhaseFAccess[i].Version = HVLAB_PHASEF_VERSION;
        g_PhaseFAccess[i].Size = sizeof(SVM_PHASEF_ACCESS_STATE);
    }
    RtlZeroMemory(g_PhaseFEvents, sizeof(g_PhaseFEvents));
    InterlockedExchange64(&g_PhaseFEventSequence, 0);
    InterlockedExchange64(&g_PhaseFEventsWritten, 0);
    InterlockedExchange64(&g_PhaseFEventsDropped, 0);
    InterlockedExchange64(&g_PhaseFLastHeartbeatTsc, (LONG64)HvTelemetryNow());
}

NTSTATUS SvmPhaseFApplyConfig(_In_ const HVLAB_PHASEF_REQUEST* request)
{
    SVM_PHASEF_CONFIG candidate;
    SVM_PHASEF_CONFIG active;
    LONG activeSlot;
    LONG nextSlot;

    if (!request || request->ConfigGeneration == 0 ||
        request->Profile > HVLAB_PHASEF_PROFILE_DIAGNOSTIC ||
        request->LogLevel > HVLAB_PHASEF_LOG_ALL_NPF ||
        request->AnomalyWindowUs < HVLAB_PHASEF_MIN_WINDOW_US ||
        request->AnomalyWindowUs > HVLAB_PHASEF_MAX_WINDOW_US ||
        request->RepeatThreshold < HVLAB_PHASEF_MIN_REPEAT_THRESHOLD ||
        request->RepeatThreshold > HVLAB_PHASEF_MAX_REPEAT_THRESHOLD ||
        request->RateThreshold < HVLAB_PHASEF_MIN_RATE_THRESHOLD ||
        request->RateThreshold > HVLAB_PHASEF_MAX_RATE_THRESHOLD)
        return STATUS_INVALID_PARAMETER;

    SvmPhaseFReadConfig(&active);
    if (request->ConfigGeneration <= active.Generation)
        return STATUS_INVALID_PARAMETER;

    RtlZeroMemory(&candidate, sizeof(candidate));
    candidate.Version = HVLAB_PHASEF_VERSION;
    candidate.Size = sizeof(candidate);
    candidate.Generation = request->ConfigGeneration;
    candidate.Profile = request->Profile;
    candidate.LogLevel = request->LogLevel;
    candidate.AnomalyWindowUs = request->AnomalyWindowUs;
    candidate.RepeatThreshold = request->RepeatThreshold;
    candidate.RateThreshold = request->RateThreshold;
    activeSlot = ReadNoFence(&g_PhaseFActiveConfigSlot) & 1;
    nextSlot = activeSlot ^ 1;
    RtlCopyMemory(&g_PhaseFConfigs[nextSlot], &candidate, sizeof(candidate));
    KeMemoryBarrier();
    InterlockedExchange(&g_PhaseFActiveConfigSlot, nextSlot);
    InterlockedIncrement64(&g_PhaseFConfigSwitchCount);
    InterlockedExchange64(&g_PhaseFLastHeartbeatTsc, (LONG64)HvTelemetryNow());
    return STATUS_SUCCESS;
}

NTSTATUS SvmPhaseFRestoreConfig(
    _In_ const HVLAB_PHASEF_REQUEST* persistedConfig)
{
    SVM_PHASEF_CONFIG candidate;
    LONG activeSlot;
    LONG nextSlot;

    if (!persistedConfig ||
        persistedConfig->Version != HVLAB_PHASEF_VERSION ||
        persistedConfig->Size != sizeof(*persistedConfig) ||
        persistedConfig->Operation != HVLAB_PHASEF_OPERATION_APPLY_CONFIG ||
        persistedConfig->Flags != 0 ||
        persistedConfig->ConfigGeneration == 0 ||
        persistedConfig->Profile > HVLAB_PHASEF_PROFILE_DIAGNOSTIC ||
        persistedConfig->LogLevel > HVLAB_PHASEF_LOG_ALL_NPF ||
        persistedConfig->AnomalyWindowUs < HVLAB_PHASEF_MIN_WINDOW_US ||
        persistedConfig->AnomalyWindowUs > HVLAB_PHASEF_MAX_WINDOW_US ||
        persistedConfig->RepeatThreshold < HVLAB_PHASEF_MIN_REPEAT_THRESHOLD ||
        persistedConfig->RepeatThreshold > HVLAB_PHASEF_MAX_REPEAT_THRESHOLD ||
        persistedConfig->RateThreshold < HVLAB_PHASEF_MIN_RATE_THRESHOLD ||
        persistedConfig->RateThreshold > HVLAB_PHASEF_MAX_RATE_THRESHOLD ||
        persistedConfig->MaxEvents != 0 ||
        persistedConfig->Reserved[0] != 0 ||
        persistedConfig->Reserved[1] != 0)
        return STATUS_INVALID_PARAMETER;

    RtlZeroMemory(&candidate, sizeof(candidate));
    candidate.Version = HVLAB_PHASEF_VERSION;
    candidate.Size = sizeof(candidate);
    candidate.Generation = persistedConfig->ConfigGeneration;
    candidate.Profile = persistedConfig->Profile;
    candidate.LogLevel = persistedConfig->LogLevel;
    candidate.AnomalyWindowUs = persistedConfig->AnomalyWindowUs;
    candidate.RepeatThreshold = persistedConfig->RepeatThreshold;
    candidate.RateThreshold = persistedConfig->RateThreshold;
    activeSlot = ReadNoFence(&g_PhaseFActiveConfigSlot) & 1;
    nextSlot = activeSlot ^ 1;
    RtlCopyMemory(&g_PhaseFConfigs[nextSlot], &candidate, sizeof(candidate));
    KeMemoryBarrier();
    InterlockedExchange(&g_PhaseFActiveConfigSlot, nextSlot);
    InterlockedIncrement64(&g_PhaseFConfigSwitchCount);
    InterlockedExchange64(&g_PhaseFLastHeartbeatTsc, (LONG64)HvTelemetryNow());
    return STATUS_SUCCESS;
}

static ULONG_PTR SvmPhaseFBarrierCallback(ULONG_PTR context)
{
    ULONG cpu = KeGetCurrentProcessorNumberEx(NULL);
    UNREFERENCED_PARAMETER(context);
    if (cpu < 64)
        InterlockedOr64(&g_PhaseFBarrierAckMask, (LONG64)(1ULL << cpu));
    InterlockedExchange64(&g_PhaseFLastHeartbeatTsc, (LONG64)HvTelemetryNow());
    return 0;
}

NTSTATUS SvmPhaseFSynchronize(VOID)
{
    ULONG count = KeQueryActiveProcessorCountEx(ALL_PROCESSOR_GROUPS);
    UINT64 expectedMask;
    UINT64 ackMask;
    LONG64 generation;

    if (count == 0 || count > 64)
        return STATUS_NOT_SUPPORTED;
    expectedMask = count == 64 ? ~0ULL : ((1ULL << count) - 1ULL);
    InterlockedExchange64(&g_PhaseFBarrierAckMask, 0);
    generation = InterlockedIncrement64(&g_PhaseFBarrierGeneration);
    KeMemoryBarrier();
    (VOID)KeIpiGenericCall(SvmPhaseFBarrierCallback, (ULONG_PTR)generation);
    KeMemoryBarrier();
    ackMask = (UINT64)InterlockedCompareExchange64(&g_PhaseFBarrierAckMask, 0, 0);
    if ((ackMask & expectedMask) != expectedMask) {
        InterlockedIncrement64(&g_PhaseFBarrierFailureCount);
        return STATUS_UNSUCCESSFUL;
    }
    SvmPhaseFWriteEvent(HVLAB_PHASEF_EVENT_SYNCHRONIZATION, 0, 0, 0,
                        HVLAB_NPT_ACTION_NONE, (UINT64)generation);
    return STATUS_SUCCESS;
}

VOID SvmPhaseFQuery(_Inout_ PHVLAB_PHASEF_REPORT result)
{
    SVM_PHASEF_CONFIG config;

    if (!result)
        return;
    SvmPhaseFReadConfig(&config);
    result->ConfigGeneration = config.Generation;
    result->Profile = config.Profile;
    result->LogLevel = config.LogLevel;
    result->AnomalyWindowUs = config.AnomalyWindowUs;
    result->RepeatThreshold = config.RepeatThreshold;
    result->RateThreshold = config.RateThreshold;
    result->NpfReadCount = (UINT64)InterlockedCompareExchange64(&g_NpfReadCount, 0, 0);
    result->NpfWriteCount = (UINT64)InterlockedCompareExchange64(&g_NpfWriteCount, 0, 0);
    result->NpfExecuteCount = (UINT64)InterlockedCompareExchange64(&g_NpfExecuteCount, 0, 0);
    result->SequentialAccessCount = (UINT64)InterlockedCompareExchange64(
        &g_PhaseFSequentialAccessCount, 0, 0);
    result->RepeatedAccessCount = (UINT64)InterlockedCompareExchange64(
        &g_PhaseFRepeatedAccessCount, 0, 0);
    result->RateAnomalyCount = (UINT64)InterlockedCompareExchange64(
        &g_PhaseFRateAnomalyCount, 0, 0);
    result->PermissionAnomalyCount = (UINT64)InterlockedCompareExchange64(
        &g_PhaseFPermissionAnomalyCount, 0, 0);
    result->TotalAnomalyCount = (UINT64)InterlockedCompareExchange64(
        &g_PhaseFTotalAnomalyCount, 0, 0);
    result->StructuredEventsWritten = (UINT64)InterlockedCompareExchange64(
        &g_PhaseFEventsWritten, 0, 0);
    result->StructuredEventsDropped = (UINT64)InterlockedCompareExchange64(
        &g_PhaseFEventsDropped, 0, 0);
    result->ConfigSwitchCount = (UINT64)InterlockedCompareExchange64(
        &g_PhaseFConfigSwitchCount, 0, 0);
    result->BarrierGeneration = (UINT64)InterlockedCompareExchange64(
        &g_PhaseFBarrierGeneration, 0, 0);
    result->BarrierAckMask = (UINT64)InterlockedCompareExchange64(
        &g_PhaseFBarrierAckMask, 0, 0);
    result->BarrierFailureCount = (UINT64)InterlockedCompareExchange64(
        &g_PhaseFBarrierFailureCount, 0, 0);
    result->HealthQueryCount = (UINT64)InterlockedIncrement64(
        &g_PhaseFHealthQueryCount);
    result->TeardownAttemptCount = (UINT64)InterlockedCompareExchange64(
        &g_PhaseFTeardownAttemptCount, 0, 0);
    result->TeardownSuccessCount = (UINT64)InterlockedCompareExchange64(
        &g_PhaseFTeardownSuccessCount, 0, 0);
    result->TeardownFailureCount = (UINT64)InterlockedCompareExchange64(
        &g_PhaseFTeardownFailureCount, 0, 0);
    result->LastHeartbeatTsc = (UINT64)InterlockedCompareExchange64(
        &g_PhaseFLastHeartbeatTsc, 0, 0);
    result->LastEventSequence = (UINT64)InterlockedCompareExchange64(
        &g_PhaseFEventSequence, 0, 0);
    result->ActiveVcpuCount = (UINT32)InterlockedCompareExchange(
        &g_PhaseDActiveCpuCount, 0, 0);
}

NTSTATUS SvmPhaseFQueryLog(
    _In_ const HVLAB_PHASEF_REQUEST* request,
    _Out_ PHVLAB_PHASEF_LOG_RESULT result)
{
    UINT64 newest;
    UINT64 first;
    UINT64 cursor;
    UINT32 count = 0;
    UINT32 maximum;

    if (!request || !result)
        return STATUS_INVALID_PARAMETER;
    maximum = request->MaxEvents == 0 ? HVLAB_PHASEF_MAX_EVENTS : request->MaxEvents;
    if (maximum > HVLAB_PHASEF_MAX_EVENTS)
        return STATUS_INVALID_PARAMETER;

    RtlZeroMemory(result, sizeof(*result));
    result->Version = HVLAB_PHASEF_VERSION;
    result->Size = sizeof(*result);
    newest = (UINT64)InterlockedCompareExchange64(&g_PhaseFEventSequence, 0, 0);
    cursor = request->ConfigGeneration;
    first = newest > SVM_PHASEF_EVENT_CAPACITY
        ? newest - SVM_PHASEF_EVENT_CAPACITY + 1ULL : 1ULL;
    if (cursor >= first)
        first = cursor + 1ULL;
    if (newest >= first && newest - first + 1ULL > maximum)
        first = newest - maximum + 1ULL;

    while (first <= newest && count < maximum) {
        PHVLAB_PHASEF_EVENT source =
            &g_PhaseFEvents[(ULONG)(first - 1ULL) & SVM_PHASEF_EVENT_MASK];
        UINT64 published = (UINT64)InterlockedCompareExchange64(
            (volatile LONG64*)&source->Sequence, 0, 0);
        if (published == first) {
            RtlCopyMemory(&result->Events[count], source, sizeof(*source));
            KeMemoryBarrier();
            if ((UINT64)InterlockedCompareExchange64(
                    (volatile LONG64*)&source->Sequence, 0, 0) == published &&
                result->Events[count].Sequence == published)
                ++count;
        }
        ++first;
    }
    result->Count = count;
    result->NextSequence = newest;
    result->Status = STATUS_SUCCESS;
    return STATUS_SUCCESS;
}

VOID SvmPhaseFReset(VOID)
{
    ULONG i;

    InterlockedExchange64(&g_PhaseFEventsWritten, 0);
    InterlockedExchange64(&g_PhaseFEventsDropped, 0);
    InterlockedExchange64(&g_PhaseFSequentialAccessCount, 0);
    InterlockedExchange64(&g_PhaseFRepeatedAccessCount, 0);
    InterlockedExchange64(&g_PhaseFRateAnomalyCount, 0);
    InterlockedExchange64(&g_PhaseFPermissionAnomalyCount, 0);
    InterlockedExchange64(&g_PhaseFTotalAnomalyCount, 0);
    InterlockedExchange64(&g_PhaseFBarrierFailureCount, 0);
    InterlockedExchange64(&g_PhaseFHealthQueryCount, 0);
    InterlockedExchange64(&g_PhaseFEventSequence, 0);
    RtlZeroMemory(g_PhaseFEvents, sizeof(g_PhaseFEvents));
    for (i = 0; i < HV_MAX_CPUS; ++i) {
        InterlockedExchange64(&g_PhaseFAccess[i].LastGpa, 0);
        InterlockedExchange64(&g_PhaseFAccess[i].LastTsc, 0);
        InterlockedExchange64(&g_PhaseFAccess[i].WindowStartTsc, 0);
        InterlockedExchange(&g_PhaseFAccess[i].WindowAccessCount, 0);
        InterlockedExchange(&g_PhaseFAccess[i].RepeatCount, 0);
    }
    InterlockedExchange64(&g_PhaseFLastHeartbeatTsc, (LONG64)HvTelemetryNow());
}

NTSTATUS SvmPhaseFSecureTeardown(VOID)
{
    ULONG i;
    BOOLEAN clean = TRUE;
    SVM_PHASEF_CONFIG config;

    InterlockedIncrement64(&g_PhaseFTeardownAttemptCount);
    for (i = 0; i < HV_MAX_CPUS; ++i) {
        SvmNptDisarmSlot(i);
        if (InterlockedCompareExchangePointer(&g_NptValidation[i].Pte, NULL, NULL) ||
            InterlockedCompareExchange(&g_NptValidation[i].Armed, 0, 0) != 0)
            clean = FALSE;
    }
    if (InterlockedCompareExchange(&g_PhaseDActiveCpuCount, 0, 0) != 0)
        clean = FALSE;
    SvmPhaseFReadConfig(&config);
    SvmPhaseFWriteEvent(HVLAB_PHASEF_EVENT_TEARDOWN, 0, 0, 0,
                        clean ? HVLAB_NPT_ACTION_RESUMED : HVLAB_NPT_ACTION_FAILED,
                        config.Generation);
    if (clean) {
        InterlockedIncrement64(&g_PhaseFTeardownSuccessCount);
        return STATUS_SUCCESS;
    }
    InterlockedIncrement64(&g_PhaseFTeardownFailureCount);
    return STATUS_UNSUCCESSFUL;
}

static VOID SvmNpfUpdateMinimum(LONG64 value)
{
    LONG64 observed = InterlockedCompareExchange64(&g_NpfLatencyMinCycles,
                                                   0, 0);
    while (observed == 0 || value < observed) {
        LONG64 previous = InterlockedCompareExchange64(
            &g_NpfLatencyMinCycles, value, observed);
        if (previous == observed)
            break;
        observed = previous;
    }
}

static VOID SvmNpfUpdateMaximum(LONG64 value)
{
    LONG64 observed = InterlockedCompareExchange64(&g_NpfLatencyMaxCycles,
                                                   0, 0);
    while (value > observed) {
        LONG64 previous = InterlockedCompareExchange64(
            &g_NpfLatencyMaxCycles, value, observed);
        if (previous == observed)
            break;
        observed = previous;
    }
}

static VOID SvmNpfRecordLatency(UINT64 cycles)
{
    LONG sequence;
    ULONG index;
    LONG64 value = (LONG64)(cycles == 0 ? 1 : cycles);

    SvmNpfUpdateMinimum(value);
    SvmNpfUpdateMaximum(value);
    InterlockedExchangeAdd64(&g_NpfLatencyTotalCycles, value);
    sequence = InterlockedIncrement(&g_NpfSampleSequence) - 1;
    index = (ULONG)sequence & (SVM_NPF_SAMPLE_COUNT - 1UL);
    InterlockedExchange64(&g_NpfLatencySamples[index], value);
}

static VOID SvmNptDisarmSpecificSlot(_Inout_ PSVM_NPT_VALIDATION_SLOT slot)
{
    volatile LONG64* pte;
    LONG64 entry;

    pte = (volatile LONG64*)InterlockedCompareExchangePointer(
        &slot->Pte, NULL, NULL);
    entry = InterlockedCompareExchange64(&slot->Entry, 0, 0);
    if (pte && InterlockedExchange(&slot->Armed, 0) != 0)
        InterlockedExchange64(pte, entry);
    InterlockedExchangePointer(&slot->Pte, NULL);
    InterlockedExchange64(&slot->Entry, 0);
    InterlockedExchange64(&slot->Gpa, 0);
}

static VOID SvmNptDisarmSlot(ULONG cpuIndex)
{
    if (cpuIndex < HV_MAX_CPUS)
        SvmNptDisarmSpecificSlot(&g_NptValidation[cpuIndex]);
}

static VOID SvmNptDisarmTpmSlot(ULONG cpuIndex)
{
    if (cpuIndex < HV_MAX_CPUS)
        SvmNptDisarmSpecificSlot(&g_TpmMonitoring[cpuIndex]);
}

// ---------------------------------------------------------------------------
// R3 NPT write-watch: arm/disarm/query. SOMENTE PASSIVE (split aloca do pool
// NPT). Um GPA global; slot per-CPU com o PTE naquele NPT. Disarm restaura o
// entry original (RW de volta). Eject/vcpu-free disarmam antes de destruir o
// NPT para nao restaurar PTE em memoria ja liberada.
// ---------------------------------------------------------------------------
static VOID SvmWatchDisarmSlot(ULONG cpuIndex)
{
    PSVM_NPT_WATCH_SLOT slot;
    volatile LONG64* pte;
    LONG64 entry;

    if (cpuIndex >= HV_MAX_CPUS)
        return;
    slot = &g_WatchSlots[cpuIndex];
    pte = (volatile LONG64*)InterlockedCompareExchangePointer(&slot->Pte, NULL, NULL);
    entry = InterlockedCompareExchange64(&slot->Entry, 0, 0);
    if (pte && InterlockedExchange(&slot->Armed, 0) != 0)
        InterlockedExchange64(pte, entry);
    InterlockedExchange(&slot->Rearm, 0);
    InterlockedExchangePointer(&slot->Pte, NULL);
    InterlockedExchange64(&slot->Entry, 0);
    InterlockedExchange64(&slot->Gpa, 0);
}

// Slot preenchido ANTES do strip de RW: NPF concorrente so ve Armed=1 valido.
static BOOLEAN SvmWatchArmSlot(PVCPU vcpu, UINT64 pageGpa)
{
    PSVM_VCPU p = SVM_PRIV(vcpu);
    PSVM_NPT_WATCH_SLOT slot;
    volatile LONG64* pte = NULL;
    UINT64 entry = 0;

    if (!p || !p->Npt || vcpu->CpuIndex >= HV_MAX_CPUS)
        return FALSE;
    if (!HvHalNptPrepareValidationPage(p->Npt, pageGpa, &pte, &entry) || !pte)
        return FALSE;

    slot = &g_WatchSlots[vcpu->CpuIndex];
    InterlockedExchange(&slot->Rearm, 0);
    InterlockedExchangePointer(&slot->Pte, (PVOID)pte);
    InterlockedExchange64(&slot->Entry, (LONG64)entry);
    InterlockedExchange64(&slot->Gpa, (LONG64)pageGpa);
    InterlockedExchange(&slot->Armed, 1);
    InterlockedExchange64(pte, (LONG64)(entry & ~SVM_NPT_RW));  // publica por ultimo
    // FIX-R3f: NENHUM write de VMCB aqui — ArmSlot roda na thread do hvctl
    // (outra CPU) e tocar VMCB de vCPU em VMRUN viola FIX-R0 e FOI o
    // mecanismo de perda do intercept #DB (dump 5187: BS=1 entregue no
    // guest). O intercept e' mantido on-vCPU no epilogo do fast dispatch
    // (todo fast resume ja faz ASID flush, entao o strip RW deste slot
    // torna-se efetivo no proximo exit; CPUID flood = microssegundos).
    return TRUE;
}

NTSTATUS SvmWatchArm(UINT64 gpa, ULONG flags, PULONG cpuSlotsArmed)
{
    UINT64 pageGpa = gpa & ~0xFFFULL;
    ULONG armed = 0;
    ULONG i;

    if (KeGetCurrentIrql() > PASSIVE_LEVEL)
        return STATUS_INVALID_DEVICE_STATE;

    // Troca de alvo: restaura PTEs do watch anterior antes de armar o novo.
    if (InterlockedCompareExchange64(&g_WatchArmedGpa, 0, 0) != 0)
        SvmWatchDisarmAll();

    for (i = 0; i < HV_MAX_CPUS; ++i) {
        PVCPU vcpu = g_Hv.Vcpus[i];
        if (!vcpu || !vcpu->BackendPrivate)
            continue;
        if (SvmWatchArmSlot(vcpu, pageGpa))
            armed++;
    }
    if (armed == 0)
        return STATUS_NOT_FOUND;   // nenhum vCPU/NPT cobre o GPA

    InterlockedExchange64(&g_WatchArmedGpa, (LONG64)pageGpa);
    InterlockedExchange64(&g_WatchRingWriteIndex, 0);
    InterlockedExchange64(&g_WatchRingTotal, 0);
    InterlockedExchange(&g_WatchRingOverflow, 0);
    InterlockedExchange64(&g_WatchHitCount, 0);
    InterlockedExchange64(&g_WatchRearmCount, 0);
    InterlockedExchange(&g_WatchFreezeOnHit,
                        (flags & HVLAB_WATCH_FLAG_FREEZE_ON_HIT) ? 1 : 0);
    RtlZeroMemory(g_WatchRing, sizeof(g_WatchRing));
    if (cpuSlotsArmed)
        *cpuSlotsArmed = armed;
    return STATUS_SUCCESS;
}

VOID SvmWatchDisarmAll(VOID)
{
    ULONG i;
    for (i = 0; i < HV_MAX_CPUS; ++i)
        SvmWatchDisarmSlot(i);
    InterlockedExchange64(&g_WatchArmedGpa, 0);
}

VOID SvmWatchQuery(PHVLAB_WATCH_SNAPSHOT snap)
{
    if (!snap)
        return;
    snap->ArmedGpa = (UINT64)InterlockedCompareExchange64(&g_WatchArmedGpa, 0, 0);
    snap->HitCount = (UINT64)InterlockedCompareExchange64(&g_WatchHitCount, 0, 0);
    snap->RearmCount = (UINT64)InterlockedCompareExchange64(&g_WatchRearmCount, 0, 0);
    snap->RingTotal = (UINT64)InterlockedCompareExchange64(&g_WatchRingTotal, 0, 0);
    snap->WriteIndex = (UINT32)InterlockedCompareExchange64(&g_WatchRingWriteIndex, 0, 0);
    snap->Overflow = (UINT32)InterlockedCompareExchange(&g_WatchRingOverflow, 0, 0);
    snap->Reserved0 = 0;
    snap->Reserved1 = 0;
    RtlCopyMemory(snap->Ring, (const void*)g_WatchRing, sizeof(snap->Ring));

    // R3j: query = LEITOR PURO. O re-strip ciclico (R3h) provocou
    // tempestade de NPF (8.5M/s) num PTE quente do win32kbase — apos
    // ciclos strip/grant o grant deixou de pegar e o NPF por write
    // derreteu a bancada ate o 0x50 (dump 5093). Sem re-strip: o grant
    // do catch e' PERMANENTE ate disarm explicito (watch off). Rearm
    // periodico = re-arm completo pelo script de soak (raro, sem flap).
}

static VOID SvmWatchRecord(
    UINT64 gpa,
    UINT64 rip,
    UINT64 cr3,
    UINT64 errorCode,
    ULONG cpu,
    LONG rearmPending)
{
    LONG64 idx = InterlockedIncrement64(&g_WatchRingWriteIndex) - 1;
    PHVLAB_WATCH_ENTRY e = &g_WatchRing[idx & (SVM_WATCH_RING_CAPACITY - 1)];

    if ((UINT64)idx >= SVM_WATCH_RING_CAPACITY)
        InterlockedExchange(&g_WatchRingOverflow, 1);
    InterlockedIncrement64(&g_WatchRingTotal);

    e->Gpa = gpa;
    e->GuestRip = rip;
    e->GuestCr3 = cr3;
    e->ErrorCode = errorCode;
    e->Tsc = __rdtsc();
    e->CpuIndex = cpu;
    e->Flags = rearmPending ? 1u : 0u;
}

// ---------------------------------------------------------------------------
// R3: resolucao VA->GPA. Attach no processo alvo, walk manual das page
// tables do CR3 (MmMapIoSpace por nivel; USER ADDRESS SPACE precisa do
// attach para o cr3 correto; a leitura das tabelas e feita via mapping
// fisico, valida em qualquer contexto). PASSIVE apenas.
// ---------------------------------------------------------------------------
#define SVM_WATCH_PTE_ADDR_MASK  0x000FFFFFFFFFF000ULL
#define SVM_WATCH_PRESENT        (1ULL << 0)
#define SVM_WATCH_PS             (1ULL << 7)
#define SVM_WATCH_VAMASK48       0x0000FFFFFFFFFFFFULL

// Self-map x64 do kernel. O INDICE self-ref do PML4 e randomizado por boot
// no Win10+ (dump 19041: 0x144; build antiga: 0x1ED), entao as bases sao
// derivadas em runtime por SvmWatchSelfMapInit. ATENCAO: falta em pagina de
// page-table NAO e catchable (MiSystemFault bugchecka direto — "cannot be
// protected by try-except"), portanto NUNCA sondar endereco desconhecido:
// toda leitura self-map exige init bem-sucedido + MmIsAddressValid.
static UINT64 g_WatchPteBase;
static UINT64 g_WatchPdeBase;
static UINT64 g_WatchPpeBase;
static UINT64 g_WatchPxeBase;
static UINT64 g_WatchDbgJ;
static UINT64 g_WatchDbgFirstPresentJ;   // diag: 1o j com present-bit sem match
static UINT64 g_WatchDbgFirstPresentVal; // diag: val da entrada nesse j

static BOOLEAN SvmWatchSelfMapInit(VOID)
{
    static LONG initState = 0;    // 0=nunca, 1=ok, -1=sem suporte
    UINT64 cr3pa, j, val;

    if (initState != 0)
        return initState > 0;
    if (__readcr4() & 0x1000ULL) {       // CR4.LA57: 5 niveis, nao suportado
        initState = -1;
        return FALSE;
    }
    cr3pa = __readcr3() & ~0xFFFULL;
    // Acha o indice j onde PML4[j] aponta para a propria pagina PML4.
    // O kernel half (j>=0x100) e compartilhado entre processos, entao derivar
    // no contexto corrente vale para qualquer alvo (attach acontece depois).
    // Para o candidato j, o endereco do PML4E[j] via self-map e a soma
    // aninhada: pte_base(j) + j<<30 + j<<21 + j<<12 + j*3b. Sondagem gated
    // por MmIsAddressValid (page-table fault nao e catchable).
    for (j = 0x100; j < 0x1FF; ++j) {
        UINT64 pxe = (0xFFFF000000000000ULL | (j << 39)) +
                     (j << 30) + (j << 21) + (j << 12) + (j << 3);
        g_WatchDbgJ = 0xF000000000000000ULL | j;   // ultimo j tentado (diag)
        __try {
            if (!MmIsAddressValid((PVOID)pxe))
                continue;
            val = *(volatile UINT64*)pxe;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            continue;
        }
        // Compara so o endereco FISICO (bits 12..47). Bits 48-63 sao
        // software/protecao e NESTA BANCADA aparecem corrompidos pelo known
        // issue (evidencia: self-ref j=0x189 com bits 57+59 espurios,
        // val=0x0A000003016B7863 vs cr3pa=0x03016B7000, sistema vivo).
        UINT64 diff = (val & SVM_WATCH_PTE_ADDR_MASK) ^ cr3pa;
        if (diff == 0) {
            g_WatchDbgJ = j;
            if ((val & ~SVM_WATCH_PTE_ADDR_MASK) != 0) {
                // evidencia de corrompimento: bits fora da mascara fisica
                g_WatchDbgFirstPresentJ = j | 0x8000000000000000ULL;
                g_WatchDbgFirstPresentVal = val;
            }
            g_WatchPteBase = 0xFFFF000000000000ULL | (j << 39);
            g_WatchPdeBase = g_WatchPteBase + (j << 30);
            g_WatchPpeBase = g_WatchPdeBase + (j << 21);
            g_WatchPxeBase = g_WatchPpeBase + (j << 12);
            initState = 1;
            return TRUE;
        }
        if ((val & 1ULL) && g_WatchDbgFirstPresentVal == 0) {
            g_WatchDbgFirstPresentJ = j;
            g_WatchDbgFirstPresentVal = val;   // pode conter bit espurio alto
        }
    }
    initState = -1;
    return FALSE;
}

// Walk propriamente dito (ja no contexto do processo alvo). SEH absorve
// leitura de tabela ausente/invalida -> NOT_FOUND.
static NTSTATUS SvmWatchWalk(UINT64 va, PHVLAB_WATCH_RESOLVE_RESULT result)
{
    NTSTATUS status = STATUS_SUCCESS;
    UINT64 v = va & SVM_WATCH_VAMASK48;
    UINT64 pxe, ppe, pde, pte, ptPage;

    __try {
        pxe = *(volatile UINT64*)(g_WatchPxeBase + ((v >> 39) << 3));
        result->DbgPxe = pxe;
        result->DbgPxeBase = g_WatchPxeBase;
        result->DbgSelfRefJ = g_WatchDbgJ;
        if (!(pxe & SVM_WATCH_PRESENT)) { return STATUS_NOT_FOUND; }
        ppe = *(volatile UINT64*)(g_WatchPpeBase + ((v >> 30) << 3));
        result->DbgPpe = ppe;
        if (!(ppe & SVM_WATCH_PRESENT)) { return STATUS_NOT_FOUND; }
        if (ppe & SVM_WATCH_PS) {
            // 1GB large page
            result->Translated = 1;
            result->TargetGpa = (ppe & 0x000FFFFFC0000000ULL) | (va & 0x3FFFFFFFULL);
            result->PteValue = ppe;
            result->PteGpa = (pxe & SVM_WATCH_PTE_ADDR_MASK) +
                             (((v >> 30) & 0x1FFULL) * 8ULL);
            return STATUS_SUCCESS;
        }
        pde = *(volatile UINT64*)(g_WatchPdeBase + ((v >> 21) << 3));
        result->DbgPde = pde;
        if (!(pde & SVM_WATCH_PRESENT)) { return STATUS_NOT_FOUND; }
        if (pde & SVM_WATCH_PS) {
            // 2MB large page
            result->Translated = 1;
            result->TargetGpa = (pde & 0x000FFFFFFFE00000ULL) | (va & 0x1FFFFFULL);
            result->PteValue = pde;
            result->PteGpa = (ppe & SVM_WATCH_PTE_ADDR_MASK) +
                             (((v >> 21) & 0x1FFULL) * 8ULL);
            return STATUS_SUCCESS;
        }
        // PT page fisica = PDE & mask; PteGpa = PT page + idx*8
        ptPage = pde & SVM_WATCH_PTE_ADDR_MASK;
        pte = *(volatile UINT64*)(g_WatchPteBase + ((v >> 12) << 3));
        result->DbgPte = pte;
        result->PteGpa = ptPage + (((v >> 12) & 0x1FFULL) * 8ULL);
        result->PteValue = pte;
        if (pte & SVM_WATCH_PRESENT) {
            result->Translated = 1;
            result->TargetGpa = (pte & SVM_WATCH_PTE_ADDR_MASK) | (va & 0xFFFULL);
        }
        return STATUS_SUCCESS;
    }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        status = STATUS_NOT_FOUND;   // tabela ausente/invalida no caminho
    }
    return status;
}

NTSTATUS SvmWatchResolve(
    UINT32 processId,
    UINT64 va,
    PHVLAB_WATCH_RESOLVE_RESULT result)
{
    NTSTATUS status = STATUS_SUCCESS;
    PEPROCESS process = NULL;
    KAPC_STATE apcState;
    BOOLEAN attached = FALSE;

    if (!result)
        return STATUS_INVALID_PARAMETER;
    RtlZeroMemory(result, sizeof(*result));
    result->Va = va;

    if (KeGetCurrentIrql() > PASSIVE_LEVEL) {
        status = STATUS_INVALID_DEVICE_STATE;
        goto Done;
    }
    if (!SvmWatchSelfMapInit()) {
        // Diagnostico do scan: cr3pa usado + ultimo j tentado (| flag F000..)
        // + primeira entrada kernel presente que nao casou (val cru: revela
        // bit espurio alto no self-ref, assinatura do known issue)
        result->DbgSelfRefJ = g_WatchDbgJ;
        result->DbgPxeBase  = __readcr3() & ~0xFFFULL;
        result->DbgPpe      = g_WatchDbgFirstPresentJ;
        result->DbgPxe      = g_WatchDbgFirstPresentVal;
        status = STATUS_NOT_SUPPORTED;
        goto Done;
    }

    if (processId != 0) {
        status = PsLookupProcessByProcessId(
            (HANDLE)(ULONG_PTR)(ULONG)processId, &process);
        if (!NT_SUCCESS(status))
            goto Done;
        if (process != PsGetCurrentProcess()) {
            KeStackAttachProcess(process, &apcState);
            attached = TRUE;
        }
    }

    status = SvmWatchWalk(va, result);

Done:
    if (attached)
        KeUnstackDetachProcess(&apcState);
    if (process)
        ObfDereferenceObject(process);

    // Status semantico no payload em TODOS os caminhos (early returns
    // deixavam Status=0 e pareciam sucesso)
    if (NT_SUCCESS(status))
        result->Status = 0;
    else
        result->Status = (UINT32)status;
    return status;
}


// VMCB helper functions (duplicated from svm.c for Phase C)
#define SVM_ATTR_CODE64_L          0x0200

static UINT16 SvmAttributes(UINT16 selector)
{
    if (!selector)
        return 0;

    UINT64 lar = SvmAsmLar(selector);
    return lar == ~0ULL ? 0 : (UINT16)SVM_LAR_TO_ATTR(lar);
}

static UINT32 SvmLimit(UINT16 selector)
{
    if (!selector)
        return 0;

    UINT64 limit = SvmAsmLsl(selector);
    return limit == ~0ULL ? 0 : (UINT32)limit;
}

static BOOLEAN SvmIsValidAttr(UINT16 attr)
{
    return attr != 0 && attr != 0xF0FF && (attr & 0x80) != 0;
}

static VOID SvmFillFlatSegment(PSVM_SEGMENT seg, UINT16 selector, BOOLEAN isStack)
{
    RtlZeroMemory(seg, sizeof(*seg));

    UINT16 attr = SvmAttributes(selector);
    if (isStack && !SvmIsValidAttr(attr)) {
        // Windows x64 commonly uses a null SS in long mode.  SVM still needs
        // a valid stack descriptor, so use the conventional kernel data
        // selector only when that descriptor is actually present and writable.
        UINT16 kernelData = SvmAttributes(0x18);
        if (SvmIsValidAttr(kernelData) &&
            (kernelData & 0x1A) == 0x12) {
            seg->Selector = 0x18;
            seg->Attributes = kernelData;
            seg->Limit = SvmLimit(0x18);
            seg->Base = 0;
        }
        return;
    }

    if (!SvmIsValidAttr(attr))
        return;

    seg->Selector = selector;
    seg->Attributes = attr;
    seg->Limit = SvmLimit(selector);
    seg->Base = 0;
}

// ---------------------------------------------------------------------------
// Capability probe (read-only, CPUID only) — for HAL.IsSupported
// ---------------------------------------------------------------------------
BOOLEAN SvmIsSupported(VOID)
{
    KdPrint(("HvCore/SVM: IsSupported called\n"));
    int info[4] = {0};
    __cpuidex(info, 0x80000000, 0);
    if ((UINT32)info[0] < 0x8000000A) {
        KdPrint(("HvCore/SVM: IsSupported FAIL maxExtended=0x%x < 0x8000000A (CPUID.80000000 EAX)\n", info[0]));
        return FALSE;
    }

    __cpuidex(info, 0x80000001, 0);
    if (!((UINT32)info[2] & (1U << 2))) {
        KdPrint(("HvCore/SVM: IsSupported FAIL SVM bit=0 (CPUID.80000001 ECX=0x%08X bit 2)\n", info[2]));
        return FALSE;  // SVM bit
    }

    __cpuidex(info, 0x8000000A, 0);
    UINT32 svmFeatures = (UINT32)info[3];
    KdPrint(("HvCore/SVM: CPUID.8000000A revision=%u ASID=%u EDX=0x%08X\n",
             (UINT32)info[0], (UINT32)info[1], svmFeatures));
    if ((info[0] & 0xFF) == 0) {
        KdPrint(("HvCore/SVM: IsSupported FAIL revision=0 (CPUID.8000000A EAX=0x%08X)\n", info[0]));
        return FALSE;           // revision
    }
    if ((UINT32)info[1] < 2) {
        KdPrint(("HvCore/SVM: IsSupported FAIL ASID count=%u < 2 (CPUID.8000000A EBX)\n", info[1]));
        return FALSE;             // ASID count
    }
    if ((svmFeatures & (1U << 0)) == 0) {
        KdPrint(("HvCore/SVM: IsSupported FAIL NPT bit=0 (CPUID.8000000A EDX=0x%08X bit 0)\n", svmFeatures));
        return FALSE;  // CPUID.8000000A EDX bit 0: nested paging
    }

    // Check VM_CR (MSR 0xC0010114) - SVMDIS bit means BIOS disabled SVM
    // VM_CR is an SVM MSR and can only be read when EFER.SVME=1
    UINT64 originalEfer = __readmsr(MSR_AMD_EFER);
    __writemsr(MSR_AMD_EFER, originalEfer | EFER_SVME);
    UINT64 vmcr = __readmsr(MSR_AMD_VM_CR);
    __writemsr(MSR_AMD_EFER, originalEfer);
    KdPrint(("HvCore/SVM: IsSupported VM_CR=0x%llx\n", vmcr));
    if (vmcr & VM_CR_SVME_DISABLE) {
        KdPrint(("HvCore/SVM: IsSupported FAIL VM_CR.SVME_DISABLE=1 (MSR 0xC0010114 bit 4 set)\n"));
        return FALSE;  // VM_CR.SVME_DISABLE = 1 (bit 4)
    }

    KdPrint(("HvCore/SVM: IsSupported OK\n"));
    return TRUE;
}

// ---------------------------------------------------------------------------
// Profile-controlled MSRPM (PASSIVE/stopped-state construction only)
// ---------------------------------------------------------------------------
static LONG SvmMsrpmByteOffsetPhaseC(UINT32 msr)
{
    if (msr <= 0x1FFFU)
        return (LONG)(msr / 4U);
    if (msr >= 0xC0000000U && msr <= 0xC0001FFFU)
        return 0x800L + (LONG)((msr - 0xC0000000U) / 4U);
    if (msr >= 0xC0010000U && msr <= 0xC0011FFFU)
        return 0x1000L + (LONG)((msr - 0xC0010000U) / 4U);
    if (msr >= 0xC0020000U && msr <= 0xC0021FFFU)
        return 0x1800L + (LONG)((msr - 0xC0020000U) / 4U);
    return -1;
}

// Set/clear read/write intercept bits for a given MSR in the MSRPM bitmap
// Returns TRUE on success, FALSE if MSR not in supported range
BOOLEAN SvmSetMsrIntercept(
    _Inout_ PUCHAR bitmap,
    _In_ UINT32 msr,
    _In_ BOOLEAN interceptRead,
    _In_ BOOLEAN interceptWrite)
{
    LONG byteOff = SvmMsrpmByteOffsetPhaseC(msr);
    if (byteOff < 0)
        return FALSE;
    UINT32 bit = (msr % 4U) * 2U;  // bit 0 = read, bit 1 = write
    if (interceptRead)
        bitmap[byteOff] |= (UCHAR)(1U << bit);
    else
        bitmap[byteOff] &= (UCHAR)~(1U << bit);
    if (interceptWrite)
        bitmap[byteOff] |= (UCHAR)(1U << (bit + 1));
    else
        bitmap[byteOff] &= (UCHAR)~(1U << (bit + 1));
    return TRUE;
}

static VOID SvmBuildFastPolicy(
    _Out_ PSVM_FAST_POLICY policy,
    _In_opt_ const HVLAB_CONFIG_PROFILE* profile)
{
    RtlZeroMemory(policy, sizeof(*policy));
    if (!profile) {
        policy->Mode = HVLAB_CONFIG_MODE_EMULATED_STRICT;
        return;
    }

    policy->Mode = profile->Mode;
    policy->MsrRuleCount = profile->MsrRuleCount <= HVLAB_CONFIG_MAX_MSR_RULES
        ? profile->MsrRuleCount : HVLAB_CONFIG_MAX_MSR_RULES;
    policy->CpuidRuleCount = profile->CpuidRuleCount <= HVLAB_CONFIG_MAX_CPUID_RULES
        ? profile->CpuidRuleCount : HVLAB_CONFIG_MAX_CPUID_RULES;
    RtlCopyMemory(policy->MsrRules, profile->MsrRules,
                  policy->MsrRuleCount * sizeof(policy->MsrRules[0]));
    RtlCopyMemory(policy->CpuidRules, profile->CpuidRules,
                  policy->CpuidRuleCount * sizeof(policy->CpuidRules[0]));
}

// Copy active HIC identity MSR rules into the vCPU-local cache.
// Called only at PASSIVE_LEVEL while identity rules are stable.
static VOID SvmBuildIdentityMsrPolicy(_Inout_ PSVM_VCPU p)
{
    HvIdentityCopyMsrRulesForSvm(p->IdentityMsrRules,
                                 &p->IdentityMsrRuleCount);
}

static ULONG SvmValidateMsrpm(_In_reads_bytes_(0x4000) const UCHAR* bitmap)
{
    ULONG bitCount = 0;
    ULONG mask = 0;
    LONG offset;
    ULONG shift;

    for (ULONG i = 0; i < 0x4000U; ++i) {
        UCHAR value = bitmap[i];
        while (value != 0U) {
            bitCount += value & 1U;
            value >>= 1;
        }
    }

    offset = SvmMsrpmByteOffsetPhaseC(MSR_IA32_TSC);
    shift = (MSR_IA32_TSC & 3U) * 2U;
#if defined(HV_BISECT_TSC_ZERO) && !defined(HV_BISECT_NO_TSC_MSR)
    // HV_BISECT_TSC_ZERO: so o bit de LEITURA do TSC e' armado.
    if (offset >= 0 && (bitmap[offset] & (UCHAR)(1U << shift)) ==
                       (UCHAR)(1U << shift))
        mask |= HVLAB_MSR_TSC_INTERCEPT_TSC;
#else
    if (offset >= 0 && (bitmap[offset] & (UCHAR)(3U << shift)) ==
                       (UCHAR)(3U << shift))
        mask |= HVLAB_MSR_TSC_INTERCEPT_TSC;
#endif

    offset = SvmMsrpmByteOffsetPhaseC(MSR_IA32_APIC_BASE);
    shift = (MSR_IA32_APIC_BASE & 3U) * 2U;
    if (offset >= 0 && (bitmap[offset] & (UCHAR)(3U << shift)) ==
                       (UCHAR)(3U << shift))
        mask |= HVLAB_MSR_TSC_INTERCEPT_APIC_BASE;

    offset = SvmMsrpmByteOffsetPhaseC(MSR_AMD_EFER);
    shift = (MSR_AMD_EFER & 3U) * 2U;
    if (offset >= 0 && (bitmap[offset] & (UCHAR)(3U << shift)) ==
                       (UCHAR)(3U << shift))
        mask |= HVLAB_MSR_TSC_INTERCEPT_EFER;

#if defined(NESTED_PROBE_ENABLE)
    // Probe arma +4 bits (VM_CR rd/wr + VM_HSAVE_PA rd/wr) alem dos 6 base.
    // HV_BISECT_TSC_ZERO tira o write do TSC: 5 base (9 com probe).
#if defined(HV_BISECT_TSC_ZERO) && !defined(HV_BISECT_NO_TSC_MSR)
    if (bitCount == 9U && mask == HVLAB_MSR_TSC_REQUIRED_INTERCEPTS)
#else
    if (bitCount == 10U && mask == HVLAB_MSR_TSC_REQUIRED_INTERCEPTS)
#endif
#else
#if defined(HV_BISECT_TSC_ZERO) && !defined(HV_BISECT_NO_TSC_MSR)
    if (bitCount == 5U && mask == HVLAB_MSR_TSC_REQUIRED_INTERCEPTS)
#else
    if (bitCount == 6U && mask == HVLAB_MSR_TSC_REQUIRED_INTERCEPTS)
#endif
#endif
        mask |= HVLAB_MSR_TSC_VALIDATE_ONLY_REQUIRED;
    return mask;
}

VOID SvmBuildMsrpm(
    _Out_writes_bytes_(0x4000) PVOID msrpm,
    _In_reads_opt_(identityMsrRuleCount) const HVLAB_IDENTITY_MSR_RULE* identityMsrRules,
    _In_ ULONG identityMsrRuleCount)
{
    PUCHAR bitmap = (PUCHAR)msrpm;
    ULONG i;

    RtlZeroMemory(bitmap, 0x4000);
#if !defined(HV_BISECT_NO_TSC_MSR)
    // BISECT (HV_BISECT_NO_TSC_MSR=1): TSC/APIC_BASE passam nativos. EFER
    // permanece interceptado (illusion SVME=0 depende dele). Com TSC nativo
    // um WRMSR guest desloca o TSC real sem atualizar TscOffset — aceitavel
    // numa perna de bissecao, proibido em producao.
#if defined(HV_BISECT_TSC_ZERO)
    // BISECT (HV_BISECT_TSC_ZERO=1): TscOffset=0 fixo (ver SvmVcpuAlloc e
    // SvmPrepareLaunch) e WRMSR TSC passa NATIVO (sem write-intercept). O
    // read-intercept permanece e devolve host TSC + 0 — comportamento de
    // bare metal. Um WRMSR guest desloca o TSC real do core: aceitavel numa
    // perna de bissecao, proibido em producao.
    (VOID)SvmSetMsrIntercept(bitmap, MSR_IA32_TSC, TRUE, FALSE);
#else
    (VOID)SvmSetMsrIntercept(bitmap, MSR_IA32_TSC, TRUE, TRUE);
#endif
    (VOID)SvmSetMsrIntercept(bitmap, MSR_IA32_APIC_BASE, TRUE, TRUE);
#endif
    (VOID)SvmSetMsrIntercept(bitmap, MSR_AMD_EFER, TRUE, TRUE);

    // Fase 3: nao interceptamos MSRs SVM (VM_CR, HSAVE_PA, HWCR, etc.).
    // Em v0.30 esses MSRs passavam nativamente e o vgk inicializava.
    // Interceptar e shadow-los torna o ambiente inconsistente para o vgk.
#if defined(NESTED_PROBE_ENABLE)
    // NESTED_PROBE (Fase 5 etapa 1): intercepta VM_CR/VM_HSAVE_PA read+write.
    // O handler (SvmMsrShadowValue/SvmTryMsrShadowWrite) NUNCA aplica ao
    // hardware — shadow cru per-vCPU + ring. Sem este gate: comportamento
    // v0.32 inalterado (sem intercept).
    (VOID)SvmSetMsrIntercept(bitmap, MSR_AMD_VM_CR, TRUE, TRUE);
    (VOID)SvmSetMsrIntercept(bitmap, MSR_AMD_VM_HSAVE_PA, TRUE, TRUE);
#endif

    // Generic HIC identity MSR rules: only fully-masked (full-replace) rules
    // are armed.  Partial-mask rules would require reading the native MSR in
    // the VMEXIT hot path, which risks #GP on guest-controlled MSRs; leave
    // those unintercepted until a safe native-MSR read path exists.
    if (identityMsrRules) {
        for (i = 0; i < identityMsrRuleCount; ++i) {
            const HVLAB_IDENTITY_MSR_RULE* rule = &identityMsrRules[i];
            BOOLEAN interceptRead = FALSE;
            BOOLEAN interceptWrite = FALSE;

            if ((rule->Flags & HVLAB_IDENTITY_MSR_TRANSFORM_READ) != 0 &&
                rule->ReadMask == ~0ULL) {
                interceptRead = TRUE;
            }
            if ((rule->Flags & HVLAB_IDENTITY_MSR_TRANSFORM_WRITE) != 0 &&
                rule->WriteMask == ~0ULL) {
                interceptWrite = TRUE;
            }
            if (interceptRead || interceptWrite) {
                (VOID)SvmSetMsrIntercept(bitmap, rule->Msr,
                                         interceptRead, interceptWrite);
            }
        }
    }

    {
        ULONG validation = SvmValidateMsrpm(bitmap);
        InterlockedExchange(&g_PhaseDInterceptMask,
                            (LONG)(validation & HVLAB_MSR_TSC_REQUIRED_INTERCEPTS));
        InterlockedExchange(&g_PhaseDValidationMask, (LONG)validation);
    }
}

NTSTATUS SvmRebuildMsrpmForAllVcpus(
    _In_ const HVLAB_CONFIG_PROFILE* profile)
{
    for (ULONG i = 0; i < HV_MAX_CPUS; i++) {
        PVCPU vcpu = g_Hv.Vcpus[i];
        PSVM_VCPU p;
        if (!vcpu)
            continue;
        p = SVM_PRIV(vcpu);
        if (!p || !p->Msrpm)
            return STATUS_INVALID_DEVICE_STATE;
    }
    for (ULONG i = 0; i < HV_MAX_CPUS; i++) {
        PVCPU vcpu = g_Hv.Vcpus[i];
        if (vcpu) {
            PSVM_VCPU p = SVM_PRIV(vcpu);
            // FIX-R0(b): CPU residente tem o hardware lendo o MSRPM a cada
            // exit — reescrita in-place a partir de OUTRO cpu e uma janela de
            // bitmap rasgado. FastPolicy (por-valor, lido no exit) pode ser
            // atualizado; o bitmap vira dirty-flag consumida no proprio exit.
            LONG stage = g_Hv.ProbeStage[i];
            // Refresh the identity MSR policy from the active HIC profile before
            // rebuilding the MSRPM.  Safe: this loop runs at PASSIVE_LEVEL.
            SvmBuildIdentityMsrPolicy(p);
            if (stage == HVLAB_PHASEC_STAGE_RESIDENT ||
                stage == HVLAB_PHASEC_STAGE_EJECTING) {
                InterlockedExchange(&p->MsrpmDirty, 1);
            } else {
                SvmBuildMsrpm(p->Msrpm, p->IdentityMsrRules,
                              p->IdentityMsrRuleCount);
            }
            SvmBuildFastPolicy(&p->FastPolicy, profile);
        }
    }
    return STATUS_SUCCESS;
}

// ---------------------------------------------------------------------------
// vCPU alloc/free (PASSIVE only)
// Uses SVM_VCPU from hv_svm.h
// ---------------------------------------------------------------------------
NTSTATUS SvmVcpuAlloc(PVCPU vcpu)
{
    PSVM_VCPU p = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*p), HV_TAG_SVM);
    PHYSICAL_ADDRESS pa;
    PHYSICAL_ADDRESS maxPa;
    PHYSICAL_ADDRESS validationPa;
    volatile LONG64* validationPte = NULL;
    UINT64 validationEntry = 0;
    volatile LONG64* tpmPte = NULL;
    UINT64 tpmEntry = 0;
    UINT64 tpmControlArea;
    HV_MSR_TSC_POLICY msrTscPolicy;
    int svmInfo[4] = {0};

    if (!p)
        return STATUS_INSUFFICIENT_RESOURCES;
    RtlZeroMemory(p, sizeof(*p));
    RtlZeroMemory(&msrTscPolicy, sizeof(msrTscPolicy));
    HvPhaseDReadMsrTscPolicy(&msrTscPolicy);
#if defined(HV_BISECT_TSC_ZERO)
    // BISECT (HV_BISECT_TSC_ZERO=1): offset inicial SEMPRE 0 por vCPU,
    // ignorando a policy global. Sem write-intercept (SvmBuildMsrpm) o
    // DynamicTscOffset nunca muda durante a residencia.
    p->DynamicTscOffset = 0;
#else
    p->DynamicTscOffset = msrTscPolicy.TscOffset;
#endif
    p->MsrTscGeneration = msrTscPolicy.Generation;
    __cpuidex(svmInfo, 0x8000000A, 0);
    p->Nrips = (((UINT32)svmInfo[3] & CPUID_AMD_EDX_NRIPS) != 0U);

    // ExAllocatePool2 guarantees natural alignment, not a cache-line boundary.
    // Keep the raw allocation so the exposed profile buffer can be 64B aligned.
    p->ProfileAllocation = ExAllocatePool2(
        POOL_FLAG_NON_PAGED, sizeof(SVM_PROFILE_BUFFER) + 63U, HV_TAG_PROFILE);
    if (!p->ProfileAllocation)
        goto fail;
    p->Profile = (PSVM_PROFILE_BUFFER)
        (((ULONG_PTR)p->ProfileAllocation + 63U) & ~(ULONG_PTR)63U);
    RtlZeroMemory(p->Profile, sizeof(*p->Profile));
    p->Profile->Capacity = SVM_PROFILE_SAMPLE_LIMIT;
    SvmBuildFastPolicy(&p->FastPolicy, HvActiveConfigProfile());
    SvmBuildIdentityMsrPolicy(p);

    // VMCB (1 page, 4KB aligned)
    p->Vmcb = ExAllocatePool2(POOL_FLAG_NON_PAGED, PAGE_SIZE, HV_TAG_VMCB);
    if (!p->Vmcb)
        goto fail;
    RtlZeroMemory(p->Vmcb, PAGE_SIZE);
    pa = MmGetPhysicalAddress(p->Vmcb);
    p->VmcbPa = (UINT64)pa.QuadPart;

    // HSAVE area (1 page)
    p->HostSave = ExAllocatePool2(POOL_FLAG_NON_PAGED, PAGE_SIZE, HV_TAG_HSAVE);
    if (!p->HostSave)
        goto fail;
    RtlZeroMemory(p->HostSave, PAGE_SIZE);
    pa = MmGetPhysicalAddress(p->HostSave);
    p->HostSavePa = (UINT64)pa.QuadPart;

    // Build the complete NPT from a pre-allocated page-table pool.
    p->Npt = HvHalNptCreate();
    if (!p->Npt)
        goto fail;

    // Pre-split one controlled guest-code page only during an explicit NPF
    // validation run. Runtime handling restores it without allocating.
    if (vcpu->CpuIndex >= HV_MAX_CPUS)
        goto fail;
    SvmNptDisarmSlot(vcpu->CpuIndex);
    SvmNptDisarmTpmSlot(vcpu->CpuIndex);
    if (InterlockedCompareExchange(&g_NpfValidationMode, 0, 0) != 0) {
        validationPa = MmGetPhysicalAddress((PVOID)SvmAsmProbeGuest);
        if (!HvHalNptPrepareValidationPage(p->Npt,
                                           (UINT64)validationPa.QuadPart,
                                           &validationPte,
                                           &validationEntry))
            goto fail;
        InterlockedExchangePointer(&g_NptValidation[vcpu->CpuIndex].Pte,
                                   (PVOID)validationPte);
        InterlockedExchange64(&g_NptValidation[vcpu->CpuIndex].Entry,
                              (LONG64)validationEntry);
        InterlockedExchange64(
            &g_NptValidation[vcpu->CpuIndex].Gpa,
            (LONG64)((UINT64)validationPa.QuadPart & ~0xFFFULL));
    }
    if (HvHalTpmMonitoringEnabled()) {
        tpmControlArea = HvHalTpmControlAreaPa();
        if (!HvHalNptPrepareValidationPage(p->Npt, tpmControlArea,
                                           &tpmPte, &tpmEntry))
            goto fail;
        InterlockedExchangePointer(&g_TpmMonitoring[vcpu->CpuIndex].Pte,
                                   (PVOID)tpmPte);
        InterlockedExchange64(&g_TpmMonitoring[vcpu->CpuIndex].Entry,
                              (LONG64)tpmEntry);
        InterlockedExchange64(&g_TpmMonitoring[vcpu->CpuIndex].Gpa,
                              (LONG64)(tpmControlArea & ~0xFFFULL));
    }

    // R3 write-watch: defensivo (free ja disarma) + auto-arm se watch global
    // ativo — relaunch residente mantem o watch sem ioctl novo.
    SvmWatchDisarmSlot(vcpu->CpuIndex);
    if (InterlockedCompareExchange64(&g_WatchArmedGpa, 0, 0) != 0) {
        (VOID)SvmWatchArmSlot(vcpu, (UINT64)InterlockedCompareExchange64(
                                        &g_WatchArmedGpa, 0, 0));
    }

    maxPa.QuadPart = -1;
    p->Msrpm = MmAllocateContiguousMemory(0x4000, maxPa);
    if (!p->Msrpm)
        goto fail;
    SvmBuildMsrpm(p->Msrpm, p->IdentityMsrRules, p->IdentityMsrRuleCount);
    p->MsrpmPa = (UINT64)MmGetPhysicalAddress(p->Msrpm).QuadPart;

#if defined(PCI_SPOOF_ENABLE)
    if (HicPciSpoofEnabled()) {
        p->Iopm = MmAllocateContiguousMemory(HIC_PCI_SPOOF_IOPM_SIZE, maxPa);
        if (!p->Iopm)
            goto fail;
        HicPciSpoofConfigureIopm(p->Iopm, HIC_PCI_SPOOF_IOPM_SIZE);
        p->IopmPa = (UINT64)MmGetPhysicalAddress(p->Iopm).QuadPart;
    } else {
        p->Iopm = NULL;
        p->IopmPa = 0;
    }
#endif

    p->RootActive = FALSE;
    vcpu->BackendPrivate = p;
    InterlockedIncrement(&g_PhaseDActiveCpuCount);
    return STATUS_SUCCESS;

fail:
    SvmNptDisarmSlot(vcpu->CpuIndex);
    SvmNptDisarmTpmSlot(vcpu->CpuIndex);
    SvmWatchDisarmSlot(vcpu->CpuIndex);
    if (p->Msrpm)
        MmFreeContiguousMemory(p->Msrpm);
    if (p->Npt)
        HvHalNptDestroy(p->Npt);
    if (p->HostSave)
        ExFreePoolWithTag(p->HostSave, HV_TAG_HSAVE);
    if (p->Vmcb)
        ExFreePoolWithTag(p->Vmcb, HV_TAG_VMCB);
    if (p->ProfileAllocation)
        ExFreePoolWithTag(p->ProfileAllocation, HV_TAG_PROFILE);
    ExFreePoolWithTag(p, HV_TAG_SVM);
    return STATUS_INSUFFICIENT_RESOURCES;
}

VOID SvmVcpuFree(PVCPU vcpu)
{
    PSVM_VCPU p = SVM_PRIV(vcpu);
    if (!p) return;

    SvmNptDisarmSlot(vcpu->CpuIndex);
    SvmNptDisarmTpmSlot(vcpu->CpuIndex);
    SvmWatchDisarmSlot(vcpu->CpuIndex);
    if (p->Msrpm) MmFreeContiguousMemory(p->Msrpm);
#if defined(PCI_SPOOF_ENABLE)
    if (p->Iopm) MmFreeContiguousMemory(p->Iopm);
#endif
    if (p->Npt) HvHalNptDestroy(p->Npt);
    if (p->HostSave) ExFreePoolWithTag(p->HostSave, HV_TAG_HSAVE);
    if (p->Vmcb) ExFreePoolWithTag(p->Vmcb, HV_TAG_VMCB);
    if (p->ProfileAllocation)
        ExFreePoolWithTag(p->ProfileAllocation, HV_TAG_PROFILE);
    ExFreePoolWithTag(p, HV_TAG_SVM);
    vcpu->BackendPrivate = NULL;
    InterlockedDecrement(&g_PhaseDActiveCpuCount);
}

// ---------------------------------------------------------------------------
// Root mode entry/exit (run on target CPU via IPI)
// ---------------------------------------------------------------------------
UINT32 SvmRootEnter(PVCPU vcpu)
{
    PSVM_VCPU p = SVM_PRIV(vcpu);
    UINT64 enabledEfer;
    if (!p)
        return SVM_WORKER_NO_PRIVATE;
    if (p->RootActive)
        return SVM_WORKER_ROOT_VERIFY;

    if ((p->VmcbPa & (PAGE_SIZE - 1)) ||
        (p->HostSavePa & (PAGE_SIZE - 1)) ||
        (p->MsrpmPa & (PAGE_SIZE - 1))) {
        vcpu->LaunchError = SVM_LAUNCH_BAD_ALIGNMENT;
        return SVM_WORKER_BAD_PAGE;
    }

    // RootEnter owns only the per-CPU SVM state.  VMCB construction is done
    // once by SvmAsmLaunchGuest immediately before VMRUN; doing it here too
    // was the old double-initialization/zero return bug.
    p->OriginalEfer = __readmsr(MSR_AMD_EFER);
    p->OriginalHsavePa = __readmsr(MSR_AMD_VM_HSAVE_PA);
    // Hide SVM from the guest: EFER.SVME is shadowed to 0.  The hardware still
    // has SVME=1 in the host, but a guest RDMSR of EFER will not see it.
    p->ShadowEfer = p->OriginalEfer & ~EFER_SVME;
    p->ShadowApicBase = __readmsr(MSR_IA32_APIC_BASE);
    // Cache do HWCR nativo em PASSIVE (stack normal, SEH valido aqui) — o exit
    // path usa o shadow e nunca faz rdmsr (ver invariante em hv_svm.h).
    p->ShadowHwcr = __readmsr(MSR_K7_HWCR);
    // SOL #3: captura DRs do host nativo para restaurar no eject.
    p->HostDr0 = __readdr(0);
    p->HostDr1 = __readdr(1);
    p->HostDr2 = __readdr(2);
    p->HostDr3 = __readdr(3);
    p->HostDr6 = __readdr(6);
    p->HostDr7 = __readdr(7);
    InterlockedExchange64(&g_PhaseDLastShadowEfer, (LONG64)p->ShadowEfer);
    InterlockedExchange64(&g_PhaseDLastShadowApicBase,
                          (LONG64)p->ShadowApicBase);
    __writemsr(MSR_AMD_VM_HSAVE_PA, p->HostSavePa);
    if (__readmsr(MSR_AMD_VM_HSAVE_PA) != p->HostSavePa) {
        __writemsr(MSR_AMD_VM_HSAVE_PA, p->OriginalHsavePa);
        vcpu->LaunchError = SVM_LAUNCH_ROOT_MISMATCH;
        return SVM_WORKER_ROOT_VERIFY;
    }
    InterlockedExchange(&g_Hv.ProbeStage[vcpu->CpuIndex],
                        HVLAB_PHASEC_STAGE_HSAVE_INSTALLED);

    enabledEfer = p->OriginalEfer | EFER_SVME;
    __writemsr(MSR_AMD_EFER, enabledEfer);
    if (__readmsr(MSR_AMD_EFER) != enabledEfer) {
        __writemsr(MSR_AMD_EFER, p->OriginalEfer);
        __writemsr(MSR_AMD_VM_HSAVE_PA, p->OriginalHsavePa);
        vcpu->LaunchError = SVM_LAUNCH_ROOT_MISMATCH;
        return SVM_WORKER_ROOT_VERIFY;
    }
    InterlockedExchange(&g_Hv.ProbeStage[vcpu->CpuIndex],
                        HVLAB_PHASEC_STAGE_SVME_ENABLED);

    // Stealth: capture sanitized VM_CR now that SVME is enabled.  The guest
    // sees a bare-metal value that looks like SVM is fused off in BIOS:
    // SVME_DISABLE=1 (bit 4) and the lock key (bit 3) are set, matching
    // EFER.SVME=0 and CPUID.80000001.ECX[2]=0.
    p->ShadowVmCr = (__readmsr(MSR_AMD_VM_CR) | VM_CR_SVME_DISABLE) |
                    (1ULL << 3);
    InterlockedExchange64(&g_PhaseDLastShadowVmCr, (LONG64)p->ShadowVmCr);

    p->RootActive = TRUE;
    return 0;
}

UINT32 SvmLaunch(PVCPU vcpu)
{
    PSVM_VCPU p = SVM_PRIV(vcpu);
    if (!p || !p->RootActive)
        return SVM_WORKER_ROOT_VERIFY;

    // SvmAsmLaunchGuest returns only after the guest has ejected cleanly or
    // the initial VMRUN was rejected.  Its C preparation callback returns the
    // dedicated host stack, not a status code.
    if (SvmAsmLaunchGuest(vcpu))
        return 0;

    if (!vcpu->LaunchError)
        vcpu->LaunchError = SVM_WORKER_VMRUN_INVALID;
    return SVM_WORKER_VMRUN_INVALID;
}

VOID SvmEject(PVCPU vcpu)
{
    // Fase R1: deve rodar NO CPU alvo, em contexto guest (DPC do teardown).
    // O VMMCALL com magic de eject sai para o host; o NATIVE_RETURN restaura
    // o frame de SvmAsmEject e a execucao continua aqui, ja em modo nativo
    // (SvmPrepareNativeReturn ja limpou RootActive/EFER/HSAVE).
    PSVM_VCPU p = SVM_PRIV(vcpu);
    if (!p || !p->RootActive)
        return;
    SvmAsmEject(vcpu);
}

VOID SvmArmResidentLaunch(PVCPU vcpu)
{
    PSVM_VCPU p = SVM_PRIV(vcpu);
    if (p)
        p->ResidentLaunch = 1;
}

VOID SvmRootLeave(PVCPU vcpu)
{
    PSVM_VCPU p = SVM_PRIV(vcpu);
    if (!p || !p->RootActive) return;

    __writemsr(0xC0000117, p->OriginalHsavePa);
    __writemsr(0xC0000080, p->OriginalEfer);
    p->RootActive = FALSE;
}

// ---------------------------------------------------------------------------
// NPT page table management
// ---------------------------------------------------------------------------
static PVOID SvmNpBuildIdentity(VOID) { return (PVOID)HvHalNptCreate(); }
static VOID  SvmNpDestroy(PVOID np)   { HvHalNptDestroy((PEPT_STATE)np); }
static VOID  SvmNpInvalidate(PVCPU vcpu)
{
    PSVM_VCPU p = SVM_PRIV(vcpu);
    // H1-fix: full TLB invalidation (all ASIDs) after NPT changes.  Partial
    // ASID flush (0x03) has been observed to leave stale nested-TLB entries
    // on Zen5/Genoa/Turin, leading to 0x50 execute-NX in win32kfull.
    if (p) p->Vmcb->Control.TlbControl = SVM_TLB_FLUSH_ENTIRE;
}
static PEPT_STATE SvmGetEptState(PVCPU vcpu)
{
    PSVM_VCPU p = SVM_PRIV(vcpu);
    return p ? p->Npt : NULL;
}

// ---------------------------------------------------------------------------
// VMCB preparation (from svm.c, simplified for Phase C)
// ---------------------------------------------------------------------------
C_ASSERT(FIELD_OFFSET(SVM_VMCB, Control.NpEnable) == 0x090);
C_ASSERT(FIELD_OFFSET(SVM_VMCB, Control.NestedCr3) == 0x0B0);
C_ASSERT(FIELD_OFFSET(SVM_VMCB, State.Star) == 0x600);
C_ASSERT(FIELD_OFFSET(SVM_VMCB, State.Lstar) == 0x608);
C_ASSERT(FIELD_OFFSET(SVM_VMCB, State.Cstar) == 0x610);

static BOOLEAN SvmConfigureGuestTranslationControl(
    _Inout_ PSVM_VMCB vmcb,
    _In_ PSVM_VCPU privateState,
    _In_ PVCPU vcpu)
{
    vmcb->Control.GuestAsid = vcpu->VcpuId + 1;
    vmcb->Control.TlbControl = SVM_TLB_FLUSH_ENTIRE;
    vmcb->Control.NpEnable = 1ULL;
    vmcb->Control.NestedCr3 = privateState->Npt->Pml4Pa;

    return vmcb->Control.NpEnable == 1ULL &&
           vmcb->Control.NestedCr3 == privateState->Npt->Pml4Pa &&
           (vmcb->Control.NestedCr3 & (PAGE_SIZE - 1ULL)) == 0;
}

static VOID SvmConfigureGuestSystemCallState(
    _Inout_ PSVM_VMCB vmcb,
    _In_ PSVM_VCPU p)
{
    // Stealth is enforced via MSR intercept (RDMSR EFER returns ShadowEfer).
    // Keep SVME=1 in the VMCB guest state to avoid architectural mismatches
    // that can invalidate VMRUN or confuse the processor on early exits.
    vmcb->State.Efer = p->OriginalEfer | EFER_SVME | SVM_EFER_NXE;
    vmcb->State.Star = __readmsr(SVM_MSR_STAR);
    vmcb->State.Lstar = __readmsr(SVM_MSR_LSTAR);
    vmcb->State.Cstar = __readmsr(SVM_MSR_CSTAR);
    vmcb->State.Sfmask = __readmsr(SVM_MSR_SFMASK);
    vmcb->State.KernelGsBase = __readmsr(SVM_MSR_KERNEL_GS_BASE);
    vmcb->State.SysenterCs = __readmsr(SVM_MSR_SYSENTER_CS);
    vmcb->State.SysenterEsp = __readmsr(SVM_MSR_SYSENTER_ESP);
    vmcb->State.SysenterEip = __readmsr(SVM_MSR_SYSENTER_EIP);
}

UINT64 SvmPrepareLaunch(PVCPU vcpu, UINT64 guestRsp, UINT64 guestRip)
{
    PSVM_VCPU p = SVM_PRIV(vcpu);
    if (!p || !p->RootActive || !p->Npt ||
        p->Npt->Pml4Pa == 0 ||
        (p->Npt->Pml4Pa & (PAGE_SIZE - 1ULL)) != 0) {
        if (vcpu)
            vcpu->LaunchError = SVM_LAUNCH_BAD_ALIGNMENT;
        return 0;
    }

    RtlZeroMemory(p->Vmcb, PAGE_SIZE);
    SvmAsmVmSave(p->VmcbPa);

    PSVM_VMCB vmcb = p->Vmcb;

    // CPUID uses the existing root handler. MSR protection intercepts EFER,
    // IA32_APIC_BASE, IA32_TSC, and SVM-related MSRs for stealth; the MSRPM
    // is built by SvmBuildMsrpm and may also include identity-profile rules.
#if defined(HV_BISECT_NO_CPUID)
    // BISECT: sem intercept de CPUID — guest ve CPUID 100% nativo (sem
    // sanitize de leaf 1/0x40000000, sem regras HIC). SvmShadowSetCpuidIntercept
    // tambem e' neutralizado sob esta flag (shadow.c).
    vmcb->Control.InterceptMisc1 = SVM_INTERCEPT1_MSR_PROT;
#else
    vmcb->Control.InterceptMisc1 = SVM_INTERCEPT1_CPUID |
                                   SVM_INTERCEPT1_MSR_PROT;
#endif
    vmcb->Control.InterceptMisc2 = SVM_INTERCEPT2_VMRUN |
                                   SVM_INTERCEPT2_VMMCALL;
#if defined(NESTED_PROBE_ENABLE) && !defined(HV_BISECT_NO_PROBE_INSTR)
    // NESTED_PROBE: intercepts temporarios de observacao. Os exits caem no
    // case gated do fast dispatcher (log no ring + falha controlada atual).
    // SKINIT NUNCA e' executado.
    // BISECT (HV_BISECT_NO_PROBE_INSTR=1): nao arma VMLOAD/VMSAVE/STGI/CLGI/
    // SKINIT. Os bits MSR do probe (VM_CR/HSAVE_PA em SvmBuildMsrpm) ficam.
    vmcb->Control.InterceptMisc2 |= SVM_INTERCEPT2_VMLOAD |
                                    SVM_INTERCEPT2_VMSAVE |
                                    SVM_INTERCEPT2_STGI |
                                    SVM_INTERCEPT2_CLGI |
                                    SVM_INTERCEPT2_SKINIT;
#endif
    // R1 0x50 hunt: #PF intercept DESLIGADO na bissecao E3 — a doenca raiz
    // (dumps 1-2) pre-existe ao intercept; ligar adiciona risco de injecao
    // errada. O case SVM_EXIT_EXCEPTION_PF fica pronto p/ reuso cirurgico.
    // FIX-R3h: #DB intercept DESLIGADO no template tambem — o rearm por
    // TF+#DB foi ABOLIDO (5 vazamentos 0x3B). O case SVM_EXIT_EXCEPTION_DB
    // permanece como rede de seguranca inerte (nunca dispara sem TF).
    vmcb->Control.InterceptExceptions = 0;
    if (!SvmConfigureGuestTranslationControl(vmcb, p, vcpu)) {
        vcpu->LaunchError = SVM_WORKER_BAD_PAGE;
        return 0;
    }
    vmcb->Control.CleanBits = 0;
    vmcb->Control.MsrpmBasePa = p->MsrpmPa;
#if defined(PCI_SPOOF_ENABLE)
    if (p->Iopm && p->IopmPa != 0) {
        vmcb->Control.IopmBasePa = p->IopmPa;
        vmcb->Control.InterceptMisc1 |= SVM_INTERCEPT1_IOIO_PROT;
    }
#endif
    {
        UINT64 programBegin = __rdtsc();
        UINT64 programEnd;
        LONG sampleIndex;

#if defined(HV_BISECT_TSC_ZERO)
        // BISECT (HV_BISECT_TSC_ZERO=1): TscOffset=0 fixo — guest TSC ==
        // host TSC, sem depender de DynamicTscOffset.
        vmcb->Control.TscOffset = 0;
#else
        vmcb->Control.TscOffset = (UINT64)p->DynamicTscOffset;
#endif
        _mm_lfence();
        programEnd = __rdtsc();
        InterlockedExchange64(&g_PhaseDLastVmcbTscOffset,
                              (LONG64)vmcb->Control.TscOffset);
        InterlockedIncrement64(&g_PhaseDVcpuPrepareCount);
        if ((INT64)vmcb->Control.TscOffset == p->DynamicTscOffset) {
            InterlockedOr(&g_PhaseDValidationMask,
                          HVLAB_MSR_TSC_VALIDATE_VMCB_OFFSET);
        }
        sampleIndex = InterlockedIncrement(&g_PhaseDSampleCount) - 1;
        g_PhaseDProgramCycles[(ULONG)sampleIndex % HVLAB_MSR_TSC_MAX_SAMPLES] =
            programEnd - programBegin;
    }

    SVM_DTR gdtr = {0}, idtr = {0};
    _sgdt(&gdtr);
    __sidt(&idtr);
    SvmFillFlatSegment(&vmcb->State.Cs, SvmAsmReadCs(), FALSE);
    SvmFillFlatSegment(&vmcb->State.Ss, SvmAsmReadSs(), TRUE);
    SvmFillFlatSegment(&vmcb->State.Ds, SvmAsmReadDs(), FALSE);
    SvmFillFlatSegment(&vmcb->State.Es, SvmAsmReadEs(), FALSE);

    if (!SvmIsValidAttr(vmcb->State.Cs.Attributes) ||
        !(vmcb->State.Cs.Attributes & SVM_ATTR_CODE64_L)) {
        vcpu->LaunchError = 0xB105;
        return 0;
    }
    if (!SvmIsValidAttr(vmcb->State.Ss.Attributes)) {
        vcpu->LaunchError = 0xB106;
        return 0;
    }
    vmcb->State.Gdtr.Limit = gdtr.Limit;
    vmcb->State.Gdtr.Base = gdtr.Base;
    vmcb->State.Idtr.Limit = idtr.Limit;
    vmcb->State.Idtr.Base = idtr.Base;
    vmcb->State.Cpl = 0;

    SvmConfigureGuestSystemCallState(vmcb, p);
    vmcb->State.Cr4 = __readcr4();
    p->HostCr3 = __readcr3();
    if (p->HostCr3 == 0) {
        vcpu->LaunchError = SVM_LAUNCH_RESTORE_CR3_INVALID;
        return 0;
    }
    vmcb->State.Cr3 = p->HostCr3;
    vmcb->State.Cr0 = __readcr0();
    vmcb->State.Dr7 = __readdr(7);
    vmcb->State.Dr6 = __readdr(6);
    vmcb->State.Rflags = __readeflags() | 2ULL;

    if (p->ResidentLaunch) {
        // Fase R1: guest continuation — o guest nasce em SvmGuestEntry, que
        // desempilha o frame de 15 GPRs e retorna ao worker como guest.
        // O CPU fica residente ate um eject via SVM_HV_HCALL_EJECT.
        vmcb->State.Rip = guestRip;
        p->ResidentActive = 1;
    } else {
        vmcb->State.Rip = InterlockedCompareExchange(&g_TpmValidationMode, 0, 0) != 0
            ? (UINT64)SvmTpmProbeGuest
            : (UINT64)SvmAsmProbeGuest;
    }
    vmcb->State.Rsp = guestRsp;
    vmcb->State.Rax = 0;
    vmcb->State.Cr2 = __readcr2();
    vmcb->State.GPat = __readmsr(0x277);

    p->InitialRip = vmcb->State.Rip;
    p->InitialRsp = vmcb->State.Rsp;
    p->InitialEfer = vmcb->State.Efer;
    p->InitialCsAttrib = vmcb->State.Cs.Attributes;
    vmcb->State.DbgCtl = 0;

    // guestRsp is the saved native register frame prepared by the asm stub.
    // It is used by both launch-fail and normal native-return paths.
    vcpu->EjectRsp = guestRsp;
    vcpu->EjectRip = 0;

    // Keep an immutable descriptor at the aligned top of the dedicated host
    // stack.  The VMEXIT stub never follows SVM_VCPU layout offsets.
    UINT64 hostTop = (UINT64)vcpu->HostStack + HV_HOST_STACK_SIZE;
    UINT64 hostRsp = (hostTop & ~0xFULL) - sizeof(SVM_HOST_DESCRIPTOR);
    PSVM_HOST_DESCRIPTOR host = (PSVM_HOST_DESCRIPTOR)hostRsp;
    host->VmcbPa = p->VmcbPa;
    host->Vcpu = vcpu;
    host->Profile = p->Profile;
    host->Reserved = 0;

    // Arm one precomputed PTE only for an explicit NPF validation run.  Normal
    // guest processing does not incur the controlled validation intercept.
    if (InterlockedCompareExchange(&g_NpfValidationMode, 0, 0) != 0) {
        PSVM_NPT_VALIDATION_SLOT slot = &g_NptValidation[vcpu->CpuIndex];
        volatile LONG64* pte = (volatile LONG64*)
            InterlockedCompareExchangePointer(&slot->Pte, NULL, NULL);
        LONG64 entry = InterlockedCompareExchange64(&slot->Entry, 0, 0);
        LONG64 disabled = entry & ~(LONG64)SVM_NPT_PRESENT;

        if (!pte || (entry & (LONG64)SVM_NPT_PRESENT) == 0 ||
            InterlockedCompareExchange64(pte, disabled, entry) != entry) {
            vcpu->LaunchError = SVM_WORKER_BAD_PAGE;
            return 0;
        }
        InterlockedExchange(&slot->Armed, 1);
    }
    if (InterlockedCompareExchange(&g_TpmValidationMode, 0, 0) != 0) {
        PSVM_NPT_VALIDATION_SLOT slot = &g_TpmMonitoring[vcpu->CpuIndex];
        volatile LONG64* pte = (volatile LONG64*)
            InterlockedCompareExchangePointer(&slot->Pte, NULL, NULL);
        LONG64 entry = InterlockedCompareExchange64(&slot->Entry, 0, 0);
        LONG64 disabled = entry & ~(LONG64)SVM_NPT_PRESENT;

        if (!pte || (entry & (LONG64)SVM_NPT_PRESENT) == 0 ||
            InterlockedCompareExchange64(pte, disabled, entry) != entry) {
            vcpu->LaunchError = SVM_WORKER_BAD_PAGE;
            return 0;
        }
        InterlockedExchange(&slot->Armed, 1);
    }

    p->VmrunCount++;
    InterlockedIncrement64(&g_Hv.VmEntryCount);
    InterlockedExchange(&g_Hv.ProbeStage[vcpu->CpuIndex],
                        HVLAB_PHASEC_STAGE_PRE_VMRUN);
    return hostRsp;
}

static VOID SvmRecordRestoreLatency(ULONG cpu, UINT64 startTsc)
{
    if (cpu >= HV_MAX_CPUS)
        return;

    UINT64 latency = HvTelemetryNow() - startTsc;
    if (g_Hv.PerCpuRestoreLatencyMinCycles[cpu] == 0 ||
        latency < g_Hv.PerCpuRestoreLatencyMinCycles[cpu])
        g_Hv.PerCpuRestoreLatencyMinCycles[cpu] = latency;
    if (latency > g_Hv.PerCpuRestoreLatencyMaxCycles[cpu])
        g_Hv.PerCpuRestoreLatencyMaxCycles[cpu] = latency;
    g_Hv.PerCpuRestoreLatencySumCycles[cpu] += latency;
}

BOOLEAN SvmPrepareNativeReturn(PVCPU vcpu)
{
    PSVM_VCPU p = vcpu ? SVM_PRIV(vcpu) : NULL;
    UINT64 restoreStartTsc = HvTelemetryNow();
    UINT32 cpu = vcpu ? vcpu->CpuIndex : HV_MAX_CPUS;
    SVM_RESTORE_STATUS restoreStatus = SvmRestoreInvalidArgument;

    if (cpu < HV_MAX_CPUS)
        InterlockedIncrement64(&g_Hv.PerCpuRestoreAttemptCount[cpu]);

    if (!p || !p->Vmcb || cpu >= HV_MAX_CPUS)
        goto fail;

    InterlockedExchange(&g_Hv.ProbeStage[cpu],
                        HVLAB_PHASEC_STAGE_RESTORE_BEGIN);
    p->LastRestoreStatus = SvmRestoreSuccess;

    // VMEXIT already restored host state from HSAVE.  Loading the VMCB here
    // would load guest state back into the native context, including guest CR3.
    if (p->HostCr3 == 0) {
        restoreStatus = SvmRestoreInvalidHostCr3;
        vcpu->LaunchError = SVM_LAUNCH_RESTORE_CR3_INVALID;
        goto fail;
    }

    // Fase R1 fix (0x1A 0x3453): em launch residente, HostCr3 foi capturado no
    // contexto do processo launcher (hvctl), que MORRE durante a residencia.
    // O eject roda via DPC em contexto arbitrario — o CR3 corrente e o de um
    // processo VIVO e e o correto. Reescrever o CR3 stale revive page tables
    // de processo morto: teardown falha com refs pendentes (0x1A 0x3453) ou
    // vira UAF ativo. O repair so faz sentido no modo probe temporario, onde
    // o retorno acontece no mesmo contexto do launch.
    if (!p->ResidentLaunch && __readcr3() != p->HostCr3) {
        restoreStatus = SvmRestoreCr3Mismatch;
        InterlockedIncrement64(&g_Hv.PerCpuCr3MismatchCount[cpu]);
        __writecr3(p->HostCr3);
        InterlockedIncrement64(&g_Hv.PerCpuCr3RepairCount[cpu]);
        if (__readcr3() != p->HostCr3) {
            restoreStatus = SvmRestoreCr3RepairFailed;
            vcpu->LaunchError = SVM_LAUNCH_RESTORE_CR3_FAILED;
            goto fail;
        }
    }

    // Keep HSAVE installed until GIF is enabled and EFER is restored.  IF is
    // forced low across this narrow window; a failure never returns normally.
    __writemsr(MSR_AMD_VM_HSAVE_PA, p->OriginalHsavePa);
    if (__readmsr(MSR_AMD_VM_HSAVE_PA) != p->OriginalHsavePa) {
        restoreStatus = SvmRestoreHsaveFailed;
        vcpu->LaunchError = SVM_LAUNCH_RESTORE_HSAVE_FAILED;
        goto fail;
    }

    _disable();
    SvmAsmStgi();

    __writemsr(MSR_AMD_EFER, p->OriginalEfer);
    if (__readmsr(MSR_AMD_EFER) != p->OriginalEfer) {
        restoreStatus = SvmRestoreEferFailed;
        vcpu->LaunchError = SVM_LAUNCH_RESTORE_EFER_FAILED;
        goto fail;
    }

    // SOL #3: restaura DRs do host nativo (HSAVE nao os salva; sem isto o
    // Windows herda DR0-3/6/7 do ultimo guest -> #DB fora de contexto).
    __writedr(0, p->HostDr0);
    __writedr(1, p->HostDr1);
    __writedr(2, p->HostDr2);
    __writedr(3, p->HostDr3);
    __writedr(6, p->HostDr6);
    __writedr(7, p->HostDr7);

    p->LastRestoreStatus = SvmRestoreSuccess;
    p->RootActive = FALSE;
    p->ResidentActive = 0;   // Fase R1: voltou ao nativo; frames de novo validos
    p->ResidentLaunch = 0;
    InterlockedIncrement64(&g_Hv.PerCpuRestoreSuccessCount[cpu]);
    SvmRecordRestoreLatency(cpu, restoreStartTsc);
    InterlockedExchange(&g_Hv.ProbeStage[cpu],
                        HVLAB_PHASEC_STAGE_RESTORE_DONE);
    return TRUE;

fail:
    if (p) {
        p->LastRestoreStatus = restoreStatus;
        if (!vcpu->LaunchError)
            vcpu->LaunchError = (UINT32)restoreStatus;
    }
    if (cpu < HV_MAX_CPUS) {
        InterlockedIncrement64(&g_Hv.PerCpuRestoreFailureCount[cpu]);
        SvmRecordRestoreLatency(cpu, restoreStartTsc);
        InterlockedExchange(&g_Hv.ProbeStage[cpu],
                            HVLAB_PHASEC_STAGE_FAILED);
    }
    return FALSE;
}

__declspec(noreturn)
VOID SvmRestorePanic(PVCPU vcpu, UINT64 hostRflags)
{
    PSVM_VCPU p = vcpu ? SVM_PRIV(vcpu) : NULL;

    UINT64 currentCr3 = __readcr3();
    UINT64 currentEfer = __readmsr(MSR_AMD_EFER);
    UINT64 currentHsave = __readmsr(MSR_AMD_VM_HSAVE_PA);
    UINT32 status = p ? p->LastRestoreStatus : SvmRestoreInvalidArgument;

    UNREFERENCED_PARAMETER(hostRflags);
    UNREFERENCED_PARAMETER(currentEfer);
    UNREFERENCED_PARAMETER(currentHsave);

    KdPrint(("HvCore/SVM PANIC: restore failed cpu=%lu status=%u "
             "cr3=%llx hostcr3=%llx hostrflags=%llx efer=%llx hsave=%llx\\n",
             vcpu ? vcpu->CpuIndex : HV_MAX_CPUS, status, currentCr3,
             p ? p->HostCr3 : 0, hostRflags, currentEfer, currentHsave));
    if (p && p->Vmcb) {
        KdPrint(("HvCore/SVM PANIC: VMCB rip=%llx rsp=%llx rflags=%llx "
                 "cr0=%llx cr3=%llx cr4=%llx exit=%llx info1=%llx info2=%llx\\n",
                 p->Vmcb->State.Rip, p->Vmcb->State.Rsp,
                 p->Vmcb->State.Rflags, p->Vmcb->State.Cr0,
                 p->Vmcb->State.Cr3, p->Vmcb->State.Cr4,
                 p->Vmcb->Control.ExitCode, p->Vmcb->Control.ExitInfo1,
                 p->Vmcb->Control.ExitInfo2));
    }

    KeBugCheckEx(MANUALLY_INITIATED_CRASH, 0x53564D52, status,
                 currentCr3, p ? p->HostCr3 : 0);
    __assume(0);
}

#if defined(NESTED_PROBE_ENABLE)
// ===========================================================================
// NESTED_PROBE (Fase 5 etapa 1) — sonda de OBSERVACAO do init do vgk.
// So existe com /DNESTED_PROBE_ENABLE=1. Sem o gate, NADA aqui e compilado:
// MSRPM, intercepts e handlers ficam bit-a-bit iguais a v0.32.
//
// O que a sonda faz:
//   1. MSRPM passa a interceptar VM_CR (0xC0010114) e VM_HSAVE_PA
//      (0xC0010117) read+write. WRMSR NUNCA chega ao hardware (VM_CR.LOCK
//      trava SVM ate reboot; HSAVE_PA desalinhado = #GP real): o valor vai
//      para shadow cru per-vCPU (init 0) e o RDMSR devolve o shadow.
//   2. SVM_EXIT_VMRUN: antes do caminho atual de falha (LAUNCH_FAIL, que e
//      preservado), despeja o VMCB12 apontado pelo RAX do guest (NPT 1:1 =>
//      GPA=PA), gated por MmIsAddressValid + range RAM cacheado + SEH.
//   3. Intercepts temporarios VMLOAD/VMSAVE/STGI/CLGI/SKINIT: loga no ring e
//      segue o caminho de falha controlada atual. SKINIT NUNCA executa.
//   4. CPUID 0x80000001/0x8000000A: loga leaf + regs retornados (rate-limit).
//   5. Ring 256 entradas estaticas; flush p/ C:\hvstack_v2\logs\svm-probe.log
//      via work item PASSIVE (>128 pendentes) + flush sincrono no stop/unload.
//
// Layout do ring (48B/entrada):
//   Tsc  = RDTSC no exit
//   Cpu  = indice do vCPU (0xFFFFFFFF = contexto de sistema)
//   Code = SVM_PROBE_CODE_*
//   A..D = payload dependente do code (ver cada SvmProbeRecord call-site)
// ===========================================================================
#define SVM_PROBE_RING_CAPACITY     256U
#define SVM_PROBE_FLUSH_THRESHOLD   128U
#define SVM_PROBE_PHYS_RANGE_MAX    32U
#define SVM_PROBE_VMRUN_DUMP_LIMIT  4    // dumps completos de VMCB12 por vCPU
#define SVM_PROBE_CPUID_LOG_LIMIT   64   // entradas de CPUID por leaf (global)

#define SVM_PROBE_CODE_VMCB12_HDR    1U  // A=vmrunCount B=vmcb12Gpa C=rip D=readStatus
#define SVM_PROBE_CODE_VMCB12_FIELD  2U  // A=fieldId B=value
#define SVM_PROBE_CODE_INSTR         3U  // A=exitCode B=rip C=guestRax
#define SVM_PROBE_CODE_MSR_READ      4U  // A=msr B=valor devolvido C=rip
#define SVM_PROBE_CODE_MSR_WRITE     5U  // A=msr B=valor escrito (NAO aplicado) C=rip
#define SVM_PROBE_CODE_CPUID         6U  // A=leaf|subleaf<<32 B=eax|ebx<<32 C=ecx|edx<<32 D=rip
#define SVM_PROBE_CODE_VMRUN_SUMMARY 7U  // A=vmrunCount B=vmcb12Gpa C=rip (pos dump-limit)
#define SVM_PROBE_CODE_MARKER        8U  // A=markerId (1=init 2=stop-flush 3=shutdown)

// IDs de campo do dump VMCB12 (A da entrada VMCB12_FIELD)
#define SVM_PROBE_F_INTERCEPT_MISC1   1U
#define SVM_PROBE_F_INTERCEPT_MISC2   2U
#define SVM_PROBE_F_EXCEPTIONS        3U
#define SVM_PROBE_F_IOPM_BASE_PA      4U
#define SVM_PROBE_F_MSRPM_BASE_PA     5U
#define SVM_PROBE_F_TSC_OFFSET        6U
#define SVM_PROBE_F_GUEST_ASID        7U
#define SVM_PROBE_F_TLB_CONTROL       8U
#define SVM_PROBE_F_VINTR_CTRL        9U   // int_ctl (offset 0x60)
#define SVM_PROBE_F_EVENT_INJ        10U
#define SVM_PROBE_F_NP_ENABLE        11U   // resposta da pergunta decisiva: nNPT?
#define SVM_PROBE_F_EFER             12U
#define SVM_PROBE_F_CR0              13U
#define SVM_PROBE_F_CR4              14U
#define SVM_PROBE_F_ENTRY_RIP        15U

// SKINIT real e' 0x86 (hv_svm.h define 0x87, que na AMD e' RDTSCP — header
// nao e' tocado nesta fase; cobrimos os dois valores no dispatcher).
#define SVM_PROBE_EXIT_SKINIT_REAL   0x86ULL

#pragma pack(push, 1)
// Layout unificado com a ABI (hvlab_ioctl.h, HVLAB_PROBE_ENTRY) — o drain por
// IOCTL devolve as entradas cruas, sem conversao.
typedef HVLAB_PROBE_ENTRY SVM_PROBE_ENTRY, *PSVM_PROBE_ENTRY;
#pragma pack(pop)
C_ASSERT(sizeof(SVM_PROBE_ENTRY) == 48);

static SVM_PROBE_ENTRY g_ProbeRing[SVM_PROBE_RING_CAPACITY];
static volatile LONG64 g_ProbeWriteIndex;   // total de registros (monotonico)
static volatile LONG64 g_ProbeFlushIndex;   // total ja despejado em arquivo
static volatile LONG g_ProbeOverflow;       // 1 = produtor passou do flush
static volatile LONG g_ProbeStopping;       // 1 = nao agenda mais work item
static volatile LONG g_ProbeCpuidLogCount[2]; // [0]=0x80000001 [1]=0x8000000A
static PHYSICAL_MEMORY_RANGE g_ProbePhysRanges[SVM_PROBE_PHYS_RANGE_MAX];
static ULONG g_ProbePhysRangeCount;
static volatile LONG g_ProbePhysRangesReady;
static LONG g_ProbeDirTried;                // criacao de diretorio: 1 tentativa

static const char* SvmProbeCodeName(_In_ ULONG code)
{
    switch (code) {
    case SVM_PROBE_CODE_VMCB12_HDR:    return "VMCB12_HDR";
    case SVM_PROBE_CODE_VMCB12_FIELD:  return "VMCB12_FLD";
    case SVM_PROBE_CODE_INSTR:         return "INSTR";
    case SVM_PROBE_CODE_MSR_READ:      return "MSR_RD";
    case SVM_PROBE_CODE_MSR_WRITE:     return "MSR_WR";
    case SVM_PROBE_CODE_CPUID:         return "CPUID";
    case SVM_PROBE_CODE_VMRUN_SUMMARY: return "VMRUN_SUM";
    case SVM_PROBE_CODE_MARKER:        return "MARKER";
    default:                           return "????";
    }
}

static VOID SvmProbeFlushToFile(VOID);

// Produtor unico por slot via Interlocked; roda em qualquer IRQL, sem alloc.
static VOID SvmProbeRecord(
    _In_ ULONG cpu,
    _In_ ULONG code,
    _In_ UINT64 a,
    _In_ UINT64 b,
    _In_ UINT64 c,
    _In_ UINT64 d)
{
    LONG64 idx = InterlockedIncrement64(&g_ProbeWriteIndex) - 1;
    LONG64 flushed = InterlockedCompareExchange64(&g_ProbeFlushIndex, 0, 0);
    PSVM_PROBE_ENTRY e =
        &g_ProbeRing[(ULONG)idx & (SVM_PROBE_RING_CAPACITY - 1U)];

    e->Tsc = __rdtsc();
    e->Cpu = cpu;
    e->Code = code;
    e->A = a;
    e->B = b;
    e->C = c;
    e->D = d;

    if ((idx - flushed) >= (LONG64)SVM_PROBE_RING_CAPACITY)
        InterlockedExchange(&g_ProbeOverflow, 1);

    // PROBE-PULL (v0.40): NUNCA agendar work item aqui — IoQueueWorkItem a
    // partir do vmexit (root mode, GIF=0) foi a causa raiz dos freezes
    // pre-v0.36. O ring so' e' drenado por pull: IOCTL HVLAB_IOCTL_PROBE_DUMP
    // (PASSIVE, contexto do chamador) ou flush sincrono no stop/unload.
}

// Garante C:\hvstack_v2\logs (uma tentativa por boot; falha nao e' fatal).
static VOID SvmProbeEnsureLogDir(VOID)
{
    static const UNICODE_STRING dir1 =
        RTL_CONSTANT_STRING(L"\\DosDevices\\C:\\hvstack_v2");
    static const UNICODE_STRING dir2 =
        RTL_CONSTANT_STRING(L"\\DosDevices\\C:\\hvstack_v2\\logs");
    OBJECT_ATTRIBUTES oa;
    IO_STATUS_BLOCK iosb;
    HANDLE h;

    if (InterlockedExchange(&g_ProbeDirTried, 1) != 0)
        return;

    InitializeObjectAttributes(&oa, (PUNICODE_STRING)&dir1,
                               OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE,
                               NULL, NULL);
    if (NT_SUCCESS(ZwCreateFile(&h, FILE_LIST_DIRECTORY | SYNCHRONIZE, &oa,
                                &iosb, NULL, FILE_ATTRIBUTE_DIRECTORY,
                                FILE_SHARE_READ | FILE_SHARE_WRITE,
                                FILE_OPEN_IF,
                                FILE_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT,
                                NULL, 0))) {
        ZwClose(h);
    }
    InitializeObjectAttributes(&oa, (PUNICODE_STRING)&dir2,
                               OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE,
                               NULL, NULL);
    if (NT_SUCCESS(ZwCreateFile(&h, FILE_LIST_DIRECTORY | SYNCHRONIZE, &oa,
                                &iosb, NULL, FILE_ATTRIBUTE_DIRECTORY,
                                FILE_SHARE_READ | FILE_SHARE_WRITE,
                                FILE_OPEN_IF,
                                FILE_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT,
                                NULL, 0))) {
        ZwClose(h);
    }
}

// Drain do ring p/ svm-probe.log (append). PASSIVE_LEVEL apenas.
static VOID SvmProbeFlushToFile(VOID)
{
    static const UNICODE_STRING logPath = RTL_CONSTANT_STRING(
        L"\\DosDevices\\C:\\hvstack_v2\\logs\\svm-probe.log");
    OBJECT_ATTRIBUTES oa;
    IO_STATUS_BLOCK iosb;
    HANDLE file = NULL;
    NTSTATUS status;
    LONG64 lo, hi;

    if (KeGetCurrentIrql() != PASSIVE_LEVEL)
        return;

    InitializeObjectAttributes(&oa, (PUNICODE_STRING)&logPath,
                               OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE,
                               NULL, NULL);
    status = ZwCreateFile(&file, FILE_APPEND_DATA | SYNCHRONIZE, &oa, &iosb,
                          NULL, FILE_ATTRIBUTE_NORMAL,
                          FILE_SHARE_READ | FILE_SHARE_WRITE, FILE_OPEN_IF,
                          FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE,
                          NULL, 0);
    if (status == STATUS_OBJECT_PATH_NOT_FOUND) {
        SvmProbeEnsureLogDir();
        status = ZwCreateFile(&file, FILE_APPEND_DATA | SYNCHRONIZE, &oa,
                              &iosb, NULL, FILE_ATTRIBUTE_NORMAL,
                              FILE_SHARE_READ | FILE_SHARE_WRITE, FILE_OPEN_IF,
                              FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE,
                              NULL, 0);
    }
    if (!NT_SUCCESS(status)) {
        KdPrint(("HvCore/PROBE: flush open failed 0x%08X\n", status));
        return;
    }

    hi = InterlockedCompareExchange64(&g_ProbeWriteIndex, 0, 0);
    lo = InterlockedCompareExchange64(&g_ProbeFlushIndex, 0, 0);
    if ((hi - lo) > (LONG64)SVM_PROBE_RING_CAPACITY) {
        lo = hi - (LONG64)SVM_PROBE_RING_CAPACITY;  // janela perdida
        InterlockedExchange(&g_ProbeOverflow, 1);
    }

    if (InterlockedCompareExchange(&g_ProbeOverflow, 0, 0) != 0) {
        CHAR line[96];
        RtlStringCchPrintfA(line, sizeof(line),
            "!!! OVERFLOW tsc=%llu writeIdx=%lld flushIdx=%lld\r\n",
            __rdtsc(), hi, lo);
        ZwWriteFile(file, NULL, NULL, NULL, &iosb,
                    line, (ULONG)strlen(line), NULL, NULL);
        InterlockedExchange(&g_ProbeOverflow, 0);
    }

    for (; lo < hi; ++lo) {
        const SVM_PROBE_ENTRY* e =
            &g_ProbeRing[(ULONG)lo & (SVM_PROBE_RING_CAPACITY - 1U)];
        CHAR line[192];
        RtlStringCchPrintfA(line, sizeof(line),
            "%016llx cpu=%02u %-10s a=%016llx b=%016llx c=%016llx d=%016llx\r\n",
            e->Tsc, e->Cpu, SvmProbeCodeName(e->Code),
            e->A, e->B, e->C, e->D);
        ZwWriteFile(file, NULL, NULL, NULL, &iosb,
                    line, (ULONG)strlen(line), NULL, NULL);
    }
    InterlockedExchange64(&g_ProbeFlushIndex, hi);
    ZwClose(file);
}

// PROBE-PULL (v0.40): drain do ring por IOCTL (PASSIVE_LEVEL, contexto do
NTSTATUS SvmProbeDumpIoctl(
    _Inout_ PVOID Buffer,
    _In_ ULONG InLen,
    _In_ ULONG OutLen,
    _Out_ PULONG_PTR Info)
{
    PHVLAB_PROBE_DUMP_RESPONSE res;
    PHVLAB_PROBE_ENTRY out;
    LONG64 writeIdx, flushIdx, start, avail;
    ULONG maxCount, count, i;

    UNREFERENCED_PARAMETER(InLen);
    PAGED_CODE();

    *Info = 0;
    if (Buffer == NULL || OutLen < sizeof(HVLAB_PROBE_DUMP_RESPONSE))
        return STATUS_BUFFER_TOO_SMALL;

    res = (PHVLAB_PROBE_DUMP_RESPONSE)Buffer;
    writeIdx = InterlockedCompareExchange64(&g_ProbeWriteIndex, 0, 0);
    flushIdx = InterlockedCompareExchange64(&g_ProbeFlushIndex, 0, 0);

    start = flushIdx;
    if (writeIdx - start > (LONG64)SVM_PROBE_RING_CAPACITY)
        start = writeIdx - (LONG64)SVM_PROBE_RING_CAPACITY;
    avail = writeIdx - start;

    maxCount = (OutLen - (ULONG)sizeof(HVLAB_PROBE_DUMP_RESPONSE)) /
               (ULONG)sizeof(HVLAB_PROBE_ENTRY);
    count = (avail < (LONG64)maxCount) ? (ULONG)avail : maxCount;

    out = (PHVLAB_PROBE_ENTRY)(res + 1);
    for (i = 0; i < count; ++i) {
        const SVM_PROBE_ENTRY* e =
            &g_ProbeRing[(ULONG)(start + i) & (SVM_PROBE_RING_CAPACITY - 1U)];
        out[i] = *e; // copia crua (48B); entrada parcial possivel sob race
    }

    InterlockedExchange64(&g_ProbeFlushIndex, start + count);

    res->WrittenTotal = (UINT64)writeIdx;
    res->FlushedTotal = (UINT64)(start + count);
    res->Overflow = (ULONG)InterlockedCompareExchange(&g_ProbeOverflow, 0, 0);
    res->Count = count;
    *Info = (ULONG_PTR)(sizeof(HVLAB_PROBE_DUMP_RESPONSE) +
                        (SIZE_T)count * sizeof(HVLAB_PROBE_ENTRY));
    return STATUS_SUCCESS;
}

static BOOLEAN SvmProbePhysRangeContains(_In_ UINT64 pa)
{
    ULONG i;
    if (!g_ProbePhysRangesReady)
        return FALSE;
    for (i = 0; i < g_ProbePhysRangeCount; ++i) {
        UINT64 base = (UINT64)g_ProbePhysRanges[i].BaseAddress.QuadPart;
        UINT64 end = base + (UINT64)g_ProbePhysRanges[i].NumberOfBytes.QuadPart;
        if (pa >= base && pa < end)
            return TRUE;
    }
    return FALSE;
}

// Captura do VMCB12 no SVM_EXIT_VMRUN. RAX do guest = VMCB12 GPA.
// v0.41 (dump tardio): NUNCA ler/mapear memoria no exit (root mode, GIF=0 —
// MmGetVirtualForPhysical/MmIsAddressValid aqui travaram a bancada na sessao
// de observacao do vgk). O exit registra SO metadados (count/gpa/rip) com
// readStatus=1 (skip); o conteudo do VMCB12 e' lido depois, em PASSIVE, via
// HVLAB_IOCTL_PROBE_READPHYS com os guards completos.
static VOID SvmProbeCaptureVmrun(_In_ PSVM_VCPU p, _In_ PGUEST_REGS regs)
{
    ULONG cpu = (ULONG)KeGetCurrentProcessorNumber();
    UINT64 vmcb12Gpa = regs->Rax;
    UINT64 rip = p->Vmcb->State.Rip;
    LONG count = InterlockedIncrement(&p->ProbeVmrunCount);

    if (count > SVM_PROBE_VMRUN_DUMP_LIMIT) {
        SvmProbeRecord(cpu, SVM_PROBE_CODE_VMRUN_SUMMARY,
                       (UINT64)count, vmcb12Gpa, rip, 0);
        return;
    }

    SvmProbeRecord(cpu, SVM_PROBE_CODE_VMCB12_HDR,
                   (UINT64)count, vmcb12Gpa, rip, 1 /* skip: dump tardio */);
}

// Leitura fisica tardia (PASSIVE_LEVEL, contexto do IOCTL). Guards:
// range RAM cacheado -> tamanho capado -> MmMapIoSpace -> SEH.
NTSTATUS SvmProbeReadPhysIoctl(
    _Inout_ PVOID Buffer,
    _In_ ULONG InLen,
    _In_ ULONG OutLen,
    _Out_ PULONG_PTR Info)
{
    PHVLAB_PROBE_READPHYS_REQUEST req;
    UINT64 gpa;
    ULONG size;

    PAGED_CODE();

    *Info = 0;
    if (Buffer == NULL || InLen < sizeof(HVLAB_PROBE_READPHYS_REQUEST))
        return STATUS_BUFFER_TOO_SMALL;

    req = (PHVLAB_PROBE_READPHYS_REQUEST)Buffer;
    gpa = req->Gpa;
    size = req->Size;

    if (size == 0 || size > HVLAB_PROBE_READPHYS_MAX)
        return STATUS_INVALID_PARAMETER;
    if (OutLen < (ULONG)sizeof(HVLAB_PROBE_READPHYS_RESPONSE) + size)
        return STATUS_BUFFER_TOO_SMALL;
    if (!SvmProbePhysRangeContains(gpa) ||
        !SvmProbePhysRangeContains(gpa + size - 1))
        return STATUS_ACCESS_DENIED; // fora de RAM cacheada: nunca mapear

    {
        // v0.42: MmCopyMemory(MM_COPY_MEMORY_PHYSICAL) em vez de
        // MmMapIoSpace+__try — retorna NTSTATUS sem excecao, seguro em
        // imagem mapeada (SEH nao despacha). Guard de range RAM ja aplicado
        // acima (nunca MMIO).
        MM_COPY_ADDRESS src;
        SIZE_T copied = 0;
        NTSTATUS cst;
        src.PhysicalAddress.QuadPart = (LONGLONG)gpa;
        cst = MmCopyMemory(
            (PUCHAR)Buffer + sizeof(HVLAB_PROBE_READPHYS_RESPONSE),
            src, size, MM_COPY_MEMORY_PHYSICAL, &copied);
        if (!NT_SUCCESS(cst) || copied != size)
            return STATUS_UNSUCCESSFUL;
    }

    RtlZeroMemory(Buffer, sizeof(HVLAB_PROBE_READPHYS_RESPONSE));
    ((PHVLAB_PROBE_READPHYS_RESPONSE)Buffer)->Status = 0;
    ((PHVLAB_PROBE_READPHYS_RESPONSE)Buffer)->Size = size;
    *Info = (ULONG_PTR)(sizeof(HVLAB_PROBE_READPHYS_RESPONSE) + size);
    return STATUS_SUCCESS;
}

// Cache de ranges de RAM em PASSIVE (valida GPA do VMCB12 antes de mapear).
static VOID SvmProbeCachePhysRanges(VOID)
{
    PPHYSICAL_MEMORY_RANGE ranges;
    ULONG i, n = 0;

    ranges = MmGetPhysicalMemoryRanges();
    if (ranges == NULL)
        return;
    for (i = 0; i < SVM_PROBE_PHYS_RANGE_MAX; ++i) {
        if (ranges[i].BaseAddress.QuadPart == 0 &&
            ranges[i].NumberOfBytes.QuadPart == 0)
            break;
        g_ProbePhysRanges[i] = ranges[i];
        n++;
    }
    ExFreePool(ranges);
    g_ProbePhysRangeCount = n;
    InterlockedExchange(&g_ProbePhysRangesReady, 1);
}

// PASSIVE (DriverEntry SCM apos IoCreateDevice, ou HvStealthInitialize no
// caminho mapeado). Falhas nao-fatais. PROBE-PULL (v0.40): sem work item —
// o drain e' exclusivamente por IOCTL (HVLAB_IOCTL_PROBE_DUMP) + flush
// sincrono no stop/unload. DeviceObject nao e' mais usado.
VOID SvmProbeInit(VOID)
{
    SvmProbeCachePhysRanges();
    SvmProbeRecord(0xFFFFFFFFU, SVM_PROBE_CODE_MARKER, 1,
                   (UINT64)g_ProbePhysRangeCount, 0, 0);
}

// Flush sincrono no stop (HvStopMultiCpu, PASSIVE).
VOID SvmProbeFlushSync(VOID)
{
    if (KeGetCurrentIrql() != PASSIVE_LEVEL)
        return;
    SvmProbeRecord(0xFFFFFFFFU, SVM_PROBE_CODE_MARKER, 2, 0, 0, 0);
    SvmProbeFlushToFile();
}

// Unload (HvPhaseCUnload, PASSIVE, antes de IoDeleteDevice).
VOID SvmProbeShutdown(VOID)
{
    InterlockedExchange(&g_ProbeStopping, 1);
    SvmProbeRecord(0xFFFFFFFFU, SVM_PROBE_CODE_MARKER, 3, 0, 0, 0);
    SvmProbeFlushToFile();  // flush final sincrono
}
#endif // NESTED_PROBE_ENABLE

// ---------------------------------------------------------------------------
// Phase C fast/fail VMEXIT split
// ---------------------------------------------------------------------------
typedef enum _SVM_FAST_ACTION {
    SvmFastResume = 1,
    SvmFastSlow = 2
} SVM_FAST_ACTION;

#define SVM_FAILURE_REASON_PROBE_RETURN  1U
#define SVM_FAILURE_REASON_DENIED_EXIT   2U
#define SVM_FAILURE_REASON_UNKNOWN_EXIT  3U
#define SVM_FAILURE_REASON_BAD_CONTEXT   4U
#define SVM_FAILURE_REASON_EJECT         5U  // Fase R1: eject intencional de residente

// Fase R1: exit irrecuperavel em CPU residente. Nao existe frame valido
// (launch/eject ja retornaram), entao fail-loud: bugcheck com dump completo
// em vez de hang silencioso. Codigo custom 'HVR1' — bancada apenas.
#define HV_BUGCHECK_RESIDENT_EXIT  0x48565231UL
// R3 write-watch auto-freeze: 1o NPF da pagina armada congela a maquina com
// o escritor em p1..p4 (gpa, rip, cr3, errorcode). 'HVR3' — bancada apenas.
#define HV_BUGCHECK_WATCH_HIT      0x48565233UL

static __forceinline VOID SvmAdvanceGuestRip(PSVM_VCPU p)
{
    PSVM_VMCB vmcb = p->Vmcb;
    vmcb->State.Rip = (p->Nrips && vmcb->Control.NextRip)
                    ? vmcb->Control.NextRip : vmcb->State.Rip + 2;
}

static __forceinline VOID SvmApplyCpuidRule(
    const HVLAB_CPUID_RULE* rule, int info[4])
{
    info[0] = (int)(((UINT32)info[0] & ~rule->EaxClear) | rule->EaxSet);
    info[1] = (int)(((UINT32)info[1] & ~rule->EbxClear) | rule->EbxSet);
    info[2] = (int)(((UINT32)info[2] & ~rule->EcxClear) | rule->EcxSet);
    info[3] = (int)(((UINT32)info[3] & ~rule->EdxClear) | rule->EdxSet);
}

// CPUID stealth hardening (LUNE research 2026-10-17):
// 1. Leaf 0x1 ECX[31] hypervisor-present bit is always cleared.
// 2. Leaves in the synthetic/hypervisor range 0x40000000-0x4000FFFF never
//    return a hypervisor vendor string; we replay the last valid leaf or
//    return zeros if no valid leaf has been seen yet.
// 3. The last valid leaf cache is updated for every non-hypervisor leaf so
//    that subsequent invalid-leaf probes mirror real CPU behaviour.
static __forceinline VOID SvmSanitizeCpuidResult(
    PSVM_VCPU p, UINT32 leaf, int info[4])
{
    if (leaf == 1U) {
        info[2] &= ~(1 << 31);   // clear CPUID.1.ECX[31] hypervisor present
    }

    // Fase 3: esconder a *presenca do hypervisor*, nao a propria tecnologia
    // SVM.  Em v0.30 o vgk inicializava normalmente com EFER.SVME=1 visivel
    // e CPUID.80000001.ECX[2]=1; forcar ambos para 0 quebra a inicializacao
    // do vgk (erro 647).  Mantemos SVM exposto como em bare-metal habilitado
    // no BIOS, so limpamos assinaturas sinteticas de hypervisor.
    if (leaf == CPUID_AMD_SVM_REVISION ||
        leaf == CPUID_AMD_SEV_FEATURES) {
        // SVM revision / SEV leaves sao legiveis quando SVM esta disponivel.
        return;
    }

    if (leaf >= 0x40000000U && leaf <= 0x4000FFFFU) {
        // Always return zeros for synthetic/hypervisor vendor leaves; never
        // mirror a cached real leaf, which would leak hypervisor-like signatures.
        info[0] = info[1] = info[2] = info[3] = 0;
        return;
    }

    p->LastValidCpuid[0] = (UINT32)info[0];
    p->LastValidCpuid[1] = (UINT32)info[1];
    p->LastValidCpuid[2] = (UINT32)info[2];
    p->LastValidCpuid[3] = (UINT32)info[3];
    p->LastValidCpuidInitialized = TRUE;
}

static __forceinline BOOLEAN SvmHandleCpuidEmulatedActive(
    PSVM_VCPU p, PGUEST_REGS regs)
{
    const SVM_FAST_POLICY* policy = &p->FastPolicy;
    int info[4] = {0};
    UINT32 leaf = (UINT32)regs->Rax;

    if (policy->Mode != HVLAB_CONFIG_MODE_EMULATED_ACTIVE)
        return FALSE;

    __cpuidex(info, (int)leaf, (int)regs->Rcx);
    for (ULONG i = 0; i < policy->CpuidRuleCount; i++) {
        const HVLAB_CPUID_RULE* rule = &policy->CpuidRules[i];
        if (rule->Leaf == leaf &&
            (rule->Subleaf == HVLAB_CPUID_ANY_SUBLEAF ||
             rule->Subleaf == (UINT32)regs->Rcx)) {
            SvmApplyCpuidRule(rule, info);
            break;
        }
    }

    SvmSanitizeCpuidResult(p, leaf, info);

    regs->Rax = (UINT32)info[0];
    regs->Rbx = (UINT32)info[1];
    regs->Rcx = (UINT32)info[2];
    regs->Rdx = (UINT32)info[3];
    p->Vmcb->State.Rax = regs->Rax;
    SvmAdvanceGuestRip(p);
    return TRUE;
}

static __forceinline BOOLEAN SvmHandleCpuidPassThrough(
    PSVM_VCPU p, PGUEST_REGS regs)
{
    const SVM_FAST_POLICY* policy = &p->FastPolicy;
    int info[4] = {0};
    UINT32 leaf = (UINT32)regs->Rax;

    if (policy->Mode != HVLAB_CONFIG_MODE_NATIVE_PASSTHROUGH &&
        policy->Mode != HVLAB_CONFIG_MODE_STRICT_NATIVE)
        return FALSE;

    __cpuidex(info, (int)leaf, (int)regs->Rcx);
    SvmSanitizeCpuidResult(p, leaf, info);
    regs->Rax = (UINT32)info[0];
    regs->Rbx = (UINT32)info[1];
    regs->Rcx = (UINT32)info[2];
    regs->Rdx = (UINT32)info[3];
    p->Vmcb->State.Rax = regs->Rax;
    SvmAdvanceGuestRip(p);
    return TRUE;
}

static __forceinline const HVLAB_IDENTITY_MSR_RULE* SvmFindIdentityMsrRule(
    _In_ PSVM_VCPU p,
    _In_ UINT32 msr)
{
    ULONG i;
    for (i = 0; i < p->IdentityMsrRuleCount; ++i) {
        if (p->IdentityMsrRules[i].Msr == msr)
            return &p->IdentityMsrRules[i];
    }
    return NULL;
}

// Apply a full-replace HIC identity MSR rule.  Only rules with ReadMask/
// WriteMask == ~0 are armed by SvmBuildMsrpm, so the native MSR value is not
// required and we never risk a #GP from a guest-controlled MSR read.
static __forceinline BOOLEAN SvmApplyIdentityMsrRule(
    _Inout_ PSVM_VCPU p,
    _Inout_ PGUEST_REGS regs,
    _In_ const HVLAB_IDENTITY_MSR_RULE* rule,
    _In_ BOOLEAN write)
{
    if (!write) {
        UINT64 value;
        if ((rule->Flags & HVLAB_IDENTITY_MSR_TRANSFORM_READ) == 0)
            return FALSE;
        value = (0ULL & ~rule->ReadMask) |
                (rule->ReadReplace & rule->ReadMask);
        regs->Rax = (UINT32)value;
        regs->Rdx = (UINT32)(value >> 32);
        p->Vmcb->State.Rax = regs->Rax;
        InterlockedIncrement64(&p->MsrReadCount);
        InterlockedIncrement64(&g_PhaseDMsrReadCount);
    } else {
        UINT64 guestValue;
        UINT64 hostValue;
        if ((rule->Flags & HVLAB_IDENTITY_MSR_TRANSFORM_WRITE) == 0)
            return FALSE;
        guestValue = ((UINT64)(UINT32)regs->Rdx << 32) | (UINT32)regs->Rax;
        hostValue = (guestValue & ~rule->WriteMask) |
                    (rule->WriteReplace & rule->WriteMask);
        // Swallow the write: do not touch the physical MSR.  The read path
        // returns the constant ReadReplace, so the guest observes the spoofed
        // value regardless of what it wrote.
        UNREFERENCED_PARAMETER(hostValue);
        InterlockedIncrement64(&p->MsrWriteCount);
        InterlockedIncrement64(&g_PhaseDMsrWriteCount);
    }
    SvmAdvanceGuestRip(p);
    return TRUE;
}

static __forceinline BOOLEAN SvmIsStealthMsr(UINT32 msr)
{
    switch (msr) {
    case MSR_IA32_TSC:
    case MSR_IA32_APIC_BASE:
    case MSR_AMD_EFER:
    case MSR_AMD_VM_CR:
    case MSR_AMD_VM_HSAVE_PA:
    case MSR_AMD_SVM_KEY_MSR:
    case MSR_AMD_SMM_CTL:
    case MSR_AMD_IGNNE:
    case MSR_AMD_SEV_STATUS:
    case MSR_K7_HWCR:
        return TRUE;
    default:
        return FALSE;
    }
}

static __forceinline UINT64 SvmReadStealthMsr(PSVM_VCPU p, UINT32 msr)
{
    switch (msr) {
    case MSR_IA32_TSC:
        return HvHalReadTscOffset(p->DynamicTscOffset);
    case MSR_IA32_APIC_BASE:
        return p->ShadowApicBase;
    case MSR_AMD_EFER:
        return p->ShadowEfer;
    case MSR_AMD_VM_CR:
#if defined(NESTED_PROBE_ENABLE)
        // NESTED_PROBE: shadow CRU (init 0) em vez da ilusao fuse-off. O vgk
        // precisa ver SVM limpo para prosseguir ate o VMRUN (alvo da sonda).
        SvmProbeRecord((ULONG)KeGetCurrentProcessorNumber(), SVM_PROBE_CODE_MSR_READ, (UINT64)msr,
                       p->ProbeShadowVmCr, p->Vmcb->State.Rip, 0);
        return p->ProbeShadowVmCr;
#else
        return p->ShadowVmCr;
#endif
    case MSR_AMD_VM_HSAVE_PA:
#if defined(NESTED_PROBE_ENABLE)
        SvmProbeRecord((ULONG)KeGetCurrentProcessorNumber(), SVM_PROBE_CODE_MSR_READ, (UINT64)msr,
                       p->ProbeShadowHsavePa, p->Vmcb->State.Rip, 0);
        return p->ProbeShadowHsavePa;
#endif
        // FALLTHROUGH (sem probe): HSAVE_PA nunca e' exposto ao guest.
    case MSR_AMD_SVM_KEY_MSR:
    case MSR_AMD_SMM_CTL:
    case MSR_AMD_IGNNE:
    case MSR_AMD_SEV_STATUS:
        return 0;
    case MSR_K7_HWCR:
        // Report SVM as fused off in BIOS (SVM_LOCK=1), consistent with
        // EFER.SVME=0, CPUID.80000001.ECX[2]=0 and VM_CR.SVME_DISABLE=1.
        // v0.34b: usa o shadow capturado no prep — rdmsr no exit path e'
        // fatal (SEH nao despacha sobre a stack de vmexit -> 0x139).
        return p->ShadowHwcr | HWCR_SVM_LOCK;
    default:
        return 0;
    }
}

static __forceinline VOID SvmWriteStealthMsr(
    PSVM_VCPU p, UINT32 msr, UINT64 value)
{
    switch (msr) {
    case MSR_IA32_TSC: {
        UINT64 hostTsc = __rdtsc();
        // TSC-HARDEN: um write de IA32_TSC nao pode fazer o guest TSC
        // regredir em relacao ao ultimo valor observado. Clampar para o
        // maximo preserva a ilusao de um TSC monotonico.
        if (value < p->LastGuestTsc)
            value = p->LastGuestTsc;
        p->DynamicTscOffset = HvHalComputeTscOffset(hostTsc, value);
        p->Vmcb->Control.TscOffset = (UINT64)p->DynamicTscOffset;
        p->LastGuestTsc = value;
        InterlockedExchange64(
            &g_PhaseDLastVmcbTscOffset,
            (LONG64)p->DynamicTscOffset);
        InterlockedIncrement64(&p->TscWriteCount);
        InterlockedIncrement64(&g_PhaseDTscWriteCount);
        break;
    }
    case MSR_IA32_APIC_BASE:
        p->ShadowApicBase = value;
        InterlockedExchange64(
            &g_PhaseDLastShadowApicBase, (LONG64)value);
        break;
    case MSR_AMD_EFER:
        // Preserve v0.30 behavior: let the guest write EFER freely, including
        // setting SVME.  Hiding SVME here made Vanguard fail to initialize
        // (error 647) because it verifies it can enable SVM.
        p->ShadowEfer = value;
        InterlockedExchange64(
            &g_PhaseDLastShadowEfer, (LONG64)p->ShadowEfer);
        break;
    case MSR_AMD_VM_CR:
#if defined(NESTED_PROBE_ENABLE)
        // NESTED_PROBE: NUNCA aplicar ao hardware — VM_CR.LOCK (bit 3) trava
        // SVM ate reboot. Armazena o valor CRU no shadow per-vCPU e loga.
        p->ProbeShadowVmCr = value;
        SvmProbeRecord((ULONG)KeGetCurrentProcessorNumber(), SVM_PROBE_CODE_MSR_WRITE, (UINT64)msr,
                       value, p->Vmcb->State.Rip, 0);
        break;
#else
        // Keep the fuse-off illusion: guest writes cannot clear SVME_DISABLE
        // or the lock key.
        p->ShadowVmCr = (value | VM_CR_SVME_DISABLE) | (1ULL << 3);
        InterlockedExchange64(
            &g_PhaseDLastShadowVmCr, (LONG64)p->ShadowVmCr);
        break;
#endif
    case MSR_AMD_VM_HSAVE_PA:
#if defined(NESTED_PROBE_ENABLE)
        // NESTED_PROBE: NUNCA aplicar — HSAVE_PA desalinhado = #GP real e um
        // HSAVE estranho corromperia o state-save do host no proximo exit.
        p->ProbeShadowHsavePa = value;
        SvmProbeRecord((ULONG)KeGetCurrentProcessorNumber(), SVM_PROBE_CODE_MSR_WRITE, (UINT64)msr,
                       value, p->Vmcb->State.Rip, 0);
        break;
#endif
        // FALLTHROUGH (sem probe): swallow como os demais MSRs SVM.
    case MSR_AMD_SVM_KEY_MSR:
    case MSR_AMD_SMM_CTL:
    case MSR_AMD_IGNNE:
    case MSR_AMD_SEV_STATUS:
        // Swallow writes to SVM MSRs without touching host hardware.
        break;
    case MSR_K7_HWCR:
        // Swallow: the guest cannot change the SVM fuse state.
        break;
    }
}

static BOOLEAN SvmHandleMsrShadow(
    PSVM_VCPU p, PGUEST_REGS regs)
{
    UINT32 msr = (UINT32)regs->Rcx;
    BOOLEAN write = (p->Vmcb->Control.ExitInfo1 != 0);
    const HVLAB_IDENTITY_MSR_RULE* rule;
    UINT64 value = 0;

    // Stealth MSRs: emulate the requested access without touching host state.
    if (SvmIsStealthMsr(msr)) {
        if (!write) {
            value = SvmReadStealthMsr(p, msr);
            regs->Rax = (UINT32)value;
            regs->Rdx = (UINT32)(value >> 32);
            p->Vmcb->State.Rax = regs->Rax;
            if (msr == MSR_IA32_TSC)
                p->LastGuestTsc = value;
            InterlockedIncrement64(&p->MsrReadCount);
            InterlockedIncrement64(&g_PhaseDMsrReadCount);
        } else {
            value = ((UINT64)(UINT32)regs->Rdx << 32) | (UINT32)regs->Rax;
            SvmWriteStealthMsr(p, msr, value);
            InterlockedIncrement64(&p->MsrWriteCount);
            InterlockedIncrement64(&g_PhaseDMsrWriteCount);
        }
        SvmAdvanceGuestRip(p);
        return TRUE;
    }

    // Identity-profile rules: full-replace only.
    rule = SvmFindIdentityMsrRule(p, msr);
    if (rule)
        return SvmApplyIdentityMsrRule(p, regs, rule, write);

    // Fallback pass-through: o MSR e' interceptado mas nao tem handler.
    // INVARIANTE (v0.34b, evidencia: dump 102026-8062-01, 0x139 arg1=4
    // FAST_FAIL_INCORRECT_STACK): o exit path roda sobre a stack de vmexit do
    // vCPU, onde o dispatcher de SEH nao consegue resolver RtlpGetStackLimitsEx
    // — qualquer __try/__except em torno de rdmsr/wrmsr nativo aqui vira
    // fast-fail e BSOD. Portanto NUNCA acessar o hardware neste caminho:
    // injetar #GP(0) direto (comportamento bare-metal para MSR inexistente).
    // O probe registra o acesso para diagnostico (qual MSR o guest tentou).
    {
#if defined(NESTED_PROBE_ENABLE)
        SvmProbeRecord((ULONG)KeGetCurrentProcessorNumber(),
                       write ? SVM_PROBE_CODE_MSR_WRITE : SVM_PROBE_CODE_MSR_READ,
                       (UINT64)msr, 0xFBADFBADFBADFBADULL,
                       p->Vmcb->State.Rip, 0);
#endif
        UNREFERENCED_PARAMETER(value);
        // Inject #GP(0) at the current RIP; do not advance RIP.
        p->Vmcb->Control.EventInj =
            (1ULL << 31) |          // VALID
            (1ULL << 11) |          // EV (error code valid)
            (3ULL << 8) |           // type = exception
            (0ULL << 32) |          // error code = 0
            13ULL;                  // vector = #GP
    }
    return TRUE;
}

static __forceinline BOOLEAN SvmHandleNpf(
    PSVM_VCPU p,
    PVCPU vcpu,
    PGUEST_REGS regs)
{
    PSVM_VMCB vmcb = p->Vmcb;
    UINT64 start = HvTelemetryNow();
    UINT64 errorCode = vmcb->Control.ExitInfo1;
    UINT64 gpa = vmcb->Control.ExitInfo2;
    UINT64 pageGpa = gpa & ~0xFFFULL;
    BOOLEAN resumed = FALSE;
    PSVM_NPT_VALIDATION_SLOT slot;
    volatile LONG64* pte;
    LONG64 entry;
    LONG64 disabled;

#if defined(NPT_SHADOW_ENABLE) && !defined(HV_BISECT_NO_NPT_EXTRAS) && !defined(HV_GAME_NOSHADOW)
    // BISECT (HV_BISECT_NO_NPT_EXTRAS=1) / GAME-NOSHADOW: NPT 1:1 puro — shadow NUNCA
    // consultado; qualquer #NPF cai no caminho de erro. NptShadowVcpuInit
    // tambem e' pulado no worker (lifecycle_phaseC.c). TPM watch / write-watch
    // / validation slots sao opt-in via IOCTL (nunca armados pelo launch),
    // entao continuam compilados: sem efeito quando desarmados.
    if (NptShadowHandleViolation(vcpu, regs, gpa, errorCode)) {
        vmcb->Control.TlbControl = SVM_TLB_FLUSH_ENTIRE;
        vmcb->Control.CleanBits = 0;
        return TRUE;
    }
#endif

    if (vcpu->CpuIndex < HV_MAX_CPUS) {
        UINT32 registerId;
        slot = &g_TpmMonitoring[vcpu->CpuIndex];
        if (InterlockedCompareExchange(&slot->Armed, 1, 1) != 0 &&
            (UINT64)InterlockedCompareExchange64(&slot->Gpa, 0, 0) == pageGpa &&
            HvHalTpmClassifyCrbAccess(gpa, &registerId)) {
            pte = (volatile LONG64*)InterlockedCompareExchangePointer(
                &slot->Pte, NULL, NULL);
            entry = InterlockedCompareExchange64(&slot->Entry, 0, 0);
            disabled = entry & ~(LONG64)SVM_NPT_PRESENT;
            if (!pte ||
                InterlockedCompareExchange64(pte, entry, disabled) != disabled) {
                SvmNptDisarmTpmSlot(vcpu->CpuIndex);
                return FALSE;
            }
            InterlockedExchange(&slot->Armed, 0);
            vmcb->Control.TlbControl = SVM_TLB_FLUSH_ENTIRE;
            vmcb->Control.CleanBits = 0;
            HvHalTpmObserveCrbAccess(gpa,
                (errorCode & SVM_NPF_WRITE) != 0,
                vcpu->CpuIndex, start);
            return TRUE;
        }
    }

    // R3 NPT write-watch: pagina armada? Loga escritor (RIP/CR3/err/TSC/CPU),
    // grant RW temporario e re-arm via TF + intercept #DB (consumido no case
    // SVM_EXIT_EXCEPTION_DB deste mesmo vCPU). Tudo em root mode, proprio
    // vCPU — nunca escreve VMCB de outro CPU (padrao FIX-R0).
    if (vcpu->CpuIndex < HV_MAX_CPUS &&
        (UINT64)InterlockedCompareExchange64(&g_WatchArmedGpa, 0, 0) == pageGpa) {
        PSVM_NPT_WATCH_SLOT wslot = &g_WatchSlots[vcpu->CpuIndex];

        if (InterlockedCompareExchange(&wslot->Armed, 1, 1) != 0 &&
            (UINT64)InterlockedCompareExchange64(&wslot->Gpa, 0, 0) == pageGpa) {
            LONG rearmPending = InterlockedCompareExchange(&wslot->Rearm, 1, 1);

            SvmWatchRecord(gpa, vmcb->State.Rip, vmcb->State.Cr3,
                           errorCode, vcpu->CpuIndex, rearmPending);
            InterlockedIncrement64(&g_WatchHitCount);

            // Auto-freeze: cena do crime congelada com RIP/CR3 do escritor
            // no ring e nos parametros do bugcheck (dump completo).
            if (InterlockedCompareExchange(&g_WatchFreezeOnHit, 1, 1) != 0) {
                KeBugCheckEx(HV_BUGCHECK_WATCH_HIT,
                             (ULONG_PTR)gpa,
                             (ULONG_PTR)vmcb->State.Rip,
                             (ULONG_PTR)vmcb->State.Cr3,
                             (ULONG_PTR)errorCode);
                __assume(0);
            }

            // R3j: grant PERMANENTE e IDEMPOTENTE — reescrito em todo hit
            // (na so no 1o). Se qualquer caminho futuro re-stripar a PTE,
            // o proximo NPF se auto-cura aqui em vez de virar tempestade
            // (dump 5093: re-strip sem reset de Rearm matou o re-grant e
            // gerou 8.5M NPF/s). RearmCount conta apenas a 1a concessao
            // da janela (semantica de "janelas de observacao").
            {
                volatile LONG64* wpte =
                    (volatile LONG64*)InterlockedCompareExchangePointer(
                        &wslot->Pte, NULL, NULL);
                LONG64 wentry = InterlockedCompareExchange64(&wslot->Entry, 0, 0);

                if (wpte)
                    InterlockedExchange64(wpte, wentry);   // grant RW (idempotente)
                if (rearmPending == 0) {
                    InterlockedExchange(&wslot->Rearm, 1);
                    InterlockedIncrement64(&g_WatchRearmCount);
                }
            }
            // Design B (FIX-R3h): SEM TF, SEM intercept #DB no catch.
            // Os 5 vazamentos 0x3B/0x80000004 (dumps 5156/5281/5187/
            // 5078/5125) morreram por construcao. R3j: janela fecha so
            // com disarm explicito (watch off) ou re-arm completo.
            vmcb->Control.TlbControl = SVM_TLB_FLUSH_ENTIRE;
            vmcb->Control.CleanBits = 0;
            return TRUE;
        }
    }

    InterlockedIncrement64(&g_NpfInterceptCount);
    InterlockedExchange64(&g_NpfLastGpa, (LONG64)gpa);
    InterlockedExchange64(&g_NpfLastErrorCode, (LONG64)errorCode);
    InterlockedExchange(&g_NpfLastCpu, (LONG)vcpu->CpuIndex);
    if ((errorCode & SVM_NPF_EXECUTE) != 0)
        InterlockedIncrement64(&g_NpfExecuteCount);
    else if ((errorCode & SVM_NPF_WRITE) != 0)
        InterlockedIncrement64(&g_NpfWriteCount);
    else
        InterlockedIncrement64(&g_NpfReadCount);
    SvmPhaseFObserveNpf(vcpu, gpa, errorCode);

    if (vcpu->CpuIndex >= HV_MAX_CPUS)
        goto Exit;

    slot = &g_NptValidation[vcpu->CpuIndex];
    if (InterlockedCompareExchange(&slot->Armed, 1, 1) == 0 ||
        (UINT64)InterlockedCompareExchange64(&slot->Gpa, 0, 0) != pageGpa)
        goto Exit;

    pte = (volatile LONG64*)InterlockedCompareExchangePointer(
        &slot->Pte, NULL, NULL);
    entry = InterlockedCompareExchange64(&slot->Entry, 0, 0);
    disabled = entry & ~(LONG64)SVM_NPT_PRESENT;
    if (!pte || InterlockedCompareExchange64(pte, entry, disabled) != disabled)
        goto Exit;

    InterlockedExchange(&slot->Armed, 0);
    vmcb->Control.TlbControl = SVM_TLB_FLUSH_ENTIRE;
    vmcb->Control.CleanBits = 0;
    InterlockedIncrement64(&g_NpfResumeCount);
    InterlockedExchange(&g_NpfLastAction, HVLAB_NPT_ACTION_RESUMED);
    resumed = TRUE;

Exit:
    if (!resumed) {
        InterlockedIncrement64(&g_NpfFailureCount);
        InterlockedExchange(&g_NpfLastAction, HVLAB_NPT_ACTION_FAILED);
        if (vcpu->CpuIndex < HV_MAX_CPUS)
            SvmNptDisarmSlot(vcpu->CpuIndex);
    }

    SvmNpfRecordLatency(HvTelemetryNow() - start);
    KdPrint(("HvCore/SVM NPF: cpu=%lu gpa=%llx error=%llx action=%lu\n",
             vcpu->CpuIndex, gpa, errorCode,
             resumed ? HVLAB_NPT_ACTION_RESUMED : HVLAB_NPT_ACTION_FAILED));
    return resumed;
}

VOID SvmNptQueryTelemetry(PHVLAB_NPT_RESULT result)
{
    UINT64 samples[SVM_NPF_SAMPLE_COUNT];
    ULONG count = 0;
    ULONG i;
    LONG sequence;

    if (!result)
        return;

    result->NpfInterceptCount = (UINT64)InterlockedCompareExchange64(
        &g_NpfInterceptCount, 0, 0);
    result->NpfResumeCount = (UINT64)InterlockedCompareExchange64(
        &g_NpfResumeCount, 0, 0);
    result->NpfFailureCount = (UINT64)InterlockedCompareExchange64(
        &g_NpfFailureCount, 0, 0);
    result->NpfReadCount = (UINT64)InterlockedCompareExchange64(
        &g_NpfReadCount, 0, 0);
    result->NpfWriteCount = (UINT64)InterlockedCompareExchange64(
        &g_NpfWriteCount, 0, 0);
    result->NpfExecuteCount = (UINT64)InterlockedCompareExchange64(
        &g_NpfExecuteCount, 0, 0);
    result->NpfLatencyMinCycles = (UINT64)InterlockedCompareExchange64(
        &g_NpfLatencyMinCycles, 0, 0);
    result->NpfLatencyMaxCycles = (UINT64)InterlockedCompareExchange64(
        &g_NpfLatencyMaxCycles, 0, 0);
    result->NpfLatencyTotalCycles = (UINT64)InterlockedCompareExchange64(
        &g_NpfLatencyTotalCycles, 0, 0);
    result->NpfLastGpa = (UINT64)InterlockedCompareExchange64(
        &g_NpfLastGpa, 0, 0);
    result->NpfLastErrorCode = (UINT64)InterlockedCompareExchange64(
        &g_NpfLastErrorCode, 0, 0);
    result->NpfLastCpu = (UINT32)InterlockedCompareExchange(
        &g_NpfLastCpu, 0, 0);
    result->NpfLastAction = (UINT32)InterlockedCompareExchange(
        &g_NpfLastAction, 0, 0);
    result->TscFrequencyHz = g_Hv.TscFrequencyHz;

    sequence = InterlockedCompareExchange(&g_NpfSampleSequence, 0, 0);
    if (sequence > 0) {
        ULONG limit = (ULONG)sequence < SVM_NPF_SAMPLE_COUNT
            ? (ULONG)sequence : SVM_NPF_SAMPLE_COUNT;
        for (i = 0; i < limit; ++i) {
            UINT64 value = (UINT64)InterlockedCompareExchange64(
                &g_NpfLatencySamples[i], 0, 0);
            if (value != 0)
                samples[count++] = value;
        }
    }

    for (i = 1; i < count; ++i) {
        UINT64 value = samples[i];
        ULONG j = i;
        while (j > 0 && samples[j - 1] > value) {
            samples[j] = samples[j - 1];
            --j;
        }
        samples[j] = value;
    }

    result->SampleCount = count;
    if (count != 0) {
        result->NpfLatencyP50Cycles = samples[((count - 1UL) * 50UL) / 100UL];
        result->NpfLatencyP99Cycles = samples[((count - 1UL) * 99UL) / 100UL];
    }
    if (result->NpfInterceptCount != 0)
        result->Flags |= HVLAB_NPT_FLAG_HARDWARE_NPF_OBSERVED;
    if (InterlockedCompareExchange(&g_NpfValidationMode, 0, 0) != 0)
        result->Flags |= HVLAB_NPT_FLAG_VALIDATION_ARMED;
}

NTSTATUS SvmNptRestoreTelemetry(
    _In_ const HVLAB_NPT_RESULT* persistedTelemetry)
{
    ULONG index;
    LONG sampleCount = 0;

    if (!persistedTelemetry ||
        persistedTelemetry->Version != HVLAB_NPT_VERSION ||
        persistedTelemetry->Size != sizeof(*persistedTelemetry) ||
        persistedTelemetry->NpfLastAction > HVLAB_NPT_ACTION_FAILED)
        return STATUS_INVALID_PARAMETER;
    if (InterlockedCompareExchange(&g_PhaseDActiveCpuCount, 0, 0) != 0)
        return STATUS_DEVICE_BUSY;

    InterlockedExchange64(&g_NpfInterceptCount,
                          (LONG64)persistedTelemetry->NpfInterceptCount);
    InterlockedExchange64(&g_NpfResumeCount,
                          (LONG64)persistedTelemetry->NpfResumeCount);
    InterlockedExchange64(&g_NpfFailureCount,
                          (LONG64)persistedTelemetry->NpfFailureCount);
    InterlockedExchange64(&g_NpfReadCount,
                          (LONG64)persistedTelemetry->NpfReadCount);
    InterlockedExchange64(&g_NpfWriteCount,
                          (LONG64)persistedTelemetry->NpfWriteCount);
    InterlockedExchange64(&g_NpfExecuteCount,
                          (LONG64)persistedTelemetry->NpfExecuteCount);
    InterlockedExchange64(&g_NpfLatencyMinCycles,
                          (LONG64)persistedTelemetry->NpfLatencyMinCycles);
    InterlockedExchange64(&g_NpfLatencyMaxCycles,
                          (LONG64)persistedTelemetry->NpfLatencyMaxCycles);
    InterlockedExchange64(&g_NpfLatencyTotalCycles,
                          (LONG64)persistedTelemetry->NpfLatencyTotalCycles);
    InterlockedExchange64(&g_NpfLastGpa,
                          (LONG64)persistedTelemetry->NpfLastGpa);
    InterlockedExchange64(&g_NpfLastErrorCode,
                          (LONG64)persistedTelemetry->NpfLastErrorCode);
    InterlockedExchange(&g_NpfLastCpu,
                        (LONG)persistedTelemetry->NpfLastCpu);
    InterlockedExchange(&g_NpfLastAction,
                        (LONG)persistedTelemetry->NpfLastAction);
    for (index = 0; index < SVM_NPF_SAMPLE_COUNT; ++index)
        InterlockedExchange64(&g_NpfLatencySamples[index], 0);
    if (persistedTelemetry->SampleCount != 0 &&
        persistedTelemetry->NpfLatencyP50Cycles != 0) {
        InterlockedExchange64(&g_NpfLatencySamples[sampleCount++],
                              (LONG64)persistedTelemetry->NpfLatencyP50Cycles);
    }
    if (persistedTelemetry->SampleCount > 1 &&
        persistedTelemetry->NpfLatencyP99Cycles != 0) {
        InterlockedExchange64(&g_NpfLatencySamples[sampleCount++],
                              (LONG64)persistedTelemetry->NpfLatencyP99Cycles);
    }
    InterlockedExchange(&g_NpfSampleSequence, sampleCount);
    return STATUS_SUCCESS;
}

NTSTATUS SvmNptResetTelemetry(VOID)
{
    ULONG i;

    if (InterlockedCompareExchange(&g_PhaseDActiveCpuCount, 0, 0) != 0)
        return STATUS_DEVICE_BUSY;

    InterlockedExchange64(&g_NpfInterceptCount, 0);
    InterlockedExchange64(&g_NpfResumeCount, 0);
    InterlockedExchange64(&g_NpfFailureCount, 0);
    InterlockedExchange64(&g_NpfReadCount, 0);
    InterlockedExchange64(&g_NpfWriteCount, 0);
    InterlockedExchange64(&g_NpfExecuteCount, 0);
    InterlockedExchange64(&g_NpfLatencyMinCycles, 0);
    InterlockedExchange64(&g_NpfLatencyMaxCycles, 0);
    InterlockedExchange64(&g_NpfLatencyTotalCycles, 0);
    InterlockedExchange64(&g_NpfLastGpa, 0);
    InterlockedExchange64(&g_NpfLastErrorCode, 0);
    InterlockedExchange(&g_NpfLastCpu, 0);
    InterlockedExchange(&g_NpfLastAction, HVLAB_NPT_ACTION_NONE);
    InterlockedExchange(&g_NpfSampleSequence, 0);
    InterlockedExchange(&g_NpfValidationMode, 0);
    for (i = 0; i < SVM_NPF_SAMPLE_COUNT; ++i)
        InterlockedExchange64(&g_NpfLatencySamples[i], 0);
    return STATUS_SUCCESS;
}

VOID SvmNptSetValidationMode(BOOLEAN enabled)
{
    InterlockedExchange(&g_NpfValidationMode, enabled ? 1 : 0);
}

ULONG HvSvmDispatchExitFast(PGUEST_REGS regs, PVCPU vcpu)
{
    PSVM_VCPU p = SVM_PRIV(vcpu);
    PSVM_VMCB vmcb = p->Vmcb;
    UINT64 begin;
    UINT64 end;
    BOOLEAN handled;
    ULONG action;
    ULONG dbgCpu = vcpu->CpuIndex;

    // R1 freeze-hunt: marca entrada no fast dispatch (InFlight=1).
    if (dbgCpu < HV_MAX_CPUS) {
        InterlockedExchange64((volatile LONG64*)&g_Hv.PerCpuLastExitCode[dbgCpu],
                              (LONG64)vmcb->Control.ExitCode);
        // R1 freeze-hunt 3: ExitInfo1 no ENTRY (MSR: 0=rd/1=wr; NPF: error
        // code). O case #PF reescreve ExitInfo1 p/ refletir evento em voo —
        // por isso a captura e' aqui, antes de qualquer handler tocar o VMCB.
        InterlockedExchange64((volatile LONG64*)&g_Hv.PerCpuLastExitInfo1[dbgCpu],
                              (LONG64)vmcb->Control.ExitInfo1);
        InterlockedExchange64((volatile LONG64*)&g_Hv.PerCpuLastExitBeginTsc[dbgCpu],
                              (LONG64)__rdtsc());
        InterlockedExchange64((volatile LONG64*)&g_Hv.PerCpuLastGuestRip[dbgCpu],
                              (LONG64)vmcb->State.Rip);
        InterlockedExchange64((volatile LONG64*)&g_Hv.PerCpuLastGuestRflags[dbgCpu],
                              (LONG64)vmcb->State.Rflags);
        InterlockedExchange(&g_Hv.PerCpuExitInFlight[dbgCpu], 1);
    }

    regs->Rax = vmcb->State.Rax;

    // FIX-R0(b): config dirty pendente? Rebuild do MSRPM AQUI, no proprio
    // vCPU em root mode (GIF=0, sem concorrente neste bitmap). O re-apply
    // cross-CPU so marca a flag — nunca toca o buffer de outro CPU residente.
    if (p->MsrpmDirty && p->Msrpm) {
        SvmBuildMsrpm(p->Msrpm, p->IdentityMsrRules,
                      p->IdentityMsrRuleCount);
        InterlockedExchange(&p->MsrpmDirty, 0);
    }

    switch (vmcb->Control.ExitCode) {
    case SVM_EXIT_CPUID:
#if defined(NESTED_PROBE_ENABLE)
    {
        // RIP capturado ANTES do handler (que ja avanca o RIP no emulate).
        UINT64 probeRip = vmcb->State.Rip;
        UINT32 probeLeaf = (UINT32)vmcb->State.Rax;
        begin = SvmPhaseGReadTsc();
        handled = SvmHandleCpuidEmulatedActive(p, regs) ||
                  SvmHandleCpuidPassThrough(p, regs);
        end = SvmPhaseGReadTsc();
        SvmPhaseGRecordPath(HVLAB_PHASEG_PATH_CPUID, end - begin);
        if (handled &&
            (probeLeaf == 0x80000001U || probeLeaf == 0x8000000AU)) {
            // Rate-limit global por leaf: o vgk le essas folhas poucas vezes
            // no init; sem limite um loop de deteccao inundaria o ring.
            ULONG slot = (probeLeaf == 0x80000001U) ? 0U : 1U;
            if (InterlockedIncrement(&g_ProbeCpuidLogCount[slot]) <=
                SVM_PROBE_CPUID_LOG_LIMIT) {
                SvmProbeRecord((ULONG)KeGetCurrentProcessorNumber(), SVM_PROBE_CODE_CPUID,
                    (UINT64)probeLeaf,
                    (UINT64)(UINT32)regs->Rax | ((UINT64)(UINT32)regs->Rbx << 32),
                    (UINT64)(UINT32)regs->Rcx | ((UINT64)(UINT32)regs->Rdx << 32),
                    probeRip);
            }
        }
        action = handled ? SvmFastResume : SvmFastSlow;
        break;
    }
#else
        begin = SvmPhaseGReadTsc();
        handled = SvmHandleCpuidEmulatedActive(p, regs) ||
                  SvmHandleCpuidPassThrough(p, regs);
        end = SvmPhaseGReadTsc();
        SvmPhaseGRecordPath(HVLAB_PHASEG_PATH_CPUID, end - begin);
        action = handled ? SvmFastResume : SvmFastSlow;
        break;
#endif

    case SVM_EXIT_MSR:
        begin = SvmPhaseGReadTsc();
        handled = SvmHandleMsrShadow(p, regs);
        end = SvmPhaseGReadTsc();
        SvmPhaseGRecordPath(HVLAB_PHASEG_PATH_MSR, end - begin);
        action = handled ? SvmFastResume : SvmFastSlow;
        break;

    case SVM_EXIT_NPF:
        action = SvmHandleNpf(p, vcpu, regs) ? SvmFastResume : SvmFastSlow;
        break;

    case SVM_EXIT_EXCEPTION_PF: {
        // R1 0x50 hunt: #PF do guest — registra ExitInfo2 (CR2) e re-injeta.
        // Adjudicacao SOL #1: se ExitIntInfo.V=1 ha um evento EM VOO que o #PF
        // interrompeu na entrega; descarta-lo = IPI de shootdown perdido.
        // Evento pendente tipo 0 (interrupt externo) NAO se re-injeta: a LAPIC
        // fisica ja o tem pendente e entrega no VMRUN — injetar tambem =
        // entrega dupla (ISR 2x, EOI duplo). Merge so p/ excecao/NMI/software.
        UINT64 pending = vmcb->Control.ExitIntInfo;
        if (dbgCpu < HV_MAX_CPUS) {
            InterlockedExchange64((volatile LONG64*)&g_Hv.PerCpuLastExitInfo2[dbgCpu],
                                  (LONG64)vmcb->Control.ExitInfo2);
            if (pending & (1ULL << 31))
                InterlockedIncrement64(
                    (volatile LONG64*)&g_Hv.PerCpuPfPendingEventCount[dbgCpu]);
        }
        if ((pending & (1ULL << 31)) && (((pending >> 8) & 7ULL) != 0ULL)) {
            vmcb->Control.EventInj = pending;
        } else {
            vmcb->Control.EventInj =
                ((UINT64)vmcb->Control.ExitInfo1 << 32) |  // error code
                (1ULL << 31) |                             // VALID
                (1ULL << 11) |                             // EV (error valid)
                (3ULL << 8) |                              // type = exception
                14ULL;                                     // vector = #PF
        }
        action = SvmFastResume;
        break;
    }

    case SVM_EXIT_EXCEPTION_DB: {
        // R3 write-watch: #DB sintetico do re-arm (TF set no handler NPF deste
        // vCPU). Consome: limpa TF, re-bloqueia PTE (RW=0), Rearm=0. Evento
        // type!=0 em voo (NMI/excecao) re-injetado — freeze-saga. #DB genuino
        // do guest (Rearm=0) vai pro slow path.
        UINT64 pending = vmcb->Control.ExitIntInfo;
        if (vcpu->CpuIndex < HV_MAX_CPUS &&
            InterlockedCompareExchange(&g_WatchSlots[vcpu->CpuIndex].Rearm, 1, 1) != 0 &&
            (!(pending & (1ULL << 31)) ||
             ((((pending >> 8) & 7ULL) == 3ULL) && ((pending & 0xFFULL) == 1ULL)))) {
            PSVM_NPT_WATCH_SLOT wslot = &g_WatchSlots[vcpu->CpuIndex];
            volatile LONG64* wpte =
                (volatile LONG64*)InterlockedCompareExchangePointer(&wslot->Pte, NULL, NULL);
            LONG64 wentry = InterlockedCompareExchange64(&wslot->Entry, 0, 0);

            InterlockedExchange(&wslot->Rearm, 0);
            vmcb->State.Rflags &= ~0x100ULL;               // limpa TF
            // FIX-R3e: NUNCA desligar o intercept #DB aqui. Se um interrupt/
            // NMI entrou com TF=1, o hardware salvou RFLAGS|TF no stack do
            // guest e o IRET do handler RESTAURA TF=1 depois deste consume —
            // com intercept desligado o #DB seguinte e' entregue DIRETO no
            // guest (0x3B/0x80000004 em win32kfull, dumps 101126-5156 e
            // 101126-5281). O intercept fica LIGADO enquanto o slot estiver
            // armado; o else-branch abaixo auto-desliga quando desarmado.
            if (wpte)
                InterlockedExchange64(wpte, wentry & ~(LONG64)SVM_NPT_RW);
            // Re-injeta evento PENDENTE atras do #DB (freeze-saga) — MAS
            // NUNCA o proprio #DB consumido: num exit interceptado por #DB,
            // ExitIntInfo = o proprio evento (type=3, vector=1). Re-injetar
            // ele = entregar STATUS_SINGLE_STEP no guest (0x3B no csrss,
            // dump 101126-5156). So re-injeta se valido, type!=0 e NAO for
            // exatamente a excecao #DB que acabamos de consumir.
            if ((pending & (1ULL << 31)) &&
                (((pending >> 8) & 7ULL) != 0ULL) &&
                !((((pending >> 8) & 7ULL) == 3ULL) &&
                  ((pending & 0xFFULL) == 1ULL))) {
                vmcb->Control.EventInj = pending;
            }
            vmcb->Control.TlbControl = SVM_TLB_FLUSH_ENTIRE;
            vmcb->Control.CleanBits = 0;
            action = SvmFastResume;
        } else if (vcpu->CpuIndex < HV_MAX_CPUS) {
            // FIX-R3e/R3f: nunca entregar #DB ao guest enquanto houver slot
            // armado. Dump 101126-5187 provou que #DB de TF vaza apesar do
            // modelo (dr6.BS=1, dr7=0, entregue no guest = 0x3B powershell).
            // TF=1 -> sempre nosso (consume, armado ou nao). TF=0+armado ->
            // origem fora do modelo -> DROP contado no ring (err 0xDB00).
            // TF=0+desarmado -> genuino (debugger real) -> slow path.
            PSVM_NPT_WATCH_SLOT wslot0 = &g_WatchSlots[vcpu->CpuIndex];
            BOOLEAN armed = InterlockedCompareExchange(&wslot0->Armed, 0, 0) != 0;
            if ((vmcb->State.Rflags & 0x100ULL) != 0) {
                vmcb->State.Rflags &= ~0x100ULL;
                vmcb->Control.TlbControl = SVM_TLB_FLUSH_ENTIRE;
                vmcb->Control.CleanBits = 0;
                action = SvmFastResume;
            } else if (armed) {
                SvmWatchRecord(0, vmcb->State.Rip, vmcb->State.Cr3,
                               0xDB00ULL | (UINT64)(pending & 0xFFULL),
                               vcpu->CpuIndex, 0);
                InterlockedIncrement64(&g_WatchDbgDbDropped);
                vmcb->Control.TlbControl = SVM_TLB_FLUSH_ENTIRE;
                vmcb->Control.CleanBits = 0;
                action = SvmFastResume;
            } else {
                vmcb->Control.InterceptExceptions &= ~0x2ULL;
                vmcb->State.Rflags &= ~0x100ULL;
                action = SvmFastSlow;
            }
        } else {
            action = SvmFastSlow;
        }
        break;
    }

#if defined(PCI_SPOOF_ENABLE)
    case SVM_EXIT_IOIO:
        if (HicPciSpoofHandleIoio(p, regs,
                                  vmcb->Control.ExitInfo1,
                                  vmcb->Control.ExitInfo2)) {
            action = SvmFastResume;
        } else {
            action = SvmFastSlow;
        }
        break;
#endif

    case SVM_EXIT_VMMCALL:
        // Fase R1: eject vai p/ o slow path (acao terminal NATIVE_RETURN).
        // FLUSH sempre retoma. Hypercall desconhecida: em CPU residente o
        // frame de launch ja morreu, entao NAO pode ir p/ o slow path
        // (PROBE_RETURN corromperia a stack) — avanca RIP e retoma.
        if (vmcb->State.Rax == SVM_HV_HCALL_EJECT) {
            action = SvmFastSlow;
        } else if (vmcb->State.Rax == SVM_HV_HCALL_FLUSH || p->ResidentActive) {
            vmcb->State.Rip = (p->Nrips && vmcb->Control.NextRip)
                            ? vmcb->Control.NextRip : vmcb->State.Rip + 3;
            action = SvmFastResume;
        } else {
            action = SvmFastSlow;
        }
        break;

#if defined(NESTED_PROBE_ENABLE)
    case SVM_EXIT_VMRUN:
        // NESTED_PROBE: captura o VMCB12 (RAX do guest = GPA; NPT 1:1) e
        // SEGUE o caminho atual de falha (SvmFastSlow -> LAUNCH_FAIL no
        // slow dispatcher). A sonda observa; nao conserta ainda.
        SvmProbeCaptureVmrun(p, regs);
        action = SvmFastSlow;
        break;

    case SVM_EXIT_VMLOAD:
    case SVM_EXIT_VMSAVE:
    case SVM_EXIT_STGI:
    case SVM_EXIT_CLGI:
    case SVM_EXIT_SKINIT:            // 0x87 no header (AMD: 0x87=RDTSCP)
    case SVM_PROBE_EXIT_SKINIT_REAL: // 0x86 = SKINIT de verdade
        // NUNCA executar (SKINIT de verdade entregaria o SLB ao PSP). Loga
        // e segue a falha controlada atual — identico ao default de v0.32.
        SvmProbeRecord((ULONG)KeGetCurrentProcessorNumber(), SVM_PROBE_CODE_INSTR,
                       (ULONG)vmcb->Control.ExitCode, vmcb->State.Rip,
                       vmcb->State.Rax, 0);
        action = SvmFastSlow;
        break;
#endif

    default:
        action = SvmFastSlow;
        break;
    }

    // Fase R1o: contar exits normais (resumidos pelo fast path). O failure
    // dispatcher so conta terminais — sem isto VmExitCount=0 mesmo com CPU
    // residente trafegando CPUID, e uma exit-storm fica invisivel no status.
    // O gate fail-closed proibe estado global/travas atomicas neste corpo:
    // conta so no vCPU; o status agrega via SvmPhaseCFastExitCount*.
    if (action == SvmFastResume)
        p->VmexitCount++;

    // R1 freeze-hunt: fast path completo — InFlight=0. Se action==SvmFastSlow,
    // o slow dispatcher re-marca (InFlight=2) ate completar.
    if (dbgCpu < HV_MAX_CPUS) {
        if (action != SvmFastSlow)
            InterlockedExchange(&g_Hv.PerCpuExitInFlight[dbgCpu], 0);
        InterlockedExchange64((volatile LONG64*)&g_Hv.PerCpuLastExitEndTsc[dbgCpu],
                              (LONG64)__rdtsc());
    }
    // R1 0x50 hunt (caso svmb + adjudicacao SOL #2): flush do ASID INCL.
    // GLOBAIS (=3) em todo fast re-entry. 7 NAO fluscha globais (PFN DB,
    // page tables, CFG bitmap ficavam stale) — era o teste errado.
    if (action == SvmFastResume) {
        vmcb->Control.TlbControl = SVM_TLB_FLUSH_ENTIRE;
    }
    return action;
}

ULONG HvSvmDispatchExitFailure(PGUEST_REGS regs, PVCPU vcpu)
{
    PSVM_VCPU p;
    PSVM_VMCB vmcb;
    PSVM_FAILURE_RECORD record;
    UINT64 code;
    UINT64 dispatchStartTsc;
    UINT64 dispatchEndTsc;
    UINT64 dispatchCycles;
    ULONG action;
    ULONG reason;

    if (!regs || !vcpu || !vcpu->BackendPrivate) {
        KdPrint(("HvCore/SVM: invalid VMEXIT slow-path context\n"));
        return SVM_ACTION_LAUNCH_FAIL;
    }

    p = SVM_PRIV(vcpu);
    vmcb = p->Vmcb;
    if (!vmcb) {
        vcpu->LaunchError = SVM_FAILURE_REASON_BAD_CONTEXT;
        return SVM_ACTION_LAUNCH_FAIL;
    }

    // R1 freeze-hunt: slow dispatch — InFlight=2 ate o retorno.
    if (vcpu->CpuIndex < HV_MAX_CPUS) {
        InterlockedExchange64((volatile LONG64*)&g_Hv.PerCpuLastExitCode[vcpu->CpuIndex],
                              (LONG64)vmcb->Control.ExitCode);
        InterlockedExchange64((volatile LONG64*)&g_Hv.PerCpuLastExitBeginTsc[vcpu->CpuIndex],
                              (LONG64)__rdtsc());
        InterlockedExchange(&g_Hv.PerCpuExitInFlight[vcpu->CpuIndex], 2);
    }

    dispatchStartTsc = HvTelemetryNow();
    code = vmcb->Control.ExitCode;
    if (code == SVM_EXIT_VMMCALL) {
        if (vmcb->State.Rax == SVM_HV_HCALL_EJECT) {
            // Fase R1: eject de guest residente (SvmAsmEject via DPC).
            // NATIVE_RETURN restaura o frame de 8 GPRs do eject, nao o de launch.
            action = SVM_ACTION_NATIVE_RETURN;
            reason = SVM_FAILURE_REASON_EJECT;
        } else {
            action = SVM_ACTION_PROBE_RETURN;
            reason = SVM_FAILURE_REASON_PROBE_RETURN;
        }
        InterlockedIncrement64(&g_Hv.EjectCount);
    } else {
        action = SVM_ACTION_LAUNCH_FAIL;
        reason = (code == SVM_EXIT_CPUID || code == SVM_EXIT_MSR)
            ? SVM_FAILURE_REASON_DENIED_EXIT : SVM_FAILURE_REASON_UNKNOWN_EXIT;
        vcpu->LaunchError = (UINT32)code;
        KdPrint(("HvCore/SVM: terminal VMEXIT cpu=%lu code=%llx "
                 "info1=%llx info2=%llx rip=%llx\n",
                 vcpu->CpuIndex, code, vmcb->Control.ExitInfo1,
                 vmcb->Control.ExitInfo2, vmcb->State.Rip));
    }

    p->LastExitCode = code;
    p->VmexitCount++;
    InterlockedIncrement64(&g_Hv.VmExitCount);
    if (vcpu->CpuIndex < HV_MAX_CPUS) {
        g_Hv.ProbeExitCode[vcpu->CpuIndex] = code;
        g_Hv.ProbeExitInfo1[vcpu->CpuIndex] = vmcb->Control.ExitInfo1;
        g_Hv.ProbeExitInfo2[vcpu->CpuIndex] = vmcb->Control.ExitInfo2;
        g_Hv.ProbeGuestRip[vcpu->CpuIndex] = vmcb->State.Rip;
        InterlockedExchange(&g_Hv.ProbeStage[vcpu->CpuIndex],
                            HVLAB_PHASEC_STAGE_VMEXIT);
    }

    record = &p->Failure;
    InterlockedExchange(&record->Valid, 0);
    record->Reason = reason;
    record->Action = action;
    record->ExitCode = code;
    record->ExitInfo1 = vmcb->Control.ExitInfo1;
    record->ExitInfo2 = vmcb->Control.ExitInfo2;
    record->GuestRip = vmcb->State.Rip;
    InterlockedExchange(&record->Valid, 1);

    dispatchEndTsc = HvTelemetryNow();
    dispatchCycles = dispatchEndTsc - dispatchStartTsc;
    HvTelemetryRecordVmExitLatency(dispatchStartTsc, dispatchEndTsc);
    if (vcpu->CpuIndex < HV_MAX_CPUS) {
        ULONG cpu = vcpu->CpuIndex;
        InterlockedIncrement64((volatile LONG64*)&g_Hv.PerCpuVmExitCount[cpu]);
        if (g_Hv.PerCpuVmExitMinCycles[cpu] == 0 ||
            g_Hv.PerCpuVmExitMinCycles[cpu] == ~0ULL ||
            dispatchCycles < g_Hv.PerCpuVmExitMinCycles[cpu])
            g_Hv.PerCpuVmExitMinCycles[cpu] = dispatchCycles;
        if (dispatchCycles > g_Hv.PerCpuVmExitMaxCycles[cpu])
            g_Hv.PerCpuVmExitMaxCycles[cpu] = dispatchCycles;
        g_Hv.PerCpuVmExitSumCycles[cpu] += dispatchCycles;
    }

    // Fase R1: LAUNCH_FAIL num CPU residente restauraria o frame de 15 GPRs
    // do launch — mas o worker JA retornou dele (e o guest). Restaurar frame
    // morto = corrupcao/hang silencioso (foi o freeze da bancada). Aqui o
    // diagnostico ja esta gravado em p->Failure/g_Hv: bugcheck com dump.
    if (p->ResidentActive && action == SVM_ACTION_LAUNCH_FAIL) {
        ULONG_PTR param3, param4;
        if (code == SVM_EXIT_MSR) {
            // Diagnostic: report the MSR index (RCX) and guest RIP so we can
            // identify which intercepted MSR lacks a handler.
            param3 = (ULONG_PTR)regs->Rcx;
            param4 = (ULONG_PTR)vmcb->State.Rip;
        } else {
            param3 = (ULONG_PTR)vmcb->Control.ExitInfo1;
            param4 = (ULONG_PTR)vmcb->Control.ExitInfo2;
        }
        KeBugCheckEx(HV_BUGCHECK_RESIDENT_EXIT,
                     (ULONG_PTR)vcpu->CpuIndex, (ULONG_PTR)code,
                     param3, param4);
    }
    // R1 freeze-hunt: slow dispatch completo.
    if (vcpu->CpuIndex < HV_MAX_CPUS) {
        InterlockedExchange(&g_Hv.PerCpuExitInFlight[vcpu->CpuIndex], 0);
        InterlockedExchange64((volatile LONG64*)&g_Hv.PerCpuLastExitEndTsc[vcpu->CpuIndex],
                              (LONG64)__rdtsc());
    }
    // R1 0x50 hunt (caso svmb + adjudicacao SOL #2): flush do ASID INCL.
    // GLOBAIS (=3) em todo re-entry ao guest. Custo aceitavel em bancada.
    if (action != SVM_ACTION_LAUNCH_FAIL &&
        action != SVM_ACTION_NATIVE_RETURN &&
        action != SVM_ACTION_PROBE_RETURN) {
        vmcb->Control.TlbControl = SVM_TLB_FLUSH_ENTIRE;
    }
    return action;
}

// Fase R1o: o fast dispatcher conta exits resumidos so em p->VmexitCount
// (gate fail-closed: sem estado global/atomicas naquele corpo). Estes
// helpers agregam para as superficies de status (snapshot/bridge).
UINT64 SvmPhaseCFastExitCountCpu(_In_ ULONG cpu)
{
    PVCPU vcpu;
    PSVM_VCPU p;

    if (cpu >= HV_MAX_CPUS)
        return 0;
    vcpu = g_Hv.Vcpus[cpu];
    if (!vcpu)
        return 0;
    p = SVM_PRIV(vcpu);
    return p ? p->VmexitCount : 0;
}

UINT64 SvmPhaseCFastExitCountTotal(VOID)
{
    UINT64 total = 0;
    ULONG cpu;

    for (cpu = 0; cpu < HV_MAX_CPUS; ++cpu)
        total += SvmPhaseCFastExitCountCpu(cpu);
    return total;
}

VOID SvmPhaseDResetCounters(VOID)
{
    InterlockedExchange64(&g_PhaseDMsrReadCount, 0);
    InterlockedExchange64(&g_PhaseDMsrWriteCount, 0);
    InterlockedExchange64(&g_PhaseDTscWriteCount, 0);
    InterlockedExchange64(&g_PhaseDVcpuPrepareCount, 0);
    InterlockedExchange64(&g_PhaseDLastVmcbTscOffset, 0);
    InterlockedExchange64(&g_PhaseDLastShadowEfer, 0);
    InterlockedExchange64(&g_PhaseDLastShadowApicBase, 0);
    InterlockedExchange(&g_PhaseDValidationMask, 0);
    InterlockedExchange(&g_PhaseDInterceptMask, 0);
    InterlockedExchange(&g_PhaseDSampleCount, 0);
    RtlZeroMemory(g_PhaseDProgramCycles, sizeof(g_PhaseDProgramCycles));
}

VOID SvmPhaseDQuery(_Inout_ PHVLAB_MSR_TSC_RESULT result)
{
    LONG totalSamples;
    ULONG copyCount;
    ULONG start;

    if (!result)
        return;

    result->ActiveCpuCount = (UINT32)ReadNoFence(&g_PhaseDActiveCpuCount);
    result->InterceptMask = (UINT32)ReadNoFence(&g_PhaseDInterceptMask);
    result->ValidationMask = (UINT32)ReadNoFence(&g_PhaseDValidationMask);
    result->LastVmcbTscOffset = (INT64)InterlockedCompareExchange64(
        &g_PhaseDLastVmcbTscOffset, 0, 0);
    result->ShadowEfer = (UINT64)InterlockedCompareExchange64(
        &g_PhaseDLastShadowEfer, 0, 0);
    result->ShadowApicBase = (UINT64)InterlockedCompareExchange64(
        &g_PhaseDLastShadowApicBase, 0, 0);
    result->MsrReadCount = (UINT64)InterlockedCompareExchange64(
        &g_PhaseDMsrReadCount, 0, 0);
    result->MsrWriteCount = (UINT64)InterlockedCompareExchange64(
        &g_PhaseDMsrWriteCount, 0, 0);
    result->TscWriteCount = (UINT64)InterlockedCompareExchange64(
        &g_PhaseDTscWriteCount, 0, 0);
    result->VcpuPrepareCount = (UINT64)InterlockedCompareExchange64(
        &g_PhaseDVcpuPrepareCount, 0, 0);

    totalSamples = ReadNoFence(&g_PhaseDSampleCount);
    if (totalSamples < 0)
        totalSamples = 0;
    copyCount = (ULONG)totalSamples;
    if (copyCount > HVLAB_MSR_TSC_MAX_SAMPLES)
        copyCount = HVLAB_MSR_TSC_MAX_SAMPLES;
    start = (ULONG)(totalSamples - (LONG)copyCount) % HVLAB_MSR_TSC_MAX_SAMPLES;
    result->SampleCount = copyCount;
    result->SampleCapacity = HVLAB_MSR_TSC_MAX_SAMPLES;
    for (ULONG i = 0; i < copyCount; ++i) {
        result->VmcbProgramCycles[i] =
            g_PhaseDProgramCycles[(start + i) % HVLAB_MSR_TSC_MAX_SAMPLES];
    }
}

static __forceinline UINT64 SvmPhaseGReadCounter(
    _In_ volatile LONG64* counter)
{
    return (UINT64)InterlockedCompareExchange64(counter, 0, 0);
}

static __forceinline VOID SvmPhaseGUpdateMaximum(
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

static __forceinline VOID SvmPhaseGUpdateMinimum(
    _Inout_ volatile LONG64* target,
    _In_ UINT64 value)
{
    LONG64 observed = InterlockedCompareExchange64(target, 0, 0);

    while (value < (UINT64)observed) {
        LONG64 previous = InterlockedCompareExchange64(
            target, (LONG64)value, observed);
        if (previous == observed)
            break;
        observed = previous;
    }
}

static __forceinline ULONG SvmPhaseGBucket(UINT64 cycles)
{
    ULONG low = 0;
    ULONG high = HVLAB_PHASEG_BUCKET_COUNT - 1U;

    while (low < high) {
        ULONG middle = low + ((high - low) >> 1);
        if (cycles <= g_PhaseGBucketUpperBounds[middle])
            high = middle;
        else
            low = middle + 1U;
    }
    return low;
}

static __declspec(noinline) VOID SvmPhaseGRecordPath(
    _In_ ULONG path,
    _In_ UINT64 cycles)
{
    PSVM_PHASEG_PATH_COUNTERS counters;

    if (path >= HVLAB_PHASEG_PATH_COUNT)
        return;
    counters = &g_PhaseGPathCounters[path];
    InterlockedIncrement64(&counters->SampleCount);
    InterlockedExchangeAdd64(&counters->TotalCycles, (LONG64)cycles);
    SvmPhaseGUpdateMinimum(&counters->MinimumCycles, cycles);
    SvmPhaseGUpdateMaximum(&counters->MaximumCycles, cycles);
    InterlockedIncrement64(&counters->Buckets[SvmPhaseGBucket(cycles)]);
    InterlockedIncrement64(&g_PhaseGSequence);
}

VOID SvmPhaseGRecordBenchmarkSample(
    _In_ ULONG path,
    _In_ UINT64 cycles)
{
    SvmPhaseGRecordPath(path, cycles);
}

static UINT64 SvmPhaseGPercentile(
    _In_reads_(HVLAB_PHASEG_BUCKET_COUNT) const UINT64* buckets,
    _In_ UINT64 samples,
    _In_ UINT32 percentile)
{
    UINT64 target;
    UINT64 cumulative = 0;
    ULONG index;

    if (samples == 0)
        return 0;
    target = ((samples * percentile) + 99ULL) / 100ULL;
    for (index = 0; index < HVLAB_PHASEG_BUCKET_COUNT; ++index) {
        cumulative += buckets[index];
        if (cumulative >= target)
            return g_PhaseGBucketUpperBounds[index];
    }
    return g_PhaseGBucketUpperBounds[HVLAB_PHASEG_BUCKET_COUNT - 1U];
}

VOID SvmPhaseGInitialize(VOID)
{
    ULONG path;
    ULONG bucket;

    for (path = 0; path < HVLAB_PHASEG_PATH_COUNT; ++path) {
        PSVM_PHASEG_PATH_COUNTERS counters = &g_PhaseGPathCounters[path];
        counters->Version = SVM_PHASEG_COUNTER_VERSION;
        counters->Size = sizeof(*counters);
        counters->Path = path;
        counters->Flags = 0;
        InterlockedExchange64(&counters->SampleCount, 0);
        InterlockedExchange64(&counters->MinimumCycles, MAXLONGLONG);
        InterlockedExchange64(&counters->MaximumCycles, 0);
        InterlockedExchange64(&counters->TotalCycles, 0);
        for (bucket = 0; bucket < HVLAB_PHASEG_BUCKET_COUNT; ++bucket)
            InterlockedExchange64(&counters->Buckets[bucket], 0);
    }
    InterlockedExchange64(&g_PhaseGSequence, 0);
}

NTSTATUS SvmPhaseGResetTelemetry(VOID)
{
    SvmPhaseGInitialize();
    return STATUS_SUCCESS;
}

VOID SvmPhaseGQuery(_Inout_ PHVLAB_PHASEG_RESULT result)
{
    ULONG path;
    ULONG bucket;

    if (!result)
        return;
    for (bucket = 0; bucket < HVLAB_PHASEG_BUCKET_COUNT; ++bucket)
        result->BucketUpperBounds[bucket] = g_PhaseGBucketUpperBounds[bucket];

    for (path = 0; path < HVLAB_PHASEG_PATH_COUNT; ++path) {
        PHVLAB_PHASEG_PATH_RESULT output = &result->Paths[path];
        PSVM_PHASEG_PATH_COUNTERS counters = &g_PhaseGPathCounters[path];
        UINT64 bucketSamples = 0;

        output->Version = HVLAB_PHASEG_VERSION;
        output->Size = sizeof(*output);
        output->Path = path;
        output->Flags = 0;
        output->SampleCount = SvmPhaseGReadCounter(&counters->SampleCount);
        output->MinimumCycles = SvmPhaseGReadCounter(&counters->MinimumCycles);
        if (output->SampleCount == 0)
            output->MinimumCycles = 0;
        output->MaximumCycles = SvmPhaseGReadCounter(&counters->MaximumCycles);
        output->TotalCycles = SvmPhaseGReadCounter(&counters->TotalCycles);
        for (bucket = 0; bucket < HVLAB_PHASEG_BUCKET_COUNT; ++bucket) {
            output->Buckets[bucket] = SvmPhaseGReadCounter(
                &counters->Buckets[bucket]);
            bucketSamples += output->Buckets[bucket];
        }
        if (bucketSamples != output->SampleCount)
            output->Flags |= 1U;
        output->P50Cycles = SvmPhaseGPercentile(
            output->Buckets, bucketSamples, 50U);
        output->P95Cycles = SvmPhaseGPercentile(
            output->Buckets, bucketSamples, 95U);
        output->P99Cycles = SvmPhaseGPercentile(
            output->Buckets, bucketSamples, 99U);
    }
    result->Sequence = SvmPhaseGReadCounter(&g_PhaseGSequence);
    if ((((ULONG_PTR)&g_PhaseGPathCounters[0]) & 63ULL) == 0)
        result->CacheAlignmentMask |= HVLAB_PHASEG_ALIGN_CPUID_COUNTERS;
    if ((((ULONG_PTR)&g_PhaseGPathCounters[1]) & 63ULL) == 0)
        result->CacheAlignmentMask |= HVLAB_PHASEG_ALIGN_MSR_COUNTERS;
}

static VOID SvmAuditQueryPhaseGHistogram(
    _In_ ULONG path,
    _Out_ PHVLAB_LATENCY_HISTOGRAM histogram,
    _In_ UINT64 tscFrequencyHz)
{
    PSVM_PHASEG_PATH_COUNTERS counters;
    UINT64 sequenceBefore;
    UINT64 sequenceAfter;
    UINT64 bucketSamples = 0;
    ULONG bucket;

    if (!histogram || path >= HVLAB_PHASEG_PATH_COUNT)
        return;
    counters = &g_PhaseGPathCounters[path];
    RtlZeroMemory(histogram, sizeof(*histogram));
    histogram->Version = HVLAB_AUDIT_VERSION;
    histogram->Size = sizeof(*histogram);
    histogram->Path = path == HVLAB_PHASEG_PATH_CPUID
        ? HVLAB_AUDIT_PATH_CPUID : HVLAB_AUDIT_PATH_MSR;
    histogram->TscFrequencyHz = tscFrequencyHz;
    sequenceBefore = SvmPhaseGReadCounter(&g_PhaseGSequence);
    histogram->SampleCount = SvmPhaseGReadCounter(&counters->SampleCount);
    histogram->MinimumCycles = SvmPhaseGReadCounter(&counters->MinimumCycles);
    histogram->MaximumCycles = SvmPhaseGReadCounter(&counters->MaximumCycles);
    histogram->TotalCycles = SvmPhaseGReadCounter(&counters->TotalCycles);
    for (bucket = 0; bucket < HVLAB_AUDIT_BUCKET_COUNT; ++bucket) {
        histogram->BucketUpperBounds[bucket] = g_PhaseGBucketUpperBounds[bucket];
        histogram->Buckets[bucket] = SvmPhaseGReadCounter(
            &counters->Buckets[bucket]);
        bucketSamples += histogram->Buckets[bucket];
    }
    sequenceAfter = SvmPhaseGReadCounter(&g_PhaseGSequence);
    if (sequenceAfter != sequenceBefore || bucketSamples != histogram->SampleCount)
        histogram->Flags |= HVLAB_HISTOGRAM_FLAG_SNAPSHOT_RACED;
    if (histogram->SampleCount == 0) {
        histogram->MinimumCycles = 0;
        histogram->Flags |= HVLAB_HISTOGRAM_FLAG_NO_SAMPLES;
    }
    histogram->P50Cycles = SvmPhaseGPercentile(
        histogram->Buckets, bucketSamples, 50U);
    histogram->P95Cycles = SvmPhaseGPercentile(
        histogram->Buckets, bucketSamples, 95U);
    histogram->P99Cycles = SvmPhaseGPercentile(
        histogram->Buckets, bucketSamples, 99U);
}

static VOID SvmAuditQueryNptHistogram(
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
    histogram->Path = HVLAB_AUDIT_PATH_NPT;
    histogram->TscFrequencyHz = tscFrequencyHz;
    for (index = 0; index < HVLAB_AUDIT_BUCKET_COUNT; ++index)
        histogram->BucketUpperBounds[index] = g_PhaseGBucketUpperBounds[index];

    sequenceBefore = InterlockedCompareExchange(&g_NpfSampleSequence, 0, 0);
    available = sequenceBefore > 0 ? (ULONG)sequenceBefore : 0U;
    if (available > SVM_NPF_SAMPLE_COUNT)
        available = SVM_NPF_SAMPLE_COUNT;
    histogram->MinimumCycles = ~0ULL;
    for (index = 0; index < available; ++index) {
        UINT64 cycles = (UINT64)InterlockedCompareExchange64(
            &g_NpfLatencySamples[index], 0, 0);
        if (cycles == 0)
            continue;
        if (cycles < histogram->MinimumCycles)
            histogram->MinimumCycles = cycles;
        if (cycles > histogram->MaximumCycles)
            histogram->MaximumCycles = cycles;
        histogram->TotalCycles += cycles;
        ++histogram->SampleCount;
        ++histogram->Buckets[SvmPhaseGBucket(cycles)];
    }
    sequenceAfter = InterlockedCompareExchange(&g_NpfSampleSequence, 0, 0);
    if (sequenceAfter != sequenceBefore)
        histogram->Flags |= HVLAB_HISTOGRAM_FLAG_SNAPSHOT_RACED;
    if (histogram->SampleCount == 0) {
        histogram->MinimumCycles = 0;
        histogram->Flags |= HVLAB_HISTOGRAM_FLAG_NO_SAMPLES;
    }
    histogram->P50Cycles = SvmPhaseGPercentile(
        histogram->Buckets, histogram->SampleCount, 50U);
    histogram->P95Cycles = SvmPhaseGPercentile(
        histogram->Buckets, histogram->SampleCount, 95U);
    histogram->P99Cycles = SvmPhaseGPercentile(
        histogram->Buckets, histogram->SampleCount, 99U);
}

VOID SvmAuditQueryLatency(
    _In_ ULONG path,
    _Out_ PHVLAB_LATENCY_HISTOGRAM histogram,
    _In_ UINT64 tscFrequencyHz)
{
    if (path == HVLAB_AUDIT_PATH_CPUID)
        SvmAuditQueryPhaseGHistogram(HVLAB_PHASEG_PATH_CPUID,
                                     histogram, tscFrequencyHz);
    else if (path == HVLAB_AUDIT_PATH_MSR)
        SvmAuditQueryPhaseGHistogram(HVLAB_PHASEG_PATH_MSR,
                                     histogram, tscFrequencyHz);
    else if (path == HVLAB_AUDIT_PATH_NPT)
        SvmAuditQueryNptHistogram(histogram, tscFrequencyHz);
}

static BOOLEAN SvmAuditAppendMemoryRegion(
    _Inout_ PHVLAB_MEMORY_MAP_REPORT report,
    _In_opt_ const VOID* base,
    _In_ UINT64 size,
    _In_ UINT32 type)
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
    entry->Permissions = HVLAB_MEMORY_PERMISSION_READ |
                         HVLAB_MEMORY_PERMISSION_WRITE;
    if ((((ULONG_PTR)base) & 63ULL) == 0)
        entry->Flags |= HVLAB_MEMORY_ENTRY_FLAG_CACHE_ALIGNED;
    return TRUE;
}

BOOLEAN SvmAuditAppendMemoryMap(_Inout_ PHVLAB_MEMORY_MAP_REPORT report)
{
    BOOLEAN complete = TRUE;

    complete = SvmAuditAppendMemoryRegion(
        report, g_PhaseGPathCounters, sizeof(g_PhaseGPathCounters),
        HVLAB_MEMORY_TYPE_TELEMETRY) && complete;
    complete = SvmAuditAppendMemoryRegion(
        report, g_NptValidation, sizeof(g_NptValidation),
        HVLAB_MEMORY_TYPE_SVM_STATE) && complete;
    complete = SvmAuditAppendMemoryRegion(
        report, (const VOID*)g_NpfLatencySamples, sizeof(g_NpfLatencySamples),
        HVLAB_MEMORY_TYPE_TELEMETRY) && complete;
    complete = SvmAuditAppendMemoryRegion(
        report, g_PhaseFConfigs, sizeof(g_PhaseFConfigs),
        HVLAB_MEMORY_TYPE_CONFIGURATION) && complete;
    complete = SvmAuditAppendMemoryRegion(
        report, g_PhaseFEvents, sizeof(g_PhaseFEvents),
        HVLAB_MEMORY_TYPE_TELEMETRY) && complete;
    return complete;
}

VOID SvmAuditIntegrityHash(
    _Out_writes_(HVLAB_AUDIT_INTEGRITY_HASH_SIZE) UINT8* digest,
    _Out_ UINT64* criticalBytes)
{
    UINT8 componentDigests[5][HVLAB_AUDIT_INTEGRITY_HASH_SIZE];

    if (!digest || !criticalBytes)
        return;
    HvSha256Buffer((const UINT8*)g_PhaseGPathCounters,
                   sizeof(g_PhaseGPathCounters), componentDigests[0]);
    HvSha256Buffer((const UINT8*)g_NptValidation,
                   sizeof(g_NptValidation), componentDigests[1]);
    HvSha256Buffer((const UINT8*)g_NpfLatencySamples,
                   sizeof(g_NpfLatencySamples), componentDigests[2]);
    HvSha256Buffer((const UINT8*)g_PhaseFConfigs,
                   sizeof(g_PhaseFConfigs), componentDigests[3]);
    HvSha256Buffer((const UINT8*)g_PhaseFEvents,
                   sizeof(g_PhaseFEvents), componentDigests[4]);
    HvSha256Buffer((const UINT8*)componentDigests, sizeof(componentDigests), digest);
    *criticalBytes = sizeof(g_PhaseGPathCounters) + sizeof(g_NptValidation) +
                     sizeof(g_NpfLatencySamples) + sizeof(g_PhaseFConfigs) +
                     sizeof(g_PhaseFEvents);
    RtlSecureZeroMemory(componentDigests, sizeof(componentDigests));
}


HV_HAL_OPS g_SvmOps = {
    SvmIsSupported,
    SvmVcpuAlloc,
    SvmVcpuFree,
    SvmRootEnter,
    SvmLaunch,
    SvmEject,
    SvmRootLeave,
    NULL,  // TranslateExit (policy B3, not Phase C)
    NULL,  // AdvanceGuestRip
    SvmNpBuildIdentity,
    SvmNpDestroy,
    SvmNpInvalidate,
    SvmGetEptState,
};