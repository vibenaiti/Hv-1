// mo_cheat_engine.c — Modulo O: kernel-level cheat engine framework
// Foco: memory introspection / read / write / scan via hypervisor L0
//
// Fase atual: attach por PsLookupProcessByProcessId + KeStackAttachProcess,
// leitura/escrita via MmGetPhysicalAddress + MmCopyMemory(MM_COPY_MEMORY_PHYSICAL).
// Isso cobre o scaffolding sem depender do hypervisor estar ativo. A versao final
// usara walk de page tables guest e NPT shadow.

#include <ntifs.h>
#include <ntimage.h>
#include "mo_vanguard_internal.h"

#if !defined(_WIN64)
#error This module requires x64 kernel.
#endif

NTKERNELAPI PPEB PsGetProcessPeb(_In_ PEPROCESS Process);

// PROCESS_* access masks usadas por ZwOpenProcess (definidas em winnt.h,
// nao incluida automaticamente no WDK kernel).
#ifndef PROCESS_QUERY_INFORMATION
#define PROCESS_QUERY_INFORMATION (0x0400)
#endif
#ifndef PROCESS_VM_READ
#define PROCESS_VM_READ           (0x0010)
#endif
#ifndef PROCESS_VM_WRITE
#define PROCESS_VM_WRITE          (0x0020)
#endif
#ifndef PROCESS_VM_OPERATION
#define PROCESS_VM_OPERATION      (0x0008)
#endif

#ifdef ALLOC_PRAGMA
#pragma alloc_text(INIT, MoCheatEngineInitialize)
#pragma alloc_text(PAGE, MoCheatEngineCleanup)
#pragma alloc_text(PAGE, MoHandleCheatAttach)
#pragma alloc_text(PAGE, MoHandleCheatRead)
#pragma alloc_text(PAGE, MoHandleCheatWrite)
#pragma alloc_text(PAGE, MoHandleCheatScan)
#pragma alloc_text(PAGE, MoHandleCheatProtect)
#endif

#define MO_MAX_ATTACHED_PROCESSES 16

typedef struct _MO_ATTACHED_PROCESS {
    ULONG       ProcessId;
    PEPROCESS   Process;
    UINT64      Cr3;
    UINT64      Peb;
    UINT64      BaseAddress;
    ULONG_PTR   BaseSize;
    BOOLEAN     Active;
} MO_ATTACHED_PROCESS, *PMO_ATTACHED_PROCESS;

static BOOLEAN g_CheatEngineInitialized = FALSE;
static MO_ATTACHED_PROCESS g_Attached[MO_MAX_ATTACHED_PROCESSES];
static KSPIN_LOCK g_AttachedLock;

// WDK 10.0.28000 nao declara MmCopyVirtualMemory para kernel aqui —
// prototype manual (existe desde Win10 TH1, nt!MmCopyVirtualMemory).
NTKERNELAPI
NTSTATUS
MmCopyVirtualMemory(
    _In_ PEPROCESS SourceProcess,
    _In_ PVOID SourceAddress,
    _In_ PEPROCESS TargetProcess,
    _Out_ PVOID TargetAddress,
    _In_ SIZE_T BufferSize,
    _In_ KPROCESSOR_MODE PreviousMode,
    _Out_ PSIZE_T ReturnSize);

static PMO_ATTACHED_PROCESS MoCheatFindProcess(_In_ ULONG ProcessId)
{
    PMO_ATTACHED_PROCESS slot = NULL;
    KIRQL oldIrql;
    ULONG i;

    PAGED_CODE();

    KeAcquireSpinLock(&g_AttachedLock, &oldIrql);
    for (i = 0; i < MO_MAX_ATTACHED_PROCESSES; i++) {
        if (g_Attached[i].Active && g_Attached[i].ProcessId == ProcessId) {
            slot = &g_Attached[i];
            break;
        }
    }
    KeReleaseSpinLock(&g_AttachedLock, oldIrql);
    return slot;
}

