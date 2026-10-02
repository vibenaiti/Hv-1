// ============================================================================
// timing_comp.c — P5d: Timing Compensator Implementation
// PHASE: DETERMINISTIC HOT-PATH
//
// Hot path (HvTimingCompOnEntry, OnExit, GuestTsc):
//   - escalar puro (GPRs), sem SSE/AVX/FP
//   - branchless onde possível
//   - cache-line aligned state
//   - tempo previsível: sem RDRAND, sem Box-Muller, sem sqrt/log/cos
//
// Cold path (recalibração, TPM, nested, telemetria):
//   - __declspec(noinline)
//   - não roda no caminho crítico de cada VM-exit
// ============================================================================
#include <ntddk.h>
#include <intrin.h>
#include "hvcore.h"
#include "timing_comp.h"
#include "hv_vmx.h"

// -----------------------------------------------------------------------------
// Constantes internas
// -----------------------------------------------------------------------------
#define TSC_SMOOTHING_ALPHA_NUM  3
#define TSC_SMOOTHING_ALPHA_DEN  256
#define TSC_DRIFT_THRESHOLD      100000

// Jitter determinístico: máscara de aplicação espaçada (1 a cada N amostras).
// Isso mantém o hot path rápido e introduz variação mínima, controlada.
#define HV_DET_JITTER_PERIOD     16

// -----------------------------------------------------------------------------
// Helpers frios — forçamos noinline para não poluir o hot path
// -----------------------------------------------------------------------------
HV_NO_INLINE static UINT64 HvTimingCompU64Div(UINT64 n, UINT64 d)
{
    return d ? (n / d) : 0;
}

HV_NO_INLINE static UINT64 HvTimingCompClampOffset(INT64 v)
{
    if (v < TSC_MIN_OFFSET) return (UINT64)TSC_MIN_OFFSET;
    if (v > TSC_MAX_OFFSET) return (UINT64)TSC_MAX_OFFSET;
    return (UINT64)v;
}

// -----------------------------------------------------------------------------
// Inicialização (cold path)
// -----------------------------------------------------------------------------
VOID HvTimingCompInit(PVCPU vcpu)
{
    PTIMING_COMPENSATOR tc = &vcpu->TimingComp;

    // Limpa estrutura inteira de forma atômica em relação a leitores.
    RtlZeroMemory(tc, sizeof(*tc));

    tc->TscOffset       = 0;
    tc->LastGuestTsc    = 0;
    tc->MinExitCycles   = (UINT64)-1;
    tc->MaxExitCycles   = 0;
    tc->TpmMinCycles    = (UINT64)-1;
    tc->NestedMinCycles = (UINT64)-1;
    tc->NestedMinEntryCycles  = (UINT64)-1;
    tc->NestedMinExitCycles   = (UINT64)-1;
    tc->DetJitterMask   = 0;           // desabilitado por padrão

    HvVmWrite(VMCS_CTRL_TSC_OFFSET, 0);
}

// -----------------------------------------------------------------------------
// Hot path: entrada do dispatcher
// Apenas armazena TSC de entrada. Mantido como função separada para permitir
// pragma local e profiling; o compilador não deve inline em callers grandes.
// -----------------------------------------------------------------------------
HV_HOT_PATH_PRAGMA_BEGIN
HV_NO_INLINE VOID HvTimingCompOnEntry(PVCPU vcpu)
{
    PTIMING_COMPENSATOR tc = &vcpu->TimingComp;
    tc->HostTscAtEntry = __rdtsc();
}
HV_HOT_PATH_PRAGMA_END

// -----------------------------------------------------------------------------
// Hot path: saída do dispatcher
// Acumula custo e dispara recalibração a cada janela.
// -----------------------------------------------------------------------------
HV_HOT_PATH_PRAGMA_BEGIN
HV_NO_INLINE VOID HvTimingCompOnExit(PVCPU vcpu)
{
    PTIMING_COMPENSATOR tc = &vcpu->TimingComp;

    UINT64 now  = __rdtsc();
    UINT64 cost = now - tc->HostTscAtEntry;

    tc->LastExitCycles = cost;
    tc->VmExitCyclesTotal += cost;
    tc->VmExitCount++;
    tc->ExitTscAccum += cost;

    // min/max branchless (a função é pequena; o custo é dominado pelo __rdtsc).
    UINT64 maskMin = HV_BRANCHLESS_MASK(cost < tc->MinExitCycles);
    tc->MinExitCycles = HV_SELECT(maskMin, cost, tc->MinExitCycles);

    UINT64 maskMax = HV_BRANCHLESS_MASK(cost > tc->MaxExitCycles);
    tc->MaxExitCycles = HV_SELECT(maskMax, cost, tc->MaxExitCycles);

    ULONG newCount = tc->ExitTscCount + 1;
    tc->ExitTscCount = newCount;
    if (newCount >= TSC_CALIB_WINDOW) {
        HvTimingCompRecalibrate(vcpu);
    }
}
HV_HOT_PATH_PRAGMA_END

