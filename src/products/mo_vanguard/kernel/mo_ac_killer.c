// mo_ac_killer.c — Modulo M: anti-cheat killer
// Foco: Riot Vanguard (vgk.sys / vgc.exe / VGTray.exe)
//
// Todas as operacoes aqui sao data-only: enumeracao de modulos/processos/servicos
// via APIs kernel documentadas. Neutralizacao real de callbacks requer intercepts
// do hypervisor e sera implementada quando o driver estiver carregavel.

#include <ntddk.h>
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

#define SYSTEM_MODULE_INFORMATION      11UL
#define SYSTEM_PROCESS_INFORMATION     5UL

typedef struct _SYSTEM_MODULE_ENTRY {
    ULONG  Reserved1;
    ULONG  Reserved2;
    PVOID  ImageBase;
    ULONG  ImageSize;
    ULONG  Flags;
    USHORT Id;
    USHORT Rank;
    USHORT w018;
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

    // TODO: contagem real de callbacks/hooks do vgk via hypervisor intercepts
    // quando o driver estiver carregavel.
    Res->CallbackCount = 0;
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

    req = (PMO_KILLER_STATUS_REQUEST)Buffer;
    res = (PMO_KILLER_STATUS_RESPONSE)Buffer;
    RtlZeroMemory(res, sizeof(*res));

    if (req->Target != MoAcVanguard) {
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

// Stubs de neutralizacao. A implementacao real depende de intercepts do
// hypervisor (MSR/CPUID/IO/NPT) e so sera exercida quando o driver puder ser
// carregado na bancada.
static NTSTATUS MoKillerDisableCallbacks(_In_ UINT64 DriverBase, _In_ UINT64 DriverSize)
{
    UNREFERENCED_PARAMETER(DriverBase);
    UNREFERENCED_PARAMETER(DriverSize);
    return STATUS_NOT_IMPLEMENTED;
}

static NTSTATUS MoKillerShieldHandles(_In_ ULONG TargetPid)
{
    UNREFERENCED_PARAMETER(TargetPid);
    return STATUS_NOT_IMPLEMENTED;
}

static NTSTATUS MoKillerInterceptDriverComm(_In_ UINT64 DriverBase)
{
    UNREFERENCED_PARAMETER(DriverBase);
    return STATUS_NOT_IMPLEMENTED;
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

    req = (PMO_KILLER_NEUTRALIZE_REQUEST)Buffer;
    res = (PMO_KILLER_NEUTRALIZE_RESPONSE)Buffer;
    RtlZeroMemory(res, sizeof(*res));

    // Reconhecer o alvo e os flags, mas nao aplicar acoes reais ainda.
    if (req->Target != MoAcVanguard) {
        res->Status = MoErrorNotImplemented;
        *Info = sizeof(MO_KILLER_NEUTRALIZE_RESPONSE);
        return STATUS_SUCCESS;
    }

    RtlZeroMemory(&status, sizeof(status));
    MoKillerDetectVanguard(&status);

    if ((req->Flags & 0x1) != 0) {
        if (NT_SUCCESS(MoKillerDisableCallbacks(status.DriverBase, status.DriverSize))) {
            res->ActionsTaken |= 0x1;
        } else {
            res->ActionsFailed |= 0x1;
        }
    }
    if ((req->Flags & 0x2) != 0) {
        if (NT_SUCCESS(MoKillerShieldHandles(0))) {
            res->ActionsTaken |= 0x2;
        } else {
            res->ActionsFailed |= 0x2;
        }
    }
    if ((req->Flags & 0x4) != 0) {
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
