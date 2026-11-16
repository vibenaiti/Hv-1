// lua_executor.cpp — executa o chunk com f_call(L, CallS*).
//
// Sequência: f_call(loadstring, fonte) -> (função, nil) -> f_call(função) -> roda o chunk.
// Nada de lua_pcall: o dispatch do f_call chama o que estiver no slot. Isso NÃO tem proteção de
// erro (é o preço de não ter pcall): o chunk é inofensivo de propósito, e qualquer AV continua
// coberta pela guarda do RcEngine.
#include "lua_executor.h"
#include "state_calibrator.h"
#include "tobject_mapper.h"
#include "abi_fault_isolator.h"
#include "callinfo_fingerprinter.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#define L_TOP       0x68
#define TS_OFF_TT   0x00
#define TS_OFF_LEN  0x14
#define TS_OFF_DATA 0x18
#define TV_STRING   5
#define TV_FUNCTION 7
#define TV_NUMBER   3

static int lx_rpm(HANDLE hp, unsigned long long va, void* b, size_t n) {
    SIZE_T g = 0;
    return ReadProcessMemory(hp, (void*)(ULONG_PTR)va, b, n, &g) && g == n;
}
static int lx_read_tv(HANDLE hp, unsigned long long tv, unsigned long long* p, int* tt) {
    unsigned char b[16];
    if (!lx_rpm(hp, tv, b, 16)) return 0;
    memcpy(p, b, 8); memcpy(tt, b + 0x0C, 4);
    return 1;
}

// captura as linhas com a marca do snippet no log mais recente do cliente
static int lx_scan_logs(const char* dir, const char* mark, char* out, size_t cap) {
    if (!dir) return 0;
    char pat[512];
    snprintf(pat, sizeof(pat), "%s\\*.log", dir);
    WIN32_FIND_DATAA fd; memset(&fd, 0, sizeof(fd));
    HANDLE hf = FindFirstFileA(pat, &fd);
    if (hf == INVALID_HANDLE_VALUE) return 0;
    char newest[512] = {0}; FILETIME best = {0, 0};
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        if (CompareFileTime(&fd.ftLastWriteTime, &best) > 0) {
            best = fd.ftLastWriteTime;
            snprintf(newest, sizeof(newest), "%s\\%s", dir, fd.cFileName);
        }
    } while (FindNextFileA(hf, &fd));
    FindClose(hf);
    if (!newest[0]) return 0;
    FILE* f = fopen(newest, "rb");
    if (!f) return 0;
    fseek(f, 0, SEEK_END); long sz = ftell(f);
    long from = sz > 0x40000 ? sz - 0x40000 : 0;
    fseek(f, from, SEEK_SET);
    char* buf = (char*)malloc((size_t)(sz - from) + 1);
    size_t got = fread(buf, 1, (size_t)(sz - from), f);
    buf[got] = 0; fclose(f);
    char* hit = NULL, *q = buf;
    while ((q = strstr(q, mark)) != NULL) { hit = q; q++; }
    int ok = 0;
    if (hit) {
        char* eol = strpbrk(hit, "\r\n");
        size_t n = eol ? (size_t)(eol - hit) : strlen(hit);
        if (n >= cap) n = cap - 1;
        memcpy(out, hit, n); out[n] = 0; ok = 1;
    }
    free(buf);
    return ok;
}

// CallS { StkId func; int nresults } — 16 bytes, exatamente o que o Pfunc lê
static void lx_write_calls(HANDLE hp, unsigned long long cs_va, unsigned long long func_stkid, int nresults) {
    unsigned char b[16]; memset(b, 0, sizeof(b));
    memcpy(b, &func_stkid, 8);
    memcpy(b + 8, &nresults, 4);
    SIZE_T bw = 0;
    WriteProcessMemory(hp, (void*)(ULONG_PTR)cs_va, b, 16, &bw);
}

int lx_execute(RcEngine* e, const char* module, unsigned long long L, unsigned long long gt,
               unsigned long long fcall_va, const char* source, const char* log_dir, LxReport* out) {
    return lx_execute_derive(e, module, L, gt, fcall_va, source, log_dir, 0, out);
}

int lx_execute_derive(RcEngine* e, const char* module, unsigned long long L, unsigned long long gt,
                      unsigned long long fcall_va, const char* source, const char* log_dir,
                      int derive, LxReport* out) {
    return lx_execute_abi(e, module, L, gt, fcall_va, source, log_dir, 0, 0, 0, NULL, out);
}

