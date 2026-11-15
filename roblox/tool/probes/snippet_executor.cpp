// snippet_executor.cpp — carrega e executa o snippet Lua no cliente vivo.
//
// O QUE FOI MEDIDO (gt_keys.py, cliente 18144): a tabela de globais do cliente TEM `loadstring`
// (tt=7, função) e `typeof`. Isso resolve o loader SEM resolver endereço nenhum: o próprio VM
// compila a fonte. O que faltava era um jeito de ENTREGAR a string — e não existe API de push
// disponível. Solução: fabricar a TString na memória do processo.
//   TString medida: tt@0x00, hash@0x10 (cifrado por build, NÃO usado), len@0x14, data@0x18.
//   Um TValue de string é { TString*, tt=5 }. O loadstring lê len+data; o hash só importa para
//   interning (que nós não fazemos). A string fica numa página RWX nossa, não na lista do GC.
// LIMITE DECLARADO: por não entrar na string table, a TString fabricada não deve ser guardada em
// tabela Lua nem sobreviver a uma coleta — ela serve para a chamada e é descartada.
#include "snippet_executor.h"
#include "tobject_mapper.h"
#include "state_calibrator.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#define L_TOP       0x68
#define TS_OFF_TT   0x00
#define TS_OFF_MARK 0x01
#define TS_OFF_HASH 0x10
#define TS_OFF_LEN  0x14
#define TS_OFF_DATA 0x18
#define TV_STRING   5
#define TV_FUNCTION 7
#define TV_NIL      0
#define TV_NUMBER   3

static int sx_rpm(HANDLE hp, unsigned long long va, void* b, size_t n) {
    SIZE_T g = 0;
    return ReadProcessMemory(hp, (void*)(ULONG_PTR)va, b, n, &g) && g == n;
}
static int sx_read_tv(HANDLE hp, unsigned long long tv, unsigned long long* p, int* tt) {
    unsigned char b[16];
    if (!sx_rpm(hp, tv, b, 16)) return 0;
    memcpy(p, b, 8); memcpy(tt, b + 0x0C, 4);
    return 1;
}

// Captura o que o cliente escreveu no log: procura as linhas com a marca do snippet.
static int sx_scan_logs(const char* dir, const char* mark, char* out, size_t cap) {
    if (!dir) return 0;
    char pat[512];
    snprintf(pat, sizeof(pat), "%s\\*.log", dir);
    WIN32_FIND_DATAA fd; memset(&fd, 0, sizeof(fd));
    HANDLE hf = FindFirstFileA(pat, &fd);
    if (hf == INVALID_HANDLE_VALUE) return 0;
    char newest[512] = {0}; FILETIME best = {0, 0};
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        if (CompareFileTime(&fd.ftLastWriteTime, &best) > 0) { best = fd.ftLastWriteTime; snprintf(newest, sizeof(newest), "%s\\%s", dir, fd.cFileName); }
    } while (FindNextFileA(hf, &fd));
    FindClose(hf);
    if (!newest[0]) return 0;
    FILE* f = fopen(newest, "rb");
    if (!f) return 0;
    fseek(f, 0, SEEK_END); long sz = ftell(f);
    long from = sz > 0x40000 ? sz - 0x40000 : 0;     // ultimos 256 KB
    fseek(f, from, SEEK_SET);
    char* buf = (char*)malloc((size_t)(sz - from) + 1);
    size_t got = fread(buf, 1, (size_t)(sz - from), f);
    buf[got] = 0; fclose(f);
    // pega a ULTIMA linha que contem a marca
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

int sx_execute(RcEngine* e, unsigned long long L, unsigned long long gt, unsigned long long cand_va,
               const char* source, const char* log_dir, SxReport* out) {
    return sx_execute_mod(e, "RobloxPlayerBeta.exe", L, gt, cand_va, source, log_dir, out);
}

