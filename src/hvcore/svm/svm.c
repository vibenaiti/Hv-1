// ============================================================================
// svm/svm.c — AMD-V B1: VMCB/HSAVE, transparent VMRUN loop, CPUID and
// VMMCALL ejection. No nested paging and no policy beyond the two B1 exits.
// Hot path: no allocation, filesystem I/O, waits or pageable APIs.
// ============================================================================
#include <ntddk.h>
#include <intrin.h>
#include "hvcore.h"
#include "hv_svm.h"
#include "npt_shadow.h"
#include "hv_identity_masking.h"
#include "hardware_identity.h"   // Phase 3 Hardware Identity Engine

#define HV_TAG_VMCB  'BMSH'
#define HV_TAG_HSAVE 'SMSH'
#define HV_TAG_SVM   'CVSH'
#define MSR_AMD_PAT  0x00000277

#ifndef SVM_B1_ACTIVE_CPU_LIMIT
#define SVM_B1_ACTIVE_CPU_LIMIT HV_MAX_CPUS
#endif
#ifndef SVM_B1_PROBE_ONLY
#define SVM_B1_PROBE_ONLY 0
#endif

#pragma pack(push, 1)
typedef struct _SVM_DTR {
    UINT16 Limit;
    UINT64 Base;
} SVM_DTR;
#pragma pack(pop)

// P3-T: offset TSC GLOBAL aplicado a todos os VMCBs (ver SVM_COMPENSATE_TSC).
// Reset em HvStart (TSC do guest nasce == host). Monotonicamente decrescente.
static volatile INT64 g_SvmTscOffsetGlobal = 0;

static BOOLEAN SvmIsSupported(VOID)
{
    int info[4] = {0};
    __cpuid(info, 0x80000000);
    if ((UINT32)info[0] < CPUID_AMD_SVM_REVISION)
        return FALSE;

    __cpuid(info, CPUID_AMD_EXT_FEATURES);
    if (!(info[2] & CPUID_AMD_ECX_SVM)) {
        KdPrint(("HvCore/SVM: CPUID SVM=0\n"));
        return FALSE;
    }

    __cpuid(info, CPUID_AMD_SVM_REVISION);
    if (!(info[3] & CPUID_AMD_EDX_NPT) || info[1] < 2) {
        KdPrint(("HvCore/SVM: caps insuficientes rev=%u asids=%u npt=%u\n",
                 info[0] & 0xFF, info[1], (info[3] & CPUID_AMD_EDX_NPT) ? 1 : 0));
        return FALSE;
    }

    if (__readmsr(MSR_AMD_VM_CR) & VM_CR_SVME_DISABLE) {
        KdPrint(("HvCore/SVM: VM_CR.SVMDIS=1\n"));
        return FALSE;
    }

    g_Hv.InveptSingleSupported = FALSE;
    KdPrint(("HvCore/SVM: probe OK rev=%u asids=%u nrips=%u\n",
             info[0] & 0xFF, info[1], (info[3] & CPUID_AMD_EDX_NRIPS) ? 1 : 0));
    return TRUE;
}

