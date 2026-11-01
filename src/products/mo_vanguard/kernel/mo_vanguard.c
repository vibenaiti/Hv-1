// mo_vanguard.c — entry point e dispatch para M+O
// Compilado dentro do HvCore_v2.sys quando MO_VANGUARD_ENABLE=1.
//
// Nao cria um device object separado; em vez disso, cria um symlink
// \\.\MoVanguard que aponta para o device object principal do HvCore
// (\\Device\\HvCorePhaseC). O dispatch de IRP_MJ_DEVICE_CONTROL do driver
// encaminha codigos na range MO_IOCTL_* para MoVanguardDispatchIoctl.

#include <ntddk.h>
#include <ntstrsafe.h>
#include "../inc/mo_vanguard.h"
#include "mo_vanguard_internal.h"

#ifdef ALLOC_PRAGMA
#pragma alloc_text(INIT, MoVanguardInitialize)
#pragma alloc_text(PAGE, MoVanguardCleanup)
#pragma alloc_text(PAGE, MoVanguardDispatchIoctl)
#endif

static BOOLEAN g_MoInitialized = FALSE;

NTSTATUS MoVanguardInitialize(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PDEVICE_OBJECT HvDeviceObject)
{
    NTSTATUS status;
    UNICODE_STRING devName, symLink;

    UNREFERENCED_PARAMETER(DriverObject);

    PAGED_CODE();

    if (g_MoInitialized) {
        return STATUS_ALREADY_INITIALIZED;
    }

    RtlInitUnicodeString(&devName, MO_VANGUARD_DEVICE_NAME);
    RtlInitUnicodeString(&symLink, MO_VANGUARD_SYMLINK_NAME);
    status = IoCreateSymbolicLink(&symLink, &devName);
    if (!NT_SUCCESS(status)) {
        KdPrint(("MO: IoCreateSymbolicLink failed 0x%08X\n", status));
        return status;
    }

    // Inicializar submodulos
    status = MoKillerInitialize(HvDeviceObject);
    if (!NT_SUCCESS(status)) {
        KdPrint(("MO: MoKillerInitialize failed 0x%08X\n", status));
        goto CleanupSymLink;
    }

    status = MoCheatEngineInitialize();
    if (!NT_SUCCESS(status)) {
        KdPrint(("MO: MoCheatEngineInitialize failed 0x%08X\n", status));
        MoKillerCleanup();
        goto CleanupSymLink;
    }

    status = MoSecureChannelInitialize();
    if (!NT_SUCCESS(status)) {
        KdPrint(("MO: MoSecureChannelInitialize failed 0x%08X\n", status));
        MoCheatEngineCleanup();
        MoKillerCleanup();
        goto CleanupSymLink;
    }

    g_MoInitialized = TRUE;
    KdPrint(("MO: M+O Vanguard module initialized\n"));
    return STATUS_SUCCESS;

CleanupSymLink:
    IoDeleteSymbolicLink(&symLink);
    return status;
}

VOID MoVanguardCleanup(_In_ PDRIVER_OBJECT DriverObject)
{
    UNICODE_STRING symLink;
    UNREFERENCED_PARAMETER(DriverObject);

    PAGED_CODE();

    if (!g_MoInitialized) {
        return;
    }

    MoSecureChannelCleanup();
    MoCheatEngineCleanup();
    MoKillerCleanup();

    RtlInitUnicodeString(&symLink, MO_VANGUARD_SYMLINK_NAME);
    IoDeleteSymbolicLink(&symLink);

    g_MoInitialized = FALSE;
    KdPrint(("MO: M+O Vanguard module cleaned up\n"));
}

// ---------------------------------------------------------------------------
// Canal stealth (INTERCEPT_COMM): hook de IRP_MJ_DEVICE_CONTROL em
// \Device\Null. Driver benigno, sempre presente, dispatch original apenas
// completa IRPs — pass-through total exceto IOCTLs MO_* (function 0xC00+),
// que vao para MoVanguardDispatchIoctl. Usado no caminho mapeado (KDU/
// kdmapper), onde nao ha DRIVER_OBJECT sobrevivente nem device proprio.
//
// Invariantes:
// - Idempotente por instancia (g_OrigNullDeviceControl != NULL => ja instalou).
// - Duplo map encadeia handlers: o orig de cada imagem aponta para o hook da
//   imagem anterior, que filtra e repassa — a cadeia resolve ate o dispatch
//   real do Null. Sem recursao infinita porque cada elo filtra a range MO
//   antes de delegar.
// - NUNCA desinstala nem dereferencia o FileObject: driver mapeado nao
//   descarrega; restaurar o slot criaria race com IRP em voo (licao (6) SMBIOS).
// - IRQL: IRP_MJ_DEVICE_CONTROL chega em PASSIVE_LEVEL; o dispatch alvo
//   (MoVanguardDispatchIoctl) e' o mesmo do caminho SCM.
// ---------------------------------------------------------------------------

