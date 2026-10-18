// mo_cheat_engine.c — Modulo O: kernel-level cheat engine framework
// Foco: memory introspection / read / write / scan via hypervisor L0
//
// Fase atual: attach por PsLookupProcessByProcessId + KeStackAttachProcess,
// leitura/escrita via MmGetPhysicalAddress + MmCopyMemory(MM_COPY_MEMORY_PHYSICAL).
// Isso cobre o scaffolding sem depender do hypervisor estar ativo. A versao final
// usara walk de page tables guest e NPT shadow.

#include <ntifs.h>
#include "mo_vanguard_internal.h"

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

static PMO_ATTACHED_PROCESS MoCheatAttachProcess(_In_ ULONG ProcessId)
{
    NTSTATUS status;
    PEPROCESS process = NULL;
    PMO_ATTACHED_PROCESS slot = NULL;
    PMO_ATTACHED_PROCESS existing;
    KIRQL oldIrql;
    ULONG i;

    PAGED_CODE();

    existing = MoCheatFindProcess(ProcessId);
    if (existing)
        return existing;

    status = PsLookupProcessByProcessId((HANDLE)(ULONG_PTR)ProcessId, &process);
    if (!NT_SUCCESS(status)) {
        KdPrint(("MO: PsLookupProcessByProcessId(%lu) failed 0x%08X\n", ProcessId, status));
        return NULL;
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
        slot->Process = process;
        slot->Cr3 = 0;
        slot->Peb = 0;
        slot->BaseAddress = 0;
        slot->BaseSize = 0; // TODO: obter via VAD/PEB
        slot->Active = TRUE;
    }
    KeReleaseSpinLock(&g_AttachedLock, oldIrql);

    if (!slot) {
        ObDereferenceObject(process);
        return NULL;
    }

    // ObReferenceObjectByHandle ja feita por PsLookupProcessByProcessId;
    // mantemos a referencia ate detach.
    KdPrint(("MO: attached PID %lu CR3=0x%llX Peb=0x%llX Base=0x%llX\n",
             ProcessId, slot->Cr3, slot->Peb, slot->BaseAddress));
    return slot;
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

    PAGED_CODE();
    *Info = 0;
    if (InLen < sizeof(MO_CHEAT_ATTACH_REQUEST) ||
        OutLen < sizeof(MO_CHEAT_ATTACH_RESPONSE)) {
        return STATUS_BUFFER_TOO_SMALL;
    }

    req = (PMO_CHEAT_ATTACH_REQUEST)Buffer;
    res = (PMO_CHEAT_ATTACH_RESPONSE)Buffer;
    RtlZeroMemory(res, sizeof(*res));

    slot = MoCheatAttachProcess(req->ProcessId);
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

static NTSTATUS MoCopyProcessMemory(
    _In_ PMO_ATTACHED_PROCESS Slot,
    _In_ UINT64 Address,
    _In_ ULONG Size,
    _In_ BOOLEAN Write,
    _Inout_ PVOID Data)
{
    NTSTATUS status = STATUS_SUCCESS;
    KAPC_STATE apcState;
    SIZE_T copied = 0;
    PUCHAR guestVa = (PUCHAR)(ULONG_PTR)Address;

    PAGED_CODE();

    if (!Slot || !Slot->Active)
        return STATUS_INVALID_PARAMETER;
    if (Size == 0)
        return STATUS_SUCCESS;

    KeStackAttachProcess(Slot->Process, &apcState);
    __try {
        if (Write) {
            ProbeForWrite(guestVa, Size, 1);
            RtlCopyMemory(guestVa, Data, Size);
            copied = Size;
        } else {
            ProbeForRead(guestVa, Size, 1);
            RtlCopyMemory(Data, guestVa, Size);
            copied = Size;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        status = GetExceptionCode();
        copied = 0;
    }
    KeUnstackDetachProcess(&apcState);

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

    PAGED_CODE();
    *Info = 0;

    if (InLen < sizeof(MO_CHEAT_RW_REQUEST))
        return STATUS_BUFFER_TOO_SMALL;

    req = (PMO_CHEAT_RW_REQUEST)Buffer;
    dataOff = FIELD_OFFSET(MO_CHEAT_RW_REQUEST, Data);
    if (InLen < dataOff + req->Size)
        return STATUS_BUFFER_TOO_SMALL;

    maxSize = (OutLen > (ULONG)FIELD_OFFSET(MO_CHEAT_RW_RESPONSE, Data))
                ? OutLen - (ULONG)FIELD_OFFSET(MO_CHEAT_RW_RESPONSE, Data)
                : 0;
    if (req->Size > maxSize)
        return STATUS_BUFFER_TOO_SMALL;

    res = (PMO_CHEAT_RW_RESPONSE)Buffer;
    RtlZeroMemory(res, OutLen);

    slot = MoCheatFindProcess(req->ProcessId);
    if (!slot) {
        res->Status = MoErrorNotInitialized;
        *Info = sizeof(MO_CHEAT_RW_RESPONSE);
        return STATUS_SUCCESS;
    }

    status = MoCopyProcessMemory(slot, req->Address, req->Size, FALSE, res->Data);
    if (NT_SUCCESS(status)) {
        res->Status = MoSuccess;
        res->Transferred = req->Size;
        *Info = (ULONG)FIELD_OFFSET(MO_CHEAT_RW_RESPONSE, Data) + req->Size;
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

    PAGED_CODE();
    *Info = 0;
    UNREFERENCED_PARAMETER(OutLen);

    if (InLen < sizeof(MO_CHEAT_RW_REQUEST))
        return STATUS_BUFFER_TOO_SMALL;

    req = (PMO_CHEAT_RW_REQUEST)Buffer;
    dataOff = FIELD_OFFSET(MO_CHEAT_RW_REQUEST, Data);
    if (InLen < dataOff + req->Size)
        return STATUS_BUFFER_TOO_SMALL;

    res = (PMO_CHEAT_RW_RESPONSE)Buffer;
    RtlZeroMemory(res, sizeof(*res));

    slot = MoCheatFindProcess(req->ProcessId);
    if (!slot) {
        res->Status = MoErrorNotInitialized;
        *Info = sizeof(MO_CHEAT_RW_RESPONSE);
        return STATUS_SUCCESS;
    }

    status = MoCopyProcessMemory(slot, req->Address, req->Size, TRUE, req->Data);
    if (NT_SUCCESS(status)) {
        res->Status = MoSuccess;
        res->Transferred = req->Size;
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

    PAGED_CODE();
    *Info = 0;

    if (InLen < sizeof(MO_CHEAT_SCAN_REQUEST))
        return STATUS_BUFFER_TOO_SMALL;

    req = (PMO_CHEAT_SCAN_REQUEST)Buffer;
    patOff = FIELD_OFFSET(MO_CHEAT_SCAN_REQUEST, Pattern);
    if (InLen < patOff + req->PatternLength)
        return STATUS_BUFFER_TOO_SMALL;

    if (OutLen < sizeof(MO_CHEAT_SCAN_RESULT))
        return STATUS_BUFFER_TOO_SMALL;

    res = (PMO_CHEAT_SCAN_RESULT)Buffer;
    RtlZeroMemory(res, sizeof(*res));

    slot = MoCheatFindProcess(req->ProcessId);
    if (!slot) {
        res->Status = MoErrorNotInitialized;
        *Info = sizeof(MO_CHEAT_SCAN_RESULT);
        return STATUS_SUCCESS;
    }

    if (req->PatternLength == 0 || req->StartVa >= req->EndVa) {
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

    for (addr = req->StartVa; addr + req->PatternLength <= req->EndVa; addr += PAGE_SIZE) {
        ULONG chunk = (req->EndVa - addr > PAGE_SIZE) ? PAGE_SIZE : (ULONG)(req->EndVa - addr);
        ULONG i;
        if (chunk < req->PatternLength)
            break;

        status = MoCopyProcessMemory(slot, addr, chunk, FALSE, page);
        if (!NT_SUCCESS(status))
            continue;

        for (i = 0; i <= chunk - req->PatternLength; i++) {
            if (RtlCompareMemory(page + i, req->Pattern, req->PatternLength) ==
                req->PatternLength) {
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