static NTSTATUS SvmVcpuAlloc(PVCPU vcpu)
{
    PSVM_VCPU p = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*p), HV_TAG_SVM);
    if (!p)
        return STATUS_INSUFFICIENT_RESOURCES;
    RtlZeroMemory(p, sizeof(*p));
    vcpu->BackendPrivate = p;

    p->Vmcb = (PSVM_VMCB)HvHalAllocPage(&p->VmcbPa, HV_TAG_VMCB);
    if (!p->Vmcb)
        goto no_memory;
    InterlockedIncrement64(&g_Hv.BackendPageAlloc);

    p->HostSave = HvHalAllocPage(&p->HostSavePa, HV_TAG_HSAVE);
    if (!p->HostSave)
        goto no_memory;
    InterlockedIncrement64(&g_Hv.BackendPageAlloc);

    // B4: NPT identity por vCPU (1 vCPU = 1 NPT — isolamento cross-vCPU,
    // espelho do VMX). Falha aqui aborta o alloc antes de qualquer root op.
    p->Npt = NptBuildIdentity();
    if (!p->Npt)
        goto no_memory;

    // B3: MSR permission map — 16KB FISICAMENTE contíguos (4 ranges x 2KB,
    // 2 bits/MSR: read,write). Pool comum não garante contiguidade física.
    // Bitmap nasce zerado = nada interceptado (zero overhead até o manifesto).
    PHYSICAL_ADDRESS maxPa;
    maxPa.QuadPart = -1;
    p->Msrpm = MmAllocateContiguousMemory(0x4000, maxPa);
    if (!p->Msrpm)
        goto no_memory;
    SvmBuildMsrpm(p->Msrpm, HvActiveConfigProfile());
    SvmShadowArmSelfProtectMsrpm(p->Msrpm);   // P3: VM_CR/VM_HSAVE_PA sempre mascarados
    p->MsrpmPa = (UINT64)MmGetPhysicalAddress(p->Msrpm).QuadPart;

    // IOPM: 3 pages (0x3000 bytes) for I/O port interception (0xCF8/0xCFC)
    PHYSICAL_ADDRESS maxPa;
    maxPa.QuadPart = -1;
    p->Iopm = MmAllocateContiguousMemory(0x3000, maxPa);
    if (!p->Iopm)
        goto no_memory;
    RtlZeroMemory(p->Iopm, 0x3000);
    // Set bits for ports 0xCF8 and 0xCFC (config space)
    PUCHAR iopm = (PUCHAR)p->Iopm;
    // Port 0xCF8 = bit 8 in byte 0xCF8/8 = 0x19F
    // Port 0xCFC = bit 12 in byte 0xCFC/8 = 0x19F
    iopm[0x19F] |= (1U << 8) | (1U << 12);
    p->IopmPa = (UINT64)MmGetPhysicalAddress(p->Iopm).QuadPart;

    if (((UINT_PTR)p->Vmcb & (PAGE_SIZE - 1)) ||
        ((UINT_PTR)p->HostSave & (PAGE_SIZE - 1)) ||
        (p->VmcbPa & (PAGE_SIZE - 1)) ||
        (p->HostSavePa & (PAGE_SIZE - 1))) {
        KdPrint(("HvCore/SVM: pagina sem alinhamento 4KB cpu=%lu\n", vcpu->CpuIndex));
        return STATUS_DATATYPE_MISALIGNMENT;
    }

    int info[4] = {0};
    __cpuid(info, CPUID_AMD_SVM_REVISION);
    p->Nrips = (info[3] & CPUID_AMD_EDX_NRIPS) != 0;
    return STATUS_SUCCESS;

no_memory:
    if (p->Msrpm)
        MmFreeContiguousMemory(p->Msrpm);
    if (p->Npt)
        NptDestroy(p->Npt);
    if (p->HostSave) {
        ExFreePoolWithTag(p->HostSave, HV_TAG_HSAVE);
        InterlockedIncrement64(&g_Hv.BackendPageFree);
    }
    if (p->Vmcb) {
        ExFreePoolWithTag(p->Vmcb, HV_TAG_VMCB);
        InterlockedIncrement64(&g_Hv.BackendPageFree);
    }
    ExFreePoolWithTag(p, HV_TAG_SVM);
    vcpu->BackendPrivate = NULL;
    return STATUS_INSUFFICIENT_RESOURCES;
}

static VOID SvmVcpuFree(PVCPU vcpu)
{
    PSVM_VCPU p = SVM_PRIV(vcpu);
    if (!p)
        return;

    NT_ASSERT(!p->RootActive);
    if (p->Msrpm)
        MmFreeContiguousMemory(p->Msrpm);
    if (p->Iopm)
        MmFreeContiguousMemory(p->Iopm);
    if (p->Npt)
        NptDestroy(p->Npt);
    if (p->HostSave) {
        ExFreePoolWithTag(p->HostSave, HV_TAG_HSAVE);
        InterlockedIncrement64(&g_Hv.BackendPageFree);
    }
    if (p->Vmcb) {
        ExFreePoolWithTag(p->Vmcb, HV_TAG_VMCB);
        InterlockedIncrement64(&g_Hv.BackendPageFree);
    }
    ExFreePoolWithTag(p, HV_TAG_SVM);
    vcpu->BackendPrivate = NULL;
}

// Atributos AMD VMCB canônicos (bits 7:0 = access byte; bits 11:8 =
// AVL/L/D/G). Referência: CS long-mode do kernel = 0x029B, dados flat = 0x0093.
#define SVM_ATTR_DATA_FLAT  0x0093   // P|S|RW|A — sel 0x18 nativo
#define SVM_ATTR_CODE64_L   0x0200   // bit L (64-bit code) dentro de Attributes
#define SVM_LIMIT_FLAT      0xFFFFFFFF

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

// LAR pode falhar (selector nulo ou fora da GDT): attr=0 aqui, e 0xF0FF é o
// padrão histórico de conversão de (UINT64)-1 — ambos inválidos p/ VMRUN.
static BOOLEAN SvmIsValidAttr(UINT16 attr)
{
    if (attr == 0 || attr == 0xF0FF)
        return FALSE;
    return (attr & 0x80) != 0;          // Present
}

