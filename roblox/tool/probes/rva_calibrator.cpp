// rva_calibrator.cpp — ver rva_calibrator.h.
#include "rva_calibrator.h"
#include "pfunc_resolver.h"
#include "hde64.h"
#include <tlhelp32.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// AOB de campo de luaD_throw (mesma dos docs; conteúdo, não endereço)
static const unsigned char AOB_THROW[16] = {
    0x48, 0x83, 0xEC, 0x58, 0x44, 0x8B, 0xC2, 0x48, 0x8B, 0xD1, 0x48, 0x8D, 0x4C, 0x24, 0x20, 0xE8
};
// variante flexível: sub rsp,imm8 ; mov r8d,edx ; mov rdx,rcx  (o 4º byte é imediato do frame)
static const unsigned char PAT_THROW[8]  = {0x48, 0x83, 0xEC, 0x00, 0x44, 0x8B, 0xC2, 0x48};

static int rc_modrange(DWORD pid, const char* name, unsigned long long* lo, unsigned long long* hi) {
    HANDLE ms = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
    if (ms == INVALID_HANDLE_VALUE) return 0;
    MODULEENTRY32 me; memset(&me, 0, sizeof(me)); me.dwSize = sizeof(me);
    int found = 0;
    if (Module32First(ms, &me)) do {
        if (!_stricmp(me.szModule, name)) {
            *lo = (unsigned long long)(ULONG_PTR)me.modBaseAddr;
            *hi = *lo + me.modBaseSize; found = 1; break;
        }
    } while (Module32Next(ms, &me));
    CloseHandle(ms);
    return found;
}

static int rc_rpm(HANDLE hp, unsigned long long va, void* b, size_t n) {
    SIZE_T g = 0;
    return ReadProcessMemory(hp, (void*)(ULONG_PTR)va, b, n, &g) && g == n;
}

static int rc_text(HANDLE hp, unsigned long long base, unsigned long long* rva, unsigned long long* size) {
    unsigned char dos[0x40];
    if (!rc_rpm(hp, base, dos, sizeof(dos)) || dos[0] != 'M' || dos[1] != 'Z') return 0;
    unsigned int e = 0; memcpy(&e, dos + 0x3C, 4);
    unsigned char nt[0x18 + 0xF0];
    if (!rc_rpm(hp, base + e, nt, sizeof(nt)) || nt[0] != 'P' || nt[1] != 'E') return 0;
    unsigned short nsec = 0, optsz = 0;
    memcpy(&nsec, nt + 6, 2); memcpy(&optsz, nt + 0x14, 2);
    for (unsigned i = 0; i < nsec && i < 96; i++) {
        unsigned char sh[40];
        if (!rc_rpm(hp, base + e + 0x18 + optsz + (unsigned long long)i * 40, sh, 40)) break;
        if (!memcmp(sh, ".text", 5)) {
            unsigned int vsz = 0, va = 0;
            memcpy(&vsz, sh + 8, 4); memcpy(&va, sh + 12, 4);
            *rva = va; *size = vsz;
            return vsz > 0x1000;
        }
    }
    return 0;
}

// ---- assinaturas ---------------------------------------------------------
static int aob_exact(const unsigned char* hay, size_t n, const unsigned char* pat, size_t m,
                     unsigned long long text_rva, unsigned long long* out, int max) {
    int hits = 0;
    for (size_t i = 0; i + m <= n; i++) {
        if (hay[i] != pat[0]) continue;
        if (memcmp(hay + i, pat, m)) continue;
        if (out && hits < max) out[hits] = text_rva + i;
        hits++;
    }
    return hits;
}

// pattern com máscara: 0xFF = casa, 0x00 = qualquer
static int aob_mask(const unsigned char* hay, size_t n, const unsigned char* pat,
                    const unsigned char* mask, size_t m,
                    unsigned long long text_rva, unsigned long long* out, int max) {
    int hits = 0;
    for (size_t i = 0; i + m <= n; i++) {
        if (hay[i] != pat[0]) continue;
        size_t k = 1;
        for (; k < m; k++) {
            if (mask[k] && hay[i + k] != pat[k]) break;
        }
        if (k != m) continue;
        if (out && hits < max) out[hits] = text_rva + i;
        hits++;
    }
    return hits;
}

