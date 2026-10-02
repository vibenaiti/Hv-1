// ============================================================================
// vmcs.c (backend VT-x) — capability check, VMCS init, ops da HAL (B0).
// Roda NO cpu alvo, chamada pelo worker IPI (não aloca nada em root/IPI).
// ============================================================================
#include <ntddk.h>
#include <intrin.h>
#include "hv_vmx.h"
#include "ept.h"
#include "timing_comp.h"

// ---------------------------------------------------------------------------
// vmread/vmwrite com checagem (vmwrite ruim = bug de init, falha visível)
// ---------------------------------------------------------------------------
UINT64 HvVmRead(UINT64 field)
{
    size_t v = 0;
    // MSVC: 0=VMsuccess, 1=VMfailValid, 2=VMfailInvalid.
    if (__vmx_vmread((size_t)field, &v) != 0)
        KdPrint(("HvCore: vmread falhou field=0x%llX\n", field));
    return (UINT64)v;
}

static BOOLEAN VmWrite(UINT64 field, UINT64 value)
{
    if (__vmx_vmwrite((size_t)field, (size_t)value) == 0)
        return TRUE;
    KdPrint(("HvCore: vmwrite falhou field=0x%llX value=0x%llX\n", field, value));
    return FALSE;
}

VOID HvVmWrite(UINT64 field, UINT64 value) { (VOID)VmWrite(field, value); }

// ---------------------------------------------------------------------------
// Ajuste de controle contra capability MSR (allowed-0/allowed-1).
// Escrever valor fixo funciona numa stepping e quebra em outra — sempre ajustar.
// ---------------------------------------------------------------------------
static UINT32 VmxAdjust(UINT32 ctl, UINT32 capMsr)
{
    UINT64 cap = __readmsr(capMsr);
    ctl &= (UINT32)(cap >> 32);          // allowed-1
    ctl |= (UINT32)(cap & 0xFFFFFFFF);   // must-be-1
    return ctl;
}

static BOOLEAN VmxUseTrueControls(VOID)
{
    return (__readmsr(MSR_IA32_VMX_BASIC) & VMX_BASIC_TRUE_CONTROLS) != 0;
}

// ---------------------------------------------------------------------------
// Pré-requisitos (CPUID + FEATURE_CONTROL + EPT cap). Roda uma vez (PASSIVE).
// ---------------------------------------------------------------------------
BOOLEAN VmxIsSupported(VOID)
{
    int cpuInfo[4];
    __cpuid(cpuInfo, 1);
    if (!(cpuInfo[2] & CPUID_ECX_VMX)) {
        KdPrint(("HvCore: CPUID.1:ECX.VMX=0 — VMX não suportado\n"));
        return FALSE;
    }
    UINT64 fc = __readmsr(MSR_IA32_FEATURE_CONTROL);
    if (!(fc & FEATURE_CONTROL_LOCK) || !(fc & FEATURE_CONTROL_VMXON_OUTSIDE_SMX)) {
        KdPrint(("HvCore: FEATURE_CONTROL=0x%llX — VMX travado/desabilitado (BIOS?)\n", fc));
        return FALSE;
    }
    UINT64 basic = __readmsr(MSR_IA32_VMX_BASIC);
    UINT64 vmcsSize = (basic & VMX_BASIC_VMCS_SIZE_MASK) >> 32;
    if (vmcsSize == 0 || vmcsSize > PAGE_SIZE ||
        (basic & VMX_BASIC_MEMTYPE_MASK) != VMX_BASIC_MEMTYPE_WB) {
        KdPrint(("HvCore: VMX_BASIC inválido: 0x%llX size=%llu\n", basic, vmcsSize));
        return FALSE;
    }
    UINT64 eptCap = __readmsr(MSR_IA32_VMX_EPT_VPID_CAP);
    if (!(eptCap & EPT_CAP_WALK_LENGTH_4) || !(eptCap & EPT_CAP_MEMTYPE_WB) ||
        !(eptCap & EPT_CAP_PDE_2MB) || !(eptCap & EPT_CAP_INVEPT) ||
        !(eptCap & EPT_CAP_INVEPT_SINGLE)) {
        KdPrint(("HvCore: EPT cap insuficiente: 0x%llX\n", eptCap));
        return FALSE;
    }
    // INVEPT single-context obrigatório — all-context fallback removido.
    g_Hv.InveptSingleSupported = TRUE;
    return TRUE;
}

// ---------------------------------------------------------------------------
// Captura de segmentos (lar/lsl via arch.asm; base da GDT p/ system segs)
// ---------------------------------------------------------------------------
static UINT32 SegAr(UINT16 sel)
{
    if (sel == 0)
        return SEG_AR_UNUSABLE;
    UINT64 lar = HvAsmLar(sel);
    if (lar == (UINT64)-1)
        return SEG_AR_UNUSABLE;
    return ((UINT32)(lar >> 8) & 0xF0FF);
}

static UINT32 SegLimit(UINT16 sel)
{
    if (sel == 0) return 0;
    UINT64 lsl = HvAsmLsl(sel);
    return lsl == (UINT64)-1 ? 0 : (UINT32)lsl;
}

