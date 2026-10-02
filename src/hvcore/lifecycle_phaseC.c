// ============================================================================
// lifecycle_phaseC.c — Phase C: minimal root-mode entry for SafeLab.
// Links against validated SafeLab modules only: HAL, EPT, NPT, VMCS, SVM, Lifecycle.
// No legacy dependencies (spoofing, stealth, evasion, etc.).
// ============================================================================
#include <ntddk.h>
#include <intrin.h>
#include "hardware/hv_hal.h"
#include "lifecycle/lifecycle_runtime_api.h"
#include "core/hvcore_types.h"
#include "hv_svm.h"

// STATUS_ALREADY_STARTED não está no ntstatus.h — usar STATUS_ALREADY_COMMITTED
#ifndef STATUS_ALREADY_STARTED
#define STATUS_ALREADY_STARTED STATUS_ALREADY_COMMITTED
#endif

HV_GLOBAL g_Hv;

static BOOLEAN HvBitmapWithinActiveCpuCount(UINT64 bitmap, ULONG maxCpu)
{
    if (maxCpu == 0)
        return bitmap == 0;
    if (maxCpu >= 64)
        return TRUE;

    UINT64 allowed = (1ULL << maxCpu) - 1ULL;
    return (bitmap & ~allowed) == 0;
}



// ---------------------------------------------------------------------------
// Alocação por vCPU (PASSIVE): parte comum aqui; regiões de ISA via ops
// ---------------------------------------------------------------------------
static PVCPU HvAllocVcpu(ULONG cpu, NTSTATUS* allocStatus)
{
    *allocStatus = STATUS_INSUFFICIENT_RESOURCES;
    PVCPU v = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*v), HV_TAG_VCPU);
    if (!v) return NULL;
    RtlZeroMemory(v, sizeof(*v));
    v->CpuIndex = cpu;
    v->VcpuId = cpu;

    v->HostStack = ExAllocatePool2(POOL_FLAG_NON_PAGED, HV_HOST_STACK_SIZE,
                                   HV_TAG_STACK);
    if (!v->HostStack) goto fail;

    *allocStatus = g_Hal->VcpuAlloc(v);
    if (!NT_SUCCESS(*allocStatus))
        goto fail;
    return v;

fail:
    if (v->BackendPrivate) g_Hal->VcpuFree(v);
    if (v->HostStack) ExFreePoolWithTag(v->HostStack, HV_TAG_STACK);
    ExFreePoolWithTag(v, HV_TAG_VCPU);
    return NULL;
}

static VOID HvFreeVcpu(PVCPU v)
{
    if (!v) return;
    if (v->BackendPrivate) g_Hal->VcpuFree(v);
    if (v->HostStack) ExFreePoolWithTag(v->HostStack, HV_TAG_STACK);
    ExFreePoolWithTag(v, HV_TAG_VCPU);
}

static VOID HvCleanupPassive(VOID)
{
    for (ULONG i = 0; i < HV_MAX_CPUS; i++) {
        if (g_Hv.Vcpus[i]) {
            HvFreeVcpu(g_Hv.Vcpus[i]);
            g_Hv.Vcpus[i] = NULL;
        }
    }
}

