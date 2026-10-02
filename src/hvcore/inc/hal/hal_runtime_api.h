// ============================================================================
// hal_runtime_api.h — narrow HAL runtime boundary (SafeLab extension).
// This API exposes only HAL start/stop and query. No backend activation.
// ============================================================================
#pragma once
#include "hardware/hv_hal.h"

NTSTATUS HvHalStart(VOID);
NTSTATUS HvHalStop(VOID);
NTSTATUS HvHalQuery(PVOID buffer, ULONG bufferLength, PULONG returnedLength);