static UINT64 MoGetProcessCr3(_In_ PEPROCESS Process)
{
    // Win10 19041: KPROCESS.DirectoryTableBase at EPROCESS+0x28.
    // EPROCESS starts with KPROCESS (Pcb), so DirectoryTableBase is at offset 0x28.
    return *(PUINT64)((PUCHAR)Process + 0x28);
}

static BOOLEAN MoReadProcessPebImageBase(
    _In_ PEPROCESS Process,
    _In_ UINT64 Peb,
    _Out_ PUINT64 ImageBase,
    _Out_ PULONG ImageSize)
{
    UINT64 base = 0;
    ULONG size = 0;
    BOOLEAN ok = FALSE;
    SIZE_T copied = 0;

    PAGED_CODE();
    *ImageBase = 0;
    *ImageSize = 0;
    if (!Peb)
        return FALSE;

    // v0.42: sem attach/SEH — MmCopyVirtualMemory e' seguro em imagem
    // mapeada (SEH nao despacha; ver MoCopyProcessMemory).
    // PEB+0x10 = ImageBaseAddress (user-mode pointer).
    if (!NT_SUCCESS(MmCopyVirtualMemory(Process, (PVOID)(ULONG_PTR)(Peb + 0x10),
                                        PsGetCurrentProcess(), &base,
                                        sizeof(base), KernelMode, &copied)) ||
        copied != sizeof(base) || base == 0) {
        return FALSE;
    }
    {
        // DOS header + NT headers via leitura cruzada (sem tocar VA do alvo
        // diretamente — excecao nao e' opcao no mapeado).
        IMAGE_DOS_HEADER dos;
        IMAGE_NT_HEADERS nt;
        RtlZeroMemory(&dos, sizeof(dos));
        RtlZeroMemory(&nt, sizeof(nt));
        copied = 0;
        if (!NT_SUCCESS(MmCopyVirtualMemory(Process, (PVOID)(ULONG_PTR)base,
                                            PsGetCurrentProcess(), &dos,
                                            sizeof(dos), KernelMode, &copied)) ||
            copied != sizeof(dos) || dos.e_magic != IMAGE_DOS_SIGNATURE) {
            return FALSE;
        }
        copied = 0;
        if (!NT_SUCCESS(MmCopyVirtualMemory(Process,
                                            (PVOID)(ULONG_PTR)(base + dos.e_lfanew),
                                            PsGetCurrentProcess(), &nt,
                                            sizeof(nt), KernelMode, &copied)) ||
            copied != sizeof(nt) || nt.Signature != IMAGE_NT_SIGNATURE) {
            return FALSE;
        }
        size = nt.OptionalHeader.SizeOfImage;
        ok = TRUE;
    }

    if (ok) {
        *ImageBase = base;
        *ImageSize = size;
    }
    return ok;
}

static PMO_ATTACHED_PROCESS MoCheatAttachProcessEx(
    _In_ ULONG ProcessId,
    _In_ PEPROCESS Process)
{
    PMO_ATTACHED_PROCESS slot = NULL;
    PMO_ATTACHED_PROCESS existing;
    KIRQL oldIrql;
    ULONG i;
    UINT64 peb;
    UINT64 imageBase = 0;
    ULONG imageSize = 0;

    PAGED_CODE();

    if (!Process)
        return NULL;

    existing = MoCheatFindProcess(ProcessId);
    if (existing) {
        ObDereferenceObject(Process);
        return existing;
    }

    peb = (UINT64)(ULONG_PTR)PsGetProcessPeb(Process);
    if (peb) {
        MoReadProcessPebImageBase(Process, peb, &imageBase, &imageSize);
    }

    KeAcquireSpinLock(&g_AttachedLock, &oldIrql);
    for (i = 0; i < MO_MAX_ATTACHED_PROCESSES; i++) {
        if (!g_Attached[i].Active) {
            slot = &g_Attached[i];
            break;
        }
    }
    if (slot) {
        slot->ProcessId = ProcessId;
        slot->Process = Process;
        slot->Cr3 = MoGetProcessCr3(Process);
        slot->Peb = peb;
        slot->BaseAddress = imageBase;
        slot->BaseSize = imageSize;
        slot->Active = TRUE;
    }
    KeReleaseSpinLock(&g_AttachedLock, oldIrql);

    if (!slot) {
        ObDereferenceObject(Process);
        return NULL;
    }

    KdPrint(("MO: attached PID %lu CR3=0x%llX Peb=0x%llX Base=0x%llX Size=0x%IX\n",
             ProcessId, slot->Cr3, slot->Peb, slot->BaseAddress, slot->BaseSize));
    return slot;
}

