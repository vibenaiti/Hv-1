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

#if defined(NPT_SHADOW_ENABLE)
#include "svm/npt_shadow.h"
#endif

#if defined(SMBIOS_SPOOF_ENABLE)
#include "smbios.h"
#endif

#if defined(HARDWARE_IDENTITY_ENABLE)
#include "hardware_identity.h"
#endif

// STATUS_ALREADY_STARTED não está no ntstatus.h — usar STATUS_ALREADY_COMMITTED
#ifndef STATUS_ALREADY_STARTED
#define STATUS_ALREADY_STARTED STATUS_ALREADY_COMMITTED
#endif

HV_GLOBAL g_Hv;

#if defined(NESTED_PROBE_ENABLE)
// NESTED_PROBE (Fase 5 etapa 1): flush sincrono do ring da sonda no stop.
// Implementacao em svm_phaseC.c. PASSIVE apenas.
VOID SvmProbeFlushSync(VOID);
#endif

// Fase R1 — definidas junto ao teardown no fim do arquivo
static ULONG HvEjectAllResidentCpus(VOID);
// Watchdog de residencia: janela configuravel por launch (WatchdogEjectSeconds;
// 0 = default). Declarado antes de HvStartMultiCpu que consome.
#define HV_RESIDENT_WD_EJECT_SECONDS    45
#define HV_RESIDENT_WD_BUGCHECK_DELTA_SECONDS 30
#define HV_WD_EJECT_MIN_SECONDS         10
#define HV_WD_EJECT_MAX_SECONDS         3600
#define HV_BUGCHECK_WATCHDOG_STUCK      0x48565232UL  // 'HVR2' — bancada
static ULONG  s_WdEjectSeconds = HV_RESIDENT_WD_EJECT_SECONDS;

static VOID HvArmResidentWatchdog(VOID);
static VOID HvCancelResidentWatchdog(VOID);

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
    PVCPU v;
    PSVM_VCPU rp;

    if (cpu >= HV_MAX_CPUS) {
        *allocStatus = STATUS_INVALID_PARAMETER;
        return NULL;
    }

    // FIX-R0 reuse: frames sobrevivem ao stop; so reseta estado volatil de
    // launch. VMCB/MSRPM/HSAVE/stack/NPT mantem os mesmos enderecos fisicos.
    if (g_Hv.Vcpus[cpu]) {
        v = g_Hv.Vcpus[cpu];
        v->EjectRsp = 0;
        v->EjectRip = 0;
        v->Launched = 0;
        v->LaunchError = 0;
        v->TscOffset = 0;
        v->LastGuestTsc = 0;
        v->ExitTscAccum = 0;
        v->ExitTscCount = 0;
        v->InterruptEntryTsc = 0;
        RtlZeroMemory(v->ExitCounts, sizeof(v->ExitCounts));
        v->MtfArmed = 0;
        RtlZeroMemory(v->RestoreQueue, sizeof(v->RestoreQueue));
        v->RestoreCount = 0;
        rp = SVM_PRIV(v);
        if (rp) {
            HV_MSR_TSC_POLICY tscPolicy;
            rp->ResidentActive = 0;
            rp->ResidentLaunch = 0;
            rp->RootActive = FALSE;
            rp->LastExitCode = 0;
            rp->VmrunCount = 0;
            rp->VmexitCount = 0;
            rp->CpuidExitCount = 0;
            rp->VmcallExitCount = 0;
            // TSC-HARDEN: o offset nao pode ser zerado no reuse path, senao
            // launches subsequentes perdem a politica configurada via IOCTL.
            // Rele a politica global e reinicializa LastGuestTsc para manter
            // monotonicidade a partir deste launch.
            RtlZeroMemory(&tscPolicy, sizeof(tscPolicy));
            HvPhaseDReadMsrTscPolicy(&tscPolicy);
#if defined(HV_BISECT_TSC_ZERO)
            // BISECT (HV_BISECT_TSC_ZERO=1): offset SEMPRE 0 no reuse tambem.
            rp->DynamicTscOffset = 0;
#else
            rp->DynamicTscOffset = tscPolicy.TscOffset;
#endif
            rp->MsrTscGeneration = tscPolicy.Generation;
            rp->LastGuestTsc = 0;
            // O MSRPM e as mascaras de validacao sao zeradas por
            // RESET_COUNTERS; reconstruir agora para que o proximo launch
            // tenha intercepts validos e as flags de validacao corretas.
            SvmBuildMsrpm(rp->Msrpm, rp->IdentityMsrRules,
                          rp->IdentityMsrRuleCount);
            rp->MsrReadCount = 0;
            rp->MsrWriteCount = 0;
            rp->TscWriteCount = 0;
            rp->MsrpmDirty = 0;
            rp->LastRestoreStatus = 0;
            rp->InitialRip = 0;
            rp->InitialRsp = 0;
            rp->HostCr3 = 0;  // recapturado no launch (contexto de Sistema)
            InterlockedExchange(&rp->Failure.Valid, 0);
        }
        *allocStatus = STATUS_SUCCESS;
        return v;
    }

    *allocStatus = STATUS_INSUFFICIENT_RESOURCES;
    v = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*v), HV_TAG_VCPU);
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

