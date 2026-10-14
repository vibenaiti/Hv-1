




#include <ndis.h>
#include "ms_control.h"

#define MS_TAG 'opfS'

/* Debug trace levels */
#define MS_TRACE_LEVEL_FATAL    0
#define MS_TRACE_LEVEL_ERROR    1
#define MS_TRACE_LEVEL_WARNING  2
#define MS_TRACE_LEVEL_INFO     3
#define MS_TRACE_LEVEL_VERBOSE  4

ULONG g_MsTraceLevel = MS_TRACE_LEVEL_VERBOSE;

#define MS_TRACE(level, fmt, ...) \
    do { \
        if (g_MsTraceLevel >= level) { \
            DbgPrintEx(DPFLTR_IHVDRIVER_ID, level, "MacSpoof: " fmt, __VA_ARGS__); \
        } \
    } while(0)

#define MS_TRACE_ENTER(fn) MS_TRACE(MS_TRACE_LEVEL_VERBOSE, ">>> %s\n", fn)
#define MS_TRACE_EXIT(fn, status) MS_TRACE(MS_TRACE_LEVEL_VERBOSE, "<<< %s = 0x%08X\n", fn, status)

/* Global state */
typedef struct _MS_GLOBALS {
    /* NDIS filter */
    NDIS_HANDLE FilterDriverHandle;
    NDIS_HANDLE DeviceHandle;
    PDEVICE_OBJECT DeviceObject;
    BOOLEAN NdisFilterRegistered;
    
    /* Control device (NDIS-managed) */
    NDIS_STRING FriendlyName;
    NDIS_STRING UniqueName;
    NDIS_STRING ServiceName;
    UNICODE_STRING DeviceName;
    UNICODE_STRING SymbolicName;
    UNICODE_STRING Sddl;
    PDRIVER_DISPATCH DispatchTable[IRP_MJ_MAXIMUM_FUNCTION + 1];
    volatile LONG Stopping;
    BOOLEAN Enabled;
    BOOLEAN RegistryCallbackActive;
    volatile LONG NdisHookActive;
    ULONG InterceptCount;
    UCHAR SpoofedMac[MS_MAC_ADDR_LEN];
    UCHAR OriginalMac[MS_MAC_ADDR_LEN];
    WCHAR OriginalNetworkAddress[13]; /* 12 hex chars + null */
    BOOLEAN OriginalNetworkAddressSaved;
    FAST_MUTEX StateLock;
    LARGE_INTEGER Cookie;
    NTSTATUS RegistryCallbackStatus;
    ULONG CallbackCallCount;
    ULONG CallbackQueryCount;
    ULONG CallbackMatchCount;
} MS_GLOBALS, *PMS_GLOBALS;

static MS_GLOBALS g_Ms;

/* Forward declarations */
DRIVER_INITIALIZE DriverEntry;
DRIVER_UNLOAD MsUnload;
NTSTATUS MsDispatch(PDEVICE_OBJECT DeviceObject, PIRP Irp);
NTSTATUS MsCreateClose(PDEVICE_OBJECT DeviceObject, PIRP Irp);
static NDIS_STATUS MsNdisFilterRegister(PDRIVER_OBJECT Driver);
VOID MsNdisFilterUnregister(VOID);
static NTSTATUS MsComplete(PIRP irp, NTSTATUS status, ULONG_PTR bytes);
static NTSTATUS MsIoctl(PIRP irp, PIO_STACK_LOCATION sp, ULONG_PTR *bytes);
static NTSTATUS MsEnumerateSetNetworkAddress(VOID);
static NTSTATUS MsEnumerateRestoreNetworkAddress(VOID);
static NTSTATUS MsLoadHicMacFromRegistry(VOID);

/* NDIS filter callbacks */
static NDIS_STATUS MsNdisFilterAttach(NDIS_HANDLE NdisFilterHandle, NDIS_HANDLE FilterDriverContext, PNDIS_FILTER_ATTACH_PARAMETERS AttachParameters);
static VOID MsNdisFilterDetach(NDIS_HANDLE FilterModuleContext);
static NDIS_STATUS MsNdisFilterRestart(NDIS_HANDLE FilterModuleContext, PNDIS_FILTER_RESTART_PARAMETERS RestartParameters);
static NDIS_STATUS MsNdisFilterPause(NDIS_HANDLE FilterModuleContext, PNDIS_FILTER_PAUSE_PARAMETERS PauseParameters);
static NDIS_STATUS MsNdisFilterOidRequest(NDIS_HANDLE FilterModuleContext, PNDIS_OID_REQUEST OidRequest);
static VOID MsNdisFilterOidRequestComplete(NDIS_HANDLE FilterModuleContext,
                                           PNDIS_OID_REQUEST OidRequest,
                                           NDIS_STATUS Status);

/* Registry callback */
static NTSTATUS MsRegistryCallback(PVOID CallbackContext, PVOID Argument1, PVOID Argument2);

/* Filter module context */
typedef struct _MS_FILTER_MODULE {
    NDIS_HANDLE FilterHandle;
} MS_FILTER_MODULE, *PMS_FILTER_MODULE;

/* ============================================================================
 * Control Device (WDM) - MINIMAL
 * ============================================================================ */

