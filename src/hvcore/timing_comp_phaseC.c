// ============================================================================
// timing_comp_phaseC.c — Minimal timing compensator for Phase C.
// Only HvTimingCompInit needed for vCPU init. No hvcore.h.
// ============================================================================
#include <ntddk.h>
#include <intrin.h>
#include "hardware/hv_hal.h"
#include "timing_comp.h"

VOID HvTimingCompInit(PVCPU vcpu)
{
    PTIMING_COMPENSATOR tc = &vcpu->TimingComp;

    tc->TscOffset = 0;
    tc->EmaOffset = 0;
    tc->EmaCount = 0;
    tc->ExitTscAccum = 0;
    tc->ExitTscCount = 0;
    tc->MinExitCycles = (UINT64)-1;
    tc->MaxExitCycles = 0;
    tc->LastExitCycles = 0;
    tc->HostTscAtEntry = 0;
    tc->LastGuestTsc = 0;
    tc->VmExitCount = 0;

    // TPM-specific fields
    tc->TpmCmdTscAtEnter = 0;
    tc->TpmCmdCyclesAccum = 0;
    tc->TpmCmdCount = 0;
    tc->TpmCmdCyclesTotal = 0;
    tc->TpmCmdCountTotal = 0;
    tc->TpmMinCycles = (UINT64)-1;
    tc->TpmMaxCycles = 0;
    tc->JitterBufferCycles = 0;

    // Nested fields
    tc->NestedEntryCyclesTotal = 0;
    tc->NestedExitCyclesTotal = 0;
    tc->NestedEntryCount = 0;
    tc->NestedExitCount = 0;
    tc->NestedMinCycles = (UINT64)-1;
    tc->NestedMaxCycles = 0;
    tc->NestedAvgEntryCycles = 0;
    tc->NestedAvgExitCycles = 0;

    // VMCS_TSC_OFFSET zeroed via HAL when VMCS is initialized
    // (vmcs.c calls this after VMCS setup)
}