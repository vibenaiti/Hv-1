// ============================================================================
// timing_comp_types.h — per-vCPU timing state (leaf type header)
// PHASE: DETERMINISTIC HOT-PATH
//
// Layout orientado a cache line:
//   - Campos do hot path (lidados a cada VM-exit) no início, alinhados.
//   - Campos frios (telemetria, jitter, TPM, nested) em linhas separadas.
//   - Padding explícito para evitar false sharing entre escritas frequentes
//     e campos de leitura constante.
// ============================================================================
#pragma once
#include <ntddk.h>
#include "hv_hot_path.h"

// -----------------------------------------------------------------------------
// Constantes do timing compensator (também em timing_comp.h)
// -----------------------------------------------------------------------------
#define TSC_CALIB_WINDOW           1024
#define TSC_HW_LATENCY_ESTIMATE    450
#define TSC_OFFSET_MAX_STEP        256
#define TSC_MIN_OFFSET             -500000
#define TSC_MAX_OFFSET             500000

#define TPM_TSC_CALIB_WINDOW       256
#define TPM_TSC_OFFSET_MAX_STEP    2000
#define TPM_JITTER_BUFFER_MIN      800
#define TPM_JITTER_BUFFER_MAX      3200

#define NESTED_TSC_CALIB_WINDOW    128
#define NESTED_TSC_OFFSET_MAX_STEP 3000
#define NESTED_ENTRY_EXIT_CYCLES   50000

// Targets de ciclos para o hot path determinístico.
// Estes são os targets do protocolo; a normalização busca garantir que
// a parcela adicionada pelo hipervisor sobre o custo de hardware do VM-exit
// fique dentro destes limites para os caminhos rápidos (CPUID/RDTSC/RDMSR TSC).
#define HV_HOT_PATH_TARGET_P50     300
#define HV_HOT_PATH_TARGET_P99     500
#define HV_HOT_PATH_MAX_JITTER     50

// -----------------------------------------------------------------------------
// Hot path state: alocado na primeira cache line do compensador.
// Escrito a cada VM-exit; lido por HvGuestTsc.
// -----------------------------------------------------------------------------
typedef struct _TIMING_COMPENSATOR {
    // ---- cache line 0: hot path (escrita/leitura frequente) ----
    INT64   TscOffset;          // offset aplicado ao TSC do guest
    UINT64  LastGuestTsc;       // último TSC entregue (monotonicidade)
    UINT64  HostTscAtEntry;     // TSC capturado na entrada do dispatcher
    UINT64  VmExitCount;        // contador de VM-exits (hot path)

    // Padding para completar a primeira cache line e isolá-la da segunda.
    UINT64  HotPathReserved[5];

    // ---- cache line 1: estatísticas de VM-exit (escrita frequente) ----
    UINT64  ExitTscAccum;
    ULONG   ExitTscCount;
    UINT64  MinExitCycles;
    UINT64  MaxExitCycles;
    UINT64  LastExitCycles;
    UINT64  VmExitCyclesTotal;
    UINT64  EmaOffset;          // média móvel exponencial do offset
    UINT64  EmaCount;

    // ---- cache line 2: jitter determinístico (raramente ativo no hot path) ----
    // NOTA: o jitter polimórfico não-determinístico foi REMOVIDO.
    // Apenas jitter determinístico e limitado é permitido.
    UINT64  DetJitterCycles;    // valor fixo de jitter aplicado (se != 0)
    UINT64  DetJitterCounter;   // contador para amostragem espaçada
    UINT64  DetJitterMask;      // máscara de habilitação (~0 = ativo)
    UINT64  JitterSeed;         // estado PRNG (xorshift) — apenas para cold path
    UINT64  LongTermExitAvg;    // média móvel de saída
    UINT64  MaxDriftCycles;
    UINT64  DriftCorrections;

    // ---- cache line 3: TPM command timing (cold path) ----
    UINT64  TpmCmdTscAtEnter;
    UINT64  TpmCmdCyclesAccum;
    UINT64  TpmCmdCount;
    UINT64  TpmCmdCyclesTotal;
    UINT64  TpmCmdCountTotal;
    UINT64  TpmMinCycles;
    UINT64  TpmMaxCycles;
    UINT64  JitterBufferCycles;

    // ---- cache line 4: nested virtualization timing (cold path) ----
    UINT64  NestedEntryCyclesTotal;
    UINT64  NestedExitCyclesTotal;
    UINT64  NestedEntryCount;
    UINT64  NestedExitCount;
    UINT64  NestedMinCycles;
    UINT64  NestedMaxCycles;
    UINT64  NestedAvgEntryCycles;
    UINT64  NestedAvgExitCycles;

    // ---- cache line 5: campos de trabalho nested (cold path) ----
    UINT64  NestedEntryTscAtEnter;
    UINT64  NestedExitTscAtEnter;
    UINT64  NestedEntryCyclesAccum;
    UINT64  NestedExitCyclesAccum;
    UINT64  NestedOverheadCompensation;
    UINT64  NestedMinEntryCycles;
    UINT64  NestedMaxEntryCycles;
    UINT64  NestedMinExitCycles;

    // ---- cache line 6: padding final para manter alinhamento ----
    UINT64  Reserved[8];
} HV_CACHE_ALIGN TIMING_COMPENSATOR, *PTIMING_COMPENSATOR;

HV_CACHE_LINE_ASSERT(TIMING_COMPENSATOR);
