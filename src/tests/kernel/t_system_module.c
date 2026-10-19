#include <ntddk.h>
#include <ntstrsafe.h>

#define SYSTEM_MODULE_INFORMATION 11UL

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
} SYSTEM_MODULE_INFORMATION_BUFFER, *PSYSTEM_MODULE_MODULE_INFORMATION_BUFFER;

extern NTKERNELAPI NTSTATUS ZwQuerySystemInformation(
    _In_ ULONG SystemInformationClass,
    _Inout_ PVOID SystemInformation,
    _In_ ULONG SystemInformationLength,
    _Out_opt_ PULONG ReturnLength);

static VOID LogLine(_In_ PCSTR line)
{
    UNICODE_STRING path = RTL_CONSTANT_STRING(L"\\??\\C:\\hvstack_v2\\logs\\t_system_module.log");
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

NTSTATUS DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    NTSTATUS status;
    ULONG need = 0;
    PSYSTEM_MODULE_MODULE_INFORMATION_BUFFER info = NULL;
    char line[512];
    UNREFERENCED_PARAMETER(DriverObject);
    UNREFERENCED_PARAMETER(RegistryPath);

    status = ZwQuerySystemInformation(SYSTEM_MODULE_INFORMATION, &need, sizeof(need), &need);
    if (status != STATUS_INFO_LENGTH_MISMATCH || need == 0) {
        LogLine("t_system_module: first query failed\n");
        return STATUS_UNSUCCESSFUL;
    }

    info = (PSYSTEM_MODULE_MODULE_INFORMATION_BUFFER)ExAllocatePool2(
        POOL_FLAG_NON_PAGED, need, 'TSMK');
    if (!info) {
        LogLine("t_system_module: alloc failed\n");
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    status = ZwQuerySystemInformation(SYSTEM_MODULE_INFORMATION, info, need, &need);
    if (!NT_SUCCESS(status)) {
        ExFreePoolWithTag(info, 'TSMK');
        RtlStringCbPrintfA(line, sizeof(line), "t_system_module: second query failed 0x%08X\n", status);
        LogLine(line);
        return status;
    }

    RtlStringCbPrintfA(line, sizeof(line), "t_system_module: count=%u\n", info->Count);
    LogLine(line);

    if (info->Count > 0) {
        PSYSTEM_MODULE_ENTRY e = &info->Module[0];
        RtlStringCbPrintfA(line, sizeof(line),
            "t_system_module: module0 ImageBase=0x%p ImageSize=0x%08X Name=%s\n",
            e->ImageBase, e->ImageSize, e->Name);
        LogLine(line);
    }

    ExFreePoolWithTag(info, 'TSMK');
    return STATUS_SUCCESS;
}
