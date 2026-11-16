// luau_bait.cpp — ver luau_bait.h.
#include "luau_bait.h"
#include <tlhelp32.h>
#include "abi_fault_isolator.h"
#include "tobject_mapper.h"
#include "rva_calibrator.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

static int lb9_rd(HANDLE hp, unsigned long long va, void* b, size_t n) {
    SIZE_T g = 0;
    return ReadProcessMemory(hp, (void*)(ULONG_PTR)va, b, n, &g) && g == n;
}

unsigned long long lbait_readable_text(DWORD pid, const char* module, unsigned long long* text_size) {
    unsigned long long lo = 0, hi = 0;
    {
        HANDLE ms = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
        if (ms == INVALID_HANDLE_VALUE) return 0;
        MODULEENTRY32 me; memset(&me, 0, sizeof(me)); me.dwSize = sizeof(me);
        if (Module32First(ms, &me)) do {
            if (!_stricmp(me.szModule, module)) {
                lo = (unsigned long long)(ULONG_PTR)me.modBaseAddr;
                hi = lo + me.modBaseSize; break;
            }
        } while (Module32Next(ms, &me));
        CloseHandle(ms);
    }
    if (!lo) return 0;
    HANDLE hp = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, pid);
    if (!hp) return 0;
    // .text pela tabela de seções do PE vivo
    unsigned char dos[0x40];
    unsigned long long trva = 0, tsize = 0;
    if (lb9_rd(hp, lo, dos, sizeof(dos)) && dos[0] == 'M' && dos[1] == 'Z') {
        unsigned int e = 0; memcpy(&e, dos + 0x3C, 4);
        unsigned char nt[0x18 + 0xF0];
        if (lb9_rd(hp, lo + e, nt, sizeof(nt)) && nt[0] == 'P' && nt[1] == 'E') {
            unsigned short nsec = 0, optsz = 0;
            memcpy(&nsec, nt + 6, 2); memcpy(&optsz, nt + 0x14, 2);
            for (unsigned i = 0; i < nsec && i < 96; i++) {
                unsigned char sh[40];
                if (!lb9_rd(hp, lo + e + 0x18 + optsz + (unsigned long long)i * 40, sh, 40)) break;
                if (!memcmp(sh, ".text", 5)) {
                    unsigned int vsz = 0, va = 0;
                    memcpy(&vsz, sh + 8, 4); memcpy(&va, sh + 12, 4);
                    trva = va; tsize = vsz; break;
                }
            }
        }
    }
    if (text_size) *text_size = tsize;
    if (!tsize) { CloseHandle(hp); return 0; }
    unsigned long long total = 0;
    unsigned char buf[0x1000];
    for (unsigned long long o = 0; o < tsize; o += 0x1000) {
        SIZE_T g = 0;
        size_t want = (size_t)((tsize - o) < 0x1000 ? (tsize - o) : 0x1000);
        if (ReadProcessMemory(hp, (void*)(ULONG_PTR)(lo + trva + o), buf, want, &g) && g) total += g;
    }
    CloseHandle(hp);
    return total;
}