// (HvFreeVcpu removida no FIX-R0: frames nunca sao liberados; o fail path de
// alloc usa g_Hal->VcpuFree + free do stack diretamente)

// FIX-R0 (SimpleSvm rounds 4-5 / LUNE SAIDAS): frames de controle (VMCB,
// MSRPM, HSAVE, host stack, NPT) NUNCA sao liberados — nem em sc stop nem no
// DriverUnload. Sob churn o Windows reusa paginas liberadas como page tables;
// qualquer referencia residual vira corrupcao de RAM do guest. O leak e
// deliberado e pequeno (~4MB de NPT + ~50KB por vCPU por ciclo de load) e o
// soak nao deve mais fazer reload — relancar no mesmo driver carregado via
// hvctl launch (HvAllocVcpu reusa os frames).
static VOID HvCleanupPassive(VOID)
{
    // deliberadamente vazio: frames ficam. Ver HvAllocVcpu (reuse path).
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

static ULONG_PTR HvMultiCpuWorker(ULONG_PTR Context);

// Fase R1 fix 0x1A 0x3453: launch via thread de SISTEMA (CR3 do processo
// System, imortal). Antes o worker rodava na thread do hvctl (processo que
// morre ao fim do ioctl) e o guest nascia com o CR3 do hvctl em TODAS as
// CPUs; o teardown do hvctl precisava evictar esse CR3 via IPI de N CPUs
// residentes — qualquer perda/atraso de IPI deixava referencias pendentes
// nas page tables (0x1A 0x3453) ou wedge total (freeze silencioso).
typedef struct _HvSysLaunchParams {
    PHV_MULTI_CPU_CONTEXT Ctx;
    KEVENT StartEvent;
    KEVENT DoneEvent;
    ULONG_PTR WorkerCode;
} HV_SYS_LAUNCH_PARAMS, *PHV_SYS_LAUNCH_PARAMS;

static VOID HvSysLaunchThread(_In_ PVOID Context)
{
    PHV_SYS_LAUNCH_PARAMS p = (PHV_SYS_LAUNCH_PARAMS)Context;
    KeWaitForSingleObject(&p->StartEvent, Executive, KernelMode, FALSE, NULL);
    p->WorkerCode = HvMultiCpuWorker((ULONG_PTR)p->Ctx);
    // Nao acessa mais p apos este ponto (prm morre no caller apos DoneEvent)
    KeSetEvent(&p->DoneEvent, IO_NO_INCREMENT, FALSE);
    PsTerminateSystemThread(STATUS_SUCCESS);
}

static NTSTATUS HvRunWorkerOnCpu(
    _In_ ULONG cpu,
    _In_ PHV_MULTI_CPU_CONTEXT ctx,
    _Out_ ULONG_PTR* workerCode)
{
    HV_SYS_LAUNCH_PARAMS prm;
    OBJECT_ATTRIBUTES oa;
    HANDLE th = NULL;
    NTSTATUS status;
    PROCESSOR_NUMBER pn;
    KAFFINITY mask;

    *workerCode = 0;
    status = KeGetProcessorNumberFromIndex(cpu, &pn);
    if (!NT_SUCCESS(status))
        return status;
    if (pn.Group != 0)
        return STATUS_NOT_SUPPORTED; // bancada: grupo unico

    RtlZeroMemory(&prm, sizeof(prm));
    prm.Ctx = ctx;
    KeInitializeEvent(&prm.StartEvent, NotificationEvent, FALSE);
    KeInitializeEvent(&prm.DoneEvent, NotificationEvent, FALSE);
    InitializeObjectAttributes(&oa, NULL, OBJ_KERNEL_HANDLE, NULL, NULL);

    status = PsCreateSystemThread(&th, THREAD_ALL_ACCESS, &oa, NULL, NULL,
                                  HvSysLaunchThread, &prm);
    if (!NT_SUCCESS(status))
        return status;

    mask = ((KAFFINITY)1) << pn.Number;
    status = ZwSetInformationThread(th, ThreadAffinityMask, &mask, sizeof(mask));
    if (NT_SUCCESS(status)) {
        KeSetEvent(&prm.StartEvent, IO_NO_INCREMENT, FALSE);
        KeWaitForSingleObject(&prm.DoneEvent, Executive, KernelMode, FALSE, NULL);
        *workerCode = prm.WorkerCode;
    }
    ZwClose(th);
    return status;
}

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

#if defined(NPT_SHADOW_ENABLE) && !defined(HV_BISECT_NO_NPT_EXTRAS) && !defined(HV_GAME_NOSHADOW)
    // BISECT (HV_BISECT_NO_NPT_EXTRAS=1) / GAME-NOSHADOW (HV_GAME_NOSHADOW=1):
    // sem estado de shadow por vCPU —
    // NPT fica 1:1 puro (o handler de NPF em svm_phaseC.c tambem e' gated).
    {
        NTSTATUS nptShadowStatus = NptShadowVcpuInit(g_Hv.Vcpus[cpu]);
        if (!NT_SUCCESS(nptShadowStatus)) {
            g_Hv.WorkerCode[cpu] = (UINT32)nptShadowStatus;
            InterlockedExchange(&g_Hv.ProbeStage[cpu], HVLAB_PHASEC_STAGE_FAILED);
            ctx->Result->WorkerCode[cpu] = (ULONG_PTR)nptShadowStatus;
            ctx->Result->Stage[cpu] = HVLAB_PHASEC_STAGE_FAILED;
            g_Hal->RootLeave(g_Hv.Vcpus[cpu]);
            return (ULONG_PTR)nptShadowStatus;
        }
    }
#endif

    InterlockedIncrement(&g_Hv.VmxOnCount);
    InterlockedIncrement64((volatile LONG64*)&g_Hv.PerCpuVmEntryCount[cpu]);

    if (ctx->Request->Mode == HVLAB_PHASEC_MODE_RESIDENT)
        SvmArmResidentLaunch(g_Hv.Vcpus[cpu]);

    code = g_Hal->Launch(g_Hv.Vcpus[cpu]);

    // Fase R1 (residente): Launch so retorna com o CPU ja em modo guest
    // (continuacao via SvmGuestEntry). NAO fazer RootLeave nem cleanup: o
    // vCPU permanece ativo ate o eject via HvStopMultiCpu.
    if (ctx->Request->Mode == HVLAB_PHASEC_MODE_RESIDENT) {
        if (code == 0) {
            InterlockedExchange(&g_Hv.ProbeStage[cpu], HVLAB_PHASEC_STAGE_RESIDENT);
            ctx->Result->WorkerCode[cpu] = 0;
            ctx->Result->Stage[cpu] = HVLAB_PHASEC_STAGE_RESIDENT;
            return 0;
        }
        g_Hal->RootLeave(g_Hv.Vcpus[cpu]);
        InterlockedDecrement(&g_Hv.VmxOnCount);
        g_Hv.WorkerCode[cpu] = (UINT32)code;
        g_Hv.LaunchError[cpu] = g_Hv.Vcpus[cpu]->LaunchError;
        InterlockedExchange(&g_Hv.ProbeStage[cpu], HVLAB_PHASEC_STAGE_FAILED);
        ctx->Result->WorkerCode[cpu] = code ? code : 1;
        ctx->Result->Stage[cpu] = HVLAB_PHASEC_STAGE_FAILED;
        return code ? code : 1;
    }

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
            g_Hv.PerCpuLastExitBeginTsc[i] = 0;
            g_Hv.PerCpuLastExitEndTsc[i] = 0;
            g_Hv.PerCpuLastExitCode[i] = 0;
            g_Hv.PerCpuExitInFlight[i] = 0;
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

    // Fase R1: arma o watchdog ANTES do loop de launch. Se o launch residente
    // travar no meio (foi o freeze #2 da bancada), o watchdog ejeta e,
    // se o eject nao confirmar, forca bugcheck com dump.
    // Janela configuravel: WatchdogEjectSeconds (0 = default 45s, clamp 10..3600).
    if (Request->Mode == HVLAB_PHASEC_MODE_RESIDENT) {
        ULONG wd = Request->WatchdogEjectSeconds;
        if (wd == 0)
            wd = HV_RESIDENT_WD_EJECT_SECONDS;
        if (wd < HV_WD_EJECT_MIN_SECONDS)
            wd = HV_WD_EJECT_MIN_SECONDS;
        if (wd > HV_WD_EJECT_MAX_SECONDS)
            wd = HV_WD_EJECT_MAX_SECONDS;
        s_WdEjectSeconds = wd;
        HvArmResidentWatchdog();
    }

    // Discover the physical SMBIOS table and load the hardware identity profile
    // BEFORE vCPU allocation so that PCI spoof target detection (and any other
    // profile-dependent per-vCPU state) is already resolved when VMCBs/IOPMs are
    // built.
#if defined(HARDWARE_IDENTITY_ENABLE) && defined(SMBIOS_SPOOF_ENABLE)
    {
        HV_SMBIOS_INFO smbiosInfo;
        NTSTATUS smbiosStatus = HicSmbiosDiscover(&smbiosInfo);
        if (NT_SUCCESS(smbiosStatus)) {
            HIC_HARDWARE_ERA activeEra = HicGetActiveEra();
            if (activeEra == HIC_ERA_UNKNOWN)
                activeEra = HIC_ERA_HIGH_END_2018;
            NTSTATUS loadStatus = HicLoadProfile(activeEra);
            if (NT_SUCCESS(loadStatus)) {
                PHIC_HARDWARE_PROFILE profile = HicGetActiveProfile();
                if (profile) {
                    NTSTATUS interceptStatus = SmbiosInstallInterceptFromProfile(profile);
                    if (!NT_SUCCESS(interceptStatus)) {
                        KdPrint(("HvCore Phase C: SMBIOS intercept install failed status=%08X\n",
                                 interceptStatus));
                    }
                } else {
                    KdPrint(("HvCore Phase C: no active profile after HicLoadProfile\n"));
                }
            } else {
                KdPrint(("HvCore Phase C: HicLoadProfile failed status=%08X\n", loadStatus));
            }
        } else {
            KdPrint(("HvCore Phase C: HicSmbiosDiscover failed status=%08X\n", smbiosStatus));
        }
    }
#endif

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

    // Run workers sequentially on each target CPU (serialized, via system
    // threads — CR3 do processo System, nao do caller; ver fix 0x1A 0x3453)
    status = STATUS_SUCCESS;
    for (ULONG cpu = 0; cpu < maxCpu; cpu++) {
        if (Request->TargetCpuBitmap & ((UINT64)1 << cpu)) {
            ULONG_PTR workerCode = 0;
            status = HvRunWorkerOnCpu(cpu, &ctx, &workerCode);
            if (!NT_SUCCESS(status) || workerCode != 0) {
                if (NT_SUCCESS(status))
                    status = STATUS_UNSUCCESSFUL;
                break;
            }
        }
    }

Exit:
    g_Hv.LastStartStatus = (UINT32)status;
    if (Request->Mode == HVLAB_PHASEC_MODE_RESIDENT && NT_SUCCESS(status)) {
        // Fase R1: vCPUs permanecem vivos e residentes; g_Hal continua valido.
        // O watchdog (armado antes do loop) continua ativo como rede de
        // seguranca: eject aos 120s, bugcheck aos 150s se nao confirmar.
        InterlockedExchange(&g_Hv.State, HvStateOn);
    } else {
        if (Request->Mode == HVLAB_PHASEC_MODE_RESIDENT) {
            HvCancelResidentWatchdog();
            // Falha parcial: ejeta os CPUs que ficaram residentes antes de
            // liberar qualquer memoria. Se algum nao ejeta, vaza de proposito.
            (VOID)HvEjectAllResidentCpus();
        }
        HvCleanupPassive();
        g_Hal = NULL;
        InterlockedExchange(&g_Hv.State, HvStateOff);
    }
    g_Hv.HvStartEndTsc = HvTelemetryNow();
    g_Hv.HvStartLatencyCycles = g_Hv.HvStartEndTsc - g_Hv.HvStartBeginTsc;
    
    HvMultiCpuFillResult(&ctx);
    return *ctx.StatusPtr;
}

