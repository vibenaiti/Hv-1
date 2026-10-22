// ============================================================================
// hvcore_types.h — canonical kernel core state
// Leaf header: kernel primitives and shared state only; no subsystem APIs.
// ============================================================================
#pragma once
#include <ntddk.h>
#include "../hv_types.h"
#include "timing_comp_types.h"
#include "../hv_gatekeeper_types.h"
#include "../abi/hvlab_ioctl.h"
typedef struct _HVP_IDENTITY_ENGINE HVP_IDENTITY_ENGINE;

#define HV_HOST_STACK_SIZE   (24 * 1024)
#define HV_MAX_CPUS          64
#define RESTORE_QUEUE_MAX    4

#define HV_TAG_VCPU 'UCVH'
#define HV_TAG_EPT  'TPEH'
#define HV_TAG_NPT  'TPNH'
#define HV_TAG_MSR  'RSMH'
#define HV_TAG_STACK 'KTSH'
#define HV_TAG_LINK 'LMYH'

typedef struct _HV_HAL_OPS HV_HAL_OPS, *PHV_HAL_OPS;
typedef struct _HV_EXIT_CONTEXT HV_EXIT_CONTEXT, *PHV_EXIT_CONTEXT;
typedef struct _EPT_STATE EPT_STATE, *PEPT_STATE;
typedef struct _NESTED_VCPU_STATE NESTED_VCPU_STATE, *PNESTED_VCPU_STATE;
typedef struct _NESTED_EPT_STATE NESTED_EPT_STATE, *PNESTED_EPT_STATE;

typedef struct _GUEST_REGS {
    UINT64 R15, R14, R13, R12, R11, R10, R9, R8;
    UINT64 Rdi, Rsi, Rbp, Rbx, Rdx, Rcx, Rax;
    UINT64 ExitTsc;
    UINT64 DispatchStartTsc;
    UINT64 DispatchEndTsc;
    UINT64 ReentryTsc;
    UINT64 VmEntryTsc;
} GUEST_REGS, *PGUEST_REGS;

typedef enum _HV_STATE_CODE {
    HvStateOff = 0,
    HvStateStarting = 1,
    HvStateOn = 2,
    HvStateStopping = 3
} HV_STATE_CODE;

// TIMING_COMPENSATOR is intentionally cache-line aligned.  MSVC warning C4324
// reports the resulting VCPU padding even though that padding is the contract.
#pragma warning(push)
#pragma warning(disable:4324)
typedef struct _VCPU {
    // ABI with vmx_arch.asm/svm_arch.asm: never move these fields.
    UINT64 EjectRsp;
    UINT64 EjectRip;

    ULONG  CpuIndex;
    UINT32 VcpuId;
    PVOID  HostStack;
    LONG   Launched;
    UINT32 LaunchError;

    INT64  TscOffset;
    UINT64 LastGuestTsc;
    UINT64 ExitTscAccum;
    UINT32 ExitTscCount;
    UINT64 InterruptEntryTsc;
    UINT64 TscFrequency;

    UINT64 ExitCounts[64];
    LONG   MtfArmed;
    UINT64 RestoreQueue[RESTORE_QUEUE_MAX];
    UINT32 RestoreCount;

    TIMING_COMPENSATOR TimingComp;
    HIC_GATEKEEPER_VCPU_STATE Gatekeeper;
    PVOID HicInterceptorState;
    PVOID IoPortState;
    PVOID SevGhcb;

    PVOID IdentityEngine;
    BOOLEAN IdentityEngineInitialized;

    PVOID EptShadowState;          // EPT shadow per-vCPU state
    PVOID NptShadowState;          // NPT shadow per-vCPU state

    PVOID BackendPrivate;
} VCPU, *PVCPU;
#pragma warning(pop)

C_ASSERT(FIELD_OFFSET(VCPU, EjectRsp) == 0);
C_ASSERT(FIELD_OFFSET(VCPU, EjectRip) == 8);

