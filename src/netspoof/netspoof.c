/* Control-only NDIS LWF. No hooks, OID modifications or memory scans.
 * NULL optional callbacks let NDIS bypass the filter without dropping traffic.
 * The control device lives from DriverEntry to Unload, independently of NICs.
 */
#include <ndis.h>
#include "ns_control.h"

#define NS_TAG 'cSsN'
C_ASSERT(sizeof(NS_CONTROL_STATUS) == 32);

typedef struct _NS_MODULE {
    NDIS_HANDLE FilterHandle;
} NS_MODULE;

static NDIS_HANDLE g_FilterDriver;
static NDIS_HANDLE g_DeviceHandle;
static PDEVICE_OBJECT g_DeviceObject;
static volatile LONG g_Stopping;
static volatile LONG g_Attached;
static volatile LONG g_AttachTotal;
static volatile LONG g_DetachTotal;
static PDRIVER_DISPATCH g_Dispatch[IRP_MJ_MAXIMUM_FUNCTION + 1];
static NDIS_STRING g_Friendly = NDIS_STRING_CONST("NetSpoof control baseline");
static NDIS_STRING g_Unique = NDIS_STRING_CONST("{4A3E1C9B-8D2F-4E6A-B5C7-1D9F3A8E6B2C}");
static NDIS_STRING g_Service = NDIS_STRING_CONST("NetSpoof");
static UNICODE_STRING g_DeviceName = RTL_CONSTANT_STRING(NS_DEVICE_NAME);
static UNICODE_STRING g_LinkName = RTL_CONSTANT_STRING(NS_SYMBOLIC_NAME);
static UNICODE_STRING g_Sddl = RTL_CONSTANT_STRING(L"D:P(A;;GA;;;SY)(A;;GA;;;BA)");

DRIVER_INITIALIZE DriverEntry;
DRIVER_UNLOAD NsUnload;
DRIVER_DISPATCH NsDispatch;
FILTER_ATTACH NsAttach;
FILTER_DETACH NsDetach;
FILTER_RESTART NsRestart;
FILTER_PAUSE NsPause;

static NTSTATUS NsComplete(PIRP irp, NTSTATUS status, ULONG_PTR bytes)
{
    irp->IoStatus.Status = status;
    irp->IoStatus.Information = NT_SUCCESS(status) ? bytes : 0;
    IoCompleteRequest(irp, IO_NO_INCREMENT);
    return status;
}

static NTSTATUS NsIoctl(PIRP irp, PIO_STACK_LOCATION sp, ULONG_PTR *bytes)
{
    ULONG code = sp->Parameters.DeviceIoControl.IoControlCode;
    ULONG inLength = sp->Parameters.DeviceIoControl.InputBufferLength;
    ULONG outLength = sp->Parameters.DeviceIoControl.OutputBufferLength;
    PVOID buffer = irp->AssociatedIrp.SystemBuffer;
    ULONG required;
    *bytes = 0;
    if (code == NS_IOCTL_PING) required = sizeof(ULONG);
    else if (code == NS_IOCTL_CONTROL_STATUS) required = sizeof(NS_CONTROL_STATUS);
    else if (code == NS_IOCTL_PHYSCAN) required = 16 + 4 + 4 + 8 * 8 + 8 + 8; // pattern[16] + Len + HitCount + Hits[8] + ScannedBytes + Cycles
    else if (code == NS_IOCTL_PHYREAD) required = 8 + 4 + 256; // Pa + Len + Data[256]
    else if (code == NS_IOCTL_PHYWRITE) return STATUS_NOT_IMPLEMENTED; // fail-closed até P5d
    else return STATUS_INVALID_DEVICE_REQUEST;
    /* Both recognized IOCTLs are METHOD_BUFFERED, with no input payload. */
    if (inLength != 0 && code != NS_IOCTL_PHYSCAN && code != NS_IOCTL_PHYREAD && code != NS_IOCTL_PHYWRITE) return STATUS_INVALID_PARAMETER;
    if (outLength < required) return STATUS_BUFFER_TOO_SMALL;
    if (buffer == NULL) return STATUS_INVALID_PARAMETER;
    if (code == NS_IOCTL_PING) {
        *(ULONG *)buffer = NS_PING_MAGIC;
    } else if (code == NS_IOCTL_CONTROL_STATUS) {
        NS_CONTROL_STATUS *out = (NS_CONTROL_STATUS *)buffer;
        RtlZeroMemory(out, sizeof(*out));
        out->Size = sizeof(*out);
        out->Version = NS_CONTROL_VERSION;
        /* Independent atomic telemetry samples, not a transactional snapshot. */
        out->AttachedModules = (ULONG)InterlockedCompareExchange(&g_Attached, 0, 0);
        out->AttachTotal = (ULONG)InterlockedCompareExchange(&g_AttachTotal, 0, 0);
        out->DetachTotal = (ULONG)InterlockedCompareExchange(&g_DetachTotal, 0, 0);
    }
    *bytes = required;
    return STATUS_SUCCESS;
}