// -----------------------------------------------------------------------------
// Hot path: TSC do guest
// Retorna TSC host + offset, garantindo monotonicidade via máscara.
// Sem FP, sem RDRAND, sem chamadas externas.
// -----------------------------------------------------------------------------
HV_HOT_PATH_PRAGMA_BEGIN
HV_NO_INLINE UINT64 HvTimingCompGuestTsc(PVCPU vcpu)
{
    PTIMING_COMPENSATOR tc = &vcpu->TimingComp;

    INT64  raw   = (INT64)__rdtsc() + tc->TscOffset;
    UINT64 cand  = (UINT64)raw;
    UINT64 last  = tc->LastGuestTsc;

    // Monotonicidade branchless: se cand < last, usa last.
    UINT64 mask = HV_BRANCHLESS_MASK(cand < last);
    UINT64 tsc  = HV_SELECT(mask, last, cand);

    tc->LastGuestTsc = tsc;
    return tsc;
}
HV_HOT_PATH_PRAGMA_END

// -----------------------------------------------------------------------------
// Hot path: TSC do guest com jitter determinístico
// Usado por vmm_transparency.c. O jitter é um offset FIXO, pequeno,
// aplicado esparsamente (1x a cada HV_DET_JITTER_PERIOD amostras).
// -----------------------------------------------------------------------------
HV_HOT_PATH_PRAGMA_BEGIN
HV_NO_INLINE UINT64 HvTimingCompGuestTscWithJitter(PVCPU vcpu)
{
    PTIMING_COMPENSATOR tc = &vcpu->TimingComp;

    UINT64 tsc = HvTimingCompGuestTsc(vcpu);

    // Aplica jitter apenas se habilitado (DetJitterMask == ~0ULL).
    // O contador é incrementado independentemente para evitar branches.
    tc->DetJitterCounter++;
    UINT64 applyMask = tc->DetJitterMask &
                       HV_BRANCHLESS_MASK((tc->DetJitterCounter & (HV_DET_JITTER_PERIOD - 1)) == 0);

    return tsc + (tc->DetJitterCycles & applyMask);
}
HV_HOT_PATH_PRAGMA_END

// -----------------------------------------------------------------------------
// Controle de jitter determinístico (cold path)
// -----------------------------------------------------------------------------
VOID HvTimingCompEnableDeterministicJitter(PVCPU vcpu, UINT64 fixedCycles)
{
    PTIMING_COMPENSATOR tc = &vcpu->TimingComp;
    tc->DetJitterCycles = HV_CLAMP_U64(fixedCycles, 0, HV_HOT_PATH_MAX_JITTER);
    tc->DetJitterMask   = (UINT64)-1;
    tc->DetJitterCounter = 0;
}

VOID HvTimingCompDisableDeterministicJitter(PVCPU vcpu)
{
    PTIMING_COMPENSATOR tc = &vcpu->TimingComp;
    tc->DetJitterMask   = 0;
    tc->DetJitterCycles = 0;
}

UINT64 HvTimingCompGetDeterministicJitter(PVCPU vcpu)
{
    PTIMING_COMPENSATOR tc = &vcpu->TimingComp;
    return tc->DetJitterCycles & tc->DetJitterMask;
}

// -----------------------------------------------------------------------------
// Guest escreveu MSR_IA32_TSC (cold path, mas pode ser chamado no VM-exit)
// -----------------------------------------------------------------------------
VOID HvTimingCompOnGuestWriteTsc(PVCPU vcpu, UINT64 guestValue)
{
    PTIMING_COMPENSATOR tc = &vcpu->TimingComp;
    UINT64 hostNow = __rdtsc();

    INT64 newOffset = (INT64)guestValue - (INT64)hostNow;
    tc->TscOffset   = (INT64)HvTimingCompClampOffset(newOffset);
    tc->LastGuestTsc = guestValue;

    HvVmWrite(VMCS_CTRL_TSC_OFFSET, (UINT64)tc->TscOffset);
}

