// ============================================================================
// hv_module_api.h — static module extension boundary.
//
// This descriptor is a compile-time interface only. SafeLab does not perform
// dynamic loading, hidden registration, or backend activation through it.
// ============================================================================
#pragma once

#include "hvcore_types.h"

#define HV_MODULE_API_VERSION 1u
#define HV_MODULE_FLAG_READ_ONLY 0x00000001u
#define HV_MODULE_FLAG_COMPILE_ONLY 0x00000002u

typedef NTSTATUS (*PHV_MODULE_START)(VOID);
typedef VOID (*PHV_MODULE_STOP)(VOID);
typedef NTSTATUS (*PHV_MODULE_QUERY)(PVOID buffer, ULONG bufferLength,
                                     PULONG returnedLength);

typedef struct _HV_MODULE_DESCRIPTOR {
    ULONG Size;
    ULONG Version;
    ULONG Flags;
    ULONG DependencyCount;
    PCSTR Name;
    const PCSTR* Dependencies;
    PHV_MODULE_START Start;
    PHV_MODULE_STOP Stop;
    PHV_MODULE_QUERY Query;
} HV_MODULE_DESCRIPTOR, *PHV_MODULE_DESCRIPTOR;

C_ASSERT(sizeof(HV_MODULE_DESCRIPTOR) >= (sizeof(ULONG) * 4));
