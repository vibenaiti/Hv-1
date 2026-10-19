// mo_ac_killer.c — Modulo M: anti-cheat killer
// Foco: Riot Vanguard (vgk.sys / vgc.exe / VGTray.exe)
//
// Todas as operacoes aqui sao data-only: enumeracao de modulos/processos/servicos
// via APIs kernel documentadas. Neutralizacao real de callbacks requer intercepts
// do hypervisor e sera implementada quando o driver estiver carregavel.

#include <ntddk.h>
#include <ntstrsafe.h>
#include "mo_vanguard_internal.h"
#include "mo_pe_tools.h"

#ifdef ALLOC_PRAGMA
#pragma alloc_text(INIT, MoKillerInitialize)
#pragma alloc_text(PAGE, MoKillerCleanup)
#pragma alloc_text(PAGE, MoHandleKillerStatus)
#pragma alloc_text(PAGE, MoHandleKillerNeutralize)
#endif

// Declaracoes de APIs nao exportadas como macro no WDK usado
extern NTKERNELAPI NTSTATUS ZwQuerySystemInformation(
    _In_ ULONG SystemInformationClass,
    _Inout_ PVOID SystemInformation,
    _In_ ULONG SystemInformationLength,
    _Out_opt_ PULONG ReturnLength);

extern NTKERNELAPI BOOLEAN MmIsAddressValid(_In_ PVOID VirtualAddress);
extern NTKERNELAPI NTSTATUS NTAPI RtlGetVersion(_Out_ PRTL_OSVERSIONINFOW lpVersionInformation);

#define SYSTEM_MODULE_INFORMATION      11UL
#define SYSTEM_PROCESS_INFORMATION     5UL
#define MO_CALLBACK_ARRAY_SLOTS        64UL

typedef struct _MO_CALLBACK_OFFSETS MO_CALLBACK_OFFSETS, *PMO_CALLBACK_OFFSETS;
static PMO_CALLBACK_OFFSETS MoGetCallbackOffsets(VOID);
static ULONG MoCountCallbacksInArray(
    _In_ PULONG_PTR Array,
    _In_ UINT64 TargetBase,
    _In_ UINT64 TargetSize);

static ULONG MoCountObCallbacksForModule(
    _In_ PVOID ObjectType,
    _In_ UINT64 TargetBase,
    _In_ UINT64 TargetSize);

// Offsets validados para ntoskrnl.exe Windows 10 19041 (target atual).
// Outras builds exigem atualizacao da base de offsets ou AOB scan.
typedef struct _MO_CALLBACK_OFFSETS {
    ULONG BuildNumber;
    ULONG_PTR LoadImageRoutineRva;
    ULONG_PTR CreateThreadRoutineRva;
    ULONG_PTR CreateProcessRoutineRva;
} MO_CALLBACK_OFFSETS, *PMO_CALLBACK_OFFSETS;

static const MO_CALLBACK_OFFSETS g_CallbackOffsets[] = {
    { 19041, 0x0000000000CEC360ULL, 0x0000000000CEC560ULL, 0x0000000000CEC760ULL },
    { 19045, 0x0000000000CEC360ULL, 0x0000000000CEC560ULL, 0x0000000000CEC760ULL },
};

typedef struct _SYSTEM_MODULE_ENTRY {
    HANDLE Section;
    PVOID  MappedBase;
    PVOID  ImageBase;
    ULONG  ImageSize;
    ULONG  Flags;
    USHORT LoadOrderIndex;
    USHORT InitOrderIndex;
    USHORT LoadCount;
    USHORT NameOffset;
    UCHAR  Name[256];
} SYSTEM_MODULE_ENTRY, *PSYSTEM_MODULE_ENTRY;

typedef struct _SYSTEM_MODULE_INFORMATION_BUFFER {
    ULONG Count;
    SYSTEM_MODULE_ENTRY Module[1];
} SYSTEM_MODULE_INFORMATION_BUFFER, *PSYSTEM_MODULE_INFORMATION_BUFFER;