#define MO_STEALTH_IOCTL_FUNC_MIN  MO_IOCTL_BASE
#define MO_STEALTH_IOCTL_FUNC_MAX  (MO_IOCTL_BASE + 0x3F)

static PDRIVER_DISPATCH g_OrigNullDeviceControl = NULL;
static PDEVICE_OBJECT g_NullDeviceObject = NULL;
static volatile LONG g_ChannelWatchdogStop = 0;
static volatile LONG g_ChannelWatchdogStarted = 0;
static NTSTATUS MoNullHookDeviceControl(_In_ PDEVICE_OBJECT, _Inout_ PIRP);

// v0.43: watchdog do canal stealth. Morte do canal observada 3x (10/23-24)
// sem padrao claro (com/sem resident, com/sem vgk): o MajorFunction[14] do
// \Driver\Null volta ao original silenciosamente. Este thread (PASSIVE, 5s):
// 1) detecta a troca, 2) classifica o valor encontrado (original do Null =
//    restauracao deliberada/healer; outro ponteiro = outro hooker; lixo =
//    wild write), 3) loga em C:\hvstack_v2\logs\channel-watchdog.log, 4) RE-ARMA
//    o hook (self-healing). O escritor em si so o NPT write-watch pega (fase 2).
static VOID MoChannelWatchdogLog(_In_z_ const char* msg, _In_ UINT64 a, _In_ UINT64 b)
{
    static const WCHAR path[] = L"\\??\\C:\\hvstack_v2\\logs\\channel-watchdog.log";
    UNICODE_STRING us;
    OBJECT_ATTRIBUTES oa;
    HANDLE h = NULL;
    IO_STATUS_BLOCK iosb;
    char line[256];
    int len;

    RtlInitUnicodeString(&us, path);
    InitializeObjectAttributes(&oa, &us, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE,
                               NULL, NULL);
    if (!NT_SUCCESS(ZwCreateFile(&h, FILE_APPEND_DATA | SYNCHRONIZE, &oa, &iosb,
                                 NULL, FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ,
                                 FILE_OPEN_IF, FILE_SYNCHRONOUS_IO_NONALERT |
                                 FILE_NON_DIRECTORY_FILE, NULL, 0)))
        return;
    {
        NTSTATUS rs = RtlStringCchPrintfA(line, sizeof(line), msg, a, b);
        len = NT_SUCCESS(rs) ? (int)strlen(line) : 0;
    }
    if (len > 0)
        ZwWriteFile(h, NULL, NULL, NULL, &iosb, line, (ULONG)len, NULL, NULL);
    ZwClose(h);
}

static VOID MoChannelWatchdogThread(_In_opt_ PVOID Context)
{
    LARGE_INTEGER delay;
    UNREFERENCED_PARAMETER(Context);
    delay.QuadPart = -5LL * 1000 * 10000; // 5s

    while (!g_ChannelWatchdogStop) {
        if (g_NullDeviceObject != NULL && g_OrigNullDeviceControl != NULL) {
            PDRIVER_DISPATCH cur = g_NullDeviceObject->DriverObject->
                MajorFunction[IRP_MJ_DEVICE_CONTROL];
            if (cur != MoNullHookDeviceControl) {
                // classifica: cur == orig => restauracao deliberada
                MoChannelWatchdogLog("[WATCHDOG] hook perdido: cur=0x%p orig=0x%p\n",
                                     (UINT64)(UINT_PTR)cur,
                                     (UINT64)(UINT_PTR)g_OrigNullDeviceControl);
                MoChannelWatchdogLog(cur == g_OrigNullDeviceControl
                    ? "[WATCHDOG] classe=RESTORE (valor = dispatch original)\n"
                    : "[WATCHDOG] classe=SOBRESCRITA (valor inesperado)\n", 0, 0);
                InterlockedExchangePointer(
                    (PVOID*)&g_NullDeviceObject->DriverObject->
                        MajorFunction[IRP_MJ_DEVICE_CONTROL],
                    (PVOID)MoNullHookDeviceControl);
                MoChannelWatchdogLog("[WATCHDOG] re-armado ts=0x%I64x\n",
                                     (UINT64)__rdtsc(), 0);
            }
        }
        MoSniffDrainPending();  // v0.46b: flush do ring de conteudo do sniffer
        (VOID)MoVgkSniffWatchdogCheck();  // v0.49 (T-M4): self-heal slot vgk
        KeDelayExecutionThread(KernelMode, FALSE, &delay);
    }
    PsTerminateSystemThread(STATUS_SUCCESS);
}

