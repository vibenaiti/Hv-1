// telemetry_collector.cpp — ver telemetry_collector.h.
#include "telemetry_collector.h"
#include <stdio.h>
#include <string.h>

void tc_fill(Telemetry* t, const TcInput* in) {
    memset(t, 0, sizeof(*t));
    t->calibration_ms = in->cal_ms;
    t->gt_reconstruction_ms = in->gt_ms;
    t->abi_derivation_ms = in->abi_ms;
    t->lua_execution_ms = in->exec_ms;
    t->total_ms = in->total_ms;
    t->abi_iterations = in->abi_iterations;
    t->abi_probes = in->abi_probes;
    t->calibration_failures = in->cal_failures;
    t->gt_failures = in->gt_failures;
    t->exec_aborted = in->exec_aborted;
    t->dm_polls = in->dm_polls;
    t->needle_hits = in->needle_hits;
    t->valid_tstrings = in->valid_tstrings;
    snprintf(t->diagnosis, sizeof(t->diagnosis), "%s", in->diagnosis ? in->diagnosis : "");
    t->rva_cache_used = in->rva_cache_used;
    t->gt_cache_used = in->gt_cache_used;
    snprintf(t->snippet_digest, sizeof(t->snippet_digest), "%s", in->snippet_digest ? in->snippet_digest : "");
    t->latency_sum_ms = t->calibration_ms + t->gt_reconstruction_ms + t->abi_derivation_ms + t->lua_execution_ms;
    snprintf(t->note, sizeof(t->note),
             "soma das etapas=%llu ms; total=%llu ms; delta=%lld ms (abrir/fechar processo, engine e JSON)",
             t->latency_sum_ms, t->total_ms, (long long)t->total_ms - (long long)t->latency_sum_ms);
    printf("MEASURE tc: cal=%llu gt=%llu abi=%llu exec=%llu soma=%llu total=%llu ms | it=%d probes=%d "
           "falhas(cal=%d gt=%d) abort=%d polls=%d | needle=%llu tstrings=%d diag=%s cache(rva=%d gt=%d)\n",
           t->calibration_ms, t->gt_reconstruction_ms, t->abi_derivation_ms, t->lua_execution_ms,
           t->latency_sum_ms, t->total_ms, t->abi_iterations, t->abi_probes, t->calibration_failures,
           t->gt_failures, t->exec_aborted, t->dm_polls, t->needle_hits, (int)t->valid_tstrings,
           t->diagnosis[0] ? t->diagnosis : "-", t->rva_cache_used, t->gt_cache_used);
}