// ---------------------------------------------------------------------------
// Single-CPU probe worker.  It runs synchronously on an affinity-pinned
// system thread and is already back in native mode when it returns.
// ---------------------------------------------------------------------------
static ULONG_PTR HvProbeWorker(ULONG_PTR Context)
{
    PVCPU v = (PVCPU)Context;
    ULONG cpu = v ? v->CpuIndex : HV_MAX_CPUS;
    ULONG_PTR code;

    if (!v || cpu >= HV_MAX_CPUS || HvCurrentCpuIndex() != cpu)
        return 2;

    InterlockedExchange(&g_Hv.ProbeStage[cpu],
                        HVLAB_PHASEC_STAGE_ROOT_ENTER_BEGIN);
    code = g_Hal->RootEnter(v);
    if (code != 0) {
        g_Hv.WorkerCode[cpu] = (UINT32)code;
        InterlockedExchange(&g_Hv.ProbeStage[cpu],
                            HVLAB_PHASEC_STAGE_FAILED);
        return code;
    }

    InterlockedIncrement(&g_Hv.VmxOnCount);
    code = g_Hal->Launch(v);

    // The VMMCALL probe restores native state in SvmPrepareNativeReturn.
    // RootLeave is idempotent and covers preparation failures before VMRUN.
    g_Hal->RootLeave(v);
    InterlockedDecrement(&g_Hv.VmxOnCount);
    g_Hv.WorkerCode[cpu] = (UINT32)code;
    g_Hv.LaunchError[cpu] = v->LaunchError;

    if (code == 0 &&
        g_Hv.ProbeExitCode[cpu] == SVM_EXIT_VMMCALL &&
        g_Hv.ProbeStage[cpu] == HVLAB_PHASEC_STAGE_RESTORE_DONE) {
        InterlockedExchange(&g_Hv.ProbeStage[cpu],
                            HVLAB_PHASEC_STAGE_COMPLETE);
        return 0;
    }

    InterlockedExchange(&g_Hv.ProbeStage[cpu],
                        HVLAB_PHASEC_STAGE_FAILED);
    return code ? code : 1;
}

static VOID HvFillProbeResult(
    ULONG TargetCpu,
    NTSTATUS Status,
    PHVLAB_PHASEC_LAUNCH_RESULT Result
    )
{
    RtlZeroMemory(Result, sizeof(*Result));
    Result->Version = HVLAB_PHASEC_LAUNCH_VERSION;
    Result->TargetCpu = TargetCpu;
    Result->FinalStatus = (UINT32)Status;
    if (TargetCpu >= HV_MAX_CPUS)
        return;
    Result->WorkerCode = g_Hv.WorkerCode[TargetCpu];
    Result->LaunchError = g_Hv.LaunchError[TargetCpu];
    Result->Stage = (UINT32)g_Hv.ProbeStage[TargetCpu];
    Result->ExitCode = g_Hv.ProbeExitCode[TargetCpu];
    Result->ExitInfo1 = g_Hv.ProbeExitInfo1[TargetCpu];
    Result->ExitInfo2 = g_Hv.ProbeExitInfo2[TargetCpu];
    Result->GuestRip = g_Hv.ProbeGuestRip[TargetCpu];
}