// ---------------------------------------------------------------------------
// Fase R1 — teardown de guests residentes via DPC por CPU
// ---------------------------------------------------------------------------
static KDPC s_EjectDpc[HV_MAX_CPUS];
static volatile LONG s_EjectDone[HV_MAX_CPUS];

static VOID HvResidentEjectDpc(
    _In_ PKDPC Dpc,
    _In_opt_ PVOID Context,
    _In_opt_ PVOID SysArg1,
    _In_opt_ PVOID SysArg2)
{
    PVCPU v = (PVCPU)Context;
    ULONG cpu;
    UNREFERENCED_PARAMETER(Dpc);
    UNREFERENCED_PARAMETER(SysArg1);
    UNREFERENCED_PARAMETER(SysArg2);

    if (!v)
        return;
    cpu = v->CpuIndex;
    if (cpu >= HV_MAX_CPUS)
        return;
    if (!g_Hal || HvCurrentCpuIndex() != cpu) {
        InterlockedExchange(&s_EjectDone[cpu], -1);
        return;
    }
    // Guard: so ejeta quem foi marcado EJECTING no enqueue (CAS). Um DPC que
    // chegar fora disso e de uma fila duplicada (bug historico) — nao executar.
    if (InterlockedCompareExchange(&g_Hv.ProbeStage[cpu], HVLAB_PHASEC_STAGE_EJECTING,
                                   HVLAB_PHASEC_STAGE_EJECTING) !=
        HVLAB_PHASEC_STAGE_EJECTING) {
        InterlockedExchange(&s_EjectDone[cpu], -1);
        return;
    }

    // Roda em DISPATCH_LEVEL no CPU alvo, ainda em modo guest. O eject faz
    // VMMCALL(HVMMEJ1) -> NATIVE_RETURN -> volta aqui ja em modo nativo.
    g_Hal->Eject(v);
    InterlockedExchange(&g_Hv.ProbeStage[cpu], HVLAB_PHASEC_STAGE_EJECTED);
    InterlockedExchange(&s_EjectDone[cpu], 1);

    // Fase 6.5b (relaunch fix): eject deixa estado CLEAN. Quando o ULTIMO
    // residente confirma, a residencia terminou de fato: transiciona
    // On->Off para destravar o proximo 'hvctl launch' sem depender do
    // phasef teardown (unico stop path existente; hvctl nao tem stop).
    // Sem isto, apos eject automatico o driver fica wedged em On e o
    // relance retorna DEVICE_BUSY. Fail-closed: qualquer CPU ainda em
    // RESIDENT/EJECTING (eject ambiguo ou DPC perdido) mantem On. CAS
    // idempotente; inocuo contra o stop normal (Stopping -> ... -> Off)
    // e contra o watchdog stale (HvWatchdogBugcheckDpc sai cedo se != On).
    // Os timers da leg morta sao cancelados no re-arm (HvArmResidentWatchdog).
    if (g_Hv.State == HvStateOn) {
        ULONG j;
        BOOLEAN anyAlive = FALSE;
        for (j = 0; j < HV_MAX_CPUS; j++) {
            LONG st = g_Hv.ProbeStage[j];
            if (g_Hv.Vcpus[j] &&
                (st == HVLAB_PHASEC_STAGE_RESIDENT ||
                 st == HVLAB_PHASEC_STAGE_EJECTING)) {
                anyAlive = TRUE;
                break;
            }
        }
        if (!anyAlive)
            InterlockedCompareExchange(&g_Hv.State, HvStateOff, HvStateOn);
    }
}