static PMO_ATTACHED_PROCESS MoCheatAttachProcess(_In_ ULONG ProcessId)
{
    NTSTATUS status;
    PEPROCESS process = NULL;

    PAGED_CODE();

    status = PsLookupProcessByProcessId((HANDLE)(ULONG_PTR)ProcessId, &process);
    if (!NT_SUCCESS(status)) {
        KdPrint(("MO: PsLookupProcessByProcessId(%lu) failed 0x%08X\n", ProcessId, status));
        return NULL;
    }
    return MoCheatAttachProcessEx(ProcessId, process);
}

static VOID MoCheatDetachProcess(_In_ PMO_ATTACHED_PROCESS Slot)
{
    KIRQL oldIrql;

    PAGED_CODE();

    if (!Slot)
        return;

    KeAcquireSpinLock(&g_AttachedLock, &oldIrql);
    if (Slot->Process) {
        ObDereferenceObject(Slot->Process);
    }
    RtlZeroMemory(Slot, sizeof(*Slot));
    KeReleaseSpinLock(&g_AttachedLock, oldIrql);
}

NTSTATUS MoCheatEngineInitialize(VOID)
{
    PAGED_CODE();
    KeInitializeSpinLock(&g_AttachedLock);
    RtlZeroMemory(g_Attached, sizeof(g_Attached));
    g_CheatEngineInitialized = TRUE;
    KdPrint(("MO: cheat engine initialized\n"));
    return STATUS_SUCCESS;
}

VOID MoCheatEngineCleanup(VOID)
{
    ULONG i;

    PAGED_CODE();

    for (i = 0; i < MO_MAX_ATTACHED_PROCESSES; i++) {
        if (g_Attached[i].Active) {
            ObDereferenceObject(g_Attached[i].Process);
        }
    }
    RtlZeroMemory(g_Attached, sizeof(g_Attached));
    g_CheatEngineInitialized = FALSE;
    KdPrint(("MO: cheat engine cleanup\n"));
}

NTSTATUS MoHandleCheatAttach(
    _Inout_ PVOID Buffer,
    _In_ ULONG InLen,
    _In_ ULONG OutLen,
    _Out_ PULONG_PTR Info)
{
    PMO_CHEAT_ATTACH_REQUEST req;
    PMO_CHEAT_ATTACH_RESPONSE res;
    PMO_ATTACHED_PROCESS slot;
    ULONG pid;
    ULONG flags;

    PAGED_CODE();
    *Info = 0;
    if (InLen < sizeof(MO_CHEAT_ATTACH_REQUEST) ||
        OutLen < sizeof(MO_CHEAT_ATTACH_RESPONSE)) {
        return STATUS_BUFFER_TOO_SMALL;
    }

    req = (PMO_CHEAT_ATTACH_REQUEST)Buffer;
    pid = req->ProcessId;
    flags = req->Flags;

    res = (PMO_CHEAT_ATTACH_RESPONSE)Buffer;
    RtlZeroMemory(res, sizeof(*res));

    UNREFERENCED_PARAMETER(flags);

    slot = MoCheatAttachProcess(pid);
    if (!slot) {
        res->Status = MoErrorTargetNotFound;
        *Info = sizeof(MO_CHEAT_ATTACH_RESPONSE);
        return STATUS_SUCCESS;
    }

    res->Status = MoSuccess;
    res->Cr3 = slot->Cr3;
    res->Peb = slot->Peb;
    res->BaseAddress = slot->BaseAddress;
    res->BaseSize = slot->BaseSize;

    *Info = sizeof(MO_CHEAT_ATTACH_RESPONSE);
    return STATUS_SUCCESS;
}