NTSTATUS HvProbeCpu(ULONG TargetCpu, PHVLAB_PHASEC_LAUNCH_RESULT Result)
{
    NTSTATUS status = STATUS_UNSUCCESSFUL;
    ULONG_PTR workerCode = 0;
    ULONG maxCpu;
    PROCESSOR_NUMBER processorNumber;
    GROUP_AFFINITY affinity = {0};
    GROUP_AFFINITY previousAffinity = {0};
    BOOLEAN affinitySet = FALSE;
    PVCPU v = NULL;

    if (!Result)
        return STATUS_INVALID_PARAMETER;

    maxCpu = KeQueryActiveProcessorCountEx(ALL_PROCESSOR_GROUPS);
    if (maxCpu > HV_MAX_CPUS)
        maxCpu = HV_MAX_CPUS;

    // CPU 0 is deliberately excluded from the first recovery gate.
    if (TargetCpu == 0 || TargetCpu >= maxCpu) {
        if (TargetCpu < HV_MAX_CPUS)
            InterlockedExchange(&g_Hv.ProbeFinalStatus[TargetCpu],
                                STATUS_INVALID_PARAMETER);
        HvFillProbeResult(TargetCpu, STATUS_INVALID_PARAMETER, Result);
        return STATUS_INVALID_PARAMETER;
    }

    if (InterlockedCompareExchange(&g_Hv.State,
                                   HvStateStarting,
                                   HvStateOff) != HvStateOff) {
        InterlockedExchange(&g_Hv.ProbeFinalStatus[TargetCpu],
                            STATUS_DEVICE_BUSY);
        HvFillProbeResult(TargetCpu, STATUS_DEVICE_BUSY, Result);
        return STATUS_DEVICE_BUSY;
    }

    g_Hv.HvStartBeginTsc = HvTelemetryNow();
    g_Hv.CpuCount = maxCpu;
    g_Hv.WorkerCode[TargetCpu] = 0;
    g_Hv.LaunchError[TargetCpu] = 0;
    g_Hv.ProbeExitCode[TargetCpu] = 0;
    g_Hv.ProbeExitInfo1[TargetCpu] = 0;
    g_Hv.ProbeExitInfo2[TargetCpu] = 0;
    g_Hv.ProbeGuestRip[TargetCpu] = 0;
    InterlockedExchange(&g_Hv.ProbeFinalStatus[TargetCpu], STATUS_PENDING);
    InterlockedExchange(&g_Hv.ProbeStage[TargetCpu],
                        HVLAB_PHASEC_STAGE_IDLE);

    g_Hal = HvHalSelect();
    if (!g_Hal || !g_Hal->IsSupported()) {
        status = STATUS_NOT_SUPPORTED;
        goto Exit;
    }

    v = HvAllocVcpu(TargetCpu, &status);
    if (!v)
        goto Exit;
    g_Hv.Vcpus[TargetCpu] = v;
    InterlockedExchange(&g_Hv.ProbeStage[TargetCpu],
                        HVLAB_PHASEC_STAGE_ALLOCATED);

    status = KeGetProcessorNumberFromIndex(TargetCpu, &processorNumber);
    if (!NT_SUCCESS(status))
        goto Exit;

    affinity.Group = processorNumber.Group;
    affinity.Mask = ((KAFFINITY)1) << processorNumber.Number;
    KeSetSystemGroupAffinityThread(&affinity, &previousAffinity);
    affinitySet = TRUE;

    workerCode = HvProbeWorker((ULONG_PTR)v);
    status = workerCode == 0 ? STATUS_SUCCESS : STATUS_UNSUCCESSFUL;

Exit:
    if (affinitySet)
        KeRevertToUserGroupAffinityThread(&previousAffinity);
    HvCleanupPassive();
    g_Hal = NULL;
    InterlockedExchange(&g_Hv.State, HvStateOff);
    g_Hv.HvStartEndTsc = HvTelemetryNow();
    g_Hv.HvStartLatencyCycles = g_Hv.HvStartEndTsc - g_Hv.HvStartBeginTsc;

    if (!NT_SUCCESS(status) && TargetCpu < HV_MAX_CPUS)
        InterlockedExchange(&g_Hv.ProbeStage[TargetCpu],
                            HVLAB_PHASEC_STAGE_FAILED);
    InterlockedExchange(&g_Hv.ProbeFinalStatus[TargetCpu], status);
    HvFillProbeResult(TargetCpu, status, Result);
    return status;
}

// Persistent/all-CPU launch remains unreachable in the recovery build.
NTSTATUS HvStart(VOID)
{
    return STATUS_NOT_SUPPORTED;
}

NTSTATUS HvStop(VOID)
{
    return g_Hv.State == HvStateOff ? STATUS_SUCCESS : STATUS_DEVICE_BUSY;
}

// ============================================================================
// Multi-CPU persistent lifecycle (LAUNCH v2)
// ============================================================================

typedef struct _HvMultiCpuContext {
    HVLAB_PHASEC_LAUNCH_REQUEST_V2* Request;
    HVLAB_PHASEC_LAUNCH_RESULT_V2* Result;
    KEVENT* DoneEvent;
    NTSTATUS* StatusPtr;
} HV_MULTI_CPU_CONTEXT, *PHV_MULTI_CPU_CONTEXT;

