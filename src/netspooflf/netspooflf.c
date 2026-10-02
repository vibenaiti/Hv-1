; ============================================================================
; NetSpoof Lower-Filter C Source skeleton (WDK 10.0.28000.2526 compatible)
; ============================================================================

#include <ndis.h>
#include <wdm.h>
#include <sddl.h>

// ============================================================================
; Global State — Same pattern as NS_LEVEL=1 LWF (lock-free, Interlocked-only)
// ============================================================================

#define NETSPOOF_TAG            'PSTN'

static volatile LONG        g_SpoofEnabled = 0;
static UINT8                g_FakeMac[6]   = {0};
static volatile LONG64      g_OidSeen      = 0;
static volatile LONG64      g_OidQueryCur  = 0;
static volatile LONG64      g_OidQueryPerm = 0;
static volatile LONG64      g_OidPatched[2]= {0};  // [0]=current, [1]=permanent

// ============================================================================
; Lower-Filter Context (per-filter-instance)
// ============================================================================

typedef struct _LOWERFILTER_CONTEXT {
    NDIS_HANDLE NdisHandle;           // Handle from NdisFRegisterFilterDriver
    NDIS_HANDLE AboveMiniportHandle;    // Track position: filter above this handle
    NDIS_HANDLE FilterDriverHandle;     // Original LWF handle (for coexistence)
} LOWERFILTER_CONTEXT, *PLOWERFILTER_CONTEXT;

// ============================================================================
; Forward Declarations
; ============================================================================

NDIS_STATUS NsLowerFilterInitialize(NDIS_HANDLE FilterDriverHandle);
VOID        NsLowerFilterUnload(PDRIVER_OBJECT  Drv);
NDIS_STATUS NsLowerFilterOidRequest(
    NDIS_HANDLE  FilterModuleContext,
    PNDIS_OID_REQUEST  Request
);
VOID        NsLowerFilterOidRequestComplete(
    NDIS_HANDLE  FilterModuleContext,
    PNDIS_OID_REQUEST  Request,
    NDIS_STATUS      Status
);

// ============================================================================
; DriverEntry
; ============================================================================

_Nost_decl_annotations_
NTSTATUS DriverEntry(PDRIVER_OBJECT drv, PUNICODE_STRING reg)
{
    UNREFERENCED_PARAMETER(reg);

    // Initialize global state (PASSIVE_LEVEL, no spinlocks)
    NdisZeroMemory(&g_FakeMac, sizeof(g_FakeMac));
    InterlockedExchange(&g_SpoofEnabled, 0);

    // Initialize filter characteristics
    NDIS_FILTER_DRIVER_CHARACTERISTICS ch;
    NdisZeroMemory(&ch, sizeof(ch));
    ch.Header.Type    = NDIS_OBJECT_TYPE_FILTER_DRIVER_CHARACTERISTICS;
    ch.Header.Revision = NDIS_FILTER_DRIVER_CHARACTERISTICS_REVISION_1;
    ch.Header.Size    = sizeof(ch);
    ch.MajorNdisVersion  = NDIS_FILTER_MAJOR_VERSION;   // 6
    ch.MinorNdisVersion  = NDIS_FILTER_MINOR_VERSION;   // 0 (overridden by INF)
    ch.Flags            = 0;
    ch.FriendlyName     = L"NetSpoof Lower-Filter";
    ch.UniqueName       = L"{9A2C9E41-5B3D-4F8A-9C1E-2D6B8A4F5C7E}";
    ch.ServiceName      = L"NetSpoofLF";
    ch.AttachHandler    = NsLowerFilterAttach;
    ch.DetachHandler    = NsLowerFilterDetach;
    ch.RestartHandler   = NsLowerFilterRestart;
    ch.PauseHandler     = NsLowerFilterPause;

    // OID Request Handler — Request-path interception (NEW)
    ch.OidRequestHandler          = NsLowerFilterOidRequest;
    ch.OidRequestCompleteHandler  = NsLowerFilterOidRequestComplete;

    NDIS_STATUS st = NdisFRegisterFilterDriver(drv, NULL, &ch, &g_FilterDriverHandle);
    if (st != NDIS_STATUS_SUCCESS) {
        KdPrint(("NetSpoofLF: NdisFRegisterFilterDriver st=0x%08X\n", st));
        return st;
    }

    // Setup registry for coexistence with NS_LEVEL=1 LWF
    NsLowerFilterSetupRegistry();

    // Standard driver setup
    drv->MajorFunction[IRP_MJ_CREATE]  = NsLowerFilterCreateClose;
    drv->MajorFunction[IRP_MJ_CLOSE]   = NsLowerFilterCreateClose;
    drv->MajorFunction[IRP_MJ_DEVICE_CONTROL] = NsLowerFilterDeviceControl;
    drv->DriverUnload              = NsLowerFilterUnload;

    KdPrint(("NetSpoofLF: DriverEntry OK (enabled=%ld)\n", g_SpoofEnabled));
    return STATUS_SUCCESS;
}

// ============================================================================
; Registry Positioning for Coexistence
; ============================================================================