typedef struct _HV_GLOBAL {
    LONG   State;
    LONG   GuestCount;
    LONG   VmxOnCount;
    ULONG  CpuCount;
    UINT64 SystemCr3;
    BOOLEAN InveptSingleSupported;
    UINT32 LastStartStatus;
    UINT32 Vendor;
    PHV_HAL_OPS Hal;
    UINT32 WorkerCode[HV_MAX_CPUS];
    UINT32 LaunchError[HV_MAX_CPUS];
    PVCPU  Vcpus[HV_MAX_CPUS];
    volatile LONG64 BackendPageAlloc;
    volatile LONG64 BackendPageFree;
    volatile LONG64 VmEntryCount;
    volatile LONG64 VmExitCount;
    volatile LONG64 EjectCount;

    // Phase C Telemetry — bounded, non-paged, no alloc, IRQL-safe
    UINT64 DriverEntryBeginTsc;
    UINT64 HvStartBeginTsc;
    UINT64 HvStartEndTsc;
    UINT64 HvStopBeginTsc;
    UINT64 HvStopEndTsc;
    UINT64 HvStartLatencyCycles;
    UINT64 HvStopLatencyCycles;
    UINT64 VmExitLatencyMinCycles;
    UINT64 VmExitLatencyMaxCycles;
    UINT64 VmExitLatencySumCycles;
    UINT64 TscFrequencyHz;

    // Phase C single-CPU probe evidence.  Written with bounded scalar stores
    // only; no allocation, locks or text logging in the VMEXIT path.
    volatile LONG ProbeStage[HV_MAX_CPUS];
    UINT64 ProbeExitCode[HV_MAX_CPUS];
    UINT64 ProbeExitInfo1[HV_MAX_CPUS];
    UINT64 ProbeExitInfo2[HV_MAX_CPUS];
    UINT64 ProbeGuestRip[HV_MAX_CPUS];
    volatile LONG ProbeFinalStatus[HV_MAX_CPUS];

    // Multi-CPU persistent telemetry
    UINT64 PerCpuHvStartLatency[HV_MAX_CPUS];
    UINT64 PerCpuVmEntryCount[HV_MAX_CPUS];
    UINT64 PerCpuVmExitCount[HV_MAX_CPUS];
    UINT64 PerCpuVmExitMinCycles[HV_MAX_CPUS];
    UINT64 PerCpuVmExitMaxCycles[HV_MAX_CPUS];
    UINT64 PerCpuVmExitSumCycles[HV_MAX_CPUS];
    volatile LONG64 PerCpuRestoreAttemptCount[HV_MAX_CPUS];
    volatile LONG64 PerCpuRestoreSuccessCount[HV_MAX_CPUS];
    volatile LONG64 PerCpuRestoreFailureCount[HV_MAX_CPUS];
    volatile LONG64 PerCpuCr3MismatchCount[HV_MAX_CPUS];
    volatile LONG64 PerCpuCr3RepairCount[HV_MAX_CPUS];
    volatile LONG64 PerCpuNptAlignmentFailureCount[HV_MAX_CPUS];
    UINT64 PerCpuRestoreLatencyMinCycles[HV_MAX_CPUS];
    UINT64 PerCpuRestoreLatencyMaxCycles[HV_MAX_CPUS];
    UINT64 PerCpuRestoreLatencySumCycles[HV_MAX_CPUS];

    // R1 freeze-hunt: janela do ultimo VMEXIT por CPU (TSC inline, sem debugger).
    // InFlight: 0=idle, 1=fast dispatch, 2=slow dispatch. Se o freeze pegar um
    // CPU com InFlight!=0, o CPU morreu EM ROOT naquele trecho — LastExitCode
    // diz qual handler e Begin/EndTsc dao a janela exata.
    volatile LONG64 PerCpuLastExitBeginTsc[HV_MAX_CPUS];
    volatile LONG64 PerCpuLastExitEndTsc[HV_MAX_CPUS];
    volatile LONG64 PerCpuLastExitCode[HV_MAX_CPUS];
    volatile LONG   PerCpuExitInFlight[HV_MAX_CPUS];
    // R1 freeze-hunt 2: contexto do guest no ultimo exit — RIP e RFLAGS.
    // Num wedge por IPI perdido, o RIP/RFLAGS congela num spin do kernel
    // (tipicamente IF=0 em loop de espera de rendezvous).
    volatile LONG64 PerCpuLastGuestRip[HV_MAX_CPUS];
    volatile LONG64 PerCpuLastGuestRflags[HV_MAX_CPUS];
    // R1 0x50 hunt: ExitInfo2 do ultimo exit (#PF interceptado = CR2 do guest).
    volatile LONG64 PerCpuLastExitInfo2[HV_MAX_CPUS];
    // R1 freeze-hunt 3: ExitInfo1 capturado no ENTRY do fast dispatch
    // (MSR: 0=rd/1=wr; NPF: error code). Escrito antes dos handlers.
    volatile LONG64 PerCpuLastExitInfo1[HV_MAX_CPUS];
    // SOL #1: quantos #PF chegaram com evento em voo (ExitIntInfo.V=1).
    volatile LONG64 PerCpuPfPendingEventCount[HV_MAX_CPUS];

    // Sprint 2 raw timing profiles: fixed storage, per CPU, no allocation.
    volatile LONG64 PerCpuTimingSampleCount[HV_MAX_CPUS][HVLAB_PHASEC_TIMING_STAGES];
    UINT64 PerCpuTimingMinCycles[HV_MAX_CPUS][HVLAB_PHASEC_TIMING_STAGES];
    UINT64 PerCpuTimingMaxCycles[HV_MAX_CPUS][HVLAB_PHASEC_TIMING_STAGES];
    UINT64 PerCpuTimingSumCycles[HV_MAX_CPUS][HVLAB_PHASEC_TIMING_STAGES];
    UINT64 PerCpuTimingSumSquares[HV_MAX_CPUS][HVLAB_PHASEC_TIMING_STAGES];
    volatile LONG64 PerCpuTimingBucketCount[HV_MAX_CPUS][HVLAB_PHASEC_TIMING_STAGES][HVLAB_PHASEC_TIMING_BUCKETS];
    volatile LONG64 PerCpuExitCauseCount[HV_MAX_CPUS][HVLAB_PHASEC_EXIT_CAUSES];
    UINT64 PerCpuExitCauseLatencyMinCycles[HV_MAX_CPUS][HVLAB_PHASEC_EXIT_CAUSES];
    UINT64 PerCpuExitCauseLatencyMaxCycles[HV_MAX_CPUS][HVLAB_PHASEC_EXIT_CAUSES];
    UINT64 PerCpuExitCauseLatencySumCycles[HV_MAX_CPUS][HVLAB_PHASEC_EXIT_CAUSES];

    // Sprint 5A component profiles: dispatcher decision vs. handler cost.
    UINT64 PerCpuExitCauseDispatchMinCycles[HV_MAX_CPUS][HVLAB_PHASEC_EXIT_CAUSES];
    UINT64 PerCpuExitCauseDispatchMaxCycles[HV_MAX_CPUS][HVLAB_PHASEC_EXIT_CAUSES];
    UINT64 PerCpuExitCauseDispatchSumCycles[HV_MAX_CPUS][HVLAB_PHASEC_EXIT_CAUSES];
    UINT64 PerCpuExitCauseDispatchSumSquares[HV_MAX_CPUS][HVLAB_PHASEC_EXIT_CAUSES];
    volatile LONG64 PerCpuExitCauseDispatchBucketCount[HV_MAX_CPUS][HVLAB_PHASEC_EXIT_CAUSES][HVLAB_PHASEC_TIMING_BUCKETS];
    UINT64 PerCpuExitCauseHandlerMinCycles[HV_MAX_CPUS][HVLAB_PHASEC_EXIT_CAUSES];
    UINT64 PerCpuExitCauseHandlerMaxCycles[HV_MAX_CPUS][HVLAB_PHASEC_EXIT_CAUSES];
    UINT64 PerCpuExitCauseHandlerSumCycles[HV_MAX_CPUS][HVLAB_PHASEC_EXIT_CAUSES];
    UINT64 PerCpuExitCauseHandlerSumSquares[HV_MAX_CPUS][HVLAB_PHASEC_EXIT_CAUSES];
    volatile LONG64 PerCpuExitCauseHandlerBucketCount[HV_MAX_CPUS][HVLAB_PHASEC_EXIT_CAUSES][HVLAB_PHASEC_TIMING_BUCKETS];

    // Sprint 4 control plane: double-buffered, immutable active profile.
    HVLAB_CONFIG_PROFILE ConfigProfiles[2];
    volatile LONG ActiveConfigSlot;
    volatile LONG64 ConfigGeneration;
} HV_GLOBAL, *PHV_GLOBAL;