// Base de descritor na GDT (system segs 64-bit usam 16 bytes)
static UINT64 GdtSegmentBase(UINT64 gdtBase, UINT16 sel)
{
    if (sel == 0) return 0;
    PUCHAR d = (PUCHAR)gdtBase + (sel & ~7);
    UINT64 base = (UINT64)d[2] | ((UINT64)d[3] << 8) | ((UINT64)d[4] << 16) |
                  ((UINT64)d[7] << 24);
    UCHAR type = d[5] & 0x1F;
    if (type == 0x9 || type == 0xB)     // TSS available/busy 64-bit
        base |= ((UINT64)*(UINT32*)(d + 8)) << 32;
    return base;
}

#pragma pack(push, 1)
typedef struct _HV_DTR {
    UINT16 Limit;
    UINT64 Base;
} HV_DTR;
#pragma pack(pop)

// ---------------------------------------------------------------------------
// MSR load/store: exit-store/entry-load dividem a MESMA área (round-trip do
// guest); exit-load recarrega o snapshot do host.
// Sem isso, syscall no guest salta p/ handler do host após transições.
// ---------------------------------------------------------------------------
static const UINT32 kMsrSwitchList[] = {
    MSR_IA32_STAR, MSR_IA32_LSTAR, MSR_IA32_CSTAR,
    MSR_IA32_SFMASK, MSR_IA32_KERNEL_GS_BASE, MSR_IA32_DEBUGCTL,
};
#define MSR_SWITCH_COUNT (sizeof(kMsrSwitchList) / sizeof(kMsrSwitchList[0]))

static const UINT32 kRequiredMsrs[] = {
    0x00000010, 0x0000001B, 0x0000003A, 0x00000048, 0x00000049,
    0x000001A0, 0x000001D9, 0x00000277,
    0xC0000080, 0xC0000100, 0xC0000101, 0xC0000102,
    0xC0000103, 0xC0000104,
};

static BOOLEAN VmxSetMsrIntercept(PUCHAR bitmap, UINT32 msr, BOOLEAN read,
                                  BOOLEAN write)
{
    UINT32 index;
    UINT32 readBase;
    UINT32 writeBase;

    if (msr <= 0x1FFFU) {
        index = msr;
        readBase = 0;
        writeBase = 0x800;
    } else if (msr >= 0xC0000000U && msr <= 0xC0001FFFU) {
        index = msr - 0xC0000000U;
        readBase = 0x400;
        writeBase = 0xC00;
    } else {
        return FALSE;
    }

    if (read)
        bitmap[readBase + index / 8] |= (UCHAR)(1U << (index & 7));
    if (write)
        bitmap[writeBase + index / 8] |= (UCHAR)(1U << (index & 7));
    return TRUE;
}

static VOID VmcsBuildRequiredMsrBitmap(PUCHAR bitmap)
{
    RtlZeroMemory(bitmap, PAGE_SIZE);
    for (ULONG i = 0; i < RTL_NUMBER_OF(kRequiredMsrs); ++i)
        (VOID)VmxSetMsrIntercept(bitmap, kRequiredMsrs[i], TRUE, TRUE);
    for (UINT32 msr = 0xC1; msr <= 0xC8; ++msr)
        (VOID)VmxSetMsrIntercept(bitmap, msr, TRUE, TRUE);
    for (UINT32 msr = 0x186; msr <= 0x18F; ++msr)
        (VOID)VmxSetMsrIntercept(bitmap, msr, TRUE, TRUE);
    for (UINT32 msr = 0x198; msr <= 0x19F; ++msr)
        (VOID)VmxSetMsrIntercept(bitmap, msr, TRUE, TRUE);
    for (UINT32 msr = 0x1A0; msr <= 0x1A7; ++msr)
        (VOID)VmxSetMsrIntercept(bitmap, msr, TRUE, TRUE);
}

static VOID VmxSetIoIntercept(PUCHAR bitmapA, PUCHAR bitmapB, UINT16 port)
{
    PUCHAR bitmap = port < 0x8000 ? bitmapA : bitmapB;
    UINT32 index = port < 0x8000 ? port : (UINT32)port - 0x8000U;
    bitmap[index / 8] |= (UCHAR)(1U << (index & 7));
}

static VOID VmcsBuildMsrAreas(PVCPU vcpu)
{
    PVMX_MSR_ENTRY guest = (PVMX_MSR_ENTRY)VMX_PRIV(vcpu)->MsrStoreArea;
    PVMX_MSR_ENTRY host  = (PVMX_MSR_ENTRY)VMX_PRIV(vcpu)->MsrHostArea;
    for (ULONG i = 0; i < MSR_SWITCH_COUNT; i++) {
        guest[i].Index = kMsrSwitchList[i];
        guest[i].Value = __readmsr(kMsrSwitchList[i]);  // host==guest no launch
        host[i] = guest[i];
    }
}