// Classificador unico do canal: ranges de IOCTL do HvCore (todas
// FILE_DEVICE_UNKNOWN): HVLAB 0x800-0x816, tactical/NPT/boot/etc
// 0xB98-0xBB2, MO 0xC00-0xC3F. A faixa MO passa por gate de magic em
// MoNullHookDeviceControl antes de rotear; as demais encaminham direto para
// HvPhaseCDispatch, que roteia a range MO internamente — um so ponto de
// entrada, mesma semantica do device SCM (\\Device\\HvCoreR15).
static BOOLEAN MoStealthIsHvCoreIoctl(_In_ ULONG Code)
{
    ULONG deviceType = (Code >> 16) & 0xFFFF;
    ULONG func = (Code >> 2) & 0xFFF;

    if (deviceType != FILE_DEVICE_UNKNOWN)
        return FALSE;
    if (func >= 0x800 && func <= 0x816)  // HVLAB_IOCTL_BASE..+22 (PROBE_*)
        return TRUE;
    if (func >= 0xB98 && func <= 0xBB2)  // IOCTL_HV_TACTICAL_* .. NPT_SHADOW_PEEK
        return TRUE;
    if (func >= MO_STEALTH_IOCTL_FUNC_MIN && func <= MO_STEALTH_IOCTL_FUNC_MAX)
        return TRUE;
    return FALSE;
}

static NTSTATUS MoNullHookDeviceControl(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    PIO_STACK_LOCATION irpStack = IoGetCurrentIrpStackLocation(Irp);
    ULONG code = irpStack->Parameters.DeviceIoControl.IoControlCode;

    if (MoStealthIsHvCoreIoctl(code)) {
        ULONG func = (code >> 2) & 0xFFF;

        if (func >= MO_STEALTH_IOCTL_FUNC_MIN &&
            func <= MO_STEALTH_IOCTL_FUNC_MAX) {
            // Gate de magic na faixa MO (plano 003 E4), ANTES do roteamento.
            // Ordem: METHOD_BUFFERED -> InputBufferLength>=4 -> SystemBuffer
            // !=NULL -> magic (len>=4 precede o deref — sem OOB). Request
            // malformado/nao-MO passa ao dispatch ORIGINAL sem tocar no
            // buffer: indistinguivel do Null stock para um AC varrendo a
            // faixa; o hook nunca completa esses IRPs com status proprio.
            // Faixas HVLAB/tactical roteiam sem gate (structs internas sem
            // campo Magic). Os gates por-handler (E2) seguem ativos no
            // caminho SCM — defesa em profundidade.
            if ((code & 0x3) == METHOD_BUFFERED &&
                irpStack->Parameters.DeviceIoControl.InputBufferLength >= 4 &&
                Irp->AssociatedIrp.SystemBuffer != NULL &&
                *(PULONG)Irp->AssociatedIrp.SystemBuffer == MO_REQUEST_MAGIC) {
                return HvPhaseCDispatch(DeviceObject, Irp);
            }
            return g_OrigNullDeviceControl(DeviceObject, Irp);
        }
        return HvPhaseCDispatch(DeviceObject, Irp);
    }
    return g_OrigNullDeviceControl(DeviceObject, Irp);
}

