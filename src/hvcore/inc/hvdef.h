// ============================================================================
// hvdef.h — encodings VMX/EPT/MSR (Intel SDM Vol. 3C, Apêndice A)
// Somente constantes e tipos POD. Sem lógica.
// ============================================================================
#pragma once

#include <ntddk.h>

// ---------------------------------------------------------------------------
// MSRs
// ---------------------------------------------------------------------------
#define MSR_IA32_TSC                 0x00000010
#define MSR_IA32_TSC_ADJUST          0x0000003B
#define MSR_IA32_FEATURE_CONTROL     0x0000003A
#define MSR_IA32_SYSENTER_CS         0x00000174
#define MSR_IA32_SYSENTER_ESP        0x00000175
#define MSR_IA32_SYSENTER_EIP        0x00000176
#define MSR_IA32_DEBUGCTL            0x000001D9
#define MSR_IA32_PAT                 0x00000277
#define MSR_IA32_PERF_GLOBAL_CTRL    0x0000038F

#define MSR_IA32_VMX_BASIC           0x00000480
#define MSR_IA32_VMX_PINBASED_CTLS   0x00000481
#define MSR_IA32_VMX_PROCBASED_CTLS  0x00000482
#define MSR_IA32_VMX_EXIT_CTLS       0x00000483
#define MSR_IA32_VMX_ENTRY_CTLS      0x00000484
#define MSR_IA32_VMX_MISC            0x00000485
#define MSR_IA32_VMX_PROCBASED_CTLS2 0x0000048B
#define MSR_IA32_VMX_EPT_VPID_CAP    0x0000048C
#define MSR_IA32_VMX_TRUE_PINBASED   0x0000048D
#define MSR_IA32_VMX_TRUE_PROCBASED  0x0000048E
#define MSR_IA32_VMX_TRUE_EXIT       0x0000048F
#define MSR_IA32_VMX_TRUE_ENTRY      0x00000490

#define MSR_IA32_EFER                0xC0000080
#define MSR_IA32_STAR                0xC0000081
#define MSR_IA32_LSTAR               0xC0000082
#define MSR_IA32_CSTAR               0xC0000083
#define MSR_IA32_SFMASK              0xC0000084
#define MSR_IA32_FS_BASE             0xC0000100
#define MSR_IA32_GS_BASE             0xC0000101
#define MSR_IA32_KERNEL_GS_BASE      0xC0000102
#define MSR_IA32_TSC_AUX             0xC0000103

// FEATURE_CONTROL bits
#define FEATURE_CONTROL_LOCK         (1ULL << 0)
#define FEATURE_CONTROL_VMXON_OUTSIDE_SMX (1ULL << 2)

// CR4
#define CR4_VMXE                     (1ULL << 13)

// CPUID.1:ECX
#define CPUID_ECX_VMX                (1U << 5)
#define CPUID_ECX_HYPERVISOR         (1U << 31)

// ---------------------------------------------------------------------------
// VMX_BASIC
// ---------------------------------------------------------------------------
#define VMX_BASIC_TRUE_CONTROLS       (1ULL << 55)
#define VMX_BASIC_VMCS_SIZE_MASK      (0x1FFFULL << 32)
#define VMX_BASIC_MEMTYPE_MASK        (0xFULL << 50)
#define VMX_BASIC_MEMTYPE_WB          (6ULL << 50)

// ---------------------------------------------------------------------------
// IA32_VMX_EPT_VPID_CAP (verificado contra SDM Ap. A.10)
// ---------------------------------------------------------------------------
#define EPT_CAP_EXEC_ONLY            (1ULL << 0)
#define EPT_CAP_WALK_LENGTH_4        (1ULL << 6)
#define EPT_CAP_MEMTYPE_UC           (1ULL << 8)
#define EPT_CAP_MEMTYPE_WB           (1ULL << 14)
#define EPT_CAP_PDE_2MB              (1ULL << 16)
#define EPT_CAP_PDPTE_1GB            (1ULL << 17)
#define EPT_CAP_INVEPT               (1ULL << 20)
#define EPT_CAP_AD_FLAGS             (1ULL << 21)
#define EPT_CAP_INVEPT_SINGLE         (1ULL << 25)
#define EPT_CAP_INVEPT_ALL            (1ULL << 26)