// Ejeta todos os CPUs residentes. Retorna quantos ficaram sem ack (timeout).
static ULONG HvEjectAllResidentCpus(VOID)
{
    ULONG remaining = 0;
    ULONG i;

    for (i = 0; i < HV_MAX_CPUS; i++) {
        // CAS RESIDENT->EJECTING: so quem vence enfileira o KDPC. Impede a
        // dupla-insercao quando o watchdog (45s) e o sc stop correm juntos
        // (fila DPC corrompida -> ponteiro selvagem -> 0x50).
        if (g_Hv.Vcpus[i] &&
            InterlockedCompareExchange(&g_Hv.ProbeStage[i],
                                       HVLAB_PHASEC_STAGE_EJECTING,
                                       HVLAB_PHASEC_STAGE_RESIDENT) ==
                HVLAB_PHASEC_STAGE_RESIDENT) {
            InterlockedExchange(&s_EjectDone[i], 0);
            KeInitializeDpc(&s_EjectDpc[i], HvResidentEjectDpc, g_Hv.Vcpus[i]);
            KeSetTargetProcessorDpc(&s_EjectDpc[i], (CCHAR)i);
            KeInsertQueueDpc(&s_EjectDpc[i], NULL, NULL);
        }
    }

    for (i = 0; i < HV_MAX_CPUS; i++) {
        if (g_Hv.Vcpus[i] &&
            g_Hv.ProbeStage[i] == HVLAB_PHASEC_STAGE_EJECTING) {
            // ~5s de timeout por CPU; nunca libera vCPU sem eject confirmado.
            ULONG waited = 0;
            while (InterlockedCompareExchange(&s_EjectDone[i], 0, 0) == 0 &&
                   waited < 5000) {
                KeDelayExecutionThread(KernelMode, FALSE,
                                       &(LARGE_INTEGER){ .QuadPart = -10000LL });
                waited++;
            }
            if (InterlockedCompareExchange(&s_EjectDone[i], 0, 0) != 1)
                remaining++;
        }
    }
    return remaining;
}

