// ============================================================================
// lifecycle.c — HvStart/HvStop multi-CPU, AGNOSTICO de ISA (B0/HAL).
// Toda operação de ISA passa por g_Hal (HV_HAL_OPS). Duas fases: TUDO que
// aloca em PASSIVE; worker IPI só faz RootEnter/Launch/Eject via ops.
// KeIpiGenericCall é síncrono = trava de unload.
// Cleanup só com GuestCount==0 — inclusive no fail path de start parcial
// (fix C4: broadcast de stop ANTES de liberar).
// ============================================================================
#include <ntddk.h>
#include <intrin.h>
#include "hvcore.h"
#include "hardware/hv_hal.h"
#include "svm/shadow.h"           // para HvMmioTrapSet/EmulSet e SMBIOS
#include "hardware/hw_discovery.h"         // P5d Hardware Discovery Engine
#include "tpm_mask.h"             // P5d TPM Identity Masking
#include "nested_vmx.h"           // P5d Nested Virtualization
#include "hardware/hw_self_diagnostic.h" // P5d Hardware Self-Diagnostic
#include "hv_stress_test.h"         // P5d Stress Test Framework
#include "vmm_transparency.h"       // P5d Hardening: Zero-Trace & Stealth Shutdown
#include "shadow_branch.h"          // P5d Hardening: Shadow Branch Control (LBR/PT)
#include "security_emulation.h"     // P5d Security Emulation (Secure Boot, VBS, HVCI)
#include "hv_resilience.h"          // P5d Resilience Framework (Anti-Fingerprinting & Anti-Timing)
#include "hv_chaos_engine.h"        // P5d Chaos & Integrity Engine
#include "sprint3/hv_sprint3_stress.h"      // Sprint 3: Hypervisor Stress & VM-Exit Resilience
#include "sprint4/hv_spoofing_engine.h"
#include "sprint5/hv_anti_detection.h"       // Sprint 5: Anti-Detection & Side-Channel Mitigation
#include "ghost_mode_engine.h"      // Ghost-Mode Stealth Engine
#include "stealth_comm.h"           // Stealth Communication Layer
#include "hv_gatekeeper.h"          // Gatekeeper Module (Task 7)
#include "hv_validation.h"          // Validation & Coherence Engine (Task 8)
#include "ept_shadow.h"             // P5d EPT Shadowing (Intel VT-x)
#include "npt_shadow.h"             // P5d NPT Shadowing (AMD SVM)
#include "hardware_identity.h"      // Phase 3 Hardware Identity Engine

HV_GLOBAL g_Hv;

// Global HW Discovery Engine instance
static PVOID g_HwDiscoveryEngine = NULL;

// Global VMM Transparency State
static VMM_TRANSPARENCY_STATE g_VmmTransparency = {0};
static BOOLEAN g_VmmTransparencyInitialized = FALSE;

// Global Fail-Closed State (P5d Hardening)
extern BOOLEAN g_FailClosedActive;

