// ============================================================================
// hv_svm.h — backend SVM/AMD-V: VMCB architectural layout + per-vCPU state.
// Offsets are from AMD APM Vol.2, Appendix B. Every used field is guarded by
// C_ASSERT: an ABI drift here turns into a build failure, never a bad VMRUN.
// ============================================================================
#ifndef SVM_H
#define SVM_H

#include "core/hvcore_types.h"
#include "abi/hvcore_base.h"
#include "hvdef.h"
#include "hardware/hv_hal.h"
#include "hv_svm_bits.h"
#include "svm/svm_runtime_api.h"

typedef struct _NPT_SHADOW_VCPU_STATE NPT_SHADOW_VCPU_STATE,
    *PNPT_SHADOW_VCPU_STATE;

// CPUID
#define CPUID_AMD_EXT_FEATURES      0x80000001
#define CPUID_AMD_SVM_REVISION      0x8000000A
#define CPUID_AMD_SEV_FEATURES      0x8000001F
#define CPUID_AMD_ECX_SVM           (1U << 2)
#define CPUID_AMD_EDX_NPT           (1U << 0)
#define CPUID_AMD_EDX_NRIPS         (1U << 3)

// MSRs
#define MSR_IA32_TSC               0x00000010
#define MSR_IA32_APIC_BASE         0x0000001B
#define MSR_AMD_EFER                0xC0000080
#define EFER_SVME                   (1ULL << 12)
#define MSR_AMD_VM_CR               0xC0010114
#define VM_CR_SVME_DISABLE          (1ULL << 4)
#define MSR_AMD_IGNNE               0xC0010115
#define MSR_AMD_SMM_CTL             0xC0010116
#define MSR_AMD_VM_HSAVE_PA         0xC0010117
#define MSR_AMD_SVM_KEY_MSR         0xC0010118
#define MSR_AMD_SEV_STATUS          0xC0010131
#define MSR_K7_HWCR                 0xC0010015
#define HWCR_SVM_LOCK               (1ULL << 16)

// VMCB intercepts / exits (AMD APM Appendix B/C)
#define SVM_INTERCEPT1_CR_READ      (1U << 0)   // bit 0 = intercept CR0/2/3/4/8 reads
#define SVM_INTERCEPT1_CR_WRITE     (1U << 1)   // bit 1 = intercept CR0/2/3/4/8 writes
#define SVM_INTERCEPT1_DR_READ      (1U << 2)   // bit 2 = intercept DR0-7 reads
#define SVM_INTERCEPT1_DR_WRITE     (1U << 3)   // bit 3 = intercept DR0-7 writes
#define SVM_INTERCEPT1_CPUID        (1U << 18)
#define SVM_INTERCEPT1_HLT          (1U << 24)
#define SVM_HV_HCALL_FLUSH          0x4846564D4D434C31ULL  // 'HVMMCL1' — hypercall flush (P3-T)
#define SVM_HV_HCALL_EJECT          0x00314A454D4D5648ULL  // 'HVMMEJ1' — eject residente (Fase R1)
#define SVM_INTERCEPT1_IOIO_PROT    (1U << 27)  // IO permission map (IOPM)
#define SVM_INTERCEPT1_MSR_PROT     (1U << 28)  // habilita o MSRPM (sem ele o mapa é ignorado)
#define SVM_INTERCEPT2_VMRUN        (1U << 0)  // mandatory for valid guest state
#define SVM_INTERCEPT2_VMMCALL      (1U << 1)
#define SVM_INTERCEPT2_VMLOAD       (1U << 2)
#define SVM_INTERCEPT2_VMSAVE       (1U << 3)
#define SVM_INTERCEPT2_STGI         (1U << 4)
#define SVM_INTERCEPT2_CLGI         (1U << 5)
#define SVM_INTERCEPT2_SKINIT       (1U << 6)
#define SVM_INTERCEPT2_RDTSCP       (1U << 7)
#define SVM_INTERCEPT2_ICEBP        (1U << 8)
#define SVM_INTERCEPT2_WBINVD       (1U << 9)
#define SVM_INTERCEPT2_MONITOR      (1U << 10)
#define SVM_INTERCEPT2_MWAIT        (1U << 11)
#define SVM_INTERCEPT2_MWAITX       (1U << 12)
#define SVM_INTERCEPT2_INVLPGA      (1U << 13)
#define SVM_EXIT_INTR               0x60ULL
#define SVM_EXIT_CPUID              0x72ULL
#define SVM_EXIT_IOIO               0x7BULL
#define SVM_EXIT_MSR                0x7CULL
#define SVM_EXIT_VMRUN              0x80ULL
#define SVM_EXIT_VMMCALL            0x81ULL
#define SVM_EXIT_VMLOAD             0x82ULL
#define SVM_EXIT_VMSAVE             0x83ULL
#define SVM_EXIT_STGI               0x84ULL
#define SVM_EXIT_CLGI               0x85ULL
#define SVM_EXIT_SKINIT             0x87ULL
#define SVM_EXIT_RSM                0x88ULL
#define SVM_EXIT_NPF                0x400ULL
#define SVM_EXIT_HLT                0x78ULL
#define SVM_EXIT_EXCEPTION_DB       0x41ULL
#define SVM_EXIT_EXCEPTION_PF       0x4EULL  // 0x40 + vector 14 (#PF)
#define SVM_INTERCEPT_EXC_DB        (1U << 1)