// ---------------------------------------------------------------------------
// Fase R1 — watchdog de residencia em dois estagios (tudo em DISPATCH_LEVEL):
//   estagio 1 (120s): ejeta todos os CPUs residentes via DPC, sem espera.
//   estagio 2 (150s): se algum CPU seguir RESIDENT, bugcheck com dump —
//   converte hang silencioso em crash depuravel. Armado ANTES do loop de
//   launch; cancelado no stop normal ou na falha do launch.
// ---------------------------------------------------------------------------
// R1 experimento: eject@45s — abaixo da janela de morte observada (~51-95s com
// churn de processos). Valida o fix do CR3 stale no cenario exato do 0x1A e
// torna a residencia com churn utilizavel enquanto o freeze e cacado.
// Janela configuravel por launch via WatchdogEjectSeconds (constantes no topo).

static KTIMER s_WdEjectTimer;
static KDPC   s_WdEjectDpc;
static KTIMER s_WdBugcheckTimer;
static KDPC   s_WdBugcheckDpc;

static VOID HvWatchdogEjectDpc(
    _In_ PKDPC Dpc,
    _In_opt_ PVOID Context,
    _In_opt_ PVOID SysArg1,
    _In_opt_ PVOID SysArg2)
{
    ULONG i;
    UNREFERENCED_PARAMETER(Dpc);
    UNREFERENCED_PARAMETER(Context);
    UNREFERENCED_PARAMETER(SysArg1);
    UNREFERENCED_PARAMETER(SysArg2);

    if (g_Hv.State != HvStateOn || !g_Hal)
        return;
    for (i = 0; i < HV_MAX_CPUS; i++) {
        // CAS RESIDENT->EJECTING: unico enfileirador do KDPC por CPU
        // (sem dupla-insercao contra HvEjectAllResidentCpus do sc stop).
        if (g_Hv.Vcpus[i] &&
            InterlockedCompareExchange(&g_Hv.ProbeStage[i],
                                       HVLAB_PHASEC_STAGE_EJECTING,
                                       HVLAB_PHASEC_STAGE_RESIDENT) ==
                HVLAB_PHASEC_STAGE_RESIDENT) {
            InterlockedExchange(&s_EjectDone[i], 0);
            KeInitializeDpc(&s_EjectDpc[i], HvResidentEjectDpc, g_Hv.Vcpus[i]);
            KeSetTargetProcessorDpc(&s_EjectDpc[i], (CCHAR)i);
            KeInsertQueueDpc(&s_EjectDpc[i], NULL, NULL);
        }
    }
}