int sx_execute_mod(RcEngine* e, const char* module, unsigned long long L, unsigned long long gt,
                   unsigned long long cand_va, const char* source, const char* log_dir, SxReport* out) {
    if (!out) return 0;
    memset(out, 0, sizeof(*out));
    unsigned long long t0 = GetTickCount64();
    out->cand_va = cand_va;
    out->cand_rva = cand_va - e->base;
    out->source_len = (unsigned int)strlen(source);

    unsigned long long tv_load = 0, fv = 0; int ftt = 0;
    int have_load = tobject_find_global(e->pid, module, gt, "loadstring", &tv_load, &fv, &ftt) && ftt == TV_FUNCTION;
    printf("MEASURE sx: global loadstring=%s (tt=%d, TValue=0x%llX)\n", have_load ? "sim" : "NAO", ftt, tv_load);

    // ---- 1. pagina com TString fabricada + TValue
    size_t slen = strlen(source);
    unsigned char* page = (unsigned char*)VirtualAllocEx(e->hp, NULL, 0x1000, MEM_COMMIT | MEM_RESERVE,
                                                         PAGE_EXECUTE_READWRITE);
    if (!page) { printf("MEASURE sx: FAIL valloc err=%lu\n", GetLastError()); return 0; }
    unsigned long long pva = (unsigned long long)(ULONG_PTR)page;
    out->snippet_va = pva;
    unsigned char hdr[0x18 + 1];
    memset(hdr, 0, sizeof(hdr));
    hdr[TS_OFF_TT] = TV_STRING;          // tt da TString
    hdr[TS_OFF_MARK] = 0;                // branco: nao esta na lista do GC (nao sera marcada)
    unsigned int len = (unsigned int)slen;
    memcpy(hdr + TS_OFF_LEN, &len, 4);
    SIZE_T bw = 0;
    WriteProcessMemory(e->hp, page, hdr, 0x18, &bw);
    WriteProcessMemory(e->hp, page + TS_OFF_DATA, source, slen, &bw);
    // TValue { TString*, tt=5 } na pagina, longe dos dados
    unsigned char tv[16]; memset(tv, 0, sizeof(tv));
    memcpy(tv, &pva, 8);
    int tvtt = TV_STRING; memcpy(tv + 0x0C, &tvtt, 4);
    unsigned long long tvva = pva + 0x800;
    WriteProcessMemory(e->hp, (void*)(ULONG_PTR)tvva, tv, 16, &bw);
    printf("MEASURE sx: TString fabricada em 0x%llX (len=%u) TValue=0x%llX\n", pva, len, tvva);

    unsigned long long top0 = 0;
    if (!sx_rpm(e->hp, L + L_TOP, &top0, 8) || !top0) { printf("MEASURE sx: FAIL L->top\n"); return 0; }

    // ---- calibração obrigatória: sem estado válido, nenhuma chamada é feita
    {   ScReport sc; memset(&sc, 0, sizeof(sc));
        out->cal_ok = sc_validate(e->hp, L, &sc);
        snprintf(out->cal_reason, sizeof(out->cal_reason), "%s", sc.reason[0] ? sc.reason : "ok");
        printf("MEASURE sx: calibracao lua_state=%s gt=%s top=0x%llX %llu ms (%s)\n",
               sc.lua_state_ok ? "VALID" : "INVALID", sc.gt_ok ? "VALID" : "INVALID",
               sc.top, sc.ms, out->cal_reason);
        if (!out->cal_ok) {
            snprintf(out->fallback, sizeof(out->fallback), "ABORTADO: calibracao do estado (%s)", out->cal_reason);
            out->exec_ms = GetTickCount64() - t0;
            printf("MEASURE sx: ABORTADO pela calibracao (%s) - nenhuma chamada feita\n", out->cal_reason);
            return 0;
        }
    }

    // ---- 2. loadstring(<fonte>) via candidato -> 2 resultados (funcao|nil, erro)
    out->load_attempted = have_load;
    unsigned long long fn_tv = 0;
    if (have_load) {
        unsigned char a[16], b[16];
        sx_rpm(e->hp, tv_load, a, 16);
        sx_rpm(e->hp, tvva, b, 16);
        WriteProcessMemory(e->hp, (void*)(ULONG_PTR)top0, a, 16, &bw);
        WriteProcessMemory(e->hp, (void*)(ULONG_PTR)(top0 + 16), b, 16, &bw);
        unsigned long long top = top0 + 32;
        WriteProcessMemory(e->hp, (void*)(ULONG_PTR)(L + L_TOP), &top, 8, &bw);

        RcResult r; rcm_call(e, cand_va, L, 1, 2, 0, &r, 2000);
        out->load_ms = GetTickCount64() - t0;
        unsigned long long rp = 0; int rtt = -1;
        sx_read_tv(e->hp, top0, &rp, &rtt);                 // 1o resultado: funcao ou nil
        unsigned long long ep = 0; int ett = -1;
        sx_read_tv(e->hp, top0 + 16, &ep, &ett);            // 2o: mensagem de erro (string)
        unsigned long long h = 0;
        WriteProcessMemory(e->hp, (void*)(ULONG_PTR)(L + L_TOP), &top0, 8, &bw);   // restaura pilha
        printf("MEASURE sx: loadstring rax=%llu fault=%d ret1_tt=%d ret2_tt=%d (%llu ms)\n",
               r.rax, r.faulted, rtt, ett, out->load_ms);
        if (r.rax == 0 && !r.faulted && rtt == TV_FUNCTION) {
            out->load_ok = 1;
            fn_tv = top0;                                   // TValue da funcao compilada
        } else if (ett == TV_STRING && ep) {
            char msg[160];
            unsigned int ln = 0;
            if (sx_rpm(e->hp, ep + TS_OFF_LEN, &ln, 4) && ln < sizeof(msg)) {
                if (sx_rpm(e->hp, ep + TS_OFF_DATA, msg, ln)) { msg[ln] = 0; snprintf(out->load_err, sizeof(out->load_err), "%s", msg); }
            }
            printf("MEASURE sx: loadstring ERRO do Luau: \"%s\"\n", out->load_err);
        }
        (void)h;
    }

    // ---- 3. executa o chunk compilado (ou o fallback honesto)
    if (out->load_ok) {
        unsigned long long tp = 0; int tt = -1;
        sx_read_tv(e->hp, fn_tv, &tp, &tt);
        unsigned char a[16];
        sx_rpm(e->hp, fn_tv, a, 16);
        WriteProcessMemory(e->hp, (void*)(ULONG_PTR)top0, a, 16, &bw);
        unsigned long long top = top0 + 16;
        WriteProcessMemory(e->hp, (void*)(ULONG_PTR)(L + L_TOP), &top, 8, &bw);
        RcResult r; rcm_call(e, cand_va, L, 0, 1, 0, &r, 3000);
        out->ran = r.hits && !r.faulted;
        out->run_rax = r.rax;
        out->run_faulted = r.faulted;
        unsigned long long rp = 0; int rtt = -1;
        sx_read_tv(e->hp, top0, &rp, &rtt);
        out->ret_tt = rtt;
        WriteProcessMemory(e->hp, (void*)(ULONG_PTR)(L + L_TOP), &top0, 8, &bw);
        snprintf(out->fallback, sizeof(out->fallback), "chunk compilado por loadstring");
        printf("MEASURE sx: chunk rax=%llu fault=%d ret_tt=%d\n", r.rax, r.faulted, rtt);
        if (rtt == TV_NUMBER) {
            double d = 0; memcpy(&d, &rp, 8);
            snprintf(out->test_output, sizeof(out->test_output), "chunk retornou numero %g", d);
        }
    } else {
        // FALLBACK declarado: sem loader, executa um C function do próprio VM sobre a string que
        // nós fabricamos. Prova marshal de string + retorno legível, sem inventar sucesso de chunk.
        unsigned long long tv_ts = 0, v = 0; int vtt = 0;
        if (tobject_find_global(e->pid, module, gt, "tostring", &tv_ts, &v, &vtt) && vtt == TV_FUNCTION) {
            unsigned char a[16], b[16];
            sx_rpm(e->hp, tv_ts, a, 16);
            sx_rpm(e->hp, tvva, b, 16);
            WriteProcessMemory(e->hp, (void*)(ULONG_PTR)top0, a, 16, &bw);
            WriteProcessMemory(e->hp, (void*)(ULONG_PTR)(top0 + 16), b, 16, &bw);
            unsigned long long top = top0 + 32;
            WriteProcessMemory(e->hp, (void*)(ULONG_PTR)(L + L_TOP), &top, 8, &bw);
            RcResult r; rcm_call(e, cand_va, L, 1, 1, 0, &r, 2000);
            unsigned long long rp = 0; int rtt = -1;
            sx_read_tv(e->hp, top0, &rp, &rtt);
            WriteProcessMemory(e->hp, (void*)(ULONG_PTR)(L + L_TOP), &top0, 8, &bw);
            out->ran = r.hits && !r.faulted;
            out->run_rax = r.rax; out->run_faulted = r.faulted; out->ret_tt = rtt;
            snprintf(out->fallback, sizeof(out->fallback), "tostring(string fabricada) - sem loader");
            if (rtt == TV_STRING && rp) {
                unsigned int ln = 0;
                if (sx_rpm(e->hp, rp + TS_OFF_LEN, &ln, 4) && ln < sizeof(out->test_output)) {
                    if (sx_rpm(e->hp, rp + TS_OFF_DATA, out->test_output, ln)) out->test_output[ln] = 0;
                }
            }
            printf("MEASURE sx: fallback tostring rax=%llu ret_tt=%d\n", r.rax, rtt);
        }
    }

    // ---- 4. captura do print: o cliente escreve o output no log da sessao
    char logline[512];
    if (sx_scan_logs(log_dir, "[DeepHat]", logline, sizeof(logline))) {
        snprintf(out->test_output, sizeof(out->test_output), "%s", logline);
        printf("MEASURE sx: log do cliente -> \"%s\"\n", logline);
    }
    out->exec_ms = GetTickCount64() - t0;
    printf("MEASURE sx: exec_ms=%llu load_ok=%d ran=%d ret_tt=%d output=\"%s\"\n",
           out->exec_ms, out->load_ok, out->ran, out->ret_tt, out->test_output);
    return out->ran || out->load_ok;
}