extern HV_GLOBAL g_Hv;

static __forceinline const HVLAB_CONFIG_PROFILE* HvActiveConfigProfile(VOID)
{
    LONG slot = ReadNoFence(&g_Hv.ActiveConfigSlot) & 1;
    return &g_Hv.ConfigProfiles[slot];
}

static __forceinline ULONG HvCurrentCpuIndex(VOID)
{
    PROCESSOR_NUMBER pn;
    KeGetCurrentProcessorNumberEx(&pn);
    return KeGetProcessorIndexFromNumber(&pn);
}

// Forward declaration for telemetry (avoids circular include)
typedef struct _HVLAB_STATUS HVLAB_STATUS, *PHVLAB_STATUS;

// ============================================================================
// Phase C Telemetry — bounded, non-paged, IRQL-safe, zero alloc in hot path
// ============================================================================
static __forceinline UINT64 HvTelemetryNow(VOID)
{
    return __rdtsc();
}

static __forceinline UINT64 HvTelemetryNowSerialized(VOID)
{
    UINT32 aux = 0;
    UINT64 tsc;
    _ReadWriteBarrier();
    tsc = __rdtscp(&aux);
    _ReadWriteBarrier();
    return tsc;
}

static const UINT64 g_HvTimingBucketUpperBounds[HVLAB_PHASEC_TIMING_BUCKETS] = {
    64ULL, 128ULL, 256ULL, 512ULL, 1024ULL, 2048ULL, 4096ULL, 8192ULL,
    16384ULL, 32768ULL, 65536ULL, 131072ULL, 262144ULL, 524288ULL,
    1048576ULL, ~0ULL
};