// Exception bitmap bits for VMCB.InterceptExceptions
#define SVM_EXCPT_DE                0
#define SVM_EXCPT_DB                1
#define SVM_EXCPT_NMI               2
#define SVM_EXCPT_BP                3
#define SVM_EXCPT_OF                4
#define SVM_EXCPT_BR                5
#define SVM_EXCPT_UD                6
#define SVM_EXCPT_NM                7
#define SVM_EXCPT_DF                8
#define SVM_EXCPT_CS_OVERRUN        9
#define SVM_EXCPT_TS                10
#define SVM_EXCPT_NP                11
#define SVM_EXCPT_SS                12
#define SVM_EXCPT_GP                13
#define SVM_EXCPT_PF                14
#define SVM_EXCPT_MF                16
#define SVM_EXCPT_AC                17
#define SVM_EXCPT_MC                18
#define SVM_EXCPT_XF                19

#define SVM_EXIT_INVALID            (~0ULL)
// VMCB.TlbControl (AMD APM Vol.2 Appendix B): 3-bit field at offset 0x5C.
// 0x01 = flush entire TLB (all ASIDs).  Strongest, safest; use after NPT PTE
// modifications to avoid stale nested-TLB / page-walk cache entries.
// 0x03 = flush this ASID including global entries.  Used historically, but on
// Zen5/Genoa/Turin it has been observed to leave stale entries under NPT.
// 0x07 = flush this ASID non-global entries only.  NEVER use for NPT shadow.
#define SVM_TLB_FLUSH_ENTIRE        0x01  // flush entire TLB, all ASIDs
#define SVM_TLB_FLUSH_ASID          0x03  // flush current ASID incl. globals
#define SVM_TLB_FLUSH_GUEST         0x03  // historical alias (= SVM_TLB_FLUSH_ASID)
#define SVM_TLB_FLUSH_ALL           0x07  // NON-GLOBAL only; DO NOT USE for NPT
#define SVM_MSRPM_SIZE              (2U * PAGE_SIZE)
#define SVM_IOPM_SIZE               (3U * PAGE_SIZE)

// Worker/launch codes reserved for AMD backend.
#define SVM_WORKER_NO_PRIVATE       9
#define SVM_WORKER_BAD_PAGE         10
#define SVM_WORKER_ROOT_VERIFY      11
#define SVM_WORKER_STEP1_ONLY       12
#define SVM_WORKER_VMRUN_INVALID    13
#define SVM_WORKER_UNEXPECTED_EXIT  14
#define SVM_WORKER_STAGED_LIMIT     15

#define SVM_LAUNCH_STEP1_PROBE      0xB101
#define SVM_LAUNCH_BAD_ALIGNMENT    0xB102
#define SVM_LAUNCH_ROOT_MISMATCH    0xB103
#define SVM_LAUNCH_STAGED_LIMIT     0xB104
#define SVM_LAUNCH_BAD_CS           0xB105
#define SVM_LAUNCH_BAD_SS           0xB106
#define SVM_LAUNCH_RESTORE_HSAVE_FAILED  0xB107
#define SVM_LAUNCH_RESTORE_EFER_FAILED   0xB108
#define SVM_LAUNCH_RESTORE_CR3_INVALID   0xB109
#define SVM_LAUNCH_RESTORE_CR3_FAILED    0xB10A
#define SVM_LAUNCH_PROBE_OK         0xB1F0