// ---------------------------------------------------------------------------
// EPT
// ---------------------------------------------------------------------------
#define EPT_READ                     (1ULL << 0)
#define EPT_WRITE                    (1ULL << 1)
#define EPT_EXEC                     (1ULL << 2)
#define EPT_MT_UC                    (0ULL << 3)
#define EPT_MT_WB                    (6ULL << 3)
#define EPT_LARGE_PAGE               (1ULL << 7)
#define EPT_PAT_4K                   (1ULL << 7)   // PAT bit em PTE 4KB
#define EPT_PAT_2MB                  (1ULL << 12)  // PAT bit em PDE 2MB
#define EPT_PRESENT                  (EPT_READ | EPT_WRITE | EPT_EXEC)

#define EPTP_MT_WB                   6ULL          // bits 0-2
#define EPTP_WALK4                   (3ULL << 3)   // walk length - 1

#define INVEPT_SINGLE_CONTEXT        1ULL
#define INVEPT_ALL_CONTEXTS          2ULL

typedef struct _INVEPT_DESCRIPTOR {
    UINT64 Eptp;
    UINT64 Reserved;
} INVEPT_DESCRIPTOR, *PINVEPT_DESCRIPTOR;

// Qualificação de EPT violation
#define EPT_QUAL_READ                (1ULL << 0)
#define EPT_QUAL_WRITE               (1ULL << 1)
#define EPT_QUAL_EXEC                (1ULL << 2)
#define EPT_QUAL_GPA_VALID           (1ULL << 4)

// ---------------------------------------------------------------------------
// VMCS field encodings (16-bit)
// ---------------------------------------------------------------------------
#define VMCS_GUEST_ES_SELECTOR       0x00000800
#define VMCS_GUEST_CS_SELECTOR       0x00000802
#define VMCS_GUEST_SS_SELECTOR       0x00000804
#define VMCS_GUEST_DS_SELECTOR       0x00000806
#define VMCS_GUEST_FS_SELECTOR       0x00000808
#define VMCS_GUEST_GS_SELECTOR       0x0000080A
#define VMCS_GUEST_LDTR_SELECTOR     0x0000080C
#define VMCS_GUEST_TR_SELECTOR       0x0000080E
#define VMCS_HOST_ES_SELECTOR        0x00000C00
#define VMCS_HOST_CS_SELECTOR        0x00000C02
#define VMCS_HOST_SS_SELECTOR        0x00000C04
#define VMCS_HOST_DS_SELECTOR        0x00000C06
#define VMCS_HOST_FS_SELECTOR        0x00000C08
#define VMCS_HOST_GS_SELECTOR        0x00000C0A
#define VMCS_HOST_TR_SELECTOR        0x00000C0C
#define VMCS_CTRL_VPID               0x00000000

// VMCS (32-bit) — controles
#define VMCS_CTRL_PIN_BASED          0x00004000
#define VMCS_CTRL_PROC_BASED         0x00004002
#define VMCS_CTRL_EXCEPTION_BITMAP   0x00004004
#define VMCS_CTRL_PF_ERROR_MASK      0x00004006
#define VMCS_CTRL_PF_ERROR_MATCH     0x00004008
#define VMCS_CTRL_CR3_TARGET_COUNT   0x0000400A
#define VMCS_CTRL_EXIT               0x0000400C
#define VMCS_CTRL_EXIT_MSR_STORE_CNT 0x0000400E
#define VMCS_CTRL_EXIT_MSR_LOAD_CNT  0x00004010
#define VMCS_CTRL_ENTRY              0x00004012
#define VMCS_CTRL_ENTRY_MSR_LOAD_CNT 0x00004014
#define VMCS_CTRL_ENTRY_INTR_INFO    0x00004016
#define VMCS_CTRL_ENTRY_EXCEPT_ERROR 0x00004018
#define VMCS_CTRL_ENTRY_INSTR_LEN    0x0000401A
#define VMCS_CTRL_TPR_THRESHOLD      0x0000401C
#define VMCS_CTRL_SECONDARY_PROC     0x0000401E

