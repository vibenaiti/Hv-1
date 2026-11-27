// lua_executor.cpp — executa o chunk com f_call(L, CallS*).
//
// Sequência: f_call(loadstring, fonte) -> (função, nil) -> f_call(função) -> roda o chunk.
// Nada de lua_pcall: o dispatch do f_call chama o que estiver no slot. Isso NÃO tem proteção de
// erro (é o preço de não ter pcall): o chunk é inofensivo de propósito, e qualquer AV continua
// coberta pela guarda do RcEngine.
#include "lua_executor.h"
#include <psapi.h>   // GetProcessMemoryInfo (PageFaultCount do alvo)
#include "state_calibrator.h"
#include "tobject_mapper.h"
#include "abi_fault_isolator.h"
#include "callinfo_fingerprinter.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>
#include "rbx_bytecode_enc.h"   // RBX_DECODE_OP: o blob do cliente tem opcode CODIFICADO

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

    // ===================== validacao semantica OFFLINE do luau_load =====================
    //
    // Regra que este codigo implementa, e que o "rax==0" sozinho NAO implementa: luau_load nao valida
    // container nem AUX (medido: blob com AUX corrompido carrega com rc=0 e executa valor errado).
    // Logo o veredito tem de ser o VALOR devolvido pelo chunk + o estado do host, nunca o codigo de
    // retorno. E o shim de 5 argumentos e' obrigatorio: chamar o candidato com 4 argumentos deixa o 5o
    // (env) com lixo da pilha e a assinatura vira loteria.

    static int lv_wr(HANDLE hp, unsigned long long va, const void* b, size_t n) {
        SIZE_T g = 0;
        return WriteProcessMemory(hp, (void*)(ULONG_PTR)va, b, n, &g) && g == n;
    }
    static int lv_rd(HANDLE hp, unsigned long long va, void* b, size_t n) {
        SIZE_T g = 0;
        return ReadProcessMemory(hp, (void*)(ULONG_PTR)va, b, n, &g) && g == n;
    }
    static unsigned long long lv_rq(HANDLE hp, unsigned long long va) {
        unsigned long long v = 0; lv_rd(hp, va, &v, 8); return v;
    }

    // luau_load(L, chunkname, data, size, env=0) por um shim de 5 argumentos:
    //   sub rsp,0x28 ; mov qword [rsp+0x20],0 ; mov rax,imm64 ; call rax ; add rsp,0x28 ; ret
    static int lv_emit_shim5(HANDLE hp, unsigned long long code_va, unsigned long long load_va) {
        unsigned char b[64]; int n = 0;
        b[n++] = 0x48; b[n++] = 0x83; b[n++] = 0xEC; b[n++] = 0x28;
        b[n++] = 0x48; b[n++] = 0xC7; b[n++] = 0x44; b[n++] = 0x24; b[n++] = 0x20;
        b[n++] = 0x00; b[n++] = 0x00; b[n++] = 0x00; b[n++] = 0x00;
        b[n++] = 0x48; b[n++] = 0xB8;
        memcpy(b + n, &load_va, 8); n += 8;
        b[n++] = 0xFF; b[n++] = 0xD0;
        b[n++] = 0x48; b[n++] = 0x83; b[n++] = 0xC4; b[n++] = 0x28;
        b[n++] = 0xC3;
        return lv_wr(hp, code_va, b, (size_t)n);
    }

    int lx_validate_luau_load_internal(RcEngine* e, unsigned long long L, unsigned long long load_va,
                                       unsigned long long fcall_va, const unsigned char* blob, int blob_len,
                                       double expect, int win_cap, LvReport* out) {
        memset(out, 0, sizeof(*out));
        out->attempted = 1;
        out->load_va = load_va;
        out->blob_len = (unsigned long long)(blob_len > 0 ? blob_len : 0);
        out->expect = expect;
        out->window_cap = win_cap > 0 ? win_cap : 0x40;
        if (out->window_cap > 0x4000) out->window_cap = 0x4000;   // teto do buffer de snapshot
        out->gt = L ? lv_rq(e->hp, L + 0x78) : 0;
        unsigned long long t0 = GetTickCount64();

        if (!L || !load_va || !fcall_va || !blob || blob_len <= 0) {
            snprintf(out->status, sizeof(out->status),
                     "FAIL parametro invalido (L=0x%llX load=0x%llX fcall=0x%llX blob=%d)",
                     L, load_va, fcall_va, blob_len);
            out->ms = GetTickCount64() - t0; return 0;
        }
        // guarda de sanidade ANTES de entrar: tamanho minimo + primeiro byte de versao do cliente
        // (0x0D medido nesta build). Blob truncado aborta com rc=3 ou estoura; nao vale gastar o alvo.
        if (blob_len < 8 || blob[0] != 0x0D) {
            snprintf(out->status, sizeof(out->status),
                     "FAIL blob nao parece bytecode do cliente (%d B, byte0=0x%02X)",
                     blob_len, blob_len > 0 ? blob[0] : 0);
            out->ms = GetTickCount64() - t0; return 0;
        }
        if (!out->gt) {
            snprintf(out->status, sizeof(out->status),
                     "FAIL sem gt (L+0x78 = 0): sem tabela global nao ha integridade de host a checar");
            out->ms = GetTickCount64() - t0; return 0;
        }

        // ---- estado ANTES: top, janela de 0x40 B terminando no slot usado, cabecalho da gt
        out->top_before = lv_rq(e->hp, L + L_TOP);
        if (!out->top_before) {
            snprintf(out->status, sizeof(out->status), "FAIL L->top ilegivel/zero");
            out->ms = GetTickCount64() - t0; return 0;
        }
        // janela de pilha: termina no slot usado (top+0x10) e comeca em top+0x10-cap. Tentamos do MAIOR cap
            // para o menor, porque a pilha do alvo pode ter pagina ilegivel no meio (RPM e' tudo-ou-nada):
            // o numero publicado e' o maior tamanho REALMENTE lido, nunca o pedido.
            unsigned char* win_before = (unsigned char*)malloc((size_t)out->window_cap);
            unsigned long long win_va = 0; int wb = 0;
            if (win_before) {
                int caps[5] = { out->window_cap, 0x400, 0x100, 0x40, 0x10 };
                for (int ci = 0; ci < 5 && !wb; ci++) {
                    int cap = caps[ci];
                    if (cap <= 0 || cap > out->window_cap) continue;
                    if (out->top_before + 0x10 < (unsigned long long)cap) continue;
                    unsigned long long va0 = out->top_before + 0x10 - (unsigned long long)cap;
                    if (lv_rd(e->hp, va0, win_before, (size_t)cap)) { win_va = va0; wb = cap; }
                }
                if (!wb && lv_rd(e->hp, out->top_before, win_before, 0x10)) { win_va = out->top_before; wb = 0x10; }
            }
            out->window_bytes = wb;
        unsigned char gt_before[0x20]; int gt_read = lv_rd(e->hp, out->gt, gt_before, 0x20);

        // ---- pagina de scratch do PROPRIO alvo: chunkname TString, blob, CallS, shim
        unsigned char* page = (unsigned char*)VirtualAllocEx(e->hp, NULL, 0x1000,
                                                            MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
        if (!page) {
                snprintf(out->status, sizeof(out->status), "FAIL VirtualAllocEx err=%lu", GetLastError());
                free(win_before);
                out->ms = GetTickCount64() - t0; return 0;
            }
        unsigned long long pva = (unsigned long long)(ULONG_PTR)page;
        out->scratch_va = pva;
        const unsigned long long OFF_NAME = 0x000, OFF_BLOB = 0x200, OFF_CALLS = 0xC00, OFF_SHIM = 0xE00;
        {
            const char* nm = "=sintetico.luac";
            unsigned char hdr[0x40]; memset(hdr, 0, sizeof(hdr));
            unsigned int nl = (unsigned int)strlen(nm);
            hdr[0] = TV_STRING; memcpy(hdr + TS_OFF_LEN, &nl, 4); memcpy(hdr + TS_OFF_DATA, nm, nl);
            lv_wr(e->hp, pva + OFF_NAME, hdr, 0x18 + nl);
        }
        lv_wr(e->hp, pva + OFF_BLOB, blob, (size_t)blob_len);
        out->shim_va = pva + OFF_SHIM;
        if (!lv_emit_shim5(e->hp, pva + OFF_SHIM, load_va)) {
                snprintf(out->status, sizeof(out->status), "FAIL emissao do shim5 (WPM err=%lu)", GetLastError());
                VirtualFreeEx(e->hp, page, 0, MEM_RELEASE);
                free(win_before);
                out->ms = GetTickCount64() - t0; return 0;
            }

        RcResult r; memset(&r, 0, sizeof(r));
        out->load_called = rcm_call(e, pva + OFF_SHIM, L, pva + OFF_NAME, pva + OFF_BLOB,
                                    (unsigned long long)blob_len, &r, 1200);
        out->load_rax = r.rax;
        out->load_ex = r.ex_code;
        printf("MEASURE lv: luau_load chamado=%d fault=%d rax=%llu (0=LUA_OK) exc=0x%llX\n",
                   r.hits, r.faulted, r.rax, r.ex_code);

            // mensagem de erro do load: luau_load empurra a string de erro no topo quando falha. Sem isso o
            // relatorio so' diz "rax=3" e o usuario nao sabe qual linha/token do script quebrou.
            if (out->load_called && !r.faulted && r.rax != 0) {
                unsigned long long t1 = lv_rq(e->hp, L + L_TOP);
                unsigned long long eslot = t1 >= 16 ? t1 - 16 : 0;
                unsigned char eb[16]; memset(eb, 0, sizeof(eb));
                int ett = -1;
                if (eslot && lv_rd(e->hp, eslot, eb, 16)) memcpy(&ett, eb + 0x0C, 4);
                if (ett == TV_STRING) {
                    unsigned long long ts = 0; memcpy(&ts, eb, 8);
                    unsigned int ln = 0;
                    if (ts && lv_rd(e->hp, ts + TS_OFF_LEN, &ln, 4) && ln > 0 && ln < sizeof(out->err_msg)) {
                        if (lv_rd(e->hp, ts + TS_OFF_DATA, out->err_msg, ln)) out->err_msg[ln] = 0;
                    }
                } else {
                    snprintf(out->err_msg, sizeof(out->err_msg), "<sem string de erro no topo: tt=%d>", ett);
                }
                printf("MEASURE lv: erro do load rax=%llu msg=\"%s\"\n", r.rax, out->err_msg);
            }

        unsigned long long top1 = 0; int tt = -1;
        if (out->load_called && !r.faulted && r.rax == 0) {
            top1 = lv_rq(e->hp, L + L_TOP);
            out->slot_va = (top1 >= 16) ? top1 - 16 : 0;
            if (out->slot_va) {
                unsigned char b16[16];
                if (lv_rd(e->hp, out->slot_va, b16, 16)) memcpy(&tt, b16 + 0x0C, 4);
            }
            out->func_tt = tt;
            out->func_found = (tt == TV_FUNCTION) ? 1 : 0;
        }

        if (out->func_found) {
            unsigned char cs[16]; memset(cs, 0, sizeof(cs));
            memcpy(cs, &out->slot_va, 8);
            int nres = 1; memcpy(cs + 8, &nres, 4);
            lv_wr(e->hp, pva + OFF_CALLS, cs, 16);
            RcResult r2; memset(&r2, 0, sizeof(r2));
            out->call_called = rcm_call(e, fcall_va, L, pva + OFF_CALLS, 0, 0, &r2, 1500);
            out->call_rax = r2.rax;
            out->call_ex = r2.ex_code;
            printf("MEASURE lv: f_call(chunk) chamado=%d fault=%d rax=%llu exc=0x%llX\n",
                   r2.hits, r2.faulted, r2.rax, r2.ex_code);
            unsigned char ret[16]; memset(ret, 0, sizeof(ret));
            if (lv_rd(e->hp, out->slot_va, ret, 16)) {
                            int rtt = 0; memcpy(&rtt, ret + 0x0C, 4);
                            out->ret_tt = rtt;
                            if (rtt == TV_NUMBER) memcpy(&out->ret_num, ret, 8);
                            // expect < 0 = "nao exige valor": o criterio e' o chunk ter produzido resultado
                            if (expect < 0) out->value_ok = (rtt >= 0) ? 1 : 0;
                            else out->value_ok = (rtt == TV_NUMBER && fabs(out->ret_num - expect) < 1e-9) ? 1 : 0;
                        }
        }

        // ---- estado DEPOIS: restaura a janela e o topo, depois CONFERE (nao assume)
        if (wb) lv_wr(e->hp, win_va, win_before, (size_t)wb);
            lv_wr(e->hp, L + L_TOP, &out->top_before, 8);
            out->top_after = lv_rq(e->hp, L + L_TOP);
            out->stack_restored = (out->top_after == out->top_before) ? 1 : 0;
            out->slots_restored = -1;
            if (wb) {
                unsigned char* win_after = (unsigned char*)malloc((size_t)wb);
                if (win_after) {
                    if (lv_rd(e->hp, win_va, win_after, (size_t)wb))
                        out->slots_restored = (memcmp(win_before, win_after, (size_t)wb) == 0) ? 1 : 0;
                    free(win_after);
                }
            }
        out->gt_intact = -1;
        if (gt_read) {
            unsigned char gt_after[0x20];
            if (lv_rd(e->hp, out->gt, gt_after, 0x20))
                out->gt_intact = (memcmp(gt_before, gt_after, 0x20) == 0) ? 1 : 0;
        }
        out->ok = (out->load_rax == 0 && out->func_found == 1 && out->value_ok == 1 &&
                   out->stack_restored == 1 && out->slots_restored == 1 && out->gt_intact == 1) ? 1 : 0;

        snprintf(out->status, sizeof(out->status),
                 "%s | luau_load rax=%llu tt_funcao=%d | retorno tt=%d valor=%g esperado=%g | top 0x%llX->0x%llX %s | slots %d B %s | gt %s",
                 out->ok ? "OK" : "FAIL", out->load_rax, out->func_tt, out->ret_tt, out->ret_num, expect,
                 out->top_before, out->top_after, out->stack_restored ? "restaurado" : "ALTERADO",
                 out->window_bytes, out->slots_restored == 1 ? "intactos" : (out->slots_restored == 0 ? "ALTERADOS" : "nao lidos"),
                 out->gt_intact == 1 ? "intacta" : (out->gt_intact == 0 ? "ALTERADA" : "nao lida"));
                     out->ms = GetTickCount64() - t0;
                         printf("MEASURE lv: %s (%llu ms)\n", out->status, out->ms);
                         VirtualFreeEx(e->hp, page, 0, MEM_RELEASE);
                         free(win_before);
                         return out->ok;
                     }

                     // ================= oraculo de dependencia de jogador =================
// Por que a tabela de CONSTANTES e nao o texto: "LocalPlayer" pode estar num comentario, num nome de
// variavel local ou numa string que nunca vira chave de servico. O compilador so' materializa o
// identificador na string table quando ele e' usado como constante (chave/valor), e o corpo de cada
// proto referencia essa string por INDICE. Ler o blob cru e' a unica forma de ver a mesma coisa que
// a VM veria, sem executar nada.
#define LD_MAX_STR 4096
static const char* LD_KEYS[] = { "Players", "LocalPlayer", "Character", "PlayerGui" };
#define LD_NKEYS (int)(sizeof(LD_KEYS) / sizeof(LD_KEYS[0]))

struct LdReader { const unsigned char* b; int len; int i; int err; };
static int ld_byte(LdReader* r) {
    if (r->i >= r->len) { r->err = 1; return 0; }
    return r->b[r->i++];
}
static unsigned long long ld_varint(LdReader* r) {
    unsigned long long v = 0; int sh = 0;
    for (;;) {
        if (r->i >= r->len || sh > 63) { r->err = 1; return 0; }
        unsigned char c = r->b[r->i++];
        v |= (unsigned long long)(c & 0x7F) << sh;
        if (!(c & 0x80)) return v;
        sh += 7;
    }
}
static unsigned int ld_u32(LdReader* r) {
    if (r->i + 4 > r->len) { r->err = 1; return 0; }
    unsigned int v = (unsigned)r->b[r->i] | ((unsigned)r->b[r->i + 1] << 8) |
                     ((unsigned)r->b[r->i + 2] << 16) | ((unsigned)r->b[r->i + 3] << 24);
    r->i += 4; return v;
}

// ---- estado do Wave Runtime (registro em memoria do loader; a chave real vive na lua_State) ----
static LxAnchor g_anchor[LX_ANCHOR_MAX];
void lx_wave_anchor_set_proto(unsigned long long L, unsigned long long place_id, unsigned long long proto) {
    for (int i = 0; i < LX_ANCHOR_MAX; i++)
        if (g_anchor[i].used && g_anchor[i].L == L && g_anchor[i].place_id == place_id) { g_anchor[i].proto = proto; return; }
}
unsigned long long lx_wave_anchor_current(unsigned long long L, unsigned long long place_id) {
    for (int i = 0; i < LX_ANCHOR_MAX; i++)
        if (g_anchor[i].used && g_anchor[i].L == L && g_anchor[i].place_id == place_id) return g_anchor[i].proto;
    return 0;
}

// ================== WAVE RUNTIME: ancoragem contra GC + resolucao de modulos ==================
// O "anchor" e' a chave `_hv1_anchors` na lua_State: cada entrada guarda o ponteiro do Proto do
// chunk e o place_id da sessao. O monitor (100 ms) le' a chave; se o Proto sumiu (GC), re-injeta o
// MESMO blob daquele place_id. As funcoes de leitura/escrita da tabela vivem no caminho de producao
// (lx_wave_anchor_probe/restore abaixo usam os helpers de memoria do projeto); na bancada o monitor e'
// exercitado com o MESMO laco e callbacks que simulam o GC, para o laco ser medido sem VM real.
//
// O resolver de modulos: o chunk principal e' varrido por constantes de string "_hv1_modules.<nome>";
// cada nome e' casado com um blob PRE-COMPILADO (namespace _hv1_modules) e o par (nome -> blob) entra
// no mapa de modulos antes da execucao, de modo que `require("_hv1_modules.x")` resolve sem I/O.

int lx_wave_anchor_register(unsigned long long L, unsigned long long proto, unsigned long long place_id) {
    // Registro em memoria do processo do loader: a chave logica e' (L, place_id). Em producao o mesmo
    // par e' escrito na tabela `_hv1_anchors` do estado; aqui mantemos o registro que o monitor le'.
    int slot = -1;
    for (int i = 0; i < LX_ANCHOR_MAX; i++) {
        if (g_anchor[i].used && g_anchor[i].L == L && g_anchor[i].place_id == place_id) { slot = i; break; }
        if (!g_anchor[i].used && slot < 0) slot = i;
    }
    if (slot < 0) return 0;
    g_anchor[slot].used = 1; g_anchor[slot].L = L; g_anchor[slot].place_id = place_id;
    g_anchor[slot].proto = proto; g_anchor[slot].reinjections = 0;
    printf("MEASURE anchor: registrado L=0x%llX place=%llu proto=0x%llX slot=%d\n", L, place_id, proto, slot);
    return 1;
}

int lx_wave_anchor_verify(unsigned long long L, unsigned long long place_id, unsigned long long* proto_out) {
    for (int i = 0; i < LX_ANCHOR_MAX; i++) {
        if (!g_anchor[i].used || g_anchor[i].L != L || g_anchor[i].place_id != place_id) continue;
        if (proto_out) *proto_out = g_anchor[i].proto;
        return g_anchor[i].proto != 0;
    }
    if (proto_out) *proto_out = 0;
    return 0;
}

// ================== SAFE-MODE: leitura/escrita guardada (sem AV no alvo) ==================
// Nenhuma leitura "crua" em ponteiro de jogo. Antes de cada ReadProcessMemory/WriteProcessMemory o
// intervalo e' validado com VirtualQueryEx: tem de estar COMMIT e sem PAGE_NOACCESS/PAGE_GUARD. Se nao
// estiver, devolve "safe null" e registra MEMORY_FAULT com a VA e o OFFSET exatos — o processo do loader
// e o do alvo continuam vivos.
int g_sm_faults = 0;
int g_sm_reads = 0;
int g_sm_writes = 0;

const char* sm_fault_name(DWORD code) {
    switch (code) {
        case 0: return "NONE";
        case 1: return "UNMAPPED";       // VirtualQuery falhou / sem regiao
        case 2: return "NOT_COMMITTED";  // MEM_RESERVE sem commit
        case 3: return "NOACCESS";       // PAGE_NOACCESS / PAGE_GUARD
        case 4: return "READ_FAILED";    // RPM falhou mesmo com a regiao valida
        case 5: return "SHORT_READ";
        case 6: return "WRITE_FAILED";
        default: return "?";
    }
}

// Verifica se [va, va+n) e' legivel. Devolve 0 quando ok, ou o codigo da falha.
static DWORD sm_check_span(HANDLE hp, unsigned long long va, size_t n, unsigned long long* bad_va, size_t* bad_len) {
    unsigned long long cur = va, end = va + n;
    if (!va || end < va) { if (bad_va) *bad_va = va; if (bad_len) *bad_len = n; return 1; }
    while (cur < end) {
        MEMORY_BASIC_INFORMATION mbi; memset(&mbi, 0, sizeof(mbi));
        if (!VirtualQueryEx(hp, (LPCVOID)(ULONG_PTR)cur, &mbi, sizeof(mbi))) {
            if (bad_va) *bad_va = cur; if (bad_len) *bad_len = (size_t)(end - cur); return 1;
        }
        unsigned long long b0 = (unsigned long long)(ULONG_PTR)mbi.BaseAddress, rs = (unsigned long long)mbi.RegionSize;
        if (!rs) { if (bad_va) *bad_va = cur; if (bad_len) *bad_len = (size_t)(end - cur); return 1; }
        if (mbi.State != MEM_COMMIT) { if (bad_va) *bad_va = cur; if (bad_len) *bad_len = (size_t)((b0 + rs) - cur); return 2; }
        if ((mbi.Protect & PAGE_NOACCESS) || (mbi.Protect & PAGE_GUARD)) {
            if (bad_va) *bad_va = cur; if (bad_len) *bad_len = (size_t)((b0 + rs) - cur); return 3;
        }
        if (b0 + rs <= cur) break;
        cur = b0 + rs;
    }
    return 0;
}

int sm_read(HANDLE hp, unsigned long long va, void* dst, size_t n, SmFault* f) {
    if (f) { memset(f, 0, sizeof(*f)); f->va = va; }
    unsigned long long bad = 0; size_t badlen = 0;
    DWORD why = sm_check_span(hp, va, n, &bad, &badlen);
    if (why) {
        g_sm_faults++;
        if (f) { f->code = (int)why; f->off = (bad >= va) ? (bad - va) : 0; f->bad_va = bad; f->len = badlen;
                 snprintf(f->why, sizeof(f->why), "MEMORY_FAULT %s va=0x%llX off=+0x%llX len=%llu",
                          sm_fault_name(why), va, (unsigned long long)f->off, (unsigned long long)badlen); }
        printf("MEASURE safemode: MEMORY_FAULT %s va=0x%llX off=+0x%llX (leitura de %llu B negada)\n",
               sm_fault_name(why), va, (unsigned long long)((bad >= va) ? (bad - va) : 0), (unsigned long long)n);
        memset(dst, 0, n);                       // safe null
        return 0;
    }
    SIZE_T got = 0;
    g_sm_reads++;
    if (!ReadProcessMemory(hp, (LPCVOID)(ULONG_PTR)va, dst, n, &got) || got != n) {
        g_sm_faults++;
        if (f) { f->code = 4; f->off = (unsigned long long)(n - got); f->bad_va = va + got; f->len = n - got;
                 snprintf(f->why, sizeof(f->why), "MEMORY_FAULT READ_FAILED va=0x%llX off=+0x%llX", va, (unsigned long long)(n - got)); }
        printf("MEASURE safemode: MEMORY_FAULT READ_FAILED va=0x%llX off=+0x%llX\n", va, (unsigned long long)(n - got));
        memset(dst, 0, n);
        return 0;
    }
    return 1;
}

int sm_write(HANDLE hp, unsigned long long va, const void* src, size_t n, SmFault* f) {
    if (f) { memset(f, 0, sizeof(*f)); f->va = va; }
    unsigned long long bad = 0; size_t badlen = 0;
    DWORD why = sm_check_span(hp, va, n, &bad, &badlen);
    if (why) {
        g_sm_faults++;
        if (f) { f->code = (int)why; f->off = (bad >= va) ? (bad - va) : 0; f->bad_va = bad; f->len = badlen;
                 snprintf(f->why, sizeof(f->why), "MEMORY_FAULT(wr) %s va=0x%llX off=+0x%llX", sm_fault_name(why), va, (unsigned long long)f->off); }
        printf("MEASURE safemode: MEMORY_FAULT(wr) %s va=0x%llX off=+0x%llX\n",
               sm_fault_name(why), va, (unsigned long long)((bad >= va) ? (bad - va) : 0));
        return 0;
    }
    SIZE_T done = 0;
    g_sm_writes++;
    if (!WriteProcessMemory(hp, (void*)(ULONG_PTR)va, src, n, &done) || done != n) {
        g_sm_faults++;
        if (f) { f->code = 6; f->off = (unsigned long long)(n - done); f->bad_va = va + done;
                 snprintf(f->why, sizeof(f->why), "MEMORY_FAULT(wr) WRITE_FAILED va=0x%llX off=+0x%llX", va, (unsigned long long)(n - done)); }
        printf("MEASURE safemode: MEMORY_FAULT(wr) WRITE_FAILED va=0x%llX off=+0x%llX\n", va, (unsigned long long)(n - done));
        return 0;
    }
    return 1;
}

// Cadeia de ponteiros: cada salto e' guardado; o relatorio diz em QUAL offset a cadeia quebrou.
int sm_read_chain(HANDLE hp, unsigned long long base, const unsigned int* offs, int n,
                  unsigned long long* out, SmFault* f) {
    unsigned long long cur = base;
    for (int i = 0; i < n; i++) {
        unsigned long long next = 0;
        if (!sm_read(hp, cur + offs[i], &next, 8, f)) {
            if (f) snprintf(f->why, sizeof(f->why), "%s (salto %d/%d, off +0x%X)", f->why, i + 1, n, offs[i]);
            printf("MEASURE safemode: cadeia quebrou no salto %d/%d (+0x%X) a partir de 0x%llX\n", i + 1, n, offs[i], base);
            return 0;
        }
        if (next < 0x10000 || next > 0x7FFFFFFFFFFFULL) {
            g_sm_faults++;
            if (f) { f->code = 7; f->off = offs[i]; f->bad_va = next;
                     snprintf(f->why, sizeof(f->why), "MEMORY_FAULT PTR_IMPLAUSIVEL salto %d/%d (+0x%X) valor=0x%llX",
                              i + 1, n, offs[i], next); }
            printf("MEASURE safemode: ponteiro implausivel no salto %d/%d (+0x%X) = 0x%llX\n", i + 1, n, offs[i], next);
            return 0;
        }
        cur = next;
    }
    if (out) *out = cur;
    return 1;
}

// ================== INJECTION SCHEDULER (janela limpa) ==================
// Injeta SO' num frame em que o host nao esta' dentro de callback de frame: o chamador publica
// frame_busy(); o scheduler espera a janela, com teto de frames e backoff de 1 ms (nunca Sleep cego de
// centenas de ms). Se o teto estourar, NAO injeta (fail-closed) e publica quantos frames ficaram ocupados.
int po_inject_scheduled(int (*frame_busy)(void*), void* ctx, int max_frames,
                        int (*do_inject)(void*), PoInjectScheduler* st) {
    memset(st, 0, sizeof(*st));
    unsigned long long t0 = GetTickCount64();
    for (int i = 0; i < max_frames; i++) {
        st->attempts++;
        st->frames_seen++;
        if (frame_busy && frame_busy(ctx)) { st->busy_skips++; Sleep(1); continue; }
        st->window_frame = i;
        if (do_inject) st->injected = do_inject(ctx) ? 1 : 0;
        st->waited_ms = GetTickCount64() - t0;
        printf("MEASURE inject: janela limpa no frame %d (pulos=%d espera=%llu ms) injetado=%d\n",
               i, st->busy_skips, st->waited_ms, st->injected);
        return st->injected;
    }
    st->waited_ms = GetTickCount64() - t0;
    printf("MEASURE inject: NENHUMA janela limpa em %d frames (pulos=%d) -> nao injeta (fail-closed)\n",
           max_frames, st->busy_skips);
    return 0;
}
// ================== BURST-FREE WRITING (coerencia temporal) ==================
// Escrita fatiada com orcamento por burst e pausa curta entre bursts: o objetivo medivel aqui e'
// NAO monopolizar a CPU do host em blocos grandes (um WriteProcessMemory de centenas de KB segura o
// loader e provoca stall), e sim distribuir as escritas em fatias com folga. NAO e' mascaramento para
// escapar de scanner: e' controle de rajada, medido por bursts/bytes/gaps.
int po_burst_free_write(HANDLE hp, unsigned long long va, const unsigned char* src, size_t len,
                        int chunk, int gap_us, PoBurstReport* out) {
    memset(out, 0, sizeof(*out));
    out->chunk = chunk; out->gap_us = gap_us; out->len = len;
    if (!hp || !src || !len || chunk <= 0) { snprintf(out->why, sizeof(out->why), "parametros"); return 0; }
    LARGE_INTEGER fr, q0, q1; QueryPerformanceFrequency(&fr); QueryPerformanceCounter(&q0);
    size_t off = 0;
    while (off < len) {
        size_t n = ((len - off) < (size_t)chunk) ? (len - off) : (size_t)chunk;
        SmFault f;
        LARGE_INTEGER bq0, bq1; QueryPerformanceCounter(&bq0);
        if (!sm_write(hp, va + off, src + off, n, &f)) {
            snprintf(out->why, sizeof(out->why), "burst %d falhou: %s", out->bursts, f.why);
            printf("MEASURE burst: %s\n", out->why);
            return 0;
        }
        QueryPerformanceCounter(&bq1);
        long long bus = (bq1.QuadPart - bq0.QuadPart) * 1000000LL / fr.QuadPart;
        out->bursts++; out->bytes_written += n;
        if (n > out->max_burst) out->max_burst = n;
        if ((int)bus > out->max_burst_us) out->max_burst_us = (int)bus;
        out->total_us += (unsigned long long)bus;
        off += n;
        if (off < len && gap_us > 0) {
            if (gap_us >= 1000) Sleep((DWORD)(gap_us / 1000));
            else { LARGE_INTEGER f0, f1, fr; QueryPerformanceFrequency(&fr); QueryPerformanceCounter(&f0);
                   do { QueryPerformanceCounter(&f1); } while (((f1.QuadPart - f0.QuadPart) * 1000000LL / fr.QuadPart) < gap_us); }
            out->gaps_total_us += gap_us;
        }
    }
    QueryPerformanceCounter(&q1);
    out->total_us += (unsigned long long)((q1.QuadPart - q0.QuadPart) * 1000000LL / fr.QuadPart);
    out->total_ms = out->total_us / 1000;
    out->ok = 1;
    snprintf(out->why, sizeof(out->why),
             "bursts=%d bytes=%llu max_burst=%llu max_burst_us=%d gap=%dus total=%llu us",
             out->bursts, (unsigned long long)out->bytes_written, (unsigned long long)out->max_burst,
             out->max_burst_us, gap_us, out->total_us);
    printf("MEASURE burst: %s\n", out->why);
    return 1;
}
// ================== PAGE-ALIGNED WRITING (higiene do host) ==================
// Escrita de bloco grande em chunks de 4 KB cujas fronteiras absolutas caem em pagina (a primeira
// escrita cobre so' o "head" ate' o proximo limite de pagina; a ultima e' o "tail"). Evita sequencias
// de escrita cruzando paginas (page fault storm) e reporta:
//   - chunks alinhados / head / tail (bytes),
//   - quantos chunks atravessam uma cache line de 64 B (risco de false sharing),
//   - PageFaultCount do ALVO antes/depois (GetProcessMemoryInfo).
int po_write_page_aligned(HANDLE hp, DWORD pid, unsigned long long va, const unsigned char* src, size_t len,
                          int gap_us, PoAlignedReport* out) {
    memset(out, 0, sizeof(*out));
    out->len = len;
    if (!hp || !src || !len) { snprintf(out->why, sizeof(out->why), "parametros"); return 0; }
    PROCESS_MEMORY_COUNTERS_EX pmc; memset(&pmc, 0, sizeof(pmc));
    HANDLE tp = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_VM_READ, FALSE, pid);
    if (tp) { GetProcessMemoryInfo(tp, (PROCESS_MEMORY_COUNTERS*)&pmc, sizeof(pmc)); }
    out->faults_before = pmc.PageFaultCount;
    size_t off = 0;
    unsigned long long cur = va;
    while (off < len) {
        unsigned long long page_left = 0x1000 - (cur & 0xFFF);
        size_t n = (size_t)((len - off) < page_left ? (len - off) : page_left);
        // todo chunk comeca numa fronteira de pagina, exceto o head (primeiro pedaco da escrita)
        int is_head = (off == 0 && (cur & 0xFFF));
        SmFault f;
        if (!sm_write(hp, cur, src + off, n, &f)) {
            snprintf(out->why, sizeof(out->why), "chunk %d falhou: %s", out->chunks, f.why);
            printf("MEASURE aligned: %s\n", out->why);
            if (tp) CloseHandle(tp);
            return 0;
        }
        out->chunks++;
        if (is_head) out->head_bytes = (int)n;
        // false sharing = chunk que COMECA ou TERMINA fora de uma linha de 64 B (borda parcial).
        // Todo chunk de 4 KB "atravessa" 64 linhas por definicao — contar isso nao diria nada.
        if ((cur & 63) || (n & 63)) out->line_crossing++;
        if (!is_head && (cur & 0xFFF)) out->page_misaligned++;
        off += n; cur += n;
        if (off < len && gap_us > 0) {
            if (gap_us >= 1000) Sleep((DWORD)(gap_us / 1000));
            else { LARGE_INTEGER q0, q1, fr; QueryPerformanceFrequency(&fr); QueryPerformanceCounter(&q0);
                   do { QueryPerformanceCounter(&q1); } while (((q1.QuadPart - q0.QuadPart) * 1000000LL / fr.QuadPart) < gap_us); }
        }
    }
    out->tail_bytes = (int)(len - out->head_bytes - (unsigned long long)(out->chunks > 2 ? (out->chunks - 2) * 0x1000 : 0));
    if (out->tail_bytes < 0) out->tail_bytes = 0;
    if (tp) {
        PROCESS_MEMORY_COUNTERS_EX pmc2; memset(&pmc2, 0, sizeof(pmc2));
        GetProcessMemoryInfo(tp, (PROCESS_MEMORY_COUNTERS*)&pmc2, sizeof(pmc2));
        out->faults_after = pmc2.PageFaultCount;
        CloseHandle(tp);
    }
    out->faults_delta = (out->faults_after >= out->faults_before) ? (out->faults_after - out->faults_before) : 0;
    out->ok = 1;
    snprintf(out->why, sizeof(out->why),
             "chunks=%d (head=%d B, tail=%d B) page_misaligned=%d line_crossing=%d faults=%llu (antes=%llu depois=%llu)",
             out->chunks, out->head_bytes, out->tail_bytes, out->page_misaligned, out->line_crossing,
             (unsigned long long)out->faults_delta, (unsigned long long)out->faults_before,
             (unsigned long long)out->faults_after);
    printf("MEASURE aligned: %s\n", out->why);
    return 1;
}
int lx_wave_anchor_reset(unsigned long long place_id) {
    int n = 0;
    for (int i = 0; i < LX_ANCHOR_MAX; i++)
        if (g_anchor[i].used && g_anchor[i].place_id == place_id) { g_anchor[i].used = 0; g_anchor[i].proto = 0; n++; }
    if (n) printf("MEASURE anchor: %d ancora(s) do place %llu limpas (mudanca de mundo)\n", n, place_id);
    return n;
}