// SS é o ÚNICO segmento que não pode nascer nulo/inválido: Windows x64 roda
// com SS=0 em long mode (válido nativamente), mas um guest com SS attr=0 é
// bomba-relógio — qualquer stack op fora de 64-bit puro é #GP(0). Sintetiza
// o flat kernel que a CPU carregaria no próximo gate/IST de qualquer forma.
// CS/DS/ES zero são tolerados: em 64-bit são ignorados e o primeiro reload
// via GDT repara os atributos.
static VOID SvmFillFlatSegment(PSVM_SEGMENT segment, UINT16 selector, BOOLEAN isStack)
{
    RtlZeroMemory(segment, sizeof(*segment));
    UINT16 attr = SvmAttributes(selector);
    if (isStack && !SvmIsValidAttr(attr)) {
        // Só sintetiza se 0x18 for de fato o data-flat kernel NESTA GDT
        // (S=1, E=0, W=1). Se a GDT não for o layout padrão Windows, deixa
        // zero: o fail-fast de SS em SvmPrepareLaunch mata cedo e visível,
        // em vez de injetar hidden state mentiroso.
        UINT16 kdata = SvmAttributes(0x18);
        if (SvmIsValidAttr(kdata) && (kdata & 0x1A) == 0x12) {
            segment->Selector   = 0x18;
            segment->Attributes = kdata;
            segment->Limit      = SvmLimit(0x18);
            segment->Base       = 0;
        }
        return;
    }
    if (!SvmIsValidAttr(attr))
        return;                 // permanece zero — apenas non-stack
    segment->Selector   = selector;
    segment->Attributes = attr;
    segment->Limit      = SvmLimit(selector);
    segment->Base       = 0;
}

static UINT32 SvmRootEnter(PVCPU vcpu)
{
    PSVM_VCPU p = SVM_PRIV(vcpu);
    if (!p)
        return SVM_WORKER_NO_PRIVATE;
    if ((p->VmcbPa & (PAGE_SIZE - 1)) || (p->HostSavePa & (PAGE_SIZE - 1))) {
        vcpu->LaunchError = SVM_LAUNCH_BAD_ALIGNMENT;
        return SVM_WORKER_BAD_PAGE;
    }

    p->OriginalEfer = __readmsr(MSR_AMD_EFER);
    p->OriginalHsavePa = __readmsr(MSR_AMD_VM_HSAVE_PA);
    __writemsr(MSR_AMD_VM_HSAVE_PA, p->HostSavePa);
    __writemsr(MSR_AMD_EFER, p->OriginalEfer | EFER_SVME);

    if (__readmsr(MSR_AMD_VM_HSAVE_PA) != p->HostSavePa ||
        !(__readmsr(MSR_AMD_EFER) & EFER_SVME)) {
        __writemsr(MSR_AMD_VM_HSAVE_PA, p->OriginalHsavePa);
        __writemsr(MSR_AMD_EFER, p->OriginalEfer);
        vcpu->LaunchError = SVM_LAUNCH_ROOT_MISMATCH;
        return SVM_WORKER_ROOT_VERIFY;
    }

    p->RootActive = TRUE;
    return 0;
}