// VMCS (32-bit) — read-only
#define VMCS_VM_INSTRUCTION_ERROR    0x00004400
#define VMCS_EXIT_REASON             0x00004402
#define VMCS_EXIT_INTR_INFO          0x00004404
#define VMCS_EXIT_INTR_ERROR_CODE    0x00004406
#define VMCS_IDT_VECTORING_INFO      0x00004408
#define VMCS_IDT_VECTORING_ERROR     0x0000440A
#define VMCS_EXIT_INSTRUCTION_LEN    0x0000440C
#define VMCS_EXIT_INSTRUCTION_INFO   0x0000440E

// VMCS (32-bit) — guest
#define VMCS_GUEST_ES_LIMIT          0x00004800
#define VMCS_GUEST_CS_LIMIT          0x00004802
#define VMCS_GUEST_SS_LIMIT          0x00004804
#define VMCS_GUEST_DS_LIMIT          0x00004806
#define VMCS_GUEST_FS_LIMIT          0x00004808
#define VMCS_GUEST_GS_LIMIT          0x0000480A
#define VMCS_GUEST_LDTR_LIMIT        0x0000480C
#define VMCS_GUEST_TR_LIMIT          0x0000480E
#define VMCS_GUEST_GDTR_LIMIT        0x00004810
#define VMCS_GUEST_IDTR_LIMIT        0x00004812
#define VMCS_GUEST_ES_AR             0x00004814
#define VMCS_GUEST_CS_AR             0x00004816
#define VMCS_GUEST_SS_AR             0x00004818
#define VMCS_GUEST_DS_AR             0x0000481A
#define VMCS_GUEST_FS_AR             0x0000481C
#define VMCS_GUEST_GS_AR             0x0000481E
#define VMCS_GUEST_LDTR_AR           0x00004820
#define VMCS_GUEST_TR_AR             0x00004822
#define VMCS_GUEST_INTERRUPTIBILITY  0x00004824
#define VMCS_GUEST_ACTIVITY_STATE    0x00004826
#define VMCS_GUEST_SMBASE            0x00004828
#define VMCS_GUEST_SYSENTER_CS       0x0000482A
#define VMCS_GUEST_PREEMPT_TIMER     0x0000482E

// VMCS (32-bit) — host
#define VMCS_HOST_SYSENTER_CS        0x00004C00
#define VMCS_HOST_IA32_SYSENTER_CS   0x00004C00  // alias
#define VMCS_HOST_IA32_SYSENTER_ESP  0x00006C10
#define VMCS_HOST_IA32_SYSENTER_EIP  0x00006C12
#define VMCS_HOST_IA32_STAR          0x00002C06
#define VMCS_HOST_IA32_LSTAR         0x00002C08
#define VMCS_HOST_IA32_CSTAR         0x00002C0A
#define VMCS_HOST_IA32_SFMASK        0x00002C0C
#define VMCS_HOST_IA32_KERNEL_GS_BASE 0x00002C0E
#define VMCS_HOST_IA32_PAT           0x00002C10
#define VMCS_HOST_IA32_EFER          0x00002C12

// VMCS (64-bit) — host
#define VMCS_HOST_PAT                0x00002C00
#define VMCS_HOST_EFER               0x00002C02
#define VMCS_HOST_PERF_GLOBAL_CTRL   0x00002C04
#define VMCS_HOST_SYSENTER_ESP       0x00006C10
#define VMCS_HOST_SYSENTER_EIP       0x00006C12
#define VMCS_CTRL_IO_BITMAP_A        0x00002000
#define VMCS_CTRL_IO_BITMAP_B        0x00002002
#define VMCS_CTRL_MSR_BITMAP         0x00002004
#define VMCS_CTRL_EXIT_MSR_STORE_ADDR 0x00002006
#define VMCS_CTRL_EXIT_MSR_LOAD_ADDR 0x00002008
#define VMCS_CTRL_ENTRY_MSR_LOAD_ADDR 0x0000200A
#define VMCS_CTRL_TSC_OFFSET         0x00002010
#define VMCS_CTRL_VMREAD_BITMAP      0x00002026
#define VMCS_CTRL_VMWRITE_BITMAP     0x00002028
#define VMCS_CTRL_EPTP               0x0000201A
#define VMCS_CTRL_TSC_MULTIPLIER     0x00002032