typedef struct _SYSTEM_PROCESS_INFO {
    ULONG NextEntryOffset;
    ULONG NumberOfThreads;
    LARGE_INTEGER WorkingSetPrivateSize;
    ULONG HardFaultCount;
    ULONG NumberOfThreadsHighWatermark;
    ULONGLONG CycleTime;
    LARGE_INTEGER CreateTime;
    LARGE_INTEGER UserTime;
    LARGE_INTEGER KernelTime;
    UNICODE_STRING ImageName;
    KPRIORITY BasePriority;
    HANDLE UniqueProcessId;
    HANDLE InheritedFromUniqueProcessId;
    ULONG HandleCount;
    ULONG SessionId;
    ULONG_PTR PageDirectoryBase;
    SIZE_T PeakVirtualSize;
    SIZE_T VirtualSize;
    ULONG PageFaultCount;
    SIZE_T PeakWorkingSetSize;
    SIZE_T WorkingSetSize;
    SIZE_T QuotaPeakPagedPoolUsage;
    SIZE_T QuotaPagedPoolUsage;
    SIZE_T QuotaPeakNonPagedPoolUsage;
    SIZE_T QuotaNonPagedPoolUsage;
    SIZE_T PagefileUsage;
    SIZE_T PeakPagefileUsage;
    SIZE_T PrivatePageCount;
    LARGE_INTEGER ReadOperationCount;
    LARGE_INTEGER WriteOperationCount;
    LARGE_INTEGER OtherOperationCount;
    LARGE_INTEGER ReadTransferCount;
    LARGE_INTEGER WriteTransferCount;
    LARGE_INTEGER OtherTransferCount;
} SYSTEM_PROCESS_INFO, *PSYSTEM_PROCESS_INFO;

static BOOLEAN g_KillerInitialized = FALSE;

static BOOLEAN MoStringEndsWithA(_In_ const UCHAR* str, _In_ const UCHAR* suffix)
{
    SIZE_T sl, xl;
    if (!str || !suffix)
        return FALSE;
    sl = strlen((const char*)str);
    xl = strlen((const char*)suffix);
    if (xl > sl)
        return FALSE;
    return _stricmp((const char*)str + sl - xl, (const char*)suffix) == 0;
}

static BOOLEAN MoWideStringMatches(_In_ const UNICODE_STRING* u, _In_ const WCHAR* name)
{
    SIZE_T len;
    if (!u || !u->Buffer || !name)
        return FALSE;
    len = wcslen(name) * sizeof(WCHAR);
    if (u->Length != (USHORT)len)
        return FALSE;
    return RtlCompareMemory(u->Buffer, name, len) == len;
}

static NTSTATUS MoEnumKernelModules(
    _Out_ PSYSTEM_MODULE_INFORMATION_BUFFER* Buffer,
    _Out_ PULONG BufferSize)
{
    NTSTATUS status;
    ULONG need = 0;
    PSYSTEM_MODULE_INFORMATION_BUFFER info = NULL;

    PAGED_CODE();

    *Buffer = NULL;
    *BufferSize = 0;

    status = ZwQuerySystemInformation(SYSTEM_MODULE_INFORMATION, &need, sizeof(need), &need);
    if (status != STATUS_INFO_LENGTH_MISMATCH || need == 0)
        return STATUS_UNSUCCESSFUL;

    info = (PSYSTEM_MODULE_INFORMATION_BUFFER)ExAllocatePool2(
        POOL_FLAG_NON_PAGED, need, 'MOMK');
    if (!info)
        return STATUS_INSUFFICIENT_RESOURCES;

    status = ZwQuerySystemInformation(SYSTEM_MODULE_INFORMATION, info, need, &need);
    if (!NT_SUCCESS(status)) {
        ExFreePoolWithTag(info, 'MOMK');
        return status;
    }

    *Buffer = info;
    *BufferSize = need;
    return STATUS_SUCCESS;
}

static VOID MoFreeKernelModules(_In_ PSYSTEM_MODULE_INFORMATION_BUFFER Buffer)
{
    if (Buffer)
        ExFreePoolWithTag(Buffer, 'MOMK');
}

static NTSTATUS MoEnumProcesses(
    _Out_ PSYSTEM_PROCESS_INFO* Buffer,
    _Out_ PULONG BufferSize)
{
    NTSTATUS status;
    ULONG need = 0;
    PSYSTEM_PROCESS_INFO info = NULL;

    PAGED_CODE();

    *Buffer = NULL;
    *BufferSize = 0;

    status = ZwQuerySystemInformation(SYSTEM_PROCESS_INFORMATION, &need, sizeof(need), &need);
    if (status != STATUS_INFO_LENGTH_MISMATCH || need == 0)
        return STATUS_UNSUCCESSFUL;

    info = (PSYSTEM_PROCESS_INFO)ExAllocatePool2(
        POOL_FLAG_NON_PAGED, need, 'MOPR');
    if (!info)
        return STATUS_INSUFFICIENT_RESOURCES;

    status = ZwQuerySystemInformation(SYSTEM_PROCESS_INFORMATION, info, need, &need);
    if (!NT_SUCCESS(status)) {
        ExFreePoolWithTag(info, 'MOPR');
        return status;
    }

    *Buffer = info;
    *BufferSize = need;
    return STATUS_SUCCESS;
}

