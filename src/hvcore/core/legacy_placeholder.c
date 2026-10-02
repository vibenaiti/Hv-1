// ============================================================================
// core/legacy_placeholder.c — deterministic fail-closed legacy boundary.
// ============================================================================
#include <ntddk.h>
#include "core/hv_legacy_placeholder.h"

NTSTATUS HvLegacyModulePlaceholder(PCSTR moduleName)
{
    UNREFERENCED_PARAMETER(moduleName);
    return STATUS_NOT_SUPPORTED;
}