static VOID HvWatchdogBugcheckDpc(
    _In_ PKDPC Dpc,
    _In_opt_ PVOID Context,
    _In_opt_ PVOID SysArg1,
    _In_opt_ PVOID SysArg2)
{
    ULONG i;
    ULONG firstStuck = HV_MAX_CPUS;
    UINT64 stuckBitmap = 0;
    UNREFERENCED_PARAMETER(Dpc);
    UNREFERENCED_PARAMETER(Context);
    UNREFERENCED_PARAMETER(SysArg1);
    UNREFERENCED_PARAMETER(SysArg2);

    if (g_Hv.State != HvStateOn)
        return;
    for (i = 0; i < HV_MAX_CPUS; i++) {
        if (g_Hv.Vcpus[i] &&
            (g_Hv.ProbeStage[i] == HVLAB_PHASEC_STAGE_RESIDENT ||
             g_Hv.ProbeStage[i] == HVLAB_PHASEC_STAGE_EJECTING)) {
            stuckBitmap |= (UINT64)1 << i;
            if (firstStuck == HV_MAX_CPUS)
                firstStuck = i;
        }
    }
    if (stuckBitmap != 0) {
        KeBugCheckEx(HV_BUGCHECK_WATCHDOG_STUCK,
                     (ULONG_PTR)firstStuck, (ULONG_PTR)stuckBitmap,
                     (ULONG_PTR)(g_Hv.Vcpus[firstStuck]
                                     ? g_Hv.Vcpus[firstStuck]->LaunchError : 0),
                     0);
    }
}