static ULONG_PTR HvMultiCpuWorker(ULONG_PTR Context)
{
    PHV_MULTI_CPU_CONTEXT ctx = (PHV_MULTI_CPU_CONTEXT)Context;
    ULONG cpu = HvCurrentCpuIndex();
    
    if (cpu >= HV_MAX_CPUS || ctx == NULL || ctx->Request == NULL || ctx->Result == NULL)
        return 2;
    
    // Check if this CPU is in the target bitmap
    if ((ctx->Request->TargetCpuBitmap & ((UINT64)1 << cpu)) == 0) {
        ctx->Result->WorkerCode[cpu] = 0;
        ctx->Result->Stage[cpu] = HVLAB_PHASEC_STAGE_IDLE;
        return 0;
    }
    
    InterlockedExchange(&g_Hv.ProbeStage[cpu], HVLAB_PHASEC_STAGE_ROOT_ENTER_BEGIN);
    UINT64 cpuStartTsc = HvTelemetryNow();
    ULONG_PTR code = g_Hal->RootEnter(g_Hv.Vcpus[cpu]);
    if (code != 0) {
        g_Hv.WorkerCode[cpu] = (UINT32)code;
        InterlockedExchange(&g_Hv.ProbeStage[cpu], HVLAB_PHASEC_STAGE_FAILED);
        ctx->Result->WorkerCode[cpu] = code;
        ctx->Result->Stage[cpu] = HVLAB_PHASEC_STAGE_FAILED;
        return code;
    }

    InterlockedIncrement(&g_Hv.VmxOnCount);
    InterlockedIncrement64((volatile LONG64*)&g_Hv.PerCpuVmEntryCount[cpu]);
    code = g_Hal->Launch(g_Hv.Vcpus[cpu]);

    g_Hal->RootLeave(g_Hv.Vcpus[cpu]);
    InterlockedDecrement(&g_Hv.VmxOnCount);
    g_Hv.WorkerCode[cpu] = (UINT32)code;
    g_Hv.LaunchError[cpu] = g_Hv.Vcpus[cpu]->LaunchError;
    g_Hv.PerCpuHvStartLatency[cpu] = HvTelemetryNow() - cpuStartTsc;

    if (code == 0 &&
        g_Hv.ProbeExitCode[cpu] == SVM_EXIT_VMMCALL &&
        g_Hv.ProbeStage[cpu] == HVLAB_PHASEC_STAGE_RESTORE_DONE) {
        InterlockedExchange(&g_Hv.ProbeStage[cpu], HVLAB_PHASEC_STAGE_COMPLETE);
        ctx->Result->WorkerCode[cpu] = 0;
        ctx->Result->Stage[cpu] = HVLAB_PHASEC_STAGE_COMPLETE;
        return 0;
    }

    InterlockedExchange(&g_Hv.ProbeStage[cpu], HVLAB_PHASEC_STAGE_FAILED);
    ctx->Result->WorkerCode[cpu] = code ? code : 1;
    ctx->Result->Stage[cpu] = HVLAB_PHASEC_STAGE_FAILED;
    return code ? code : 1;
}

static VOID HvMultiCpuFillResult(
    PHV_MULTI_CPU_CONTEXT ctx
)
{
    if (!ctx || !ctx->Request || !ctx->Result)
        return;
    
    ctx->Result->Version = HVLAB_PHASEC_LAUNCH_VERSION;
    ctx->Result->TargetCpuBitmap = ctx->Request->TargetCpuBitmap;
    
    ULONG targetCount = 0;
    for (ULONG i = 0; i < HV_MAX_CPUS; i++) {
        if (ctx->Request->TargetCpuBitmap & ((UINT64)1 << i)) {
            targetCount++;
            ctx->Result->WorkerCode[i] = g_Hv.WorkerCode[i];
            ctx->Result->LaunchError[i] = g_Hv.LaunchError[i];
            ctx->Result->Stage[i] = g_Hv.ProbeStage[i];
            ctx->Result->ExitCode[i] = g_Hv.ProbeExitCode[i];
            ctx->Result->ExitInfo1[i] = g_Hv.ProbeExitInfo1[i];
            ctx->Result->ExitInfo2[i] = g_Hv.ProbeExitInfo2[i];
            ctx->Result->GuestRip[i] = g_Hv.ProbeGuestRip[i];
        }
    }
    ctx->Result->TargetCpuCount = targetCount;
    ctx->Result->FinalStatus = (UINT32)*ctx->StatusPtr;
}