// ---------------------------------------------------------------------------
// VmcsInitVcpu — preenche TODOS os campos. Retorna FALSE em qualquer vmwrite
// falho (worker reporta e o start falha de forma visível).
// ---------------------------------------------------------------------------
BOOLEAN VmcsInitVcpu(PVCPU vcpu)
{
    BOOLEAN ok = TRUE;

    // ---- Controles --------------------------------------------------------
    UINT32 pinMsr  = VmxUseTrueControls() ? MSR_IA32_VMX_TRUE_PINBASED  : MSR_IA32_VMX_PINBASED_CTLS;
    UINT32 procMsr = VmxUseTrueControls() ? MSR_IA32_VMX_TRUE_PROCBASED : MSR_IA32_VMX_PROCBASED_CTLS;
    UINT32 exitMsr = VmxUseTrueControls() ? MSR_IA32_VMX_TRUE_EXIT      : MSR_IA32_VMX_EXIT_CTLS;
    UINT32 entrMsr = VmxUseTrueControls() ? MSR_IA32_VMX_TRUE_ENTRY     : MSR_IA32_VMX_ENTRY_CTLS;

    UINT32 pin  = VmxAdjust(PIN_NMI_EXITING, pinMsr);
    UINT32 proc = VmxAdjust(CPU_BASED_ACTIVATE_MSR_BITMAP |
                            CPU_BASED_RDTSC_EXITING |
                            CPU_BASED_ACTIVATE_IO_BITMAP |
                            CPU_BASED_ACTIVATE_SECONDARY, procMsr);
    // Secundários: EPT + RDTSCP + INVPCID/XSAVES (se a CPU permitir —
    // Windows x64 executa INVPCID/XSAVES no guest; sem o enable = #UD mortal).
    // VPID desabilitado até existir INVVPID completo no lifecycle.
    UINT32 sec2Wanted = PROC2_ENABLE_EPT | PROC2_ENABLE_RDTSCP;
    UINT64 sec2Cap = __readmsr(MSR_IA32_VMX_PROCBASED_CTLS2);
    if (sec2Cap & ((UINT64)PROC2_ENABLE_INVPCID << 32))
        sec2Wanted |= PROC2_ENABLE_INVPCID;
    if (sec2Cap & ((UINT64)PROC2_ENABLE_XSAVES << 32))
        sec2Wanted |= PROC2_ENABLE_XSAVES;
    if (sec2Cap & ((UINT64)PROC2_USE_TSC_SCALING << 32))
        sec2Wanted |= PROC2_USE_TSC_SCALING;
    UINT32 sec2 = VmxAdjust(sec2Wanted, MSR_IA32_VMX_PROCBASED_CTLS2);
    if (!(sec2 & PROC2_ENABLE_EPT)) {
        KdPrint(("HvCore: EPT não habilitável no secondary controls\n"));
        return FALSE;
    }
    UINT32 exitCtl = VmxAdjust(VMX_EXIT_HOST_ADDR_SPACE_SIZE |
                                VMX_EXIT_SAVE_IA32_PAT |
                                VMX_EXIT_LOAD_IA32_PAT |
                                VMX_EXIT_SAVE_IA32_EFER |
                                VMX_EXIT_LOAD_IA32_EFER, exitMsr);
    UINT32 entrCtl = VmxAdjust(VMX_ENTRY_IA32E_MODE |
                                VMX_ENTRY_LOAD_IA32_PAT |
                                VMX_ENTRY_LOAD_IA32_EFER, entrMsr);

    VMX_PRIV(vcpu)->PinControls = pin;
    VMX_PRIV(vcpu)->PrimaryControls = proc;
    VMX_PRIV(vcpu)->SecondaryControls = sec2;
    VMX_PRIV(vcpu)->EntryControls = entrCtl;
    VMX_PRIV(vcpu)->ExitControls = exitCtl;

    ok &= VmWrite(VMCS_CTRL_PIN_BASED, pin);
    ok &= VmWrite(VMCS_CTRL_PROC_BASED, proc);
    ok &= VmWrite(VMCS_CTRL_SECONDARY_PROC, sec2);
    ok &= VmWrite(VMCS_CTRL_EXIT, exitCtl);
    ok &= VmWrite(VMCS_CTRL_ENTRY, entrCtl);
    ok &= VmWrite(VMCS_CTRL_EXCEPTION_BITMAP,
                  (1U << 14) | (1U << 13) | (1U << 6) | (1U << 1) |
                  (1U << 3) | (1U << 16) | (1U << 7) | (1U << 8));
    ok &= VmWrite(VMCS_CTRL_PF_ERROR_MASK, 0);
    ok &= VmWrite(VMCS_CTRL_PF_ERROR_MATCH, 0);
    ok &= VmWrite(VMCS_CTRL_CR3_TARGET_COUNT, 0);
    UINT64 guestCr0 = __readcr0();
    UINT64 guestCr4 = __readcr4();

    // CR0/CR4 masks and shadows from FIXED0/FIXED1 MSRs (Intel SDM A.7)
    // CR0 Guest-Host Mask = bits that can differ between guest and host
    // CR0 Read Shadow = value guest sees when reading CR0
    UINT64 cr0Fixed0 = __readmsr(MSR_IA32_VMX_CR0_FIXED0);
    UINT64 cr0Fixed1 = __readmsr(MSR_IA32_VMX_CR0_FIXED1);
    UINT64 cr4Fixed0 = __readmsr(MSR_IA32_VMX_CR4_FIXED0);
    UINT64 cr4Fixed1 = __readmsr(MSR_IA32_VMX_CR4_FIXED1);

    // Bits that must be 1 in guest (from FIXED0) and must be 0 in guest (from ~FIXED1)
    // Mask = bits we allow to change = ~(FIXED0 | ~FIXED1) = FIXED1 & ~FIXED0
    UINT64 cr0Mask = cr0Fixed1 & ~cr0Fixed0;
    UINT64 cr4Mask = cr4Fixed1 & ~cr4Fixed0;

    // Read shadow = guest's current CR0/CR4 value
    ok &= VmWrite(VMCS_CTRL_CR0_GUEST_HOST_MASK, cr0Mask);
    ok &= VmWrite(VMCS_CTRL_CR4_GUEST_HOST_MASK, cr4Mask);
    ok &= VmWrite(VMCS_CTRL_CR0_READ_SHADOW, guestCr0);
    ok &= VmWrite(VMCS_CTRL_CR4_READ_SHADOW, guestCr4);
    ok &= VmWrite(VMCS_CTRL_TPR_THRESHOLD, 0);

    // ---- I/O Bitmap: intercept keyboard ports 0x60, 0x64 (Task 7 Gatekeeper) -----
    // I/O Bitmap A covers ports 0x0000-0x7FFF (each bit = 1 port, 0=pass, 1=exit)
    // We want to trap IN/OUT to ports 0x60 (keyboard data) and 0x64 (keyboard command)
    PUCHAR ioBmpA = (PUCHAR)VMX_PRIV(vcpu)->IoBitmapA;
    PUCHAR ioBmpB = (PUCHAR)VMX_PRIV(vcpu)->IoBitmapB;
    RtlZeroMemory(ioBmpA, PAGE_SIZE);
    RtlZeroMemory(ioBmpB, PAGE_SIZE);
    
    VmxSetIoIntercept(ioBmpA, ioBmpB, 0x60);
    VmxSetIoIntercept(ioBmpA, ioBmpB, 0x64);
    VmxSetIoIntercept(ioBmpA, ioBmpB, 0xCF8);
    VmxSetIoIntercept(ioBmpA, ioBmpB, 0xCFC);
    
    ok &= VmWrite(VMCS_CTRL_IO_BITMAP_A, VMX_PRIV(vcpu)->IoBitmapAPa);
    ok &= VmWrite(VMCS_CTRL_IO_BITMAP_B, VMX_PRIV(vcpu)->IoBitmapBPa);

    // ---- MSR bitmap: four architectural quadrants, read and write. ---------
    PUCHAR bmp = (PUCHAR)VMX_PRIV(vcpu)->MsrBitmap;
    VmcsBuildRequiredMsrBitmap(bmp);
    ok &= VmWrite(VMCS_CTRL_MSR_BITMAP, VMX_PRIV(vcpu)->MsrBitmapPa);

    // ---- MSR load/store ----------------------------------------------------
    VmcsBuildMsrAreas(vcpu);
    ok &= VmWrite(VMCS_CTRL_EXIT_MSR_STORE_ADDR, VMX_PRIV(vcpu)->MsrStoreAreaPa);
    ok &= VmWrite(VMCS_CTRL_EXIT_MSR_STORE_CNT, MSR_SWITCH_COUNT);
    ok &= VmWrite(VMCS_CTRL_ENTRY_MSR_LOAD_ADDR, VMX_PRIV(vcpu)->MsrStoreAreaPa);
    ok &= VmWrite(VMCS_CTRL_ENTRY_MSR_LOAD_CNT, MSR_SWITCH_COUNT);
    ok &= VmWrite(VMCS_CTRL_EXIT_MSR_LOAD_ADDR, VMX_PRIV(vcpu)->MsrHostAreaPa);
    ok &= VmWrite(VMCS_CTRL_EXIT_MSR_LOAD_CNT, MSR_SWITCH_COUNT);

    // ---- EPTP + TSC --------------------------------------------------------
    ok &= VmWrite(VMCS_CTRL_EPTP, VMX_PRIV(vcpu)->Eptp);
    ok &= VmWrite(VMCS_CTRL_TSC_OFFSET, 0);           // dinâmico via TimingCompensator
    VMX_PRIV(vcpu)->TscMultiplier = 1ULL << 48;
    if (sec2 & PROC2_USE_TSC_SCALING)
        ok &= VmWrite(VMCS_CTRL_TSC_MULTIPLIER,
                      VMX_PRIV(vcpu)->TscMultiplier);
    vcpu->TscOffset = 0;
    
    // Inicializar Timing Compensator (P5d)
    HvTimingCompInit(vcpu);

    // ---- Guest state: captura do contexto ATUAL (o OS vira o guest) --------
    HV_DTR gdtr = {0}, idtr = {0};
    _sgdt(&gdtr);
    __sidt(&idtr);

    UINT16 cs = HvAsmReadCs(), ss = HvAsmReadSs();
    UINT16 ds = HvAsmReadDs(), es = HvAsmReadEs();
    UINT16 fs = HvAsmReadFs(), gs = HvAsmReadGs();
    UINT16 tr = HvAsmStr(), ldtr = HvAsmSldt();

    ok &= VmWrite(VMCS_GUEST_CS_SELECTOR, cs);
    ok &= VmWrite(VMCS_GUEST_SS_SELECTOR, ss);
    ok &= VmWrite(VMCS_GUEST_DS_SELECTOR, ds);
    ok &= VmWrite(VMCS_GUEST_ES_SELECTOR, es);
    ok &= VmWrite(VMCS_GUEST_FS_SELECTOR, fs);
    ok &= VmWrite(VMCS_GUEST_GS_SELECTOR, gs);
    ok &= VmWrite(VMCS_GUEST_TR_SELECTOR, tr);
    ok &= VmWrite(VMCS_GUEST_LDTR_SELECTOR, ldtr);

    ok &= VmWrite(VMCS_GUEST_CS_AR, SegAr(cs));
    ok &= VmWrite(VMCS_GUEST_SS_AR, SegAr(ss));
    ok &= VmWrite(VMCS_GUEST_DS_AR, SegAr(ds));
    ok &= VmWrite(VMCS_GUEST_ES_AR, SegAr(es));
    ok &= VmWrite(VMCS_GUEST_FS_AR, SegAr(fs));
    ok &= VmWrite(VMCS_GUEST_GS_AR, SegAr(gs));
    ok &= VmWrite(VMCS_GUEST_TR_AR, SegAr(tr));
    ok &= VmWrite(VMCS_GUEST_LDTR_AR, SegAr(ldtr));

    ok &= VmWrite(VMCS_GUEST_CS_LIMIT, SegLimit(cs));
    ok &= VmWrite(VMCS_GUEST_SS_LIMIT, SegLimit(ss));
    ok &= VmWrite(VMCS_GUEST_DS_LIMIT, SegLimit(ds));
    ok &= VmWrite(VMCS_GUEST_ES_LIMIT, SegLimit(es));
    ok &= VmWrite(VMCS_GUEST_FS_LIMIT, SegLimit(fs));
    ok &= VmWrite(VMCS_GUEST_GS_LIMIT, SegLimit(gs));
    ok &= VmWrite(VMCS_GUEST_TR_LIMIT, SegLimit(tr));
    ok &= VmWrite(VMCS_GUEST_LDTR_LIMIT, SegLimit(ldtr));

    ok &= VmWrite(VMCS_GUEST_CS_BASE, 0);
    ok &= VmWrite(VMCS_GUEST_SS_BASE, 0);
    ok &= VmWrite(VMCS_GUEST_DS_BASE, 0);
    ok &= VmWrite(VMCS_GUEST_ES_BASE, 0);
    ok &= VmWrite(VMCS_GUEST_FS_BASE, __readmsr(MSR_IA32_FS_BASE));
    ok &= VmWrite(VMCS_GUEST_GS_BASE, __readmsr(MSR_IA32_GS_BASE));
    ok &= VmWrite(VMCS_GUEST_TR_BASE, GdtSegmentBase(gdtr.Base, tr));
    ok &= VmWrite(VMCS_GUEST_LDTR_BASE, GdtSegmentBase(gdtr.Base, ldtr));
    ok &= VmWrite(VMCS_GUEST_GDTR_BASE, gdtr.Base);
    ok &= VmWrite(VMCS_GUEST_IDTR_BASE, idtr.Base);
    ok &= VmWrite(VMCS_GUEST_GDTR_LIMIT, gdtr.Limit);
    ok &= VmWrite(VMCS_GUEST_IDTR_LIMIT, idtr.Limit);

    ok &= VmWrite(VMCS_GUEST_CR0, guestCr0);
    ok &= VmWrite(VMCS_GUEST_CR3, __readcr3());
    ok &= VmWrite(VMCS_GUEST_CR4, guestCr4);
    ok &= VmWrite(VMCS_GUEST_DR7, __readdr(7));
    ok &= VmWrite(VMCS_GUEST_RFLAGS, __readeflags() | RFLAGS_RESERVED_1);

    ok &= VmWrite(VMCS_GUEST_SYSENTER_CS, __readmsr(MSR_IA32_SYSENTER_CS));
    ok &= VmWrite(VMCS_GUEST_SYSENTER_ESP, __readmsr(MSR_IA32_SYSENTER_ESP));
    ok &= VmWrite(VMCS_GUEST_SYSENTER_EIP, __readmsr(MSR_IA32_SYSENTER_EIP));
    ok &= VmWrite(VMCS_GUEST_DEBUGCTL, __readmsr(MSR_IA32_DEBUGCTL));
    ok &= VmWrite(VMCS_GUEST_PAT, __readmsr(MSR_IA32_PAT));
    ok &= VmWrite(VMCS_GUEST_EFER, __readmsr(MSR_IA32_EFER));
    ok &= VmWrite(VMCS_GUEST_PERF_GLOBAL_CTRL, __readmsr(MSR_IA32_PERF_GLOBAL_CTRL));
    ok &= VmWrite(VMCS_GUEST_VMCS_LINK_PTR, ~0ULL);

    ok &= VmWrite(VMCS_GUEST_INTERRUPTIBILITY, 0);
    ok &= VmWrite(VMCS_GUEST_ACTIVITY_STATE, 0);
    ok &= VmWrite(VMCS_GUEST_SMBASE, 0);
    ok &= VmWrite(VMCS_GUEST_PENDING_DBG_EXC, 0);
    ok &= VmWrite(VMCS_GUEST_PREEMPT_TIMER, 0);
    // GUEST_RSP/GUEST_RIP: escritos pelo stub de launch (arch.asm)

    // ---- Host state: mesmo ambiente do OS + stack/RIP dedicados ------------
    // VM-entry exige RPL=0 e TI=0 em todos os host selectors.
    ok &= VmWrite(VMCS_HOST_CS_SELECTOR, cs & 0xF8);
    ok &= VmWrite(VMCS_HOST_SS_SELECTOR, ss & 0xF8);
    ok &= VmWrite(VMCS_HOST_DS_SELECTOR, ds & 0xF8);
    ok &= VmWrite(VMCS_HOST_ES_SELECTOR, es & 0xF8);
    ok &= VmWrite(VMCS_HOST_FS_SELECTOR, fs & 0xF8);
    ok &= VmWrite(VMCS_HOST_GS_SELECTOR, gs & 0xF8);
    ok &= VmWrite(VMCS_HOST_TR_SELECTOR, tr & 0xF8);  // TR nulo = entry fail nº 1

    ok &= VmWrite(VMCS_HOST_CR0, __readcr0());
    // Host CR3 = CR3 do System (capturado em thread de sistema no HvStart).
    // Nunca o CR3 corrente: ele pode ser de um processo que MORRE depois —
    // VM-exit com CR3 morto = page walk em memória liberada = bugcheck.
    // Kernel space é idêntico em todo CR3, então o dispatcher roda igual.
    ok &= VmWrite(VMCS_HOST_CR3, g_Hv.SystemCr3);
    ok &= VmWrite(VMCS_HOST_CR4, __readcr4() | CR4_VMXE);

    ok &= VmWrite(VMCS_HOST_FS_BASE, __readmsr(MSR_IA32_FS_BASE));
    ok &= VmWrite(VMCS_HOST_GS_BASE, __readmsr(MSR_IA32_GS_BASE));
    ok &= VmWrite(VMCS_HOST_TR_BASE, GdtSegmentBase(gdtr.Base, tr));
    ok &= VmWrite(VMCS_HOST_GDTR_BASE, gdtr.Base);
    ok &= VmWrite(VMCS_HOST_IDTR_BASE, idtr.Base);
    ok &= VmWrite(VMCS_HOST_SYSENTER_CS, __readmsr(MSR_IA32_SYSENTER_CS));
    ok &= VmWrite(VMCS_HOST_SYSENTER_ESP, __readmsr(MSR_IA32_SYSENTER_ESP));
    ok &= VmWrite(VMCS_HOST_SYSENTER_EIP, __readmsr(MSR_IA32_SYSENTER_EIP));
    ok &= VmWrite(VMCS_HOST_PAT, __readmsr(MSR_IA32_PAT));
    ok &= VmWrite(VMCS_HOST_EFER, __readmsr(MSR_IA32_EFER));
    ok &= VmWrite(VMCS_HOST_PERF_GLOBAL_CTRL, __readmsr(MSR_IA32_PERF_GLOBAL_CTRL));
    ok &= VmWrite(VMCS_HOST_IA32_SYSENTER_CS, __readmsr(MSR_IA32_SYSENTER_CS));
    ok &= VmWrite(VMCS_HOST_IA32_SYSENTER_ESP, __readmsr(MSR_IA32_SYSENTER_ESP));
    ok &= VmWrite(VMCS_HOST_IA32_SYSENTER_EIP, __readmsr(MSR_IA32_SYSENTER_EIP));
    ok &= VmWrite(VMCS_HOST_IA32_STAR, __readmsr(MSR_IA32_STAR));
    ok &= VmWrite(VMCS_HOST_IA32_LSTAR, __readmsr(MSR_IA32_LSTAR));
    ok &= VmWrite(VMCS_HOST_IA32_CSTAR, __readmsr(MSR_IA32_CSTAR));
    ok &= VmWrite(VMCS_HOST_IA32_SFMASK, __readmsr(MSR_IA32_SFMASK));
    ok &= VmWrite(VMCS_HOST_IA32_KERNEL_GS_BASE, __readmsr(MSR_IA32_KERNEL_GS_BASE));
    ok &= VmWrite(VMCS_HOST_IA32_PAT, __readmsr(MSR_IA32_PAT));
    ok &= VmWrite(VMCS_HOST_IA32_EFER, __readmsr(MSR_IA32_EFER));
    *(PVCPU*)((PUCHAR)vcpu->HostStack + HV_HOST_STACK_SIZE - sizeof(PVOID)) = vcpu;
    ok &= VmWrite(VMCS_HOST_RSP,
                  (UINT64)vcpu->HostStack + HV_HOST_STACK_SIZE - sizeof(PVOID));
    ok &= VmWrite(VMCS_HOST_RIP, (UINT64)HvAsmExitEntry);

    if (!ok)
        KdPrint(("HvCore: VmcsInitVcpu falhou cpu=%lu\n", vcpu->CpuIndex));
    return ok;
}

