#include <ntddk.h>
#include <ntstrsafe.h>
#include <ntimage.h>

// t_callback_offsets — valida a resolucao DINAMICA dos arrays
// Psp*NotifyRoutine (v0.32c, mesma tecnica do mo_ac_killer.c):
//   exports PsSet*NotifyRoutine sao stubs (sub rsp,28 / call <internal>);
//   na funcao interna, o PRIMEIRO LEA RIP-relative cuja target cai na secao
//   .data do ntos E valida como array EX_FAST_REF (64 slots) e' o array.
// Sem RVA fixo. Ground truth 19045 (10.0.19041.7181): 0xCEC360/0xCEC560/0xCEC760.

#define SYSTEM_MODULE_INFORMATION 11UL
#define MO_CALLBACK_ARRAY_SLOTS 64UL
#define T_STUB_SCAN_BYTES 48
#define T_INTERNAL_SCAN_BYTES 384
#define T_MIN_SCORE 60UL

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

extern NTKERNELAPI NTSTATUS ZwQuerySystemInformation(
    _In_ ULONG SystemInformationClass,
    _Inout_ PVOID SystemInformation,
    _In_ ULONG SystemInformationLength,
    _Out_opt_ PULONG ReturnLength);

static VOID LogLine(_In_ PCSTR line)
{
    UNICODE_STRING path = RTL_CONSTANT_STRING(L"\\??\\C:\\hvstack_v2\\logs\\t_callback_offsets.log");
    OBJECT_ATTRIBUTES oa;
    IO_STATUS_BLOCK iosb;
    HANDLE hFile;
    SIZE_T len;
    LARGE_INTEGER offset;
    offset.QuadPart = -1;
    if (!NT_SUCCESS(RtlStringCbLengthA(line, 1024, &len)))
        return;
    InitializeObjectAttributes(&oa, &path, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    if (NT_SUCCESS(ZwCreateFile(&hFile, FILE_APPEND_DATA | SYNCHRONIZE, &oa, &iosb,
                                 NULL, FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ,
                                 FILE_OPEN_IF, FILE_NON_DIRECTORY_FILE, NULL, 0))) {
        ZwWriteFile(hFile, NULL, NULL, NULL, &iosb, (PVOID)line, (ULONG)len, &offset, NULL);
        ZwClose(hFile);
    }
}

static BOOLEAN StringEndsWithA(_In_ const UCHAR* str, _In_ const char* suffix)
{
    SIZE_T sl = strlen((const char*)str);
    SIZE_T xl = strlen(suffix);
    if (xl > sl) return FALSE;
    return _stricmp((const char*)str + sl - xl, suffix) == 0;
}

static BOOLEAN PtrInAnyModule(_In_ UINT64 ptr, _In_ PSYSTEM_MODULE_INFORMATION_BUFFER info)
{
    ULONG i;
    for (i = 0; i < info->Count; i++) {
        UINT64 base = (UINT64)info->Module[i].ImageBase;
        UINT64 size = (UINT64)info->Module[i].ImageSize;
        if (ptr >= base && ptr < base + size)
            return TRUE;
    }
    return FALSE;
}

// Faixa da secao .data do ntoskrnl (parse do cabecalho PE em memoria).
static BOOLEAN GetNtosDataRange(_In_ UINT64 ntosBase, _Out_ PUINT64 dataStart, _Out_ PUINT64 dataEnd)
{
    PIMAGE_DOS_HEADER dos = (PIMAGE_DOS_HEADER)(ULONG_PTR)ntosBase;
    PIMAGE_NT_HEADERS64 nt;
    PIMAGE_SECTION_HEADER sec;
    ULONG i;

    *dataStart = 0;
    *dataEnd = 0;
    if (!MmIsAddressValid(dos) || dos->e_magic != IMAGE_DOS_SIGNATURE)
        return FALSE;
    if (!MmIsAddressValid((PUCHAR)dos + dos->e_lfanew) ||
        !MmIsAddressValid((PUCHAR)dos + dos->e_lfanew + sizeof(IMAGE_NT_HEADERS64)))
        return FALSE;
    nt = (PIMAGE_NT_HEADERS64)((PUCHAR)dos + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE)
        return FALSE;
    sec = IMAGE_FIRST_SECTION(nt);
    for (i = 0; i < nt->FileHeader.NumberOfSections; i++) {
        if (!MmIsAddressValid(&sec[i]))
            return FALSE;
        if (sec[i].Name[0] == '.' && sec[i].Name[1] == 'd' &&
            sec[i].Name[2] == 'a' && sec[i].Name[3] == 't' && sec[i].Name[4] == 'a') {
            *dataStart = ntosBase + sec[i].VirtualAddress;
            *dataEnd = *dataStart + sec[i].Misc.VirtualSize;
            return TRUE;
        }
    }
    return FALSE;
}

// Score de candidato a array: slots devem ser zero OU EX_FAST_REF valido
// (block = entry & ~0xF valido, Function em block+8 dentro de modulo kernel).
static ULONG ScoreCandidate(
    _In_ UINT64 candidate,
    _In_ PSYSTEM_MODULE_INFORMATION_BUFFER info,
    _In_ UINT64 ntosBase,
    _In_ UINT64 ntosSize,
    _Out_ PULONG used)
{
    PULONG_PTR arr;
    ULONG good = 0;
    ULONG i;

    *used = 0;
    if ((candidate & 0x7) != 0)
        return 0;
    if (candidate < ntosBase)
        return 0;
    if ((candidate - ntosBase) + (MO_CALLBACK_ARRAY_SLOTS * sizeof(ULONG_PTR)) > ntosSize)
        return 0;

    arr = (PULONG_PTR)(ULONG_PTR)candidate;
    for (i = 0; i < MO_CALLBACK_ARRAY_SLOTS; i++) {
        ULONG_PTR entry;
        ULONG_PTR block;
        ULONG_PTR function;
        if (!MmIsAddressValid(&arr[i]))
            return 0;
        entry = arr[i];
        if (entry == 0) {
            good++;
            continue;
        }
        block = entry & ~(ULONG_PTR)0xF;
        if (!MmIsAddressValid((PVOID)block))
            continue;
        function = *(PULONG_PTR)(block + 8);
        if (!PtrInAnyModule((UINT64)function, info))
            continue;
        good++;
        (*used)++;
    }
    return good;
}

// Segue o call rel32 do stub exportado (se houver); na funcao interna retorna
// o primeiro LEA RIP-relative cuja target cai na .data e valida como array.
static PULONG_PTR ResolveArrayViaSetter(
    _In_ PCWSTR setterName,
    _In_ PSYSTEM_MODULE_INFORMATION_BUFFER info,
    _In_ UINT64 ntosBase,
    _In_ UINT64 ntosSize,
    _In_ UINT64 dataStart,
    _In_ UINT64 dataEnd,
    _Out_ PULONG scoreOut,
    _Out_ PULONG usedOut)
{
    UNICODE_STRING name;
    PUCHAR exportAddr;
    PUCHAR internal;
    PUCHAR p;

    *scoreOut = 0;
    *usedOut = 0;

    RtlInitUnicodeString(&name, setterName);
    exportAddr = (PUCHAR)MmGetSystemRoutineAddress(&name);
    if (!exportAddr || !MmIsAddressValid(exportAddr))
        return NULL;

    // Stub: primeiro "E8 <rel32>" antes do ret leva ao corpo real.
    internal = exportAddr;
    for (p = exportAddr; p + 5 <= exportAddr + T_STUB_SCAN_BYTES; p++) {
        if (!MmIsAddressValid(p) || !MmIsAddressValid(p + 4))
            break;
        if (p[0] == 0xC3)
            break;
        if (p[0] == 0xE8) {
            LONG rel = *(PLONG)(p + 1);
            PUCHAR target = p + 5 + rel;
            if ((UINT64)(ULONG_PTR)target >= ntosBase &&
                (UINT64)(ULONG_PTR)target < ntosBase + ntosSize) {
                internal = target;
            }
            break;
        }
    }

    for (p = internal; p + 7 <= internal + T_INTERNAL_SCAN_BYTES; p++) {
        LONG disp;
        UINT64 target;
        ULONG score;
        ULONG used;

        if (!MmIsAddressValid(p) || !MmIsAddressValid(p + 6))
            break;
        if (p[0] != 0x48 && p[0] != 0x4C)
            continue;
        if (p[1] != 0x8D)
            continue;
        if ((p[2] & 0xC7) != 0x05)
            continue;

        disp = *(PLONG)(p + 3);
        target = (UINT64)(ULONG_PTR)(p + 7) + (LONG64)disp;
        if (target < dataStart || target >= dataEnd)
            continue;

        score = ScoreCandidate(target, info, ntosBase, ntosSize, &used);
        if (score < T_MIN_SCORE)
            continue;

        *scoreOut = score;
        *usedOut = used;
        return (PULONG_PTR)(ULONG_PTR)target;
    }
    return NULL;
}

static VOID DumpArray(_In_ PULONG_PTR Array, _In_ PCSTR name,
    _In_ UINT64 vgkBase, _In_ UINT64 vgkSize)
{
    char line[1024];
    ULONG i;
    for (i = 0; i < MO_CALLBACK_ARRAY_SLOTS; i++) {
        ULONG_PTR entry = Array[i];
        ULONG_PTR block;
        ULONG_PTR function = 0;
        BOOLEAN vgk = FALSE;
        if (entry == 0)
            continue;
        block = entry & ~(ULONG_PTR)0xF;
        if (MmIsAddressValid((PVOID)block)) {
            function = *(PULONG_PTR)(block + 8);
            if (function >= vgkBase && function < vgkBase + vgkSize)
                vgk = TRUE;
        }
        RtlStringCbPrintfA(line, sizeof(line),
            "t_callback_offsets: %s[%02u] entry=0x%p block=0x%p function=0x%p vgk=%u\n",
            name, i, (PVOID)entry, (PVOID)block, (PVOID)function, vgk ? 1 : 0);
        LogLine(line);
    }
}

NTSTATUS DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    NTSTATUS status;
    ULONG need = 0;
    PSYSTEM_MODULE_INFORMATION_BUFFER info = NULL;
    UINT64 ntosBase = 0;
    UINT64 ntosSize = 0;
    UINT64 dataStart = 0;
    UINT64 dataEnd = 0;
    UINT64 vgkBase = 0;
    UINT64 vgkSize = 0;
    ULONG i;
    static const PCWSTR kSetters[3] = {
        L"PsSetLoadImageNotifyRoutine",
        L"PsSetCreateThreadNotifyRoutine",
        L"PsSetCreateProcessNotifyRoutineEx"
    };
    static const PCSTR kNames[3] = { "LoadImage", "CreateThread", "CreateProcess" };

    UNREFERENCED_PARAMETER(DriverObject);
    UNREFERENCED_PARAMETER(RegistryPath);

    status = ZwQuerySystemInformation(SYSTEM_MODULE_INFORMATION, &need, sizeof(need), &need);
    if (status != STATUS_INFO_LENGTH_MISMATCH || need == 0) {
        LogLine("t_callback_offsets: first query failed\n");
        return STATUS_UNSUCCESSFUL;
    }

    info = (PSYSTEM_MODULE_INFORMATION_BUFFER)ExAllocatePool2(POOL_FLAG_NON_PAGED, need, 'TCMK');
    if (!info) {
        LogLine("t_callback_offsets: alloc failed\n");
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    status = ZwQuerySystemInformation(SYSTEM_MODULE_INFORMATION, info, need, &need);
    if (!NT_SUCCESS(status)) {
        ExFreePoolWithTag(info, 'TCMK');
        LogLine("t_callback_offsets: second query failed\n");
        return status;
    }

    for (i = 0; i < info->Count; i++) {
        PSYSTEM_MODULE_ENTRY e = &info->Module[i];
        if (StringEndsWithA(e->Name, "ntoskrnl.exe")) {
            ntosBase = (UINT64)e->ImageBase;
            ntosSize = (UINT64)e->ImageSize;
        }
        if (StringEndsWithA(e->Name, "vgk.sys")) {
            vgkBase = (UINT64)e->ImageBase;
            vgkSize = (UINT64)e->ImageSize;
        }
    }

    {
        char line[256];
        RtlStringCbPrintfA(line, sizeof(line),
            "t_callback_offsets: ntos=0x%llX-0x%llX vgk=0x%llX-0x%llX\n",
            ntosBase, ntosBase + ntosSize, vgkBase, vgkBase + vgkSize);
        LogLine(line);
    }

    if (ntosBase != 0 && GetNtosDataRange(ntosBase, &dataStart, &dataEnd)) {
        PULONG_PTR resolved[3] = { NULL, NULL, NULL };
        {
            char line[256];
            RtlStringCbPrintfA(line, sizeof(line),
                "t_callback_offsets: .data=0x%llX-0x%llX\n", dataStart, dataEnd);
            LogLine(line);
        }
        for (i = 0; i < 3; i++) {
            ULONG score = 0;
            ULONG used = 0;
            ULONG j;
            PULONG_PTR arr = ResolveArrayViaSetter(kSetters[i], info, ntosBase, ntosSize,
                                                   dataStart, dataEnd, &score, &used);
            if (arr) {
                for (j = 0; j < i; j++) {
                    if (resolved[j] == arr) {
                        LogLine("t_callback_offsets: COLISAO entre arrays (erro)\n");
                        arr = NULL;
                        break;
                    }
                }
            }
            resolved[i] = arr;
            {
                char line[256];
                RtlStringCbPrintfA(line, sizeof(line),
                    "t_callback_offsets: %s array=0x%p score=%lu used=%lu (RVA=0x%llX)\n",
                    kNames[i], (PVOID)arr, score, used,
                    arr ? ((UINT64)(ULONG_PTR)arr - ntosBase) : 0);
                LogLine(line);
            }
        }
        for (i = 0; i < 3; i++) {
            if (resolved[i])
                DumpArray(resolved[i], kNames[i], vgkBase, vgkSize);
        }
    } else {
        LogLine("t_callback_offsets: ntos/.data nao localizados\n");
    }

    ExFreePoolWithTag(info, 'TCMK');
    return STATUS_SUCCESS;
}
