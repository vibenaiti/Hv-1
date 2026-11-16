// luau_load_bridge.cpp — ver luau_load_bridge.h.
#include "luau_load_bridge.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

static int lb_rd(HANDLE hp, unsigned long long va, void* b, size_t n) {
    SIZE_T g = 0;
    return ReadProcessMemory(hp, (void*)(ULONG_PTR)va, b, n, &g) && g == n;
}
static int lb_wr(HANDLE hp, unsigned long long va, const void* b, size_t n) {
    SIZE_T g = 0;
    return WriteProcessMemory(hp, (void*)(ULONG_PTR)va, b, n, &g) && g == n;
}
static unsigned long long lb_rq(HANDLE hp, unsigned long long va) {
    unsigned long long v = 0; lb_rd(hp, va, &v, 8); return v;
}

int lb_load_blob_file(const char* path, unsigned char* out, int cap, int* len,
                      unsigned long long* digest, char* sha_txt, size_t sha_cap) {
    FILE* f = fopen(path, "rb");
    if (!f) return 0;
    size_t n = fread(out, 1, (size_t)cap, f);
    fclose(f);
    if (n == 0) return 0;
    *len = (int)n;
    unsigned long long h1 = 1469598103934665603ULL, h2 = 1099511628211ULL;
    for (size_t i = 0; i < n; i++) { h1 ^= out[i]; h1 *= 1099511628211ULL; h2 = h2 * 131ULL + out[i]; }
    if (digest) *digest = h1;
    if (sha_txt) snprintf(sha_txt, sha_cap, "fnv64-%016llx-%016llx", h1, h2);
    return 1;
}

int lb_emit_shim5(RcEngine* e, unsigned long long code_va, unsigned long long load_va,
                  unsigned long long* shim_va) {
    //  sub rsp,0x28                        -> sombra (0x20) + alinhamento 16
    //  mov qword ptr [rsp+0x20], 0         -> 5o argumento (env = 0)
    //  mov rax, imm64 (luau_load) ; call rax
    //  add rsp,0x28 ; ret
    unsigned char b[64]; int n = 0;
    b[n++] = 0x48; b[n++] = 0x83; b[n++] = 0xEC; b[n++] = 0x28;
    b[n++] = 0x48; b[n++] = 0xC7; b[n++] = 0x44; b[n++] = 0x24; b[n++] = 0x20;
    b[n++] = 0x00; b[n++] = 0x00; b[n++] = 0x00; b[n++] = 0x00;
    b[n++] = 0x48; b[n++] = 0xB8;
    memcpy(b + n, &load_va, 8); n += 8;
    b[n++] = 0xFF; b[n++] = 0xD0;
    b[n++] = 0x48; b[n++] = 0x83; b[n++] = 0xC4; b[n++] = 0x28;
    b[n++] = 0xC3;
    if (!lb_wr(e->hp, code_va, b, (size_t)n)) {
        printf("MEASURE lb: FAIL escrever shim em 0x%llX\n", code_va);
        return 0;
    }
    if (shim_va) *shim_va = code_va;
    printf("MEASURE lb: shim5 emitido em 0x%llX (%d bytes) -> luau_load=0x%llX\n", code_va, n, load_va);
    return 1;
}