// -----------------------------------------------------------------------------
// Recalibração adaptativa (cold path)
// Ajusta o offset do TSC para mascarar o overhead médio de VM-exit.
// -----------------------------------------------------------------------------
BOOLEAN HvTimingCompRecalibrate(PVCPU vcpu)
{
    PTIMING_COMPENSATOR tc = &vcpu->TimingComp;

    ULONG count = tc->ExitTscCount;
    if (count == 0) return FALSE;

    UINT64 avg = tc->ExitTscAccum / count;

    // EMA de longo prazo.
    if (tc->EmaCount == 0) {
        tc->EmaOffset = avg;
    } else {
        UINT64 ema = ((UINT64)TSC_SMOOTHING_ALPHA_NUM * avg +
                      (UINT64)(TSC_SMOOTHING_ALPHA_DEN - TSC_SMOOTHING_ALPHA_NUM) * tc->EmaOffset)
                     / TSC_SMOOTHING_ALPHA_DEN;
        tc->EmaOffset = ema;
    }
    tc->EmaCount++;

    // Target: offset = -(avg + estimativa_hw). O guest vê TSC = host_tsc + offset.
    INT64 target = -(INT64)(avg + TSC_HW_LATENCY_ESTIMATE);

    INT64 delta = target - tc->TscOffset;
    if (delta > TSC_OFFSET_MAX_STEP)  delta = TSC_OFFSET_MAX_STEP;
    if (delta < -TSC_OFFSET_MAX_STEP) delta = -TSC_OFFSET_MAX_STEP;

    tc->TscOffset += delta;
    tc->TscOffset  = (INT64)HvTimingCompClampOffset(tc->TscOffset);

    HvVmWrite(VMCS_CTRL_TSC_OFFSET, (UINT64)tc->TscOffset);

    // Drift monitoring.
    INT64 drift = tc->TscOffset;
    if (drift < 0) drift = -drift;
    if ((UINT64)drift > tc->MaxDriftCycles) {
        tc->MaxDriftCycles = (UINT64)drift;
    }
    if ((UINT64)drift > TSC_DRIFT_THRESHOLD) {
        tc->TscOffset += -(tc->TscOffset / 4);
        tc->TscOffset  = (INT64)HvTimingCompClampOffset(tc->TscOffset);
        HvVmWrite(VMCS_CTRL_TSC_OFFSET, (UINT64)tc->TscOffset);
        tc->DriftCorrections++;
    }

    // LTV (long-term average).
    if (tc->LongTermExitAvg == 0) {
        tc->LongTermExitAvg = avg;
    } else {
        tc->LongTermExitAvg = ((UINT64)TSC_SMOOTHING_ALPHA_NUM * avg +
                               (UINT64)(TSC_SMOOTHING_ALPHA_DEN - TSC_SMOOTHING_ALPHA_NUM) *
                               tc->LongTermExitAvg) / TSC_SMOOTHING_ALPHA_DEN;
    }

    // Reseta janela.
    tc->ExitTscAccum = 0;
    tc->ExitTscCount = 0;

    return TRUE;
}

// -----------------------------------------------------------------------------
// Registro de custo customizado (cold path)
// -----------------------------------------------------------------------------
VOID HvTimingCompRecordExitCost(PVCPU vcpu, UINT64 cycles)
{
    PTIMING_COMPENSATOR tc = &vcpu->TimingComp;
    tc->ExitTscAccum += cycles;
    if (++tc->ExitTscCount >= TSC_CALIB_WINDOW) {
        HvTimingCompRecalibrate(vcpu);
    }
}

// ============================================================================
// TPM Command Layer Timing (cold path)
// ============================================================================
VOID HvTimingCompTpmOnEntry(PVCPU vcpu)
{
    PTIMING_COMPENSATOR tc = &vcpu->TimingComp;
    tc->TpmCmdTscAtEnter = __rdtsc();
}

