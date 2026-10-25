// ============================================================================
// svm/npt.c — AMD NPT: identity map 0..MaxGpa com large pages 2MB (B4).
// Espelho ESTRUTURAL de vmx/ept.c: mesmo esqueleto (PML4->PDPT->PD com
// leaves 2MB uniformes, sem 1GB), mesma policy de memtype (WB se a large
// page é inteiramente RAM, UC caso contrário), mesmo registry PA->VA.
// Diferenças = apenas o layout de bits da entrada (AMD64 nested PTE):
//   bit0 P, bit1 RW, bit2 US, bit3 PWT, bit4 PCD, bit7 PS, bit12 PAT
//   Permissão de execução: NX(bit63)=0 sempre — NPT não tem X bit de EPT.
//   Memtype indexa o PAT MSR do HOST (default PAT0=WB .. PAT3=UC):
//   WB = 0, UC = PWT|PCD.
// EPT_STATE (hvcore.h) é reutilizada — a struct é agnóstica de formato.
// ============================================================================
#include <ntddk.h>
#include "hv_svm.h"
#include "npt.h"
#include "ept.h"

#define NPT_PRESENT     (1ULL << 0)
#define NPT_RW          (1ULL << 1)
#define NPT_US          (1ULL << 2)
#define NPT_PWT         (1ULL << 3)
#define NPT_PCD         (1ULL << 4)
#define NPT_PS          (1ULL << 7)   // large page (PDE=2MB; não usamos 1GB)
#define NPT_ADDR_MASK   (~0xFFFULL)

#define NPT_MT_WB       0ULL
#define NPT_MT_UC       (NPT_PWT | NPT_PCD)   // índice 3 do PAT host = UC

// Permissões full: guest CPL0 roda com US=1 sem efeito; manter uniforme.
#define NPT_PERMS       (NPT_PRESENT | NPT_RW | NPT_US)
#define NPT_LEAF_2M(mt) (NPT_PERMS | NPT_PS | (mt))

#define NPT_ENTRIES     512
#define NPT_GPA_1GB     (1ULL << 30)
#define NPT_GPA_2MB     (2ULL * 1024 * 1024)
#define NPT_GPA_4KB     0x1000ULL
#define NPT_PML4_IDX(g) (((g) >> 39) & 0x1FF)
#define NPT_PDPT_IDX(g) (((g) >> 30) & 0x1FF)
#define NPT_PD_IDX(g)   (((g) >> 21) & 0x1FF)
#define NPT_PT_IDX(g)   (((g) >> 12) & 0x1FF)

// ----------------------------------------------------------------------------
// Registry PA->VA (mesma lógica de ept.c — duplicada de propósito: refatorar
// o EPT provado em produção p/ compartilhar ~80 linhas não compensa o risco)
// ----------------------------------------------------------------------------
static PVOID NptPaToVa(PEPT_STATE ept, UINT64 pa)
{
    for (ULONG i = 0; i < ept->RegistryCount; i++)
        if (ept->Registry[i].Pa == pa)
            return ept->Registry[i].Va;
    return NULL;
}

static BOOLEAN NptRegister(PEPT_STATE ept, UINT64 pa, PVOID va)
{
    if (ept->RegistryCount == ept->RegistryCap)
        return FALSE;                    // cap pré-dimensionado no build
    ept->Registry[ept->RegistryCount].Pa = pa;
    ept->Registry[ept->RegistryCount].Va = va;
    ept->RegistryCount++;
    return TRUE;
}

static UINT64* NptAllocTable(PEPT_STATE ept, UINT64* paOut)
{
    PVOID va = ExAllocatePool2(POOL_FLAG_NON_PAGED, PAGE_SIZE, HV_TAG_NPT);
    if (!va) return NULL;
    RtlZeroMemory(va, PAGE_SIZE);
    PHYSICAL_ADDRESS pa = MmGetPhysicalAddress(va);
    if ((pa.QuadPart & (NPT_GPA_4KB - 1)) != 0) {
        ULONG cpu = HvCurrentCpuIndex();
        if (cpu < HV_MAX_CPUS)
            InterlockedIncrement64(&g_Hv.PerCpuNptAlignmentFailureCount[cpu]);
        NT_ASSERT((pa.QuadPart & (NPT_GPA_4KB - 1)) == 0);
        ExFreePoolWithTag(va, HV_TAG_NPT);
        return NULL;
    }
    if (!NptRegister(ept, (UINT64)pa.QuadPart, va)) {
        ExFreePoolWithTag(va, HV_TAG_NPT);
        return NULL;
    }
    *paOut = (UINT64)pa.QuadPart;
    return (UINT64*)va;
}