// Called once, on the target CPU, before the first VMRUN.
UINT64 SvmPrepareLaunch(PVCPU vcpu, UINT64 guestRsp, UINT64 guestRip)
{
    PSVM_VCPU p = SVM_PRIV(vcpu);
    if (!p || !p->RootActive)
        return 0;

    RtlZeroMemory(p->Vmcb, PAGE_SIZE);
    SvmAsmVmSave(p->VmcbPa);  // FS/GS/TR/LDTR and syscall/sysenter MSRs

    PSVM_VMCB vmcb = p->Vmcb;
    // P3-T: CPUID intercept OFF por default — guest executa CPUID nativo
    // (delta de latencia = 0; intercept permanente custa ~1400 ciclos/exit,
    // tell de timing). Arma sob demanda: profile com regras CPUID (shadow.c).
    vmcb->Control.InterceptCr = SVM_INTERCEPT1_CR_READ | SVM_INTERCEPT1_CR_WRITE;
    vmcb->Control.InterceptDr = SVM_INTERCEPT1_DR_READ | SVM_INTERCEPT1_DR_WRITE;
    vmcb->Control.InterceptExceptions = 
        (1U << SVM_EXCPT_PF) |   // #PF
        (1U << SVM_EXCPT_GP) |   // #GP
        (1U << SVM_EXCPT_UD) |   // #UD
        (1U << SVM_EXCPT_DB) |   // #DB
        (1U << SVM_EXCPT_BP) |   // #BP
        (1U << SVM_EXCPT_MF) |   // #MF
        (1U << SVM_EXCPT_NM) |   // #NM
        (1U << SVM_EXCPT_DF);    // #DF
    vmcb->Control.InterceptMisc1 = SVM_INTERCEPT1_MSR_PROT | SVM_INTERCEPT1_IOIO_PROT;
    vmcb->Control.InterceptMisc2 = SVM_INTERCEPT2_VMRUN | SVM_INTERCEPT2_VMMCALL | SVM_INTERCEPT2_RDTSCP;
    vmcb->Control.GuestAsid = 1;       // per-core VMCB; no migration in B1
    vmcb->Control.TlbControl = SVM_TLB_FLUSH_GUEST;
    vmcb->Control.CleanBits = 0;
    vmcb->Control.NpEnable = 1;        // B4: NPT ativo (identity)
    vmcb->Control.NestedCr3 = p->Npt->Pml4Pa;
    vmcb->Control.MsrpmBasePa = p->MsrpmPa;  // B3: bitmap programado pelo manifesto
    vmcb->Control.TscOffset = (UINT64)g_SvmTscOffsetGlobal;   // P3-T: global monotonico — TSC nunca salta p/ tras em restart
    vmcb->Control.IopmBasePa = p->IopmPa;  // IOPM base PA

    SVM_DTR gdtr = {0}, idtr = {0};
    _sgdt(&gdtr);
    __sidt(&idtr);
    SvmFillFlatSegment(&vmcb->State.Cs, SvmAsmReadCs(), FALSE);
    SvmFillFlatSegment(&vmcb->State.Ss, SvmAsmReadSs(), TRUE);
    SvmFillFlatSegment(&vmcb->State.Ds, SvmAsmReadDs(), FALSE);
    SvmFillFlatSegment(&vmcb->State.Es, SvmAsmReadEs(), FALSE);

    // Fail-fast em IPI: CS inválido ou sem L (64-bit) = VMEXIT_INVALID
    // garantido no primeiro VMRUN. Melhor morrer aqui com código visível
    // no hvctl do que no caminho asm de launch-fail.
    if (!SvmIsValidAttr(vmcb->State.Cs.Attributes) ||
        !(vmcb->State.Cs.Attributes & SVM_ATTR_CODE64_L)) {
        vcpu->LaunchError = SVM_LAUNCH_BAD_CS;
        KdPrint(("HvCore/SVM: CS invalido cpu=%lu sel=%04x attr=%04x\n",
                 vcpu->CpuIndex, vmcb->State.Cs.Selector,
                 vmcb->State.Cs.Attributes));
        return 0;
    }
    if (!SvmIsValidAttr(vmcb->State.Ss.Attributes)) {
        // Inalcançável após a síntese em SvmFillFlatSegment — assert barato.
        vcpu->LaunchError = SVM_LAUNCH_BAD_SS;
        return 0;
    }
    vmcb->State.Gdtr.Limit = gdtr.Limit;
    vmcb->State.Gdtr.Base = gdtr.Base;
    vmcb->State.Idtr.Limit = idtr.Limit;
    vmcb->State.Idtr.Base = idtr.Base;
    vmcb->State.Cpl = 0;

    vmcb->State.Efer = __readmsr(MSR_AMD_EFER);
    vmcb->State.Cr4 = __readcr4();
    vmcb->State.Cr3 = __readcr3();
    vmcb->State.Cr0 = __readcr0();
    vmcb->State.Dr7 = __readdr(7);
    vmcb->State.Dr6 = __readdr(6);
    vmcb->State.Rflags = __readeflags() | 2ULL;
    // Evidência completa: DEPOIS do populate de CR/EFER (antes imprimia zeros
    // do RtlZeroMemory — evidência inútil para o aceite do reteste).
    KdPrint(("HvCore/SVM: launch cpu=%lu cs=%04x/%04x ss=%04x/%04x efer=%llx cr3=%llx\n",
             vcpu->CpuIndex, vmcb->State.Cs.Selector, vmcb->State.Cs.Attributes,
             vmcb->State.Ss.Selector, vmcb->State.Ss.Attributes,
             vmcb->State.Efer, vmcb->State.Cr3));
#if SVM_B1_PROBE_ONLY
    UNREFERENCED_PARAMETER(guestRip);
    vmcb->State.Rip = (UINT64)SvmAsmProbeGuest;
    vmcb->State.Rflags &= ~0x200ULL; // no event before probe first instruction
    RtlFillMemory(p->Msrpm, 0x4000, 0xFF);   // diag B3: todo MSR sai (r21)
#else
    vmcb->State.Rip = guestRip;
#endif
    vmcb->State.Rsp = guestRsp;
    vmcb->State.Rax = 0;
    vmcb->State.Cr2 = __readcr2();
    vmcb->State.GPat = __readmsr(MSR_AMD_PAT);

    p->InitialRip = vmcb->State.Rip;
    p->InitialRsp = vmcb->State.Rsp;
    p->InitialEfer = vmcb->State.Efer;
    p->InitialCsAttrib = vmcb->State.Cs.Attributes;
    vmcb->State.DbgCtl = 0;

    // EjectRsp aponta para o frame salvo do launch (usado por SvmLaunchInvalid).
    // EjectRip permanece 0 de propósito: o ÚNICO caminho que o consome é o
    // native-return do dispatch de VMMCALL, que sempre o sobrescreve antes
    // (svm.c: vmcb->State.Rip avançado). Não colocar guestRip aqui — um
    // native-return prematuro re-executaria SvmGuestEntry e reportaria
    // sucesso falso (TRUE) sem guest ter rodado.
    vcpu->EjectRsp = guestRsp;
    vcpu->EjectRip = 0;

    // Dedicated host stack: VMRUN saves this RSP, never the guest/worker stack.
    UINT64 hostTop = (UINT64)vcpu->HostStack + HV_HOST_STACK_SIZE;
    UINT64 hostRsp = hostTop - 16;
    *(UINT64*)(hostRsp + 0) = p->VmcbPa;
    *(PVCPU*)(hostRsp + 8) = vcpu;

    // Root dispatch always runs under the immortal System CR3. Guest CR3 was
    // captured above and VMRUN loads it from the VMCB.
    if (__readcr3() != g_Hv.SystemCr3)
        __writecr3(g_Hv.SystemCr3);

    p->VmrunCount++;
    InterlockedIncrement64(&g_Hv.VmEntryCount);
    return hostRsp;
}