VOID HvTimingCompTpmOnExit(PVCPU vcpu)
{
    PTIMING_COMPENSATOR tc = &vcpu->TimingComp;
    UINT64 now  = __rdtsc();
    UINT64 cost = now - tc->TpmCmdTscAtEnter;

    tc->TpmCmdCyclesAccum += cost;
    tc->TpmCmdCount++;
    tc->TpmCmdCyclesTotal += cost;
    tc->TpmCmdCountTotal++;

    if (cost < tc->TpmMinCycles) tc->TpmMinCycles = cost;
    if (cost > tc->TpmMaxCycles) tc->TpmMaxCycles = cost;

    if (tc->TpmCmdCount >= TPM_TSC_CALIB_WINDOW) {
        UINT64 avgTpm = tc->TpmCmdCyclesAccum / tc->TpmCmdCount;
        UINT64 targetJitter = avgTpm + TPM_JITTER_BUFFER_MIN;
        if (targetJitter < TPM_JITTER_BUFFER_MAX) {
            tc->JitterBufferCycles = targetJitter;
        }
        tc->TpmCmdCyclesAccum = 0;
        tc->TpmCmdCount = 0;
    }
}

VOID HvTimingCompRecordTpmCmdCost(PVCPU vcpu, UINT64 cycles)
{
    PTIMING_COMPENSATOR tc = &vcpu->TimingComp;
    tc->TpmCmdCyclesAccum += cycles;
    tc->TpmCmdCount++;
    tc->TpmCmdCyclesTotal += cycles;
    tc->TpmCmdCountTotal++;

    if (cycles < tc->TpmMinCycles) tc->TpmMinCycles = cycles;
    if (cycles > tc->TpmMaxCycles) tc->TpmMaxCycles = cycles;

    if (tc->TpmCmdCount >= TPM_TSC_CALIB_WINDOW) {
        UINT64 avgTpm = tc->TpmCmdCyclesAccum / tc->TpmCmdCount;
        UINT64 targetJitter = avgTpm + TPM_JITTER_BUFFER_MIN;
        if (targetJitter < TPM_JITTER_BUFFER_MAX) {
            tc->JitterBufferCycles = targetJitter;
        }
        tc->TpmCmdCyclesAccum = 0;
        tc->TpmCmdCount = 0;
    }
}

UINT64 HvTimingCompGetTpmAvgCycles(PVCPU vcpu)
{
    PTIMING_COMPENSATOR tc = &vcpu->TimingComp;
    return HvTimingCompU64Div(tc->TpmCmdCyclesTotal, tc->TpmCmdCountTotal);
}

UINT64 HvTimingCompGetTpmMaxCycles(PVCPU vcpu)
{
    return vcpu->TimingComp.TpmMaxCycles;
}

UINT64 HvTimingCompGetTpmTotalCycles(PVCPU vcpu)
{
    return vcpu->TimingComp.TpmCmdCyclesTotal;
}

// ============================================================================
// Nested Virtualization Timing (cold path)
// ============================================================================
VOID HvTimingCompNestedOnEntry(PVCPU vcpu)
{
    PTIMING_COMPENSATOR tc = &vcpu->TimingComp;
    UINT64 now = __rdtsc();
    tc->NestedEntryTscAtEnter = now;
    tc->NestedExitTscAtEnter  = now;
}

VOID HvTimingCompNestedOnExit(PVCPU vcpu)
{
    PTIMING_COMPENSATOR tc = &vcpu->TimingComp;
    UINT64 now  = __rdtsc();
    UINT64 cost = now - tc->NestedExitTscAtEnter;

    tc->NestedExitCyclesAccum += cost;
    tc->NestedExitCount++;
    tc->NestedExitCyclesTotal += cost;

    if (cost < tc->NestedMinExitCycles) tc->NestedMinExitCycles = cost;
    if (cost > tc->NestedMaxExitCycles) tc->NestedMaxExitCycles = cost;

    if (tc->NestedExitCount >= NESTED_TSC_CALIB_WINDOW) {
        HvTimingCompRecordNestedExitCost(vcpu, tc->NestedExitCyclesAccum / tc->NestedExitCount);
    }
}

