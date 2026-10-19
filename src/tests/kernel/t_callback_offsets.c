#include <ntddk.h>
#include <ntstrsafe.h>

#define SYSTEM_MODULE_INFORMATION 11UL
#define MO_CALLBACK_ARRAY_SLOTS 64UL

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
        block = entry & ~0xF;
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
    UINT64 vgkBase = 0;
    UINT64 vgkSize = 0;
    ULONG i;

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

    if (ntosBase != 0 && vgkBase != 0) {
        DumpArray((PULONG_PTR)(ntosBase + 0xCEC360), "LoadImage", vgkBase, vgkSize);
        DumpArray((PULONG_PTR)(ntosBase + 0xCEC560), "CreateThread", vgkBase, vgkSize);
        DumpArray((PULONG_PTR)(ntosBase + 0xCEC760), "CreateProcess", vgkBase, vgkSize);
    }

    ExFreePoolWithTag(info, 'TCMK');
    return STATUS_SUCCESS;
}