// modo único: derive = preenchimento cego (struct descartável); isolate = sonda sobre a CallS
// real. Os dois podem coexistir; isolate é o caminho de produção.
int lx_execute_abi(RcEngine* e, const char* module, unsigned long long L, unsigned long long gt,
                   unsigned long long fcall_va, const char* source, const char* log_dir,
                   int isolate, unsigned int poison_mask, unsigned long long window,
                   AfiReport* abi_out, LxReport* out) {
    return lx_execute_abi_cached(e, module, L, gt, fcall_va, source, log_dir, isolate, poison_mask,
                                 window, NULL, abi_out, out);
}

int lx_execute_abi_cached(RcEngine* e, const char* module, unsigned long long L, unsigned long long gt,
                          unsigned long long fcall_va, const char* source, const char* log_dir,
                          int isolate, unsigned int poison_mask, unsigned long long window,
                          PoAbiCache* abi_cache, AfiReport* abi_out, LxReport* out) {
    int derive = (abi_out == NULL && isolate == 0) ? 0 : 0;   // derive cego não é mais default
    (void)derive;
    if (!out) return 0;
    memset(out, 0, sizeof(*out));
    out->f_call_va = fcall_va;
    unsigned long long t0 = GetTickCount64();

    ScReport sc; memset(&sc, 0, sizeof(sc));
    out->cal_ok = sc_validate(e->hp, L, &sc);
    snprintf(out->cal_reason, sizeof(out->cal_reason), "%s", sc.reason[0] ? sc.reason : "ok");
    printf("MEASURE lx: calibracao lua_state=%d gt=%d (%s) %llu ms\n",
           sc.lua_state_ok, sc.gt_ok, out->cal_reason, sc.ms);
    if (!out->cal_ok) { out->ms = GetTickCount64() - t0; return 0; }

    // ---- página RWX: TString da fonte + TValue dela + struct CallS
    size_t slen = strlen(source);
    if (slen > 0xF00) slen = 0xF00;
    unsigned char* page = (unsigned char*)VirtualAllocEx(e->hp, NULL, 0x1000, MEM_COMMIT | MEM_RESERVE,
                                                        PAGE_EXECUTE_READWRITE);
    if (!page) { printf("MEASURE lx: FAIL valloc err=%lu\n", GetLastError()); return 0; }
    unsigned long long pva = (unsigned long long)(ULONG_PTR)page;
    unsigned char hdr[0x18];
    memset(hdr, 0, sizeof(hdr));
    hdr[TS_OFF_TT] = TV_STRING;
    unsigned int len = (unsigned int)slen;
    memcpy(hdr + TS_OFF_LEN, &len, 4);
    SIZE_T bw = 0;
    WriteProcessMemory(e->hp, page, hdr, 0x18, &bw);
    WriteProcessMemory(e->hp, page + TS_OFF_DATA, source, slen, &bw);
    unsigned char tv[16]; memset(tv, 0, sizeof(tv));
    memcpy(tv, &pva, 8);
    int tvtt = TV_STRING; memcpy(tv + 0x0C, &tvtt, 4);
    unsigned long long tv_src = pva + 0x400;
    unsigned long long cs_va = pva + 0x480;
    WriteProcessMemory(e->hp, (void*)(ULONG_PTR)tv_src, tv, 16, &bw);

    // ---- derivação de ABI (opcional): descobre, por falha real, quais offsets de struct a função
    // desconhecida desreferencia. Cada iteração é uma chamada de verdade — por isso fica atrás de
    // flag e não no caminho padrão.
    // derive cego por preenchimento: aposentado do caminho de producao (preencher o ponteiro de
    // funcao com um valor inventado corromperia a execucao). O laudo por sonda vem abaixo.

    unsigned long long tv_load = 0, fv = 0; int ftt = 0;
    if (!tobject_find_global(e->pid, module, gt, "loadstring", &tv_load, &fv, &ftt) || ftt != TV_FUNCTION) {
        snprintf(out->load_err, sizeof(out->load_err), "global 'loadstring' ausente (tt=%d)", ftt);
        printf("MEASURE lx: %s\n", out->load_err);
        out->ms = GetTickCount64() - t0;
        return 0;
    }
    unsigned char a[16], b[16];
    lx_rpm(e->hp, tv_load, a, 16);
    lx_rpm(e->hp, tv_src, b, 16);

    // ---- 1. push [loadstring][fonte], top += 0x20
    unsigned long long top0 = 0;
    if (!lx_rpm(e->hp, L + L_TOP, &top0, 8) || !top0) { out->ms = GetTickCount64() - t0; return 0; }
    WriteProcessMemory(e->hp, (void*)(ULONG_PTR)top0, a, 16, &bw);
    WriteProcessMemory(e->hp, (void*)(ULONG_PTR)(top0 + 16), b, 16, &bw);
    unsigned long long top = top0 + 32;
    WriteProcessMemory(e->hp, (void*)(ULONG_PTR)(L + L_TOP), &top, 8, &bw);

    // ---- 2. f_call(L, CallS{func=top0, nresults=2})  -> (funcao, nil)
    lx_write_calls(e->hp, cs_va, top0, 2);

    // ---- 2b. ISOLAMENTO DA ABI (sonda) — mesma CallS da chamada real. Um qword por vez é
    // envenenado e restaurado; a atribuição é por janela de RIP (falhou dentro do Pfunc) ou por
    // proveniência (o endereço inacessível é o veneno). Nenhum valor é inventado no campo.
    // cache de layout da ABI: validado contra a struct viva (CallS montada acima). Se valer, a
    // sonda de falha é dispensada — o layout já foi derivado por falha real numa execução anterior.
    int abi_cache_hit = 0;
    if (isolate && abi_cache && abi_cache->loaded) {
        if (po_abi_cache_validate(abi_cache, e->hp, cs_va)) {
            abi_cache_hit = 1;
            abi_cache->used = 1;
            out->abi_attempted = 1;
            out->abi_derived = 1;                 // layout reaproveitado (não sonda)
            out->abi_iterations = 0;
            out->abi_ms = abi_cache->ms_validate; // custo real: 0-1 ms de re-leitura
            if (abi_out) { abi_out->stack_intact = -1; abi_out->derived = 1; abi_out->n_probe = 0;
                          abi_out->n_fill = 0; snprintf(abi_out->status, sizeof(abi_out->status), "%s", abi_cache->reason); }
            out->n_abi_offsets = 0;
            for (int i = 0; i < abi_cache->n_field && out->n_abi_offsets < 8; i++)
                out->abi_offsets[out->n_abi_offsets++] = abi_cache->field[i].offset;
            snprintf(out->abi_status, sizeof(out->abi_status), "%s", abi_cache->reason);
            printf("MEASURE lx: layout da ABI do cache (%s) -> sonda dispensada (%llu ms)\n",
                   abi_cache->reason, abi_cache->ms_validate);
        } else {
            printf("MEASURE lx: cache de layout rejeitado (%s); rodando a sonda\n", abi_cache->reason);
        }
    }
    if (isolate && !abi_cache_hit) {
        out->abi_attempted = 1;
        if (!abi_out) { AfiReport tmp; memset(&tmp, 0, sizeof(tmp)); abi_out = &tmp; }
        afi_isolate(e, fcall_va, L, cs_va, 0x10, window ? window : 0x80, poison_mask, abi_out);
        out->abi_derived = abi_out->derived;
        out->abi_iterations = abi_out->iterations;
        out->abi_ms = abi_out->ms;
        snprintf(out->abi_status, sizeof(out->abi_status), "%s", abi_out->status);
        out->n_abi_offsets = 0;
        for (int i = 0; i < abi_out->n_probe && out->n_abi_offsets < 8; i++)
            if (abi_out->probe[i].status == 1)
                out->abi_offsets[out->n_abi_offsets++] = abi_out->probe[i].offset;
        lx_write_calls(e->hp, cs_va, top0, 2);      // restaura o CallS da execução
        WriteProcessMemory(e->hp, (void*)(ULONG_PTR)(L + L_TOP), &top, 8, &bw);
        printf("MEASURE lx: isolamento offsets=%d sondas=%d iteracoes=%d %llu ms top=%s (%s)\n",
               abi_out->n_derived_offsets, abi_out->n_probe, abi_out->iterations, abi_out->ms,
               abi_out->stack_intact == 0 ? "ALTERADO" : "intacto", abi_out->status);
        if (abi_out->target_dead) {
            printf("MEASURE lx: alvo morreu durante o isolamento; JSON parcial preservado\n");
            out->ms = GetTickCount64() - t0;
            return 0;
        }
        if (abi_out->stack_intact == 0) {
            printf("MEASURE lx: ABORTA - a sonda deixou L->top diferente (nao executo snippet assim)\n");
            out->abi_abort = 1;
            out->ms = GetTickCount64() - t0;
            return 0;
        }
        // isolamento que NAO derivou (linha de base falhou): a CallS nao foi validada, e chamar
        // f_call com struct nao validada e' justamente o que pode corromper a VM. Medido no cliente
        // vivo em bootstrapping: baseline falhou em [rbx-4] e o caminho antigo seguiu e chamou.
        if (!abi_out->derived) {
            printf("MEASURE lx: ABORTA - isolamento nao validou a CallS (%s); nenhuma chamada feita\n",
                   abi_out->status);
            out->abi_abort = 1;
            out->ms = GetTickCount64() - t0;
            return 0;
        }
        // derivação bem-sucedida: grava/atualiza o layout para as próximas execuções
        if (abi_cache) {
            unsigned long long csz = 0x10;
            po_abi_cache_save(abi_cache->path, abi_out, cs_va, csz, e->hp);
            abi_cache->loaded = 1; abi_cache->used = 0;
            po_abi_cache_load(abi_cache->path, abi_cache);
        }
    }

    RcResult r; memset(&r, 0, sizeof(r));
    out->load_called = rcm_call(e, fcall_va, L, cs_va, 0, 0, &r, 800);
    printf("MEASURE lx: f_call(loadstring) chamado=%d fault=%d rax=0x%llX exc=0x%llX\n",
           r.hits, r.faulted, r.rax, r.ex_code);
    unsigned long long rp = 0; int rtt = -1;
    lx_read_tv(e->hp, top0, &rp, &rtt);
    unsigned long long ep = 0; int ett = -1;
    lx_read_tv(e->hp, top0 + 16, &ep, &ett);
    unsigned long long top_after_load = 0;
    lx_rpm(e->hp, L + L_TOP, &top_after_load, 8);
    printf("MEASURE lx: ret1 tt=%d 0x%llX | ret2 tt=%d | top=0x%llX\n", rtt, rp, ett, top_after_load);
    if (r.faulted) { out->ms = GetTickCount64() - t0; return 0; }

    if (rtt == TV_FUNCTION) {
        out->loaded = 1;
        // ---- 3. f_call(L, CallS{func=top0, nresults=1}) -> executa o chunk
        WriteProcessMemory(e->hp, (void*)(ULONG_PTR)(L + L_TOP), &top0, 8, &bw);
        unsigned long long t1 = top0 + 16;
        WriteProcessMemory(e->hp, (void*)(ULONG_PTR)(L + L_TOP), &t1, 8, &bw);
        lx_write_calls(e->hp, cs_va, top0, 1);
        RcResult r2; memset(&r2, 0, sizeof(r2));
        out->run_called = rcm_call(e, fcall_va, L, cs_va, 0, 0, &r2, 1500);
        printf("MEASURE lx: f_call(chunk) chamado=%d fault=%d rax=0x%llX exc=0x%llX\n",
               r2.hits, r2.faulted, r2.rax, r2.ex_code);
        unsigned long long rr = 0; int rt = -1;
        lx_read_tv(e->hp, top0, &rr, &rt);
        out->ret_tt = rt;
        out->ran = (rt >= 0);
        lx_rpm(e->hp, L + L_TOP, &out->stack_top, 8);
        printf("MEASURE lx: retorno do chunk tt=%d 0x%llX | top=0x%llX\n", rt, rr, out->stack_top);
        if (rt == TV_NUMBER) {
            double d = 0; memcpy(&d, &rr, 8);
            snprintf(out->test_output, sizeof(out->test_output), "chunk retornou numero %g", d);
        } else if (rt == TV_STRING && rr) {
            unsigned int ln = 0;
            if (lx_rpm(e->hp, rr + TS_OFF_LEN, &ln, 4) && ln < sizeof(out->test_output)) {
                if (lx_rpm(e->hp, rr + TS_OFF_DATA, out->test_output, ln)) out->test_output[ln] = 0;
            }
        }
    } else if (ett == TV_STRING && ep) {
        unsigned int ln = 0;
        if (lx_rpm(e->hp, ep + TS_OFF_LEN, &ln, 4) && ln < sizeof(out->load_err)) {
            if (lx_rpm(e->hp, ep + TS_OFF_DATA, out->load_err, ln)) out->load_err[ln] = 0;
        }
        printf("MEASURE lx: loadstring devolveu erro: \"%s\"\n", out->load_err);
    }

    char logline[320];
    if (lx_scan_logs(log_dir, "[DeepHat]", logline, sizeof(logline))) {
        snprintf(out->test_output, sizeof(out->test_output), "%s", logline);
        printf("MEASURE lx: log do cliente -> \"%s\"\n", logline);
    }
    out->ms = GetTickCount64() - t0;
    printf("MEASURE lx: exec_ms=%llu loaded=%d ran=%d ret_tt=%d output=\"%s\"\n",
           out->ms, out->loaded, out->ran, out->ret_tt, out->test_output);
    return out->loaded && out->ran;
}