#define SVM_ACTION_LAUNCH_FAIL      3
#define SVM_ACTION_NATIVE_RETURN    4
#define SVM_ACTION_PROBE_RETURN     5

typedef enum _SVM_RESTORE_STATUS {
    SvmRestoreSuccess = 0,
    SvmRestoreInvalidArgument = 1,
    SvmRestoreInvalidHostCr3 = 2,
    SvmRestoreCr3Mismatch = 3,
    SvmRestoreCr3RepairFailed = 4,
    SvmRestoreHsaveFailed = 5,
    SvmRestoreEferFailed = 6
} SVM_RESTORE_STATUS;

#pragma pack(push, 1)
typedef struct _SVM_SEGMENT {
    UINT16 Selector;
    UINT16 Attributes;
    UINT32 Limit;
    UINT64 Base;
} SVM_SEGMENT, *PSVM_SEGMENT;

typedef struct _SVM_VMCB_CONTROL {
    UINT32 InterceptCr;                 // 000h
    UINT32 InterceptDr;                 // 004h
    UINT32 InterceptExceptions;         // 008h
    UINT32 InterceptMisc1;              // 00Ch
    UINT32 InterceptMisc2;              // 010h
    UCHAR  Reserved014[0x3C - 0x14];
    UINT16 PauseFilterThreshold;        // 03Ch
    UINT16 PauseFilterCount;            // 03Eh
    UINT64 IopmBasePa;                  // 040h
    UINT64 MsrpmBasePa;                 // 048h
    UINT64 TscOffset;                   // 050h
    UINT32 GuestAsid;                   // 058h
    UCHAR  TlbControl;                  // 05Ch
    UCHAR  Reserved05D[3];
    UINT64 VirtualInterrupt;            // 060h
    UINT64 InterruptShadow;             // 068h
    UINT64 ExitCode;                    // 070h
    UINT64 ExitInfo1;                   // 078h
    UINT64 ExitInfo2;                   // 080h
    UINT64 ExitIntInfo;                 // 088h
    UINT64 NpEnable;                    // 090h
    UCHAR  Reserved098[0xA8 - 0x98];
    UINT64 EventInj;                    // 0A8h
    UINT64 NestedCr3;                   // 0B0h
    UINT64 LbrControl;                  // 0B8h
    UINT32 CleanBits;                   // 0C0h
    UINT32 Reserved0C4;
    UINT64 NextRip;                     // 0C8h
    UCHAR  InstructionBytes[16];        // 0D0h
    UCHAR  Reserved0E0[0x400 - 0xE0];
} SVM_VMCB_CONTROL, *PSVM_VMCB_CONTROL;

typedef struct _SVM_VMCB_STATE {
    SVM_SEGMENT Es;                     // 000h (VMCB 400h)
    SVM_SEGMENT Cs;                     // 010h
    SVM_SEGMENT Ss;                     // 020h
    SVM_SEGMENT Ds;                     // 030h
    SVM_SEGMENT Fs;                     // 040h
    SVM_SEGMENT Gs;                     // 050h
    SVM_SEGMENT Gdtr;                   // 060h
    SVM_SEGMENT Ldtr;                   // 070h
    SVM_SEGMENT Idtr;                   // 080h
    SVM_SEGMENT Tr;                     // 090h
    UCHAR  Reserved0A0[0xCB - 0xA0];
    UCHAR  Cpl;                         // 0CBh
    UINT32 Reserved0CC;
    UINT64 Efer;                        // 0D0h
    UCHAR  Reserved0D8[0x148 - 0xD8];
    UINT64 Cr4;                         // 148h
    UINT64 Cr3;                         // 150h
    UINT64 Cr0;                         // 158h
    UINT64 Dr7;                         // 160h
    UINT64 Dr6;                         // 168h
    UINT64 Rflags;                      // 170h
    UINT64 Rip;                         // 178h
    UCHAR  Reserved180[0x1D8 - 0x180];
    UINT64 Rsp;                         // 1D8h
    UCHAR  Reserved1E0[0x1F8 - 0x1E0];
    UINT64 Rax;                         // 1F8h
    UINT64 Star;                        // 200h
    UINT64 Lstar;                       // 208h
    UINT64 Cstar;                       // 210h
    UINT64 Sfmask;                      // 218h
    UINT64 KernelGsBase;                // 220h
    UINT64 SysenterCs;                  // 228h
    UINT64 SysenterEsp;                 // 230h
    UINT64 SysenterEip;                 // 238h
    UINT64 Cr2;                         // 240h
    UCHAR  Reserved248[0x268 - 0x248];
    UINT64 GPat;                        // 268h
    UINT64 DbgCtl;                      // 270h
    UCHAR  Reserved278[0xC00 - 0x278];
} SVM_VMCB_STATE, *PSVM_VMCB_STATE;

