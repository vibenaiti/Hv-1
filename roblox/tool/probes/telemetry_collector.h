// telemetry_collector.h — reúne as métricas do pipeline num lugar só.
//
// Nada aqui é estimado: cada campo vem de um estágio que mediu (GetTickCount64) ou de um contador
// que a própria execução incrementou. Campo sem medida fica 0/"" e o JSON mostra isso.
#pragma once
#include <windows.h>

struct TcInput {
    // performance (ms)
    unsigned long long cal_ms, gt_ms, abi_ms, exec_ms, total_ms;
    // confiabilidade (contadores)
    int abi_iterations, abi_probes, cal_failures, gt_failures, exec_aborted, dm_polls;
    // diagnóstico
    unsigned long long needle_hits, valid_tstrings;
    const char* diagnosis;
    // cache
    int rva_cache_used, gt_cache_used;
    const char* snippet_digest;
};

struct Telemetry {
    unsigned long long calibration_ms, gt_reconstruction_ms, abi_derivation_ms, lua_execution_ms, total_ms;
    int abi_iterations, abi_probes, calibration_failures, gt_failures, exec_aborted, dm_polls;
    unsigned long long needle_hits, valid_tstrings;
    char diagnosis[24];
    int rva_cache_used, gt_cache_used;
    char snippet_digest[80];
    unsigned long long latency_sum_ms;      // soma das etapas medidas (para comparar com o total)
    char note[192];
};

void tc_fill(Telemetry* t, const TcInput* in);