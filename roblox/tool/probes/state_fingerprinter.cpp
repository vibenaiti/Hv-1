// state_fingerprinter.cpp — ver state_fingerprinter.h.
#include "state_fingerprinter.h"
#include <stdio.h>
#include <string.h>

static void sf_fill(SfReport* out, const CaReport* ca) {
    out->needle = ca->needle;
    out->needle_hits = ca->raw_hits;
    out->n_layout = ca->n_layout;
    out->layout_matches_total = 0;
    for (int i = 0; i < ca->n_layout && i < SF_MAX_LAYOUT; i++) {
        out->layout_counts[i] = ca->lay[i].matches;
        out->layout_matches_total += ca->lay[i].matches;
    }
    out->valid_tstrings = ca->n_anchor;
}

int sf_diagnose(DWORD pid, const char* module, const CaReport* ca, const char* needle1,
                const char* needle2, int dm_present, int gt_ok, int state_valid, SfReport* out) {
    memset(out, 0, sizeof(*out));
    unsigned long long t0 = GetTickCount64();
    out->dm_present = dm_present;
    out->gt_ok = gt_ok;
    out->state_valid = state_valid;
    out->needle2 = needle2 ? needle2 : "print";

    CaReport local; memset(&local, 0, sizeof(local));
    if (!ca) {
        ca_scan(pid, needle1 && needle1[0] ? needle1 : "typeof", &local);
        out->ca_ran = 1;
        ca = &local;
    }
    sf_fill(out, ca);

    // segunda âncora: só quando o primeiro diagnóstico depende de "existe VM?" — é o caso em que
    // uma palavra pode estar presente em literal C++/JS e enganar a leitura.
    int need_second = (!dm_present) || (dm_present && out->valid_tstrings == 0);
    if (need_second) {
        CaReport c2; memset(&c2, 0, sizeof(c2));
        ca_scan(pid, out->needle2, &c2);
        out->needle2_hits = c2.raw_hits;
        out->needle2_valid_tstrings = c2.n_anchor;
    }

    // Regras na ordem dos casos MEDIDOS, cada uma com o que fazer:
    if (gt_ok) {
        snprintf(out->diagnosis, sizeof(out->diagnosis), "OK");
        out->abort = 0;
    } else if (state_valid && out->valid_tstrings == 0) {
        // VM viva, ambiente global ainda não registrado (medido: 0.747 em bootstrapping)
        snprintf(out->diagnosis, sizeof(out->diagnosis), "VM_SEM_ANCORA");
        out->abort = 1;
    } else if (state_valid && out->valid_tstrings > 0) {
        // VM viva COM âncora; o gt não foi pedido/pedido por outro caminho -> segue
        snprintf(out->diagnosis, sizeof(out->diagnosis), "VM_COM_ANCORA");
        out->abort = 0;
    } else if (!dm_present) {
        snprintf(out->diagnosis, sizeof(out->diagnosis), "NO_VM");
        out->abort = 1;
    } else if (out->valid_tstrings == 0) {
        snprintf(out->diagnosis, sizeof(out->diagnosis), "GT_LAYOUT");
        out->abort = 1;
    } else {
        snprintf(out->diagnosis, sizeof(out->diagnosis), "RECONSTRUCTION_ERROR");
        out->abort = 1;
    }

    snprintf(out->note, sizeof(out->note),
             "needle=\"%s\" hits=%llu valid_tstrings=%d layouts=%d matches=%d | \"%s\" hits=%llu valid=%d | "
             "dm=%d gt_ok=%d state_valido=%d -> %s abort=%d (varredura=%s)",
             ca->needle ? ca->needle : "?", out->needle_hits, out->valid_tstrings, out->n_layout,
             out->layout_matches_total, out->needle2, out->needle2_hits, out->needle2_valid_tstrings,
             dm_present, gt_ok, state_valid, out->diagnosis, out->abort,
             out->ca_ran ? "propria" : "reaproveitada");
    out->ms = GetTickCount64() - t0;
    printf("MEASURE sf: %s\n", out->note);
    return out->abort ? 0 : 1;
}