// ---------------------------------------------------------------------------
// Chamados pelo stub asm
// ---------------------------------------------------------------------------
BOOLEAN HvSetGuestEntryPoint(UINT64 guestRsp, UINT64 guestRip)
{
    BOOLEAN ok = VmWrite(VMCS_GUEST_RSP, guestRsp);
    ok &= VmWrite(VMCS_GUEST_RIP, guestRip);
    return ok;
}

VOID HvVmxOff(VOID)
{
    __vmx_off();
}

// Falha de VMRESUME é fatal: handlers já aplicaram estado parcial,
// não há rollback seguro. Bugcheck com o código de 0x4400 como parâmetro.
VOID HvFatalResumeError(VOID)
{
    UINT64 err = HvVmRead(VMCS_VM_INSTRUCTION_ERROR);
    KeBugCheckEx(MANUALLY_INITIATED_CRASH, 0x4400, err,
                 HvCurrentCpuIndex(), 0x4856 /* 'HV' */);
}

// ===========================================================================
// OPS DA HAL (B0) — alocação PASSIVE + root ops do worker IPI
// ===========================================================================
static NTSTATUS VmxVcpuAlloc(PVCPU vcpu)
{
    PVMX_VCPU p = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*p), HV_TAG_VCPU);
    if (!p) return STATUS_INSUFFICIENT_RESOURCES;
    RtlZeroMemory(p, sizeof(*p));
    vcpu->BackendPrivate = p;

    p->VmxOnRegion = HvHalAllocPage(&p->VmxOnPa, HV_TAG_VCPU);
    p->VmcsRegion  = HvHalAllocPage(&p->VmcsPa, HV_TAG_VCPU);
    p->MsrBitmap   = HvHalAllocPage(&p->MsrBitmapPa, HV_TAG_MSR);
    p->MsrStoreArea= HvHalAllocPage(&p->MsrStoreAreaPa, HV_TAG_MSR);
    p->MsrHostArea = HvHalAllocPage(&p->MsrHostAreaPa, HV_TAG_MSR);
    
    // I/O Bitmap (2 pages: A for ports 0x0000-0x7FFF, B for 0x8000-0xFFFF)
    p->IoBitmapA   = HvHalAllocPage(&p->IoBitmapAPa, HV_TAG_VCPU);
    p->IoBitmapB   = HvHalAllocPage(&p->IoBitmapBPa, HV_TAG_VCPU);
    p->VmreadBitmap = HvHalAllocPage(&p->VmreadBitmapPa, HV_TAG_VCPU);
    p->VmwriteBitmap = HvHalAllocPage(&p->VmwriteBitmapPa, HV_TAG_VCPU);
    
    if (!p->VmxOnRegion || !p->VmcsRegion || !p->MsrBitmap ||
        !p->MsrStoreArea || !p->MsrHostArea || !p->IoBitmapA || !p->IoBitmapB ||
        !p->VmreadBitmap || !p->VmwriteBitmap)
        goto fail;

    // Revision ID (VMX_BASIC bits 31:0) no header das duas regiões
    UINT32 revId = (UINT32)__readmsr(MSR_IA32_VMX_BASIC);
    *(UINT32*)p->VmxOnRegion = revId;
    *(UINT32*)p->VmcsRegion  = revId;

    // EPT próprio deste vCPU (1 vCPU = 1 EPTP — isolamento cross-vCPU)
    p->Ept = EptBuildIdentity();
    if (!p->Ept) goto fail;
    p->Eptp = p->Ept->Pml4Pa | EPTP_MT_WB | EPTP_WALK4;
    return STATUS_SUCCESS;