static __forceinline ULONG HvTelemetryTimingBucket(UINT64 cycles)
{
    if (cycles <= 64ULL) return 0;
    if (cycles <= 128ULL) return 1;
    if (cycles <= 256ULL) return 2;
    if (cycles <= 512ULL) return 3;
    if (cycles <= 1024ULL) return 4;
    if (cycles <= 2048ULL) return 5;
    if (cycles <= 4096ULL) return 6;
    if (cycles <= 8192ULL) return 7;
    if (cycles <= 16384ULL) return 8;
    if (cycles <= 32768ULL) return 9;
    if (cycles <= 65536ULL) return 10;
    if (cycles <= 131072ULL) return 11;
    if (cycles <= 262144ULL) return 12;
    if (cycles <= 524288ULL) return 13;
    if (cycles <= 1048576ULL) return 14;
    return 15;
}

#define HV_TELEMETRY_INIT_MIN_MAX(min, max, sum) \
    do { (min) = (UINT64)-1; (max) = 0; (sum) = 0; } while (0)

#define HV_TELEMETRY_UPDATE_MIN_MAX(min, max, sum, val) \
    do { \
        if ((val) < (min)) (min) = (val); \
        if ((val) > (max)) (max) = (val); \
        (sum) += (val); \
    } while (0)

#define HV_TELEMETRY_LATENCY(startTsc, endTsc, fieldMin, fieldMax, fieldSum) \
    do { \
        UINT64 _lat = (endTsc) - (startTsc); \
        HV_TELEMETRY_UPDATE_MIN_MAX(fieldMin, fieldMax, fieldSum, _lat); \
    } while (0)

static __forceinline VOID HvTelemetryRecordVmExitLatency(UINT64 startTsc, UINT64 endTsc)
{
    UINT64 latency = endTsc - startTsc;
    if (latency < g_Hv.VmExitLatencyMinCycles) g_Hv.VmExitLatencyMinCycles = latency;
    if (latency > g_Hv.VmExitLatencyMaxCycles) g_Hv.VmExitLatencyMaxCycles = latency;
    g_Hv.VmExitLatencySumCycles += latency;
}

static __forceinline VOID HvTelemetryRecordTiming(
    ULONG cpu, ULONG stage, UINT64 cycles)
{
    if (cpu >= HV_MAX_CPUS || stage >= HVLAB_PHASEC_TIMING_STAGES)
        return;

    if (g_Hv.PerCpuTimingSampleCount[cpu][stage] == 0 ||
        cycles < g_Hv.PerCpuTimingMinCycles[cpu][stage])
        g_Hv.PerCpuTimingMinCycles[cpu][stage] = cycles;
    if (cycles > g_Hv.PerCpuTimingMaxCycles[cpu][stage])
        g_Hv.PerCpuTimingMaxCycles[cpu][stage] = cycles;
    g_Hv.PerCpuTimingSumCycles[cpu][stage] += cycles;
    if (cycles > 0 && cycles > (~0ULL / cycles))
        g_Hv.PerCpuTimingSumSquares[cpu][stage] = ~0ULL;
    else if (g_Hv.PerCpuTimingSumSquares[cpu][stage] != ~0ULL) {
        UINT64 square = cycles * cycles;
        if (g_Hv.PerCpuTimingSumSquares[cpu][stage] > ~0ULL - square)
            g_Hv.PerCpuTimingSumSquares[cpu][stage] = ~0ULL;
        else
            g_Hv.PerCpuTimingSumSquares[cpu][stage] += square;
    }
    InterlockedIncrement64(&g_Hv.PerCpuTimingSampleCount[cpu][stage]);
    InterlockedIncrement64(&g_Hv.PerCpuTimingBucketCount[cpu][stage]
        [HvTelemetryTimingBucket(cycles)]);
}

