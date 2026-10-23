// mo_vanguard.c — entry point e dispatch para M+O
// Compilado dentro do HvCore_v2.sys quando MO_VANGUARD_ENABLE=1.
//
// Nao cria um device object separado; em vez disso, cria um symlink
// \\.\MoVanguard que aponta para o device object principal do HvCore
// (\\Device\\HvCorePhaseC). O dispatch de IRP_MJ_DEVICE_CONTROL do driver
// encaminha codigos na range MO_IOCTL_* para MoVanguardDispatchIoctl.

#include <ntddk.h>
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

// Classificador unico do canal: ranges de IOCTL do HvCore (todas
// FILE_DEVICE_UNKNOWN): HVLAB 0x800-0x814, tactical/NPT/boot/etc
// 0xB98-0xBB2, MO 0xC00-0xC3F. Tudo encaminha para HvPhaseCDispatch, que
// roteia a range MO internamente — um so ponto de entrada, mesma semantica
// do device SCM (\\Device\\HvCoreR15).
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