// v0.45: R/W de processo por CR3-walk + acesso FISICO.
// Motivo (evidencia LUNE 2026-10-24): vgk hooka MmCopyVirtualMemory por IAT
// (e so ela). O caminho MmCopyVirtualMemory do v0.42 passa PELO gancho do
// vgk. Este caminho nao chama API de processo nenhuma: traduz VA->PA andando
// as tabelas de pagina do alvo via leitura fisica e acessa o PA direto.
// Sem attach, sem handle, sem SEH (fisico nao falta apos walk validado).
#define MO_PAGE_PRESENT  0x1ULL
#define MO_PAGE_PS       0x80ULL   // large page (2MB/1GB)
#define MO_PA_MASK       0x000FFFFFFFFFF000ULL

static BOOLEAN MoPhysRead(_In_ UINT64 Pa, _Out_ PVOID Buf, _In_ ULONG Size)
{
    MM_COPY_ADDRESS src;
    SIZE_T copied = 0;
    NTSTATUS st;
    src.PhysicalAddress.QuadPart = (LONGLONG)Pa;
    st = MmCopyMemory(Buf, src, Size, MM_COPY_MEMORY_PHYSICAL, &copied);
    return NT_SUCCESS(st) && copied == Size;
}

static BOOLEAN MoPhysWrite(_In_ UINT64 Pa, _In_ const VOID* Buf, _In_ ULONG Size)
{
    PHYSICAL_ADDRESS pa;
    PVOID va;
    pa.QuadPart = (LONGLONG)Pa;
    va = MmMapIoSpace(pa, Size, MmCached);   // RAM mapeada nao falta (walk validou)
    if (!va)
        return FALSE;
    RtlCopyMemory(va, Buf, Size);
    MmUnmapIoSpace(va, Size);
    return TRUE;
}

// Traduz VA->PA pelas tabelas do alvo (4 niveis, large pages 2M/1G).
static BOOLEAN MoTranslateVa(_In_ UINT64 Cr3, _In_ UINT64 Va, _Out_ UINT64* PaOut)
{
    UINT64 entry;
    UINT64 table = Cr3 & MO_PA_MASK;
    int level;

    *PaOut = 0;
    for (level = 3; level >= 0; --level) {
        // PML4 idx = Va>>39, PDPT = >>30, PD = >>21, PT = >>12
        UINT64 idx = (Va >> (12 + level * 9)) & 0x1FFULL;
        if (!MoPhysRead(table + idx * 8, &entry, sizeof(entry)))
            return FALSE;
        if (!(entry & MO_PAGE_PRESENT))
            return FALSE;
        if (level == 2 && (entry & MO_PAGE_PS)) {   // 1GB
            *PaOut = (entry & 0x000FFFFFC0000000ULL) | (Va & 0x3FFFFFFFULL);
            return TRUE;
        }
        if (level == 1 && (entry & MO_PAGE_PS)) {   // 2MB
            *PaOut = (entry & 0x000FFFFFFFE00000ULL) | (Va & 0x1FFFFFULL);
            return TRUE;
        }
        table = entry & MO_PA_MASK;
    }
    *PaOut = table | (Va & 0xFFFULL);
    return TRUE;
}