_Use_decl_annotations_
NTSTATUS MsCreateClose(PDEVICE_OBJECT DeviceObject, PIRP Irp)
{
    UNREFERENCED_PARAMETER(DeviceObject);
    Irp->IoStatus.Status = STATUS_SUCCESS;
    Irp->IoStatus.Information = 0;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

static NTSTATUS MsComplete(PIRP irp, NTSTATUS status, ULONG_PTR bytes)
{
    irp->IoStatus.Status = status;
    irp->IoStatus.Information = NT_SUCCESS(status) ? bytes : 0;
    IoCompleteRequest(irp, IO_NO_INCREMENT);
    return status;
}

_Use_decl_annotations_
NTSTATUS MsDispatch(PDEVICE_OBJECT DeviceObject, PIRP Irp)
{
    UNREFERENCED_PARAMETER(DeviceObject);
    PIO_STACK_LOCATION sp = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS status = STATUS_INVALID_DEVICE_REQUEST;
    ULONG_PTR bytes = 0;
    
    /* No queues, pending IRPs, workers, or per-adapter pointers in dispatch. */
    if (sp->MajorFunction == IRP_MJ_CLOSE || sp->MajorFunction == IRP_MJ_CLEANUP) {
        KdPrint(("MacSpoof: Close/Cleanup major=%u\n", sp->MajorFunction));
        return MsComplete(Irp, STATUS_SUCCESS, 0);
    }
    if (InterlockedCompareExchange(&g_Ms.Stopping, 0, 0))
        return MsComplete(Irp, STATUS_DELETE_PENDING, 0);
    if (sp->MajorFunction == IRP_MJ_CREATE) {
        KdPrint(("MacSpoof: Create\n"));
        /* Disallow opening a relative namespace below the control endpoint. */
        status = sp->FileObject && sp->FileObject->FileName.Length
            ? STATUS_OBJECT_NAME_NOT_FOUND : STATUS_SUCCESS;
    } else if (sp->MajorFunction == IRP_MJ_DEVICE_CONTROL) {
        status = MsIoctl(Irp, sp, &bytes);
        KdPrint(("MacSpoof: IOCTL=%08lx in=%lu out=%lu status=%08lx bytes=%Iu\n",
            sp->Parameters.DeviceIoControl.IoControlCode,
            sp->Parameters.DeviceIoControl.InputBufferLength,
            sp->Parameters.DeviceIoControl.OutputBufferLength, status, bytes));
    }
    return MsComplete(Irp, status, bytes);
}

NTSTATUS MsIoctl(PIRP irp, PIO_STACK_LOCATION sp, ULONG_PTR *bytes)
{
    ULONG code = sp->Parameters.DeviceIoControl.IoControlCode;
    ULONG inLength = sp->Parameters.DeviceIoControl.InputBufferLength;
    ULONG outLength = sp->Parameters.DeviceIoControl.OutputBufferLength;
    PVOID buffer = irp->AssociatedIrp.SystemBuffer;
    ULONG required;
    *bytes = 0;
    if (code == MS_IOCTL_PING) required = sizeof(ULONG);
    else if (code == MS_IOCTL_GET_STATUS) required = sizeof(MS_STATUS_OUTPUT);
    else if (code == MS_IOCTL_SET_MAC) required = 0;
    else if (code == MS_IOCTL_ENABLE) required = 0;
    else if (code == MS_IOCTL_DISABLE) required = 0;
    else return STATUS_INVALID_DEVICE_REQUEST;
    if (code == MS_IOCTL_SET_MAC && inLength < sizeof(MS_SET_MAC_INPUT)) return STATUS_BUFFER_TOO_SMALL;
    if (code == MS_IOCTL_ENABLE && inLength < sizeof(MS_ENABLE_INPUT)) return STATUS_BUFFER_TOO_SMALL;
    if (code != MS_IOCTL_SET_MAC && code != MS_IOCTL_ENABLE && inLength != 0) return STATUS_INVALID_PARAMETER;
    if (outLength < required) return STATUS_BUFFER_TOO_SMALL;
    if (buffer == NULL && required > 0) return STATUS_INVALID_PARAMETER;
    if (code == MS_IOCTL_PING) {
        *(ULONG *)buffer = MS_PING_MAGIC;
    } else if (code == MS_IOCTL_GET_STATUS) {
        MS_STATUS_OUTPUT *out = (MS_STATUS_OUTPUT *)buffer;
        RtlZeroMemory(out, sizeof(*out));
        out->Size = sizeof(*out);
        out->Version = MS_CONTROL_VERSION;
        out->Enabled = g_Ms.Enabled;
        out->RegistryCallbackActive = g_Ms.RegistryCallbackActive;
        out->NdisHookActive =
            InterlockedCompareExchange(&g_Ms.NdisHookActive, 0, 0) != 0;
        out->InterceptCount = g_Ms.InterceptCount;
        out->RegistryCallbackStatus = g_Ms.RegistryCallbackStatus;
        out->CallbackCallCount = g_Ms.CallbackCallCount;
        out->CallbackQueryCount = g_Ms.CallbackQueryCount;
        out->CallbackMatchCount = g_Ms.CallbackMatchCount;
        RtlCopyMemory(out->SpoofedMac, g_Ms.SpoofedMac, MS_MAC_ADDR_LEN);
        RtlCopyMemory(out->OriginalMac, g_Ms.OriginalMac, MS_MAC_ADDR_LEN);
    } else if (code == MS_IOCTL_SET_MAC) {
        MS_SET_MAC_INPUT *in = (MS_SET_MAC_INPUT *)buffer;
        RtlCopyMemory(g_Ms.SpoofedMac, in->MacAddress, MS_MAC_ADDR_LEN);
        g_Ms.Enabled = TRUE;
    } else if (code == MS_IOCTL_ENABLE) {
        MS_ENABLE_INPUT *in = (MS_ENABLE_INPUT *)buffer;
        if (in->Enable) {
            g_Ms.Enabled = TRUE;
            MsEnumerateSetNetworkAddress();
        } else {
            g_Ms.Enabled = FALSE;
            MsEnumerateRestoreNetworkAddress();
        }
    } else if (code == MS_IOCTL_DISABLE) {
        g_Ms.Enabled = FALSE;
        MsEnumerateRestoreNetworkAddress();
    }
    *bytes = required;
    return STATUS_SUCCESS;
}

NTSTATUS MsRegisterControlDevice(VOID)
{
    NDIS_DEVICE_OBJECT_ATTRIBUTES attributes = {0};
    NDIS_STATUS status;
    
    MS_TRACE_ENTER("MsRegisterControlDevice");
    
    /* NDIS owns dispatch on this object. Do not overwrite DriverObject slots. */
    g_Ms.DispatchTable[IRP_MJ_CREATE] = MsDispatch;
    g_Ms.DispatchTable[IRP_MJ_CLOSE] = MsDispatch;
    g_Ms.DispatchTable[IRP_MJ_CLEANUP] = MsDispatch;
    g_Ms.DispatchTable[IRP_MJ_DEVICE_CONTROL] = MsDispatch;
    
    RtlInitUnicodeString(&g_Ms.DeviceName, MS_DEVICE_NAME);
    RtlInitUnicodeString(&g_Ms.SymbolicName, MS_SYMBOLIC_NAME);
    RtlInitUnicodeString(&g_Ms.Sddl, L"D:P(A;;GA;;;SY)(A;;GA;;;BA)");
    
    attributes.Header.Type = NDIS_OBJECT_TYPE_DEVICE_OBJECT_ATTRIBUTES;
    attributes.Header.Revision = NDIS_DEVICE_OBJECT_ATTRIBUTES_REVISION_1;
    attributes.Header.Size = NDIS_SIZEOF_DEVICE_OBJECT_ATTRIBUTES_REVISION_1;
    attributes.DeviceName = &g_Ms.DeviceName;
    attributes.SymbolicName = &g_Ms.SymbolicName;
    attributes.MajorFunctions = g_Ms.DispatchTable;
    attributes.DefaultSDDLString = &g_Ms.Sddl;
    
    status = NdisRegisterDeviceEx(g_Ms.FilterDriverHandle, &attributes,
                                 &g_Ms.DeviceObject, &g_Ms.DeviceHandle);
    
    MS_TRACE(MS_TRACE_LEVEL_INFO, "NdisRegisterDeviceEx = 0x%08X\n", status);
    
    if (!NT_SUCCESS(status)) {
        MS_TRACE(MS_TRACE_LEVEL_ERROR, "NdisRegisterDeviceEx FAILED: 0x%08X\n", status);
        MS_TRACE_EXIT("MsRegisterControlDevice", (NTSTATUS)status);
        return (NTSTATUS)status;
    }
    
    MS_TRACE(MS_TRACE_LEVEL_INFO, "Control device created: %wZ\n", &g_Ms.SymbolicName);
    MS_TRACE_EXIT("MsRegisterControlDevice", STATUS_SUCCESS);
    return STATUS_SUCCESS;
}

VOID MsUnregisterControlDevice(VOID)
{
    MS_TRACE_ENTER("MsUnregisterControlDevice");
    if (g_Ms.DeviceHandle) {
        NdisDeregisterDeviceEx(g_Ms.DeviceHandle);
        g_Ms.DeviceHandle = NULL;
        g_Ms.DeviceObject = NULL;
        MS_TRACE(MS_TRACE_LEVEL_INFO, "Control device deregistered\n");
    }
    MS_TRACE_EXIT("MsUnregisterControlDevice", STATUS_SUCCESS);
}

/* ============================================================================
 * Registry persistence: actually write/restore NetworkAddress
 * ============================================================================ */

static UNICODE_STRING g_NetClassKey = RTL_CONSTANT_STRING(
    L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Control\\Class\\"
    L"{4d36e972-e325-11ce-bfc1-08002be10318}");
static UNICODE_STRING g_NetworkAddressValue = RTL_CONSTANT_STRING(L"NetworkAddress");

static NTSTATUS MsEnumerateSetNetworkAddress(VOID)
{
    OBJECT_ATTRIBUTES oa;
    HANDLE key = NULL;
    NTSTATUS status;
    ULONG index;
    PKEY_BASIC_INFORMATION basicInfo = NULL;
    ULONG basicLen = 256;
    BOOLEAN any = FALSE;

    InitializeObjectAttributes(&oa, &g_NetClassKey,
                               OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE,
                               NULL, NULL);
    status = ZwOpenKey(&key, KEY_ENUMERATE_SUB_KEYS | KEY_QUERY_VALUE | KEY_SET_VALUE, &oa);
    if (!NT_SUCCESS(status)) {
        MS_TRACE(MS_TRACE_LEVEL_WARNING, "MsEnumerateSet: open class key failed 0x%08X\n", status);
        return status;
    }

    basicInfo = (PKEY_BASIC_INFORMATION)ExAllocatePool2(POOL_FLAG_PAGED, basicLen, MS_TAG);
    if (!basicInfo) {
        ZwClose(key);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    for (index = 0; ; ++index) {
        ULONG resultLen = 0;
        UNICODE_STRING subName;
        OBJECT_ATTRIBUTES subOa;
        HANDLE subKey = NULL;
        WCHAR spoofAddr[13];
        static const WCHAR hexDigits[] = L"0123456789ABCDEF";
        PKEY_VALUE_PARTIAL_INFORMATION valueInfo = NULL;
        ULONG valueLen = sizeof(KEY_VALUE_PARTIAL_INFORMATION) + 32 * sizeof(WCHAR);

        status = ZwEnumerateKey(key, index, KeyBasicInformation,
                                basicInfo, basicLen, &resultLen);
        if (status == STATUS_NO_MORE_ENTRIES) {
            status = STATUS_SUCCESS;
            break;
        }
        if (!NT_SUCCESS(status)) {
            break;
        }

        subName.Buffer = basicInfo->Name;
        subName.Length = (USHORT)basicInfo->NameLength;
        subName.MaximumLength = (USHORT)basicInfo->NameLength;

        InitializeObjectAttributes(&subOa, &subName,
                                   OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE,
                                   key, NULL);
        status = ZwOpenKey(&subKey, KEY_QUERY_VALUE | KEY_SET_VALUE, &subOa);
        if (!NT_SUCCESS(status)) {
            continue;
        }

        valueInfo = (PKEY_VALUE_PARTIAL_INFORMATION)ExAllocatePool2(POOL_FLAG_PAGED, valueLen, MS_TAG);
        if (valueInfo) {
            status = ZwQueryValueKey(subKey, &g_NetworkAddressValue,
                                     KeyValuePartialInformation,
                                     valueInfo, valueLen, &resultLen);
            if (NT_SUCCESS(status) && valueInfo->Type == REG_SZ) {
                if (!g_Ms.OriginalNetworkAddressSaved) {
                    RtlZeroMemory(g_Ms.OriginalNetworkAddress, sizeof(g_Ms.OriginalNetworkAddress));
                    RtlCopyMemory(g_Ms.OriginalNetworkAddress,
                                  valueInfo->Data,
                                  min(valueInfo->DataLength, sizeof(g_Ms.OriginalNetworkAddress) - sizeof(WCHAR)));
                    g_Ms.OriginalNetworkAddressSaved = TRUE;
                    MS_TRACE(MS_TRACE_LEVEL_INFO, "Saved original NetworkAddress\n");
                }

                spoofAddr[0]  = hexDigits[(g_Ms.SpoofedMac[0] >> 4) & 0xF];
                spoofAddr[1]  = hexDigits[g_Ms.SpoofedMac[0] & 0xF];
                spoofAddr[2]  = hexDigits[(g_Ms.SpoofedMac[1] >> 4) & 0xF];
                spoofAddr[3]  = hexDigits[g_Ms.SpoofedMac[1] & 0xF];
                spoofAddr[4]  = hexDigits[(g_Ms.SpoofedMac[2] >> 4) & 0xF];
                spoofAddr[5]  = hexDigits[g_Ms.SpoofedMac[2] & 0xF];
                spoofAddr[6]  = hexDigits[(g_Ms.SpoofedMac[3] >> 4) & 0xF];
                spoofAddr[7]  = hexDigits[g_Ms.SpoofedMac[3] & 0xF];
                spoofAddr[8]  = hexDigits[(g_Ms.SpoofedMac[4] >> 4) & 0xF];
                spoofAddr[9]  = hexDigits[g_Ms.SpoofedMac[4] & 0xF];
                spoofAddr[10] = hexDigits[(g_Ms.SpoofedMac[5] >> 4) & 0xF];
                spoofAddr[11] = hexDigits[g_Ms.SpoofedMac[5] & 0xF];
                spoofAddr[12] = L'\0';

                status = ZwSetValueKey(subKey, &g_NetworkAddressValue, 0, REG_SZ,
                                       spoofAddr, 13 * sizeof(WCHAR));
                if (NT_SUCCESS(status)) {
                    any = TRUE;
                    MS_TRACE(MS_TRACE_LEVEL_INFO, "Wrote spoof NetworkAddress\n");
                } else {
                    MS_TRACE(MS_TRACE_LEVEL_WARNING, "ZwSetValueKey failed 0x%08X\n", status);
                }
            }
            ExFreePoolWithTag(valueInfo, MS_TAG);
        }

        ZwClose(subKey);
    }

    ExFreePoolWithTag(basicInfo, MS_TAG);
    ZwClose(key);

    return any ? STATUS_SUCCESS : STATUS_NOT_FOUND;
}

static NTSTATUS MsEnumerateRestoreNetworkAddress(VOID)
{
    OBJECT_ATTRIBUTES oa;
    HANDLE key = NULL;
    NTSTATUS status;
    ULONG index;
    PKEY_BASIC_INFORMATION basicInfo = NULL;
    ULONG basicLen = 256;
    BOOLEAN any = FALSE;

    if (!g_Ms.OriginalNetworkAddressSaved) {
        return STATUS_SUCCESS;
    }

    InitializeObjectAttributes(&oa, &g_NetClassKey,
                               OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE,
                               NULL, NULL);
    status = ZwOpenKey(&key, KEY_ENUMERATE_SUB_KEYS | KEY_QUERY_VALUE | KEY_SET_VALUE, &oa);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    basicInfo = (PKEY_BASIC_INFORMATION)ExAllocatePool2(POOL_FLAG_PAGED, basicLen, MS_TAG);
    if (!basicInfo) {
        ZwClose(key);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    for (index = 0; ; ++index) {
        ULONG resultLen = 0;
        UNICODE_STRING subName;
        OBJECT_ATTRIBUTES subOa;
        HANDLE subKey = NULL;
        PKEY_VALUE_PARTIAL_INFORMATION valueInfo = NULL;
        ULONG valueLen = sizeof(KEY_VALUE_PARTIAL_INFORMATION) + 32 * sizeof(WCHAR);

        status = ZwEnumerateKey(key, index, KeyBasicInformation,
                                basicInfo, basicLen, &resultLen);
        if (status == STATUS_NO_MORE_ENTRIES) {
            status = STATUS_SUCCESS;
            break;
        }
        if (!NT_SUCCESS(status)) {
            break;
        }

        subName.Buffer = basicInfo->Name;
        subName.Length = (USHORT)basicInfo->NameLength;
        subName.MaximumLength = (USHORT)basicInfo->NameLength;

        InitializeObjectAttributes(&subOa, &subName,
                                   OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE,
                                   key, NULL);
        status = ZwOpenKey(&subKey, KEY_QUERY_VALUE | KEY_SET_VALUE, &subOa);
        if (!NT_SUCCESS(status)) {
            continue;
        }

        valueInfo = (PKEY_VALUE_PARTIAL_INFORMATION)ExAllocatePool2(POOL_FLAG_PAGED, valueLen, MS_TAG);
        if (valueInfo) {
            status = ZwQueryValueKey(subKey, &g_NetworkAddressValue,
                                     KeyValuePartialInformation,
                                     valueInfo, valueLen, &resultLen);
            if (NT_SUCCESS(status) && valueInfo->Type == REG_SZ) {
                status = ZwSetValueKey(subKey, &g_NetworkAddressValue, 0, REG_SZ,
                                       g_Ms.OriginalNetworkAddress,
                                       (ULONG)(wcslen(g_Ms.OriginalNetworkAddress) + 1) * sizeof(WCHAR));
                if (NT_SUCCESS(status)) {
                    any = TRUE;
                }
            }
            ExFreePoolWithTag(valueInfo, MS_TAG);
        }

        ZwClose(subKey);
    }

    ExFreePoolWithTag(basicInfo, MS_TAG);
    ZwClose(key);
    g_Ms.OriginalNetworkAddressSaved = FALSE;

    return any ? STATUS_SUCCESS : STATUS_SUCCESS;
}

/* ============================================================================
 * HIC profile integration: load the MAC chosen by HvCore on startup
 * ============================================================================ */

static UNICODE_STRING g_HicMacKeyPath = RTL_CONSTANT_STRING(
    L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Services\\HvCore_v2\\Parameters\\NetworkSpoof");
static UNICODE_STRING g_HicMacValueName = RTL_CONSTANT_STRING(L"MacAddress");

static NTSTATUS MsLoadHicMacFromRegistry(VOID)
{
    OBJECT_ATTRIBUTES oa;
    HANDLE key = NULL;
    NTSTATUS status;
    PKEY_VALUE_PARTIAL_INFORMATION info = NULL;
    ULONG len = sizeof(KEY_VALUE_PARTIAL_INFORMATION) + MS_MAC_ADDR_LEN;
    ULONG resultLen = 0;

    InitializeObjectAttributes(&oa, &g_HicMacKeyPath,
                               OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE,
                               NULL, NULL);
    status = ZwOpenKey(&key, KEY_QUERY_VALUE, &oa);
    if (!NT_SUCCESS(status)) {
        MS_TRACE(MS_TRACE_LEVEL_INFO,
                 "HIC MAC key not present (status=0x%08X), skipping\n", status);
        return status;
    }

    info = (PKEY_VALUE_PARTIAL_INFORMATION)
        ExAllocatePool2(POOL_FLAG_PAGED, len, MS_TAG);
    if (!info) {
        ZwClose(key);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    status = ZwQueryValueKey(key, &g_HicMacValueName,
                             KeyValuePartialInformation,
                             info, len, &resultLen);
    if (NT_SUCCESS(status) &&
        info->Type == REG_BINARY &&
        info->DataLength == MS_MAC_ADDR_LEN) {
        RtlCopyMemory(g_Ms.SpoofedMac, info->Data, MS_MAC_ADDR_LEN);
        g_Ms.Enabled = TRUE;
        MS_TRACE(MS_TRACE_LEVEL_INFO,
                 "Loaded HIC MAC %02X-%02X-%02X-%02X-%02X-%02X from registry\n",
                 g_Ms.SpoofedMac[0], g_Ms.SpoofedMac[1], g_Ms.SpoofedMac[2],
                 g_Ms.SpoofedMac[3], g_Ms.SpoofedMac[4], g_Ms.SpoofedMac[5]);
    } else {
        MS_TRACE(MS_TRACE_LEVEL_WARNING,
                 "HIC MAC value read failed (status=0x%08X type=%u len=%u)\n",
                 status, info->Type, info->DataLength);
    }

    ExFreePoolWithTag(info, MS_TAG);
    ZwClose(key);
    return status;
}

/* ============================================================================
 * Driver Entry / Unload
 * ============================================================================ */

_Use_decl_annotations_
NTSTATUS DriverEntry(PDRIVER_OBJECT Driver, PUNICODE_STRING RegistryPath)
{
    NTSTATUS status;
    
    MS_TRACE_ENTER("DriverEntry");
    UNREFERENCED_PARAMETER(RegistryPath);
    
    RtlZeroMemory(&g_Ms, sizeof(g_Ms));
    
    // 1) NDIS filter registration (must be first for NdisRegisterDeviceEx)
    MS_TRACE(MS_TRACE_LEVEL_INFO, "Registering NDIS filter...\n");
    status = MsNdisFilterRegister(Driver);
    if (!NT_SUCCESS(status)) {
        MS_TRACE(MS_TRACE_LEVEL_ERROR, "MsNdisFilterRegister failed: 0x%08X\n", status);
        MS_TRACE_EXIT("DriverEntry", status);
        return status;
    }
    MS_TRACE(MS_TRACE_LEVEL_INFO, "NDIS filter registered OK\n");
    
    // Initialize synchronization
    ExInitializeFastMutex(&g_Ms.StateLock);

    MS_TRACE(MS_TRACE_LEVEL_INFO, "Registering registry callback...\n");
    status = CmRegisterCallback(MsRegistryCallback, NULL, &g_Ms.Cookie);
    g_Ms.RegistryCallbackStatus = status;
    if (!NT_SUCCESS(status)) {
        MS_TRACE(MS_TRACE_LEVEL_WARNING, "CmRegisterCallback failed: 0x%08X (continuing)\n", status);
        g_Ms.RegistryCallbackActive = FALSE;
    } else {
        MS_TRACE(MS_TRACE_LEVEL_INFO, "Registry callback registered OK\n");
        g_Ms.RegistryCallbackActive = TRUE;
    }
    status = STATUS_SUCCESS;

    MS_TRACE(MS_TRACE_LEVEL_INFO, "Creating control device via NDIS...\n");
    status = MsRegisterControlDevice();
    if (!NT_SUCCESS(status)) {
        MS_TRACE(MS_TRACE_LEVEL_ERROR, "MsRegisterControlDevice failed: 0x%08X\n", status);
        MsNdisFilterUnregister();
        MS_TRACE_EXIT("DriverEntry", status);
        return status;
    }
    
    Driver->DriverUnload = MsUnload;

    /* If HvCore published a MAC for the active HIC profile, adopt it now so
       the spoof is effective from the first adapter enumeration. */
    (VOID)MsLoadHicMacFromRegistry();

    MS_TRACE(MS_TRACE_LEVEL_INFO, "Driver loaded successfully\n");
    MS_TRACE_EXIT("DriverEntry", STATUS_SUCCESS);
    return STATUS_SUCCESS;
}

/* ============================================================================
 * Registry Callback Implementation
 * ============================================================================ */

static NTSTATUS MsRegistryCallback(PVOID CallbackContext, PVOID Argument1, PVOID Argument2)
{
    REG_NOTIFY_CLASS notifyClass = (REG_NOTIFY_CLASS)(ULONG_PTR)Argument1;
    PVOID argument2 = Argument2;
    PREG_QUERY_VALUE_KEY_INFORMATION info;
    UNICODE_STRING valueName = {0};
    UNICODE_STRING networkAddressName = RTL_CONSTANT_STRING(L"NetworkAddress");
    
    UNREFERENCED_PARAMETER(CallbackContext);
    
    InterlockedIncrement((PLONG)&g_Ms.CallbackCallCount);
    
    /* Only interested in PreQueryValueKey for NetworkAddress */
    if (notifyClass != RegNtPreQueryValueKey) {
        return STATUS_SUCCESS;
    }
    
    InterlockedIncrement((PLONG)&g_Ms.CallbackQueryCount);
    
    if (!g_Ms.Enabled) {
        return STATUS_SUCCESS;
    }
    
    info = (PREG_QUERY_VALUE_KEY_INFORMATION)argument2;
    if (!info) {
        return STATUS_SUCCESS;
    }
    
    /* Check if this is a NetworkAddress query */
    if (info->ValueName && info->ValueName->Length > 0) {
        valueName = *info->ValueName;
    }
    
    if (!RtlEqualUnicodeString(&valueName, &networkAddressName, TRUE)) {
        return STATUS_SUCCESS;
    }
    
    InterlockedIncrement((PLONG)&g_Ms.CallbackMatchCount);
    
    /* Verify output buffer is large enough */
    if (info->Length < 13 * sizeof(WCHAR)) {
        return STATUS_SUCCESS;
    }
    

    WCHAR macStr[13]; /* 12 hex chars + null */
    static const WCHAR hexDigits[] = L"0123456789ABCDEF";
    macStr[0]  = hexDigits[(g_Ms.SpoofedMac[0] >> 4) & 0xF];
    macStr[1]  = hexDigits[g_Ms.SpoofedMac[0] & 0xF];
    macStr[2]  = hexDigits[(g_Ms.SpoofedMac[1] >> 4) & 0xF];
    macStr[3]  = hexDigits[g_Ms.SpoofedMac[1] & 0xF];
    macStr[4]  = hexDigits[(g_Ms.SpoofedMac[2] >> 4) & 0xF];
    macStr[5]  = hexDigits[g_Ms.SpoofedMac[2] & 0xF];
    macStr[6]  = hexDigits[(g_Ms.SpoofedMac[3] >> 4) & 0xF];
    macStr[7]  = hexDigits[g_Ms.SpoofedMac[3] & 0xF];
    macStr[8]  = hexDigits[(g_Ms.SpoofedMac[4] >> 4) & 0xF];
    macStr[9]  = hexDigits[g_Ms.SpoofedMac[4] & 0xF];
    macStr[10] = hexDigits[(g_Ms.SpoofedMac[5] >> 4) & 0xF];
    macStr[11] = hexDigits[g_Ms.SpoofedMac[5] & 0xF];
    macStr[12] = L'\0';

    /* Copy to output buffer (no dashes) */
    RtlCopyMemory(info->KeyValueInformation, macStr, 13 * sizeof(WCHAR));
    if (info->ResultLength) {
        *(info->ResultLength) = 13 * sizeof(WCHAR);
    }
    
    InterlockedIncrement((PLONG)&g_Ms.InterceptCount);
    MS_TRACE(MS_TRACE_LEVEL_INFO, "Registry intercept: NetworkAddress spoofed\n");
    
    return STATUS_SUCCESS; /* We handled it, stop propagation */
}

VOID MsUnload(PDRIVER_OBJECT Driver)
{
    MS_TRACE_ENTER("MsUnload");
    UNREFERENCED_PARAMETER(Driver);
    
    if (g_Ms.RegistryCallbackActive) {
        MS_TRACE(MS_TRACE_LEVEL_INFO, "Unregistering registry callback...\n");
        CmUnRegisterCallback(g_Ms.Cookie);
        g_Ms.RegistryCallbackActive = FALSE;
    }
    
    /* Control device was registered against FilterDriverHandle;
       deregister it before the filter driver itself. */
    MS_TRACE(MS_TRACE_LEVEL_INFO, "Unregistering control device...\n");
    MsUnregisterControlDevice();
    
    MS_TRACE(MS_TRACE_LEVEL_INFO, "Unloading NDIS filter...\n");
    MsNdisFilterUnregister();
    
    MS_TRACE(MS_TRACE_LEVEL_INFO, "Unload complete\n");
    MS_TRACE_EXIT("MsUnload", STATUS_SUCCESS);
}

/* ============================================================================
 * NDIS Lightweight Filter - MINIMAL SKELETON
 * ============================================================================ */

static NDIS_STATUS MsNdisFilterRegister(PDRIVER_OBJECT Driver)
{
    NDIS_FILTER_DRIVER_CHARACTERISTICS fc = {0};
    NDIS_STATUS status;
    
    MS_TRACE_ENTER("MsNdisFilterRegister");

    fc.Header.Type = NDIS_OBJECT_TYPE_FILTER_DRIVER_CHARACTERISTICS;
    fc.Header.Revision = NDIS_FILTER_CHARACTERISTICS_REVISION_2;
    fc.Header.Size = NDIS_SIZEOF_FILTER_DRIVER_CHARACTERISTICS_REVISION_2;
    fc.MajorNdisVersion = NDIS_FILTER_MAJOR_VERSION;
    fc.MinorNdisVersion = NDIS_FILTER_MINOR_VERSION;
    fc.MajorDriverVersion = 1;
    fc.MinorDriverVersion = 0;
    // fc.Flags = 0; // zero-initialized
    
    RtlInitUnicodeString(&fc.FriendlyName, L"MacSpoof NDIS LightWeight Filter");
    RtlInitUnicodeString(&fc.UniqueName, L"{A1B2C3D4-E5F6-7890-ABCD-EF1234567890}");
    RtlInitUnicodeString(&fc.ServiceName, L"MacSpoof");
    
    /* Required handlers */
    fc.AttachHandler = MsNdisFilterAttach;
    fc.DetachHandler = MsNdisFilterDetach;
    fc.RestartHandler = MsNdisFilterRestart;
    fc.PauseHandler = MsNdisFilterPause;
    fc.OidRequestHandler = MsNdisFilterOidRequest;
    fc.OidRequestCompleteHandler = MsNdisFilterOidRequestComplete;
    /* All optional handlers remain NULL from zero-init */

    MS_TRACE(MS_TRACE_LEVEL_INFO, "Calling NdisFRegisterFilterDriver...\\n");
    MS_TRACE(MS_TRACE_LEVEL_VERBOSE, "  MajorNdisVersion=%d, MinorNdisVersion=%d\\n", fc.MajorNdisVersion, fc.MinorNdisVersion);
    MS_TRACE(MS_TRACE_LEVEL_VERBOSE, "  Header.Type=0x%08X, Revision=%d, Size=%d\\n", fc.Header.Type, fc.Header.Revision, fc.Header.Size);
    
    status = NdisFRegisterFilterDriver(Driver, NULL, &fc, &g_Ms.FilterDriverHandle);
    
    MS_TRACE(MS_TRACE_LEVEL_INFO, "NdisFRegisterFilterDriver returned: 0x%08X (%s)\\n", 
        status, status == NDIS_STATUS_SUCCESS ? "SUCCESS" : "FAILED");
    
    if (status == NDIS_STATUS_SUCCESS) {
        g_Ms.NdisFilterRegistered = TRUE;
        MS_TRACE(MS_TRACE_LEVEL_INFO, "NDIS filter registered OK\\n");
    } else {
        MS_TRACE(MS_TRACE_LEVEL_ERROR, "NDIS filter registration FAILED\\n");
    }
    
    MS_TRACE_EXIT("MsNdisFilterRegister", (NTSTATUS)status);
    return (NTSTATUS)status;
}

VOID MsNdisFilterUnregister(VOID)
{
    MS_TRACE_ENTER("MsNdisFilterUnregister");
    if (g_Ms.NdisFilterRegistered && g_Ms.FilterDriverHandle) {
        MS_TRACE(MS_TRACE_LEVEL_INFO, "Deregistering NDIS filter...\\n");
        NdisFDeregisterFilterDriver(g_Ms.FilterDriverHandle);
        g_Ms.FilterDriverHandle = NULL;
        g_Ms.NdisFilterRegistered = FALSE;
        MS_TRACE(MS_TRACE_LEVEL_INFO, "NDIS filter unregistered\\n");
    }
    MS_TRACE_EXIT("MsNdisFilterUnregister", STATUS_SUCCESS);
}

static _Use_decl_annotations_ NDIS_STATUS MsNdisFilterAttach(NDIS_HANDLE NdisFilterHandle, NDIS_HANDLE FilterDriverContext, PNDIS_FILTER_ATTACH_PARAMETERS AttachParameters)
{
    PMS_FILTER_MODULE module;
    NDIS_FILTER_ATTRIBUTES attributes = {0};
    NDIS_STATUS status;
    
    MS_TRACE_ENTER("MsNdisFilterAttach");
    UNREFERENCED_PARAMETER(FilterDriverContext);
    UNREFERENCED_PARAMETER(AttachParameters);
    
    MS_TRACE(MS_TRACE_LEVEL_INFO, "FilterHandle=0x%p\\n", NdisFilterHandle);

    module = (PMS_FILTER_MODULE)ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*module), MS_TAG);
        if (!module) {
            MS_TRACE(MS_TRACE_LEVEL_ERROR, "ExAllocatePool2 failed\n");
            MS_TRACE_EXIT("MsNdisFilterAttach", NDIS_STATUS_RESOURCES);
            return NDIS_STATUS_RESOURCES;
        }
        RtlZeroMemory(module, sizeof(*module));
        module->FilterHandle = NdisFilterHandle;
    
        attributes.Header.Type = NDIS_OBJECT_TYPE_FILTER_ATTRIBUTES;
        attributes.Header.Revision = NDIS_FILTER_ATTRIBUTES_REVISION_1;
        attributes.Header.Size = NDIS_SIZEOF_FILTER_ATTRIBUTES_REVISION_1;
        attributes.Flags = 0;
    
    MS_TRACE(MS_TRACE_LEVEL_VERBOSE, "Calling NdisFSetAttributes...\\n");
    status = NdisFSetAttributes(NdisFilterHandle, module, &attributes);
    if (status != NDIS_STATUS_SUCCESS) {
            MS_TRACE(MS_TRACE_LEVEL_ERROR, "NdisFSetAttributes failed: 0x%08X\n", status);
            ExFreePoolWithTag(module, MS_TAG);
            MS_TRACE_EXIT("MsNdisFilterAttach", status);
            return status;
        }
    MS_TRACE(MS_TRACE_LEVEL_INFO, "NdisFSetAttributes OK\\n");
    InterlockedIncrement(&g_Ms.NdisHookActive);
    
    MS_TRACE(MS_TRACE_LEVEL_INFO, "Attach complete\\n");
    MS_TRACE_EXIT("MsNdisFilterAttach", NDIS_STATUS_SUCCESS);
    return NDIS_STATUS_SUCCESS;
}

static _Use_decl_annotations_ VOID MsNdisFilterDetach(NDIS_HANDLE FilterModuleContext)
{
    PMS_FILTER_MODULE module = (PMS_FILTER_MODULE)FilterModuleContext;
    MS_TRACE_ENTER("MsNdisFilterDetach");
    NT_ASSERT(module != NULL);
    NT_ASSERT(InterlockedDecrement(&g_Ms.NdisHookActive) >= 0);
    ExFreePoolWithTag(module, MS_TAG);
    MS_TRACE(MS_TRACE_LEVEL_INFO, "Detach complete\n");
    MS_TRACE_EXIT("MsNdisFilterDetach", STATUS_SUCCESS);
}

static _Use_decl_annotations_ NDIS_STATUS MsNdisFilterRestart(NDIS_HANDLE FilterModuleContext, PNDIS_FILTER_RESTART_PARAMETERS RestartParameters)
{
    MS_TRACE_ENTER("MsNdisFilterRestart");
    UNREFERENCED_PARAMETER(FilterModuleContext);
    UNREFERENCED_PARAMETER(RestartParameters);
    MS_TRACE_EXIT("MsNdisFilterRestart", NDIS_STATUS_SUCCESS);
    return NDIS_STATUS_SUCCESS;
}

static _Use_decl_annotations_ NDIS_STATUS MsNdisFilterPause(NDIS_HANDLE FilterModuleContext, PNDIS_FILTER_PAUSE_PARAMETERS PauseParameters)
{
    MS_TRACE_ENTER("MsNdisFilterPause");
    UNREFERENCED_PARAMETER(FilterModuleContext);
    UNREFERENCED_PARAMETER(PauseParameters);
    MS_TRACE_EXIT("MsNdisFilterPause", NDIS_STATUS_SUCCESS);
    return NDIS_STATUS_SUCCESS;
}

/* ============================================================================
 * NDIS OID Request Interception
 * ============================================================================ */

static VOID MsCopyOidResult(
    _Inout_ PNDIS_OID_REQUEST originalRequest,
    _In_ PNDIS_OID_REQUEST cloneRequest,
    _In_ NDIS_STATUS status)
{
    switch (originalRequest->RequestType) {
    case NdisRequestQueryInformation:
    case NdisRequestQueryStatistics:
        originalRequest->DATA.QUERY_INFORMATION.BytesWritten =
            cloneRequest->DATA.QUERY_INFORMATION.BytesWritten;
        originalRequest->DATA.QUERY_INFORMATION.BytesNeeded =
            cloneRequest->DATA.QUERY_INFORMATION.BytesNeeded;
        break;
    case NdisRequestSetInformation:
        originalRequest->DATA.SET_INFORMATION.BytesRead =
            cloneRequest->DATA.SET_INFORMATION.BytesRead;
        originalRequest->DATA.SET_INFORMATION.BytesNeeded =
            cloneRequest->DATA.SET_INFORMATION.BytesNeeded;
        break;
    case NdisRequestMethod:
        originalRequest->DATA.METHOD_INFORMATION.BytesRead =
            cloneRequest->DATA.METHOD_INFORMATION.BytesRead;
        originalRequest->DATA.METHOD_INFORMATION.BytesWritten =
            cloneRequest->DATA.METHOD_INFORMATION.BytesWritten;
        originalRequest->DATA.METHOD_INFORMATION.BytesNeeded =
            cloneRequest->DATA.METHOD_INFORMATION.BytesNeeded;
        break;
    default:
        break;
    }

    if (status == NDIS_STATUS_SUCCESS && g_Ms.Enabled &&
        originalRequest->RequestType == NdisRequestQueryInformation &&
        (originalRequest->DATA.QUERY_INFORMATION.Oid == OID_802_3_PERMANENT_ADDRESS ||
         originalRequest->DATA.QUERY_INFORMATION.Oid == OID_802_3_CURRENT_ADDRESS) &&
        originalRequest->DATA.QUERY_INFORMATION.InformationBufferLength >= MS_MAC_ADDR_LEN &&
        originalRequest->DATA.QUERY_INFORMATION.InformationBuffer != NULL) {
        if (RtlCompareMemory(g_Ms.OriginalMac, "\0\0\0\0\0\0",
                             MS_MAC_ADDR_LEN) == MS_MAC_ADDR_LEN) {
            RtlCopyMemory(g_Ms.OriginalMac,
                          originalRequest->DATA.QUERY_INFORMATION.InformationBuffer,
                          MS_MAC_ADDR_LEN);
        }
        RtlCopyMemory(originalRequest->DATA.QUERY_INFORMATION.InformationBuffer,
                      g_Ms.SpoofedMac, MS_MAC_ADDR_LEN);
        originalRequest->DATA.QUERY_INFORMATION.BytesWritten = MS_MAC_ADDR_LEN;
        originalRequest->DATA.QUERY_INFORMATION.BytesNeeded = 0;
        InterlockedIncrement((PLONG)&g_Ms.InterceptCount);
    }
}

static _Use_decl_annotations_ NDIS_STATUS MsNdisFilterOidRequest(
    NDIS_HANDLE FilterModuleContext,
    PNDIS_OID_REQUEST OidRequest)
{
    PMS_FILTER_MODULE module = (PMS_FILTER_MODULE)FilterModuleContext;
    PNDIS_OID_REQUEST cloneRequest = NULL;
    NDIS_STATUS status;

    if (module == NULL || OidRequest == NULL)
        return NDIS_STATUS_INVALID_PARAMETER;

    status = NdisAllocateCloneOidRequest(module->FilterHandle, OidRequest,
                                         MS_TAG, &cloneRequest);
    if (status != NDIS_STATUS_SUCCESS) {
        return status;
    }
    RtlCopyMemory(cloneRequest->SourceReserved, &OidRequest,
                  sizeof(OidRequest));
    status = NdisFOidRequest(module->FilterHandle, cloneRequest);
    if (status == NDIS_STATUS_PENDING)
        return status;

    MsCopyOidResult(OidRequest, cloneRequest, status);
    NdisFreeCloneOidRequest(module->FilterHandle, cloneRequest);
    return status;
}

static _Use_decl_annotations_ VOID MsNdisFilterOidRequestComplete(
    NDIS_HANDLE FilterModuleContext,
    PNDIS_OID_REQUEST OidRequest,
    NDIS_STATUS Status)
{
    PMS_FILTER_MODULE module = (PMS_FILTER_MODULE)FilterModuleContext;
    PNDIS_OID_REQUEST originalRequest;

    if (module == NULL || OidRequest == NULL)
        return;
    originalRequest = NULL;
    RtlCopyMemory(&originalRequest, OidRequest->SourceReserved,
                  sizeof(originalRequest));
    if (originalRequest == NULL) {
        NdisFreeCloneOidRequest(module->FilterHandle, OidRequest);
        return;
    }
    MsCopyOidResult(originalRequest, OidRequest, Status);
    NdisFreeCloneOidRequest(module->FilterHandle, OidRequest);
    NdisFOidRequestComplete(module->FilterHandle, originalRequest, Status);
}
