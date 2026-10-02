// ============================================================================
// timing_comp.h — P5d: Timing Compensator Header
// PHASE: DETERMINISTIC HOT-PATH
//
// API reduzida e determinística. Removemos jitter polimórfico não-
// determinístico, FP e RDRAND. Mantemos apenas operações escalares, GPRs
// e caminhos branchless no hot path.
// ============================================================================
#pragma once

#include "hvcore_types.h"
#include "core/timing_comp_types.h"
#include "hv_hot_path.h"

// ============================================================================
// Timing Compensator API — hot path
// ============================================================================
VOID   HvTimingCompInit(PVCPU vcpu);
VOID   HvTimingCompOnEntry(PVCPU vcpu);
VOID   HvTimingCompOnExit(PVCPU vcpu);
UINT64 HvTimingCompGuestTsc(PVCPU vcpu);
VOID   HvTimingCompOnGuestWriteTsc(PVCPU vcpu, UINT64 guestValue);

// Recalibração adaptativa — chamada a cada TSC_CALIB_WINDOW amostras.
BOOLEAN HvTimingCompRecalibrate(PVCPU vcpu);

// Jitter determinístico: quando ativado, adiciona um offset FIXO e pequeno
// (<= HV_HOT_PATH_MAX_JITTER ciclos). NÃO é Gaussian/não-determinístico.
VOID   HvTimingCompEnableDeterministicJitter(PVCPU vcpu, UINT64 fixedCycles);
VOID   HvTimingCompDisableDeterministicJitter(PVCPU vcpu);
UINT64 HvTimingCompGetDeterministicJitter(PVCPU vcpu);

// ============================================================================
// Timing Compensator API — cold path / telemetria
// ============================================================================
UINT64 HvTimingCompGetAvgExitCycles(PVCPU vcpu);
UINT64 HvTimingCompGetTotalVmExitCycles(PVCPU vcpu);
UINT64 HvTimingCompGetMaxDrift(PVCPU vcpu);
UINT64 HvTimingCompGetDriftCorrections(PVCPU vcpu);
UINT64 HvTimingCompGetLongTermAvg(PVCPU vcpu);

// ============================================================================
// TPM-specific timing (cold path)
// ============================================================================
VOID   HvTimingCompTpmOnEntry(PVCPU vcpu);
VOID   HvTimingCompTpmOnExit(PVCPU vcpu);
VOID   HvTimingCompRecordTpmCmdCost(PVCPU vcpu, UINT64 cycles);
UINT64 HvTimingCompGetTpmAvgCycles(PVCPU vcpu);
UINT64 HvTimingCompGetTpmMaxCycles(PVCPU vcpu);
UINT64 HvTimingCompGetTpmTotalCycles(PVCPU vcpu);

// ============================================================================
// Nested Virtualization timing (cold path)
// ============================================================================
VOID   HvTimingCompNestedOnEntry(PVCPU vcpu);
VOID   HvTimingCompNestedOnExit(PVCPU vcpu);
VOID   HvTimingCompRecordNestedEntryCost(PVCPU vcpu, UINT64 cycles);
VOID   HvTimingCompRecordNestedExitCost(PVCPU vcpu, UINT64 cycles);
UINT64 HvTimingCompGetNestedAvgEntryCycles(PVCPU vcpu);
UINT64 HvTimingCompGetNestedAvgExitCycles(PVCPU vcpu);
UINT64 HvTimingCompGetNestedTotalCycles(PVCPU vcpu);

// ============================================================================
// Guest TSC com jitter determinístico (usado por vmm_transparency.c)
// ============================================================================
UINT64 HvTimingCompGuestTscWithJitter(PVCPU vcpu);