// ----------------------------------------------------------------------------
// Memtype: WB somente se a large page 2MB está INTEIRA dentro de uma faixa
// RAM. Bordas RAM/MMIO ficam UC (mais lento, sem alias de cache perigoso).
// ----------------------------------------------------------------------------
static BOOLEAN NptLargePageIsEntirelyRam(PHYSICAL_MEMORY_RANGE* ranges,
                                         ULONG count, UINT64 gpa)
{
    for (ULONG i = 0; i < count; i++) {
        UINT64 base = (UINT64)ranges[i].BaseAddress.QuadPart;
        UINT64 end  = base + (UINT64)ranges[i].NumberOfBytes.QuadPart;
        if (gpa >= base && gpa + NPT_GPA_2MB <= end)
            return TRUE;
    }
    return FALSE;
}

// ----------------------------------------------------------------------------
// NptBuildIdentity — 1:1 até o topo da RAM (arredondado 1GB, mínimo 4GB),
// estendido até a largura física da CPU p/ MMIO alto (cap 1TB/512GB).
// Sem 1GB pages: walk sempre PML4->PDPT->PD — simplifica split (Stage C).
// ----------------------------------------------------------------------------
ULONG NptHideVmmPages(_Inout_ PEPT_STATE ept);   // fwd (definida abaixo)
PEPT_STATE NptBuildIdentity(VOID)
{
    PHYSICAL_MEMORY_RANGE* ranges = MmGetPhysicalMemoryRanges();
    if (!ranges) return NULL;

    ULONG rangeCount = 0;
    UINT64 maxGpa = 0;
    while (ranges[rangeCount].NumberOfBytes.QuadPart != 0) {
        UINT64 end = (UINT64)ranges[rangeCount].BaseAddress.QuadPart +
                     (UINT64)ranges[rangeCount].NumberOfBytes.QuadPart;
        if (end > maxGpa) maxGpa = end;
        rangeCount++;
    }
    maxGpa = (maxGpa + NPT_GPA_1GB - 1) & ~(NPT_GPA_1GB - 1);
    if (maxGpa < 4 * NPT_GPA_1GB) maxGpa = 4 * NPT_GPA_1GB;

    // MMIO acima do topo da RAM (BARs, remap de firmware): cobrir até a
    // largura física efetiva da CPU, com cap (tabelas ~4MB no pior caso).
    {
        int cpuInfo[4] = {0};
        __cpuid(cpuInfo, 0x80000008);
        UINT32 physBits = (UINT32)cpuInfo[0] & 0xFF;
        if (physBits >= 32 && physBits < 64) {
            UINT64 cap = (physBits >= 40) ? (1024ULL * NPT_GPA_1GB)
                                          : (512ULL * NPT_GPA_1GB);
            UINT64 physTop = (1ULL << physBits);
            if (physTop > cap) physTop = cap;
            if (physTop > maxGpa) maxGpa = physTop;
        }
    }

    ULONG nPdpt = (ULONG)((maxGpa + (NPT_GPA_1GB * NPT_ENTRIES) - 1) /
                          (NPT_GPA_1GB * NPT_ENTRIES));
    ULONG nPd   = (ULONG)(maxGpa / NPT_GPA_1GB);
    // PML4 + PDPTs + PDs + margem p/ PTs de split (Stage C) + margem p/ os
    // splits do HIDE_VMM (uma PT por frame de 2MB que contem tabelas).
    ULONG regCap = 1 + nPdpt + nPd + 64 + 512;

    PEPT_STATE ept = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*ept), HV_TAG_NPT);
    if (!ept) { ExFreePool(ranges); return NULL; }
    RtlZeroMemory(ept, sizeof(*ept));
    ept->MaxGpa = maxGpa;

    ept->Registry = ExAllocatePool2(POOL_FLAG_NON_PAGED,
                                    regCap * sizeof(EPT_PAGE_REC), HV_TAG_NPT);
    if (!ept->Registry) {
        ExFreePoolWithTag(ept, HV_TAG_NPT);
        ExFreePool(ranges);
        return NULL;
    }
    ept->RegistryCap = regCap;

    UINT64 pml4Pa;
    ept->Pml4 = NptAllocTable(ept, &pml4Pa);
    if (!ept->Pml4) goto fail;
    ept->Pml4Pa = pml4Pa;
    UINT64* pml4 = (UINT64*)ept->Pml4;

    for (ULONG i4 = 0; i4 < nPdpt; i4++) {
        UINT64 pdptPa;
        UINT64* pdpt = NptAllocTable(ept, &pdptPa);
        if (!pdpt) goto fail;
        pml4[i4] = pdptPa | NPT_PERMS;

        for (ULONG i3 = 0; i3 < NPT_ENTRIES; i3++) {
            UINT64 gbBase = ((UINT64)i4 * NPT_ENTRIES + i3) * NPT_GPA_1GB;
            if (gbBase >= maxGpa) break;

            UINT64 pdPa;
            UINT64* pd = NptAllocTable(ept, &pdPa);
            if (!pd) goto fail;
            pdpt[i3] = pdPa | NPT_PERMS;

            for (ULONG i2 = 0; i2 < NPT_ENTRIES; i2++) {
                UINT64 gpa = gbBase + (UINT64)i2 * NPT_GPA_2MB;
                UINT64 mt = NptLargePageIsEntirelyRam(ranges, rangeCount, gpa)
                                ? NPT_MT_WB : NPT_MT_UC;
                pd[i2] = gpa | NPT_LEAF_2M(mt);
            }
        }
    }
    ExFreePool(ranges);