// ---------------------------------------------------------------------------
// Alocação por vCPU (PASSIVE): parte comum aqui; regiões de ISA via ops
// ---------------------------------------------------------------------------
static PVCPU HvAllocVcpu(ULONG cpu, NTSTATUS* allocStatus)
{
    *allocStatus = STATUS_INSUFFICIENT_RESOURCES;
    PVCPU v = ExAllocatePool2(POOL_FLAG_NON_PAGED | POOL_FLAG_CACHE_ALIGNED,
                              sizeof(*v), HV_TAG_VCPU);
    if (!v) return NULL;
    RtlZeroMemory(v, sizeof(*v));
    v->CpuIndex = cpu;

    v->HostStack = ExAllocatePool2(POOL_FLAG_NON_PAGED, HV_HOST_STACK_SIZE,
                                   HV_TAG_STACK);
    if (!v->HostStack) goto fail;

    *allocStatus = g_Hal->VcpuAlloc(v);      // regiões de ISA (BackendPrivate)
    if (!NT_SUCCESS(*allocStatus))
        goto fail;

    // Initialize EPT/NPT Shadow per-vCPU state (P5d)
    if (g_Hv.Vendor == HV_VENDOR_INTEL) {
        NTSTATUS eptSt = EptShadowVcpuInit(v);
        if (!NT_SUCCESS(eptSt)) {
            *allocStatus = eptSt;
            goto fail;
        }
    } else if (g_Hv.Vendor == HV_VENDOR_AMD) {
        NTSTATUS nptSt = NptShadowVcpuInit(v);
        if (!NT_SUCCESS(nptSt)) {
            *allocStatus = nptSt;
            goto fail;
        }
    }

    // Initialize Hardware Identity Engine per-vCPU (Phase 3)
    HVP_T5_TELEMETRY* telemetry = HicTelemetryGetRing(v->CpuIndex);
    HVP_IDENTITY_STATUS idSt = HvpIdentityInit(&v->IdentityEngine, telemetry, v->CpuIndex);
    if (idSt == HVP_IDENTITY_OK) {
        // Build and publish transparent identity policy
        HVP_CPUID_POLICY policies[8];
        UINT32 count = HvpIdentityBuildTransparentPolicy(policies, 8);
        if (count > 0) {
            HvpIdentityPublishConfig(&v->IdentityEngine, policies, count, 1, 3200000000ULL);
            v->IdentityEngineInitialized = TRUE;
            KdPrint(("HvCore: Identity Engine initialized for CPU %lu\n", v->CpuIndex));
        } else {
            KdPrint(("HvCore: Identity Engine policy build failed for CPU %lu\n", v->CpuIndex));
        }
    } else {
        KdPrint(("HvCore: Identity Engine init failed for CPU %lu status=%d\n", v->CpuIndex, idSt));
    }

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

    // Cleanup Hardware Identity Engine per-vCPU (Phase 3)
    if (v->IdentityEngineInitialized) {
        HvpIdentityForceNative(&v->IdentityEngine);
        v->IdentityEngineInitialized = FALSE;
    }

    // Cleanup EPT/NPT Shadow per-vCPU state (P5d)
    if (g_Hv.Vendor == HV_VENDOR_INTEL) {
        EptShadowVcpuCleanup(v);
    } else if (g_Hv.Vendor == HV_VENDOR_AMD) {
        NptShadowVcpuCleanup(v);
    }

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
// Workers IPI — NÃO alocam, NÃO esperam, NÃO tocam APIs pagináveis.
// Códigos per-CPU (WorkerCode): 1=cpu inválida 2=sem vCPU 3..8=backend.
// ---------------------------------------------------------------------------
static ULONG_PTR HvStartWorker(ULONG_PTR ctx)
{
    UNREFERENCED_PARAMETER(ctx);
    ULONG cpu = HvCurrentCpuIndex();
    if (cpu >= HV_MAX_CPUS) return 1;
    PVCPU v = g_Hv.Vcpus[cpu];
    if (!v) { g_Hv.WorkerCode[cpu] = 2; return 2; }

    ULONG_PTR code = g_Hal->RootEnter(v);   // VT-x: FC+VMXE+VMXON | SVM: SVME+HSAVE
    if (code != 0) {
        g_Hv.WorkerCode[cpu] = (UINT32)code;
        return code;
    }
    InterlockedIncrement(&g_Hv.VmxOnCount);

    code = g_Hal->Launch(v);                // retorna 0 só como GUEST lançado
    if (code == 0) {
        v->Launched = TRUE;
        InterlockedIncrement(&g_Hv.GuestCount);
        g_Hv.WorkerCode[cpu] = 0;
        return 0;
    }
    g_Hv.LaunchError[cpu] = v->LaunchError; // backend preenche no fail
    KdPrint(("HvCore: launch falhou cpu=%lu code=%lu err=0x%X\n",
             cpu, (ULONG)code, v->LaunchError));

    // Nunca deixar CPU em root mode — start seguinte falharia no enter
    g_Hal->RootLeave(v);
    InterlockedDecrement(&g_Hv.VmxOnCount);
    g_Hv.WorkerCode[cpu] = (UINT32)code;
    return code;
}

static ULONG_PTR HvStopWorker(ULONG_PTR ctx)
{
    UNREFERENCED_PARAMETER(ctx);
    ULONG cpu = HvCurrentCpuIndex();
    if (cpu >= HV_MAX_CPUS) return 0;
    PVCPU v = g_Hv.Vcpus[cpu];
    if (!v) return 0;

    // VMCALL em CPU que nunca lançou é #UD — só ejeta quem é guest.
    if (!v->Launched)
        return 0;

    g_Hal->Eject(v);        // *mcall -> dispatcher ejecta -> volta aqui (nativo)
    InterlockedDecrement(&g_Hv.GuestCount);
    InterlockedDecrement(&g_Hv.VmxOnCount);
    return 0;
}

// ---------------------------------------------------------------------------
// Captura do CR3 do System: thread de sistema roda NO contexto do processo
// System (PID 4), cujo CR3 é imortal — host CR3 seguro para todo o uptime.
// ---------------------------------------------------------------------------
static VOID HvCaptureCr3Thread(PVOID ctx)
{
    *(UINT64*)ctx = __readcr3();
    PsTerminateSystemThread(STATUS_SUCCESS);
}

static NTSTATUS HvCaptureSystemCr3(VOID)
{
    HANDLE th = NULL;
    OBJECT_ATTRIBUTES oa;
    InitializeObjectAttributes(&oa, NULL, OBJ_KERNEL_HANDLE, NULL, NULL);
    NTSTATUS st = PsCreateSystemThread(&th, THREAD_ALL_ACCESS, &oa, NULL, NULL,
                                       HvCaptureCr3Thread, &g_Hv.SystemCr3);
    if (!NT_SUCCESS(st)) return st;
    PETHREAD threadObject = NULL;
    st = ObReferenceObjectByHandle(th, SYNCHRONIZE, *PsThreadType,
                                   KernelMode, (PVOID*)&threadObject, NULL);
    ZwClose(th);
    if (!NT_SUCCESS(st)) return st;
    st = KeWaitForSingleObject(threadObject, Executive, KernelMode, FALSE, NULL);
    ObDereferenceObject(threadObject);
    if (!NT_SUCCESS(st)) return st;
    return g_Hv.SystemCr3 ? STATUS_SUCCESS : STATUS_UNSUCCESSFUL;
}

// ---------------------------------------------------------------------------
// HvStart — Off -> Starting -> On. Fail path ejeta guests antes de liberar.
// Seleção de backend: vendor (hal.c) + probe (ops->IsSupported). Sem backend
// ou sem suporte => erro controlado, NADA de root mode.
// ---------------------------------------------------------------------------
NTSTATUS HvStart(VOID)
{
    if (InterlockedCompareExchange(&g_Hv.State, HvStateStarting, HvStateOff) != HvStateOff)
        return STATUS_DEVICE_BUSY;

    RtlZeroMemory(g_Hv.WorkerCode, sizeof(g_Hv.WorkerCode));
    RtlZeroMemory(g_Hv.LaunchError, sizeof(g_Hv.LaunchError));
    g_Hv.LastStartStatus = STATUS_SUCCESS;

    g_Hv.Vendor = HvHalVendor();
    g_Hal = HvHalSelect();
    g_Hv.Hal = g_Hal;
    if (!g_Hal || !g_Hal->IsSupported()) {
        InterlockedExchange(&g_Hv.State, HvStateOff);
        g_Hv.LastStartStatus = (UINT32)STATUS_NOT_SUPPORTED;
        return STATUS_NOT_SUPPORTED;
    }
    KdPrint(("HvCore: vendor=%lu backend selecionado\n", g_Hv.Vendor));

    // Initialize EPT/NPT Shadowing (P5d) - per-vCPU pools must be ready before vCPU alloc
    if (g_Hv.Vendor == HV_VENDOR_INTEL) {
        NTSTATUS eptSt = EptShadowInitialize();
        if (!NT_SUCCESS(eptSt)) {
            InterlockedExchange(&g_Hv.State, HvStateOff);
            g_Hv.LastStartStatus = (UINT32)eptSt;
            return eptSt;
        }
        KdPrint(("HvCore: EPT Shadow initialized\n"));
    } else if (g_Hv.Vendor == HV_VENDOR_AMD) {
        NTSTATUS nptSt = NptShadowInitialize();
        if (!NT_SUCCESS(nptSt)) {
            InterlockedExchange(&g_Hv.State, HvStateOff);
            g_Hv.LastStartStatus = (UINT32)nptSt;
            return nptSt;
        }
        KdPrint(("HvCore: NPT Shadow initialized\n"));
    }

    // Initialize Hardware Identity Engine (Phase 3)
    NTSTATUS hicSt = HicInit();
    if (!NT_SUCCESS(hicSt)) {
        KdPrint(("HvCore: Hardware Identity Engine init failed 0x%X\n", hicSt));
        // Non-fatal: continue without identity engine
    } else {
        // Load default profile (Modern High-End 2022)
        NTSTATUS profileSt = HicLoadProfile(HIC_ERA_MODERN_HIGH_END_2022);
        if (NT_SUCCESS(profileSt)) {
            KdPrint(("HvCore: Hardware Identity Engine initialized with Modern High-End 2022 profile\n"));
        } else {
            KdPrint(("HvCore: Failed to load default identity profile 0x%X\n", profileSt));
        }
    }

    NTSTATUS st = HvCaptureSystemCr3();
    if (!NT_SUCCESS(st)) {
        InterlockedExchange(&g_Hv.State, HvStateOff);
        g_Hv.LastStartStatus = (UINT32)st;
        return st;
    }

    g_Hv.CpuCount = KeQueryActiveProcessorCountEx(ALL_PROCESSOR_GROUPS);
    if (g_Hv.CpuCount > HV_MAX_CPUS) g_Hv.CpuCount = HV_MAX_CPUS;

    for (ULONG i = 0; i < g_Hv.CpuCount; i++) {
        NTSTATUS allocSt = STATUS_INSUFFICIENT_RESOURCES;
        g_Hv.Vcpus[i] = HvAllocVcpu(i, &allocSt);
        if (!g_Hv.Vcpus[i]) {
            HvCleanupPassive();
            InterlockedExchange(&g_Hv.State, HvStateOff);
            g_Hv.LastStartStatus = (UINT32)allocSt;
            return allocSt;
        }
    }

    KeIpiGenericCall(HvStartWorker, 0);

    if ((ULONG)g_Hv.GuestCount != g_Hv.CpuCount) {
        // Start parcial: ejeta os que lançaram ANTES do cleanup (fix C4).
        KdPrint(("HvCore: start parcial guest=%ld de %lu — revertendo\n",
                 g_Hv.GuestCount, g_Hv.CpuCount));
        InterlockedExchange(&g_Hv.State, HvStateStopping);
        if (g_Hv.GuestCount > 0)
            KeIpiGenericCall(HvStopWorker, 0);
        NT_ASSERT(g_Hv.GuestCount == 0);
        HvCleanupPassive();
        InterlockedExchange(&g_Hv.State, HvStateOff);
        g_Hv.LastStartStatus = (UINT32)STATUS_UNSUCCESSFUL;
        return STATUS_UNSUCCESSFUL;
    }

    InterlockedExchange(&g_Hv.State, HvStateOn);
    g_Hv.LastStartStatus = STATUS_SUCCESS;
    KdPrint(("HvCore: ON em %lu CPUs (vendor=%lu)\n", g_Hv.CpuCount, g_Hv.Vendor));

    // Auto-armar trap SMBIOS READ_INTERCEPT após hypervisor ON
    // Isso intercepta a leitura da tabela SMBIOS Type 1 UUID pelo Windows

    static const UINT8 SPOOFED_MAC[6] = {0x02, 0xAC, 0x3E, 0x02, 0xB6, 0x50};
    NTSTATUS trapSt = HvMmioTrapSet(SMBIOS_GPA_BASE, SMBIOS_GPA_PAGES, 0, SVM_MMIO_MODE_SMBIOS_READ_INTERCEPT);
    if (NT_SUCCESS(trapSt)) {
        NTSTATUS emulSt = HvMmioEmulSet(SMBIOS_GPA_BASE, SMBIOS_UUID_OFF, SMBIOS_UUID_LEN, SPOOFED_MAC);
        if (NT_SUCCESS(emulSt)) {
            KdPrint(("HvCore: SMBIOS READ_INTERCEPT armado GPA=0x%llX UUID off=0x%X len=%d MAC spoofed\n",
                     SMBIOS_GPA_BASE, SMBIOS_UUID_OFF, SMBIOS_UUID_LEN));
        } else {
            KdPrint(("HvCore: FALHA HvMmioEmulSet SMBIOS status=0x%X\n", emulSt));
        }
    } else {
        KdPrint(("HvCore: FALHA HvMmioTrapSet SMBIOS status=0x%X\n", trapSt));
    }

    // Register shadow regions for critical areas (P5d EPT/NPT Shadowing)
    // SMBIOS region
    if (g_Hv.Vendor == HV_VENDOR_INTEL) {
        NTSTATUS regSt = EptShadowRegisterRegion(SMBIOS_GPA_BASE, SMBIOS_GPA_PAGES,
                                                 EPT_SHADOW_TYPE_SMBIOS, SPOOFED_MAC,
                                                 SMBIOS_UUID_OFF, SMBIOS_UUID_LEN,
                                                 0xFFFFFFFFFFFFFFFFULL, 1, 0, 1);
        if (NT_SUCCESS(regSt)) {
            KdPrint(("HvCore: EPT Shadow region registered - SMBIOS GPA=0x%llX\n", SMBIOS_GPA_BASE));
        } else {
            KdPrint(("HvCore: EPT Shadow SMBIOS region registration failed 0x%X\n", regSt));
        }
    } else if (g_Hv.Vendor == HV_VENDOR_AMD) {
        NTSTATUS regSt = NptShadowRegisterRegion(SMBIOS_GPA_BASE, SMBIOS_GPA_PAGES,
                                                 NPT_SHADOW_TYPE_SMBIOS, SPOOFED_MAC,
                                                 SMBIOS_UUID_OFF, SMBIOS_UUID_LEN,
                                                 0xFFFFFFFFFFFFFFFFULL, 1, 0, 1);
        if (NT_SUCCESS(regSt)) {
            KdPrint(("HvCore: NPT Shadow region registered - SMBIOS GPA=0x%llX\n", SMBIOS_GPA_BASE));
        } else {
            KdPrint(("HvCore: NPT Shadow SMBIOS region registration failed 0x%X\n", regSt));
        }
    }

    // Initialize HW Discovery Engine (P5d) - after EPT is ready
    // Use the first vCPU's EPT state (all vCPUs share same EPT map)
    if (g_Hv.Vcpus[0] && g_Hv.Hal && g_Hv.Hal->GetEptState) {
        PEPT_STATE ept = g_Hv.Hal->GetEptState(g_Hv.Vcpus[0]);
        if (ept) {
            NTSTATUS discSt = HwDiscoveryInit(&g_HwDiscoveryEngine, ept);
            if (NT_SUCCESS(discSt)) {
                KdPrint(("HvCore: HW Discovery Engine initialized\n"));
                // Start initial scan
                HwDiscoveryStartScan(g_HwDiscoveryEngine);
            } else {
                KdPrint(("HvCore: HW Discovery Engine init failed 0x%X\n", discSt));
            }

            // Initialize TPM Identity Masking (P5d) - after HW discovery finds TPM
            // We'll initialize with default profile; the actual MMIO registration
            // will happen when HW discovery finds the TPM device
            NTSTATUS tpmSt = TpmMaskInit(ept, NULL);
            if (NT_SUCCESS(tpmSt)) {
                KdPrint(("HvCore: TPM Identity Masking initialized\n"));
            } else {
                KdPrint(("HvCore: TPM Identity Masking init failed 0x%X\n", tpmSt));
            }
        }
    }

    // Initialize Nested Virtualization (P5d) - after EPT is ready
    NTSTATUS nestedSt = NestedVmxInitialize();
    if (NT_SUCCESS(nestedSt)) {
        KdPrint(("HvCore: Nested Virtualization initialized\n"));

        // Initialize per-vCPU nested state
        for (ULONG i = 0; i < g_Hv.CpuCount; i++) {
            if (g_Hv.Vcpus[i]) {
                NestedVmxVcpuInit(g_Hv.Vcpus[i]);
            }
        }

        // Initialize Stress Test Framework Telemetry
        NestedVmxTelemetryInit();
    } else {
        KdPrint(("HvCore: Nested Virtualization init failed 0x%X\n", nestedSt));
    }

    // Initialize VMM Transparency (P5d) - VBS/HVCI Bypass
    // This must be initialized after EPT and Nested VMX are ready
    if (g_Hv.Vcpus[0] && g_Hv.Hal && g_Hv.Hal->GetEptState) {
        PEPT_STATE ept = g_Hv.Hal->GetEptState(g_Hv.Vcpus[0]);
        if (ept) {
            NTSTATUS vmmSt = VmmTransparencyInit(&g_VmmTransparency, ept);
            if (NT_SUCCESS(vmmSt)) {
                KdPrint(("HvCore: VMM Transparency initialized (VBS/HVCI Bypass)\n"));

                // Initialize per-vCPU VMM Transparency
                for (ULONG i = 0; i < g_Hv.CpuCount; i++) {
                    if (g_Hv.Vcpus[i]) {
                        VmmTransparencyVcpuInit(g_Hv.Vcpus[i], &g_VmmTransparency);
                    }
                }
                g_VmmTransparencyInitialized = TRUE;
            } else {
                KdPrint(("HvCore: VMM Transparency init failed 0x%X\n", vmmSt));
            }
        }
    }

    // Run Hardware Self-Diagnostic (P5d) - Validate environment, latency, masking

    HW_DIAG_HEALTH_REPORT healthReport;
    NTSTATUS diagSt = HwDiagRunAndValidate(&healthReport);
    if (!NT_SUCCESS(diagSt)) {
        KdPrint(("HvCore: HARDWARE SELF-DIAGNOSTIC FAILED - Entering Fail-Closed\n"));
        // HvDiagEnterFailClosed already called inside, but ensure state is cleaned
        InterlockedExchange(&g_Hv.State, HvStateOff);
        HvCleanupPassive();
        g_Hv.LastStartStatus = (UINT32)diagSt;
        return diagSt;
    }

    KdPrint(("HvCore: Hardware Self-Diagnostic PASSED - Stealth Mode ENABLED\n"));

    // Initialize Stress Test Framework (P5d) - After diagnostic passes
    // This runs continuous background validation of timing/cache side-channels
    NTSTATUS stressSt = HvStressTestInit(g_Hv.Vcpus[0]);
    if (NT_SUCCESS(stressSt)) {
        KdPrint(("HvCore: Stress Test Framework initialized\n"));
    } else {
        KdPrint(("HvCore: Stress Test Framework init failed 0x%X\n", stressSt));
    }

    // Initialize Deterministic Jitter (PHASE: DETERMINISTIC HOT-PATH)
    // Jitter polimórfico não-determinístico foi removido. Mantemos a chamada
    // com valor zero para compatibilidade; se necessário, ative via IOCTL.
    for (ULONG i = 0; i < g_Hv.CpuCount; i++) {
        if (g_Hv.Vcpus[i]) {
            HvTimingCompDisableDeterministicJitter(g_Hv.Vcpus[i]);
        }
    }
    KdPrint(("HvCore: Deterministic Jitter initialized (disabled by default)\n"));

    // Scrub initialization-only memory (P5d Hardening: Zero-Trace)
    for (ULONG i = 0; i < g_Hv.CpuCount; i++) {
        if (g_Hv.Vcpus[i]) {
            HvScrubInitializationMemory(g_Hv.Vcpus[i]);
        }
    }
    KdPrint(("HvCore: Initialization memory scrubbed\n"));

    // Initialize Shadow Branch Control (P5d Hardening: LBR/PT Evasion)
    for (ULONG i = 0; i < g_Hv.CpuCount; i++) {
        if (g_Hv.Vcpus[i]) {
            HvShadowBranchInit(g_Hv.Vcpus[i]);
        }
    }
    KdPrint(("HvCore: Shadow Branch Control initialized\n"));

    // Initialize Security Emulation (P5d: Secure Boot, VBS, HVCI)
    if (g_Hv.Vcpus[0]) {
        NTSTATUS secSt = SecurityEmulationInit(g_Hv.Vcpus[0]);
        if (NT_SUCCESS(secSt)) {
            KdPrint(("HvCore: Security Emulation initialized\n"));
        } else {
            KdPrint(("HvCore: Security Emulation init failed 0x%X\n", secSt));
        }
    }

    // Initialize Resilience Framework (P5d: Anti-Fingerprinting & Anti-Timing)
    NTSTATUS resGlobalSt = HvResilienceGlobalInitEx();
    if (NT_SUCCESS(resGlobalSt)) {
        KdPrint(("HvCore: Resilience Framework (Production) initialized\n"));
    } else {
        KdPrint(("HvCore: Resilience Framework (Production) init failed 0x%X\n", resGlobalSt));
    }
    for (ULONG i = 0; i < g_Hv.CpuCount; i++) {
        if (g_Hv.Vcpus[i]) {
            NTSTATUS resSt = HvResilienceInit(g_Hv.Vcpus[i]);
            if (NT_SUCCESS(resSt)) {
                KdPrint(("HvCore: Resilience Framework initialized for CPU %u\n", i));
            } else {
                KdPrint(("HvCore: Resilience Framework init failed for CPU %u: 0x%X\n", i, resSt));
            }
        }
    }
    KdPrint(("HvCore: Resilience Framework initialized\n"));

    // Initialize Chaos & Integrity Engine (P5d: Anti-Cheat Stress Testing)
    NTSTATUS chaosSt = HvChaosEngineInit();
    if (NT_SUCCESS(chaosSt)) {
        KdPrint(("HvCore: Chaos & Integrity Engine initialized\n"));
    } else {
        KdPrint(("HvCore: Chaos & Integrity Engine init failed 0x%X\n", chaosSt));
    }

    // Initialize Ghost-Mode Stealth Engine (Ghost Protocol)
    NTSTATUS ghostSt = GhostModeInit();
    if (NT_SUCCESS(ghostSt)) {
        KdPrint(("HvCore: Ghost-Mode Stealth Engine initialized\n"));
        ghostSt = GhostModeActivate();
        if (NT_SUCCESS(ghostSt)) {
            KdPrint(("HvCore: Ghost-Mode ACTIVATED\n"));
        } else {
            KdPrint(("HvCore: Ghost-Mode activation failed 0x%X\n", ghostSt));
        }
    } else {
        KdPrint(("HvCore: Ghost-Mode Stealth Engine init failed 0x%X\n", ghostSt));
    }

    // Initialize Stealth Communication Layer
    NTSTATUS stealthSt = StealthCommInit();
    if (NT_SUCCESS(stealthSt)) {
        KdPrint(("HvCore: Stealth Communication Layer initialized\n"));
    } else {
        KdPrint(("HvCore: Stealth Communication Layer init failed 0x%X\n", stealthSt));
    }

    // Initialize Gatekeeper Module (Task 7) - After stealth comm for secure session integration
    NTSTATUS gkSt = HicGatekeeperGlobalInit();
    if (NT_SUCCESS(gkSt)) {
        KdPrint(("HvCore: Gatekeeper Module initialized\n"));
    } else {
        KdPrint(("HvCore: Gatekeeper Module init failed 0x%X\n", gkSt));
    }

    // Initialize Validation & Coherence Engine (Task 8)
    NTSTATUS valSt = HicValidationInit();
    if (NT_SUCCESS(valSt)) {
        KdPrint(("HvCore: Validation & Coherence Engine initialized\n"));
    } else {
        KdPrint(("HvCore: Validation & Coherence Engine init failed 0x%X\n", valSt));
    }


    NTSTATUS spoofSt = SpoofingEngineInit();
    if (NT_SUCCESS(spoofSt)) {
        KdPrint(("HvCore: Sprint 4 Stealth Spoofing Engine initialized\n"));
    } else {
        KdPrint(("HvCore: Sprint 4 Spoofing Engine init failed 0x%X\n", spoofSt));
    }


    NTSTATUS adSt = AntiDetectionInit();
    if (NT_SUCCESS(adSt)) {
        KdPrint(("HvCore: Sprint 5 Anti-Detection Engine initialized\n"));
    } else {
        KdPrint(("HvCore: Sprint 5 Anti-Detection Engine init failed 0x%X\n", adSt));
    }

    // Initialize Sprint 6: Mission Control & Orchestration
    NTSTATUS missionSt = HicMissionSystemInit();
    if (NT_SUCCESS(missionSt)) {
        KdPrint(("HvCore: Sprint 6 Mission Control System initialized\n"));
    } else {
        KdPrint(("HvCore: Sprint 6 Mission Control init failed 0x%X\n", missionSt));
    }

    // Initialize Sprint 6: Telemetry & Observability
    NTSTATUS telemetrySt = HicTelemetryInit();
    if (NT_SUCCESS(telemetrySt)) {
        KdPrint(("HvCore: Sprint 6 Telemetry Engine initialized\n"));
    } else {
        KdPrint(("HvCore: Sprint 6 Telemetry init failed 0x%X\n", telemetrySt));
    }


    NTSTATUS smbiosSt = SmbiosSpoofInit();
    if (NT_SUCCESS(smbiosSt)) {
        KdPrint(("HvCore: Sprint 8 SMBIOS Spoofing initialized\n"));
    } else {
        KdPrint(("HvCore: Sprint 8 SMBIOS Spoofing init failed 0x%X\n", smbiosSt));
    }
    
    NTSTATUS storageSt = StorageSpoofInit();
    if (NT_SUCCESS(storageSt)) {
        KdPrint(("HvCore: Sprint 8 Storage Spoofing (NVMe/SATA) initialized\n"));
    } else {
        KdPrint(("HvCore: Sprint 8 Storage Spoofing init failed 0x%X\n", storageSt));
    }
    
    NTSTATUS nicSt = NicSpoofInit();
    if (NT_SUCCESS(nicSt)) {
        KdPrint(("HvCore: Sprint 8 NIC Spoofing (MAC/PCI/NDIS) initialized\n"));
    } else {
        KdPrint(("HvCore: Sprint 8 NIC Spoofing init failed 0x%X\n", nicSt));
    }
    
    NTSTATUS cpuDeepSt = CpuDeepSpoofInit();
    if (NT_SUCCESS(cpuDeepSt)) {
        KdPrint(("HvCore: Sprint 8 CPU Deep Spoofing initialized\n"));
    } else {
        KdPrint(("HvCore: Sprint 8 CPU Deep Spoofing init failed 0x%X\n", cpuDeepSt));
    }
    
    // Initialize Sprint 9: Policy DSL Engine & Profile Database
    NTSTATUS policyDslSt = HicPolicyDslInit();
    if (NT_SUCCESS(policyDslSt)) {
        KdPrint(("HvCore: Sprint 9 Policy DSL Engine initialized\n"));
    } else {
        KdPrint(("HvCore: Sprint 9 Policy DSL Engine init failed 0x%X\n", policyDslSt));
    }
    
    NTSTATUS profileDbSt = HicProfileDbInit();
    if (NT_SUCCESS(profileDbSt)) {
        KdPrint(("HvCore: Sprint 9 Profile Database initialized\n"));
    } else {
        KdPrint(("HvCore: Sprint 9 Profile Database init failed 0x%X\n", profileDbSt));
    }
    
    NTSTATUS mutationSt = HicMutationEngineInit();
    if (NT_SUCCESS(mutationSt)) {
        KdPrint(("HvCore: Sprint 9 Mutation Engine initialized\n"));
    } else {
        KdPrint(("HvCore: Sprint 9 Mutation Engine init failed 0x%X\n", mutationSt));
    }

    // Initialize Sprint 10: Integrity Monitor
    NTSTATUS integritySt = HicIntegrityMonitorInit();
    if (NT_SUCCESS(integritySt)) {
        KdPrint(("HvCore: Sprint 10 Integrity Monitor initialized\n"));
    } else {
        KdPrint(("HvCore: Sprint 10 Integrity Monitor init failed 0x%X\n", integritySt));
    }

    // Initialize Sprint 10: Kernel Persistence
    NTSTATUS persistenceSt = HicPersistenceKernelInit();
    if (NT_SUCCESS(persistenceSt)) {
        KdPrint(("HvCore: Sprint 10 Kernel Persistence initialized\n"));
    } else {
        KdPrint(("HvCore: Sprint 10 Kernel Persistence init failed 0x%X\n", persistenceSt));
    }

    // Restore persisted profile/policy on boot
    NTSTATUS restoreSt = HicPersistenceKernelRestoreBootProfile();
    if (NT_SUCCESS(restoreSt)) {
        KdPrint(("HvCore: Sprint 10 Boot profile restored\n"));
    } else {
        KdPrint(("HvCore: Sprint 10 No boot profile to restore (0x%X)\n", restoreSt));
    }

    // Initialize Sprint 12: ETW Evasion
    NTSTATUS etwSt = HicEtwEvasionInit();
    if (NT_SUCCESS(etwSt)) {
        KdPrint(("HvCore: Sprint 12 ETW Evasion initialized\n"));
    } else {
        KdPrint(("HvCore: Sprint 12 ETW Evasion init failed 0x%X\n", etwSt));
    }

    // Initialize Sprint 12: Debugger Detection
    NTSTATUS dbgSt = HicDebuggerDetectionInit();
    if (NT_SUCCESS(dbgSt)) {
        KdPrint(("HvCore: Sprint 12 Debugger Detection initialized\n"));
    } else {
        KdPrint(("HvCore: Sprint 12 Debugger Detection init failed 0x%X\n", dbgSt));
    }

    // Initialize Sprint 12: Timer Masking
    NTSTATUS timerSt = HicTimerMaskingInit();
    if (NT_SUCCESS(timerSt)) {
        KdPrint(("HvCore: Sprint 12 Timer Masking initialized\n"));
    } else {
        KdPrint(("HvCore: Sprint 12 Timer Masking init failed 0x%X\n", timerSt));
    }

    // Initialize Sprint 12: Mutation Engine
    NTSTATUS mutSt = HicMutationEngineInit();
    if (NT_SUCCESS(mutSt)) {
        KdPrint(("HvCore: Sprint 12 Mutation Engine initialized\n"));
    } else {
        KdPrint(("HvCore: Sprint 12 Mutation Engine init failed 0x%X\n", mutSt));
    }

     // Initialize Sprint 3: Hypervisor Stress & VM-Exit Resilience (after all core components)
    NTSTATUS sprint3St = Sprint3StressInit();
    if (NT_SUCCESS(sprint3St)) {
        KdPrint(("HvCore: Sprint 3 Stress Engine initialized\n"));
    } else {
        KdPrint(("HvCore: Sprint 3 Stress Engine init failed 0x%X\n", sprint3St));
    }

    // Initialize Sprint 13: Obfuscation Engine
    NTSTATUS obfSt = HicObfuscationEngineInit(HIC_OBFUSCATION_ALL);
    if (NT_SUCCESS(obfSt)) {
        KdPrint(("HvCore: Sprint 13 Obfuscation Engine initialized\n"));
    } else {
        KdPrint(("HvCore: Sprint 13 Obfuscation Engine init failed 0x%X\n", obfSt));
    }

    // Initialize Sprint 14: Polymorphic Engine
    NTSTATUS polySt = HicPolyEngineInit(HIC_POLY_ALL);
    if (NT_SUCCESS(polySt)) {
        KdPrint(("HvCore: Sprint 14 Polymorphic Engine initialized\n"));
    } else {
        KdPrint(("HvCore: Sprint 14 Polymorphic Engine init failed 0x%X\n", polySt));
    }

    // Initialize Sprint 15: Relocation Engine
    NTSTATUS relocSt = HicRelocationEngineInit();
    if (NT_SUCCESS(relocSt)) {
        KdPrint(("HvCore: Sprint 15 Relocation Engine initialized\n"));
    } else {
        KdPrint(("HvCore: Sprint 15 Relocation Engine init failed 0x%X\n", relocSt));
    }

    // Initialize Sprint 15: Adaptive Polymorphism
    NTSTATUS adaptiveSt = HicAdaptivePolymorphismInit();
    if (NT_SUCCESS(adaptiveSt)) {
        KdPrint(("HvCore: Sprint 15 Adaptive Polymorphism initialized\n"));
    } else {
        KdPrint(("HvCore: Sprint 15 Adaptive Polymorphism init failed 0x%X\n", adaptiveSt));
    }

    // Initialize Sprint 16: Hot-Patching Engine
    NTSTATUS hotpatchSt = HicHotPatchEngineInit();
    if (NT_SUCCESS(hotpatchSt)) {
        KdPrint(("HvCore: Sprint 16 Hot-Patching Engine initialized\n"));
    } else {
        KdPrint(("HvCore: Sprint 16 Hot-Patching Engine init failed 0x%X\n", hotpatchSt));
    }

    // Initialize Sprint 16: Runtime Resilience
    NTSTATUS resilienceSt = HicRuntimeResilienceInit();
    if (NT_SUCCESS(resilienceSt)) {
        KdPrint(("HvCore: Sprint 16 Runtime Resilience initialized\n"));
    } else {
        KdPrint(("HvCore: Sprint 16 Runtime Resilience init failed 0x%X\n", resilienceSt));
    }

    // Initialize Sprint 17: Timing-Constant Switch & Side-Channel Hardening
    NTSTATUS timingSt = HicTimingSwitchInit();
    if (NT_SUCCESS(timingSt)) {
        KdPrint(("HvCore: Sprint 17 Timing-Constant Switch initialized\n"));
    } else {
        KdPrint(("HvCore: Sprint 17 Timing-Constant Switch init failed 0x%X\n", timingSt));
    }

    // Initialize Sprint 18: Side-Channel Hardening & Hardware Blinding
    NTSTATUS sideSt = HicSideChannelHardeningInit();
    if (NT_SUCCESS(sideSt)) {
        KdPrint(("HvCore: Sprint 18 Side-Channel Hardening initialized\n"));
    } else {
        KdPrint(("HvCore: Sprint 18 Side-Channel Hardening init failed 0x%X\n", sideSt));
    }

    // Initialize Sprint 19: Combat Engine & Deployment Hardening
    NTSTATUS combatSt = HicCombatEngineInit();
    if (NT_SUCCESS(combatSt)) {
        KdPrint(("HvCore: Sprint 19 Combat Engine initialized\n"));
    } else {
        KdPrint(("HvCore: Sprint 19 Combat Engine init failed 0x%X\n", combatSt));
    }

    // Initialize Sprint 19: Deployment Hardening
    NTSTATUS deploySt = HicDeployHardeningInit(NULL); // NULL = use defaults
    if (NT_SUCCESS(deploySt)) {
        KdPrint(("HvCore: Sprint 19 Deployment Hardening initialized\n"));
    } else {
        KdPrint(("HvCore: Sprint 19 Deployment Hardening init failed 0x%X\n", deploySt));
    }

    // Initialize Sprint 19: Baremetal Readiness
    NTSTATUS bareSt = HicBaremetalReadinessInit();
    if (NT_SUCCESS(bareSt)) {
        KdPrint(("HvCore: Sprint 19 Baremetal Readiness initialized\n"));
    } else {
        KdPrint(("HvCore: Sprint 19 Baremetal Readiness init failed 0x%X\n", bareSt));
    }

    // Initialize Sprint 20: Forensic Evasion & Anti-Forensics
    NTSTATUS forensicsSt = HicForensicsInit(NULL);
    if (NT_SUCCESS(forensicsSt)) {
        KdPrint(("HvCore: Sprint 20 Forensic Evasion initialized\n"));
    } else {
        KdPrint(("HvCore: Sprint 20 Forensic Evasion init failed 0x%X\n", forensicsSt));
    }

    // Initialize Sprint 20: AI-Guided Combat
    NTSTATUS aiSt = HicAICombatInit(NULL);
    if (NT_SUCCESS(aiSt)) {
        KdPrint(("HvCore: Sprint 20 AI-Guided Combat initialized\n"));
    } else {
        KdPrint(("HvCore: Sprint 20 AI-Guided Combat init failed 0x%X\n", aiSt));
    }

    // Initialize Sprint 21: UEFI/Pre-boot Persistence
    NTSTATUS uefiSt = HicUefiInit(NULL);
    if (NT_SUCCESS(uefiSt)) {
        KdPrint(("HvCore: Sprint 21 UEFI/Pre-boot initialized\n"));
    } else {
        KdPrint(("HvCore: Sprint 21 UEFI/Pre-boot init failed 0x%X\n", uefiSt));
    }

    // Initialize Sprint 21: Stealth Communication
    HIC_STEALTH_COMM_CONFIG commConfig = {0};
    commConfig.EnableCovertChannels = TRUE;
    commConfig.EnablePqc = TRUE;
    commConfig.MaxSessions = 64;
    commConfig.SessionTimeoutMs = 300000;
    commConfig.EnableStealthMode = TRUE;
    NTSTATUS commSt = HicStealthCommInit(&commConfig);
    if (NT_SUCCESS(commSt)) {
        KdPrint(("HvCore: Sprint 21 Stealth Communication initialized\n"));
    } else {
        KdPrint(("HvCore: Sprint 21 Stealth Communication init failed 0x%X\n", commSt));
    }

    // Initialize Sprint 21: Self-Healing & Integrity
    HIC_SELF_HEALING_CONFIG healConfig = {0};
    healConfig.EnableStateSnapshots = TRUE;
    healConfig.EnableIntegrityWatchdog = TRUE;
    healConfig.EnableAutoRollback = TRUE;
    healConfig.EnableSelfChecksum = TRUE;
    healConfig.SnapshotIntervalMs = 300000;
    healConfig.WatchdogIntervalMs = 5000;
    healConfig.MaxSnapshots = 64;
    healConfig.ChecksumIntervalMs = 10000;
    healConfig.RandomChecksumJitterMs = 2000;
    healConfig.DefaultHealingAction = HIC_HEAL_ROLLBACK_STATE;
    healConfig.EnableMemoryRepair = TRUE;
    healConfig.EnableModuleReload = FALSE;
    healConfig.MaxHealingAttempts = 3;
    NTSTATUS healSt = HicSelfHealingInit(&healConfig);
    if (NT_SUCCESS(healSt)) {
        KdPrint(("HvCore: Sprint 21 Self-Healing initialized\n"));
    } else {
        KdPrint(("HvCore: Sprint 21 Self-Healing init failed 0x%X\n", healSt));
    }

    return STATUS_SUCCESS;
}

// ---------------------------------------------------------------------------
// HvStop — síncrono: só retorna com GuestCount==0 (seguro p/ unload/cleanup)
// ---------------------------------------------------------------------------
NTSTATUS HvStop(VOID)
{
    if (InterlockedCompareExchange(&g_Hv.State, HvStateStopping, HvStateOn) != HvStateOn)
        return STATUS_DEVICE_BUSY;

    // Check if we're in fail-closed mode - if so, use stealth shutdown
    if (g_FailClosedActive) {
        KdPrint(("HvCore: FAIL-CLOSED ACTIVE - Initiating Stealth Mode Shutdown\n"));
        HvStealthModeShutdown();
        InterlockedExchange(&g_Hv.State, HvStateOff);
        return STATUS_SUCCESS;
    }


    NicSpoofCleanup();
    KdPrint(("HvCore: Sprint 8 NIC Spoofing cleaned up\n"));
    
    StorageSpoofCleanup();
    KdPrint(("HvCore: Sprint 8 Storage Spoofing cleaned up\n"));
    
    SmbiosSpoofCleanup();
    KdPrint(("HvCore: Sprint 8 SMBIOS Spoofing cleaned up\n"));
    
    CpuDeepSpoofCleanup();
    KdPrint(("HvCore: Sprint 8 CPU Deep Spoofing cleaned up\n"));
    
    // Cleanup Sprint 9: Policy Engine & Profile Database
        HicMutationEngineCleanup();
        KdPrint(("HvCore: Sprint 9 Mutation Engine cleaned up\n"));

        HicProfileDbCleanup();
        KdPrint(("HvCore: Sprint 9 Profile Database cleaned up\n"));

        HicPolicyDslCleanup();
        KdPrint(("HvCore: Sprint 9 Policy DSL Engine cleaned up\n"));

        // Cleanup Sprint 10: Integrity Monitor
        HicIntegrityMonitorCleanup();
        KdPrint(("HvCore: Sprint 10 Integrity Monitor cleaned up\n"));

        // Cleanup Sprint 10: Kernel Persistence
        HicPersistenceKernelCleanup();
        KdPrint(("HvCore: Sprint 10 Kernel Persistence cleaned up\n"));

        // Cleanup Sprint 12: ETW Evasion
        HicEtwEvasionCleanup();
        KdPrint(("HvCore: Sprint 12 ETW Evasion cleaned up\n"));

        // Cleanup Sprint 12: Debugger Detection
        HicDebuggerDetectionCleanup();
        KdPrint(("HvCore: Sprint 12 Debugger Detection cleaned up\n"));

        // Cleanup Sprint 12: Timer Masking
        HicTimerMaskingCleanup();
        KdPrint(("HvCore: Sprint 12 Timer Masking cleaned up\n"));

        // Cleanup Sprint 12: Mutation Engine
        HicMutationEngineCleanup();
        KdPrint(("HvCore: Sprint 12 Mutation Engine cleaned up\n"));

        // Cleanup Sprint 13: Obfuscation Engine
        HicObfuscationEngineCleanup();
        KdPrint(("HvCore: Sprint 13 Obfuscation Engine cleaned up\n"));

        // Cleanup Sprint 14: Polymorphic Engine
        HicPolyEngineCleanup();
        KdPrint(("HvCore: Sprint 14 Polymorphic Engine cleaned up\n"));

        // Cleanup Sprint 15: Relocation Engine
        HicRelocationEngineCleanup();
        KdPrint(("HvCore: Sprint 15 Relocation Engine cleaned up\n"));

        // Cleanup Sprint 15: Adaptive Polymorphism
        HicAdaptivePolymorphismCleanup();
        KdPrint(("HvCore: Sprint 15 Adaptive Polymorphism cleaned up\n"));

        // Cleanup Sprint 16: Hot-Patching Engine
        HicHotPatchEngineCleanup();
        KdPrint(("HvCore: Sprint 16 Hot-Patching Engine cleaned up\n"));

        // Cleanup Sprint 16: Runtime Resilience
        HicRuntimeResilienceCleanup();
        KdPrint(("HvCore: Sprint 16 Runtime Resilience cleaned up\n"));

        // Cleanup Sprint 17: Timing-Constant Switch
        HicTimingSwitchCleanup();
        KdPrint(("HvCore: Sprint 17 Timing-Constant Switch cleaned up\n"));

        // Cleanup Sprint 18: Side-Channel Hardening
        HicSideChannelHardeningCleanup();
        KdPrint(("HvCore: Sprint 18 Side-Channel Hardening cleaned up\n"));

        // Cleanup Sprint 19: Combat Engine & Deployment Hardening
        HicCombatEngineCleanup();
        KdPrint(("HvCore: Sprint 19 Combat Engine cleaned up\n"));

        HicDeployHardeningCleanup();
        KdPrint(("HvCore: Sprint 19 Deployment Hardening cleaned up\n"));

        HicBaremetalReadinessCleanup();
        KdPrint(("HvCore: Sprint 19 Baremetal Readiness cleaned up\n"));

        // Cleanup Sprint 20: Forensic Evasion & AI-Guided Combat
        HicForensicsCleanup();
        KdPrint(("HvCore: Sprint 20 Forensic Evasion cleaned up\n"));

        HicAICombatCleanup();
        KdPrint(("HvCore: Sprint 20 AI-Guided Combat cleaned up\n"));

        // Cleanup Sprint 21: UEFI/Pre-boot Persistence
        HicUefiCleanup();
        KdPrint(("HvCore: Sprint 21 UEFI/Pre-boot cleaned up\n"));

        // Cleanup Sprint 21: Stealth Communication
        HicStealthCommCleanup();
        KdPrint(("HvCore: Sprint 21 Stealth Communication cleaned up\n"));

        // Cleanup Sprint 21: Self-Healing & Integrity
        HicSelfHealingCleanup();
        KdPrint(("HvCore: Sprint 21 Self-Healing cleaned up\n"));

        // Cleanup Sprint 3 Stress Engine (before ejecting guests)
        Sprint3StressCleanup();


        SpoofingEngineCleanup();

        // Cleanup Sprint 5 Anti-Detection Engine
        AntiDetectionCleanup();
    if (g_HwDiscoveryEngine) {
        HwDiscoveryStopScan(g_HwDiscoveryEngine);
        HwDiscoveryCleanup(g_HwDiscoveryEngine);
        g_HwDiscoveryEngine = NULL;
    }

    // Cleanup TPM Identity Masking
    TpmMaskCleanup();

    // Cleanup Nested Virtualization (P5d)
    NestedVmxCleanup();

    // Cleanup VMM Transparency (P5d)
    if (g_VmmTransparencyInitialized) {
        VmmTransparencyCleanup(&g_VmmTransparency);
        g_VmmTransparencyInitialized = FALSE;
    }

    // Cleanup Stress Test Framework (P5d)
    HvStressTestCleanup();

    // Cleanup Shadow Branch Control (P5d)
    for (ULONG i = 0; i < g_Hv.CpuCount; i++) {
        if (g_Hv.Vcpus[i]) {
            HvShadowBranchCleanup(g_Hv.Vcpus[i]);
        }
    }

    // Cleanup Security Emulation (P5d)
    SecurityEmulationCleanup();

    // Cleanup Resilience Framework (P5d) - Production
    HvResilienceGlobalCleanupEx();

    // Cleanup Chaos & Integrity Engine (P5d)
    HvChaosEngineCleanup();

    // Cleanup Ghost-Mode Stealth Engine
    GhostModeDeactivate();
    GhostModeCleanup();

    // Cleanup Stealth Communication Layer
    StealthCommCleanup();

    // Cleanup Gatekeeper Module (Task 7)
    HicGatekeeperGlobalCleanup();
    KdPrint(("HvCore: Gatekeeper Module cleaned up\n"));

    // Cleanup Validation & Coherence Engine (Task 8)
    HicValidationCleanup();
    KdPrint(("HvCore: Validation & Coherence Engine cleaned up\n"));

    // Cleanup Hardware Identity Engine (Phase 3)
    HicCleanup();
    KdPrint(("HvCore: Hardware Identity Engine cleaned up\n"));

    // Cleanup Sprint 6: Telemetry & Observability
    HicTelemetryCleanup();
    KdPrint(("HvCore: Sprint 6 Telemetry Engine cleaned up\n"));

    // Cleanup Sprint 6: Mission Control & Orchestration
    HicMissionSystemCleanup();
    KdPrint(("HvCore: Sprint 6 Mission Control System cleaned up\n"));

    // Cleanup EPT/NPT Shadowing (P5d) - before ejecting guests
    if (g_Hv.Vendor == HV_VENDOR_INTEL) {
        EptShadowCleanup();
        KdPrint(("HvCore: EPT Shadow cleaned up\n"));
    } else if (g_Hv.Vendor == HV_VENDOR_AMD) {
        NptShadowCleanup();
        KdPrint(("HvCore: NPT Shadow cleaned up\n"));
    }

    KeIpiGenericCall(HvStopWorker, 0);
    NT_ASSERT(g_Hv.GuestCount == 0);

    HvCleanupPassive();
    InterlockedExchange(&g_Hv.State, HvStateOff);
    KdPrint(("HvCore: OFF\n"));
    return STATUS_SUCCESS;
}

// ---------------------------------------------------------------------------
VOID HvGetStatus(PHV_STATUS st)
{
    RtlZeroMemory(st, sizeof(*st));
    st->State      = (UINT32)g_Hv.State;
    st->CpuCount   = g_Hv.CpuCount;
    st->GuestCount = (UINT32)g_Hv.GuestCount;
    st->VmxOnCount = (UINT32)g_Hv.VmxOnCount;
    st->LastStartStatus = g_Hv.LastStartStatus;
    st->Vendor     = g_Hv.Vendor;
    st->BackendPageAlloc = (UINT64)g_Hv.BackendPageAlloc;
    st->BackendPageFree  = (UINT64)g_Hv.BackendPageFree;
    st->VmEntryCount     = (UINT64)g_Hv.VmEntryCount;
    st->VmExitCount      = (UINT64)g_Hv.VmExitCount;
    st->EjectCount       = (UINT64)g_Hv.EjectCount;
    RtlCopyMemory(st->WorkerCode, g_Hv.WorkerCode, sizeof(st->WorkerCode));
    RtlCopyMemory(st->LaunchError, g_Hv.LaunchError, sizeof(st->LaunchError));
    for (ULONG i = 0; i < g_Hv.CpuCount && i < HV_MAX_CPUS; i++) {
        PVCPU v = g_Hv.Vcpus[i];
        if (!v) continue;
        st->TscOffset[i] = v->TscOffset;
        for (ULONG r = 0; r < 64; r++)
            st->ExitCounts[r] += v->ExitCounts[r];   // tolerante a corrida
    }
}