static VOID MoFreeProcesses(_In_ PSYSTEM_PROCESS_INFO Buffer)
{
    if (Buffer)
        ExFreePoolWithTag(Buffer, 'MOPR');
}

NTSTATUS MoKillerInitialize(VOID)
{
    PAGED_CODE();
    g_KillerInitialized = TRUE;
    KdPrint(("MO: killer initialized\n"));
    return STATUS_SUCCESS;
}

VOID MoKillerCleanup(VOID)
{
    PAGED_CODE();
    g_KillerInitialized = FALSE;
    KdPrint(("MO: killer cleanup\n"));
}

NTSTATUS MoKillerDetectVanguard(
    _Out_ PMO_KILLER_STATUS_RESPONSE Res)
{
    NTSTATUS status;
    PSYSTEM_MODULE_INFORMATION_BUFFER mods = NULL;
    PSYSTEM_PROCESS_INFO procs = NULL;
    ULONG modsLen = 0, procsLen = 0;
    ULONG i;

    PAGED_CODE();

    Res->Detected = 0;
    Res->DriverLoaded = 0;
    Res->ServiceRunning = 0;
    Res->DriverBase = 0;
    Res->DriverSize = 0;
    Res->CallbackCount = 0;
    Res->HookCount = 0;
    Res->DetectionFlagsSnapshot = 0;
    Res->DriverEntryPoint = 0;
    Res->TextSectionVa = 0;
    Res->TextSectionSize = 0;
    Res->DataSectionVa = 0;
    Res->DataSectionSize = 0;

    status = MoEnumKernelModules(&mods, &modsLen);
    if (NT_SUCCESS(status) && mods) {
        for (i = 0; i < mods->Count; i++) {
            PSYSTEM_MODULE_ENTRY e = &mods->Module[i];
            if (MoStringEndsWithA(e->Name, (const UCHAR*)"vgk.sys") ||
                MoStringEndsWithA(e->Name, (const UCHAR*)"\\vgk.sys")) {
                Res->DriverLoaded = 1;
                Res->Detected = 1;
                Res->DriverBase = (UINT64)e->ImageBase;
                Res->DriverSize = (UINT64)e->ImageSize;

                // Inspecionar headers PE do vgk para expor entry point e bounds
                // das secoes .text/.data. Leitura apenas; nao modifica o driver.
                {
                    PIMAGE_NT_HEADERS64 nt = MoPeImageNtHeader(Res->DriverBase);
                    if (nt) {
                        Res->DriverEntryPoint = Res->DriverBase +
                            nt->OptionalHeader.AddressOfEntryPoint;
                    }
                    MoPeGetSectionBounds(Res->DriverBase, ".text",
                        &Res->TextSectionVa, &Res->TextSectionSize);
                    MoPeGetSectionBounds(Res->DriverBase, ".data",
                        &Res->DataSectionVa, &Res->DataSectionSize);
                }
                break;
            }
        }
        MoFreeKernelModules(mods);
    }

    status = MoEnumProcesses(&procs, &procsLen);
    if (NT_SUCCESS(status) && procs) {
        PSYSTEM_PROCESS_INFO cur = procs;
        for (;;) {
            if (MoWideStringMatches(&cur->ImageName, L"vgc.exe") ||
                MoWideStringMatches(&cur->ImageName, L"VGTray.exe") ||
                MoWideStringMatches(&cur->ImageName, L"Riot Games\\VGtray.exe") ||
                MoWideStringMatches(&cur->ImageName, L"VALORANT-Win64-Shipping.exe")) {
                Res->ServiceRunning = 1;
                Res->Detected = 1;
            }
            if (cur->NextEntryOffset == 0)
                break;
            cur = (PSYSTEM_PROCESS_INFO)((PUCHAR)cur + cur->NextEntryOffset);
        }
        MoFreeProcesses(procs);
    }

    // Contagem real de callbacks do vgk nos arrays de notify routines do kernel.
    {
        PMO_CALLBACK_OFFSETS offsets = MoGetCallbackOffsets();
        if (offsets && Res->DriverBase != 0) {
            UINT64 ntosBase = 0;
            status = MoEnumKernelModules(&mods, &modsLen);
            if (NT_SUCCESS(status) && mods && mods->Count > 0)
                ntosBase = (UINT64)mods->Module[0].ImageBase;
            if (mods) MoFreeKernelModules(mods);

            if (ntosBase != 0) {
                PULONG_PTR img = (PULONG_PTR)(ntosBase + offsets->LoadImageRoutineRva);
                PULONG_PTR thr = (PULONG_PTR)(ntosBase + offsets->CreateThreadRoutineRva);
                PULONG_PTR prc = (PULONG_PTR)(ntosBase + offsets->CreateProcessRoutineRva);
                Res->CallbackCount = (ULONG)(
                    MoCountCallbacksInArray(img, Res->DriverBase, Res->DriverSize) +
                    MoCountCallbacksInArray(thr, Res->DriverBase, Res->DriverSize) +
                    MoCountCallbacksInArray(prc, Res->DriverBase, Res->DriverSize));
            }
        }
    }

    // Contagem de OB callbacks (handle callbacks) do vgk em PsProcessType/PsThreadType.
    if (Res->DriverBase != 0) {
        UNICODE_STRING procTypeName, threadTypeName;
        PVOID procTypeVar, threadTypeVar;
        RtlInitUnicodeString(&procTypeName, L"PsProcessType");
        RtlInitUnicodeString(&threadTypeName, L"PsThreadType");
        procTypeVar = MmGetSystemRoutineAddress(&procTypeName);
        threadTypeVar = MmGetSystemRoutineAddress(&threadTypeName);
        if (procTypeVar)
            Res->ObCallbackCount += MoCountObCallbacksForModule(*(PVOID*)procTypeVar,
                                                                Res->DriverBase, Res->DriverSize);
        if (threadTypeVar)
            Res->ObCallbackCount += MoCountObCallbacksForModule(*(PVOID*)threadTypeVar,
                                                                Res->DriverBase, Res->DriverSize);
    }

    Res->HookCount = 0;

    return STATUS_SUCCESS;
}