// VMCS (64-bit) — read-only
#define VMCS_GUEST_PHYSICAL_ADDRESS  0x00002400

// VMCS (64-bit) — guest
#define VMCS_GUEST_VMCS_LINK_PTR     0x00002800
#define VMCS_GUEST_DEBUGCTL          0x00002802
#define VMCS_GUEST_PAT               0x00002804
#define VMCS_GUEST_EFER              0x00002806
#define VMCS_GUEST_PERF_GLOBAL_CTRL  0x00002808

// VMCS (64-bit) — host
#define VMCS_HOST_PAT                0x00002C00
#define VMCS_HOST_EFER               0x00002C02
#define VMCS_HOST_PERF_GLOBAL_CTRL   0x00002C04

// VMCS (natural) — controles
#define VMCS_CTRL_CR0_GUEST_HOST_MASK 0x00006000
#define VMCS_CTRL_CR4_GUEST_HOST_MASK 0x00006002
#define VMCS_CTRL_CR0_READ_SHADOW     0x00006004
#define VMCS_CTRL_CR4_READ_SHADOW     0x00006006

// VMCS (natural) — read-only
#define VMCS_EXIT_QUALIFICATION      0x00006400
#define VMCS_GUEST_LINEAR_ADDRESS    0x0000640A

// VMCS (natural) — guest
#define VMCS_GUEST_CR0               0x00006800
#define VMCS_GUEST_CR3               0x00006802
#define VMCS_GUEST_CR4               0x00006804
#define VMCS_GUEST_ES_BASE           0x00006806
#define VMCS_GUEST_CS_BASE           0x00006808
#define VMCS_GUEST_SS_BASE           0x0000680A
#define VMCS_GUEST_DS_BASE           0x0000680C
#define VMCS_GUEST_FS_BASE           0x0000680E
#define VMCS_GUEST_GS_BASE           0x00006810
#define VMCS_GUEST_LDTR_BASE         0x00006812
#define VMCS_GUEST_TR_BASE           0x00006814
#define VMCS_GUEST_GDTR_BASE         0x00006816
#define VMCS_GUEST_IDTR_BASE         0x00006818
#define VMCS_GUEST_DR7               0x0000681A
#define VMCS_GUEST_RSP               0x0000681C
#define VMCS_GUEST_RIP               0x0000681E
#define VMCS_GUEST_RFLAGS            0x00006820
#define VMCS_GUEST_PENDING_DBG_EXC   0x00006822
#define VMCS_GUEST_SYSENTER_ESP      0x00006824
#define VMCS_GUEST_SYSENTER_EIP      0x00006826

// VMCS (natural) — host
#define VMCS_HOST_CR0                0x00006C00
#define VMCS_HOST_CR3                0x00006C02
#define VMCS_HOST_CR4                0x00006C04
#define VMCS_HOST_FS_BASE            0x00006C06
#define VMCS_HOST_GS_BASE            0x00006C08
#define VMCS_HOST_TR_BASE            0x00006C0A
#define VMCS_HOST_GDTR_BASE          0x00006C0C
#define VMCS_HOST_IDTR_BASE          0x00006C0E
#define VMCS_HOST_SYSENTER_ESP       0x00006C10
#define VMCS_HOST_SYSENTER_EIP       0x00006C12
#define VMCS_HOST_RSP                0x00006C14
#define VMCS_HOST_RIP                0x00006C16