VOID NsLowerFilterSetupRegistry(NDIS_HANDLE FilterDriverHandle)
{
    // Set UpperRange/LowerRange to enable coexistence with NS_LEVEL=1 LWF
    // Lower-Filter captures stack below the LWF's UpperRange constraint
    
    RTL_QUERY_REGISTRY_TABLE  table[2];
    RtlZeroMemory(&table, sizeof(table));
    
    table[0].QueryRoutine = NULL;
    table[0].Name         = (PWSTR)L"LowerRange";
    table[1].QueryRoutine = NULL;
    table[1].Name         = (PWSTR)L"UpperRange";
    
    // Query and set values to establish filter positioning
    (VOID)RtlQueryRegistryValues(
        RTL_REGISTRY_HANDLE,
        FilterDriverHandle,
        table, NULL, NULL);
}

// ============================================================================
; OID Request Handler — Request Path Interception
; ============================================================================

NDIS_STATUS NsLowerFilterOidRequest(
    NDIS_HANDLE  FilterModuleContext,
    PNDIS_OID_REQUEST  Request
)
{
    // PASSIVE_LEVEL — same IRQL discipline as NS_LEVEL=1 LWF
    
    if (Request->RequestType == NdisRequestQueryInformation) {
        
        // === PERMANENT ADDRESS INTERCEPTION (Request Path) ===
        if (Request->DATA.QUERY_INFORMATION.Oid == OID_802_3_PERMANENT_ADDRESS) {
            if (g_SpoofEnabled &&
                Request->DATA.QUERY_INFORMATION.InformationBufferLength >= 6) {
                
                // Patch BEFORE miniport processes — overrides hardware cache
                RtlCopyMemory(
                    Request->DATA.QUERY_INFORMATION.InformationBuffer,
                    g_FakeMac, 6);
                
                InterlockedIncrement64(&g_OidPatched[1]);  // permanent counter
                return NDIS_STATUS_SUCCESS;  // Bypass miniport entirely
            }
        }
        
        // === CURRENT ADDRESS (defer to LWF completion handler) ===
        if (Request->DATA.QUERY_INFORMATION.Oid == OID_802_3_CURRENT_ADDRESS) {
            // Track query counter but defer patching to LWF completion
            // This preserves existing NS_LEVEL=1 behavior for CurrentAddress
            if (g_SpoofEnabled &&
                Request->DATA.QUERY_INFORMATION.InformationBufferLength >= 6) {
                InterlockedIncrement64(&g_OidQueryCur);
            }
        }
    }
    
    // Delegate to miniport below — return PENDING for completion path
    // This ensures: if Lower-Filter doesn't fully intercept, LWF completion still runs
    return NDIS_STATUS_PENDING;
}

// ============================================================================
; OID Request Complete — For OIDs Not Fully Intercepted
; ============================================================================

VOID NsLowerFilterOidRequestComplete(
    NDIS_HANDLE  FilterModuleContext,
    PNDIS_OID_REQUEST  Request,
    NDIS_STATUS      Status
)
{
    // PASSIVE_LEVEL — same pattern as NS_LEVEL=1 LWF
    
    // Only called when Lower-Filter returns NDIS_STATUS_PENDING
    // (i.e., when Lower-Filter defers to miniport for processing)
    
    PNDIS_OID_REQUEST original =
        *(PNDIS_OID_REQUEST*)Request->SourceReserved;
    
    // Bookkeeping for queries we tracked but didn't fully intercept
    if (Request->RequestType == NdisRequestQueryInformation) {
        if (Request->DATA.QUERY_INFORMATION.Oid == OID_802_3_CURRENT_ADDRESS) {
            InterlockedIncrement64(&g_OidQueryCur);
        }
    }
    
    // Forward to original miniport's complete handler
    NdisFOidRequestComplete(AboveMiniportHandle, original, Status);
}

// ============================================================================
; Filter Attach/Detach
; ============================================================================

NDIS_STATUS NsLowerFilterAttach(
    NDIS_HANDLE  FilterDriverHandle,
    NDIS_HANDLE  FilterDriverContext,
    PNDIS_FILTER_ATTACH_PARAMETERS  attachParameters)
{
    PLOWERFILTER_CONTEXT  ctx;
    
    ctx = (PLOWERFILTER_CONTEXT)NdisAllocateMemoryWithTagPriority(
        FilterDriverHandle, sizeof(LOWERFILTER_CONTEXT), NETSPOOF_TAG,
        NormalPoolPriority);
    
    if (!ctx) return NDIS_STATUS_RESOURCES;
    
    NdisZeroMemory(ctx, sizeof(LOWERFILTER_CONTEXT));
    ctx->NdisHandle = attachParameters->FilterDriverHandle;
    
    // Track position relative to miniport (for coexistence logic)
    ctx->AboveMiniportHandle = attachParameters->AboveMiniportHandle;
    ctx->FilterDriverHandle  = attachParameters->FilterDriverHandle;
    
    InterlockedIncrement(&g_AttachCount);
    
    // Store context for later use in OID handlers
    NdisSetInformationFilterModule(attachParameters->FilterDriverContext,
        ctx, sizeof(LOWERFILTER_CONTEXT));
    
    return NDIS_STATUS_SUCCESS;
}