typedef struct _SVM_VMCB {
    SVM_VMCB_CONTROL Control;
    SVM_VMCB_STATE   State;
} SVM_VMCB, *PSVM_VMCB;
#pragma pack(pop)

C_ASSERT(sizeof(SVM_SEGMENT) == 16);
C_ASSERT(sizeof(SVM_VMCB_CONTROL) == 0x400);
C_ASSERT(sizeof(SVM_VMCB_STATE) == 0xC00);
C_ASSERT(sizeof(SVM_VMCB) == PAGE_SIZE);
C_ASSERT(FIELD_OFFSET(SVM_VMCB, State) == 0x400);
C_ASSERT(FIELD_OFFSET(SVM_VMCB, Control.TscOffset) == 0x50);
C_ASSERT(FIELD_OFFSET(SVM_VMCB, Control.ExitCode) == 0x70);
C_ASSERT(FIELD_OFFSET(SVM_VMCB, Control.NextRip) == 0xC8);
C_ASSERT(FIELD_OFFSET(SVM_VMCB, State.Rip) == 0x578);
C_ASSERT(FIELD_OFFSET(SVM_VMCB, State.Rsp) == 0x5D8);
C_ASSERT(FIELD_OFFSET(SVM_VMCB, State.Rax) == 0x5F8);

// Phase C VMEXIT profiling is deliberately finite.  The VMEXIT path is the
// sole writer for each vCPU and publishes a sample only after T3 is complete.
#define SVM_PROFILE_SAMPLE_LIMIT 256U
#define SVM_PROFILE_SAMPLES_OFFSET 64U
#define SVM_PROFILE_INVALID_INDEX 0xFFFFFFFFU

typedef struct DECLSPEC_ALIGN(32) _SVM_PROFILE_SAMPLE {
    UINT64 T0;
    UINT64 T1;
    UINT64 T2;
    UINT64 T3;
} SVM_PROFILE_SAMPLE, *PSVM_PROFILE_SAMPLE;

typedef struct DECLSPEC_ALIGN(64) _SVM_PROFILE_BUFFER {
    volatile LONG PublishedCount;
    ULONG Capacity;
    ULONG Reserved[14];
    SVM_PROFILE_SAMPLE Samples[SVM_PROFILE_SAMPLE_LIMIT];
} SVM_PROFILE_BUFFER, *PSVM_PROFILE_BUFFER;

typedef struct _SVM_FAILURE_RECORD {
    volatile LONG Valid;
    UINT32 Reason;
    UINT32 Action;
    UINT32 Reserved;
    UINT64 ExitCode;
    UINT64 ExitInfo1;
    UINT64 ExitInfo2;
    UINT64 GuestRip;
} SVM_FAILURE_RECORD, *PSVM_FAILURE_RECORD;

// Immutable between SvmRootEnter and native restoration.  The policy is built
// at PASSIVE_LEVEL from the active profile so the hot path never dereferences
// global configuration state.
typedef struct _SVM_FAST_POLICY {
    UINT32 Mode;
    UINT32 MsrRuleCount;
    UINT32 CpuidRuleCount;
    UINT32 Reserved;
    HVLAB_MSR_RULE MsrRules[HVLAB_CONFIG_MAX_MSR_RULES];
    HVLAB_CPUID_RULE CpuidRules[HVLAB_CONFIG_MAX_CPUID_RULES];
} SVM_FAST_POLICY, *PSVM_FAST_POLICY;

#define HV_MSR_TSC_POLICY_VERSION 1U
typedef struct _HV_MSR_TSC_POLICY {
    UINT32 Version;
    UINT32 Size;
    UINT64 Generation;
    INT64 TscOffset;
    UINT32 Flags;
    UINT32 Reserved;
} HV_MSR_TSC_POLICY, *PHV_MSR_TSC_POLICY;
C_ASSERT(sizeof(HV_MSR_TSC_POLICY) == 32);