ULONG SvmDispatchExit(PGUEST_REGS regs, PVCPU vcpu)
{
    PSVM_VCPU p = SVM_PRIV(vcpu);
    PSVM_VMCB vmcb = p->Vmcb;
    UINT64 code = vmcb->Control.ExitCode;
    // P3-T v2: t0 do exit capturado no prologo asm (GUEST_REGS.ExitTsc).
    // Compensacao GLOBAL (nao per-vCPU): todo exit subtrai (agora - t0) do
    // offset global e aplica o MESMO valor em TODOS os VMCBs. Per-vCPU
    // diverge: a thread que migra de core ve o salto de offset (medido:
    // drift 9.8M e wrap unsigned no avg). Com offset global o TSC do guest
    // desacelera uniformemente sob carga de exits — cross-core sync fica
    // identica ao nativo e o custo do exit some do core que o sofreu.
    // Escrita cross-vCPU no campo TscOffset (64-bit alinhado): o hardware
    // so amostra esse campo no VMRUN — seguro por construcao. CleanBits=0.
    UINT64 exitT0 = regs->ExitTsc;
#define SVM_COMPENSATE_TSC()                                                   \
    do {                                                                       \
        UINT64 _dt = __rdtsc() - exitT0;                                       \
        INT64 _g = InterlockedAdd64(&g_SvmTscOffsetGlobal, -(INT64)_dt);       \
        for (ULONG _i = 0; _i < g_Hv.CpuCount; _i++) {                         \
            PVCPU _v = g_Hv.Vcpus[_i];                                         \
            if (!_v || !_v->Launched) continue;                                \
            SVM_PRIV(_v)->Vmcb->Control.TscOffset = (UINT64)_g;                \
            _v->TscOffset = _g;                            /* telemetria */    \
        }                                                                      \
    } while (0)

    // Hipótese do BSOD 0xA (2026-09-15): host CS/SS saem CRUS da HSAVE area
    // no #VMEXIT (AMD não faz consistency check do host state). Se o MSR
    // VM_HSAVE_PA não aponta para a nossa página (guest escreveu o MSR ou a
    // página foi trocada), o host volta com CS.L=0/SS=0 -> compatibility mode
    // -> RIP truncado + #GP(0) nos stubs. Detectar AQUI com evidência, antes
    // de consumir estado corrompido. Custo: 1 RDMSR por exit — aceitável no B1.
    UINT64 hsaveNow = __readmsr(MSR_AMD_VM_HSAVE_PA);
    if (hsaveNow != p->HostSavePa) {
        KeBugCheckEx(0x48565357ULL,              // 'HVSW' — HSAVE trocado
                     (UINT64)vcpu->CpuIndex, hsaveNow, p->HostSavePa, code);
    }

    regs->Rax = vmcb->State.Rax;
    p->LastExitCode = code;
    p->VmexitCount++;
    InterlockedIncrement64(&g_Hv.VmExitCount);

    UINT64 exitEndTsc = __rdtsc();
    HvTelemetryRecordVmExitLatency(exitT0, exitEndTsc);

    if (code == SVM_EXIT_CPUID) {
        int info[4] = {0};
        UINT32 leaf    = (UINT32)regs->Rax;   // captura antes de sobrescrever
        UINT32 subleaf = (UINT32)regs->Rcx;
        __cpuidex(info, (int)leaf, (int)subleaf);

        // Phase 3: Hardware Identity Engine CPUID emulation
        if (vcpu->IdentityEngineInitialized) {
            HVP_CPUID_REGS identityRegs;
            identityRegs.Eax = (UINT32)info[0];
            identityRegs.Ebx = (UINT32)info[1];
            identityRegs.Ecx = (UINT32)info[2];
            identityRegs.Edx = (UINT32)info[3];
            HVP_IDENTITY_STATUS identityStatus = HvpIdentityCpuid(&vcpu->IdentityEngine, leaf, subleaf, &identityRegs);
            if (identityStatus == HVP_IDENTITY_OK) {
                regs->Rax = identityRegs.Eax;
                regs->Rbx = identityRegs.Ebx;
                regs->Rcx = identityRegs.Ecx;
                regs->Rdx = identityRegs.Edx;
                vmcb->State.Rax = regs->Rax;
                vmcb->State.Rip = (p->Nrips && vmcb->Control.NextRip)
                                ? vmcb->Control.NextRip : vmcb->State.Rip + 2;
                p->CpuidExitCount++;
                vcpu->ExitCounts[10]++;
                p->VmrunCount++;
                InterlockedIncrement64(&g_Hv.VmEntryCount);
                SVM_COMPENSATE_TSC();
                return HV_ACTION_RESUME;
            }
            // NATIVE/FAIL_CLOSED: fall through to shadow rules
        }

        // B3-CPUID: regras do manifesto (value=(native&~Clear)|Set por reg).
        SvmShadowApplyCpuidRules(vcpu, leaf, subleaf, (UINT32*)info);
        regs->Rax = (UINT32)info[0];
        regs->Rbx = (UINT32)info[1];
        regs->Rcx = (UINT32)info[2];
        regs->Rdx = (UINT32)info[3];
        vmcb->State.Rax = regs->Rax;
        vmcb->State.Rip = (p->Nrips && vmcb->Control.NextRip)
                        ? vmcb->Control.NextRip : vmcb->State.Rip + 2;
        p->CpuidExitCount++;
        vcpu->ExitCounts[10]++;       // stable semantic slot used by hvctl
        p->VmrunCount++;
        InterlockedIncrement64(&g_Hv.VmEntryCount);
        SVM_COMPENSATE_TSC();
        return HV_ACTION_RESUME;
    }

    if (code == SVM_EXIT_VMMCALL) {
#if SVM_B1_PROBE_ONLY
        if (!vcpu->Launched) {
            vcpu->LaunchError = SVM_LAUNCH_PROBE_OK;
            p->VmcallExitCount++;
            vcpu->ExitCounts[18]++;
            return SVM_ACTION_LAUNCH_FAIL;
        }
#endif
        // P3-T: hypercall de flush (magic em RAX) — round-trip leve que so
        // vira VMRUN+FLUSH_GUEST e RESUME. Substitui o __cpuid round-trip:
        // permite CPUID intercept OFF por default (ver InterceptMisc1).
        if (vmcb->State.Rax == SVM_HV_HCALL_FLUSH) {
            vmcb->Control.TlbControl = SVM_TLB_FLUSH_GUEST;
            vmcb->State.Rip = (p->Nrips && vmcb->Control.NextRip)
                            ? vmcb->Control.NextRip : vmcb->State.Rip + 3;
            vcpu->ExitCounts[18]++;
            p->VmrunCount++;
            InterlockedIncrement64(&g_Hv.VmEntryCount);
            SVM_COMPENSATE_TSC();
            return HV_ACTION_RESUME;
        }
        vmcb->State.Rip = (p->Nrips && vmcb->Control.NextRip)
                        ? vmcb->Control.NextRip : vmcb->State.Rip + 3;
        vcpu->EjectRsp = vmcb->State.Rsp;
        vcpu->EjectRip = vmcb->State.Rip;
        p->VmcallExitCount++;
        vcpu->ExitCounts[18]++;
        InterlockedIncrement64(&g_Hv.EjectCount);
        return SVM_ACTION_NATIVE_RETURN;
    }

    if (code == SVM_EXIT_INVALID && !vcpu->Launched) {
        vcpu->LaunchError = (UINT32)code;
        return SVM_ACTION_LAUNCH_FAIL;
    }

    // VMRUN must be intercepted. B1 has no nested-SVM contract: skip the
    // intercepted instruction rather than recurse or loop indefinitely.
    if (code == SVM_EXIT_VMRUN) {
        vmcb->State.Rip = (p->Nrips && vmcb->Control.NextRip)
                        ? vmcb->Control.NextRip : vmcb->State.Rip + 3;
        p->VmrunCount++;
        InterlockedIncrement64(&g_Hv.VmEntryCount);
        SVM_COMPENSATE_TSC();
        return HV_ACTION_RESUME;
    }

    // B3: RDMSR/WRMSR — o bitmap MSRPM só intercepta MSRs listados no
    // manifesto (CPU_MSR), então todo SVM_EXIT_MSR é manifesto-driven.
    // HandleMsr aplica o valor mascarado em leitura; o fallback executa o
    // acesso real (só alcançável na janela de bitmap stale pós-reset).
    if (code == SVM_EXIT_MSR) {
        vcpu->ExitCounts[21]++;

        // Phase 3: Hardware Identity Engine MSR emulation
        if (vcpu->IdentityEngineInitialized) {
            // TODO: Add MSR identity engine call when available
        }

        if (!SvmShadowHandleMsr(vcpu, regs)) {
            UINT32 msr = (UINT32)regs->Rcx;
            if (vmcb->Control.ExitInfo1) {
                __writemsr(msr, (regs->Rax & 0xFFFFFFFFULL) | (regs->Rdx << 32));
            } else {
                UINT64 v = __readmsr(msr);
                regs->Rax = (UINT32)v;
                regs->Rdx = (UINT32)(v >> 32);
                vmcb->State.Rax = regs->Rax;
            }
        }
        vmcb->State.Rip = (p->Nrips && vmcb->Control.NextRip)
                        ? vmcb->Control.NextRip : vmcb->State.Rip + 2;
        p->VmrunCount++;
        InterlockedIncrement64(&g_Hv.VmEntryCount);
        SVM_COMPENSATE_TSC();
        return HV_ACTION_RESUME;
    }

    // B4/Stage C: #NPF — primeiro o shadow handler (fetch em página escondida
    // => swap p/ original + TF). Fora de região shadow, qualquer #NPF =
    // defeito NOSSO (GPA fora do identity map): evidência e bugcheck.
    if (code == SVM_EXIT_NPF) {
        vcpu->ExitCounts[19]++;
        // Check NPT Shadow first (P5d)
        if (vcpu->NptShadowState) {
            if (NptShadowHandleViolation(vcpu, regs, vmcb->Control.ExitInfo2,
                                         vmcb->Control.ExitInfo1)) {
                p->VmrunCount++;
                InterlockedIncrement64(&g_Hv.VmEntryCount);
                SVM_COMPENSATE_TSC();
                return HV_ACTION_RESUME;
            }
        }
        if (SvmShadowHandleNpf(vcpu, vmcb->Control.ExitInfo2,
                               vmcb->Control.ExitInfo1)) {
            p->VmrunCount++;
            InterlockedIncrement64(&g_Hv.VmEntryCount);
            SVM_COMPENSATE_TSC();
            return HV_ACTION_RESUME;
        }
        // Estágio 1: MMIO trap passthrough (BAR PCIe) — antes do bugcheck.
        if (SvmMmioHandleNpf(vcpu, regs, vmcb->Control.ExitInfo2,
                             vmcb->Control.ExitInfo1)) {
            p->VmrunCount++;
            InterlockedIncrement64(&g_Hv.VmEntryCount);
            SVM_COMPENSATE_TSC();
            return HV_ACTION_RESUME;
        }
        KeBugCheckEx(0x48564E50ULL,              // 'HVNP'
                     vmcb->Control.ExitInfo2,    // GPA que faltou
                     vmcb->Control.ExitInfo1,    // P/RW/US/RSV/ID + nested bits
                     vmcb->State.Rip,
                     (UINT64)vcpu->CpuIndex);
    }

    // Stage C: #DB — nosso TF single-step (restore da sombra) ou #DB alheio
    // (debug do guest) que refletimos via EventInj sem avançar RIP.
    if (code == SVM_EXIT_EXCEPTION_DB) {
        vcpu->ExitCounts[20]++;
        BOOLEAN handled = FALSE;
        
        // Check NPT Shadow first (exec intercept single-step)
        if (vcpu->NptShadowState) {
            handled = NptShadowHandleDb(vcpu);
        }
        
        // Check SVM Shadow (MMIO single-step)
        if (!handled) {
            handled = SvmShadowHandleDb(vcpu);
        }
        
        if (!handled)
            vmcb->Control.EventInj = 0x80000301ULL;  // valid|exception|vector 1
        p->VmrunCount++;
        InterlockedIncrement64(&g_Hv.VmEntryCount);
        SVM_COMPENSATE_TSC();
        return HV_ACTION_RESUME;
    }

    // This is unreachable with B1's intercept vector. Preserve evidence and
    // force an explicit invariant failure rather than corrupting guest state.
    vcpu->LaunchError = (UINT32)code;
    KeBugCheckEx(0x48565356, code, vmcb->Control.ExitInfo1,
                 vmcb->Control.ExitInfo2, vcpu->CpuIndex);
}