#if !defined(HV_NPT_HIDE_VMM) || (HV_NPT_HIDE_VMM != 0)
    // ATENCAO (Adendo 9, 2026-10-24): build default NAO chega aqui — o bat
    // injeta /DHV_NPT_HIDE_VMM=0 por padrao. Esconder as tabelas mina paginas
    // de RAM usavel do guest: sob pressao de memoria (jogo/churn) o Windows
    // aloca a pagina -> #NPF not-present -> HVR1/freeze. Confirmado A/B.
    ept->HiddenVmmPages = NptHideVmmPages(ept);
#endif
    KdPrint(("HvCore/NPT: identity 0..%llx tabelas=%lu\n",
             maxGpa, ept->RegistryCount));
    return ept;

fail:
    NptDestroy(ept);
    ExFreePool(ranges);
    return NULL;
}

VOID NptDestroy(PEPT_STATE ept)
{
    if (!ept) return;
    if (ept->Registry) {
        for (ULONG i = 0; i < ept->RegistryCount; i++)
            if (ept->Registry[i].Va)
                ExFreePoolWithTag(ept->Registry[i].Va, HV_TAG_NPT);
        ExFreePoolWithTag(ept->Registry, HV_TAG_NPT);
    }
    ExFreePoolWithTag(ept, HV_TAG_NPT);
}

UINT64 NptGetEptp(PEPT_STATE ept)
{
    if (!ept) return 0;
    return ept->Pml4Pa;
}

// ----------------------------------------------------------------------------
// Split 2MB -> 4KB (idempotente; Stage C — shadowing). Preenche a PT INTEIRA
// antes de publicar o PDE. SÓ em PASSIVE — nunca em root mode. Flush TLB é
// dever do caller (TlbControl já força flush a cada VMRUN no B4).
// ----------------------------------------------------------------------------
BOOLEAN NptSplit2Mb(PEPT_STATE ept, UINT64 gpa)
{
    if (!ept || gpa >= ept->MaxGpa) return FALSE;
    UINT64* pml4 = (UINT64*)ept->Pml4;
    if (!(pml4[NPT_PML4_IDX(gpa)] & NPT_PRESENT)) return FALSE;
    UINT64* pdpt = NptPaToVa(ept, pml4[NPT_PML4_IDX(gpa)] & NPT_ADDR_MASK);
    if (!pdpt || !(pdpt[NPT_PDPT_IDX(gpa)] & NPT_PRESENT)) return FALSE;
    if (pdpt[NPT_PDPT_IDX(gpa)] & NPT_PS) return FALSE;   // 1GB: não geramos
    UINT64* pd = NptPaToVa(ept, pdpt[NPT_PDPT_IDX(gpa)] & NPT_ADDR_MASK);
    if (!pd) return FALSE;

    UINT64* pde = &pd[NPT_PD_IDX(gpa)];
    if (!(*pde & NPT_PS))
        return TRUE;                                      // já split

    UINT64 ptPa;
    UINT64* pt = NptAllocTable(ept, &ptPa);
    if (!pt) return FALSE;

    UINT64 pageBase = gpa & ~(NPT_GPA_2MB - 1);
    UINT64 mt       = *pde & (NPT_PWT | NPT_PCD | (1ULL << 12));
    for (ULONG i = 0; i < NPT_ENTRIES; i++)
        pt[i] = (pageBase + (UINT64)i * NPT_GPA_4KB) | NPT_PERMS | mt;

    *pde = ptPa | NPT_PERMS;                              // publica por último
    return TRUE;
}