_Use_decl_annotations_
NTSTATUS NsDispatch(PDEVICE_OBJECT device, PIRP irp)
{
    PIO_STACK_LOCATION sp = IoGetCurrentIrpStackLocation(irp);
    NTSTATUS status = STATUS_INVALID_DEVICE_REQUEST;
    ULONG_PTR bytes = 0;
    UNREFERENCED_PARAMETER(device);
    /* No queues, pending IRPs, workers, or per-adapter pointers in dispatch. */
    if (sp->MajorFunction == IRP_MJ_CLOSE || sp->MajorFunction == IRP_MJ_CLEANUP) {
        KdPrint(("NetSpoof: Close/Cleanup major=%u\n", sp->MajorFunction));
        return NsComplete(irp, STATUS_SUCCESS, 0);
    }
    if (InterlockedCompareExchange(&g_Stopping, 0, 0))
        return NsComplete(irp, STATUS_DELETE_PENDING, 0);
    if (sp->MajorFunction == IRP_MJ_CREATE) {
        KdPrint(("NetSpoof: Create\n"));
        /* Disallow opening a relative namespace below the control endpoint. */
        status = sp->FileObject && sp->FileObject->FileName.Length
            ? STATUS_OBJECT_NAME_NOT_FOUND : STATUS_SUCCESS;
    } else if (sp->MajorFunction == IRP_MJ_DEVICE_CONTROL) {
        status = NsIoctl(irp, sp, &bytes);
        KdPrint(("NetSpoof: IOCTL=%08lx in=%lu out=%lu status=%08lx bytes=%Iu\n",
            sp->Parameters.DeviceIoControl.IoControlCode,
            sp->Parameters.DeviceIoControl.InputBufferLength,
            sp->Parameters.DeviceIoControl.OutputBufferLength, status, bytes));
    }
    return NsComplete(irp, status, bytes);
}

static NDIS_STATUS NsRegisterControl(VOID)
{
    NDIS_DEVICE_OBJECT_ATTRIBUTES attributes = {0};
    NDIS_STATUS status;
    /* NDIS owns dispatch on this object. Do not overwrite DriverObject slots. */
    g_Dispatch[IRP_MJ_CREATE] = NsDispatch;
    g_Dispatch[IRP_MJ_CLOSE] = NsDispatch;
    g_Dispatch[IRP_MJ_CLEANUP] = NsDispatch;
    g_Dispatch[IRP_MJ_DEVICE_CONTROL] = NsDispatch;
    attributes.Header.Type = NDIS_OBJECT_TYPE_DEVICE_OBJECT_ATTRIBUTES;
    attributes.Header.Revision = NDIS_DEVICE_OBJECT_ATTRIBUTES_REVISION_1;
    attributes.Header.Size = NDIS_SIZEOF_DEVICE_OBJECT_ATTRIBUTES_REVISION_1;
    attributes.DeviceName = &g_DeviceName;
    attributes.SymbolicName = &g_LinkName;
    attributes.MajorFunctions = g_Dispatch;
    attributes.DefaultSDDLString = &g_Sddl;
    status = NdisRegisterDeviceEx(g_FilterDriver, &attributes,
                                 &g_DeviceObject, &g_DeviceHandle);
    KdPrint(("NetSpoof: register CDO status=%08lx\n", status));
    return status;
}

