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
    UNICODE_STRING path = RTL_CONSTANT_STRING(L"\\??\\C:\\hvstack_v2\\logs\\t_dummy_callbacks.log");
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

static VOID NTAPI DummyLoadImage(
    _In_opt_ PUNICODE_STRING FullImageName,
    _In_ HANDLE ProcessId,
    _In_ PIMAGE_INFO ImageInfo)
{
    UNREFERENCED_PARAMETER(FullImageName);
    UNREFERENCED_PARAMETER(ProcessId);
    UNREFERENCED_PARAMETER(ImageInfo);
}

static VOID NTAPI DummyCreateProcess(
    _In_ HANDLE ParentId,
    _In_ HANDLE ProcessId,
    _In_ BOOLEAN Create)
{
    UNREFERENCED_PARAMETER(ParentId);
    UNREFERENCED_PARAMETER(ProcessId);
    UNREFERENCED_PARAMETER(Create);
}

static VOID NTAPI DummyCreateThread(
    _In_ HANDLE ProcessId,
    _In_ HANDLE ThreadId,
    _In_ BOOLEAN Create)
{
    UNREFERENCED_PARAMETER(ProcessId);
    UNREFERENCED_PARAMETER(ThreadId);
    UNREFERENCED_PARAMETER(Create);
}

static BOOLEAN DecodeAndCheck(_In_ ULONG_PTR Entry, _In_ UINT64 Func)
{
    ULONG_PTR block = Entry & ~0xF;
    if (!MmIsAddressValid((PVOID)block))
        return FALSE;
    return (*(PULONG_PTR)(block + 8) == Func);
}

static ULONG CountCallbacksForFunction(_In_ PULONG_PTR Array, _In_ UINT64 Func)
{
    ULONG i, count = 0;
    for (i = 0; i < MO_CALLBACK_ARRAY_SLOTS; i++) {
        if (Array[i] == 0)
            continue;
        if (DecodeAndCheck(Array[i], Func))
            count++;
    }
    return count;
}

static ULONG DisableCallbacksForFunction(_In_ PULONG_PTR Array, _In_ UINT64 Func)
{
    ULONG i, removed = 0;
    for (i = 0; i < MO_CALLBACK_ARRAY_SLOTS; i++) {
        if (Array[i] == 0)
            continue;
        if (DecodeAndCheck(Array[i], Func)) {
            InterlockedExchangePointer((PVOID*)&Array[i], NULL);
            removed++;
        }
    }
    return removed;
}