static NTSTATUS MoCopyProcessMemoryPhys(
    _In_ PMO_ATTACHED_PROCESS Slot,
    _In_ UINT64 Address,
    _In_ ULONG Size,
    _In_ BOOLEAN Write,
    _Inout_ PVOID Data)
{
    ULONG done = 0;
    PUCHAR data = (PUCHAR)Data;

    PAGED_CODE();

    if (!Slot || !Slot->Active)
        return STATUS_INVALID_PARAMETER;
    if (Size == 0)
        return STATUS_SUCCESS;
    if (Slot->Cr3 == 0)
        return STATUS_UNSUCCESSFUL;

    while (done < Size) {
        UINT64 pa;
        ULONG chunk;
        ULONG pageOff = (ULONG)((Address + done) & 0xFFFULL);

        if (!MoTranslateVa(Slot->Cr3, Address + done, &pa))
            return STATUS_UNSUCCESSFUL;   // pagina nao-presente no alvo
        chunk = PAGE_SIZE - pageOff;
        if (chunk > Size - done)
            chunk = Size - done;
        if (Write) {
            if (!MoPhysWrite(pa, data + done, chunk))
                return STATUS_UNSUCCESSFUL;
        } else {
            if (!MoPhysRead(pa, data + done, chunk))
                return STATUS_UNSUCCESSFUL;
        }
        done += chunk;
    }
    return STATUS_SUCCESS;
}

static NTSTATUS MoCopyProcessMemory(
    _In_ PMO_ATTACHED_PROCESS Slot,
    _In_ UINT64 Address,
    _In_ ULONG Size,
    _In_ BOOLEAN Write,
    _Inout_ PVOID Data)
{
    SIZE_T copied = 0;
    NTSTATUS status;

    PAGED_CODE();

    if (!Slot || !Slot->Active)
        return STATUS_INVALID_PARAMETER;
    if (Size == 0)
        return STATUS_SUCCESS;

    // v0.45: caminho primario = CR3-walk fisico (invisivel ao IAT hook do
    // vgk em MmCopyVirtualMemory). Fallback: MmCopyVirtualMemory (coberto
    // pelo hook — usar so se o walk falhar por motivo transitório).
    status = MoCopyProcessMemoryPhys(Slot, Address, Size, Write, Data);
    if (NT_SUCCESS(status))
        return status;

    if (Write) {
        status = MmCopyVirtualMemory(PsGetCurrentProcess(), Data,
                                     Slot->Process, (PVOID)(ULONG_PTR)Address,
                                     Size, KernelMode, &copied);
    } else {
        status = MmCopyVirtualMemory(Slot->Process, (PVOID)(ULONG_PTR)Address,
                                     PsGetCurrentProcess(), Data,
                                     Size, KernelMode, &copied);
    }

    if (NT_SUCCESS(status) && copied == 0)
        status = STATUS_UNSUCCESSFUL;
    return status;
}

