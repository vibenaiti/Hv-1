// ============================================================================
// lifecycle_runtime_api.h — narrow lifecycle control boundary.
//
// This API exposes only serialized start/stop control. It does not authorize
// backend entry, root-mode execution, or module policy activation.
// ============================================================================
#pragma once

#include "../core/hvcore_types.h"
#include "../abi/hvlab_ioctl.h"

NTSTATUS HvStart(VOID);
NTSTATUS HvStop(VOID);
NTSTATUS HvProbeCpu(ULONG TargetCpu, PHVLAB_PHASEC_LAUNCH_RESULT Result);
NTSTATUS HvStartMultiCpu(const HVLAB_PHASEC_LAUNCH_REQUEST_V2* Request,
                         HVLAB_PHASEC_LAUNCH_RESULT_V2* Result);
NTSTATUS HvStopMultiCpu(VOID);
