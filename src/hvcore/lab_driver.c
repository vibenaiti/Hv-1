// ============================================================================
// lab_driver.c — Lab-safe HvCore control-plane driver
//
// This target intentionally reports capability state only. It does not enter

// ============================================================================
#include <ntddk.h>
#include <intrin.h>
#include "abi/hvlab_ioctl.h"
#include "svm/svm_probe.h"

static UNICODE_STRING g_DeviceName;
static UNICODE_STRING g_DosName;
static PDEVICE_OBJECT g_DeviceObject;

static NTSTATUS
HvLabComplete(
    _In_ PIRP Irp,
    _In_ NTSTATUS Status,
    _In_ ULONG_PTR Information
    )
{
    Irp->IoStatus.Status = Status;
    Irp->IoStatus.Information = Information;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return Status;
}

static NTSTATUS
HvLabCreateClose(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp
    )
{
    UNREFERENCED_PARAMETER(DeviceObject);
    return HvLabComplete(Irp, STATUS_SUCCESS, 0);
}

static VOID
HvLabReadCpuid(
    _In_ UINT32 Leaf,
    _In_ UINT32 Subleaf,
    _Out_ PHVLAB_CPUID_RESULT Result
    )
{
    int regs[4];

    __cpuidex(regs, (int)Leaf, (int)Subleaf);
    Result->Leaf = Leaf;
    Result->Subleaf = Subleaf;
    Result->Eax = (UINT32)regs[0];
    Result->Ebx = (UINT32)regs[1];
    Result->Ecx = (UINT32)regs[2];
    Result->Edx = (UINT32)regs[3];
}

static VOID
HvLabGetStatus(
    _Out_ PHVLAB_STATUS Status
    )
{
    int regs[4];
    UINT32 maxBasic;
    UINT32 vendor;
    UINT32 virtualization;
    UINT32 nestedPaging;
    UINT32 backend;
    SVM_CAPABILITY_STATE svmCaps;

    RtlZeroMemory(Status, sizeof(*Status));
    Status->Version = 2;
    Status->DriverLoaded = 1;
    Status->ActiveProcessorCount = KeQueryActiveProcessorCountEx(ALL_PROCESSOR_GROUPS);
    Status->ProcessorCount = KeQueryActiveProcessorCountEx(ALL_PROCESSOR_GROUPS);

    __cpuidex(regs, 0, 0);
    maxBasic = (UINT32)regs[0];
    vendor = HVLAB_VENDOR_UNKNOWN;
    if (maxBasic >= 1) {
        __cpuidex(regs, 1, 0);
        virtualization = ((UINT32)regs[2] >> 5) & 1U;
    } else {
        virtualization = 0;
    }

    nestedPaging = 0;

    __cpuidex(regs, 0, 0);
    // CPUID.0 vendor order is EBX, EDX, ECX (not EBX, ECX, EDX).
    if ((UINT32)regs[1] == 0x756E6547U &&
        (UINT32)regs[3] == 0x49656E69U &&
        (UINT32)regs[2] == 0x6C65746EU) {
        vendor = HVLAB_VENDOR_INTEL;
    } else if ((UINT32)regs[1] == 0x68747541U &&
               (UINT32)regs[3] == 0x69746E65U &&
               (UINT32)regs[2] == 0x444D4163U) {
        vendor = HVLAB_VENDOR_AMD;
    }

    backend = HVLAB_BACKEND_NONE;
    if (vendor == HVLAB_VENDOR_INTEL) {
        backend = HVLAB_BACKEND_VMX;
    } else if (vendor == HVLAB_VENDOR_AMD) {
        backend = HVLAB_BACKEND_SVM;
    }

    if (vendor == HVLAB_VENDOR_AMD) {
        (void)SvmProbeCpuid(&svmCaps);
        virtualization = svmCaps.SvmSupported ? 1U : 0U;
        nestedPaging = svmCaps.NptSupported ? 1U : 0U;
        backend = svmCaps.SvmSupported ? HVLAB_BACKEND_SVM : HVLAB_BACKEND_NONE;
    }

    Status->VirtualizationVendor = vendor;
    Status->VirtualizationSupported = virtualization;
    Status->NestedPagingSupported = nestedPaging;
    Status->Backend = backend;
}