// ---------------------------------------------------------------------------
// Bits dos controles
// ---------------------------------------------------------------------------
// Pin-based
#define PIN_EXT_INT_EXITING          (1U << 0)
#define PIN_NMI_EXITING              (1U << 3)
// Proc-based primários
#define CPU_BASED_NMI_WINDOW_EXITING (1U << 22)
#define CPU_BASED_ACTIVATE_IO_BITMAP (1U << 25)
#define CPU_BASED_HLT_EXITING        (1U << 7)
#define CPU_BASED_RDTSC_EXITING      (1U << 12)
#define CPU_BASED_MONITOR_TRAP_FLAG  (1U << 27)
#define CPU_BASED_ACTIVATE_MSR_BITMAP (1U << 28)
#define CPU_BASED_ACTIVATE_SECONDARY (1U << 31)
// Secundários
#define PROC2_ENABLE_VPID            (1U << 0)
#define PROC2_ENABLE_EPT             (1U << 1)
#define PROC2_ENABLE_RDTSCP          (1U << 3)
#define PROC2_ENABLE_INVPCID         (1U << 12)
#define PROC2_VMCS_SHADOWING         (1U << 14)
#define PROC2_ENABLE_XSAVES          (1U << 20)
#define PROC2_USE_TSC_SCALING        (1U << 25)
// Entry / Exit
#define VMX_ENTRY_IA32E_MODE          (1U << 9)
#define VMX_ENTRY_LOAD_IA32_PAT       (1U << 14)
#define VMX_ENTRY_LOAD_IA32_EFER      (1U << 15)
#define VMX_EXIT_HOST_ADDR_SPACE_SIZE (1U << 9)
#define VMX_EXIT_ACK_INTR_ON_EXIT     (1U << 15)
#define VMX_EXIT_SAVE_IA32_PAT        (1U << 18)
#define VMX_EXIT_LOAD_IA32_PAT        (1U << 19)
#define VMX_EXIT_SAVE_IA32_EFER       (1U << 20)
#define VMX_EXIT_LOAD_IA32_EFER       (1U << 21)

// ---------------------------------------------------------------------------
// Exit reasons
// ---------------------------------------------------------------------------
#define EXIT_REASON_EXCEPTION_NMI    0
#define EXIT_REASON_EXTERNAL_INT     1
#define EXIT_REASON_TRIPLE_FAULT     2
#define EXIT_REASON_CPUID            10
#define EXIT_REASON_RDTSC            16
#define EXIT_REASON_VMCALL           18
#define EXIT_REASON_RDMSR            31
#define EXIT_REASON_WRMSR            32
#define EXIT_REASON_MTF              37
#define EXIT_REASON_EPT_VIOLATION    48
#define EXIT_REASON_EPT_MISCONFIG    49
#define EXIT_REASON_RDTSCP           51
#define EXIT_REASON_NMI_WINDOW       8
#define EXIT_REASON_VMCLEAR          19
#define EXIT_REASON_VMLAUNCH         20
#define EXIT_REASON_VMPTRLD          21
#define EXIT_REASON_VMPTRST          22
#define EXIT_REASON_VMREAD           23
#define EXIT_REASON_VMRESUME         24
#define EXIT_REASON_VMWRITE          25
#define EXIT_REASON_VMXOFF           26
#define EXIT_REASON_VMXON            27
#define EXIT_REASON_CR_ACCESS        28
#define EXIT_REASON_DR_ACCESS        29
#define EXIT_REASON_IO_INSTRUCTION   30

// ============================================================================
// Phase 1.1: L0/R-1 Hardening - Extended MSR Definitions
// ============================================================================
// APIC
#define MSR_IA32_APIC_BASE           0x0000001B
#define MSR_IA32_PLATFORM_ID         0x00000017
#define MSR_IA32_MISC_ENABLE         0x000001A0
#define MSR_IA32_SPEC_CTRL           0x00000048
#define MSR_IA32_PRED_CMD            0x00000049

// Performance counters (0xC1-0xC8, 0x186-0x18F, 0x198-0x19F, 0x1A0-0x1A7)
#define MSR_IA32_PMC0                0x000000C1
#define MSR_IA32_PMC1                0x000000C2
#define MSR_IA32_PMC2                0x000000C3
#define MSR_IA32_PMC3                0x000000C4
#define MSR_IA32_PMC4                0x000000C5
#define MSR_IA32_PMC5                0x000000C6
#define MSR_IA32_PMC6                0x000000C7
#define MSR_IA32_PMC7                0x000000C8

#define MSR_IA32_PERFEVTSEL0         0x00000186
#define MSR_IA32_PERFEVTSEL1         0x00000187
#define MSR_IA32_PERFEVTSEL2         0x00000188
#define MSR_IA32_PERFEVTSEL3         0x00000189
#define MSR_IA32_PERFEVTSEL4         0x0000018A
#define MSR_IA32_PERFEVTSEL5         0x0000018B
#define MSR_IA32_PERFEVTSEL6         0x0000018C
#define MSR_IA32_PERFEVTSEL7         0x0000018D
#define MSR_IA32_PERFEVTSEL8         0x0000018E
#define MSR_IA32_PERFEVTSEL9         0x0000018F