fail:
    if (p->Ept) EptDestroy(p->Ept);
    if (p->VmwriteBitmap) ExFreePoolWithTag(p->VmwriteBitmap, HV_TAG_VCPU);
    if (p->VmreadBitmap) ExFreePoolWithTag(p->VmreadBitmap, HV_TAG_VCPU);
    if (p->IoBitmapB) ExFreePoolWithTag(p->IoBitmapB, HV_TAG_VCPU);
    if (p->IoBitmapA) ExFreePoolWithTag(p->IoBitmapA, HV_TAG_VCPU);
    if (p->MsrHostArea) ExFreePoolWithTag(p->MsrHostArea, HV_TAG_MSR);
    if (p->MsrStoreArea)ExFreePoolWithTag(p->MsrStoreArea, HV_TAG_MSR);
    if (p->MsrBitmap)   ExFreePoolWithTag(p->MsrBitmap, HV_TAG_MSR);
    if (p->VmcsRegion)  ExFreePoolWithTag(p->VmcsRegion, HV_TAG_VCPU);
    if (p->VmxOnRegion) ExFreePoolWithTag(p->VmxOnRegion, HV_TAG_VCPU);
    ExFreePoolWithTag(p, HV_TAG_VCPU);
    vcpu->BackendPrivate = NULL;
    return STATUS_INSUFFICIENT_RESOURCES;
}