static NTSTATUS
HvLabDeviceControl(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp
    )
{
    PIO_STACK_LOCATION stack;
    ULONG code;
    ULONG inputLength;
    ULONG outputLength;
    PVOID buffer;

    UNREFERENCED_PARAMETER(DeviceObject);
    stack = IoGetCurrentIrpStackLocation(Irp);
    code = stack->Parameters.DeviceIoControl.IoControlCode;
    inputLength = stack->Parameters.DeviceIoControl.InputBufferLength;
    outputLength = stack->Parameters.DeviceIoControl.OutputBufferLength;
    buffer = Irp->AssociatedIrp.SystemBuffer;

    switch (code) {
    case HVLAB_IOCTL_STATUS:
        if (outputLength < sizeof(HVLAB_STATUS)) {
            return HvLabComplete(Irp, STATUS_BUFFER_TOO_SMALL, 0);
        }
        HvLabGetStatus((PHVLAB_STATUS)buffer);
        return HvLabComplete(Irp, STATUS_SUCCESS, sizeof(HVLAB_STATUS));

    case HVLAB_IOCTL_CPUID:
        if (inputLength < sizeof(HVLAB_CPUID_RESULT) ||
            outputLength < sizeof(HVLAB_CPUID_RESULT)) {
            return HvLabComplete(Irp, STATUS_BUFFER_TOO_SMALL, 0);
        }
        {
            PHVLAB_CPUID_RESULT result = (PHVLAB_CPUID_RESULT)buffer;
            UINT32 leaf = result->Leaf;
            UINT32 subleaf = result->Subleaf;
            HvLabReadCpuid(leaf, subleaf, result);
        }
        return HvLabComplete(Irp, STATUS_SUCCESS, sizeof(HVLAB_CPUID_RESULT));

    default:
        return HvLabComplete(Irp, STATUS_INVALID_DEVICE_REQUEST, 0);
    }
}

static VOID
HvLabUnload(
    _In_ PDRIVER_OBJECT DriverObject
    )
{
    UNREFERENCED_PARAMETER(DriverObject);

    if (g_DeviceObject != NULL) {
        IoDeleteSymbolicLink(&g_DosName);
        IoDeleteDevice(g_DeviceObject);
        g_DeviceObject = NULL;
    }
}

NTSTATUS
DriverEntry(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PUNICODE_STRING RegistryPath
    )
{
    NTSTATUS status;
    ULONG index;

    UNREFERENCED_PARAMETER(RegistryPath);

    RtlInitUnicodeString(&g_DeviceName, HVLAB_DEVICE_NAME);
    RtlInitUnicodeString(&g_DosName, HVLAB_DOS_NAME);

    status = IoCreateDevice(
        DriverObject,
        0,
        &g_DeviceName,
        FILE_DEVICE_UNKNOWN,
        FILE_DEVICE_SECURE_OPEN,
        FALSE,
        &g_DeviceObject);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    status = IoCreateSymbolicLink(&g_DosName, &g_DeviceName);
    if (!NT_SUCCESS(status)) {
        IoDeleteDevice(g_DeviceObject);
        g_DeviceObject = NULL;
        return status;
    }

    for (index = 0; index <= IRP_MJ_MAXIMUM_FUNCTION; ++index) {
        DriverObject->MajorFunction[index] = HvLabCreateClose;
    }
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = HvLabDeviceControl;
    DriverObject->DriverUnload = HvLabUnload;
    g_DeviceObject->Flags &= ~DO_DEVICE_INITIALIZING;
    return STATUS_SUCCESS;
}