// Restore the current guest OS context to native execution after VMMCALL or
// an invalid first entry. Called on the dedicated host stack with GIF=0.
UINT64 SvmPrepareNativeReturn(PVCPU vcpu)
{
    PSVM_VCPU p = SVM_PRIV(vcpu);
    PSVM_VMCB vmcb = p->Vmcb;
    UINT64 guestRflags = vmcb->State.Rflags | 2ULL;

    SvmAsmVmLoad(p->VmcbPa);      // current guest FS/GS/TR/LDTR + syscall MSRs
    if (__readcr3() != vmcb->State.Cr3)
        __writecr3(vmcb->State.Cr3);

    __writemsr(MSR_AMD_VM_HSAVE_PA, p->OriginalHsavePa);
    SvmAsmStgi();                 // must execute while EFER.SVME is still set
    __writemsr(MSR_AMD_EFER, p->OriginalEfer);
    p->RootActive = FALSE;
    return guestRflags;
}

static UINT32 SvmLaunch(PVCPU vcpu)
{
    if (vcpu->CpuIndex >= SVM_B1_ACTIVE_CPU_LIMIT) {
        vcpu->LaunchError = SVM_LAUNCH_STAGED_LIMIT;
        return SVM_WORKER_STAGED_LIMIT;
    }
    if (SvmAsmLaunchGuest(vcpu))
        return 0;                 // this return executes as the launched guest

    if (!vcpu->LaunchError)
        vcpu->LaunchError = 0xFFFFFFFFU;
    return SVM_WORKER_VMRUN_INVALID;
}