// Fase R1o: exits resumidos no fast path vivem por-vCPU (svm_phaseC.c);
// o snapshot agrega sem tocar o fast dispatcher.
UINT64 SvmPhaseCFastExitCountCpu(_In_ ULONG cpu);
UINT64 SvmPhaseCFastExitCountTotal(VOID);

static __forceinline VOID HvTelemetrySnapshot(PHVLAB_STATUS st)
{
    if (!st) return;
    st->VmEntryCount = g_Hv.VmEntryCount;
    st->VmExitCount = g_Hv.VmExitCount + SvmPhaseCFastExitCountTotal();
    st->EjectCount = g_Hv.EjectCount;
    st->HvStartLatencyCycles = g_Hv.HvStartLatencyCycles;
    st->HvStopLatencyCycles = g_Hv.HvStopLatencyCycles;
    st->VmExitLatencyMinCycles = g_Hv.VmExitCount
                               ? g_Hv.VmExitLatencyMinCycles : 0;
    st->VmExitLatencyMaxCycles = g_Hv.VmExitLatencyMaxCycles;
    st->VmExitLatencySumCycles = g_Hv.VmExitLatencySumCycles;
    for (ULONG i = 0; i < 7; i++) {
        st->WorkerCode[i] = g_Hv.WorkerCode[i];
        st->LaunchError[i] = g_Hv.LaunchError[i];
    }
    st->TscFrequencyHz = g_Hv.TscFrequencyHz;
    st->ConfigGeneration = (UINT64)ReadNoFence64(&g_Hv.ConfigGeneration);
    st->ConfigMode = HvActiveConfigProfile()->Mode;
    st->ConfigReserved = 0;
    st->TelemetryVersion = HVLAB_PHASEC_TELEMETRY_VERSION;
    st->TimingVersion = HVLAB_PHASEC_TIMING_VERSION;
    st->TimingBucketCount = HVLAB_PHASEC_TIMING_BUCKETS;
    for (ULONG b = 0; b < HVLAB_PHASEC_TIMING_BUCKETS; b++)
        st->TimingBucketUpperBounds[b] = g_HvTimingBucketUpperBounds[b];

    // Multi-CPU persistent telemetry
    for (ULONG i = 0; i < HV_MAX_CPUS; i++) {
        st->PerCpuHvStartLatency[i] = g_Hv.PerCpuHvStartLatency[i];
        st->PerCpuVmEntryCount[i] = g_Hv.PerCpuVmEntryCount[i];
        st->PerCpuVmExitCount[i] = g_Hv.PerCpuVmExitCount[i] +
                                   SvmPhaseCFastExitCountCpu(i);
        st->PerCpuVmExitMinCycles[i] = g_Hv.PerCpuVmExitMinCycles[i];
        st->PerCpuVmExitMaxCycles[i] = g_Hv.PerCpuVmExitMaxCycles[i];
        st->PerCpuVmExitSumCycles[i] = g_Hv.PerCpuVmExitSumCycles[i];
        st->PerCpuRestoreAttemptCount[i] = g_Hv.PerCpuRestoreAttemptCount[i];
        st->PerCpuRestoreSuccessCount[i] = g_Hv.PerCpuRestoreSuccessCount[i];
        st->PerCpuRestoreFailureCount[i] = g_Hv.PerCpuRestoreFailureCount[i];
        st->PerCpuCr3MismatchCount[i] = g_Hv.PerCpuCr3MismatchCount[i];
        st->PerCpuCr3RepairCount[i] = g_Hv.PerCpuCr3RepairCount[i];
        st->PerCpuNptAlignmentFailureCount[i] = g_Hv.PerCpuNptAlignmentFailureCount[i];
        st->PerCpuRestoreLatencyMinCycles[i] = g_Hv.PerCpuRestoreLatencyMinCycles[i];
        st->PerCpuRestoreLatencyMaxCycles[i] = g_Hv.PerCpuRestoreLatencyMaxCycles[i];
        st->PerCpuRestoreLatencySumCycles[i] = g_Hv.PerCpuRestoreLatencySumCycles[i];
        // R1 freeze-hunt debug
        st->PerCpuLastExitBeginTsc[i] = (UINT64)g_Hv.PerCpuLastExitBeginTsc[i];
        st->PerCpuLastExitEndTsc[i] = (UINT64)g_Hv.PerCpuLastExitEndTsc[i];
        st->PerCpuLastExitCode[i] = (UINT64)g_Hv.PerCpuLastExitCode[i];
        st->PerCpuExitInFlight[i] = (UINT32)g_Hv.PerCpuExitInFlight[i];
        st->PerCpuLastGuestRip[i] = (UINT64)g_Hv.PerCpuLastGuestRip[i];
        st->PerCpuLastGuestRflags[i] = (UINT64)g_Hv.PerCpuLastGuestRflags[i];
        st->PerCpuLastExitInfo2[i] = (UINT64)g_Hv.PerCpuLastExitInfo2[i];
        st->PerCpuLastExitInfo1[i] = (UINT64)g_Hv.PerCpuLastExitInfo1[i];
        st->PerCpuPfPendingEventCount[i] = (UINT64)g_Hv.PerCpuPfPendingEventCount[i];
        for (ULONG s = 0; s < HVLAB_PHASEC_TIMING_STAGES; s++) {
            st->PerCpuTimingSampleCount[i][s] = g_Hv.PerCpuTimingSampleCount[i][s];
            st->PerCpuTimingMinCycles[i][s] = g_Hv.PerCpuTimingMinCycles[i][s];
            st->PerCpuTimingMaxCycles[i][s] = g_Hv.PerCpuTimingMaxCycles[i][s];
            st->PerCpuTimingSumCycles[i][s] = g_Hv.PerCpuTimingSumCycles[i][s];
            st->PerCpuTimingSumSquares[i][s] = g_Hv.PerCpuTimingSumSquares[i][s];
            for (ULONG b = 0; b < HVLAB_PHASEC_TIMING_BUCKETS; b++)
                st->PerCpuTimingBucketCount[i][s][b] =
                    g_Hv.PerCpuTimingBucketCount[i][s][b];
        }
        for (ULONG c = 0; c < HVLAB_PHASEC_EXIT_CAUSES; c++) {
            st->PerCpuExitCauseCount[i][c] = g_Hv.PerCpuExitCauseCount[i][c];
            st->PerCpuExitCauseLatencyMinCycles[i][c] =
                g_Hv.PerCpuExitCauseLatencyMinCycles[i][c];
            st->PerCpuExitCauseLatencyMaxCycles[i][c] =
                g_Hv.PerCpuExitCauseLatencyMaxCycles[i][c];
            st->PerCpuExitCauseLatencySumCycles[i][c] =
                g_Hv.PerCpuExitCauseLatencySumCycles[i][c];
            st->PerCpuExitCauseDispatchMinCycles[i][c] =
                g_Hv.PerCpuExitCauseDispatchMinCycles[i][c];
            st->PerCpuExitCauseDispatchMaxCycles[i][c] =
                g_Hv.PerCpuExitCauseDispatchMaxCycles[i][c];
            st->PerCpuExitCauseDispatchSumCycles[i][c] =
                g_Hv.PerCpuExitCauseDispatchSumCycles[i][c];
            st->PerCpuExitCauseDispatchSumSquares[i][c] =
                g_Hv.PerCpuExitCauseDispatchSumSquares[i][c];
            st->PerCpuExitCauseHandlerMinCycles[i][c] =
                g_Hv.PerCpuExitCauseHandlerMinCycles[i][c];
            st->PerCpuExitCauseHandlerMaxCycles[i][c] =
                g_Hv.PerCpuExitCauseHandlerMaxCycles[i][c];
            st->PerCpuExitCauseHandlerSumCycles[i][c] =
                g_Hv.PerCpuExitCauseHandlerSumCycles[i][c];
            st->PerCpuExitCauseHandlerSumSquares[i][c] =
                g_Hv.PerCpuExitCauseHandlerSumSquares[i][c];
            for (ULONG b = 0; b < HVLAB_PHASEC_TIMING_BUCKETS; b++) {
                st->PerCpuExitCauseDispatchBucketCount[i][c][b] =
                    g_Hv.PerCpuExitCauseDispatchBucketCount[i][c][b];
                st->PerCpuExitCauseHandlerBucketCount[i][c][b] =
                    g_Hv.PerCpuExitCauseHandlerBucketCount[i][c][b];
            }
        }
    }
}

#define HV_ACTION_CONTINUE 0
#define HV_ACTION_RESUME   1
#define HV_ACTION_EJECT    2