static VOID VmxVcpuFree(PVCPU vcpu)
{
    PVMX_VCPU p = VMX_PRIV(vcpu);
    if (!p) return;
    if (p->Ept) EptDestroy(p->Ept);
    if (p->VmwriteBitmap) ExFreePoolWithTag(p->VmwriteBitmap, HV_TAG_VCPU);
    if (p->VmreadBitmap) ExFreePoolWithTag(p->VmreadBitmap, HV_TAG_VCPU);
    if (p->MsrHostArea) ExFreePoolWithTag(p->MsrHostArea, HV_TAG_MSR);
    if (p->MsrStoreArea)ExFreePoolWithTag(p->MsrStoreArea, HV_TAG_MSR);
    if (p->MsrBitmap)   ExFreePoolWithTag(p->MsrBitmap, HV_TAG_MSR);
    if (p->IoBitmapA)   ExFreePoolWithTag(p->IoBitmapA, HV_TAG_VCPU);
    if (p->IoBitmapB)   ExFreePoolWithTag(p->IoBitmapB, HV_TAG_VCPU);
    if (p->VmcsRegion)  ExFreePoolWithTag(p->VmcsRegion, HV_TAG_VCPU);
    if (p->VmxOnRegion) ExFreePoolWithTag(p->VmxOnRegion, HV_TAG_VCPU);
    ExFreePoolWithTag(p, HV_TAG_VCPU);
    vcpu->BackendPrivate = NULL;
}