static VOID HvArmResidentWatchdog(VOID)
{
    LARGE_INTEGER due;
    // Fase 6.5b (relaunch fix): cancelar ANTES de re-inicializar. O stop
    // normal (HvStopMultiCpu) ja cancela, mas o ciclo eject-automatico ->
    // relaunch NAO passa por cancel: s_WdBugcheckTimer da leg anterior
    // (armado no launch para wd+30s) pode seguir ENFILEIRADO. Re-inicializar
    // KTIMER enfileirado corrompe a fila de timers do kernel (freeze total,
    // sem BSOD/dump); e se o bugcheck stale disparar na residencia NOVA, ele
    // le ProbeStage==RESIDENT e bugchecka 0x48565232 espurio. Cancel e'
    // idempotente em timer idle/expirado.
    KeCancelTimer(&s_WdEjectTimer);
    KeCancelTimer(&s_WdBugcheckTimer);
    KeInitializeTimer(&s_WdEjectTimer);
    KeInitializeDpc(&s_WdEjectDpc, HvWatchdogEjectDpc, NULL);
    KeInitializeTimer(&s_WdBugcheckTimer);
    KeInitializeDpc(&s_WdBugcheckDpc, HvWatchdogBugcheckDpc, NULL);
    due.QuadPart = -(LONGLONG)s_WdEjectSeconds * 10000000LL;
    KeSetTimer(&s_WdEjectTimer, due, &s_WdEjectDpc);
    due.QuadPart = -(LONGLONG)(s_WdEjectSeconds + HV_RESIDENT_WD_BUGCHECK_DELTA_SECONDS) * 10000000LL;
    KeSetTimer(&s_WdBugcheckTimer, due, &s_WdBugcheckDpc);
}

static VOID HvCancelResidentWatchdog(VOID)
{
    KeCancelTimer(&s_WdEjectTimer);
    KeCancelTimer(&s_WdBugcheckTimer);
}

NTSTATUS HvStopMultiCpu(VOID)
{
    ULONG stuck;

    if (g_Hv.State != HvStateOn)
        return STATUS_SUCCESS;

    KeCancelTimer(&s_WdEjectTimer);
    KeCancelTimer(&s_WdBugcheckTimer);
    InterlockedExchange(&g_Hv.State, HvStateStopping);
    g_Hv.HvStopBeginTsc = HvTelemetryNow();

    stuck = HvEjectAllResidentCpus();
    if (stuck != 0) {
        // Fail-closed: vCPUs residentes NAO sao liberados; manter estado On
        // para permitir nova tentativa de stop. Vazamento deliberado de memoria
        // e infinitamente mais seguro que liberar root mode ativo.
        InterlockedExchange(&g_Hv.State, HvStateOn);
        HvArmResidentWatchdog(); // re-arma: o stop normal tinha cancelado
        return STATUS_UNSUCCESSFUL;
    }

    // DPCs de eject ja confirmados (s_EjectDone==1), mas garante que nenhum
    // DPC deste driver fique pendurado na fila quando o cleanup liberar os
    // vCPUs (DPC orfao -> ponteiro selvagem -> 0x50 pós-unload).
    KeFlushQueuedDpcs();

#if defined(NESTED_PROBE_ENABLE)
    // NESTED_PROBE: flush sincrono do ring no stop (PASSIVE; arquivo:
    // C:\hvstack_v2\logs\svm-probe.log). Cobre o "eject/stop" do contrato.
    SvmProbeFlushSync();
#endif

#if defined(NPT_SHADOW_ENABLE)
    for (ULONG i = 0; i < HV_MAX_CPUS; i++) {
        if (g_Hv.Vcpus[i])
            NptShadowVcpuCleanup(g_Hv.Vcpus[i]);
    }
#endif

    HvCleanupPassive();
    g_Hal = NULL;

    InterlockedExchange(&g_Hv.State, HvStateOff);
    g_Hv.HvStopEndTsc = HvTelemetryNow();
    g_Hv.HvStopLatencyCycles = g_Hv.HvStopEndTsc - g_Hv.HvStopBeginTsc;

    return STATUS_SUCCESS;
}

// ---------------------------------------------------------------------------
// BENCH R1 — heartbeat por CPU + watcher (converte hang em dump depuravel).
// Cada CPU recebe um DPC/timer de 2s que incrementa um contador. Um watcher
// fixado no CPU0 (nunca virtualizado) roda a cada 8s: CPU sem progresso por
// 2 janelas seguidas (~16s) => bugcheck com dump. Freezes #2/#4 foram hangs
// silenciosos sem dump; este mecanismo existe para nunca mais ficar cego.
// ---------------------------------------------------------------------------
#define HV_HB_PERIOD_MS        2000
#define HV_HB_WATCH_PERIOD_MS  8000
#define HV_HB_STALL_LIMIT      2
#define HV_BUGCHECK_CPU_STALL  0x48565233UL  // 'HVR3' — bancada

static KTIMER s_HbTimer[HV_MAX_CPUS];
static KDPC   s_HbDpc[HV_MAX_CPUS];
static volatile LONG s_HbCount[HV_MAX_CPUS];
static LONG   s_HbSeen[HV_MAX_CPUS];
static LONG   s_HbStall[HV_MAX_CPUS];
static KTIMER s_HbWatchTimer;
static KDPC   s_HbWatchDpc;
static LONG   s_HbArmed;