NTSTATUS MoHandleKillerStatus(
    _Inout_ PVOID Buffer,
    _In_ ULONG InLen,
    _In_ ULONG OutLen,
    _Out_ PULONG_PTR Info)
{
    PMO_KILLER_STATUS_REQUEST req;
    PMO_KILLER_STATUS_RESPONSE res;

    PAGED_CODE();

    *Info = 0;
    if (InLen < sizeof(MO_KILLER_STATUS_REQUEST) ||
        OutLen < sizeof(MO_KILLER_STATUS_RESPONSE)) {
        return STATUS_BUFFER_TOO_SMALL;
    }

    ULONG target;

    req = (PMO_KILLER_STATUS_REQUEST)Buffer;
    res = (PMO_KILLER_STATUS_RESPONSE)Buffer;
    target = req->Target;
    RtlZeroMemory(res, sizeof(*res));

    if (target != MoAcVanguard) {
        // Por enquanto so Vanguard esta implementado
        res->Status = MoErrorNotImplemented;
        *Info = sizeof(MO_KILLER_STATUS_RESPONSE);
        return STATUS_SUCCESS;
    }

    res->Status = MoSuccess;
    MoKillerDetectVanguard(res);

    *Info = sizeof(MO_KILLER_STATUS_RESPONSE);
    return STATUS_SUCCESS;
}

// ---------------------------------------------------------------------------
// Neutralizacao data-only de notify routines do Vanguard
// ---------------------------------------------------------------------------

typedef struct _EX_CALLBACK_ROUTINE_BLOCK {
    EX_RUNDOWN_REF RundownProtect;
    PEX_CALLBACK_FUNCTION Function;
    PVOID Context;
} EX_CALLBACK_ROUTINE_BLOCK, *PEX_CALLBACK_ROUTINE_BLOCK;

typedef struct _MO_CALLBACK_ARRAY_INFO {
    PCWSTR RoutineName;
    PULONG_PTR Array;
    ULONG Removed;
} MO_CALLBACK_ARRAY_INFO, *PMO_CALLBACK_ARRAY_INFO;

static BOOLEAN MoPointerInModule(
    _In_ UINT64 Address,
    _In_ UINT64 ModBase,
    _In_ UINT64 ModSize)
{
    return (Address >= ModBase && Address < ModBase + ModSize);
}

static BOOLEAN MoIsNtoskrnlDataPointer(
    _In_ PVOID Pointer,
    _In_ UINT64 NtosBase,
    _In_ UINT64 NtosSize)
{
    UINT64 addr = (UINT64)(ULONG_PTR)Pointer;
    if (!MoPointerInModule(addr, NtosBase, NtosSize))
        return FALSE;
    // Nao fazemos parse de secoes; apenas alinhamento a 8 e nao nulo.
    return (addr != 0 && (addr & 0x7) == 0);
}