// Worker IPI: entra em root mode. Códigos 3/4 preservados do design original.
static UINT32 VmxRootEnter(PVCPU vcpu)
{
    PVMX_VCPU p = VMX_PRIV(vcpu);
    UINT64 fc = __readmsr(MSR_IA32_FEATURE_CONTROL);
    if (!(fc & FEATURE_CONTROL_LOCK) || !(fc & FEATURE_CONTROL_VMXON_OUTSIDE_SMX))
        return 3;

    __writecr4(__readcr4() | CR4_VMXE);
    if (__vmx_on(&p->VmxOnPa)) {
        __writecr4(__readcr4() & ~CR4_VMXE);
        return 4;
    }
    return 0;
}

// Worker IPI: prepara VMCS e lança. Retorna 0 SOMENTE como guest lançado
// (o stub desempilha e dá ret=TRUE). Em falha: CPU sai de root mode pelo
// lifecycle via RootLeave. Códigos 5..8 preservados.
static UINT32 VmxLaunch(PVCPU vcpu)
{
    PVMX_VCPU p = VMX_PRIV(vcpu);
    if (__vmx_vmclear(&p->VmcsPa)) return 5;
    if (__vmx_vmptrld(&p->VmcsPa)) return 6;
    if (!VmcsInitVcpu(vcpu))       return 7;

    if (HvAsmLaunchGuest())
        return 0;   // Só retorna aqui como GUEST

    vcpu->LaunchError = (UINT32)HvVmRead(VMCS_VM_INSTRUCTION_ERROR);
    KdPrint(("HvCore: VMLAUNCH falhou cpu=%lu vmerr=0x%X\n",
             vcpu->CpuIndex, vcpu->LaunchError));
    return 8;
}