NTSTATUS DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    NTSTATUS status;
    ULONG need = 0;
    PSYSTEM_MODULE_INFORMATION_BUFFER info = NULL;
    UINT64 ntosBase = 0;
    PULONG_PTR img, thr, prc;
    UINT64 dummyLoad = (UINT64)DummyLoadImage;
    UINT64 dummyThread = (UINT64)DummyCreateThread;
    UINT64 dummyProcess = (UINT64)DummyCreateProcess;
    ULONG before, after, removed;
    char line[512];

    UNREFERENCED_PARAMETER(DriverObject);
    UNREFERENCED_PARAMETER(RegistryPath);

    status = ZwQuerySystemInformation(SYSTEM_MODULE_INFORMATION, &need, sizeof(need), &need);
    if (status != STATUS_INFO_LENGTH_MISMATCH || need == 0) {
        LogLine("t_dummy_callbacks: first query failed\n");
        return STATUS_UNSUCCESSFUL;
    }

    info = (PSYSTEM_MODULE_INFORMATION_BUFFER)ExAllocatePool2(POOL_FLAG_NON_PAGED, need, 'TDCB');
    if (!info) {
        LogLine("t_dummy_callbacks: alloc failed\n");
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    status = ZwQuerySystemInformation(SYSTEM_MODULE_INFORMATION, info, need, &need);
    if (!NT_SUCCESS(status)) {
        ExFreePoolWithTag(info, 'TDCB');
        LogLine("t_dummy_callbacks: second query failed\n");
        return status;
    }

    if (info->Count > 0)
        ntosBase = (UINT64)info->Module[0].ImageBase;

    ExFreePoolWithTag(info, 'TDCB');

    if (ntosBase == 0) {
        LogLine("t_dummy_callbacks: ntos base not found\n");
        return STATUS_UNSUCCESSFUL;
    }

    img = (PULONG_PTR)(ntosBase + 0xCEC360);
    thr = (PULONG_PTR)(ntosBase + 0xCEC560);
    prc = (PULONG_PTR)(ntosBase + 0xCEC760);

    // Register dummy callbacks
    status = PsSetLoadImageNotifyRoutine((PLOAD_IMAGE_NOTIFY_ROUTINE)DummyLoadImage);
    if (!NT_SUCCESS(status)) {
        RtlStringCbPrintfA(line, sizeof(line), "t_dummy_callbacks: PsSetLoadImageNotifyRoutine failed 0x%08X\n", status);
        LogLine(line);
        return status;
    }
    status = PsSetCreateThreadNotifyRoutine((PCREATE_THREAD_NOTIFY_ROUTINE)DummyCreateThread);
    if (!NT_SUCCESS(status)) {
        PsRemoveLoadImageNotifyRoutine((PLOAD_IMAGE_NOTIFY_ROUTINE)DummyLoadImage);
        RtlStringCbPrintfA(line, sizeof(line), "t_dummy_callbacks: PsSetCreateThreadNotifyRoutine failed 0x%08X\n", status);
        LogLine(line);
        return status;
    }
    status = PsSetCreateProcessNotifyRoutine((PCREATE_PROCESS_NOTIFY_ROUTINE)DummyCreateProcess, FALSE);
    if (!NT_SUCCESS(status)) {
        PsRemoveLoadImageNotifyRoutine((PLOAD_IMAGE_NOTIFY_ROUTINE)DummyLoadImage);
        PsRemoveCreateThreadNotifyRoutine((PCREATE_THREAD_NOTIFY_ROUTINE)DummyCreateThread);
        RtlStringCbPrintfA(line, sizeof(line), "t_dummy_callbacks: PsSetCreateProcessNotifyRoutine failed 0x%08X\n", status);
        LogLine(line);
        return status;
    }

    before = CountCallbacksForFunction(img, dummyLoad);
    before += CountCallbacksForFunction(thr, dummyThread);
    before += CountCallbacksForFunction(prc, dummyProcess);
    RtlStringCbPrintfA(line, sizeof(line), "t_dummy_callbacks: registered %u dummy callbacks\n", before);
    LogLine(line);

    removed = DisableCallbacksForFunction(img, dummyLoad);
    removed += DisableCallbacksForFunction(thr, dummyThread);
    removed += DisableCallbacksForFunction(prc, dummyProcess);

    after = CountCallbacksForFunction(img, dummyLoad);
    after += CountCallbacksForFunction(thr, dummyThread);
    after += CountCallbacksForFunction(prc, dummyProcess);

    RtlStringCbPrintfA(line, sizeof(line), "t_dummy_callbacks: removed=%u after=%u\n", removed, after);
    LogLine(line);

    // Cleanup any remaining dummy callbacks via official APIs
    PsRemoveLoadImageNotifyRoutine((PLOAD_IMAGE_NOTIFY_ROUTINE)DummyLoadImage);
    PsRemoveCreateThreadNotifyRoutine((PCREATE_THREAD_NOTIFY_ROUTINE)DummyCreateThread);
    PsSetCreateProcessNotifyRoutine((PCREATE_PROCESS_NOTIFY_ROUTINE)DummyCreateProcess, TRUE);

    LogLine(removed == before ? "t_dummy_callbacks: PASS\n" : "t_dummy_callbacks: FAIL\n");
    return STATUS_SUCCESS;
}