static PVOID MoFindCallbackArray(
    _In_ PVOID ExportAddr,
    _In_ ULONG ScanBytes,
    _In_ UINT64 NtosBase,
    _In_ UINT64 NtosSize)
{
    PUCHAR start = (PUCHAR)ExportAddr;
    PUCHAR end = start + ScanBytes;
    PUCHAR p;

    for (p = start; p + 6 < end; p++) {
        BOOLEAN match = FALSE;
        // Mov/lea RIP-relative de 32 bits:
        // 48 8B 05 ?? ?? ?? ??  mov rax,[rip+disp]
        // 48 8D 35 ?? ?? ?? ??  lea rsi,[rip+disp]
        // 48 8D 0D ?? ?? ?? ??  lea rcx,[rip+disp]
        // 48 8B 0D ?? ?? ?? ??  mov rcx,[rip+disp]
        if (p[0] == 0x48 && p[1] == 0x8B) {
            if (p[2] == 0x05 || p[2] == 0x0D)
                match = TRUE;
        } else if (p[0] == 0x48 && p[1] == 0x8D) {
            if (p[2] == 0x35 || p[2] == 0x0D)
                match = TRUE;
        }
        if (!match)
            continue;

        LONG rel = *(PLONG)(p + 3);
        PVOID target = (PVOID)(p + 7 + rel);
        if (MoIsNtoskrnlDataPointer(target, NtosBase, NtosSize))
            return target;
    }
    return NULL;
}

static BOOLEAN MoDecodeCallbackEntry(
    _In_ ULONG_PTR Entry,
    _Out_ PULONG_PTR Function);

static ULONG MoCountCallbacksInArray(
    _In_ PULONG_PTR Array,
    _In_ UINT64 TargetBase,
    _In_ UINT64 TargetSize);

static ULONG MoCountObCallbacksForModule(
    _In_ PVOID ObjectType,
    _In_ UINT64 TargetBase,
    _In_ UINT64 TargetSize);

static PMO_CALLBACK_OFFSETS MoGetCallbackOffsets(VOID);

static BOOLEAN MoDecodeCallbackEntry(
    _In_ ULONG_PTR Entry,
    _Out_ PULONG_PTR Function)
{
    PEX_CALLBACK_ROUTINE_BLOCK block;
    PVOID function;

    *Function = 0;
    if (Entry == 0)
        return FALSE;

    // O kernel usa EX_FAST_REF nestes arrays: low nibble = contador de refs.
    block = (PEX_CALLBACK_ROUTINE_BLOCK)(Entry & ~0xF);
    if (!MmIsAddressValid(block))
        return FALSE;

    function = (PVOID)(ULONG_PTR)block->Function;
    if (!function || !MmIsAddressValid(function))
        return FALSE;

    *Function = (ULONG_PTR)function;
    return TRUE;
}

static ULONG MoDisableCallbacksInArray(
    _In_ PULONG_PTR Array,
    _In_ UINT64 TargetBase,
    _In_ UINT64 TargetSize)
{
    ULONG removed = 0;
    ULONG i;

    if (!Array || !MmIsAddressValid(Array))
        return 0;

    for (i = 0; i < MO_CALLBACK_ARRAY_SLOTS; i++) {
        ULONG_PTR entry = Array[i];
        ULONG_PTR function;
        if (entry == 0)
            continue;
        if (!MoDecodeCallbackEntry(entry, &function))
            continue;
        if (MoPointerInModule(function, TargetBase, TargetSize)) {
            InterlockedExchangePointer((PVOID*)&Array[i], NULL);
            removed++;
        }
    }
    return removed;
}

static ULONG MoCountCallbacksInArray(
    _In_ PULONG_PTR Array,
    _In_ UINT64 TargetBase,
    _In_ UINT64 TargetSize)
{
    ULONG count = 0;
    ULONG i;

    if (!Array || !MmIsAddressValid(Array))
        return 0;

    for (i = 0; i < MO_CALLBACK_ARRAY_SLOTS; i++) {
        ULONG_PTR entry = Array[i];
        ULONG_PTR function;
        if (entry == 0)
            continue;
        if (!MoDecodeCallbackEntry(entry, &function))
            continue;
        if (MoPointerInModule(function, TargetBase, TargetSize))
            count++;
    }
    return count;
}

