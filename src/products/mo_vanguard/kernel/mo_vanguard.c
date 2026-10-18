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
    UNREFERENCED_PARAMETER(HvDeviceObject);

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
    status = MoKillerInitialize();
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
