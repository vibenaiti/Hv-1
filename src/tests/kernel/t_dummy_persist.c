#include <ntddk.h>
#include <ntstrsafe.h>

// t_dummy_persist — driver dummy PERSISTENTE para validacao ARM do modulo M
// (mo_ac_killer) sem Vanguard: registra um PsSetLoadImageNotifyRoutine real,
// loga a propria base, e loga invocacoes do callback (rate-limited).
//
// Fluxo de teste:
//   1. sc start t_dummy_persist -> log "registered base=0x.. size=0x.."
//   2. carregar imagens (qualquer processo/driver) -> log "fired #N"
//   3. mo_cli neutralize 0 0x19 <base> <size> (callbacks|ARM|explicit)
//   4. carregar imagens de novo -> SEM novos "fired" = neutralizado (PASS)
//   5. sc stop t_dummy_persist -> unload limpo (slot ja zerado pelo M:
//      PsRemoveLoadImageNotifyRoutine nao acha o bloco; sem crash por design).

static LONG g_FireCount = 0;

static VOID LogLine(_In_ PCSTR line)
{
    UNICODE_STRING path = RTL_CONSTANT_STRING(L"\\??\\C:\\hvstack_v2\\logs\\t_dummy_persist.log");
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

static VOID NTAPI DummyNotify(
    _In_opt_ PUNICODE_STRING FullImageName,
    _In_ HANDLE ProcessId,
    _In_ PIMAGE_INFO ImageInfo)
{
    LONG n;
    char line[160];

    UNREFERENCED_PARAMETER(FullImageName);
    UNREFERENCED_PARAMETER(ProcessId);
    UNREFERENCED_PARAMETER(ImageInfo);

    n = InterlockedIncrement(&g_FireCount);
    // rate-limit: primeiros 5 + um a cada 64
    if (n <= 5 || (n & 0x3F) == 0) {
        if (NT_SUCCESS(RtlStringCbPrintfA(line, sizeof(line),
                                          "t_dummy_persist: fired #%ld\n", n)))
            LogLine(line);
    }
}

static VOID DummyUnload(_In_ PDRIVER_OBJECT DriverObject)
{
    UNREFERENCED_PARAMETER(DriverObject);
    PsRemoveLoadImageNotifyRoutine((PLOAD_IMAGE_NOTIFY_ROUTINE)DummyNotify);
    LogLine("t_dummy_persist: unloaded\n");
}

NTSTATUS DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    NTSTATUS status;
    char line[256];

    UNREFERENCED_PARAMETER(RegistryPath);

    status = PsSetLoadImageNotifyRoutine((PLOAD_IMAGE_NOTIFY_ROUTINE)DummyNotify);
    if (!NT_SUCCESS(status)) {
        RtlStringCbPrintfA(line, sizeof(line),
            "t_dummy_persist: PsSetLoadImageNotifyRoutine failed 0x%08X\n", status);
        LogLine(line);
        return status;
    }

    DriverObject->DriverUnload = DummyUnload;

    RtlStringCbPrintfA(line, sizeof(line),
        "t_dummy_persist: registered base=0x%p size=0x%X\n",
        DriverObject->DriverStart, DriverObject->DriverSize);
    LogLine(line);
    return STATUS_SUCCESS;
}