// `lea rdx,[rip+disp32]` (48 8D 15) que TERMINA nos 16 bytes antes do call
static unsigned long long rc_lea_before(const unsigned char* t, unsigned long long tlen,
                                        unsigned long long call_off) {
    unsigned long long lo = call_off > 0x30 ? call_off - 0x30 : 0;
    unsigned long long best = 0;
    for (unsigned long long i = lo; i + 7 <= call_off; i++) {
        if (t[i] != 0x48 || t[i + 1] != 0x8D || t[i + 2] != 0x15) continue;
        if (i + 7 > call_off) continue;
        int d = 0; memcpy(&d, t + i + 3, 4);
        best = i + 7 + (long long)d;          // RVA alvo do lea
    }
    return best;
}

typedef struct { unsigned long long target, site; } RcSite;
static int cmp_site(const void* a, const void* b) {
    const RcSite* x = (const RcSite*)a; const RcSite* y = (const RcSite*)b;
    if (x->target != y->target) return x->target < y->target ? -1 : 1;
    return x->site < y->site ? -1 : (x->site > y->site);
}

int rva_calibrate(DWORD pid, const char* module, RvaCalReport* out) {
    memset(out, 0, sizeof(*out));
    out->delta_rawrun_throw = -1;
    unsigned long long t0 = GetTickCount64();
    unsigned long long base = 0, bend = 0;
    if (!rc_modrange(pid, module, &base, &bend)) {
        snprintf(out->error, sizeof(out->error), "ERROR_RVA_CALIBRATION");
        snprintf(out->verdict, sizeof(out->verdict), "modulo %s nao enumerado", module);
        out->ms = GetTickCount64() - t0; return 0;
    }
    out->base = base;
    HANDLE hp = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, pid);
    if (!hp) {
        snprintf(out->error, sizeof(out->error), "ERROR_RVA_CALIBRATION");
        snprintf(out->verdict, sizeof(out->verdict), "OpenProcess err=%lu", GetLastError());
        out->ms = GetTickCount64() - t0; return 0;
    }
    if (!rc_text(hp, base, &out->text_rva, &out->text_size)) {
        snprintf(out->error, sizeof(out->error), "ERROR_RVA_CALIBRATION");
        snprintf(out->verdict, sizeof(out->verdict), "secao .text nao localizada no PE vivo");
        CloseHandle(hp); out->ms = GetTickCount64() - t0; return 0;
    }
    size_t tlen = (size_t)out->text_size;
    unsigned char* t = (unsigned char*)calloc(tlen + 0x100, 1);
    if (!t) {
        snprintf(out->error, sizeof(out->error), "ERROR_RVA_CALIBRATION");
        snprintf(out->verdict, sizeof(out->verdict), "malloc %llu B falhou", (unsigned long long)tlen);
        CloseHandle(hp); out->ms = GetTickCount64() - t0; return 0;
    }
    // leitura página a página: a .text tem páginas não legíveis e um RPM grande falha (medido)
    for (unsigned long long o = 0; o < out->text_size; o += 0x1000) {
        size_t want = (size_t)((out->text_size - o) < 0x1000 ? (out->text_size - o) : 0x1000);
        SIZE_T g = 0;
        if (ReadProcessMemory(hp, (void*)(ULONG_PTR)(base + out->text_rva + o), t + o, want, &g) && g)
            out->scanned += g;
    }

    // ---------- âncora 1/2: luaD_throw por conteúdo ----------
    unsigned long long throw_hits[8] = {0};
    int nh = aob_exact(t, tlen, AOB_THROW, sizeof(AOB_THROW), out->text_rva, throw_hits, 8);
    RcAnchor* a_th = &out->anchor[out->n_anchor++];
    a_th->name = "luaD_throw";
    a_th->hits = nh; a_th->method = 1;
    if (nh == 1) { a_th->rva = throw_hits[0]; a_th->validated = 1;
        snprintf(a_th->note, sizeof(a_th->note), "AOB exata de 16 B, ocorrencia unica"); }
    else {
        unsigned char mask[8]; memset(mask, 0xFF, sizeof(mask)); mask[3] = 0;
        int np = aob_mask(t, tlen, PAT_THROW, mask, sizeof(PAT_THROW), out->text_rva, throw_hits, 8);
        a_th->method = 2; a_th->hits = np;
        if (np >= 1) { a_th->rva = throw_hits[0]; a_th->validated = (np == 1);
            snprintf(a_th->note, sizeof(a_th->note), "AOB exata=%d; pattern flexivel (48 83 EC ?? 44 8B C2 48 8B D1)=%d", nh, np); }
        else snprintf(a_th->note, sizeof(a_th->note), "AOB exata=%d, pattern=%d (nao encontrado)", nh, np);
    }
    if (a_th->validated) out->throw_rva = a_th->rva;

    // ---------- âncora 3: luaD_rawrunprotected pelo grafo de chamadas ----------
    // passa 1: todo E8 cujo rel32 cai dentro da .text
    size_t maxsites = tlen / 16 + 1024;
    RcSite* sites = (RcSite*)malloc(maxsites * sizeof(RcSite));
    int ns = 0;
    if (!sites) {
        free(t); CloseHandle(hp);
        snprintf(out->error, sizeof(out->error), "ERROR_RVA_CALIBRATION");
        snprintf(out->verdict, sizeof(out->verdict), "malloc de call sites falhou");
        out->ms = GetTickCount64() - t0; return 0;
    }
    for (size_t i = 0; i + 5 <= tlen; i++) {
        if (t[i] != 0xE8) continue;
        out->e8_sites++;
        int d = 0; memcpy(&d, t + i + 1, 4);
        long long tgt = (long long)out->text_rva + (long long)i + 5 + d;
        if (tgt < (long long)out->text_rva || tgt >= (long long)(out->text_rva + out->text_size)) continue;
        if (ns < (int)maxsites) { sites[ns].target = (unsigned long long)tgt; sites[ns].site = out->text_rva + i; ns++; }
    }
    qsort(sites, (size_t)ns, sizeof(RcSite), cmp_site);

    // passa 2: para cada alvo distinto, quantos call sites têm um `lea rdx,[rip+Pfunc]` antes
    int best_score = 0, second_score = 0;
    unsigned long long best_tgt = 0, second_tgt = 0;
    int best_indegree = 0;
    int distinct = 0;
    // Enumera TODOS os alvos (in-degree>=3) cujo 3o argumento e' Pfunc constante e classifica cada
    // Pfunc. f_call e' identificado pela ESTRUTURA (CallS), nao por ser o alvo mais chamado — o
    // alvo mais chamado da .text e' um utilitario qualquer (medido: 124 sites em 0x5F8E3D0, que
    // nao tem nada a ver com Luau).
    unsigned long long seen[2048]; int n_seen = 0;
    unsigned long long strong_rva = 0, weak_rva = 0;
    int n_strong = 0, n_weak = 0, n_targets_lea = 0;
    unsigned long long strong_tgt = 0, weak_tgt = 0;
    for (int i = 0; i < ns; ) {
        unsigned long long tgt = sites[i].target;
        int j = i, lea_sites = 0;
        unsigned long long found[RC_MAX_PFUNC]; int nf = 0;
        for (; j < ns && sites[j].target == tgt; j++) {
            unsigned long long co = sites[j].site - out->text_rva;
            unsigned long long pf = rc_lea_before(t, tlen, co);
            if (!pf || pf < out->text_rva || pf >= out->text_rva + out->text_size) continue;
            lea_sites++;
            int dup = 0;
            for (int k = 0; k < nf; k++) if (found[k] == pf) dup = 1;
            if (!dup && nf < RC_MAX_PFUNC) found[nf++] = pf;
        }
        int count = j - i;
        if (count >= 3) distinct++;
        if (lea_sites > best_score) { second_score = best_score; second_tgt = best_tgt; best_score = lea_sites; best_tgt = tgt; best_indegree = count; }
        else if (lea_sites > second_score) { second_score = lea_sites; second_tgt = tgt; }
        if (count >= 3 && lea_sites >= 1) {
            n_targets_lea++;
            for (int k = 0; k < nf; k++) {
                unsigned long long pf = found[k];
                int dup = 0;
                for (int q = 0; q < n_seen; q++) if (seen[q] == pf) dup = 1;
                if (dup) continue;
                if (n_seen < 2048) seen[n_seen++] = pf;
                unsigned char b[32] = {0};
                if (!rc_rpm(hp, base + pf, b, sizeof(b))) continue;
                PrEntry e; memset(&e, 0, sizeof(e));
                pr_classify_bytes(b, sizeof(b), &e);
                // CallS: [rdx] e' ponteiro (qword) e NAO dword. dword em [rdx] e' closepaux/status
                // (medido no P1.7: 7 nos passam o mesmo Pfunc que le [rdx] dword).
                if (!e.reads_qword_at_0 || e.reads_dword_at_0) continue;
                if (out->n_pfunc < RC_MAX_PFUNC) {
                    RcPfunc* p = &out->pfunc[out->n_pfunc++];
                    p->rva = pf; p->q0 = e.reads_qword_at_0; p->d0 = e.reads_dword_at_0;
                    p->q8 = e.reads_qword_at_8; p->d8 = e.reads_dword_at_8;
                    p->tail_jmp = e.tail_jmp; p->score = e.score; p->verdict = e.verdict;
                }
                int strong_p = (e.reads_dword_at_8 || e.reads_qword_at_8);
                printf("MEASURE rva: pfunc 0x%llX alvo=0x%llX (in-degree=%d) q0=%d d0=%d q8=%d d8=%d jmp=%d score=%d %s\n",
                       pf, tgt, count, e.reads_qword_at_0, e.reads_dword_at_0, e.reads_qword_at_8,
                       e.reads_dword_at_8, e.tail_jmp, e.score, strong_p ? "STRONG(CallS)" : "weak([rdx] ponteiro)");
                if (strong_p) { n_strong++; strong_rva = pf; strong_tgt = tgt; }
                else { n_weak++; weak_rva = pf; weak_tgt = tgt; }
            }
        }
        i = j;
    }
    out->call_targets = distinct;
    out->rawrun_lea_sites = best_score;
    out->rawrun_candidates = n_targets_lea;
    out->f_call_candidates = n_strong;

    RcAnchor* a_rr = &out->anchor[out->n_anchor++];
    a_rr->name = "luaD_rawrunprotected"; a_rr->method = 3;
    a_rr->hits = best_score; a_rr->rva = strong_tgt ? strong_tgt : best_tgt;
    a_rr->validated = (a_rr->rva != 0) && (n_strong == 1);
    snprintf(a_rr->note, sizeof(a_rr->note),
             "alvos>=3 calls=%d; alvos com Pfunc constante=%d; Pfuncs CallS=%d; escolhido por CallS=0x%llX (in-degree do alvo mais chamado=%d em 0x%llX)",
             distinct, n_targets_lea, n_strong, strong_tgt, best_indegree, best_tgt);
    if (a_rr->validated) out->rawrun_rva = a_rr->rva;

    RcAnchor* a_fc = &out->anchor[out->n_anchor++];
    a_fc->name = "f_call"; a_fc->method = 3;
    a_fc->hits = n_strong;
    a_fc->rva = strong_rva;
    a_fc->validated = (n_strong == 1 && strong_rva != 0);
    out->ambiguous = (n_strong > 1) ? 1 : 0;
    if (n_strong == 0 && n_weak == 1) {
        snprintf(a_fc->note, sizeof(a_fc->note),
                 "nenhum Pfunc com [rdx+8]; 1 fraco 0x%llX (le so [rdx] ponteiro, decoy/versao diferente) - nao aceito",
                 weak_rva);
    } else if (n_strong == 1) {
        snprintf(a_fc->note, sizeof(a_fc->note),
                 "Pfunc unico com CallS (ponteiro em [rdx] e inteiro em [rdx+8]): 0x%llX; alvo 0x%llX", strong_rva, strong_tgt);
    } else {
        snprintf(a_fc->note, sizeof(a_fc->note), "candidatos CallS=%d (ambiguo=%d)", n_strong, out->ambiguous);
    }
    if (a_fc->validated) out->f_call_rva = strong_rva;

    if (out->rawrun_rva && out->throw_rva) {
        out->delta_rawrun_throw = (long long)out->rawrun_rva - (long long)out->throw_rva;
        out->delta_matches_reference = (out->delta_rawrun_throw == -0x30) ? 1 : 0;
    }

    int ok = (out->rawrun_rva != 0) && (out->f_call_rva != 0);
    if (!ok) snprintf(out->error, sizeof(out->error), "ERROR_RVA_CALIBRATION");
    snprintf(out->verdict, sizeof(out->verdict),
             "%s rawrun=0x%llX throw=0x%llX f_call=0x%llX delta(rawrun-throw)=%lld (referencia 0.747=-48, match=%d) "
             "pfuncs=%d cand=%d amb=%d",
             ok ? "CALIBRATED" : "FAILED", out->rawrun_rva, out->throw_rva, out->f_call_rva,
             out->delta_rawrun_throw, out->delta_matches_reference, out->n_pfunc,
             out->f_call_candidates, out->ambiguous);
    free(sites); free(t); CloseHandle(hp);
    out->ms = GetTickCount64() - t0;
    printf("MEASURE rva: %s %llu ms .text=0x%llX+0x%llX lido=%llu B\n",
           ok ? "CALIBRATED" : "FAILED", out->ms, out->text_rva, out->text_size, out->scanned);
    for (int i = 0; i < out->n_anchor; i++)
        printf("MEASURE rva: anchor %s rva=0x%llX metodo=%d hits=%d validado=%d (%s)\n",
               out->anchor[i].name, out->anchor[i].rva, out->anchor[i].method,
               out->anchor[i].hits, out->anchor[i].validated, out->anchor[i].note);
    return ok;
}