int lb_run_blob(RcEngine* e, unsigned long long L, unsigned long long load_va,
                unsigned long long fcall_va, const unsigned char* blob, int blob_len,
                double expect, LbReport* out) {
    memset(out, 0, sizeof(*out));
    out->load_va = load_va;
    out->blob_len = blob_len;
    out->expected = expect;
    unsigned long long t0 = GetTickCount64();

    unsigned char* page = (unsigned char*)VirtualAllocEx(e->hp, NULL, 0x1000,
                                                        MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!page) { snprintf(out->status, sizeof(out->status), "FAIL valloc err=%lu", GetLastError()); return 0; }
    unsigned long long pva = (unsigned long long)(ULONG_PTR)page;
    out->scratch_va = pva;
    const unsigned long long OFF_NAME_TS = 0x000, OFF_NAME_TV = 0x100, OFF_CALLS = 0x140,
                             OFF_BLOB = 0x200, OFF_SAVE = 0x300;
    // chunkname: TString com tt=5, len, dados inline (mesmo layout medido do projeto)
    {
        unsigned char hdr[0x40]; memset(hdr, 0, sizeof(hdr));
        const char* nm = "=sintetico.luac";
        unsigned int len = (unsigned int)strlen(nm);
        hdr[0] = 5; memcpy(hdr + 0x14, &len, 4); memcpy(hdr + 0x18, nm, len);
        lb_wr(e->hp, pva + OFF_NAME_TS, hdr, 0x18 + len);
        unsigned char tv[16]; memset(tv, 0, sizeof(tv));
        unsigned long long tsva = pva + OFF_NAME_TS;
        memcpy(tv, &tsva, 8);
        int tt = 5; memcpy(tv + 0x0C, &tt, 4);
        lb_wr(e->hp, pva + OFF_NAME_TV, tv, 16);
    }
    lb_wr(e->hp, pva + OFF_BLOB, blob, (size_t)blob_len);

    out->top_before = lb_rq(e->hp, L + 0x68);
    unsigned char saved[16] = {0};
    lb_rd(e->hp, out->top_before, saved, 16);          // o slot que o luau_load vai usar

    // --- 1. luau_load(L, chunkname, data, size, env=0) via shim de 5 args
    RcResult r; memset(&r, 0, sizeof(r));
    out->load_called = rcm_call(e, load_va, L, pva + OFF_NAME_TS /*name ptr*/, pva + OFF_BLOB /*data*/,
                                (unsigned long long)blob_len, &r, 1200);
    out->load_rax = r.rax;
    out->load_ex = r.ex_code;
    printf("MEASURE lb: luau_load chamado=%d fault=%d rax=%llu (0 = LUA_OK) exc=0x%llX\n",
           r.hits, r.faulted, r.rax, r.ex_code);
    if (!out->load_called || r.faulted || r.rax != 0) {
        snprintf(out->status, sizeof(out->status), "FAIL luau_load (chamado=%d fault=%d rax=%llu exc=0x%llX)",
                 out->load_called, r.faulted, r.rax, r.ex_code);
        lb_wr(e->hp, out->top_before, saved, 16);
        out->ms = GetTickCount64() - t0;
        return 0;
    }
    // --- 2. a função ficou na pilha: top subiu 16 e o TValue está em (top-16)
    unsigned long long top1 = lb_rq(e->hp, L + 0x68);
    unsigned long long slot = top1 >= 16 ? top1 - 16 : 0;
    int tt = -1;
    if (slot) { unsigned char b16[16]; lb_rd(e->hp, slot, b16, 16); memcpy(&tt, b16 + 0x0C, 4); }
    out->func_tt = tt;
    out->func_found = (tt == 7) ? 1 : 0;
    printf("MEASURE lb: topo 0x%llX -> 0x%llX (slot=0x%llX tt=%d)\n", out->top_before, top1, slot, tt);
    if (!out->func_found) {
        snprintf(out->status, sizeof(out->status), "FAIL luau_load nao empurrou funcao (tt=%d)", tt);
        lb_wr(e->hp, out->top_before, saved, 16);
        lb_wr(e->hp, L + 0x68, &out->top_before, 8);
        out->ms = GetTickCount64() - t0;
        return 0;
    }
    // --- 3. executa o chunk pelo dispatcher (f_call) e lê o retorno
    {
        unsigned char cs[16]; memset(cs, 0, sizeof(cs));
        memcpy(cs, &slot, 8);
        int nres = 1; memcpy(cs + 8, &nres, 4);
        lb_wr(e->hp, pva + OFF_CALLS, cs, 16);
        RcResult r2; memset(&r2, 0, sizeof(r2));
        out->call_called = rcm_call(e, fcall_va, L, pva + OFF_CALLS, 0, 0, &r2, 1500);
        out->call_rax = r2.rax;
        out->call_ex = r2.ex_code;
        printf("MEASURE lb: f_call(chunk) chamado=%d fault=%d rax=%llu exc=0x%llX\n",
               r2.hits, r2.faulted, r2.rax, r2.ex_code);
        unsigned char ret[16]; memset(ret, 0, sizeof(ret));
        if (lb_rd(e->hp, slot, ret, 16)) {
            int rtt = 0; memcpy(&rtt, ret + 0x0C, 4);
            out->ret_tt = rtt;
            if (rtt == 3) memcpy(&out->ret_num, ret, 8);
            out->value_ok = (rtt == 3 && fabs(out->ret_num - expect) < 1e-9) ? 1 : 0;
        }
    }
    // --- 4. disciplina de pilha: restaurar o topo e o slot que usamos
    {
        unsigned long long probe = 0;
        lb_wr(e->hp, out->top_before, saved, 16);
        lb_wr(e->hp, L + 0x68, &out->top_before, 8);
        out->top_after = lb_rq(e->hp, L + 0x68);
        out->stack_restored = (out->top_after == out->top_before) ? 1 : 0;
        (void)probe;
    }
    snprintf(out->status, sizeof(out->status),
             "%s blob=%d B luau_load_rax=%llu tt_funcao=%d retorno tt=%d valor=%g esperado=%g pilha=%s",
             out->value_ok ? "OK" : "FAIL", blob_len, out->load_rax, out->func_tt, out->ret_tt,
             out->ret_num, expect, out->stack_restored ? "restaurada" : "ALTERADA");
    out->ms = GetTickCount64() - t0;
    printf("MEASURE lb: %s (%llu ms)\n", out->status, out->ms);
    return out->value_ok && out->stack_restored;
}