NTSTATUS HvStartMultiCpu(const HVLAB_PHASEC_LAUNCH_REQUEST_V2* Request,
                         HVLAB_PHASEC_LAUNCH_RESULT_V2* Result)
{
    NTSTATUS status = STATUS_UNSUCCESSFUL;
    HV_MULTI_CPU_CONTEXT ctx = {0};
    KEVENT doneEvent;
    ULONG maxCpu;
    ULONG activeCount = 0;
    
    if (!Request || !Result)
        return STATUS_INVALID_PARAMETER;
    
    maxCpu = KeQueryActiveProcessorCountEx(ALL_PROCESSOR_GROUPS);
    if (maxCpu > HV_MAX_CPUS)
        maxCpu = HV_MAX_CPUS;
    
    // Validate target bitmap
    if (Request->TargetCpuBitmap == 0 ||
        !HvBitmapWithinActiveCpuCount(Request->TargetCpuBitmap, maxCpu))
        return STATUS_INVALID_PARAMETER;
    
    // Exclude BSP (CPU 0)
    if (Request->TargetCpuBitmap & 1)
        return STATUS_INVALID_PARAMETER;
    
    if (InterlockedCompareExchange(&g_Hv.State, HvStateStarting, HvStateOff) != HvStateOff)
            return STATUS_DEVICE_BUSY;

        g_Hv.HvStartBeginTsc = HvTelemetryNow();
        g_Hv.CpuCount = maxCpu;

        // Initialize per-CPU telemetry arrays
        for (ULONG i = 0; i < HV_MAX_CPUS; i++) {
            g_Hv.PerCpuHvStartLatency[i] = 0;
            g_Hv.PerCpuVmEntryCount[i] = 0;
            g_Hv.PerCpuVmExitCount[i] = 0;
            g_Hv.PerCpuVmExitMinCycles[i] = (UINT64)-1;
            g_Hv.PerCpuVmExitMaxCycles[i] = 0;
            g_Hv.PerCpuVmExitSumCycles[i] = 0;
            g_Hv.PerCpuRestoreAttemptCount[i] = 0;
            g_Hv.PerCpuRestoreSuccessCount[i] = 0;
            g_Hv.PerCpuRestoreFailureCount[i] = 0;
            g_Hv.PerCpuCr3MismatchCount[i] = 0;
            g_Hv.PerCpuCr3RepairCount[i] = 0;
            g_Hv.PerCpuNptAlignmentFailureCount[i] = 0;
            g_Hv.PerCpuRestoreLatencyMinCycles[i] = 0;
            g_Hv.PerCpuRestoreLatencyMaxCycles[i] = 0;
            g_Hv.PerCpuRestoreLatencySumCycles[i] = 0;
            for (ULONG s = 0; s < HVLAB_PHASEC_TIMING_STAGES; s++) {
                g_Hv.PerCpuTimingSampleCount[i][s] = 0;
                g_Hv.PerCpuTimingMinCycles[i][s] = 0;
                g_Hv.PerCpuTimingMaxCycles[i][s] = 0;
                g_Hv.PerCpuTimingSumCycles[i][s] = 0;
                g_Hv.PerCpuTimingSumSquares[i][s] = 0;
                for (ULONG b = 0; b < HVLAB_PHASEC_TIMING_BUCKETS; b++)
                    g_Hv.PerCpuTimingBucketCount[i][s][b] = 0;
            }
            for (ULONG c = 0; c < HVLAB_PHASEC_EXIT_CAUSES; c++) {
                g_Hv.PerCpuExitCauseCount[i][c] = 0;
                g_Hv.PerCpuExitCauseLatencyMinCycles[i][c] = 0;
                g_Hv.PerCpuExitCauseLatencyMaxCycles[i][c] = 0;
                g_Hv.PerCpuExitCauseLatencySumCycles[i][c] = 0;
                g_Hv.PerCpuExitCauseDispatchMinCycles[i][c] = 0;
                g_Hv.PerCpuExitCauseDispatchMaxCycles[i][c] = 0;
                g_Hv.PerCpuExitCauseDispatchSumCycles[i][c] = 0;
                g_Hv.PerCpuExitCauseDispatchSumSquares[i][c] = 0;
                g_Hv.PerCpuExitCauseHandlerMinCycles[i][c] = 0;
                g_Hv.PerCpuExitCauseHandlerMaxCycles[i][c] = 0;
                g_Hv.PerCpuExitCauseHandlerSumCycles[i][c] = 0;
                g_Hv.PerCpuExitCauseHandlerSumSquares[i][c] = 0;
                for (ULONG b = 0; b < HVLAB_PHASEC_TIMING_BUCKETS; b++) {
                    g_Hv.PerCpuExitCauseDispatchBucketCount[i][c][b] = 0;
                    g_Hv.PerCpuExitCauseHandlerBucketCount[i][c][b] = 0;
                }
            }
        }

        KeInitializeEvent(&doneEvent, SynchronizationEvent, FALSE);
    ctx.Request = (HVLAB_PHASEC_LAUNCH_REQUEST_V2*)Request;
    ctx.Result = Result;
    ctx.DoneEvent = &doneEvent;
    ctx.StatusPtr = &status;
    
    g_Hal = HvHalSelect();
    if (!g_Hal || !g_Hal->IsSupported()) {
        status = STATUS_NOT_SUPPORTED;
        goto Exit;
    }
    
    // Pre-allocate VCPUs for all target CPUs
    for (ULONG cpu = 0; cpu < maxCpu; cpu++) {
        if (Request->TargetCpuBitmap & ((UINT64)1 << cpu)) {
            NTSTATUS allocStatus;
            PVCPU v = HvAllocVcpu(cpu, &allocStatus);
            if (!v) {
                status = allocStatus;
                goto Exit;
            }
            g_Hv.Vcpus[cpu] = v;
            g_Hv.WorkerCode[cpu] = 0;
            g_Hv.LaunchError[cpu] = 0;
            g_Hv.ProbeExitCode[cpu] = 0;
            g_Hv.ProbeExitInfo1[cpu] = 0;
            g_Hv.ProbeExitInfo2[cpu] = 0;
            g_Hv.ProbeGuestRip[cpu] = 0;
            InterlockedExchange(&g_Hv.ProbeStage[cpu], HVLAB_PHASEC_STAGE_ALLOCATED);
            activeCount++;
        }
    }
    
    if (activeCount == 0) {
        status = STATUS_INVALID_PARAMETER;
        goto Exit;
    }
    
    // Run workers sequentially on each target CPU (serialized, no IPI rendezvous)
    status = STATUS_SUCCESS;
    for (ULONG cpu = 0; cpu < maxCpu; cpu++) {
        if (Request->TargetCpuBitmap & ((UINT64)1 << cpu)) {
            PROCESSOR_NUMBER processorNumber;
            GROUP_AFFINITY affinity = {0};
            GROUP_AFFINITY previousAffinity = {0};
            BOOLEAN affinitySet = FALSE;
            ULONG_PTR workerCode;
            
            status = KeGetProcessorNumberFromIndex(cpu, &processorNumber);
            if (!NT_SUCCESS(status))
                break;
            
            affinity.Group = processorNumber.Group;
            affinity.Mask = ((KAFFINITY)1) << processorNumber.Number;
            KeSetSystemGroupAffinityThread(&affinity, &previousAffinity);
            affinitySet = TRUE;
            
            workerCode = HvMultiCpuWorker((ULONG_PTR)&ctx);

            if (affinitySet)
                KeRevertToUserGroupAffinityThread(&previousAffinity);

            if (workerCode != 0) {
                status = STATUS_UNSUCCESSFUL;
                break;
            }
        }
    }

Exit:
    g_Hv.LastStartStatus = (UINT32)status;
    HvCleanupPassive();
    g_Hal = NULL;
    InterlockedExchange(&g_Hv.State, HvStateOff);
    g_Hv.HvStartEndTsc = HvTelemetryNow();
    g_Hv.HvStartLatencyCycles = g_Hv.HvStartEndTsc - g_Hv.HvStartBeginTsc;
    
    HvMultiCpuFillResult(&ctx);
    return *ctx.StatusPtr;
}

NTSTATUS HvStopMultiCpu(VOID)
{
    if (g_Hv.State != HvStateOn)
        return STATUS_SUCCESS;
    
    InterlockedExchange(&g_Hv.State, HvStateStopping);
    
    g_Hv.HvStopBeginTsc = HvTelemetryNow();
    
    // In Phase C, persistent guests don't exist yet; just cleanup
    HvCleanupPassive();
    g_Hal = NULL;
    
    InterlockedExchange(&g_Hv.State, HvStateOff);
    g_Hv.HvStopEndTsc = HvTelemetryNow();
    g_Hv.HvStopLatencyCycles = g_Hv.HvStopEndTsc - g_Hv.HvStopBeginTsc;
    
    return STATUS_SUCCESS;
}