static VOID SvmEject(PVCPU vcpu)
{
    PSVM_VCPU p = SVM_PRIV(vcpu);
    if (!p || !p->RootActive)
        return;

    (VOID)SvmAsmEject(vcpu);
}

static VOID SvmRootLeave(PVCPU vcpu)
{
    PSVM_VCPU p = SVM_PRIV(vcpu);
    if (!p || !p->RootActive)
        return;
    __writemsr(MSR_AMD_VM_HSAVE_PA, p->OriginalHsavePa);
    __writemsr(MSR_AMD_EFER, p->OriginalEfer);
    p->RootActive = FALSE;
}

// Nested paging (B4): vtable HAL. Invalidate = TLB flush do ASID guest no
// próximo VMRUN (TlbControl já é FLUSH_GUEST por padrão — explícito aqui p/
// quando CleanBits/TlbControl forem otimizados).
static PVOID SvmNpBuildIdentity(VOID) { return (PVOID)NptBuildIdentity(); }
static VOID  SvmNpDestroy(PVOID np)   { NptDestroy((PEPT_STATE)np); }
static VOID  SvmNpInvalidate(PVCPU vcpu)
{
    SVM_PRIV(vcpu)->Vmcb->Control.TlbControl = SVM_TLB_FLUSH_GUEST;
}
static PEPT_STATE SvmGetEptState(PVCPU vcpu) { return SVM_PRIV(vcpu)->Npt; }

HV_HAL_OPS g_SvmOps = {
    SvmIsSupported,
    SvmVcpuAlloc,
    SvmVcpuFree,
    SvmRootEnter,
    SvmLaunch,
    SvmEject,
    SvmRootLeave,
    NULL,
    NULL,
    SvmNpBuildIdentity,
    SvmNpDestroy,
    SvmNpInvalidate,
    SvmGetEptState,
};