_Use_decl_annotations_
NTSTATUS DriverEntry(PDRIVER_OBJECT driver, PUNICODE_STRING registryPath)
{
    NDIS_FILTER_DRIVER_CHARACTERISTICS fc = {0};
    NDIS_STATUS status;
    UNREFERENCED_PARAMETER(registryPath);
    KdPrint(("NetSpoof: DriverEntry control-v1\n"));
    driver->DriverUnload = NsUnload;
    fc.Header.Type = NDIS_OBJECT_TYPE_FILTER_DRIVER_CHARACTERISTICS;
    fc.Header.Revision = NDIS_FILTER_CHARACTERISTICS_REVISION_1;
    fc.Header.Size = NDIS_SIZEOF_FILTER_DRIVER_CHARACTERISTICS_REVISION_1;
    fc.MajorNdisVersion = 6;
    fc.MinorNdisVersion = 0;
    fc.MajorDriverVersion = 1;
    fc.MinorDriverVersion = 0;
    fc.FriendlyName = g_Friendly;
    fc.UniqueName = g_Unique;
    fc.ServiceName = g_Service;
    fc.AttachHandler = NsAttach;
    fc.DetachHandler = NsDetach;
    fc.RestartHandler = NsRestart;
    fc.PauseHandler = NsPause;
    status = NdisFRegisterFilterDriver(driver, NULL, &fc, &g_FilterDriver);
    if (status != NDIS_STATUS_SUCCESS) {
        KdPrint(("NetSpoof: filter registration failed=%08lx\n", status));
        g_FilterDriver = NULL;
        return (NTSTATUS)status;
    }
    status = NsRegisterControl();
    if (status != NDIS_STATUS_SUCCESS) {
        InterlockedExchange(&g_Stopping, 1);
        /* Failed DriverEntry is not followed by DriverUnload. Roll back here. */
        NdisFDeregisterFilterDriver(g_FilterDriver);
        g_FilterDriver = NULL;
        g_DeviceObject = NULL;
        g_DeviceHandle = NULL;
        return (NTSTATUS)status;
    }
    KdPrint(("NetSpoof: ready \\.\\NetSpoof (PING only)\n"));
    return STATUS_SUCCESS;
}

_Use_decl_annotations_
VOID NsUnload(PDRIVER_OBJECT driver)
{
    UNREFERENCED_PARAMETER(driver);
    KdPrint(("NetSpoof: Unload begin\n"));
    InterlockedExchange(&g_Stopping, 1);
    if (g_FilterDriver != NULL) {
        /* Waits for NDIS module detach callbacks before returning. */
        NdisFDeregisterFilterDriver(g_FilterDriver);
        g_FilterDriver = NULL;
    }
    if (g_DeviceHandle != NULL) {
        NdisDeregisterDeviceEx(g_DeviceHandle);
        g_DeviceHandle = NULL;
        g_DeviceObject = NULL;
    }
    NT_ASSERT(InterlockedCompareExchange(&g_Attached, 0, 0) == 0);
    KdPrint(("NetSpoof: Unload complete\n"));
}

_Use_decl_annotations_
NDIS_STATUS NsAttach(NDIS_HANDLE filter, NDIS_HANDLE context,
                     PNDIS_FILTER_ATTACH_PARAMETERS parameters)
{
    NS_MODULE *module;
    NDIS_FILTER_ATTRIBUTES attributes = {0};
    NDIS_STATUS status;
    UNREFERENCED_PARAMETER(context);
    UNREFERENCED_PARAMETER(parameters);
    if (InterlockedCompareExchange(&g_Stopping, 0, 0)) return NDIS_STATUS_FAILURE;
    module = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*module), NS_TAG);
    if (module == NULL) return NDIS_STATUS_RESOURCES;
    module->FilterHandle = filter;
    attributes.Header.Type = NDIS_OBJECT_TYPE_FILTER_ATTRIBUTES;
    attributes.Header.Revision = NDIS_FILTER_ATTRIBUTES_REVISION_1;
    attributes.Header.Size = NDIS_SIZEOF_FILTER_ATTRIBUTES_REVISION_1;
    status = NdisFSetAttributes(filter, module, &attributes);
    if (status != NDIS_STATUS_SUCCESS) {
        ExFreePoolWithTag(module, NS_TAG);
        return status;
    }
    InterlockedIncrement(&g_Attached);
    InterlockedIncrement(&g_AttachTotal);
    KdPrint(("NetSpoof: Attach\n"));
    return NDIS_STATUS_SUCCESS;
}

_Use_decl_annotations_
VOID NsDetach(NDIS_HANDLE context)
{
    NS_MODULE *module = (NS_MODULE *)context;
    NT_ASSERT(module != NULL);
    ExFreePoolWithTag(module, NS_TAG);
    InterlockedDecrement(&g_Attached);
    InterlockedIncrement(&g_DetachTotal);
    KdPrint(("NetSpoof: Detach (CDO retained)\n"));
}

_Use_decl_annotations_
NDIS_STATUS NsRestart(NDIS_HANDLE context, PNDIS_FILTER_RESTART_PARAMETERS parameters)
{
    UNREFERENCED_PARAMETER(context);
    UNREFERENCED_PARAMETER(parameters);
    KdPrint(("NetSpoof: Restart\n"));
    return NDIS_STATUS_SUCCESS;
}

_Use_decl_annotations_
NDIS_STATUS NsPause(NDIS_HANDLE context, PNDIS_FILTER_PAUSE_PARAMETERS parameters)
{
    UNREFERENCED_PARAMETER(context);
    UNREFERENCED_PARAMETER(parameters);
    /* No owned NBLs or outstanding requests: synchronous pause is valid. */
    KdPrint(("NetSpoof: Pause\n"));
    return NDIS_STATUS_SUCCESS;
}