static VOID VmxEject(PVCPU vcpu)
{
    HvAsmEject(vcpu);   // vmcall -> dispatcher ejecta (VMXOFF lá) -> volta aqui
    __writecr4(__readcr4() & ~CR4_VMXE);
}

// Fail path de Launch: sai de root mode por completo.
static VOID VmxRootLeave(PVCPU vcpu)
{
    UNREFERENCED_PARAMETER(vcpu);
    __vmx_off();
    __writecr4(__readcr4() & ~CR4_VMXE);
}

// Nested paging (B4 já cobre VT-x: EPT de ept.c)
static PVOID VmxNpBuildIdentity(VOID) { return (PVOID)EptBuildIdentity(); }
static VOID  VmxNpDestroy(PVOID np)   { EptDestroy((PEPT_STATE)np); }
static VOID  VmxNpInvalidate(PVCPU vcpu) { EptInvalidate(VMX_PRIV(vcpu)->Eptp); }
static PEPT_STATE VmxGetEptState(PVCPU vcpu) { return VMX_PRIV(vcpu)->Ept; }

HV_HAL_OPS g_VmxOps = {
    VmxIsSupported,
    VmxVcpuAlloc,
    VmxVcpuFree,
    VmxRootEnter,
    VmxLaunch,
    VmxEject,
    VmxRootLeave,
    NULL,   // TranslateExit — B3 (dispatcher VT-x interno por ora)
    NULL,   // AdvanceGuestRip — B3
    VmxNpBuildIdentity,
    VmxNpDestroy,
    VmxNpInvalidate,
    VmxGetEptState,
};
