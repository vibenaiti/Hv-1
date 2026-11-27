// rcm_vmlua.cpp — VM Lua SINTÉTICA para provar o caminho de diagnóstico do validador sem Roblox.
//
// Por que existe: medir "candidato INVALID" só tem valor se o instrumento que classifica for
// exercitado nos TRÊS desfechos possíveis. Com o cliente fora do ar, a única forma honesta é um
// alvo de controle que imite o que o validador consome do Lua:
//
//   lua_State fake : tt=9 @+0x00, L->top @+0x68, gt @+0x78 (mesmos offsets medidos no cliente)
//   gt (LuaTable)  : tt=6 @+0x00, lsizenode @+0x05, node @+0x28 (layout medido)
//   nós de 0x20    : TValue(valor) @+0x00, TValue(chave) @+0x10; chave string tt=5 -> TString
//   TString        : tt @+0x00, len @+0x14, data @+0x18 (layout medido)
//
// Três "candidatos" com desfechos distintos:
//   fake_pcall_ok    -> devolve 0 e escreve string no slot do resultado   (esperado: VALID)
//   fake_pcall_status-> devolve 7 (LUA_ERRRUN) sem escrever nada          (esperado: INVALID/RAX)
//   fake_pcall_fault -> provoca AV                                        (esperado: INVALID/EXCECAO)
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "rcm_vmlua.h"

static unsigned char* g_page = NULL;       // bloco unico: tabela, strings, pilha, L
static unsigned long long g_base = 0;
static unsigned long long g_result_ts = 0;   // TString do resultado (alocada por fake_ts)

#define OFF_TABLE   0x0000
#define OFF_NODES   0x0400
#define OFF_STR     0x0800
#define OFF_STACK   0x1000
#define OFF_L       0x1800
#define OFF_RESULT  0x0900                  // TString do resultado
// ---- hierarquia falsa DataModel -> Players -> LocalPlayer (controle POSITIVO do CENSUS_VALIDATION)
#define OFF_DM      0x2000
#define OFF_PLAYERS 0x2200
#define OFF_LP      0x2400
#define OFF_VEC_DM  0x2600
#define OFF_VEC_PL  0x2620
#define OFF_ARR_DM  0x2680                  // array de ponteiros de filhos do DM
#define OFF_ARR_PL  0x26A0
#define OFF_CD_DM   0x2700
#define OFF_CD_PL   0x2740
#define OFF_STR_DM  0x2800
#define OFF_STR_PL  0x2840
#define OFF_STR_LP  0x2880
#define OFF_WS      0x2A00
#define OFF_RS      0x2C00
#define OFF_STR_WS  0x2E00
#define OFF_STR_RS  0x2E40
#define OFF_CD_WS   0x2E80
#define OFF_CD_RS   0x2EC0
#define OFF_VEC_EMPTY 0x26C0                 // vetor vazio compartilhado (servicos sem filhos na fixture)

static unsigned long long fake_ts(const char* s) {
    // TString sintetica: tt=5, len, data. Sem hash (nao entra na string table).
    static unsigned long long at = OFF_STR;
    unsigned char* p = g_page + at;
    size_t n = strlen(s);
    memset(p, 0, 0x18 + n + 1);
    p[0] = 5;
    memcpy(p + 0x14, &n, 4);
    memcpy(p + 0x18, s, n);
    unsigned long long va = g_base + at;
    at += (0x18 + n + 8) & ~7ULL;
    return va;
}

static void put_tv(unsigned char* at, unsigned long long ptr, int tt) {
    memcpy(at, &ptr, 8);
    int z = 0; memcpy(at + 8, &z, 4);
    memcpy(at + 0x0C, &tt, 4);
}

// assinatura de lua_pcall: (L, nargs, nresults, errfunc)
static unsigned long long fake_chunk(unsigned long long L, int nargs, int nresults, int errfunc);
static unsigned long long fake_loadstring(unsigned long long L, int nargs, int nresults, int errfunc);

// "typeof"(game) -> string "Instance"
static unsigned long long fake_typeof(unsigned long long L, int nargs, int nresults, int errfunc) {
    (void)nresults; (void)errfunc;
    unsigned long long* top = (unsigned long long*)(ULONG_PTR)(L + 0x68);
    unsigned long long t = *top;
    unsigned char* funcslot = (unsigned char*)(ULONG_PTR)(t - (unsigned long long)(nargs + 1) * 16);
    put_tv(funcslot, g_result_ts, 5);           // string "Instance"
    memset(funcslot + 16, 0, 16);
    *top = t - 16;                              // 1 resultado
    return 0;
}

