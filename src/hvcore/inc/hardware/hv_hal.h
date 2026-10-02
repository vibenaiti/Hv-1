// ============================================================================
// hv_hal.h — Hardware Abstraction Layer
// ============================================================================
#pragma once
#include "hvcore_types.h"

// ---------------------------------------------------------------------------
// Exits SEMÂNTICOS — backends traduzem seus códigos nativos para este enum.
// A policy (B3, hv_policy.c) só conhece esta representação.
// ---------------------------------------------------------------------------
typedef enum _HV_EXIT_KIND {
    HvExitCpuid = 0,
    HvExitMsrRead,
    HvExitMsrWrite,
    HvExitRdtsc,            // cobre RDTSCP
    HvExitNpViolation,      // EPT violation (VT-x) | #NPF (SVM)
    HvExitVmcall,           // VMCALL | VMMCALL — canal de ejeção
    HvExitMtf,              // VT-x MTF (Stage C)
    HvExitUnknown
} HV_EXIT_KIND;

typedef struct _HV_EXIT_CONTEXT {
    HV_EXIT_KIND Kind;
    UINT64       NativeReason;   // exit reason VT-x | VMEXIT_CODE SVM
    UINT64       Qualification;  // exit qualification | EXITINFO1
    UINT64       GuestRip;
    UINT64       Msr;            // ECX em MSR exits
    BOOLEAN      IsWrite;
} HV_EXIT_CONTEXT, *PHV_EXIT_CONTEXT;

// ---------------------------------------------------------------------------
// Vtable do backend. Retornos de RootEnter/Launch: 0=ok, demais = código
// per-CPU reportado em HV_GLOBAL.WorkerCode (contrato existente).
// ---------------------------------------------------------------------------
typedef struct _HV_HAL_OPS {
    // Sonda global (PASSIVE, uma vez por HvStart): ISA + locks de BIOS + caps.
    BOOLEAN  (*IsSupported)(VOID);

    // Alocação/liberação por vCPU (PASSIVE — PROIBIDO alocar em root/IPI).
    // Backend preenche vcpu->BackendPrivate com suas regiões.
    NTSTATUS (*VcpuAlloc)(PVCPU vcpu);
    VOID     (*VcpuFree)(PVCPU vcpu);

    // Root ops — rodam NA CPU alvo (worker IPI, IRQL alto, sem alocação).
    UINT32   (*RootEnter)(PVCPU vcpu);    // VT-x: FEATURE_CONTROL+VMXE+VMXON | SVM: EFER.SVME+VM_HSAVE
    UINT32   (*Launch)(PVCPU vcpu);       // VT-x: vmclear/ptrld/init+VMLAUNCH | SVM: VMCB init+VMRUN
    VOID     (*Eject)(PVCPU vcpu);        // vmcall/vmmcall + deixa root mode (caminho nativo)
    VOID     (*RootLeave)(PVCPU vcpu);    // VMXOFF(+VMXE clear) | SVME clear — fail path de Launch

    // Exits (B3 — policy). B0: VT-x mantém dispatcher interno; SVM = stub.
    VOID     (*TranslateExit)(PVCPU vcpu, PGUEST_REGS regs, PHV_EXIT_CONTEXT ctx);
    VOID     (*AdvanceGuestRip)(PVCPU vcpu, PGUEST_REGS regs);

    // Nested paging (B4 — formato da tabela depende do backend).
    PVOID    (*NpBuildIdentity)(VOID);    // EPT | NPT identity map (estado opaco)
    VOID     (*NpDestroy)(PVOID np);
    VOID     (*NpInvalidate)(PVCPU vcpu); // INVEPT | INVLPGA/TLB flush

    // P5d: Access to EPT/NPT state for hardware discovery
    PEPT_STATE (*GetEptState)(PVCPU vcpu); // Returns backend's EPT_STATE pointer
} HV_HAL_OPS, *PHV_HAL_OPS;

// hal.c
#define HV_VENDOR_UNKNOWN 0
#define HV_VENDOR_INTEL   1
#define HV_VENDOR_AMD     2

UINT32      HvHalVendor(VOID);            // CPUID.0 vendor
PHV_HAL_OPS HvHalSelect(VOID);            // ops do vendor (probe é por ops->IsSupported)
extern PHV_HAL_OPS g_Hal;                 // backend ativo (NULL = nenhum)

// Backends expõem suas tabelas:
extern HV_HAL_OPS g_VmxOps;                // vmx/vmcs.c
extern HV_HAL_OPS g_SvmOps;                // svm/svm.c

// Utilidade compartilhada (hal.c): página 4KB zeroed + PA. SÓ em PASSIVE.
PVOID HvHalAllocPage(UINT64* paOut, ULONG tag);

// TSC calibration
UINT64 HvHalQueryTscFrequency(VOID);