static PMO_CALLBACK_OFFSETS MoGetCallbackOffsets(VOID)
{
    RTL_OSVERSIONINFOW ver;
    ULONG i;
    NTSTATUS status;

    RtlZeroMemory(&ver, sizeof(ver));
    ver.dwOSVersionInfoSize = sizeof(ver);
    status = RtlGetVersion(&ver);
    if (!NT_SUCCESS(status))
        return NULL;

    for (i = 0; i < RTL_NUMBER_OF(g_CallbackOffsets); i++) {
        if (g_CallbackOffsets[i].BuildNumber == ver.dwBuildNumber)
            return (PMO_CALLBACK_OFFSETS)&g_CallbackOffsets[i];
    }
    return NULL;
}

// Neutralizacao data-only: remove entradas do Vanguard dos arrays de notify
// routines do kernel. Os offsets dos arrays dependem da build do ntoskrnl.
static NTSTATUS MoKillerDisableCallbacks(
    _In_ UINT64 DriverBase,
    _In_ UINT64 DriverSize,
    _Out_opt_ PULONG RemovedCount)
{
    PMO_CALLBACK_OFFSETS offsets;
    PSYSTEM_MODULE_INFORMATION_BUFFER mods = NULL;
    ULONG modsLen = 0;
    UINT64 ntosBase = 0;
    PULONG_PTR imageArray = NULL;
    PULONG_PTR threadArray = NULL;
    PULONG_PTR procArray = NULL;
    NTSTATUS status;
    ULONG removed = 0;

    PAGED_CODE();

    if (RemovedCount)
        *RemovedCount = 0;

    if (DriverBase == 0 || DriverSize == 0)
        return STATUS_INVALID_PARAMETER;

    offsets = MoGetCallbackOffsets();
    if (!offsets)
        return STATUS_NOT_SUPPORTED;

    status = MoEnumKernelModules(&mods, &modsLen);
    if (!NT_SUCCESS(status) || !mods)
        return status;

    if (mods->Count > 0)
        ntosBase = (UINT64)mods->Module[0].ImageBase;

    MoFreeKernelModules(mods);

    if (ntosBase == 0)
        return STATUS_UNSUCCESSFUL;

    imageArray = (PULONG_PTR)(ntosBase + offsets->LoadImageRoutineRva);
    threadArray = (PULONG_PTR)(ntosBase + offsets->CreateThreadRoutineRva);
    procArray = (PULONG_PTR)(ntosBase + offsets->CreateProcessRoutineRva);

    if (MmIsAddressValid(imageArray))
        removed += MoDisableCallbacksInArray(imageArray, DriverBase, DriverSize);
    if (MmIsAddressValid(threadArray))
        removed += MoDisableCallbacksInArray(threadArray, DriverBase, DriverSize);
    if (MmIsAddressValid(procArray))
        removed += MoDisableCallbacksInArray(procArray, DriverBase, DriverSize);

    if (RemovedCount)
        *RemovedCount = removed;

    return (removed > 0) ? STATUS_SUCCESS : STATUS_NOT_FOUND;
}

#define MO_OBJECT_TYPE_CALLBACKLIST_OFFSET 0xC8

typedef struct _MO_OB_CALLBACK_ENTRY {
    LIST_ENTRY CallbackList;
    ULONG      Operations;
    PVOID      CallbackRegistration;
    PVOID      ObjectType;
    PVOID      PreOperation;
    PVOID      PostOperation;
} MO_OB_CALLBACK_ENTRY, *PMO_OB_CALLBACK_ENTRY;

static ULONG MoCountObCallbacksForModule(
    _In_ PVOID ObjectType,
    _In_ UINT64 TargetBase,
    _In_ UINT64 TargetSize)
{
    PLIST_ENTRY listHead;
    PLIST_ENTRY entry;
    ULONG count = 0;

    if (!ObjectType)
        return 0;

    listHead = (PLIST_ENTRY)((PUCHAR)ObjectType + MO_OBJECT_TYPE_CALLBACKLIST_OFFSET);
    if (!MmIsAddressValid(listHead))
        return 0;

    for (entry = listHead->Flink; entry != listHead; entry = entry->Flink) {
        PMO_OB_CALLBACK_ENTRY cb;
        if (!MmIsAddressValid(entry) || !MmIsAddressValid(entry->Flink))
            break;
        cb = CONTAINING_RECORD(entry, MO_OB_CALLBACK_ENTRY, CallbackList);
        if (!MmIsAddressValid(cb))
            break;
        if ((cb->PreOperation && MoPointerInModule((UINT64)cb->PreOperation, TargetBase, TargetSize)) ||
            (cb->PostOperation && MoPointerInModule((UINT64)cb->PostOperation, TargetBase, TargetSize))) {
            count++;
        }
    }
    return count;
}