static VOID HvHbDpc(
    _In_ PKDPC Dpc,
    _In_opt_ PVOID Context,
    _In_opt_ PVOID SysArg1,
    _In_opt_ PVOID SysArg2)
{
    ULONG cpu = (ULONG)(ULONG_PTR)Context;
    LARGE_INTEGER due;
    UNREFERENCED_PARAMETER(Dpc);
    UNREFERENCED_PARAMETER(SysArg1);
    UNREFERENCED_PARAMETER(SysArg2);

    if (cpu >= HV_MAX_CPUS)
        return;
    InterlockedIncrement(&s_HbCount[cpu]);
    if (InterlockedCompareExchange(&s_HbArmed, 0, 0) == 0)
        return; // stop em andamento: nao re-armar
    due.QuadPart = -(LONGLONG)HV_HB_PERIOD_MS * 10000LL;
    KeSetTimerEx(&s_HbTimer[cpu], due, 0, &s_HbDpc[cpu]);
}

static VOID HvHbWatchDpc(
    _In_ PKDPC Dpc,
    _In_opt_ PVOID Context,
    _In_opt_ PVOID SysArg1,
    _In_opt_ PVOID SysArg2)
{
    ULONG i;
    LARGE_INTEGER due;
    UNREFERENCED_PARAMETER(Dpc);
    UNREFERENCED_PARAMETER(Context);
    UNREFERENCED_PARAMETER(SysArg1);
    UNREFERENCED_PARAMETER(SysArg2);

    if (InterlockedCompareExchange(&s_HbArmed, 0, 0) == 0)
        return;
    for (i = 0; i < HV_MAX_CPUS; i++) {
        LONG count = InterlockedCompareExchange(&s_HbCount[i], 0, 0);
        if (count == s_HbSeen[i]) {
            s_HbStall[i]++;
            if (s_HbStall[i] >= HV_HB_STALL_LIMIT) {
                KeBugCheckEx(HV_BUGCHECK_CPU_STALL,
                             (ULONG_PTR)i,
                             (ULONG_PTR)count,
                             (ULONG_PTR)g_Hv.ProbeStage[i],
                             (ULONG_PTR)g_Hv.State);
            }
        } else {
            s_HbSeen[i] = count;
            s_HbStall[i] = 0;
        }
    }
    due.QuadPart = -(LONGLONG)HV_HB_WATCH_PERIOD_MS * 10000LL;
    KeSetTimerEx(&s_HbWatchTimer, due, 0, &s_HbWatchDpc);
}

VOID HvBenchHeartbeatStart(VOID)
{
    ULONG i;
    LARGE_INTEGER due;

    if (InterlockedCompareExchange(&s_HbArmed, 1, 0) != 0)
        return;
    for (i = 0; i < HV_MAX_CPUS; i++) {
        s_HbCount[i] = 0;
        s_HbSeen[i] = 0;
        s_HbStall[i] = 0;
        KeInitializeTimer(&s_HbTimer[i]);
        KeInitializeDpc(&s_HbDpc[i], HvHbDpc, (PVOID)(ULONG_PTR)i);
        KeSetTargetProcessorDpc(&s_HbDpc[i], (CCHAR)i);
        due.QuadPart = -(LONGLONG)HV_HB_PERIOD_MS * 10000LL;
        KeSetTimerEx(&s_HbTimer[i], due, 0, &s_HbDpc[i]);
    }
    KeInitializeTimer(&s_HbWatchTimer);
    KeInitializeDpc(&s_HbWatchDpc, HvHbWatchDpc, NULL);
    KeSetTargetProcessorDpc(&s_HbWatchDpc, 0); // watcher sempre no CPU0
    due.QuadPart = -(LONGLONG)HV_HB_WATCH_PERIOD_MS * 10000LL;
    KeSetTimerEx(&s_HbWatchTimer, due, 0, &s_HbWatchDpc);
}

VOID HvBenchHeartbeatStop(VOID)
{
    ULONG i;

    if (InterlockedExchange(&s_HbArmed, 0) == 0)
        return;
    KeCancelTimer(&s_HbWatchTimer);
    for (i = 0; i < HV_MAX_CPUS; i++)
        KeCancelTimer(&s_HbTimer[i]);
    // DPCs ja enfileirados nao re-armam (s_HbArmed=0) e sao drenados aqui,
    // para que nenhum timer aponte para a imagem apos o unload.
    KeFlushQueuedDpcs();
}