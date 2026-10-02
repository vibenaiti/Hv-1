#include <ndis.h>

#define TESTOID_TAG 'DIOT'

typedef struct _TEST_ADAPTER {
    NDIS_HANDLE ProtocolHandle;
    NDIS_HANDLE BindingHandle;
    NDIS_EVENT BindEvent;
    NDIS_STATUS BindStatus;
} TEST_ADAPTER;

static TEST_ADAPTER g_Adapter = {0};

static VOID TestBindComplete(
    NDIS_STATUS Status,
    NDIS_HANDLE ProtocolBindingContext,
    PNDIS_BIND_PARAMETERS BindParams)
{
    TEST_ADAPTER* adapter = (TEST_ADAPTER*)ProtocolBindingContext;
    adapter->BindStatus = Status;
    if (Status == NDIS_STATUS_SUCCESS) {
        adapter->BindingHandle = BindParams->BindingHandle;
    }
    NdisSetEvent(&adapter->BindEvent);
}

static VOID TestUnbindComplete(
    NDIS_STATUS Status,
    NDIS_HANDLE ProtocolBindingContext)
{
    UNREFERENCED_PARAMETER(Status);
    UNREFERENCED_PARAMETER(ProtocolBindingContext);
}

static NDIS_STATUS TestOidRequestComplete(
    NDIS_HANDLE ProtocolBindingContext,
    PNDIS_OID_REQUEST Request,
    NDIS_STATUS Status)
{
    TEST_ADAPTER* adapter = (TEST_ADAPTER*)ProtocolBindingContext;
    UNREFERENCED_PARAMETER(adapter);
    UNREFERENCED_PARAMETER(Request);
    return Status;
}

static VOID TestStatus(
    NDIS_HANDLE ProtocolBindingContext,
    PNDIS_STATUS_INDICATION StatusIndication)
{
    UNREFERENCED_PARAMETER(ProtocolBindingContext);
    UNREFERENCED_PARAMETER(StatusIndication);
}

static NDIS_PROTOCOL_DRIVER_CHARACTERISTICS g_ProtocolChars = {
    .Header = {
        .Type = NDIS_OBJECT_TYPE_PROTOCOL_DRIVER_CHARACTERISTICS,
        .Revision = NDIS_PROTOCOL_DRIVER_CHARACTERISTICS_REVISION_1,
        .Size = sizeof(NDIS_PROTOCOL_DRIVER_CHARACTERISTICS)
    },
    .MajorNdisVersion = 6,
    .MinorNdisVersion = 80,
    .MajorDriverVersion = 1,
    .MinorDriverVersion = 0,
    .Name = {0},
    .OpenAdapterCompleteHandler = NULL,
    .CloseAdapterCompleteHandler = NULL,
    .SendNetBufferListsCompleteHandler = NULL,
    .ReceiveNetBufferListsHandler = NULL,
    .ReceiveNetBufferListsCompleteHandler = NULL,
    .StatusHandler = TestStatus,
    .RequestCompleteHandler = TestOidRequestComplete,
    .BindAdapterHandlerEx = NULL,
    .UnbindAdapterHandlerEx = NULL,
    .NetPnPEventHandler = NULL,
    .UninstallHandler = NULL,
    .OidRequestCompleteHandler = TestOidRequestComplete,
    .BindAdapterCompleteHandlerEx = TestBindComplete,
    .UnbindAdapterCompleteHandlerEx = TestUnbindComplete
};

static NTSTATUS TestSendOidRequest(TEST_ADAPTER* adapter)
{
    NDIS_OID_REQUEST request;
    UCHAR buffer[6] = {0};
    NDIS_STATUS status;

    NdisZeroMemory(&request, sizeof(request));
    request.Header.Type = NDIS_OBJECT_TYPE_OID_REQUEST;
    request.Header.Revision = NDIS_OID_REQUEST_REVISION_1;
    request.Header.Size = sizeof(NDIS_OID_REQUEST);
    request.RequestType = NdisRequestQueryInformation;
    request.RequestId = 0;
    request.DATA.QUERY_INFORMATION.Oid = OID_802_3_PERMANENT_ADDRESS;
    request.DATA.QUERY_INFORMATION.InformationBuffer = buffer;
    request.DATA.QUERY_INFORMATION.InformationBufferLength = 6;
    request.DATA.QUERY_INFORMATION.BytesWritten = 0;
    request.DATA.QUERY_INFORMATION.BytesNeeded = 0;

    status = NdisOidRequest(adapter->BindingHandle, &request);
    if (status == NDIS_STATUS_PENDING) {
        // No event to wait on in this simple test; we'd need a completion event
        // For now, just return the pending status
        return status;
    }
    return status;
}

static NTSTATUS DriverEntry(PDRIVER_OBJECT DriverObject, PUNICODE_STRING RegistryPath)
{
    NDIS_STATUS status;
    NDIS_STRING protocolName = RTL_CONSTANT_STRING(L"TestOidProtocol");
    UNICODE_STRING adapterName = RTL_CONSTANT_STRING(L"\\DEVICE\\{Ethernet_GUID}"); // placeholder

    UNREFERENCED_PARAMETER(RegistryPath);

    g_ProtocolChars.Name = protocolName;
    g_ProtocolChars.MajorNdisVersion = 6;
    g_ProtocolChars.MinorNdisVersion = 80;

    status = NdisRegisterProtocolDriver(&g_Adapter, &g_ProtocolChars, &g_Adapter.ProtocolHandle);
    if (status != NDIS_STATUS_SUCCESS) {
        return status;
    }

    NdisInitializeEvent(&g_Adapter.BindEvent);

    // In a real test, we'd use NdisOpenAdapterEx with the correct adapter name
    // For this minimal test, we just register and unregister
    NdisDeregisterProtocolDriver(g_Adapter.ProtocolHandle);
    return STATUS_SUCCESS;
}

static VOID DriverUnload(PDRIVER_OBJECT DriverObject)
{
    UNREFERENCED_PARAMETER(DriverObject);
    if (g_Adapter.ProtocolHandle) {
        NdisDeregisterProtocolDriver(g_Adapter.ProtocolHandle);
    }
}
