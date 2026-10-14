// ============================================================================
// smbios_hook.h — Kernel-mode hook for ExGetSystemFirmwareTable
// Spoofs GetSystemFirmwareTable('RSMB', ...) and WMI firmware readers that
// go through the kernel exported routine.
// ============================================================================
#pragma once

#include "hv_types_defs.h"

#if defined(__cplusplus)
extern "C" {
#endif

NTSTATUS SmbiosHookInit(VOID);
VOID SmbiosHookCleanup(VOID);

#if defined(__cplusplus)
}
#endif