// PTE 4KB de um GPA splittado; NULL se não split (ou fora do mapa).
UINT64* NptGetPte(PEPT_STATE ept, UINT64 gpa)
{
    if (!ept || gpa >= ept->MaxGpa) return NULL;
    UINT64* pml4 = (UINT64*)ept->Pml4;
    if (!(pml4[NPT_PML4_IDX(gpa)] & NPT_PRESENT)) return NULL;
    UINT64* pdpt = NptPaToVa(ept, pml4[NPT_PML4_IDX(gpa)] & NPT_ADDR_MASK);
    if (!pdpt || !(pdpt[NPT_PDPT_IDX(gpa)] & NPT_PRESENT)) return NULL;
    UINT64* pd = NptPaToVa(ept, pdpt[NPT_PDPT_IDX(gpa)] & NPT_ADDR_MASK);
    if (!pd) return NULL;
    UINT64 pde = pd[NPT_PD_IDX(gpa)];
    if (pde & NPT_PS) return NULL;                        // não splittado
    UINT64* pt = NptPaToVa(ept, pde & NPT_ADDR_MASK);
    if (!pt) return NULL;
    return &pt[NPT_PT_IDX(gpa)];
}

// ----------------------------------------------------------------------------
// HV_NPT_HIDE_VMM (default ON; /DHV_NPT_HIDE_VMM=0 desliga):
// as paginas fisicas das TABELAS NPT ficam NOT-PRESENT no NPT do guest
// (padrao hvpp; LUNE checklist #2 "regiao do VMM = not-present").
// Motivo (Fase 6.5, dumps 102026-5421/13359): ponteiros do kernel do guest
// apareciam corrompidos com valores com cara de PA/PTE 30-75s apos o launch —
// com as tabelas escondidas, qualquer acesso do guest a elas vira #NPF ->
// caminho de falha HVR1 COM dump (evidencia) em vez de corromper em silencio.
// O host (root mode) nao usa NPT — zero efeito no proprio hypervisor.
// Roda em PASSIVE, dentro do build, antes de qualquer VMRUN.
// ----------------------------------------------------------------------------
ULONG NptHideVmmPages(_Inout_ PEPT_STATE ept)
{
    if (!ept || !ept->Registry) return 0;
    ULONG hidden = 0;
    // Fixpoint: o split registra PTs novas no MESMO registry — elas tambem
    // sao tabelas NPT e devem ser escondidas; RegistryCount e' re-lido a cada
    // iteracao. Termina: cada frame de 2MB splita uma unica vez. Esconder so
    // afeta o que o GUEST enxerga (o walker de hardware le SPA direto).
    for (ULONG i = 0; i < ept->RegistryCount; i++) {
        UINT64 pa = ept->Registry[i].Pa;
        if (!pa) continue;
        if (!NptSplit2Mb(ept, pa)) continue;   // registry cheio/edge: parcial
        UINT64* pte = NptGetPte(ept, pa);
        if (!pte || !(*pte & NPT_PRESENT)) continue;
        *pte = *pte & ~(UINT64)NPT_PRESENT;
        hidden++;
    }
    KdPrint(("HvCore/NPT: VMM pages hidden no guest NPT: %lu\n", hidden));
    return hidden;
}