VOID NsLowerFilterDetach(
    NDIS_HANDLE  FilterDriverContext)
{
    PLOWERFILTER_CONTEXT  ctx;
    
    ctx = (PLOWERFILTER_CONTEXT)NdsGetInformationFilterModule(
        FilterDriverContext, sizeof(LOWERFILTER_CONTEXT));
    
    if (ctx) {
        NdisSetInformationFilterModule(FilterDriverContext, NULL, 0);
        NdisFreeMemory(ctx, sizeof(LOWERFILTER_CONTEXT), 0);
        InterlockedDecrement(&g_AttachCount);
    }
}

// ============================================================================
; Unload
; ============================================================================

VOID NsLowerFilterUnload(PDRIVER_OBJECT  Drv)
{
    UNREFERENCED_PARAMETER(Drv);
    
    if (g_FilterDriverHandle) {
        NdisFDeregisterFilterDriver(g_FilterDriverHandle);
        g_FilterDriverHandle = NULL;
    }
    
    if (g_SymLink.Buffer) {
        if (g_LinkCreated) IoDeleteSymbolicLink(&g_SymLink);
        ExFreePoolWithTag(g_SymLink.Buffer, NETSPOOF_TAG);
    }
    if (g_Cdo) IoDeleteDevice(g_Cdo);
}

// ============================================================================
; Device IO Control
; ============================================================================

NTSTATUS NsLowerFilterDeviceControl(
    PDEVICE_OBJECT  DeviceObject,
    PIRP           Irp)
{
    PIO_STACK_LOCATION  sp = IoGetCurrentIrpStackLocation(Irp);
    ULONG               inLen = sp->Parameters.DeviceIoControl.InputBufferLength;
    ULONG               outLen = sp->Parameters.DeviceIoControl.OutputBufferLength;
    NTSTATUS            st = STATUS_SUCCESS;
    ULONG_PTR           info = 0;
    
    switch (sp->Parameters.DeviceIoControl.IoControlCode) {
        
    case IOCTL_LOWERFILTER_STATUS:
        if (outLen < sizeof(LF_STATUS)) { st = STATUS_BUFFER_TOO_SMALL; break; }
        {
            LF_STATUS* s = (LF_STATUS*)Irp->AssociatedIrp.SystemBuffer;
            s->SpoofEnabled = g_SpoofEnabled;
            s->OidSeen      = (ULONG)g_OidSeen;
            s->OidPatchedCurrent = (ULONG)g_OidPatched[0];
            s->OidPatchedPermanent = (ULONG)g_OidPatched[1];
            info = sizeof(LF_STATUS);
        }
        break;
        
    case IOCTL_LOWERFILTER_MACPATCH:

        if (inLen >= sizeof(LF_MACPATCH)) {
            LF_MACPATCH* p = (LF_MACPATCH*)Irp->AssociatedIrp.SystemBuffer;
            if (!g_SpoofEnabled) {
                RtlCopyMemory(g_FakeMac, p->NewMac, 6);
                InterlockedExchange(&g_SpoofEnabled, 1);
            } else {
                st = STATUS_DEVICE_BUSY;
            }
        }
        break;
        
    default:
        st = STATUS_INVALID_DEVICE_REQUEST;
        break;
    }
    
    Irp->IoStatus.Status = st;
    Irp->IoStatus.Information = info;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return st;
}

// ============================================================================
; Filter Callbacks (Attach/Detach/Pause/Restart)
// ============================================================================

NDIS_STATUS NsLowerFilterPause(NDIS_HANDLE  FilterModuleContext, PNDIS_FILTER_PAUSE_PARAMETERS  Parameters)
{
    UNREFERENCED_PARAMETER(Parameters);
    return NDIS_STATUS_SUCCESS;
}

NDIS_STATUS NsLowerFilterRestart(NDIS_HANDLE  FilterModuleContext, PNDIS_FILTER_RESTART_PARAMETERS  Parameters)
{
    UNREFERENCED_PARAMETER(FilterModuleContext);
    UNREFERENCED_PARAMETER(Parameters);
    return NDIS_STATUS_SUCCESS;
}

// ============================================================================
; Global Constants & Types
; ============================================================================

typedef struct _LF_STATUS {
    ULONG  SpoofEnabled;
    ULONG  OidSeen;
    ULONG  OidPatchedCurrent;
    ULONG  OidPatchedPermanent;
} LF_STATUS, *PLF_STATUS;

typedef struct _LF_MACPATCH {
    UCHAR  NewMac[6];
} LF_MACPATCH, *PLF_MACPATCH;

// Filter module context access helpers
NDIS_HANDLE NsGetFilterContext(NDIS_HANDLE FilterDriverContext);
VOID NsSetFilterContext(NDIS_HANDLE FilterDriverContext, PVOID Context, ULONG ContextSize);

#endif