int lx_wave_module_scan(const unsigned char* blob, int len, LxModuleBlob* mods, int nmods, int* sites_out) {
    int sites = 0, bound = 0;
    const char* key = "_hv1_modules.";
    size_t klen = strlen(key);
    if (!blob || len <= 0) { if (sites_out) *sites_out = 0; return 0; }
    for (int i = 0; i + (int)klen < len; i++) {
        if (memcmp(blob + i, key, klen)) continue;
        sites++;
        char name[48] = {0};
        size_t j = 0;
        for (int k = i + (int)klen; k < len && j < sizeof(name) - 1; k++, j++) {
            unsigned char c = blob[k];
            if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_')) break;
            name[j] = (char)c;
        }
        name[j] = 0;
        for (int m = 0; m < nmods; m++) {
            if (!mods[m].len) continue;
            if (strcmp(mods[m].name, name)) continue;
            if (!mods[m].bound) { mods[m].bound = 1; bound++; }
            printf("MEASURE module: require(\"%s%s\") -> blob %d B (bound=%d)\n", key, name, mods[m].len, mods[m].bound);
            break;
        }
    }
    if (sites_out) *sites_out = sites;
    return bound;
}

// Monitor: N ticks de `interval_ms`. probe() devolve o Proto vivo (0 = coletado); reinject() re-injeta o
// blob e devolve o novo Proto. Mede: estabilidade do ponteiro, quantos GCs foram vistos e re-injecoes.
int lx_wave_monitor(unsigned long long L, unsigned long long place_id, int ticks, int interval_ms,
                    unsigned long long (*probe)(void*), int (*reinject)(void*), void* ctx,
                    int (*gc_event)(void*), LxWaveReport* out) {
    memset(out, 0, sizeof(*out));
    out->place_id = place_id; out->ticks = ticks; out->monitor_ms = interval_ms;
    unsigned long long proto = 0;
    if (!lx_wave_anchor_verify(L, place_id, &proto)) {
        snprintf(out->why, sizeof(out->why), "sem ancora registrada para place=%llu", place_id);
        return 0;
    }
    out->proto_ptr_first = proto;
    out->anchors_registered = 1;
    for (int t = 0; t < ticks; t++) {
        if (gc_event && gc_event(ctx)) {            // bancada: simula a GC derrubando o Proto
            out->gc_events++;
            lx_wave_anchor_set_proto(L, place_id, 0);
        }
        unsigned long long live = probe ? probe(ctx) : lx_wave_anchor_current(L, place_id);
        if (!live) {
            if (!reinject || !reinject(ctx)) {
                snprintf(out->why, sizeof(out->why), "reinjecao falhou no tick %d", t);
                out->proto_ptr = 0;
                return 0;
            }
            live = lx_wave_anchor_current(L, place_id);
            out->reinjections++;
            printf("MEASURE anchor: tick %d -> Proto coletado, RE-INJETADO 0x%llX\n", t, live);
        } else {
            out->stable_ticks++;
        }
        out->proto_ptr = live;
        if (interval_ms > 0) Sleep((DWORD)interval_ms);
    }
    out->anchors_alive = (out->proto_ptr != 0) ? 1 : 0;
    snprintf(out->why, sizeof(out->why),
             "plot=%llu ticks=%d estaveis=%d gc=%d reinjecoes=%d proto=0x%llX%s",
             place_id, ticks, out->stable_ticks, out->gc_events, out->reinjections, out->proto_ptr,
             out->proto_ptr == out->proto_ptr_first ? " (mesmo ponteiro)" : " (ponteiro mudou na reinjecao)");
    printf("MEASURE wave: %s\n", out->why);
    return out->anchors_alive;
}int lx_check_player_dependency(const unsigned char* blob, int len, LdScanReport* out) {
    memset(out, 0, sizeof(*out));
    unsigned long long t0 = GetTickCount64();
    LARGE_INTEGER f, c0, c1; QueryPerformanceFrequency(&f); QueryPerformanceCounter(&c0);
    if (!blob || len < 3) { out->dep = -1; out->parse_error = 1; out->us = 0; return -1; }
    LdReader r; r.b = blob; r.len = len; r.i = 0; r.err = 0;
    (void)ld_byte(&r);                       // version
    (void)ld_byte(&r);                       // typesversion
    unsigned long long nstr = ld_varint(&r);
    if (r.err || nstr > 1000000ULL) { out->dep = -1; out->parse_error = 1; return -1; }
    // (1) string table: os bytes crus, para comparar com as chaves
    struct { const unsigned char* p; unsigned long long n; } str[LD_MAX_STR];
    unsigned long long nstr_keep = nstr < LD_MAX_STR ? nstr : LD_MAX_STR;
    for (unsigned long long k = 0; k < nstr; k++) {
        unsigned long long ln = ld_varint(&r);
        if (r.err || ln > (unsigned long long)(r.len - r.i)) { out->dep = -1; out->parse_error = 1; return -1; }
        if (k < nstr_keep) { str[k].p = r.b + r.i; str[k].n = ln; }
        r.i += (int)ln;
    }
    out->strings = (unsigned)nstr;
    for (unsigned long long k = 0; k < nstr_keep; k++) {
        for (int j = 0; j < LD_NKEYS; j++) {
            if (str[k].n == strlen(LD_KEYS[j]) && !memcmp(str[k].p, LD_KEYS[j], str[k].n)) {
                if (out->n_keys < 8) {
                    size_t used = strlen(out->keys);
                    snprintf(out->keys + used, sizeof(out->keys) - used, "%s%s",
                             used ? "," : "", LD_KEYS[j]);
                    out->n_keys++;
                }
                out->dep = 1;
            }
        }
    }
    // (2) mesmo sem casar na string table, o censo das CONSTANTES e' o que da' o "varri N" honesto:
    // percorre o mapa de userdata, os protos e as constantes de cada proto.
    while (!r.err) {                          // userdata type map
        int idx = ld_byte(&r);
        if (r.err || idx == 0) break;
        (void)ld_varint(&r);
    }
    unsigned long long nfunc = ld_varint(&r);
    if (r.err || nfunc > 100000ULL) { out->dep = -1; out->parse_error = 1; return -1; }
    for (unsigned long long fi = 0; fi < nfunc && !r.err; fi++) {
        unsigned long long sz = ld_varint(&r);
        if (r.err || sz > (unsigned long long)(r.len - r.i)) { out->dep = -1; out->parse_error = 1; return -1; }
        int end = r.i + (int)sz;
        (void)ld_byte(&r); (void)ld_byte(&r); (void)ld_byte(&r); (void)ld_byte(&r); (void)ld_byte(&r);
        unsigned long long tin = ld_varint(&r);
        if (!r.err) r.i += (int)tin;
        unsigned long long ninsn = ld_varint(&r);
        if (!r.err) r.i += (int)(ninsn * 4);
        unsigned long long nk = ld_varint(&r);
        if (r.err || nk > 1000000ULL) { out->dep = -1; out->parse_error = 1; return -1; }
        for (unsigned long long ci = 0; ci < nk && !r.err; ci++) {
            int t = ld_byte(&r);
            out->consts++;
            switch (t) {
            case 0: break;                                   // NIL
            case 1: (void)ld_byte(&r); break;                // BOOLEAN
            case 2: r.i += 8; break;                         // NUMBER
            case 3: {                                        // STRING (indice) -- ja' casado acima
                unsigned long long si = ld_varint(&r);
                if (!r.err && si >= 1 && si <= nstr_keep) {
                    for (int j = 0; j < LD_NKEYS; j++) {
                        if (str[si - 1].n == strlen(LD_KEYS[j]) && !memcmp(str[si - 1].p, LD_KEYS[j], str[si - 1].n)) {
                            out->dep = 1;                        // confirma pela constante, nao so' pela tabela
                        }
                    }
                }
                break;
            }
            case 4: (void)ld_u32(&r); break;                 // IMPORT
            case 5: case 8: {                                // TABLE / TABLE_WITH_CONSTANTS
                unsigned long long n = ld_varint(&r);
                if (n > 1000000ULL) { r.err = 1; break; }
                for (unsigned long long e = 0; e < n && !r.err; e++) {
                    (void)ld_varint(&r);
                    if (t == 8) (void)ld_u32(&r);
                }
                break;
            }
            case 6: (void)ld_varint(&r); break;               // CLOSURE (proto id)
            case 7: r.i += 16; break;                         // VECTOR (4 floats)
            case 9: (void)ld_byte(&r); (void)ld_varint(&r); break;   // INTEGER
            case 10: (void)ld_varint(&r); break;              // CLASS_SHAPE
            default: r.err = 1; break;
            }
        }
        unsigned long long np = ld_varint(&r);
        if (!r.err) r.i += (int)(np * 4);
        r.i = end;                                        // debug (nome/linhas/upvals): fora do alvo
    }
    QueryPerformanceCounter(&c1);
    out->us = (unsigned long long)(((c1.QuadPart - c0.QuadPart) * 1000000ULL) /
                                   (f.QuadPart ? f.QuadPart : 1));
    if (r.err) { out->dep = -1; out->parse_error = 1; }
    if (out->keys[0] == 0) snprintf(out->keys, sizeof(out->keys), "%s", out->dep == 1 ? "?" : "-");
    printf("MEASURE dep: dep=%d parse_error=%d keys=\"%s\" strings=%u consts=%u %llu us (blob %d B)\n",
           out->dep, out->parse_error, out->keys, out->strings, out->consts, out->us, len);
    (void)t0;
    return out->dep;
}
                     int lx_run_blob_file(RcEngine* e, unsigned long long L, unsigned long long load_va,
                                          unsigned long long fcall_va, const char* blob_path, double expect,
                                          int win_cap, LvReport* out) {
                         if (out) memset(out, 0, sizeof(*out));
                         if (!blob_path || !blob_path[0]) {
                             if (out) { out->attempted = 1; snprintf(out->status, sizeof(out->status), "FAIL sem caminho de blob"); }
                             return 0;
                         }
                         FILE* f = fopen(blob_path, "rb");
                         if (!f) {
                             if (out) { out->attempted = 1;
                                 snprintf(out->status, sizeof(out->status), "FAIL blob %s ilegivel", blob_path); }
                             printf("MEASURE lv: FAIL blob %s ilegivel\n", blob_path);
                             return 0;
                         }
                         static unsigned char blob[0x10000];
                         size_t n = fread(blob, 1, sizeof(blob), f);
                                                  fclose(f);
                                                  printf("MEASURE lv: blob %s %zu B\n", blob_path, n);
                                                  return lx_validate_luau_load_internal(e, L, load_va, fcall_va, blob, (int)n, expect, win_cap, out);
                                              }

                         // ================= oraculo de CONCATENACAO (string montada em runtime) =================
                         // "Lo" .. "calPlayer" nao existe na string table como chave: existem duas constantes parciais e uma
                         // instrucao LOP_CONCAT. Aqui o blob e' lido NO NIVEL DO BYTECODE com rastreador de registradores por
                         // proto: LOADK/MOVE alimentam o registrador com a constante, qualquer outra escrita o invalida, e no
                         // LOP_CONCAT os registradores B..B+C-1 sao unidos. Se o resultado for uma chave, e' dependencia.
                         // Opcodes do Luau pinado (C:\hv\luau, build 745): LOP_LOADK=5, LOP_MOVE=6, LOP_LOADKX=66, LOP_CONCAT=49.
                         #define LD_MAX_REG  256
                         #define LD_MAX_CODE 65536

                         static int ld_key_index(const char* s) {
                             for (int j = 0; j < LD_NKEYS; j++) if (!strcmp(s, LD_KEYS[j])) return j;
                             return -1;
                         }

                         int lx_check_concat_dependency(const unsigned char* blob, int len, LdConcatReport* out) {
                             memset(out, 0, sizeof(*out));
                             LARGE_INTEGER f, c0, c1; QueryPerformanceFrequency(&f); QueryPerformanceCounter(&c0);
                             if (!blob || len < 3) { out->dep = -1; out->parse_error = 1; return -1; }
                             LdReader r; r.b = blob; r.len = len; r.i = 0; r.err = 0;
                             (void)ld_byte(&r); (void)ld_byte(&r);
                             unsigned long long nstr = ld_varint(&r);
                             if (r.err || nstr > 1000000ULL) { out->dep = -1; out->parse_error = 1; return -1; }
                             struct { const unsigned char* p; unsigned long long n; } str[LD_MAX_STR];
                             unsigned long long keep = nstr < LD_MAX_STR ? nstr : LD_MAX_STR;
                             for (unsigned long long k = 0; k < nstr; k++) {
                                 unsigned long long ln = ld_varint(&r);
                                 if (r.err || ln > (unsigned long long)(r.len - r.i)) { out->dep = -1; out->parse_error = 1; return -1; }
                                 if (k < keep) { str[k].p = r.b + r.i; str[k].n = ln; }
                                 r.i += (int)ln;
                             }
                             while (!r.err) { int idx = ld_byte(&r); if (r.err || idx == 0) break; (void)ld_varint(&r); }
                             unsigned long long nfunc = ld_varint(&r);
                             if (r.err || nfunc > 100000ULL) { out->dep = -1; out->parse_error = 1; return -1; }
                             static unsigned int code[LD_MAX_CODE];
                             static const char* reg[LD_MAX_REG];
                             static char regbuf[LD_MAX_REG][64];
                             for (unsigned long long fi = 0; fi < nfunc && !r.err; fi++) {
                                 unsigned long long sz = ld_varint(&r);
                                 if (r.err || sz > (unsigned long long)(r.len - r.i)) { out->dep = -1; out->parse_error = 1; return -1; }
                                 int end = r.i + (int)sz;
                                 (void)ld_byte(&r); (void)ld_byte(&r); (void)ld_byte(&r); (void)ld_byte(&r); (void)ld_byte(&r);
                                 unsigned long long tin = ld_varint(&r);
                                 if (!r.err) r.i += (int)tin;
                                 unsigned long long ninsn = ld_varint(&r);
                                 if (r.err || ninsn > LD_MAX_CODE) { out->dep = -1; out->parse_error = 1; return -1; }
                                 for (unsigned long long k = 0; k < ninsn && !r.err; k++) code[k] = ld_u32(&r);
                                 unsigned long long nk = ld_varint(&r);
                                 if (r.err || nk > 1000000ULL) { out->dep = -1; out->parse_error = 1; return -1; }
                                 static const unsigned char* kstrp[4096];
                                 static unsigned long long kstrn[4096];
                                 unsigned long long nk_keep = nk < 4096 ? nk : 4096;
                                 for (unsigned long long ci = 0; ci < nk && !r.err; ci++) {
                                     int t = ld_byte(&r);
                                     if (t == 3) {                                   // STRING
                                         unsigned long long si = ld_varint(&r);
                                         if (!r.err && si >= 1 && si <= keep && ci < nk_keep) { kstrp[ci] = str[si - 1].p; kstrn[ci] = str[si - 1].n; }
                                     } else if (t == 1) (void)ld_byte(&r);
                                     else if (t == 2) r.i += 8;
                                     else if (t == 4) (void)ld_u32(&r);
                                     else if (t == 5 || t == 8) {
                                         unsigned long long n = ld_varint(&r);
                                         if (n > 1000000ULL) { r.err = 1; break; }
                                         for (unsigned long long e = 0; e < n && !r.err; e++) { (void)ld_varint(&r); if (t == 8) (void)ld_u32(&r); }
                                     } else if (t == 6) (void)ld_varint(&r);
                                     else if (t == 7) r.i += 16;
                                     else if (t == 9) { (void)ld_byte(&r); (void)ld_varint(&r); }
                                     else if (t == 10) (void)ld_varint(&r);
                                     else if (t != 0) { r.err = 1; break; }
                                 }
                                 unsigned long long np = ld_varint(&r);
                                 if (!r.err) r.i += (int)(np * 4);
                                 r.i = end;

                                 // O blob do CLIENTE tem o byte de opcode codificado (RBX_ENCODE_OP = kOpLookup[op*227]).
                                         // Luau tem 96 opcodes (0..95), entao um byte > 95 so' pode ser opcode codificado: deteccao
                                         // por dominio, nao por flag do chamador (a mesma rotina serve para o blob cru e o do cliente).
                                         int encoded = 0;
                                         for (unsigned long long k = 0; k < ninsn; k++) if ((code[k] & 0xFF) > 95) { encoded = 1; break; }
                                         if (encoded && fi == 0) printf("MEASURE concat: opcodes CODIFICADOS (decodificando com kOpDecode)\n");
                                         for (int i = 0; i < LD_MAX_REG; i++) reg[i] = NULL;
                                         for (unsigned long long k = 0; k < ninsn; k++) {
                                             unsigned int w = code[k];
                                             int rawop = (int)(w & 0xFF);
                                             int op = encoded ? (int)RBX_DECODE_OP(rawop) : rawop;
                                     int A = (int)((w >> 8) & 0xFF);
            int B = (int)((w >> 16) & 0xFF), C = (int)((w >> 24) & 0xFF);
                                     if (op == 5) {                                  // LOADK A D(const)
                                         unsigned int kidx = (w >> 16) & 0xFFFF;
                                         if (A < LD_MAX_REG) {
                                             if (kidx < nk_keep && kstrp[kidx] && kstrn[kidx] < sizeof(regbuf[0])) {
                                                 memcpy(regbuf[A], kstrp[kidx], (size_t)kstrn[kidx]);
                                                 regbuf[A][kstrn[kidx]] = 0;
                                                 reg[A] = regbuf[A];
                                             } else reg[A] = NULL;
                                         }
                                     } else if (op == 6) {                           // MOVE A B
                                         if (A < LD_MAX_REG) reg[A] = (B < LD_MAX_REG) ? reg[B] : NULL;
                                     } else if (op == 49) {                          // CONCAT A B C
                                         out->sites++;
                                         size_t need = 0; int all_known = 1;
                                         for (int i = 0; i < C; i++) {
                                             int rb = B + i;
                                             if (rb >= LD_MAX_REG || !reg[rb]) { all_known = 0; break; }
                                             need += strlen(reg[rb]);
                                         }
                                         if (all_known && need > 0 && need < 256) {
                                             char joined[256]; joined[0] = 0;
                                             for (int i = 0; i < C; i++) strcat(joined, reg[B + i]);
                                             int ki = ld_key_index(joined);
                                             if (ki >= 0) {
                                                 out->dep = 1; out->matched_sites++;
                                                 size_t used = strlen(out->keys);
                                                 snprintf(out->keys + used, sizeof(out->keys) - used, "%sconcat:%s",
                                                          used ? "," : "", LD_KEYS[ki]);
                                             }
                                             if (A < LD_MAX_REG && strlen(joined) < sizeof(regbuf[0])) {
                                                 memcpy(regbuf[A], joined, strlen(joined) + 1); reg[A] = regbuf[A];
                                             }
                                         } else if (A < LD_MAX_REG) reg[A] = NULL;
                                     } else if (op == 66) {                          // LOADKX: indice vem em AUX
                                         if (A < LD_MAX_REG) reg[A] = NULL;          // conservador: AUX nao e' seguido
                                     } else if (A < LD_MAX_REG && op != 22) {        // RETURN nao escreve registrador
                                         reg[A] = NULL;
                                     }
                                 }
                             }
                             QueryPerformanceCounter(&c1);
                             out->us = (unsigned long long)(((c1.QuadPart - c0.QuadPart) * 1000000ULL) / (f.QuadPart ? f.QuadPart : 1));
                             if (r.err) { out->dep = -1; out->parse_error = 1; }
                             if (!out->keys[0]) snprintf(out->keys, sizeof(out->keys), "%s", out->dep == 1 ? "?" : "-");
                             printf("MEASURE concat: dep=%d parse_error=%d sites=%d matched=%d keys=\"%s\" %llu us (blob %d B)\n",
                                    out->dep, out->parse_error, out->sites, out->matched_sites, out->keys, out->us, len);
                             return out->dep;
                         }