#define MSR_IA32_FIXED_CTR0          0x00000309
#define MSR_IA32_FIXED_CTR1          0x0000030A
#define MSR_IA32_FIXED_CTR2          0x0000030B
#define MSR_IA32_FIXED_CTR_CTRL      0x0000038D

// TSC Deadline & X2APIC
#ifndef MSR_IA32_TSC_DEADLINE
#define MSR_IA32_TSC_DEADLINE        0x000006E0
#endif
#define MSR_IA32_X2APIC_BASE         0x00000800  // X2APIC range 0x800-0xBFF

// VMX-specific MSRs for nested
#define MSR_IA32_VMX_PROCBASED_CTLS3 0x00000492

// CR0/CR4 Fixed MSRs (Intel SDM Vol. 3C, Appendix A.7)
#define MSR_IA32_VMX_CR0_FIXED0      0x00000486
#define MSR_IA32_VMX_CR0_FIXED1      0x00000487
#define MSR_IA32_VMX_CR4_FIXED0      0x00000488
#define MSR_IA32_VMX_CR4_FIXED1      0x00000489

// Exception bitmap bits
#define EXCPT_BREAKPOINT             3
#define EXCPT_OVERFLOW               4
#define EXCPT_BOUND_RANGE            5
#define EXCPT_INVALID_OPCODE         6
#define EXCPT_DEVICE_NA              7
#define EXCPT_DOUBLE_FAULT           8
#define EXCPT_COPROCESSOR_OVERRUN    9
#define EXCPT_INVALID_TSS           10
#define EXCPT_SEGMENT_NOT_PRESENT   11
#define EXCPT_STACK_FAULT           12
#define EXCPT_GENERAL_PROTECTION    13
#define EXCPT_PAGE_FAULT            14
#define EXCPT_FP_ERROR              16
#define EXCPT_ALIGNMENT_CHECK       17
#define EXCPT_MACHINE_CHECK         18
#define EXCPT_SIMD_FP               19

// CR0/CR4 masks for L0 hardening
#define CR0_WP                       (1U << 16)
#define CR0_CD                       (1U << 29)
#define CR0_NW                       (1U << 30)
#define CR0_PG                       (1U << 31)

#define CR4_VMXE_BIT                 (1U << 13)
#define CR4_SMXE                     (1U << 14)
#define CR4_PCIDE                    (1U << 17)
#define CR4_SMEP                     (1U << 20)
#define CR4_SMAP                     (1U << 21)
#define CR4_PKE                      (1U << 22)
#define CR4_CET                      (1U << 23)
#define CR4_PKS                      (1U << 24)

// Interruption info (exit/entry)
#define INTR_TYPE_EXT_INT            0
#define INTR_TYPE_NMI                2
#define INTR_TYPE_HW_EXCEPTION       3
#define INTR_INFO_VALID              (1U << 31)
#define INTR_INFO_DELIVER_ERROR      (1U << 11)

// Guest interruptibility
#define INTERRUPTIBILITY_BLOCKING_STI (1U << 0)
#define INTERRUPTIBILITY_BLOCKING_SS  (1U << 1)
#define INTERRUPTIBILITY_BLOCKING_SMI (1U << 2)
#define INTERRUPTIBILITY_BLOCKING_NMI (1U << 3)

// Access rights (formato VMCS, após lar >> 8 & 0xF0FF)
#define SEG_AR_UNUSABLE              (1U << 16)

// RFLAGS
#define RFLAGS_RESERVED_1            (1ULL << 1)

// ---------------------------------------------------------------------------
// MSR load/store area entry
// ---------------------------------------------------------------------------
#pragma pack(push, 1)
typedef struct _VMX_MSR_ENTRY {
    UINT32 Index;
    UINT32 Reserved;
    UINT64 Value;
} VMX_MSR_ENTRY, *PVMX_MSR_ENTRY;
#pragma pack(pop)