// lua_pcall emulado: DISPACHA para a funcao que esta' no slot (tt=7). Sem isso o teste nao
// exercita o caminho real "pcall(loadstring, fonte)" -- a 1a versao devolvia string fixa e o
// SnippetExecutor corretamente recusou (ret1_tt=5 em vez de 7).
static unsigned long long fake_pcall_ok(unsigned long long L, int nargs, int nresults, int errfunc) {
    unsigned long long* top = (unsigned long long*)(ULONG_PTR)(L + 0x68);
    unsigned long long t = *top;
    // slot da funcao = top - (nargs+1)*16 (semantica de lua_pcall). Fixar em t-32 (BUG da 1a
    // versao) funcionava com nargs=1 e quebrava com nargs=0 -- o chunk chamado com 0 args voltou
    // rax=4 porque lia lixo como "funcao".
    unsigned char* funcslot = (unsigned char*)(ULONG_PTR)(t - (unsigned long long)(nargs + 1) * 16);
    unsigned long long fn = 0; int tt = -1;
    memcpy(&fn, funcslot, 8); memcpy(&tt, funcslot + 0x0C, 4);
    if (tt != 7 || !fn) return 4;               // LUA_ERRRUN seria o caso "nao e' funcao"
    typedef unsigned long long (*Pfn)(unsigned long long, int, int, int);
    return ((Pfn)(ULONG_PTR)fn)(L, nargs, nresults, errfunc);
}

static unsigned long long fake_pcall_status(unsigned long long L, int a, int b, int c) {
    (void)L; (void)a; (void)b; (void)c;
    return 7;                                   // LUA_ERRRUN, sem resultado
}

// "loadstring": recebe a string fabricada na pilha e devolve (funcao, nil) — 2 resultados
static unsigned long long fake_loadstring(unsigned long long L, int nargs, int nresults, int errfunc) {
    (void)nresults; (void)errfunc;
    unsigned long long* top = (unsigned long long*)(ULONG_PTR)(L + 0x68);
    unsigned long long t = *top;
    unsigned char* slot = (unsigned char*)(ULONG_PTR)(t - (unsigned long long)(nargs + 1) * 16);
    put_tv(slot, (unsigned long long)(ULONG_PTR)fake_chunk, 7);      // 1o resultado: funcao
    put_tv(slot + 16, 0, 0);                                        // 2o: nil
    *top = t - 32 + 32;
    return 0;
}

// chunk compilado: escreve o numero 1.0 como resultado e devolve LUA_OK
static unsigned long long fake_chunk(unsigned long long L, int nargs, int nresults, int errfunc) {
    (void)nresults; (void)errfunc;
    unsigned long long* top = (unsigned long long*)(ULONG_PTR)(L + 0x68);
    unsigned long long t = *top;
    unsigned char* slot = (unsigned char*)(ULONG_PTR)(t - (unsigned long long)(nargs + 1) * 16);
    memset(slot, 0, 16);
    double one = 1.0; memcpy(slot, &one, 8);
    int tt = 3; memcpy(slot + 0x0C, &tt, 4);                        // LUA_TNUMBER
    *top = t - 16 + 16;
    return 0;
}

// Fixture para a validação sintética: "luau_load" de 5 argumentos. Se o shim de 5 args estiver
// certo, env chega 0 e os bytes do blob chegam intactos; a função empurrada devolve 42.
static unsigned long long fake_chunk42(unsigned long long L, int nargs, int nresults, int errfunc) {
    (void)nresults; (void)errfunc;
    unsigned long long* top = (unsigned long long*)(ULONG_PTR)(L + 0x68);
    unsigned long long t = *top;
    unsigned char* slot = (unsigned char*)(ULONG_PTR)(t - (unsigned long long)(nargs + 1) * 16);
    memset(slot, 0, 16);
    double v = 42.0; memcpy(slot, &v, 8);
    int tt = 3; memcpy(slot + 0x0C, &tt, 4);
    *top = t - 16;
    return 0;
}
static unsigned long long fake_luau_load5(unsigned long long L, const char* name, const char* data,
                                          unsigned long long size, unsigned long long env) {
    (void)name;
    if (env != 0) return 7;                                  // env != 0 => o shim esta' errado                                  // env != 0 => o shim esta' errado
    if (!size || !data || (unsigned char)data[0] != 0x0D) return 8;   // nao parece bytecode do cliente
    unsigned long long* top = (unsigned long long*)(ULONG_PTR)(L + 0x68);
    unsigned long long t = *top;
    put_tv((unsigned char*)(ULONG_PTR)t, (unsigned long long)(ULONG_PTR)fake_chunk42, 7);
    *top = t + 16;                                            // luau_load empurra a funcao
    return 0;
}