// Immutable metadata at the top of the dedicated host stack.  MASM owns the
// matching offsets; C_ASSERTs below make descriptor drift a build failure.
typedef struct _SVM_HOST_DESCRIPTOR {
    UINT64 VmcbPa;
    PVCPU Vcpu;
    PSVM_PROFILE_BUFFER Profile;
    UINT64 Reserved;
} SVM_HOST_DESCRIPTOR, *PSVM_HOST_DESCRIPTOR;

C_ASSERT(sizeof(SVM_PROFILE_SAMPLE) == 32);
C_ASSERT(FIELD_OFFSET(SVM_PROFILE_BUFFER, PublishedCount) == 0);
C_ASSERT(FIELD_OFFSET(SVM_PROFILE_BUFFER, Capacity) == 4);
C_ASSERT(FIELD_OFFSET(SVM_PROFILE_BUFFER, Samples) == SVM_PROFILE_SAMPLES_OFFSET);
C_ASSERT(sizeof(SVM_HOST_DESCRIPTOR) == 32);
C_ASSERT(FIELD_OFFSET(SVM_HOST_DESCRIPTOR, VmcbPa) == 0);
C_ASSERT(FIELD_OFFSET(SVM_HOST_DESCRIPTOR, Vcpu) == 8);
C_ASSERT(FIELD_OFFSET(SVM_HOST_DESCRIPTOR, Profile) == 16);

typedef struct _SVM_VCPU {
    PSVM_VMCB Vmcb;
    UINT64 VmcbPa;
    PVOID  HostSave;
    UINT64 HostSavePa;
    PEPT_STATE Npt;                       // B4: 1 vCPU = 1 NPT (espelho do EPT)
    PVOID  Msrpm;                         // B3: MSR permission map (16KB contíguo)
    UINT64 MsrpmPa;
    PVOID  Iopm;                          // 3 páginas fisicamente contíguas
    UINT64 IopmPa;
    UINT64 OriginalEfer;
    UINT64 OriginalHsavePa;
    // Adjudicacao SOL #3: DR0-3/DR6/DR7 NAO estao no HSAVE nem no VMCB.
    // Sem restore no eject, o Windows nativo herda DRs do ultimo guest
    // (ACs/jogos armam HW breakpoints) -> #DB arbitrario minutos depois.
    UINT64 HostDr0, HostDr1, HostDr2, HostDr3, HostDr6, HostDr7;
    UINT64 LastExitCode;
    UINT64 VmrunCount;
    UINT64 VmexitCount;
    UINT64 CpuidExitCount;
    UINT64 VmcallExitCount;
    UINT64 InitialRip;
    UINT64 InitialRsp;
    UINT64 InitialEfer;
    UINT64 InitialCsAttrib;
    UINT64 HostCr3;
    // FIX-R0(b): escrita cross-CPU proibida em area de controle de CPU
    // residente. Config apply marca dirty; o proprio vCPU consome no proximo
    // exit (rebuild do MSRPM local, sem concorrente).
    volatile LONG MsrpmDirty;
    UINT32 LastRestoreStatus;
    UINT32 RestorePad;
    UINT64 ShadowResumeGpa;               // Stage C: página com swap em voo (0=nenhuma)
    UINT64 ShadowSwaps;                   // invariante: == ShadowRestores
    UINT64 ShadowRestores;
    UINT64 MmioStepT0;                    // Est.1: TSC do #NPF MMIO (latência do acesso)
    UINT64 MmioStepGpas[4];               // Est.1: páginas liberadas p/ single-step (0=livre)
    UINT32 MmioStepCount;
    UINT32 MmioStepPad;
    INT64  DynamicTscOffset;
    UINT64 TscRatio;
    UINT64 ShadowEfer;
    UINT64 ShadowApicBase;
    UINT64 ShadowVmCr;
    // Cache PASSIVE do HWCR nativo (capturado no vCPU prep). O exit path NAO
    // pode rdmsr: SEH nao despacha sobre a stack de vmexit (qualquer #GP ai =
    // 0x139 FAST_FAIL_INCORRECT_STACK — dump 102026-8062-01).
    UINT64 ShadowHwcr;
    UINT64 MsrTscGeneration;
    volatile LONG64 MsrReadCount;
    volatile LONG64 MsrWriteCount;
    volatile LONG64 TscWriteCount;
    UINT64 LastGuestTsc;
    UINT32 LastPciCf8;        // PCI config address latch for SVM I/O intercept
    BOOLEAN Nrips;
    BOOLEAN RootActive;
    UCHAR Reserved[6];

    PVOID ProfileAllocation;
    PSVM_PROFILE_BUFFER Profile;
    SVM_FAILURE_RECORD Failure;
    SVM_FAST_POLICY FastPolicy;

    // NPT Shadowing State (per-vCPU)
    PNPT_SHADOW_VCPU_STATE NptShadowState;
    BOOLEAN MtfArmed;       // Single-step for exec intercept

    // Fase R1: quando != 0, SvmPrepareLaunch usa o guestRip do caller
    // (SvmGuestEntry — continuacao residente) em vez do stub probe VMMCALL.
    UINT32 ResidentLaunch;
    // Fase R1: != 0 enquanto o CPU esta residente (apos launch residente ate
    // o native return do eject). Exit irrecuperavel nesse estado NAO pode
    // restaurar o frame de launch (o worker ja voltou) — vira bugcheck.
    UINT32 ResidentActive;

    // Generic MSR identity rules copied from the active HIC profile at
    // PASSIVE_LEVEL.  The VMEXIT hot path applies these instead of touching
    // the global identity profile.
    ULONG IdentityMsrRuleCount;
    HVLAB_IDENTITY_MSR_RULE IdentityMsrRules[HVLAB_IDENTITY_MAX_MSR_RULES];

    // CPUID stealth: cache of the last valid leaf result. Hypervisor/invalid
    // leaves (0x40000000+) return the last valid values instead of exposing
    // synthetic vendor strings or zero-fill artifacts.
    UINT32 LastValidCpuid[4];
    BOOLEAN LastValidCpuidInitialized;
    UCHAR Reserved2[3];

    // NESTED_PROBE (Fase 5 etapa 1): shadow CRU dos MSRs SVM do guest.
    // NUNCA aplicado ao hardware (VM_CR.LOCK trava SVM ate reboot; HSAVE_PA
    // desalinhado/estranho = #GP real ou corrupcao do state-save do host).
    // So tem efeito com /DNESTED_PROBE_ENABLE=1; sem o gate, zerados/inertes.
    UINT64 ProbeShadowVmCr;    // init 0; RDMSR devolve o que o guest escreveu
    UINT64 ProbeShadowHsavePa; // init 0; idem
    LONG   ProbeVmrunCount;    // VMRUNs interceptados neste vCPU
    LONG   ProbeReserved;
} SVM_VCPU, *PSVM_VCPU;