// Chama o chunk de aquecimento pelo caminho já validado: empilha [loadstring][fonte], f_call para
// obter a função, f_call para rodar. Mesma disciplina de pilha do lua_executor (topo restaurado).
static int lb9_run_source(RcEngine* e, const char* module, unsigned long long L,
                          unsigned long long fcall_va, const char* source, double* ret_out,
                          int* ret_tt) {
    size_t slen = strlen(source);
    if (slen > 0xF00) slen = 0xF00;
    unsigned char* page = (unsigned char*)VirtualAllocEx(e->hp, NULL, 0x1000,
                                                        MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!page) return 0;
    unsigned long long pva = (unsigned long long)(ULONG_PTR)page;
    unsigned char hdr[0x18]; memset(hdr, 0, sizeof(hdr));
    hdr[0] = 5; unsigned int len = (unsigned int)slen; memcpy(hdr + 0x14, &len, 4);
    SIZE_T bw = 0;
    WriteProcessMemory(e->hp, page, hdr, 0x18, &bw);
    WriteProcessMemory(e->hp, page + 0x18, source, slen, &bw);
    unsigned char tv[16]; memset(tv, 0, sizeof(tv));
    memcpy(tv, &pva, 8); int tt = 5; memcpy(tv + 0x0C, &tt, 4);
    unsigned long long tv_src = pva + 0x400, cs = pva + 0x480;
    WriteProcessMemory(e->hp, (void*)(ULONG_PTR)tv_src, tv, 16, &bw);

    // global loadstring -> TValue de função
    unsigned long long tv_load = 0, fv = 0; int ftt = -1;
    unsigned long long gt = 0;
    lb9_rd(e->hp, L + 0x78, &gt, 8);
    if (!gt || !tobject_find_global(e->pid, module, gt, "loadstring", &tv_load, &fv, &ftt)) {
        printf("MEASURE bait: global loadstring ausente (tt=%d) - bait nao pode rodar\n", ftt);
        VirtualFreeEx(e->hp, page, 0, MEM_RELEASE);
        return 0;
    }
    unsigned char a[16], b16[16];
    lb9_rd(e->hp, tv_load, a, 16); lb9_rd(e->hp, tv_src, b16, 16);
    unsigned long long top0 = 0;
    if (!lb9_rd(e->hp, L + 0x68, &top0, 8) || !top0) { VirtualFreeEx(e->hp, page, 0, MEM_RELEASE); return 0; }
    unsigned char saved[32] = {0};
    lb9_rd(e->hp, top0, saved, 32);
    WriteProcessMemory(e->hp, (void*)(ULONG_PTR)top0, a, 16, &bw);
    WriteProcessMemory(e->hp, (void*)(ULONG_PTR)(top0 + 16), b16, 16, &bw);
    unsigned long long top = top0 + 32;
    WriteProcessMemory(e->hp, (void*)(ULONG_PTR)(L + 0x68), &top, 8, &bw);

    // passo 1: f_call(loadstring) -> (funcao, nil), igual ao lua_executor
    unsigned char csb[16]; memset(csb, 0, sizeof(csb));
    memcpy(csb, &top0, 8); int nres = 2; memcpy(csb + 8, &nres, 4);
    WriteProcessMemory(e->hp, (void*)(ULONG_PTR)cs, csb, 16, &bw);
    RcResult r; memset(&r, 0, sizeof(r));
    rcm_call(e, fcall_va, L, cs, 0, 0, &r, 2000);
    int ltt = -1;
    { unsigned char rt[16]; if (lb9_rd(e->hp, top0, rt, 16)) memcpy(&ltt, rt + 0x0C, 4); }
    int rtt = -1; double rnum = 0;
    if (r.hits && !r.faulted && ltt == 7) {
        // passo 2: f_call(funcao) -> executa o chunk
        unsigned long long top1 = top0 + 16;
        WriteProcessMemory(e->hp, (void*)(ULONG_PTR)(L + 0x68), &top1, 8, &bw);
        memset(csb, 0, sizeof(csb));
        memcpy(csb, &top0, 8); int nres2 = 1; memcpy(csb + 8, &nres2, 4);
        WriteProcessMemory(e->hp, (void*)(ULONG_PTR)cs, csb, 16, &bw);
        RcResult r2; memset(&r2, 0, sizeof(r2));
        rcm_call(e, fcall_va, L, cs, 0, 0, &r2, 3000);
        unsigned char rt[16];
        if (lb9_rd(e->hp, top0, rt, 16)) { memcpy(&rtt, rt + 0x0C, 4); memcpy(&rnum, rt, 8); }
        printf("MEASURE bait: load tt=%d | chunk chamado=%d fault=%d rax=%llu\n", ltt, r2.hits,
               r2.faulted, r2.rax);
    } else {
        printf("MEASURE bait: load devolveu tt=%d (nao e' funcao)\n", ltt);
    }
    if (ret_out) *ret_out = rnum;
    if (ret_tt) *ret_tt = rtt;
    // disciplina: devolve o topo e os slots que usamos
    WriteProcessMemory(e->hp, (void*)(ULONG_PTR)top0, saved, 32, &bw);
    WriteProcessMemory(e->hp, (void*)(ULONG_PTR)(L + 0x68), &top0, 8, &bw);
    VirtualFreeEx(e->hp, page, 0, MEM_RELEASE);
    printf("MEASURE bait: retorno tt=%d valor=%g\n", rtt, rnum);
    return (r.hits && !r.faulted && rtt == 3) ? 1 : 0;
}

