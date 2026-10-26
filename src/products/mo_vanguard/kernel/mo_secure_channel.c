// mo_secure_channel.c — canal autenticado user-mode ↔ kernel M+O

#include <ntddk.h>
#include "mo_vanguard_internal.h"
#include "hvcore.h"

#ifdef ALLOC_PRAGMA
#pragma alloc_text(INIT, MoSecureChannelInitialize)
#pragma alloc_text(PAGE, MoSecureChannelCleanup)
#pragma alloc_text(PAGE, MoHandlePing)
#endif

static BOOLEAN g_SecureChannelInitialized = FALSE;

NTSTATUS MoSecureChannelInitialize(VOID)
{
    PAGED_CODE();
    // TODO: gerar/derivar chave de sessão, configurar ACL do device object
    g_SecureChannelInitialized = TRUE;
    KdPrint(("MO: secure channel initialized\n"));
    return STATUS_SUCCESS;
}

VOID MoSecureChannelCleanup(VOID)
{
    PAGED_CODE();
    g_SecureChannelInitialized = FALSE;
    KdPrint(("MO: secure channel cleanup\n"));
}

NTSTATUS MoHandlePing(
    _Inout_ PVOID Buffer,
    _In_ ULONG InLen,
    _In_ ULONG OutLen,
    _Out_ PULONG_PTR Info)
{
    PMO_PING_REQUEST req;
    PMO_PING_RESPONSE res;

    PAGED_CODE();
    *Info = 0;
    if (InLen < sizeof(MO_PING_REQUEST) ||
        OutLen < sizeof(MO_PING_RESPONSE)) {
        return STATUS_BUFFER_TOO_SMALL;
    }

    req = (PMO_PING_REQUEST)Buffer;
    res = (PMO_PING_RESPONSE)Buffer;

    if (req->Magic != MO_REQUEST_MAGIC) {
        return STATUS_INVALID_PARAMETER;
    }

    res->Status = MoSuccess;
    res->Flags = MO_PING_FLAG_CHANNEL_MARKER;
    res->DriverBase = 0;                // exportar base do driver quando util
    res->HypervisorActive = (g_Hv.State == HvStateOn) ? 1 : 0;

    *Info = sizeof(MO_PING_RESPONSE);
    return STATUS_SUCCESS;
}