// f_call sintético: assinatura real f_call(L, void* ud) -> void, com CallS{ StkId func; int nresults }.
// O nargs é deduzido pela identidade da função (só no teste): loadstring consome 1 arg, o chunk 0.
static unsigned long long fake_f_call(unsigned long long L, unsigned long long ud, int a, int b) {
    (void)a; (void)b;
    unsigned long long stkid = 0; int nres = 0;
    memcpy(&stkid, (void*)(ULONG_PTR)ud, 8);          // CallS.func = slot do TValue (StkId)
    memcpy(&nres, (void*)(ULONG_PTR)(ud + 8), 4);     // nresults
    if (!stkid) return 0;
    // O slot guarda um TValue{ptr,tt}; a função é o `ptr`, não o endereço do slot. Ler o slot como
    // se fosse código (1ª versão) matava a vítima — o teste pegou.
    unsigned long long fn = 0; int tt = -1;
    memcpy(&fn, (void*)(ULONG_PTR)stkid, 8);
    memcpy(&tt, (void*)(ULONG_PTR)(stkid + 0x0C), 4);
    if (tt != 7 || !fn) return 0;
    typedef unsigned long long (*Pfn)(unsigned long long, int, int, int);
    int nargs = (fn == (unsigned long long)(ULONG_PTR)fake_loadstring) ? 1 : 0;
    ((Pfn)(ULONG_PTR)fn)(L, nargs, nres, 0);
    return 0;
}

static unsigned long long fake_pcall_fault(unsigned long long L, int a, int b, int c) {
    (void)L; (void)a; (void)b; (void)c;
    *(volatile unsigned long long*)(ULONG_PTR)0 = 1;
    return 0;
}

// std::string sintetica da MSVC: len em +0x10; len < 16 => bytes inline em +0x00; senao o primeiro
// qword e' PONTEIRO para o heap (mesma regra do cliente). A 1a versao truncava em 15 chars e
// "ReplicatedStorage" virava "ReplicatedStora" — a fixture mentia sobre a propria classe.
static void fake_msvc_str_at(unsigned long long off, const char* s) {
    unsigned char* p = g_page + off;
    size_t n = strlen(s);
    memset(p, 0, 0x40);
    if (n < 16) {
        memcpy(p, s, n);
    } else {
        unsigned long long data = g_base + off + 0x100;      // area de dados ao lado da cabeca
        memcpy(p, &data, 8);
        memset(g_page + off + 0x100, 0, 0x40);
        memcpy(g_page + off + 0x100, s, n);
    }
    unsigned long long len = n;
    memcpy(p + 0x10, &len, 8);
}

// Instancia sintetica: classe em +0x18 (ponteiro para ClassDescriptor), nome em +0x68
// (ponteiro para std::string) e filhos em +0x70 (ponteiro para {start,end,cap}).
static void fake_inst_at(unsigned long long off, unsigned long long cd_off, unsigned long long str_off,
                         unsigned long long vec_off) {
    unsigned char* p = g_page + off;
    memset(p, 0, 0x100);
    unsigned long long cd = g_base + cd_off, sp = g_base + str_off, vp = g_base + vec_off;
    memcpy(p + 0x18, &cd, 8);
    memcpy(p + 0x68, &sp, 8);
    memcpy(p + 0x70, &vp, 8);
}

static void fake_vec_at(unsigned long long vec_off, unsigned long long arr_off, int n) {
    unsigned char* p = g_page + vec_off;
    memset(p, 0, 0x20);
    unsigned long long start = g_base + arr_off, end = start + (unsigned long long)n * 8;
    unsigned long long cap = end;
    memcpy(p, &start, 8); memcpy(p + 8, &end, 8); memcpy(p + 0x10, &cap, 8);
}

static void fake_cd_at(unsigned long long cd_off, unsigned long long str_off) {
    unsigned char* p = g_page + cd_off;
    memset(p, 0, 0x40);
    unsigned long long sp = g_base + str_off;
    memcpy(p + 0x08, &sp, 8);
}