NTSTATUS MoHandleCheatRead(
    _Inout_ PVOID Buffer,
    _In_ ULONG InLen,
    _In_ ULONG OutLen,
    _Out_ PULONG_PTR Info)
{
    PMO_CHEAT_RW_REQUEST req;
    PMO_CHEAT_RW_RESPONSE res;
    PMO_ATTACHED_PROCESS slot;
    NTSTATUS status;
    ULONG dataOff, maxSize;
    ULONG pid;
    UINT64 address;
    ULONG size;

    PAGED_CODE();
    *Info = 0;

    dataOff = FIELD_OFFSET(MO_CHEAT_RW_REQUEST, Data);
    if (InLen < dataOff + sizeof(((PMO_CHEAT_RW_REQUEST)0)->Data))
        return STATUS_BUFFER_TOO_SMALL;

    req = (PMO_CHEAT_RW_REQUEST)Buffer;
    if (InLen < dataOff + req->Size)
        return STATUS_BUFFER_TOO_SMALL;

    pid = req->ProcessId;
    address = req->Address;
    size = req->Size;

    maxSize = (OutLen > (ULONG)FIELD_OFFSET(MO_CHEAT_RW_RESPONSE, Data))
                ? OutLen - (ULONG)FIELD_OFFSET(MO_CHEAT_RW_RESPONSE, Data)
                : 0;
    if (size > maxSize)
        return STATUS_BUFFER_TOO_SMALL;

    res = (PMO_CHEAT_RW_RESPONSE)Buffer;
    RtlZeroMemory(res, OutLen);

    slot = MoCheatFindProcess(pid);
    if (!slot) {
        res->Status = MoErrorNotInitialized;
        *Info = sizeof(MO_CHEAT_RW_RESPONSE);
        return STATUS_SUCCESS;
    }

    status = MoCopyProcessMemory(slot, address, size, FALSE, res->Data);
    if (NT_SUCCESS(status)) {
        res->Status = MoSuccess;
        res->Transferred = size;
        *Info = (ULONG)FIELD_OFFSET(MO_CHEAT_RW_RESPONSE, Data) + size;
    } else {
        res->Status = MoErrorGeneric;
        res->Transferred = 0;
        *Info = sizeof(MO_CHEAT_RW_RESPONSE);
    }
    return STATUS_SUCCESS;
}

NTSTATUS MoHandleCheatWrite(
    _Inout_ PVOID Buffer,
    _In_ ULONG InLen,
    _In_ ULONG OutLen,
    _Out_ PULONG_PTR Info)
{
    PMO_CHEAT_RW_REQUEST req;
    PMO_CHEAT_RW_RESPONSE res;
    PMO_ATTACHED_PROCESS slot;
    NTSTATUS status;
    ULONG dataOff;
    ULONG pid;
    UINT64 address;
    ULONG size;
    PUCHAR data;

    PAGED_CODE();
    *Info = 0;
    UNREFERENCED_PARAMETER(OutLen);

    dataOff = FIELD_OFFSET(MO_CHEAT_RW_REQUEST, Data);
    if (InLen < dataOff + sizeof(((PMO_CHEAT_RW_REQUEST)0)->Data))
        return STATUS_BUFFER_TOO_SMALL;

    req = (PMO_CHEAT_RW_REQUEST)Buffer;
    if (InLen < dataOff + req->Size)
        return STATUS_BUFFER_TOO_SMALL;

    pid = req->ProcessId;
    address = req->Address;
    size = req->Size;
    data = req->Data;

    res = (PMO_CHEAT_RW_RESPONSE)Buffer;
    RtlZeroMemory(res, sizeof(*res));

    slot = MoCheatFindProcess(pid);
    if (!slot) {
        res->Status = MoErrorNotInitialized;
        *Info = sizeof(MO_CHEAT_RW_RESPONSE);
        return STATUS_SUCCESS;
    }

    status = MoCopyProcessMemory(slot, address, size, TRUE, data);
    if (NT_SUCCESS(status)) {
        res->Status = MoSuccess;
        res->Transferred = size;
    } else {
        res->Status = MoErrorGeneric;
        res->Transferred = 0;
    }
    *Info = sizeof(MO_CHEAT_RW_RESPONSE);
    return STATUS_SUCCESS;
}