NTSTATUS MoStealthChannelInstall(VOID)
{
    UNICODE_STRING nullName;
    PFILE_OBJECT fileObj = NULL;
    PDEVICE_OBJECT nullDev = NULL;
    NTSTATUS status;

    PAGED_CODE();

    if (g_OrigNullDeviceControl != NULL) {
        return STATUS_SUCCESS; // esta instancia ja instalou
    }

    RtlInitUnicodeString(&nullName, L"\\Device\\Null");
    status = IoGetDeviceObjectPointer(&nullName, FILE_READ_DATA, &fileObj, &nullDev);
    if (!NT_SUCCESS(status)) {
        KdPrint(("MO: stealth channel: abrir \\Device\\Null falhou 0x%08X\n", status));
        return status;
    }

    // fileObj fica referenciado de proposito (nunca desinstalamos).
    g_OrigNullDeviceControl = (PDRIVER_DISPATCH)InterlockedExchangePointer(
        (PVOID*)&nullDev->DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL],
        (PVOID)MoNullHookDeviceControl);

    // v0.43: guarda o device p/ o watchdog + loga VA/PA do slot hookado
    // (PA alimenta o NPT write-watch quando quisermos pegar o escritor).
    {
        PHYSICAL_ADDRESS slotPa = MmGetPhysicalAddress(
            &nullDev->DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL]);
        g_NullDeviceObject = nullDev;
        MoChannelWatchdogLog("[WATCHDOG] install slot VA=0x%p PA=0x%I64x\n",
            (UINT64)(UINT_PTR)&nullDev->DriverObject->
                MajorFunction[IRP_MJ_DEVICE_CONTROL],
            (UINT64)slotPa.QuadPart);
#if !defined(HV_BISECT_NO_WATCHDOG)
        if (InterlockedCompareExchange(&g_ChannelWatchdogStarted, 1, 0) == 0) {
            HANDLE th = NULL;
            if (NT_SUCCESS(PsCreateSystemThread(&th, THREAD_ALL_ACCESS, NULL,
                                                NULL, NULL,
                                                MoChannelWatchdogThread, NULL))) {
                ZwClose(th);
                MoChannelWatchdogLog("[WATCHDOG] thread on ts=0x%I64x\n",
                                     (UINT64)__rdtsc(), 0);
            }
        }
#else
        // H4 (Adendo 8): sem watchdog thread (sem self-heal, sem drain do
        // sniffer) — perna de diagnostico do freeze resident+Range.
        MoChannelWatchdogLog("[WATCHDOG] DISABLED (HV_BISECT_NO_WATCHDOG)\n", 0, 0);
#endif
    }

    KdPrint(("MO: stealth channel ativo em \\Device\\Null (orig=%p)\n",
             g_OrigNullDeviceControl));
    return STATUS_SUCCESS;
}

BOOLEAN MoStealthChannelActive(VOID)
{
    return g_OrigNullDeviceControl != NULL;
}

NTSTATUS MoVanguardDispatchIoctl(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp)
{
    PIO_STACK_LOCATION irpStack;
    NTSTATUS status = STATUS_SUCCESS;
    ULONG ioctl;
    PVOID buffer;
    ULONG inLen, outLen;

    UNREFERENCED_PARAMETER(DeviceObject);

    PAGED_CODE();

    irpStack = IoGetCurrentIrpStackLocation(Irp);
    ioctl = irpStack->Parameters.DeviceIoControl.IoControlCode;
    buffer = Irp->AssociatedIrp.SystemBuffer;
    inLen = irpStack->Parameters.DeviceIoControl.InputBufferLength;
    outLen = irpStack->Parameters.DeviceIoControl.OutputBufferLength;

    switch (ioctl) {
    case MO_IOCTL_PING:
        status = MoHandlePing(buffer, inLen, outLen, &Irp->IoStatus.Information);
        break;
    case MO_IOCTL_KILLER_STATUS:
        status = MoHandleKillerStatus(buffer, inLen, outLen, &Irp->IoStatus.Information);
        break;
    case MO_IOCTL_KILLER_NEUTRALIZE:
        status = MoHandleKillerNeutralize(buffer, inLen, outLen, &Irp->IoStatus.Information);
        break;
    case MO_IOCTL_CHEAT_ATTACH:
        status = MoHandleCheatAttach(buffer, inLen, outLen, &Irp->IoStatus.Information);
        break;
    case MO_IOCTL_CHEAT_READ:
        status = MoHandleCheatRead(buffer, inLen, outLen, &Irp->IoStatus.Information);
        break;
    case MO_IOCTL_CHEAT_WRITE:
        status = MoHandleCheatWrite(buffer, inLen, outLen, &Irp->IoStatus.Information);
        break;
    case MO_IOCTL_CHEAT_SCAN:
        status = MoHandleCheatScan(buffer, inLen, outLen, &Irp->IoStatus.Information);
        break;
    case MO_IOCTL_CHEAT_PROTECT:
        status = MoHandleCheatProtect(buffer, inLen, outLen, &Irp->IoStatus.Information);
        break;
    default:
        status = STATUS_INVALID_DEVICE_REQUEST;
        break;
    }

    Irp->IoStatus.Status = status;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return status;
}