VOID HvTimingCompRecordNestedEntryCost(PVCPU vcpu, UINT64 cycles)
{
    PTIMING_COMPENSATOR tc = &vcpu->TimingComp;
    tc->NestedEntryCyclesAccum += cycles;
    tc->NestedEntryCount++;
    tc->NestedEntryCyclesTotal += cycles;

    if (cycles < tc->NestedMinEntryCycles) tc->NestedMinEntryCycles = cycles;
    if (cycles > tc->NestedMaxEntryCycles) tc->NestedMaxEntryCycles = cycles;

    if (tc->NestedEntryCount >= NESTED_TSC_CALIB_WINDOW) {
        UINT64 avg = tc->NestedEntryCyclesAccum / tc->NestedEntryCount;
        INT64 target = -(INT64)(avg + NESTED_ENTRY_EXIT_CYCLES);
        INT64 delta  = target - tc->NestedOverheadCompensation;

        if (delta > NESTED_TSC_OFFSET_MAX_STEP)  delta = NESTED_TSC_OFFSET_MAX_STEP;
        if (delta < -NESTED_TSC_OFFSET_MAX_STEP) delta = -NESTED_TSC_OFFSET_MAX_STEP;

        tc->NestedOverheadCompensation += delta;
        tc->NestedOverheadCompensation  = (INT64)HvTimingCompClampOffset(tc->NestedOverheadCompensation);

        tc->NestedEntryCyclesAccum = 0;
        tc->NestedEntryCount = 0;
    }
}

VOID HvTimingCompRecordNestedExitCost(PVCPU vcpu, UINT64 cycles)
{
    PTIMING_COMPENSATOR tc = &vcpu->TimingComp;
    tc->NestedExitCyclesAccum += cycles;
    tc->NestedExitCount++;
    tc->NestedExitCyclesTotal += cycles;

    if (cycles < tc->NestedMinExitCycles) tc->NestedMinExitCycles = cycles;
    if (cycles > tc->NestedMaxExitCycles) tc->NestedMaxExitCycles = cycles;

    if (tc->NestedExitCount >= NESTED_TSC_CALIB_WINDOW) {
        UINT64 avg = tc->NestedExitCyclesAccum / tc->NestedExitCount;
        INT64 target = -(INT64)(avg + NESTED_ENTRY_EXIT_CYCLES);
        INT64 delta  = target - tc->NestedOverheadCompensation;

        if (delta > NESTED_TSC_OFFSET_MAX_STEP)  delta = NESTED_TSC_OFFSET_MAX_STEP;
        if (delta < -NESTED_TSC_OFFSET_MAX_STEP) delta = -NESTED_TSC_OFFSET_MAX_STEP;

        tc->NestedOverheadCompensation += delta;
        tc->NestedOverheadCompensation  = (INT64)HvTimingCompClampOffset(tc->NestedOverheadCompensation);

        tc->NestedExitCyclesAccum = 0;
        tc->NestedExitCount = 0;
    }
}

UINT64 HvTimingCompGetNestedAvgEntryCycles(PVCPU vcpu)
{
    PTIMING_COMPENSATOR tc = &vcpu->TimingComp;
    return HvTimingCompU64Div(tc->NestedEntryCyclesTotal, tc->NestedEntryCount);
}

UINT64 HvTimingCompGetNestedAvgExitCycles(PVCPU vcpu)
{
    PTIMING_COMPENSATOR tc = &vcpu->TimingComp;
    return HvTimingCompU64Div(tc->NestedExitCyclesTotal, tc->NestedExitCount);
}

UINT64 HvTimingCompGetNestedTotalCycles(PVCPU vcpu)
{
    PTIMING_COMPENSATOR tc = &vcpu->TimingComp;
    return tc->NestedEntryCyclesTotal + tc->NestedExitCyclesTotal;
}

// ============================================================================
// Telemetria (cold path)
// ============================================================================
UINT64 HvTimingCompGetAvgExitCycles(PVCPU vcpu)
{
    PTIMING_COMPENSATOR tc = &vcpu->TimingComp;
    return HvTimingCompU64Div(tc->VmExitCyclesTotal, tc->VmExitCount);
}

UINT64 HvTimingCompGetTotalVmExitCycles(PVCPU vcpu)
{
    return vcpu->TimingComp.VmExitCyclesTotal;
}

UINT64 HvTimingCompGetMaxDrift(PVCPU vcpu)
{
    return vcpu->TimingComp.MaxDriftCycles;
}

UINT64 HvTimingCompGetDriftCorrections(PVCPU vcpu)
{
    return vcpu->TimingComp.DriftCorrections;
}

UINT64 HvTimingCompGetLongTermAvg(PVCPU vcpu)
{
    return vcpu->TimingComp.LongTermExitAvg;
}