#define SVM_PRIV(v) ((PSVM_VCPU)(v)->BackendPrivate)

VOID SvmShadowArmSelfProtectMsrpm(_In_ PVOID msrpm);

// Set/clear read/write intercept bits for a given MSR in the MSRPM bitmap
BOOLEAN SvmSetMsrIntercept(
    _Inout_ PUCHAR bitmap,
    _In_ UINT32 msr,
    _In_ BOOLEAN interceptRead,
    _In_ BOOLEAN interceptWrite);

VOID SvmBuildMsrpm(
    _Out_writes_bytes_(0x4000) PVOID msrpm,
    _In_reads_opt_(identityMsrRuleCount) const HVLAB_IDENTITY_MSR_RULE* identityMsrRules,
    _In_ ULONG identityMsrRuleCount);
NTSTATUS SvmRebuildMsrpmForAllVcpus(
    _In_ const HVLAB_CONFIG_PROFILE* profile);

// Copy the active HIC identity MSR rules into SVM vCPU-local storage.
// Must be called at PASSIVE_LEVEL while the identity profile is stable.
VOID HvIdentityCopyMsrRulesForSvm(
    _Out_writes_(HVLAB_IDENTITY_MAX_MSR_RULES) HVLAB_IDENTITY_MSR_RULE* rules,
    _Out_ PULONG count);

VOID HvPhaseDReadMsrTscPolicy(_Out_ PHV_MSR_TSC_POLICY policy);
VOID SvmPhaseDQuery(_Inout_ PHVLAB_MSR_TSC_RESULT result);
VOID SvmPhaseDResetCounters(VOID);
UINT64 HvHalReadTscOffset(_In_ INT64 offset);
INT64 HvHalComputeTscOffset(_In_ UINT64 hostTsc, _In_ UINT64 guestTsc);

// Fase R1 — residencia
BOOLEAN SvmAsmEject(_In_ PVCPU vcpu);       // svm_arch.asm: VMMCALL com magic de eject
VOID SvmArmResidentLaunch(_In_ PVCPU vcpu); // svm_phaseC.c: proxima Launch usa SvmGuestEntry

#endif // SVM_H