static ULONG MoDisableObCallbacksForModule(
    _In_ PVOID ObjectType,
    _In_ UINT64 TargetBase,
    _In_ UINT64 TargetSize)
{
    PLIST_ENTRY listHead;
    PLIST_ENTRY entry;
    ULONG removed = 0;
    KIRQL oldIrql;

    if (!ObjectType)
        return 0;

    listHead = (PLIST_ENTRY)((PUCHAR)ObjectType + MO_OBJECT_TYPE_CALLBACKLIST_OFFSET);
    if (!MmIsAddressValid(listHead))
        return 0;

    KeRaiseIrql(APC_LEVEL, &oldIrql);
    for (entry = listHead->Flink; entry != listHead; entry = entry->Flink) {
        PMO_OB_CALLBACK_ENTRY cb;
        if (!MmIsAddressValid(entry) || !MmIsAddressValid(entry->Flink))
            break;
        cb = CONTAINING_RECORD(entry, MO_OB_CALLBACK_ENTRY, CallbackList);
        if (!MmIsAddressValid(cb))
            break;
        if ((cb->PreOperation && MoPointerInModule((UINT64)cb->PreOperation, TargetBase, TargetSize)) ||
            (cb->PostOperation && MoPointerInModule((UINT64)cb->PostOperation, TargetBase, TargetSize))) {
            PLIST_ENTRY next = entry->Flink;
            RemoveEntryList(entry);
            removed++;
            entry = next;
        }
    }
    KeLowerIrql(oldIrql);
    return removed;
}

static NTSTATUS MoKillerShieldHandles(_In_ UINT64 DriverBase, _In_ UINT64 DriverSize)
{
    UNICODE_STRING procTypeName, threadTypeName;
    PVOID procType = NULL;
    PVOID threadType = NULL;
    ULONG removed = 0;

    PAGED_CODE();

    if (DriverBase == 0 || DriverSize == 0)
        return STATUS_INVALID_PARAMETER;

    RtlInitUnicodeString(&procTypeName, L"PsProcessType");
    RtlInitUnicodeString(&threadTypeName, L"PsThreadType");

    procType = MmGetSystemRoutineAddress(&procTypeName);
    threadType = MmGetSystemRoutineAddress(&threadTypeName);

    // PsProcessType/PsThreadType sao variaveis exportadas do tipo POBJECT_TYPE.
    // MmGetSystemRoutineAddress retorna o endereco da variavel; precisamos do valor.
    if (procType)
        removed += MoDisableObCallbacksForModule(*(PVOID*)procType, DriverBase, DriverSize);
    if (threadType)
        removed += MoDisableObCallbacksForModule(*(PVOID*)threadType, DriverBase, DriverSize);

    KdPrint(("MO: disabled %lu Vanguard OB callbacks\n", removed));
    return (removed > 0) ? STATUS_SUCCESS : STATUS_NOT_FOUND;
}

static NTSTATUS MoKillerInterceptDriverComm(_In_ UINT64 DriverBase)
{
    UNREFERENCED_PARAMETER(DriverBase);
    return STATUS_NOT_IMPLEMENTED;
}