NTSTATUS MoHandleCheatScan(
    _Inout_ PVOID Buffer,
    _In_ ULONG InLen,
    _In_ ULONG OutLen,
    _Out_ PULONG_PTR Info)
{
    PMO_CHEAT_SCAN_REQUEST req;
    PMO_CHEAT_SCAN_RESULT res;
    PMO_ATTACHED_PROCESS slot;
    ULONG patOff, maxMatches;
    UINT64 addr;
    PUCHAR page = NULL;
    NTSTATUS status;
    ULONG matchCount = 0;
    ULONG pid;
    UINT64 startVa, endVa;
    ULONG patLen;
    PUCHAR pattern;

    PAGED_CODE();
    *Info = 0;

    patOff = FIELD_OFFSET(MO_CHEAT_SCAN_REQUEST, Pattern);
    if (InLen < patOff + sizeof(((PMO_CHEAT_SCAN_REQUEST)0)->Pattern))
        return STATUS_BUFFER_TOO_SMALL;

    req = (PMO_CHEAT_SCAN_REQUEST)Buffer;
    if (InLen < patOff + req->PatternLength)
        return STATUS_BUFFER_TOO_SMALL;

    pid = req->ProcessId;
    startVa = req->StartVa;
    endVa = req->EndVa;
    patLen = req->PatternLength;
    pattern = req->Pattern;

    if (OutLen < sizeof(MO_CHEAT_SCAN_RESULT))
        return STATUS_BUFFER_TOO_SMALL;

    res = (PMO_CHEAT_SCAN_RESULT)Buffer;
    RtlZeroMemory(res, sizeof(*res));

    slot = MoCheatFindProcess(pid);
    if (!slot) {
        res->Status = MoErrorNotInitialized;
        *Info = sizeof(MO_CHEAT_SCAN_RESULT);
        return STATUS_SUCCESS;
    }

    if (patLen == 0 || startVa >= endVa) {
        res->Status = MoErrorInvalidParameter;
        *Info = sizeof(MO_CHEAT_SCAN_RESULT);
        return STATUS_SUCCESS;
    }

    page = (PUCHAR)ExAllocatePool2(POOL_FLAG_NON_PAGED, PAGE_SIZE, 'MOSC');
    if (!page) {
        res->Status = MoErrorGeneric;
        *Info = sizeof(MO_CHEAT_SCAN_RESULT);
        return STATUS_SUCCESS;
    }

    maxMatches = RTL_NUMBER_OF(res->Matches);

    for (addr = startVa; addr + patLen <= endVa; addr += PAGE_SIZE) {
        ULONG chunk = (endVa - addr > PAGE_SIZE) ? PAGE_SIZE : (ULONG)(endVa - addr);
        ULONG i;
        if (chunk < patLen)
            break;

        status = MoCopyProcessMemory(slot, addr, chunk, FALSE, page);
        if (!NT_SUCCESS(status))
            continue;

        for (i = 0; i <= chunk - patLen; i++) {
            if (RtlCompareMemory(page + i, pattern, patLen) == patLen) {
                if (matchCount < maxMatches) {
                    res->Matches[matchCount] = addr + i;
                }
                matchCount++;
                if (matchCount >= maxMatches)
                    goto Done;
            }
        }
    }

Done:
    if (page)
        ExFreePoolWithTag(page, 'MOSC');

    res->Status = MoSuccess;
    res->MatchCount = matchCount;
    *Info = sizeof(MO_CHEAT_SCAN_RESULT);
    return STATUS_SUCCESS;
}

NTSTATUS MoHandleCheatProtect(
    _Inout_ PVOID Buffer,
    _In_ ULONG InLen,
    _In_ ULONG OutLen,
    _Out_ PULONG_PTR Info)
{
    PMO_CHEAT_ATTACH_REQUEST req; // mesmo layout: PID + flags

    PAGED_CODE();
    *Info = 0;
    UNREFERENCED_PARAMETER(OutLen);

    if (InLen < sizeof(MO_CHEAT_ATTACH_REQUEST))
        return STATUS_BUFFER_TOO_SMALL;

    req = (PMO_CHEAT_ATTACH_REQUEST)Buffer;
    UNREFERENCED_PARAMETER(req);

    // TODO: NPT shadow write-watch na regiao do processo alvo. Requer hypervisor
    // ativo e integracao com NptShadowRegisterRegion. Ainda nao implementado.
    return STATUS_NOT_IMPLEMENTED;
}