int lbait_run(RcEngine* e, const char* module, unsigned long long L, unsigned long long fcall_va,
              const char* source, int mode, LbaitReport* out) {
    memset(out, 0, sizeof(*out));
    unsigned long long t0 = GetTickCount64();
    out->readable_before = lbait_readable_text(e->pid, module, &out->module_text_size);

    // escolha da calibração ANTES (só quando pedido: custa ~300 ms)
    RvaCalReport cal_b; memset(&cal_b, 0, sizeof(cal_b));
    if (mode >= 2) {
        out->calib_before_ok = rva_calibrate(e->pid, module, &cal_b);
        out->rva_before = cal_b.f_call_rva;
    }

    out->bait_called = lb9_run_source(e, module, L, fcall_va, source, &out->bait_return, &out->ret_tt);

    out->readable_after = lbait_readable_text(e->pid, module, NULL);
    if (mode >= 2) {
        RvaCalReport cal_a; memset(&cal_a, 0, sizeof(cal_a));
        out->calib_after_ok = rva_calibrate(e->pid, module, &cal_a);
        out->rva_after = cal_a.f_call_rva;
        out->stable = (out->rva_before && out->rva_before == out->rva_after) ? 1 : 0;
    } else {
        out->stable = -1;
    }
    long long delta = (long long)out->readable_after - (long long)out->readable_before;
        snprintf(out->status, sizeof(out->status),
                 "bait=%d (retorno tt=%d valor=%g) | .text legivel %llu -> %llu (%+lld B) | calibracao %s -> %s %s",
                 out->bait_called, out->ret_tt, out->bait_return, out->readable_before, out->readable_after,
                 delta, (mode >= 2 && out->calib_before_ok) ? "OK" : (mode >= 2 ? "FAIL" : "-"),
                 (mode >= 2 && out->calib_after_ok) ? "OK" : (mode >= 2 ? "FAIL" : "-"),
                 mode >= 2 ? (out->stable ? "(RVA estavel)" : "(RVA MUDOU)") : "");
        out->ms = GetTickCount64() - t0;
        printf("MEASURE bait: %s (%llu ms)\n", out->status, out->ms);
        return out->bait_called;
    }

    // ================= censo por pagina (modo PIN) =================
    //
    // Por que por pagina e com hash: "quantos bytes legiveis" nao distingue os tres desfechos que
    // importam. Um total igual pode esconder uma pagina que ficou legivel e outra que sumiu; e uma
    // pagina legivel pode ter CONTEUDO diferente (decifracao re-chaveada). O hash por pagina separa
    // exatamente esses casos, e o step de leitura NUNCA cruza pagina (RPM e' tudo-ou-nada entre paginas
    // e devolve 0 bytes sem erro — a armadilha medida do instrumento).

    static unsigned long long lb_fnv(const unsigned char* b, size_t n, unsigned long long h) {
        for (size_t i = 0; i < n; i++) { h ^= b[i]; h *= 1099511628211ULL; }
        return h;
    }

    // base + secao .text pela tabela de secoes do PE VIVO (nao do arquivo: o arquivo e' cifrado).
    static int lb_text_info(HANDLE hp, const char* module, DWORD pid,
                            unsigned long long* base, unsigned long long* trva, unsigned long long* tsize) {
        unsigned long long lo = 0;
        HANDLE ms = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
        if (ms == INVALID_HANDLE_VALUE) return 0;
        MODULEENTRY32 me; memset(&me, 0, sizeof(me)); me.dwSize = sizeof(me);
        if (Module32First(ms, &me)) do {
            if (!_stricmp(me.szModule, module)) { lo = (unsigned long long)(ULONG_PTR)me.modBaseAddr; break; }
        } while (Module32Next(ms, &me));
        CloseHandle(ms);
        if (!lo) return 0;
        unsigned char dos[0x40];
        if (!lb9_rd(hp, lo, dos, sizeof(dos)) || dos[0] != 'M' || dos[1] != 'Z') return 0;
        unsigned int e = 0; memcpy(&e, dos + 0x3C, 4);
        unsigned char nt[0x18 + 0xF0];
        if (!lb9_rd(hp, lo + e, nt, sizeof(nt)) || nt[0] != 'P' || nt[1] != 'E') return 0;
        unsigned short nsec = 0, optsz = 0;
        memcpy(&nsec, nt + 6, 2); memcpy(&optsz, nt + 0x14, 2);
        for (unsigned i = 0; i < nsec && i < 96; i++) {
            unsigned char sh[40];
            if (!lb9_rd(hp, lo + e + 0x18 + optsz + (unsigned long long)i * 40, sh, 40)) break;
            if (!memcmp(sh, ".text", 5)) {
                unsigned int vsz = 0, va = 0;
                memcpy(&vsz, sh + 8, 4); memcpy(&va, sh + 12, 4);
                *base = lo; *trva = va; *tsize = vsz;
                return (*tsize != 0) ? 1 : 0;
            }
        }
        return 0;
    }

    int lbait_pages_measure(DWORD pid, const char* module, LbaitPages* out) {
        memset(out, 0, sizeof(*out));
        unsigned long long t0 = GetTickCount64();
        HANDLE hp = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, pid);
        if (!hp) { snprintf(out->err, sizeof(out->err), "OpenProcess err=%lu", GetLastError()); return 0; }
        unsigned long long base = 0;
        if (!lb_text_info(hp, module, pid, &base, &out->text_rva, &out->text_size)) {
            snprintf(out->err, sizeof(out->err), "modulo/secao .text ausente (%s)", module);
            CloseHandle(hp); return 0;
        }
        unsigned long long np = (out->text_size + 0xFFF) / 0x1000;
        if (np > 65536) np = 65536;                       // teto: 256 MB de .text
        out->pages = (unsigned)np;
        out->present = (unsigned char*)calloc(out->pages ? out->pages : 1, 1);
        out->hash = (unsigned long long*)calloc(out->pages ? out->pages : 1, sizeof(unsigned long long));
        if (!out->present || !out->hash) {
            snprintf(out->err, sizeof(out->err), "sem memoria para o censo (%u paginas)", out->pages);
            lbait_pages_free(out); CloseHandle(hp); return 0;
        }
        unsigned char buf[0x1000];
        for (unsigned i = 0; i < out->pages; i++) {
            unsigned long long va = base + out->text_rva + (unsigned long long)i * 0x1000;
            SIZE_T g = 0;
            size_t want = 0x1000;
            unsigned long long left = out->text_size - (unsigned long long)i * 0x1000;
            if (left < want) want = (size_t)left;
            if (ReadProcessMemory(hp, (void*)(ULONG_PTR)va, buf, want, &g) && g == want) {
                out->present[i] = 1;
                out->hash[i] = lb_fnv(buf, want, 1469598103934665603ULL);
                out->bytes_read += (unsigned)g;
            }
        }
        CloseHandle(hp);
        out->ms = GetTickCount64() - t0;
        return 1;
    }

    void lbait_pages_free(LbaitPages* p) {
        if (!p) return;
        free(p->present); free(p->hash);
        p->present = NULL; p->hash = NULL;
    }

    void lbait_pages_diff(const LbaitPages* a, const LbaitPages* b, LbaitPinDelta* d) {
        memset(d, 0, sizeof(*d));
        if (!a || !b) return;
        unsigned n = a->pages < b->pages ? a->pages : b->pages;
        for (unsigned i = 0; i < n; i++) {
            int pa = a->present && a->present[i];
            int pb = b->present && b->present[i];
            if (pa && pb) { if (a->hash[i] == b->hash[i]) d->stable++; else d->changed++; }
            else if (!pa && pb) d->newly_readable++;
            else if (pa && !pb) d->lost++;
        }
    }

    unsigned long long lbait_range_hash(DWORD pid, const char* module, unsigned long long rva,
                                        size_t n, int* read_ok) {
        if (read_ok) *read_ok = 0;
        HANDLE hp = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, pid);
        if (!hp) return 0;
        unsigned long long base = 0, trva = 0, tsize = 0;
        if (!lb_text_info(hp, module, pid, &base, &trva, &tsize)) { CloseHandle(hp); return 0; }
        if (rva < trva || rva >= trva + tsize) { CloseHandle(hp); return 0; }
        unsigned long long h = 1469598103934665603ULL;
        size_t done = 0;
        unsigned char buf[0x1000];
        while (done < n) {
            unsigned long long va = base + rva + done;
            size_t step = (size_t)(0x1000 - (va & 0xFFF));
            if (step > n - done) step = n - done;
            SIZE_T g = 0;
            if (!ReadProcessMemory(hp, (void*)(ULONG_PTR)va, buf, step, &g) || g != step) break;
            h = lb_fnv(buf, step, h);
            done += step;
        }
        CloseHandle(hp);
        if (read_ok) *read_ok = (done == n) ? 1 : 0;
        return (done == n) ? h : 0;
    }

    int lbait_pin_classify(int read_before, int read_after, int same_hash) {
        if (!read_before && !read_after) return -1;       // pagina nunca legivel: nada a afirmar
        if (read_before && read_after && same_hash) return 1;   // legivel nos dois com os MESMOS bytes
        return 0;                                          // mudou, ou so ficou legivel depois
    }

    int lbait_pin_aggregate(int n_targets, const int* classes, unsigned pages_changed) {
        if (n_targets <= 0 || !classes) return -1;
        int all_pinned = 1, any_readable = 0;
        for (int i = 0; i < n_targets; i++) {
            if (classes[i] != 1) all_pinned = 0;
            if (classes[i] >= 0) any_readable = 1;
        }
        if (all_pinned && pages_changed == 0) return 1;    // PINNED: nada mudou em pagina nenhuma
        if (any_readable) return 0;                        // PARCIAL: legivel, mas nao provado estavel
        return -1;                                         // NOT_PINNED
    }

    static const char* lb_pin_name(int v) {
        return v == 1 ? "PINNED" : (v == 0 ? "NAO_PINNED" : "NUNCA_LEGIVEL");
    }

    int lbait_pin_run(RcEngine* e, const char* module, unsigned long long L, unsigned long long fcall_va,
                      const char* source, const unsigned long long* targets, int n_targets,
                      LbaitReport* out, LbaitPinReport* pin) {
        memset(pin, 0, sizeof(*pin));
        memset(out, 0, sizeof(*out));
        if (n_targets > 4) n_targets = 4;
        pin->n_targets = n_targets < 0 ? 0 : n_targets;
        unsigned long long t0 = GetTickCount64();

        LbaitPages pa; memset(&pa, 0, sizeof(pa));
        if (!lbait_pages_measure(e->pid, module, &pa)) {
            snprintf(pin->status, sizeof(pin->status), "FAIL censo antes: %s", pa.err);
            printf("MEASURE pin: %s\n", pin->status);
            pin->verdict = -1; pin->ms = GetTickCount64() - t0;
            return 0;
        }
        pin->pages_before = pa.pages; pin->bytes_before = pa.bytes_read;
        out->readable_before = pa.bytes_read;
        out->module_text_size = pa.text_size;

        // hash da PAGINA de cada alvo antes do bait
        for (int i = 0; i < pin->n_targets; i++) {
            pin->t[i].rva = targets[i];
            if (!targets[i]) continue;
            unsigned long long pg = targets[i] & ~0xFFFULL;
            int ok = 0;
            pin->t[i].h_before = lbait_range_hash(e->pid, module, pg, 0x1000, &ok);
            pin->t[i].read_before = ok;
        }

        // ---- o bait: mesmo caminho ja validado (loadstring -> f_call -> chunk)
        out->bait_called = lb9_run_source(e, module, L, fcall_va, source, &out->bait_return, &out->ret_tt);

        LbaitPages pb; memset(&pb, 0, sizeof(pb));
        if (!lbait_pages_measure(e->pid, module, &pb)) {
            snprintf(pin->status, sizeof(pin->status), "FAIL censo depois: %s", pb.err);
            lbait_pages_free(&pa);
            pin->verdict = -1; pin->ms = GetTickCount64() - t0;
            printf("MEASURE pin: %s\n", pin->status);
            return 0;
        }
        pin->pages_after = pb.pages; pin->bytes_after = pb.bytes_read;
        out->readable_after = pb.bytes_read;
        lbait_pages_diff(&pa, &pb, &pin->delta);

        for (int i = 0; i < pin->n_targets; i++) {
            if (!targets[i]) { pin->t[i].cls = -1; continue; }
            unsigned long long pg = targets[i] & ~0xFFFULL;
            int ok = 0;
            pin->t[i].h_after = lbait_range_hash(e->pid, module, pg, 0x1000, &ok);
            pin->t[i].read_after = ok;
            pin->t[i].cls = lbait_pin_classify(pin->t[i].read_before, pin->t[i].read_after,
                                               (ok && pin->t[i].h_before && pin->t[i].h_before == pin->t[i].h_after) ? 1 : 0);
        }
        int classes[4] = {0, 0, 0, 0};
        for (int i = 0; i < pin->n_targets; i++) classes[i] = pin->t[i].cls;
        pin->verdict = lbait_pin_aggregate(pin->n_targets, classes, pin->delta.changed);

        snprintf(pin->status, sizeof(pin->status),
                 "bait=%d ret=%g tt=%d | paginas %u -> %u (%llu B -> %llu B) estaveis=%u mudaram=%u novas=%u perdidas=%u | alvos %s",
                 out->bait_called, out->bait_return, out->ret_tt, pin->pages_before, pin->pages_after,
                 pin->bytes_before, pin->bytes_after, pin->delta.stable, pin->delta.changed,
                 pin->delta.newly_readable, pin->delta.lost,
                 pin->verdict == 1 ? "PINNED" : (pin->verdict == 0 ? "PARCIAL" : "NOT_PINNED"));
        snprintf(out->status, sizeof(out->status), "%s", pin->status);
        out->ms = GetTickCount64() - t0;
        pin->ms = out->ms;
        printf("MEASURE pin: %s (%llu ms)\n", pin->status, pin->ms);
        for (int i = 0; i < pin->n_targets; i++)
            printf("MEASURE pin: alvo[%d] rva=0x%llX legivel %d/%d hash 0x%llX/0x%llX -> %s\n",
                   i, pin->t[i].rva, pin->t[i].read_before, pin->t[i].read_after,
                   pin->t[i].h_before, pin->t[i].h_after, lb_pin_name(pin->t[i].cls));
        lbait_pages_free(&pa);
        lbait_pages_free(&pb);
        return out->bait_called;
    }