// thread do "LocalPlayer tardio": popula pai e userId N ms depois do build, para exercitar o
// debounce de identidade de verdade (primeiro censo sem prova, segundo com prova).
struct LateLp { unsigned long long off_lp, pl, uid, delay; };
static DWORD WINAPI late_lp_thread(LPVOID p) {
    LateLp* x = (LateLp*)p;
    Sleep((DWORD)(x->delay > 60000 ? 60000 : x->delay));
    memcpy(g_page + x->off_lp + 0x40, &x->pl, 8);
    memcpy(g_page + x->off_lp + 0x48, &x->uid, 8);
    free(x);
    return 0;
}

int vmlua_build(VmLuaInfo* info) {
    g_page = (unsigned char*)VirtualAlloc(NULL, 0x4000, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!g_page) return 0;
    memset(g_page, 0, 0x4000);
    g_base = (unsigned long long)(ULONG_PTR)g_page;

    unsigned long long ts_typeof = fake_ts("typeof");
    unsigned long long ts_game = fake_ts("game");
    unsigned long long ts_result = fake_ts("Instance");

    // ---- hierarquia falsa: DataModel -> Players -> LocalPlayer (controle POSITIVO do censo).
    // O LocalPlayer leva o pai em +0x40 (unico qword da janela igual a Players) e um userId em +0x48.
    unsigned long long dm_va = g_base + OFF_DM, pl_va = g_base + OFF_PLAYERS, lp_va = g_base + OFF_LP;
        unsigned long long uid = 4242424242ULL;              // userId da sessao sintetica (usado no drift e no late-LP)
        {
        fake_msvc_str_at(OFF_STR_DM, "DataModel");
        fake_msvc_str_at(OFF_STR_PL, "Players");
        fake_msvc_str_at(OFF_STR_LP, "JogadorTeste");
        fake_cd_at(OFF_CD_DM, OFF_STR_DM);
        fake_cd_at(OFF_CD_PL, OFF_STR_PL);
        fake_inst_at(OFF_DM, OFF_CD_DM, OFF_STR_DM, OFF_VEC_DM);
        fake_inst_at(OFF_PLAYERS, OFF_CD_PL, OFF_STR_PL, OFF_VEC_PL);
        fake_inst_at(OFF_LP, OFF_CD_PL, OFF_STR_LP, OFF_VEC_PL);
        // classe do LocalPlayer tem de ser "Player": usa um CD proprio com esse nome
        fake_msvc_str_at(OFF_STR_LP + 0x20, "Player");
        fake_cd_at(OFF_CD_PL + 0x20, OFF_STR_LP + 0x20);
        unsigned long long cd_player = g_base + OFF_CD_PL + 0x20;
        memcpy(g_page + OFF_LP + 0x18, &cd_player, 8);
        // pai e userId — HV_DRIFT=N desloca os dois campos em N bytes (teste de tolerancia a drift:
        // o certificador por POSICAO falha, o certificador por CONTEUDO com janela tem de achar)
                {
                                    const char* dr = getenv("HV_DRIFT");
                                    int drift = (dr && atoi(dr) > 0) ? atoi(dr) : 0;
                                    if (drift > 32) drift = 32;
                                    memcpy(g_page + OFF_LP + 0x40 + drift, &pl_va, 8);
                                    memcpy(g_page + OFF_LP + 0x48 + drift, &uid, 8);
                                    if (drift) printf("VM-DRIFT=%d uid_off=0x%X parent_off=0x%X\n", drift, 0x48 + drift, 0x40 + drift);
                                }
        // placeId falso em DM+0x1A0 (valor distinto do log do cliente, para provar a fonte de memoria)
        unsigned long long fake_place = 987654321ULL;
        memcpy(g_page + OFF_DM + 0x1A0, &fake_place, 8);
        // vetores de filhos: DM tem 3 servicos (Players, Workspace, ReplicatedStorage)
                fake_vec_at(OFF_VEC_DM, OFF_ARR_DM, 3);
                fake_vec_at(OFF_VEC_PL, OFF_ARR_PL, 1);
                fake_vec_at(OFF_VEC_EMPTY, OFF_VEC_EMPTY + 0x10, 0);   // vazio (end>start exigido? nao p/ estes)
                {
                    unsigned long long ws_va = g_base + OFF_WS, rs_va = g_base + OFF_RS;
                    unsigned long long st = g_base + OFF_VEC_EMPTY + 0x10;
                    memcpy(g_page + OFF_VEC_EMPTY, &st, 8);
                    memcpy(g_page + OFF_VEC_EMPTY + 8, &st, 8);
                    fake_msvc_str_at(OFF_STR_WS, "Workspace");
                    fake_msvc_str_at(OFF_STR_RS, "ReplicatedStorage");
                    fake_cd_at(OFF_CD_WS, OFF_STR_WS);
                    fake_cd_at(OFF_CD_RS, OFF_STR_RS);
                    fake_inst_at(OFF_WS, OFF_CD_WS, OFF_STR_WS, OFF_VEC_EMPTY);
                    fake_inst_at(OFF_RS, OFF_CD_RS, OFF_STR_RS, OFF_VEC_EMPTY);
                    memcpy(g_page + OFF_ARR_DM, &pl_va, 8);        // [0] Players
                    memcpy(g_page + OFF_ARR_DM + 8, &ws_va, 8);    // [1] Workspace
                    memcpy(g_page + OFF_ARR_DM + 16, &rs_va, 8);   // [2] ReplicatedStorage
                }
                memcpy(g_page + OFF_ARR_PL, &lp_va, 8);      // Players -> LocalPlayer
                (void)dm_va;
                // "LocalPlayer tardio": HV_LATE_LP_MS=N apaga pai/userId agora e popula depois de N ms.
                const char* late = getenv("HV_LATE_LP_MS");
                if (late && atoi(late) > 0) {
                    memset(g_page + OFF_LP + 0x40, 0, 8);
                    memset(g_page + OFF_LP + 0x48, 0, 8);
                    LateLp* x = (LateLp*)malloc(sizeof(LateLp));
                    if (x) {
                        x->off_lp = OFF_LP; x->pl = pl_va; x->uid = uid; x->delay = (unsigned long long)atoi(late);
                        HANDLE th = CreateThread(NULL, 0, late_lp_thread, x, 0, NULL);
                        if (th) CloseHandle(th); else free(x);
                    }
                }
            }

    // ---- LuaTable (2^2 = 4 nos)
    unsigned char* tbl = g_page + OFF_TABLE;
    tbl[0] = 6;                 // tt = LUA_TTABLE
    tbl[5] = 2;                 // lsizenode
    unsigned long long nodeva = g_base + OFF_NODES;
    memcpy(tbl + 0x28, &nodeva, 8);

    unsigned char* nodes = g_page + OFF_NODES;
    put_tv(nodes + 0 * 0x20, (unsigned long long)(ULONG_PTR)fake_typeof, 7);        // valor "typeof"
    put_tv(nodes + 0 * 0x20 + 0x10, ts_typeof, 5);
    put_tv(nodes + 1 * 0x20, g_base + OFF_DM, 8);                                   // valor "game" -> DataModel falso
    put_tv(nodes + 1 * 0x20 + 0x10, ts_game, 5);
    unsigned long long ts_load = fake_ts("loadstring");
    put_tv(nodes + 2 * 0x20, (unsigned long long)(ULONG_PTR)fake_loadstring, 7);      // valor "loadstring"
    put_tv(nodes + 2 * 0x20 + 0x10, ts_load, 5);

    // ---- lua_State fake
    unsigned char* L = g_page + OFF_L;
    L[0] = 9;                                                  // tt = LUA_TTHREAD
    unsigned long long top = g_base + OFF_STACK;
    memcpy(L + 0x68, &top, 8);
    unsigned long long gt = g_base + OFF_TABLE;
    memcpy(L + 0x78, &gt, 8);

    info->l = g_base + OFF_L;
    info->gt = gt;
    info->stack = g_base + OFF_STACK;
    info->rva_ok = (unsigned long long)(ULONG_PTR)fake_pcall_ok - (unsigned long long)(ULONG_PTR)GetModuleHandleA(NULL);
    info->rva_status = (unsigned long long)(ULONG_PTR)fake_pcall_status - (unsigned long long)(ULONG_PTR)GetModuleHandleA(NULL);
    info->rva_fault = (unsigned long long)(ULONG_PTR)fake_pcall_fault - (unsigned long long)(ULONG_PTR)GetModuleHandleA(NULL);
    info->rva_loadstring = (unsigned long long)(ULONG_PTR)fake_loadstring - (unsigned long long)(ULONG_PTR)GetModuleHandleA(NULL);
    info->rva_chunk = (unsigned long long)(ULONG_PTR)fake_chunk - (unsigned long long)(ULONG_PTR)GetModuleHandleA(NULL);
    info->rva_f_call = (unsigned long long)(ULONG_PTR)fake_f_call - (unsigned long long)(ULONG_PTR)GetModuleHandleA(NULL);
    info->rva_load5 = (unsigned long long)(ULONG_PTR)fake_luau_load5 - (unsigned long long)(ULONG_PTR)GetModuleHandleA(NULL);
    g_result_ts = ts_result;
    return 1;
}