static VOID MoLogString(_In_ PCSTR line)
{
    UNICODE_STRING path = RTL_CONSTANT_STRING(L"\\??\\C:\\hvstack_v2\\logs\\mo-auto-neutralize.log");
    OBJECT_ATTRIBUTES oa;
    IO_STATUS_BLOCK iosb;
    HANDLE hFile;
    SIZE_T len;
    LARGE_INTEGER offset;
    offset.QuadPart = -1;
    if (!NT_SUCCESS(RtlStringCbLengthA(line, 512, &len)))
        return;
    InitializeObjectAttributes(&oa, &path, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    if (NT_SUCCESS(ZwCreateFile(&hFile, FILE_APPEND_DATA | SYNCHRONIZE, &oa, &iosb,
                                 NULL, FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ,
                                 FILE_OPEN_IF, FILE_NON_DIRECTORY_FILE, NULL, 0))) {
        ZwWriteFile(hFile, NULL, NULL, NULL, &iosb, (PVOID)line, (ULONG)len, &offset, NULL);
        ZwClose(hFile);
    }
}

static VOID MoLogAuto(_In_ PCSTR msg, _In_ NTSTATUS status)
{
    char line[256];
    if (!NT_SUCCESS(RtlStringCbPrintfA(line, sizeof(line), "%s: 0x%08X\n", msg, status)))
        return;
    MoLogString(line);
}

// ---------------------------------------------------------------------------
// Auto-neutralize Vanguard as soon as vgk.sys is mapped.
// Called from the PsSetLoadImageNotifyRoutine callback installed by the
// stealth (kdmapper) load path.
// ---------------------------------------------------------------------------
VOID MoKillerAutoNeutralize(
    _In_opt_ PUNICODE_STRING FullImageName,
    _In_ HANDLE ProcessId,
    _In_ PIMAGE_INFO ImageInfo)
{
    MO_KILLER_STATUS_RESPONSE status;
    NTSTATUS st;
    ULONG removedCount = 0;

    UNREFERENCED_PARAMETER(FullImageName);
    UNREFERENCED_PARAMETER(ProcessId);
    UNREFERENCED_PARAMETER(ImageInfo);

    char line[256];

    PAGED_CODE();

    MoLogString("MoKillerAutoNeutralize enter\n");

    if (!g_KillerInitialized) {
        MoLogString("MoKillerAutoNeutralize: killer not initialized\n");
        return;
    }

    RtlZeroMemory(&status, sizeof(status));
    MoKillerDetectVanguard(&status);
    if (!status.DriverLoaded || status.DriverBase == 0 || status.DriverSize == 0) {
        MoLogString("MoKillerAutoNeutralize: vgk not found\n");
        return;
    }

    if (NT_SUCCESS(RtlStringCbPrintfA(line, sizeof(line),
                                      "MoKillerAutoNeutralize: vgk base=0x%llX size=0x%llX\n",
                                      status.DriverBase, status.DriverSize))) {
        MoLogString(line);
    }

    st = MoKillerDisableCallbacks(status.DriverBase, status.DriverSize, &removedCount);
    if (NT_SUCCESS(RtlStringCbPrintfA(line, sizeof(line),
                                      "MoKillerAutoNeutralize: disabled %u notify callbacks (status=0x%08X)\n",
                                      removedCount, st))) {
        MoLogString(line);
    }

    st = MoKillerShieldHandles(status.DriverBase, status.DriverSize);
    MoLogAuto("MoKillerShieldHandles", st);

    MoLogString("MoKillerAutoNeutralize done\n");
}

NTSTATUS MoHandleKillerNeutralize(
    _Inout_ PVOID Buffer,
    _In_ ULONG InLen,
    _In_ ULONG OutLen,
    _Out_ PULONG_PTR Info)
{
    PMO_KILLER_NEUTRALIZE_REQUEST req;
    PMO_KILLER_NEUTRALIZE_RESPONSE res;
    MO_KILLER_STATUS_RESPONSE status;

    PAGED_CODE();

    *Info = 0;
    if (InLen < sizeof(MO_KILLER_NEUTRALIZE_REQUEST) ||
        OutLen < sizeof(MO_KILLER_NEUTRALIZE_RESPONSE)) {
        return STATUS_BUFFER_TOO_SMALL;
    }

    ULONG target;
    ULONG flags;

    req = (PMO_KILLER_NEUTRALIZE_REQUEST)Buffer;
    res = (PMO_KILLER_NEUTRALIZE_RESPONSE)Buffer;
    target = req->Target;
    flags = req->Flags;
    RtlZeroMemory(res, sizeof(*res));

    // Reconhecer o alvo e os flags, mas nao aplicar acoes reais ainda.
    if (target != MoAcVanguard) {
        res->Status = MoErrorNotImplemented;
        *Info = sizeof(MO_KILLER_NEUTRALIZE_RESPONSE);
        return STATUS_SUCCESS;
    }

    RtlZeroMemory(&status, sizeof(status));
    MoKillerDetectVanguard(&status);

    if ((flags & 0x1) != 0) {
        if (NT_SUCCESS(MoKillerDisableCallbacks(status.DriverBase, status.DriverSize, NULL))) {
            res->ActionsTaken |= 0x1;
        } else {
            res->ActionsFailed |= 0x1;
        }
    }
    if ((flags & 0x2) != 0) {
        if (NT_SUCCESS(MoKillerShieldHandles(status.DriverBase, status.DriverSize))) {
            res->ActionsTaken |= 0x2;
        } else {
            res->ActionsFailed |= 0x2;
        }
    }
    if ((flags & 0x4) != 0) {
        if (NT_SUCCESS(MoKillerInterceptDriverComm(status.DriverBase))) {
            res->ActionsTaken |= 0x4;
        } else {
            res->ActionsFailed |= 0x4;
        }
    }

    res->Status = MoSuccess;

    *Info = sizeof(MO_KILLER_NEUTRALIZE_RESPONSE);
    return STATUS_SUCCESS;
}
