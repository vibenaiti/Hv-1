// rcm_selftest.cpp — prova o MOTOR de chamada remota (detour + guarda VEH + recover + leitura de
// RAX) num processo de CONTROLE, sem tocar no cliente. Dois modos:
//
//   rcm_selftest.exe --victim
//       roda um loop de mensagens (chama PeekMessageW, o mesmo ponto que o motor hooka) e imprime
//       os RVAs de tres funcoes de teste: soma4, fault (AV de proposito) e ret (constante).
//
//   rcm_selftest.exe <pid> <rva_soma4> <rva_fault> <rva_ret>
//       abre o motor no alvo, chama as tres e confere: soma4 == a+b+c+d, fault -> guarda apanha
//       (faulted=1, processo VIVO), ret == 0x1234. Exit 0 so' se os tres passarem.
//
// Por que existe: a validacao de candidato depende de o motor devolver RAX certo e de a guarda
// transformar uma excecao em "chamada falhou" sem matar o processo. Isso tem de estar provado
// num alvo onde o erro e' barato antes de encostar no cliente.
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "lua_candidate_validator.h"
#include "rcm_vmlua.h"
#include "snippet_executor.h"
#include "state_calibrator.h"
#include "tobject_mapper.h"
#include "pfunc_resolver.h"
#include "lua_executor.h"
#include "abi_fault_isolator.h"
#include "callinfo_fingerprinter.h"
#include "production_runner.h"
#include "luau_load_bridge.h"
#include "luau_bait.h"

// ---- callbacks do monitor do Wave Runtime (bancada: GC simulado nos ticks 3 e 7) ----
struct lx_wave_monitor_probe_ctx {
    unsigned long long L, place, proto;
    int tick;
    int gc_at[2];
};
static unsigned long long wave_probe(void* c) {
    lx_wave_monitor_probe_ctx* x = (lx_wave_monitor_probe_ctx*)c;
    return lx_wave_anchor_current(x->L, x->place);
}
static int wave_gc_event(void* c) {
    lx_wave_monitor_probe_ctx* x = (lx_wave_monitor_probe_ctx*)c;
    int hit = (x->tick == x->gc_at[0] || x->tick == x->gc_at[1]);
    x->tick++;
    return hit;
}
static int wave_reinject(void* c) {
    lx_wave_monitor_probe_ctx* x = (lx_wave_monitor_probe_ctx*)c;
    x->proto += 0x100;                                  // novo Proto depois da re-injecao
    lx_wave_anchor_set_proto(x->L, x->place, x->proto);
    return 1;
}

// ---- callbacks da Session State Machine (bancada) ----
struct fsm_ctx_t { unsigned long long place; int* rc; int* ri; };
static int fsm_recert(void* c) {
    fsm_ctx_t* x = (fsm_ctx_t*)c;
    (*(x->rc))++;
    return 1;                                   // re-certificacao OK no mundo novo
}
static int fsm_reinject(void* c) {
    fsm_ctx_t* x = (fsm_ctx_t*)c;
    (*(x->ri))++;
    return 1;                                   // Core Runtime re-injetado
}
static int fsm_clear(void* c) {
    (void)c;
    return 1;                                   // 1 ancora limpa (a do mundo antigo)
}

// ---- callbacks do scheduler de injecao (bancada: N frames ocupados e depois um limpo) ----
struct sched_ctx_t { int* busy; int injected; };
static int sched_busy(void* c) {
    sched_ctx_t* x = (sched_ctx_t*)c;
    if (*(x->busy) > 0) { (*(x->busy))--; return 1; }
    return 0;
}
static int sched_inject(void* c) {
    sched_ctx_t* x = (sched_ctx_t*)c;
    x->injected = 1;
    return 1;
}

static volatile long long g_calls = 0;

// Fixture de TESTE: os MESMOS 16 bytes do prólogo de luaD_throw, num objeto de dados deste alvo.
// Serve para exercitar a validação do cache de RVAs (que exige a AOB casando na RVA do cache) sem
// depender de um cliente Roblox vivo. Não é código: é dado lido por ReadProcessMemory.
// Fixture de TESTE 2: 32 bytes com o PERFIL CallS (lê [rdx] como ponteiro e [rdx+8] como inteiro),
// que é o que a validação do cache exige re-conferir. Dado, não código.
const unsigned char g_selftest_calls_profile[] = {
    0x48, 0x8B, 0x32,                    // mov rsi,[rdx]
    0x8B, 0x5A, 0x08,                    // mov ebx,[rdx+8]
    0x48, 0x8B, 0x02,                    // mov rax,[rdx]
    0xE9, 0x00, 0x00, 0x00, 0x00,        // jmp rel32
    0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90,
    0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90,
    0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90,
    0x90, 0x90, 0x90
};

const unsigned char g_selftest_anchor[16] = {
    0x48, 0x83, 0xEC, 0x58, 0x44, 0x8B, 0xC2, 0x48, 0x8B, 0xD1, 0x48, 0x8D, 0x4C, 0x24, 0x20, 0xE8
};
static volatile long long g_die_calls = 0;

// Função que mata o próprio processo na SEGUNDA chamada: é o teste controlado do caminho
// "alvo morreu durante a derivação" (a 1a chamada é a linha de base, a 2a é a 1a sonda).
__declspec(noinline) unsigned long long afi_die_fn(unsigned long long L, unsigned long long ci,
                                                  int a, int b) {
    (void)L; (void)ci; (void)a; (void)b;
    if (g_die_calls++ == 0) return 0;
    ExitProcess(0);
    return 0;
}

__declspec(noinline) unsigned long long soma4(unsigned long long a, unsigned long long b,
                                             unsigned long long c, unsigned long long d) {
    g_calls++;
    return a + b + c + d;
}
__declspec(noinline) unsigned long long fault(void) {
    g_calls++;
    *(volatile unsigned long long*)(ULONG_PTR)0 = 1;   // AV de proposito
    return 0;
}
__declspec(noinline) unsigned long long ret(void) {
    g_calls++;
    return 0x1234;
}

// Função de teste com ABI CONHECIDA: exige ponteiros válidos em ci+0x18 e ci+0x28.
// Serve para provar o isolador: ele tem de descobrir exatamente esses dois offsets e convergir.
__declspec(noinline) unsigned long long afi_test_fn(unsigned long long L, unsigned long long ci,
                                                    int a, int b) {
    (void)a; (void)b;
    volatile unsigned long long v = 0;
    v += *(volatile unsigned long long*)*(volatile unsigned long long*)(ci + 0x18);
    v += *(volatile unsigned long long*)*(volatile unsigned long long*)(ci + 0x28);
    (void)L; (void)v;
    return 0;                                  // chegou ao fim = ABI satisfeita
}

static LRESULT CALLBACK WndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_DESTROY) { PostQuitMessage(0); return 0; }
    return DefWindowProcA(h, m, w, l);
}

// alvo com VM Lua sintetica: exercita o caminho de diagnostico do validador sem cliente
static int vmvictim_mode(void) {
    // area de rascunho de 256 KB para testes de escrita fatiada (burst-free) e readback
    static void* g_scratch = NULL;
    g_scratch = VirtualAlloc(NULL, 0x40000, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    WNDCLASSA wc; memset(&wc, 0, sizeof(wc));
    wc.lpfnWndProc = WndProc; wc.hInstance = GetModuleHandleA(NULL); wc.lpszClassName = "RcmVmVictim";
    RegisterClassA(&wc);
    CreateWindowExA(0, "RcmVmVictim", "rcm vm victim", WS_OVERLAPPEDWINDOW, 0, 0, 320, 200, NULL, NULL, wc.hInstance, NULL);
    VmLuaInfo vi; memset(&vi, 0, sizeof(vi));
    if (!vmlua_build(&vi)) { printf("VMVICTIM=FAIL vmlua_build\n"); return 1; }
    printf("VMVICTIM pid=%lu L=0x%llX gt=0x%llX ok=0x%llX status=0x%llX fault=0x%llX fcall=0x%llX die=0x%llX anchor=0x%llX profile=0x%llX load5=0x%llX scratch=0x%llX\n",
               GetCurrentProcessId(), vi.l, vi.gt, vi.rva_ok, vi.rva_status, vi.rva_fault, vi.rva_f_call,
           (unsigned long long)(ULONG_PTR)afi_die_fn - (unsigned long long)(ULONG_PTR)GetModuleHandleA(NULL),
           (unsigned long long)(ULONG_PTR)g_selftest_anchor - (unsigned long long)(ULONG_PTR)GetModuleHandleA(NULL),
           (unsigned long long)(ULONG_PTR)g_selftest_calls_profile - (unsigned long long)(ULONG_PTR)GetModuleHandleA(NULL),
           vi.rva_load5, (unsigned long long)(ULONG_PTR)g_scratch);
    fflush(stdout);
    MSG msg;
    for (;;) {
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
        Sleep(1);
    }
    return 0;
}

static int victim_mode(void) {
    WNDCLASSA wc; memset(&wc, 0, sizeof(wc));
    wc.lpfnWndProc = WndProc; wc.hInstance = GetModuleHandleA(NULL); wc.lpszClassName = "RcmVictim";
    RegisterClassA(&wc);
    CreateWindowExA(0, "RcmVictim", "rcm victim", WS_OVERLAPPEDWINDOW, 0, 0, 320, 200, NULL, NULL, wc.hInstance, NULL);
    unsigned long long base = (unsigned long long)(ULONG_PTR)GetModuleHandleA(NULL);
    printf("VICTIM pid=%lu base=0x%llX soma4=0x%llX fault=0x%llX ret=0x%llX afi=0x%llX\n",
           GetCurrentProcessId(), base,
           (unsigned long long)(ULONG_PTR)soma4 - base,
           (unsigned long long)(ULONG_PTR)fault - base,
           (unsigned long long)(ULONG_PTR)ret - base,
           (unsigned long long)(ULONG_PTR)afi_test_fn - base);
    fflush(stdout);
    MSG msg;
    for (;;) {
        // PeekMessageW de proposito: PeekMessageA nao passa por PeekMessageW (medido: 0 hits com
        // A). O hook do motor e' no unico ponto gravavel, user32!PeekMessageW.
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
        if (g_calls) { /* prova de vida */ }
        Sleep(1);
    }
    return 0;
}

int main(int argc, char** argv) {
    setvbuf(stdout, NULL, _IONBF, 0);
    if (argc < 2) {
        printf("uso: rcm_selftest.exe --victim | rcm_selftest.exe <pid> <rva_soma4> <rva_fault> <rva_ret>\n");
        return 2;
    }
    if (!strcmp(argv[1], "--victim")) return victim_mode();
    if (!strcmp(argv[1], "--vm-victim")) return vmvictim_mode();

    // --sx-drive <pid> <L> <gt> <rva_candidato>  (usa o "loadstring" sintetico da VM)
    if (!strcmp(argv[1], "--sx-drive")) {
        DWORD vpid = argc > 2 ? (DWORD)strtoul(argv[2], NULL, 10) : 0;
        unsigned long long L = argc > 3 ? strtoull(argv[3], NULL, 0) : 0;
        unsigned long long gt = argc > 4 ? strtoull(argv[4], NULL, 0) : 0;
        unsigned long long cand = argc > 5 ? strtoull(argv[5], NULL, 0) : 0;
        RcEngine e;
        if (!rcm_open(&e, vpid, "rcm_selftest.exe")) { printf("SX=FAIL motor\n"); return 1; }
        SxReport sx; memset(&sx, 0, sizeof(sx));
        sx_execute_mod(&e, "rcm_selftest.exe", L, gt, e.base + cand,
                       "print(\"[DeepHat] Runtime Validation OK. Game: \" .. game:GetFullName());\nreturn 1;\n",
                       NULL, &sx);
        rcm_close(&e);
        int fails = 0;
        printf("SX=load_ok:%d ran:%d ret_tt:%d run_rax:%llu output=\"%s\" path=\"%s\"\n",
               sx.load_ok, sx.ran, sx.ret_tt, sx.run_rax, sx.test_output, sx.fallback);
        if (!sx.load_ok) { printf("SX=FAIL loadstring nao devolveu funcao\n"); fails++; }
        if (!sx.ran) { printf("SX=FAIL chunk nao executou\n"); fails++; }
        if (sx.ret_tt != 3) { printf("SX=FAIL retorno tt=%d (esperado 3=number)\n", sx.ret_tt); fails++; }
        printf("SX=%s\n", fails ? "FAIL" : "PASS");
        return fails ? 1 : 0;
    }

    // --afi-drive <pid> <L> <rva_fi> : deriva a ABI de uma função de ABI CONHECIDA (2 campos)
    if (!strcmp(argv[1], "--afi-drive")) {
        DWORD vpid = argc > 2 ? (DWORD)strtoul(argv[2], NULL, 10) : 0;
        unsigned long long L = argc > 3 ? strtoull(argv[3], NULL, 0) : 0;
        unsigned long long fi = argc > 4 ? strtoull(argv[4], NULL, 0) : 0;
        RcEngine e;
        if (!rcm_open(&e, vpid, "rcm_selftest.exe")) { printf("AFI=FAIL motor\n"); return 1; }
        CifLayout lay; memset(&lay, 0, sizeof(lay));
        unsigned long long ci = 0, cisz = 0;
        int fails = 0;
        if (!cif_alloc(&e, 0x100, &ci, &cisz)) { printf("AFI=FAIL alloc\n"); rcm_close(&e); return 1; }
        lay.ci_va = ci; lay.ci_size = cisz; lay.func_offset = -1;
        printf("AFI ci=0x%llX size=0x%llX fn=0x%llX\n", ci, cisz, e.base + fi);
        // envenena os dois campos que a função de teste exige: valor canônico porém NÃO mapeado,
        // para que a falha seja determinística e o endereço inacessível identifique o campo.
        unsigned long long poison = 0x0000DEADBEEF0000ULL;
        cif_set(&e, &lay, 0x18, poison, "poison(0x18)");
        cif_set(&e, &lay, 0x28, poison, "poison(0x28)");
        {   // leitura de conferência: sem isto, "o campo não foi envenenado" passa silencioso
            unsigned long long rb1 = 0, rb2 = 0; SIZE_T g = 0;
            ReadProcessMemory(e.hp, (void*)(ULONG_PTR)(ci + 0x18), &rb1, 8, &g);
            ReadProcessMemory(e.hp, (void*)(ULONG_PTR)(ci + 0x28), &rb2, 8, &g);
            printf("AFI poison_check ci+0x18=0x%llX ci+0x28=0x%llX (esperado 0x%llX)\n", rb1, rb2, poison);
        }
        lay.n = 0;                       // a lista acima é só preparação, não parte do layout
        AfiReport rep; memset(&rep, 0, sizeof(rep));
        int ok = afi_derive(&e, e.base + fi, L, ci, 2 /*rdx*/, L /*ponteiro válido*/, 5, &rep);
        printf("AFI iterations=%d derived=%d fills=%d rax=0x%llX %llu ms status=\"%s\"\n",
               rep.iterations, rep.derived, rep.n_fill, rep.rax_last, rep.ms, rep.status);
        for (int i = 0; i < rep.n_fill; i++)
            printf("AFI fill[%d] ci+0x%X = 0x%llX (%s)\n", i, rep.fill[i].offset, rep.fill[i].value, rep.fill[i].why);
        // verificação contra a ABI conhecida: tem de achar 0x18 e 0x28, nessa ordem
        if (!ok) { printf("AFI=FAIL derivacao\n"); fails++; }
        if (rep.n_fill != 2) { printf("AFI=FAIL esperava 2 preenchimentos, veio %d\n", rep.n_fill); fails++; }
        if (rep.n_fill >= 1 && rep.fill[0].offset != 0x18) { printf("AFI=FAIL 1o offset=%X\n", rep.fill[0].offset); fails++; }
        if (rep.n_fill >= 2 && rep.fill[1].offset != 0x28) { printf("AFI=FAIL 2o offset=%X\n", rep.fill[1].offset); fails++; }
        rcm_close(&e);
        printf("AFI=%s (%d falhas)\n", fails ? "FAIL" : "PASS", fails);
        return fails ? 1 : 0;
    }

    // --lx-drive <pid> <L> <gt> <rva_f_call> : exercita o LuaExecutor ponta a ponta
    if (!strcmp(argv[1], "--lx-drive")) {
        DWORD vpid = argc > 2 ? (DWORD)strtoul(argv[2], NULL, 10) : 0;
        unsigned long long L = argc > 3 ? strtoull(argv[3], NULL, 0) : 0;
        unsigned long long gt = argc > 4 ? strtoull(argv[4], NULL, 0) : 0;
        unsigned long long fc = argc > 5 ? strtoull(argv[5], NULL, 0) : 0;
        RcEngine e;
        if (!rcm_open(&e, vpid, "rcm_selftest.exe")) { printf("LX=FAIL motor\n"); return 1; }
        LxReport lx; memset(&lx, 0, sizeof(lx));
        lx_execute(&e, "rcm_selftest.exe", L, gt, e.base + fc,
                   "print(\"[DeepHat] Runtime Validation OK.\")\nreturn 1;\n", NULL, &lx);
        rcm_close(&e);
        int fails = 0;
        printf("LX=cal:%d loaded:%d ran:%d ret_tt:%d output=\"%s\" %llu ms\n",
               lx.cal_ok, lx.loaded, lx.ran, lx.ret_tt, lx.test_output, lx.ms);
        if (!lx.cal_ok) { printf("LX=FAIL calibracao\n"); fails++; }
        if (!lx.loaded) { printf("LX=FAIL loadstring nao devolveu funcao\n"); fails++; }
        if (!lx.ran || lx.ret_tt != 3) { printf("LX=FAIL chunk sem retorno numerico\n"); fails++; }
        printf("LX=%s\n", fails ? "FAIL" : "PASS");
        return fails ? 1 : 0;
    }

    // --afi-unit : decodificação pura (sem processo). Cada caso é um byte real de instrução
    // x64 com o acesso esperado; se o decode errar, o isolador atribui o offset errado.
    if (!strcmp(argv[1], "--afi-unit")) {
        struct Case {
            const char* name; unsigned char b[8]; int len; int base, index, scale;
            long long disp; int write; int riprel;
        } cases[] = {
            { "mov r10,[rdx+0x18]", {0x4C,0x8B,0x52,0x18}, 4, 2, -1, 1, 0x18, 0, 0 },
            { "mov rax,[rdx]",      {0x48,0x8B,0x02},      3, 2, -1, 1, 0,    0, 0 },
            { "mov rbx,[rdx+8]",    {0x48,0x8B,0x5A,0x08}, 4, 2, -1, 1, 8,    0, 0 },
            { "mov [rdx+0x20],rbx", {0x48,0x89,0x5A,0x20}, 4, 2, -1, 1, 0x20, 1, 0 },
            { "mov rax,[rdx+rax*8]",{0x48,0x8B,0x04,0xC2}, 4, 2, 0,  8, 0,    0, 0 },
            { "mov rax,[rip+0x10]", {0x48,0x8B,0x05,0x10,0,0,0}, 7, -1, -1, 1, 0x10, 0, 1 },
            { "mov eax,[rcx+0x10]", {0x8B,0x41,0x10},      3, 1, -1, 1, 0x10, 0, 0 },
        };
        int fails = 0;
        for (auto& c : cases) {
            AfiFault f; memset(&f, 0, sizeof(f));
            afi_decode(c.b, c.len, 0x1000, &f);
            int ok = (f.base_reg == c.base && f.index_reg == c.index && f.scale == c.scale &&
                      f.disp == c.disp && f.mem_write == c.write && f.is_rip_rel == c.riprel);
            printf("AFIU[%s] base=%d idx=%d scale=%d disp=0x%llX write=%d riprel=%d text=%s -> %s\n",
                   c.name, f.base_reg, f.index_reg, f.scale, (unsigned long long)f.disp,
                   f.mem_write, f.is_rip_rel, f.text, ok ? "PASS" : "FAIL");
            if (!ok) {
                printf("AFIU esperado base=%d idx=%d scale=%d disp=0x%llX write=%d riprel=%d\n",
                       c.base, c.index, c.scale, (unsigned long long)c.disp, c.write, c.riprel);
                fails++;
            }
        }
        printf("AFI-UNIT=%s (%d falhas de %d)\n", fails ? "FAIL" : "PASS", fails, (int)(sizeof(cases)/sizeof(cases[0])));
        return fails ? 1 : 0;
    }

    // --afi-death <pid> <L> <rva_fn> : o alvo MORRE na 1a sonda (afi_die_fn). O relatório tem de
    // preservar o que já foi medido, marcar target_dead e NÃO declarar offset derivado.
    if (!strcmp(argv[1], "--afi-death")) {
        DWORD vpid = argc > 2 ? (DWORD)strtoul(argv[2], NULL, 10) : 0;
        unsigned long long L = argc > 3 ? strtoull(argv[3], NULL, 0) : 0;
        unsigned long long rva = argc > 4 ? strtoull(argv[4], NULL, 0) : 0;
        RcEngine e;
        if (!rcm_open(&e, vpid, "rcm_selftest.exe")) { printf("AFI-DEATH=FAIL motor\n"); return 1; }
        CifLayout lay; memset(&lay, 0, sizeof(lay));
        unsigned long long ci = 0, cisz = 0;
        if (!cif_alloc(&e, 0x100, &ci, &cisz)) { printf("AFI-DEATH=FAIL alloc\n"); rcm_close(&e); return 1; }
        lay.ci_va = ci; lay.ci_size = cisz;
        cif_set(&e, &lay, 0x18, L, "ptr18");
        cif_set(&e, &lay, 0x28, L, "ptr28");
        AfiReport rep; memset(&rep, 0, sizeof(rep));
        int ok = afi_isolate(&e, e.base + rva, L, ci, 0x30, 0x80, 0x3Fu, &rep);
        printf("AFI-DEATH derived=%d target_dead=%d iter=%d probes=%d offsets=%d ms=%llu status=\"%s\"\n",
               rep.derived, rep.target_dead, rep.iterations, rep.n_probe, rep.n_derived_offsets,
               rep.ms, rep.status);
        for (int i = 0; i < rep.n_probe; i++)
            printf("AFI-DEATH probe[%d] +0x%X faulted=%d status=%d \"%s\"\n", i, rep.probe[i].offset,
                   rep.probe[i].faulted, rep.probe[i].status, rep.probe[i].attrib);
        rcm_close(&e);
        int fails = 0;
        if (!rep.target_dead) { printf("AFI-DEATH=FAIL alvo nao foi marcado como morto\n"); fails++; }
        if (ok || rep.derived) { printf("AFI-DEATH=FAIL derivou com alvo morto\n"); fails++; }
        if (rep.n_derived_offsets != 0) { printf("AFI-DEATH=FAIL inventou offset\n"); fails++; }
        printf("AFI-DEATH=%s (%d falhas)\n", fails ? "FAIL" : "PASS", fails);
        return fails ? 1 : 0;
    }

    // --prod-drive <pid> <L> <gt> <rva_f_call> [out.json] : exercita o ProductionRunner ponta a
    // ponta contra a VM sintetica (mesmo caminho: validar VM -> f_call -> isolar ABI -> executar).
    if (!strcmp(argv[1], "--prod-drive")) {
        DWORD vpid = argc > 2 ? (DWORD)strtoul(argv[2], NULL, 10) : 0;
        ProdOpts o; memset(&o, 0, sizeof(o));
        o.pid = vpid;
        o.module = "rcm_selftest.exe";
        o.state_va = argc > 3 ? strtoull(argv[3], NULL, 0) : 0;
        o.f_call_rva = argc > 5 ? strtoull(argv[5], NULL, 0) : 0;
        o.snippet = "print(\"[DeepHat] production ok\")\nreturn 1\n";
        o.out_json = argc > 6 ? argv[6] : "C:\\hv\\prod_control.json";
        o.armed = 1;
        o.derive_abi = 1;
        o.poison_mask = 1u;               // só ci+0x00 (o ponteiro de função)
        o.window = 0x80;
        o.use_pfunc_resolver = (o.f_call_rva == 0) ? 1 : 0;   // sem RVA: exercita o caminho XREF/pfunc
        o.fp_needle = getenv("HV_FP_NEEDLE");                // teste do classificador (default "typeof")
        o.local_place = argc > 7 ? argv[7] : NULL;           // fase LOCAL_BOOTSTRAP (probe read-only)
        // caminhos de cache no teste: variável vazia vira NULL (o runner aplica o default)
        {
            const char* e1 = getenv("HV_RVA_CACHE");
            const char* e2 = getenv("HV_STATE_CACHE");
            const char* e3 = getenv("HV_ABI_CACHE");
            o.rva_cache_path   = (e1 && e1[0]) ? e1 : NULL;
            o.state_cache_path = (e2 && e2[0]) ? e2 : NULL;
            o.abi_cache_path   = (e3 && e3[0]) ? e3 : NULL;
        }
        ProdReport r; memset(&r, 0, sizeof(r));
        int ok = prod_run(&o, &r);
        printf("PROD cal=%s build=%s hash=%s f_call=0x%llX fonte=%s fallback=%d abi=%s\n",
               r.cal_status, r.bd.version, r.bd.hash, r.f_call_rva, r.fcall_source, r.fallback_used,
               r.abi_derived ? "DERIVED" : "FAILED");
        printf("PROD status=%s error=%s abi=%s offsets=%d probes=%d exec=\"%s\" out=\"%s\" "
                       "alive=%d stack_intact=%d total=%llu ms\n",
                       r.status, r.error, r.abi_derived ? "DERIVED" : "FAILED", r.abi.n_derived_offsets,
                       r.abi.n_probe, r.lua_exec_status, r.test_output, r.target_alive,
                       r.abi.stack_intact, r.total_ms);
                if (o.local_place)
                    printf("PROD local_bootstrap attempted=%d status=%s ready=%d hits=%u/%u place_ok=%d why=\"%s\"\n",
                           r.lb.attempted, r.lb.status, r.lb.ready, r.lb.hits_ascii, r.lb.hits_utf16,
                           r.lb.place_file_ok, r.lb.why);
        printf("PROD=%s\n", ok ? "PASS" : "FAIL");
        return ok ? 0 : 1;
    }

    // --bridge-drive <pid> <L> <fcall_rva> <load5_rva> [blob.luac] : validação SEMÂNTICA offline —
    // carrega bytecode pelo shim de 5 args, executa pelo dispatcher e confere o retorno (42).
    if (!strcmp(argv[1], "--bridge-drive")) {
        DWORD vpid = argc > 2 ? (DWORD)strtoul(argv[2], NULL, 10) : 0;
        unsigned long long L = argc > 3 ? strtoull(argv[3], NULL, 0) : 0;
        unsigned long long fc = argc > 4 ? strtoull(argv[4], NULL, 0) : 0;
        unsigned long long ld = argc > 5 ? strtoull(argv[5], NULL, 0) : 0;
        const char* blobpath = argc > 6 ? argv[6] : "C:/hv/s42.luac";
        RcEngine e;
        if (!rcm_open(&e, vpid, "rcm_selftest.exe")) { printf("LB=FAIL motor\n"); return 1; }
        unsigned char blob[4096]; int blen = 0; unsigned long long dig = 0; char sha[80] = {0};
        if (!lb_load_blob_file(blobpath, blob, sizeof(blob), &blen, &dig, sha, sizeof(sha))) {
            printf("LB=FAIL blob %s ilegivel\n", blobpath); rcm_close(&e); return 1;
        }
        printf("LB blob=%s %d B digest=%s\n", blobpath, blen, sha);
        // shim de 5 args numa area livre da pagina de codigo do motor (o motor usa o inicio)
        unsigned long long shim = 0;
        if (!lb_emit_shim5(&e, e.code + 0xE00, e.base + ld, &shim)) { rcm_close(&e); return 1; }
        LbReport rep; memset(&rep, 0, sizeof(rep));
        int ok = lb_run_blob(&e, L, shim, e.base + fc, blob, blen, 42.0, &rep);
        rcm_close(&e);
        printf("LB load_rax=%llu tt_funcao=%d call_rax=%llu ret_tt=%d valor=%g pilha=%d %llu ms\n",
               rep.load_rax, rep.func_tt, rep.call_rax, rep.ret_tt, rep.ret_num,
               rep.stack_restored, rep.ms);
        printf("LB status=\"%s\"\n", rep.status);
        int fails = 0;
        if (!rep.load_called || rep.load_rax != 0) { printf("LB=FAIL luau_load\n"); fails++; }
        if (rep.func_tt != 7) { printf("LB=FAIL luau_load nao empurrou funcao (tt=%d)\n", rep.func_tt); fails++; }
        if (rep.ret_tt != 3 || rep.ret_num != 42.0) { printf("LB=FAIL retorno tt=%d valor=%g\n", rep.ret_tt, rep.ret_num); fails++; }
        if (!rep.stack_restored) { printf("LB=FAIL pilha nao restaurada\n"); fails++; }
        printf("LB=%s (%d falhas)\n", fails ? "FAIL" : "PASS", fails);
        (void)ok;
        return fails ? 1 : 0;
    }

    // --pin-unit : classificação/agregação do modo PIN e o diff por página, com padrões conhecidos
    // (sem processo). Sem isto, um "0 páginas mudaram" seria indistinguível de um comparador quebrado.
    if (!strcmp(argv[1], "--pin-unit")) {
        int fails = 0;
        struct C { const char* name; int rb, ra, same; int want; } cases[] = {
            { "legivel/legivel/mesmos bytes",   1, 1, 1,  1 },
            { "legivel/legivel/conteudo mudou", 1, 1, 0,  0 },
            { "ficou legivel depois do bait",   0, 1, 0,  0 },
            { "perdeu legibilidade",            1, 0, 0,  0 },
            { "nunca legivel",                  0, 0, 0, -1 },
        };
        for (auto& c : cases) {
            int got = lbait_pin_classify(c.rb, c.ra, c.same);
            printf("PIN-UNIT[%s] cls=%d (esperado %d)\n", c.name, got, c.want);
            if (got != c.want) fails++;
        }
        struct A { const char* name; int cls0, cls1, cls2; unsigned changed; int want; } aggs[] = {
            { "3 alvos pinned, 0 pagina mudou",  1, 1, 1, 0,  1 },
            { "1 alvo nao provado",              1, 1, 0, 0,  0 },
            { "pagina mudou invalida o pin",     1, 1, 1, 2,  0 },
            { "nenhum legivel",                 -1,-1,-1, 0, -1 },
        };
        for (auto& a : aggs) {
            int cl[3] = { a.cls0, a.cls1, a.cls2 };
            int got = lbait_pin_aggregate(3, cl, a.changed);
            printf("PIN-UNIT[%s] veredito=%d (esperado %d)\n", a.name, got, a.want);
            if (got != a.want) fails++;
        }
        {   // diff: a=legivel(bom), b=idem; depois b com hash trocado, pagina 2 perdida, pagina 3 nova
            unsigned char pa[4] = {1,1,0,0}, pb[4] = {1,1,1,0}, pc[4] = {1,0,1,0};
            unsigned long long ha[4] = {0xA,0xB,0,0}, hb[4] = {0xA,0xB,0xC,0}, hc[4] = {0xA,0xB,0xC,0};
            LbaitPages A, B; memset(&A,0,sizeof(A)); memset(&B,0,sizeof(B));
            A.pages=4; A.present=pa; A.hash=ha;
            B.pages=4; B.present=pb; B.hash=hb;
            LbaitPinDelta d; lbait_pages_diff(&A,&B,&d);
            printf("PIN-UNIT[diff] estaveis=%u mudaram=%u novas=%u perdidas=%u (esperado 2/0/1/0)\n",
                   d.stable, d.changed, d.newly_readable, d.lost);
            if (!(d.stable==2 && d.changed==0 && d.newly_readable==1 && d.lost==0)) fails++;
            B.present=pc; B.hash=hc;
            lbait_pages_diff(&A,&B,&d);
            printf("PIN-UNIT[diff2] estaveis=%u mudaram=%u novas=%u perdidas=%u (esperado 1/0/1/1)\n",
                   d.stable, d.changed, d.newly_readable, d.lost);
            if (!(d.stable==1 && d.changed==0 && d.newly_readable==1 && d.lost==1)) fails++;
        }
        printf("PIN-UNIT=%s (%d falhas)\n", fails ? "FAIL" : "PASS", fails);
        return fails ? 1 : 0;
    }

    // --pin-drive <pid> <L> <fcall_rva> [rvas_csv] [bait.lua] : modo --pin no alvo de CONTROLE.
    // Prova a fiacao (censo -> bait -> censo -> veredito por alvo) com um .text legivel e estavel:
    // o esperado é PINNED, e um class=cru só aparece se a página do alvo não for legivel.
    if (!strcmp(argv[1], "--pin-drive")) {
        DWORD vpid = argc > 2 ? (DWORD)strtoul(argv[2], NULL, 10) : 0;
        unsigned long long L = argc > 3 ? strtoull(argv[3], NULL, 0) : 0;
        unsigned long long fc = argc > 4 ? strtoull(argv[4], NULL, 0) : 0;
        unsigned long long tg[4] = {0, 0, 0, 0}; int nt = 0;
        if (argc > 5) {
            char* t = argv[5];
            while (*t && nt < 4) { tg[nt++] = strtoull(t, &t, 0); if (*t == ',') t++; else break; }
        }
        char src[4096] = "return 1\n";
        if (argc > 6) {
            FILE* f = fopen(argv[6], "rb");
            if (f) { size_t n = fread(src, 1, sizeof(src) - 1, f); src[n] = 0; fclose(f); }
        }
        RcEngine e;
                if (!rcm_open(&e, vpid, "rcm_selftest.exe")) { printf("PIN=FAIL motor\n"); return 1; }
                LbaitReport rep; memset(&rep, 0, sizeof(rep));
        LbaitPinReport pin; memset(&pin, 0, sizeof(pin));
        lbait_pin_run(&e, "rcm_selftest.exe", L, e.base + fc, src, tg, nt, &rep, &pin);
        rcm_close(&e);
        printf("PIN bait=%d ret=%g tt=%d paginas=%u/%u bytes=%llu/%llu estaveis=%u mudaram=%u novas=%u perdidas=%u veredito=%d %llu ms\n",
               rep.bait_called, rep.bait_return, rep.ret_tt, pin.pages_before, pin.pages_after,
               pin.bytes_before, pin.bytes_after, pin.delta.stable, pin.delta.changed,
               pin.delta.newly_readable, pin.delta.lost, pin.verdict, pin.ms);
        printf("PIN status=\"%s\"\n", pin.status);
        int fails = 0;
        if (!rep.bait_called) { printf("PIN=FAIL chunk nao executou\n"); fails++; }
        if (pin.pages_before == 0 || pin.bytes_before == 0) { printf("PIN=FAIL censo vazio antes\n"); fails++; }
        if (pin.verdict < 0) { printf("PIN=FAIL nenhum alvo legivel\n"); fails++; }
        for (int i = 0; i < pin.n_targets; i++)
            if (pin.t[i].rva && pin.t[i].cls == -1) { printf("PIN=FAIL alvo[%d] nunca legivel\n", i); fails++; }
        printf("PIN=%s (%d falhas)\n", fails ? "FAIL" : "PASS", fails);
        return fails ? 1 : 0;
    }

    // --sem-drive <pid> <L> <fcall_rva> <load5_rva> [blob] [expect] : validação semântica offline
    // pelo caminho NOVO (lx_validate_luau_load_internal): exige o valor esperado + integridade de
    // topo/slots/gt. `expect` diferente do valor que o blob devolve tem de REPROVAR (controle).
    if (!strcmp(argv[1], "--sem-drive")) {
        DWORD vpid = argc > 2 ? (DWORD)strtoul(argv[2], NULL, 10) : 0;
        unsigned long long L = argc > 3 ? strtoull(argv[3], NULL, 0) : 0;
        unsigned long long fc = argc > 4 ? strtoull(argv[4], NULL, 0) : 0;
        unsigned long long ld = argc > 5 ? strtoull(argv[5], NULL, 0) : 0;
        const char* blobpath = argc > 6 ? argv[6] : "C:/hv/s42.luac";
                double expect = argc > 7 ? atof(argv[7]) : 42.0;
                int win_cap = argc > 8 ? atoi(argv[8]) : 0;          // 0 -> 0x40 (4 TValues)
        RcEngine e;
        if (!rcm_open(&e, vpid, "rcm_selftest.exe")) { printf("SEM=FAIL motor\n"); return 1; }
        unsigned char blob[4096]; int blen = 0;
        if (!lb_load_blob_file(blobpath, blob, sizeof(blob), &blen, NULL, NULL, 0)) {
            printf("SEM=FAIL blob %s ilegivel\n", blobpath); rcm_close(&e); return 1;
        }
        LvReport lv; memset(&lv, 0, sizeof(lv));
        int ok = lx_validate_luau_load_internal(&e, L, e.base + ld, e.base + fc, blob, blen, expect, win_cap, &lv);
                rcm_close(&e);
                printf("SEM ok=%d load_rax=%llu tt_funcao=%d ret_tt=%d valor=%g esperado=%g top=0x%llX/0x%llX "
                       "slots=%d janela=%dB(cap=%d) gt=%d %llu ms\n",
                       lv.ok, lv.load_rax, lv.func_tt, lv.ret_tt, lv.ret_num, lv.expect, lv.top_before,
                       lv.top_after, lv.slots_restored, lv.window_bytes, lv.window_cap, lv.gt_intact, lv.ms);
        printf("SEM status=\"%s\"\n", lv.status);
        if (ok) printf("SEM=PASS valor=%g topo=restaurado slots=1 gt=1\n", lv.ret_num);
        else printf("SEM=FAIL valor=%g esperado=%g topo=%d slots=%d gt=%d\n",
                    lv.ret_num, lv.expect, lv.stack_restored, lv.slots_restored, lv.gt_intact);
        return ok ? 0 : 1;
    }

    // --mem-census <pid> <module> [rvas_csv] : READ-ONLY. Censo por página duas vezes (800 ms de
    // intervalo) + varredura da string "LoadPlace" no .text vivo. Não escreve, não chama nada —
    // é o instrumento para medir o estado do cliente antes/depois de qualquer evento.
    if (!strcmp(argv[1], "--mem-census")) {
        DWORD vpid = argc > 2 ? (DWORD)strtoul(argv[2], NULL, 10) : 0;
        const char* mod = argc > 3 ? argv[3] : "RobloxPlayerBeta.exe";
        unsigned long long tg[4] = {0, 0, 0, 0}; int nt = 0;
        if (argc > 4) {
            char* t = argv[4];
            while (*t && nt < 4) { tg[nt++] = strtoull(t, &t, 0); if (*t == ',') t++; else break; }
        }
        LbaitPages pa, pb; memset(&pa, 0, sizeof(pa)); memset(&pb, 0, sizeof(pb));
        if (!lbait_pages_measure(vpid, mod, &pa)) { printf("CENSUS=FAIL antes: %s\n", pa.err); return 1; }
        LbaitPinDelta d;
        printf("CENSUS antes: paginas=%u legiveis_bytes=%u texto=0x%llX (%llu ms)\n",
               pa.pages, pa.bytes_read, pa.text_size, pa.ms);
        for (int i = 0; i < nt; i++) {
            if (!tg[i]) continue;
            int ok = 0;
            unsigned long long pg = tg[i] & ~0xFFFULL;
            unsigned long long h = lbait_range_hash(vpid, mod, pg, 0x1000, &ok);
            printf("CENSUS alvo[%d] rva=0x%llX pagina=0x%llX legivel=%d hash=0x%llX\n", i, tg[i], pg, ok, h);
        }
        Sleep(800);
        if (!lbait_pages_measure(vpid, mod, &pb)) { printf("CENSUS=FAIL depois: %s\n", pb.err); lbait_pages_free(&pa); return 1; }
        lbait_pages_diff(&pa, &pb, &d);
        printf("CENSUS depois: paginas=%u legiveis_bytes=%u estaveis=%u mudaram=%u novas=%u perdidas=%u\n",
               pb.pages, pb.bytes_read, d.stable, d.changed, d.newly_readable, d.lost);
        for (int i = 0; i < nt; i++) {
            if (!tg[i]) continue;
            int ok = 0;
            unsigned long long pg = tg[i] & ~0xFFFULL;
            unsigned long long h = lbait_range_hash(vpid, mod, pg, 0x1000, &ok);
            printf("CENSUS alvo[%d] depois legivel=%d hash=0x%llX\n", i, ok, h);
        }
        PoLocalBootstrap lb; memset(&lb, 0, sizeof(lb));
        po_local_bootstrap_probe(vpid, mod, NULL, &lb);
        printf("CENSUS loadplace status=%s target=\"%s\" role=%s hits=%u/%u dump=\"%s\" xref=%u/%u bytes=0x%llX (%llu ms)\n",
                               lb.status, lb.target, lb.role, lb.hits_ascii, lb.hits_utf16, lb.needle_dump,
                               lb.xref_lea, lb.xref_qword, lb.bytes_scanned, lb.ms);
        lbait_pages_free(&pa); lbait_pages_free(&pb);
        printf("CENSUS=PASS\n");
        return 0;
    }

    // --drift <pid> <dm_va> <place> <players_va> <uid> <mapa> <overlay> : detector de drift + overlay local
    if (!strcmp(argv[1], "--drift")) {
        if (argc < 9) { printf("uso: --drift <pid> <dm_va> <place> <players_va> <uid> <mapa> <overlay> [modulo]\n"); return 1; }
                DWORD vpid = (DWORD)strtoul(argv[2], NULL, 10);
                PoBuildSig list[16]; int n = po_load_build_signatures(argv[7], list, 16);
                const char* dmod = argc > 9 ? argv[9] : "RobloxPlayerBeta.exe";   // bancada: rcm_selftest.exe
                BdReport bd; memset(&bd, 0, sizeof(bd)); bd_detect(vpid, dmod, &bd);
        const PoBuildSig* sig = po_build_sig_find(list, n, bd.version);
        if (!sig) { printf("DRIFT=FAIL build %s fora do mapa\n", bd.version); return 2; }
        PoDriftReport dr; memset(&dr, 0, sizeof(dr));
        int det = po_detect_signature_drift(vpid, strtoull(argv[3], NULL, 0), strtoull(argv[4], NULL, 0),
                                            strtoull(argv[5], NULL, 0), strtoull(argv[6], NULL, 0), sig, &dr);
        printf("DRIFT detectado=%d %s\n", det, dr.why);
        if (det) {
            po_overlay_save(argv[8], bd.version, &dr, sig);
            PoBuildSig ov; memset(&ov, 0, sizeof(ov));
            if (po_overlay_load(argv[8], bd.version, &ov)) {
                // re-certificacao com os offsets do OVERLAY (nao os do mapa)
                PoFuzzyReport fr; memset(&fr, 0, sizeof(fr));
                int ok = po_extract_session_uid_fuzzy(vpid, strtoull(argv[5], NULL, 0), strtoull(argv[6], NULL, 0),
                                                      (unsigned)ov.off_uid, (unsigned)ov.off_parent, 16, &fr);
                printf("DRIFT overlay off_place=0x%llX off_uid=0x%llX -> recert=%d\n",
                       ov.off_place_id, ov.off_uid, ok);
                printf("DRIFT=%s\n", ok ? "CALIBRATED" : "FAIL");
                return ok ? 0 : 2;
            }
            printf("DRIFT=FAIL overlay nao carregou\n"); return 2;
        }
        printf("DRIFT=NODRIFT\n");
        return 0;
    }

    // --aligned-write <pid> <va> <len> <gap_us> : escrita em chunks alinhados a pagina + page faults
    if (!strcmp(argv[1], "--aligned-write")) {
        if (argc < 6) { printf("uso: --aligned-write <pid> <va> <len> <gap_us>\n"); return 1; }
        DWORD vpid = (DWORD)strtoul(argv[2], NULL, 10);
        unsigned long long va = strtoull(argv[3], NULL, 0);
        size_t len = (size_t)strtoul(argv[4], NULL, 0);
        int gap = atoi(argv[5]);
        HANDLE hp = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ | PROCESS_VM_WRITE | PROCESS_VM_OPERATION, FALSE, vpid);
        if (!hp) { printf("ALIGNED=FAIL OpenProcess err=%lu\n", GetLastError()); return 2; }
        unsigned char* buf = (unsigned char*)malloc(len);
        if (!buf) { CloseHandle(hp); printf("ALIGNED=FAIL sem memoria\n"); return 2; }
        for (size_t i = 0; i < len; i++) buf[i] = (unsigned char)(i * 17 + 3);
        PoAlignedReport ar; memset(&ar, 0, sizeof(ar));
        int ok = po_write_page_aligned(hp, vpid, va, buf, len, gap, &ar);
        unsigned char* rb = (unsigned char*)malloc(len);
        int same = 0;
        if (rb) { SmFault f; if (sm_read(hp, va, rb, len, &f)) same = (memcmp(rb, buf, len) == 0); free(rb); }
        printf("ALIGNED ok=%d chunks=%d head=%d tail=%d misaligned=%d line_cross=%d faults=%llu readback=%d\n",
               ok, ar.chunks, ar.head_bytes, ar.tail_bytes, ar.page_misaligned, ar.line_crossing,
               (unsigned long long)ar.faults_delta, same);
        printf("ALIGNED=%s\n", (ok && same && ar.page_misaligned == 0) ? "OK" : "FAIL");
        free(buf); CloseHandle(hp);
        return (ok && same && ar.page_misaligned == 0) ? 0 : 2;
    }

    // --burst-write <pid> <va> <len> <chunk> <gap_us> : escrita fatiada com orcamento (controle de rajada)
    if (!strcmp(argv[1], "--burst-write")) {
        if (argc < 7) { printf("uso: --burst-write <pid> <va> <len> <chunk> <gap_us>\n"); return 1; }
        DWORD vpid = (DWORD)strtoul(argv[2], NULL, 10);
        unsigned long long va = strtoull(argv[3], NULL, 0);
        size_t len = (size_t)strtoul(argv[4], NULL, 0);
        int chunk = atoi(argv[5]), gap = atoi(argv[6]);
        HANDLE hp = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ | PROCESS_VM_WRITE | PROCESS_VM_OPERATION, FALSE, vpid);
        if (!hp) { printf("BURST=FAIL OpenProcess err=%lu\n", GetLastError()); return 2; }
        unsigned char* buf = (unsigned char*)malloc(len);
        if (!buf) { CloseHandle(hp); printf("BURST=FAIL sem memoria\n"); return 2; }
        for (size_t i = 0; i < len; i++) buf[i] = (unsigned char)(i * 31 + 7);
        PoBurstReport br; memset(&br, 0, sizeof(br));
        int ok = po_burst_free_write(hp, va, buf, len, chunk, gap, &br);
        unsigned char* rb = (unsigned char*)malloc(len);
        int same = 0;
        if (rb) { SmFault f; if (sm_read(hp, va, rb, len, &f)) same = (memcmp(rb, buf, len) == 0); free(rb); }
        printf("BURST ok=%d bursts=%d max_burst=%llu max_burst_us=%d gap=%dus total=%llu ms readback_igual=%d faults=%d\n",
               ok, br.bursts, (unsigned long long)br.max_burst, br.max_burst_us, gap, br.total_ms, same, g_sm_faults);
        printf("BURST=%s\n", (ok && same) ? "OK" : "FAIL");
        free(buf); CloseHandle(hp);
        return (ok && same) ? 0 : 2;
    }

    // --crash-sim <pid> <va_bom> [offset_ruim] : leitura guardada em endereco bom e em endereco invalido
    if (!strcmp(argv[1], "--crash-sim")) {
        if (argc < 4) { printf("uso: --crash-sim <pid> <va_bom> [offset_ruim]\n"); return 1; }
        DWORD vpid = (DWORD)strtoul(argv[2], NULL, 10);
        unsigned long long good = strtoull(argv[3], NULL, 0);
        unsigned long long bad_off = argc > 4 ? strtoull(argv[4], NULL, 0) : 0x100000ULL;
        HANDLE hp = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, vpid);
        if (!hp) { printf("CRASHSIM=FAIL OpenProcess err=%lu\n", GetLastError()); return 2; }
        SmFault f; unsigned char b[16];
        int ok_good = sm_read(hp, good, b, 8, &f);
        printf("CRASHSIM leitura boa va=0x%llX ok=%d bytes=%02X%02X%02X%02X\n", good, ok_good, b[0], b[1], b[2], b[3]);
        unsigned long long bad = good + bad_off;
        int ok_bad = sm_read(hp, bad, b, 8, &f);
        printf("CRASHSIM leitura ruim va=0x%llX (+0x%llX) ok=%d fault=%s off=+0x%llX why=\"%s\"\n",
               bad, bad_off, ok_bad, sm_fault_name((DWORD)f.code), (unsigned long long)f.off, f.why);
        // cadeia de ponteiros com salto ruim no fim
        unsigned int offs[3] = {0x0, 0x100000, 0x8};
        unsigned long long out = 0; SmFault fc; memset(&fc, 0, sizeof(fc));
        int ok_chain = sm_read_chain(hp, good, offs, 3, &out, &fc);
        printf("CRASHSIM cadeia ok=%d (quebrou: %s)\n", ok_chain, fc.why[0] ? fc.why : "-");
        int alive = 0;
        { HANDLE t = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, vpid); if (t) { DWORD ec = 0; alive = GetExitCodeProcess(t, &ec) && ec == STILL_ACTIVE; CloseHandle(t); } }
        printf("CRASHSIM alvo_vivo=%d faults=%d leituras=%d\n", alive, g_sm_faults, g_sm_reads);
        printf("CRASHSIM=%s\n", (ok_good && !ok_bad && !ok_chain && alive) ? "OK" : "FAIL");
        CloseHandle(hp);
        return (ok_good && !ok_bad && !ok_chain && alive) ? 0 : 2;
    }

    // --inject-sched <max_frames> <frames_ocupados> : agenda a injecao numa janela limpa
    if (!strcmp(argv[1], "--inject-sched")) {
        int maxf = argc > 2 ? atoi(argv[2]) : 20;
        int busy_n = argc > 3 ? atoi(argv[3]) : 5;
        static int busy_left;
        busy_left = busy_n;
        sched_ctx_t sc;
        sc.busy = &busy_left; sc.injected = 0;
        PoInjectScheduler st;
        int ok = po_inject_scheduled(sched_busy, &sc, maxf, sched_inject, &st);
        printf("INJECT ok=%d attempts=%d frames=%d pulos=%d janela=%d espera=%llu ms injetado=%d\n",
               ok, st.attempts, st.frames_seen, st.busy_skips, st.window_frame, st.waited_ms, st.injected);
        printf("INJECT=%s\n", ok ? "OK" : "FAIL");
        return ok ? 0 : 2;
    }

    // --sig-chain <pid> <module> [last_known] : AOB exata -> estrutural -> anchored guess
    if (!strcmp(argv[1], "--sig-chain")) {
        if (argc < 4) { printf("uso: --sig-chain <pid> <module> [last_known]\n"); return 1; }
        PoSigChain ch; memset(&ch, 0, sizeof(ch));
        int ok = po_sig_chain((DWORD)strtoul(argv[2], NULL, 10), argv[3],
                              argc > 4 ? strtoull(argv[4], NULL, 0) : 0, &ch);
        printf("SIGCHAIN ok=%d tier=%d value=0x%llX hits=%d guessed=%d\n", ok, ch.tier, ch.value, ch.hits, ch.guessed);
        printf("SIGCHAIN detail=\"%s\"\nSIGCHAIN=%s\n", ch.detail, ok ? "OK" : "FAIL");
        return ok ? 0 : 2;
    }

    // --fuzzy-uid <pid> <players_va> <uid> <off_uid> <off_parent> <span> : drift tolerante por CONTEUDO
    if (!strcmp(argv[1], "--fuzzy-uid")) {
        if (argc < 8) { printf("uso: --fuzzy-uid <pid> <players_va> <uid> <off_uid> <off_parent> <span>\n"); return 1; }
        PoFuzzyReport fr; memset(&fr, 0, sizeof(fr));
        int ok = po_extract_session_uid_fuzzy((DWORD)strtoul(argv[2], NULL, 10), strtoull(argv[3], NULL, 0),
                                              strtoull(argv[4], NULL, 0), (unsigned)strtoul(argv[5], NULL, 0),
                                              (unsigned)strtoul(argv[6], NULL, 0), atoi(argv[7]), &fr);
        printf("FUZZY ok=%d drifted=%d player=0x%llX uid=%llu off_uid=0x%X off_parent=0x%X cand=%d\n",
               ok, fr.drifted, fr.player_va, fr.uid_memory, fr.off_uid, fr.off_parent, fr.candidates);
        printf("FUZZY why=\"%s\"\nFUZZY=%s\n", fr.why, ok ? "OK" : "FAIL");
        return ok ? 0 : 2;
    }

    // --derive-vm-raw <pid> <module> : deriva com as AOBs EMBUTIDAS (sem mapa) — caminho da auto-calibracao
    if (!strcmp(argv[1], "--derive-vm-raw")) {
        if (argc < 4) { printf("uso: --derive-vm-raw <pid> <module>\n"); return 1; }
        PoDeriveReport d; memset(&d, 0, sizeof(d));
        int ok = po_derive_vm_functions((DWORD)strtoul(argv[2], NULL, 10), argv[3], NULL, &d);
        printf("DERIVERAW %s erro=%s\n", d.verdict, d.error);
        printf("DERIVERAW=%s\n", ok ? "OK" : "FAIL");
        return ok ? 0 : 2;
    }

    // --session-fsm <ticks> [place2] [place3] : mudanca de mundo com recert/reinject/limpeza de ancoras
    if (!strcmp(argv[1], "--session-fsm")) {
        int ticks = argc > 2 ? atoi(argv[2]) : 3;
        unsigned long long p1 = 987654321ULL;
        unsigned long long p2 = argc > 3 ? strtoull(argv[3], NULL, 0) : 111222333ULL;
        unsigned long long p3 = argc > 4 ? strtoull(argv[4], NULL, 0) : 0;
        lx_wave_anchor_register(0xAAA, 0x1111, p1);          // ancora no mundo 1
        if (p3) lx_wave_anchor_register(0xBBB, 0x2222, p3);  // e outra no mundo 3 (para provar a limpeza por place)
        PoSessionState st; memset(&st, 0, sizeof(st));
        int recert_calls = 0, reinject_calls = 0;
        char why[256];
        fsm_ctx_t ctx;
        ctx.place = 0; ctx.rc = &recert_calls; ctx.ri = &reinject_calls;
        // sequencia: p1 x2, p2 x2, p3 x2 (mudanca de mundo entre elas)
        unsigned long long seq[8]; int n = 0;
        for (int i = 0; i < ticks && n < 7; i++) seq[n++] = p1;
        for (int i = 0; i < ticks && n < 7; i++) seq[n++] = p2;
        if (p3) for (int i = 0; i < ticks && n < 8; i++) seq[n++] = p3;
        for (int i = 0; i < n; i++) {
            int ok = po_session_step(&st, seq[i], fsm_recert, fsm_reinject, fsm_clear, &ctx, why, sizeof(why));
            printf("FSM tick=%d place=%llu ok=%d %s\n", i, seq[i], ok, why);
        }
        printf("FSM resets=%d recerts=%d reinjects=%d ancoras_limpas=%d estado=%d\n",
               st.resets, st.recerts, st.reinjects, st.anchors_cleared, st.state);
        int good = (st.resets >= 1 && st.recerts >= 1 && st.reinjects >= 1 && st.anchors_cleared >= 1 && st.state == 3);
        printf("FSM=%s\n", good ? "OK" : "FAIL");
        return good ? 0 : 2;
    }

    // --preproc <blob.luac> : o script precisa do Core Runtime?
    if (!strcmp(argv[1], "--preproc")) {
        if (argc < 3) { printf("uso: --preproc <blob.luac>\n"); return 1; }
        FILE* f = fopen(argv[2], "rb");
        if (!f) { printf("PREPROC=FAIL sem arquivo\n"); return 2; }
        fseek(f, 0, SEEK_END); long sz = ftell(f); fseek(f, 0, SEEK_SET);
        unsigned char* b = (unsigned char*)malloc((size_t)(sz > 0 ? sz : 1));
        int len = (b && sz > 0 && fread(b, 1, (size_t)sz, f) == (size_t)sz) ? (int)sz : 0;
        fclose(f);
        PoPreprocReport pr; memset(&pr, 0, sizeof(pr));
        int inj = po_preproc_script(b, len, &pr);
        printf("PREPROC blob=%d has_target=%d has_lock=%d has_resolver=%d sites=%d core_injected=%d\n",
               len, pr.has_target, pr.has_lock, pr.has_resolver, pr.sites, inj);
        printf("PREPROC=%s\n", inj ? "INJECT" : "NONE");
        free(b);
        return 0;
    }

    // --wave-runtime <main.luau> <modules_dir> <ticks> : compila, resolve os requires e roda o monitor
    if (!strcmp(argv[1], "--wave-runtime")) {
        if (argc < 4) { printf("uso: --wave-runtime <main.luau> <modules_dir> <ticks>\n"); return 1; }
        const char* main_src = argv[2]; const char* mdir = argv[3];
        int ticks = argc > 4 ? atoi(argv[4]) : 30;
        int ival = argc > 5 ? atoi(argv[5]) : 0;   // ms por tick (300 x 100 = 30 s de monitor)
        // 1) compila o principal e cada modulo do diretorio
        char cmd[1024];
        snprintf(cmd, sizeof(cmd), "C:/hv/hv_compile.exe \"%s\" C:/hv/wave_main.luac client > C:/hv/wave_main.log 2>&1", main_src);
        int rc = system(cmd);
        printf("WAVE main compile rc=%d\n", rc);
        LxModuleBlob mods[LX_MODULE_MAX]; memset(mods, 0, sizeof(mods));
        int nmods = 0;
        WIN32_FIND_DATAA fd; char pat[512];
        snprintf(pat, sizeof(pat), "%s/*.luau", mdir);
        HANDLE hs = FindFirstFileA(pat, &fd);
        if (hs != INVALID_HANDLE_VALUE) {
            do {
                if (nmods >= LX_MODULE_MAX) break;
                char src[512], dst[512];
                snprintf(src, sizeof(src), "%s/%s", mdir, fd.cFileName);
                snprintf(dst, sizeof(dst), "C:/hv/mod_%d.luac", nmods);
                snprintf(cmd, sizeof(cmd), "C:/hv/hv_compile.exe \"%s\" %s client > C:/hv/mod_%d.log 2>&1", src, dst, nmods);
                if (system(cmd)) continue;
                FILE* mf = fopen(dst, "rb");
                if (!mf) continue;
                fseek(mf, 0, SEEK_END); long sz = ftell(mf); fseek(mf, 0, SEEK_SET);
                if (sz <= 0 || sz > 32768) { fclose(mf); continue; }
                mods[nmods].blob = (unsigned char*)malloc((size_t)sz);
                if (!mods[nmods].blob) { fclose(mf); continue; }
                if (fread(mods[nmods].blob, 1, (size_t)sz, mf) != (size_t)sz) { fclose(mf); free(mods[nmods].blob); continue; }
                fclose(mf);
                mods[nmods].len = (int)sz;
                snprintf(mods[nmods].name, sizeof(mods[nmods].name), "%s", fd.cFileName);
                char* dot = strrchr(mods[nmods].name, '.'); if (dot) *dot = 0;
                printf("WAVE modulo: %s = %d B\n", mods[nmods].name, mods[nmods].len);
                nmods++;
            } while (FindNextFileA(hs, &fd));
            FindClose(hs);
        }
        // 2) varre o blob principal pelos require("_hv1_modules.x") e casa com os blobs
        FILE* wf = fopen("C:/hv/wave_main.luac", "rb");
        if (!wf) { printf("WAVE=FAIL sem blob principal\n"); return 2; }
        fseek(wf, 0, SEEK_END); long wsz = ftell(wf); fseek(wf, 0, SEEK_SET);
        unsigned char* wb = (unsigned char*)malloc((size_t)(wsz > 0 ? wsz : 1));
        int wlen = 0;
        if (wb && wsz > 0 && fread(wb, 1, (size_t)wsz, wf) == (size_t)wsz) wlen = (int)wsz;
        fclose(wf);
        printf("WAVE principal: %d B\n", wlen);
        int sites = 0, bound = lx_wave_module_scan(wb, wlen, mods, nmods, &sites);
        printf("WAVE requires: sites=%d modulos=%d ligados=%d\n", sites, nmods, bound);
        // 3) ancora + monitor com GC simulado (tick 3 e 7) — o MESMO laco dos 100 ms
        unsigned long long L = 0x13371337ULL, PLACE = 987654321ULL, proto = 0xABC0ULL;
        lx_wave_anchor_register(L, proto, PLACE);
        lx_wave_monitor_probe_ctx pctx; memset(&pctx, 0, sizeof(pctx));
        pctx.L = L; pctx.place = PLACE; pctx.gc_at[0] = 3; pctx.gc_at[1] = 7;
        LxWaveReport wv; memset(&wv, 0, sizeof(wv));
        int ok = lx_wave_monitor(L, PLACE, ticks, ival, wave_probe, wave_reinject, &pctx, wave_gc_event, &wv);
        printf("WAVE monitor ok=%d estaveis=%d gc=%d reinjecoes=%d proto=0x%llX\n",
               ok, wv.stable_ticks, wv.gc_events, wv.reinjections, wv.proto_ptr);
        free(wb);
        for (int i = 0; i < nmods; i++) free(mods[i].blob);
        int good = (bound == nmods && nmods > 0 && ok && wv.reinjections == 2);
        printf("WAVE=%s\n", good ? "OK" : "FAIL");
        return good ? 0 : 2;
    }

    // --sig-append <path> <build_id> <throw> <rawrun> <fcall> <delta> : testa a PERSISTENCIA do mapa
    if (!strcmp(argv[1], "--sig-append")) {
        if (argc < 7) { printf("uso: --sig-append <path> <build_id> <throw> <rawrun> <fcall> <delta>\n"); return 1; }
        PoBuildSig list[16]; int n = po_load_build_signatures(argv[2], list, 16);
        if (n < 0) { printf("SIGAPPEND=FAIL mapa ilegivel\n"); return 2; }
        PoDeriveReport d; memset(&d, 0, sizeof(d));
        d.ok = 1; d.throw_rva = strtoull(argv[4], NULL, 0); d.rawrun_rva = strtoull(argv[5], NULL, 0);
        d.f_call_rva = strtoull(argv[6], NULL, 0); d.delta_rawrun_throw = (long long)strtoll(argv[7], NULL, 0);
        d.throw_hits = 1; d.rawrun_hits = 1; d.fcall_aob_hits = 3; d.fcall_xref_sites = 1;
        char why[220] = {0};
        int r = po_update_signatures(argv[2], list, n, argv[3], &d, why, sizeof(why));
        printf("SIGAPPEND r=%d n_antes=%d %s\n", r, n, why);
        int n2 = po_load_build_signatures(argv[2], list, 16);
        const PoBuildSig* s = po_build_sig_find(list, n2, argv[3]);
        printf("SIGAPPEND n_depois=%d entrada=%s throw=0x%llX rawrun=0x%llX f_call=0x%llX\n",
               n2, s ? "HIT" : "MISS", s ? s->throw_rva : 0, s ? s->rawrun_rva : 0, s ? s->f_call_rva : 0);
        printf("SIGAPPEND=%s\n", (s && s->throw_rva == d.throw_rva) ? "OK" : "FAIL");
        return (s && s->throw_rva == d.throw_rva) ? 0 : 2;
    }

    // --builds <path> : lista o mapa de assinaturas
    if (!strcmp(argv[1], "--builds")) {
        const char* path = argc > 2 ? argv[2] : "C:/Users/Administrator/work/hv-1/build_signatures.json";
        PoBuildSig list[16]; int n = po_load_build_signatures(path, list, 16);
        printf("BUILDS path=%s n=%d\n", path, n);
        for (int i = 0; i < n; i++) {
            const PoBuildSig* s = &list[i];
            printf("BUILD id=%s hash=%s off_place=%s0x%llX off_children=%s0x%llX off_uid=%s0x%llX "
                   "off_parent=%s0x%llX throw=%s0x%llX rawrun=%s0x%llX f_call=%s0x%llX aob_th=%dB aob_rr=%dB aob_fc=%dB\n",
                   s->build_id, s->has_hash ? s->hash : "-",
                   s->has_place_id ? "" : "?", s->off_place_id, s->has_children ? "" : "?", s->off_children,
                   s->has_uid ? "" : "?", s->off_uid, s->has_parent ? "" : "?", s->off_parent,
                   s->has_throw ? "" : "?", s->throw_rva, s->has_rawrun ? "" : "?", s->rawrun_rva,
                   s->has_f_call ? "" : "?", s->f_call_rva, s->aob_throw_len, s->aob_rawrun_len, s->aob_f_call_len);
        }
        return n > 0 ? 0 : 2;
    }

    // --derive-vm <pid> <module> <path> : deriva throw/rawrun/f_call pela ancora e diz se bate com o mapa
    if (!strcmp(argv[1], "--derive-vm")) {
        if (argc < 5) { printf("uso: --derive-vm <pid> <module> <build_signatures.json>\n"); return 1; }
        DWORD vpid = (DWORD)strtoul(argv[2], NULL, 10);
        const char* mod = argv[3], *path = argv[4];
        PoBuildSig list[16]; int n = po_load_build_signatures(path, list, 16);
        BdReport bd; memset(&bd, 0, sizeof(bd)); bd_detect(vpid, mod, &bd);
        const PoBuildSig* ref = po_build_sig_find(list, n, bd.version);
        printf("DERIVE build=%s hash=%s no_mapa=%s\n", bd.version, bd.hash, ref ? "SIM" : "NAO");
        if (!ref) { printf("DERIVE=FAIL ERROR_UNKNOWN_BUILD\n"); return 3; }
        PoDeriveReport d; memset(&d, 0, sizeof(d));
        int ok = po_derive_vm_functions(vpid, mod, ref, &d);
        printf("DERIVE %s erro=%s\n", d.verdict, d.error);
        printf("DERIVE=%s\n", ok ? "OK" : "FAIL");
        return ok ? 0 : 2;
    }

    // --session-uid <pid> <players_va> <hint> <path> : uid da MEMORIA (o hint e' so' conferencia)
    if (!strcmp(argv[1], "--session-uid")) {
        if (argc < 4) { printf("uso: --session-uid <pid> <players_va> [hint] [path]\n"); return 1; }
        DWORD vpid = (DWORD)strtoul(argv[2], NULL, 10);
        unsigned long long pv = strtoull(argv[3], NULL, 0);
        unsigned long long hint = argc > 4 ? strtoull(argv[4], NULL, 0) : 0;
        const char* path = argc > 5 ? argv[5] : "C:/Users/Administrator/work/hv-1/build_signatures.json";
        PoBuildSig list[16]; int n = po_load_build_signatures(path, list, 16);
        BdReport bd; memset(&bd, 0, sizeof(bd)); bd_detect(vpid, "RobloxPlayerBeta.exe", &bd);
        const PoBuildSig* ref = po_build_sig_find(list, n, bd.version);
        unsigned int ou = argc > 6 ? (unsigned int)strtoul(argv[6], NULL, 0) : (ref && ref->has_uid ? (unsigned int)ref->off_uid : 0xB8);
        unsigned int op = argc > 7 ? (unsigned int)strtoul(argv[7], NULL, 0) : (ref && ref->has_parent ? (unsigned int)ref->off_parent : 0x60);
        PoSessionUid u; memset(&u, 0, sizeof(u));
        int ok = po_extract_session_uid(vpid, pv, hint, ou, op, &u);
        printf("UID ok=%d memoria=%llu hint=%llu mismatch=%d player=0x%llX off_uid=0x%X off_parent=0x%X why=\"%s\"\n",
               ok, u.uid_memory, u.uid_hint, u.mismatch, u.player_va, ou, op, u.why);
        printf("UID=%s\n", ok ? "OK" : "FAIL");
        return ok ? 0 : 2;
    }

    // --find-player <pid> <players_va> <uid> [window] : LocalPlayer pelo registro de instancias
    if (!strcmp(argv[1], "--find-player")) {
        if (argc < 5) { printf("uso: --find-player <pid> <players_va> <uid> [window]\n"); return 1; }
        PoPlayerReport pr; memset(&pr, 0, sizeof(pr));
        int ok = dm_find_local_player((DWORD)strtoul(argv[2], NULL, 10), strtoull(argv[3], NULL, 0),
                                      strtoull(argv[4], NULL, 0), argc > 5 ? strtoull(argv[5], NULL, 0) : 0x4000, &pr);
        printf("PLAYER certified=%d player=0x%llX uid=%llu off_list=0x%X list_size=%d off_uid=0x%X "
               "off_parent=0x%X tentativas=%d vetores=%d nome=\"%s\"\n",
               ok, pr.player_va, pr.uid, pr.off_playerlist, pr.playerlist_size, pr.off_uid, pr.off_parent,
               pr.attempts, pr.vectors_seen, pr.name);
        printf("PLAYER why=\"%s\"\n", pr.why);
        printf("PLAYER=%s\n", ok ? "YES" : "NO");
        return ok ? 0 : 2;
    }

    // --dm-functional <pid> <dm_va> <place_esperado> [off_place] [off_children] [servico]
    if (!strcmp(argv[1], "--dm-functional")) {
        if (argc < 5) { printf("uso: --dm-functional <pid> <dm_va> <place> [off_place] [off_children] [servico]\n"); return 1; }
        DWORD vpid = (DWORD)strtoul(argv[2], NULL, 10);
        unsigned long long dm = strtoull(argv[3], NULL, 0);
        unsigned long long place = strtoull(argv[4], NULL, 0);
        unsigned int op = argc > 5 ? (unsigned)strtoul(argv[5], NULL, 0) : 0x368;
        unsigned int oc = argc > 6 ? (unsigned)strtoul(argv[6], NULL, 0) : 0x280;
        const char* svc = argc > 7 ? argv[7] : "Players";
        PoDmReport rep; memset(&rep, 0, sizeof(rep));
        int ok = dm_is_functional(vpid, dm, place, op, oc, svc, &rep);
        printf("DMFUNC dm=0x%llX place=%llu esperado=%llu off_place=0x%X off_children=0x%X filhos=%d "
               "servico=%s servico_va=0x%llX idx=%d functional=%d\n",
               rep.dm, rep.place_id, rep.place_expected, rep.off_place, rep.off_children, rep.n_children,
               rep.name_ok ? rep.service_name : "-", rep.service, rep.service_index, ok);
        printf("DMFUNC why=\"%s\"\n", rep.why);
        printf("DMFUNC=%s\n", ok ? "YES" : "NO");
        return ok ? 0 : 2;
    }

    // --concat-unit : prova o rastreador de registradores do oraculo de CONCATENACAO com um blob
    // SINTETICO montado aqui (LOADK R1 "Lo"; LOADK R2 "calPlayer"; CONCAT R0 R1 2).
    // Por que sintetico: o compilador do Luau (optLevel=1) DOBRA concatenacao de literais — medido em
    // 5 variantes de fonte: o texto "LocalPlayer" aparece na string table e NAO existe LOP_CONCAT.
    // O blob sintetico e' o unico jeito de exercitar o caminho LOADK+CONCAT sem depender do folder.
    if (!strcmp(argv[1], "--concat-unit")) {
        unsigned char b[128]; int n = 0;
        unsigned int code[4] = { 0x00000105u, 0x00010205u, 0x02010031u, 0x00010016u };
        b[n++] = 0x0D; b[n++] = 0x03;
        b[n++] = 3;                                   // 3 strings
        b[n++] = 2; memcpy(b + n, "Lo", 2); n += 2;
        b[n++] = 9; memcpy(b + n, "calPlayer", 9); n += 9;
        b[n++] = 7; memcpy(b + n, "Players", 7); n += 7;
        b[n++] = 0;                                   // fim do mapa de userdata
        b[n++] = 1;                                   // 1 proto
        int sizepos = n; b[n++] = 0;                  // tamanho (preenchido depois)
        int protostart = n;
        b[n++] = 3; b[n++] = 0; b[n++] = 0; b[n++] = 1; b[n++] = 0;   // maxstk/params/nups/vararg/flags
        b[n++] = 0;                                   // typeinfo size
        b[n++] = 4;                                   // 4 instrucoes
        for (int k = 0; k < 4; k++) { memcpy(b + n, &code[k], 4); n += 4; }
        b[n++] = 2;                                   // 2 constantes
        b[n++] = 3; b[n++] = 1;                       // STRING idx 1 ("Lo")
        b[n++] = 3; b[n++] = 2;                       // STRING idx 2 ("calPlayer")
        b[n++] = 0;                                   // 0 protos filhos
        b[sizepos] = (unsigned char)(n - protostart);
        b[n++] = 0;                                   // main function id
        LdConcatReport d; memset(&d, 0, sizeof(d));
        int rc = lx_check_concat_dependency(b, n, &d);
        printf("CONCAT-UNIT blob=%d B dep=%d sites=%d matched=%d keys=\"%s\"\n",
               n, d.dep, d.sites, d.matched_sites, d.keys);
        // controle: MESMO tamanho de codigo, CONCAT trocado por RETURN (nao pode casar)
                unsigned int code2[4] = { 0x00000105u, 0x00010205u, 0x00010016u, 0x00010016u };
                unsigned char c[128]; memcpy(c, b, (size_t)n);
                int off = protostart + 7;                     // primeira instrucao (ninsn=fica em +6)
                memcpy(c + off, code2, 16);                   // 4 instrucoes, sem CONCAT
        LdConcatReport d2; memset(&d2, 0, sizeof(d2));
        int rc2 = lx_check_concat_dependency(c, n, &d2);
        printf("CONCAT-UNIT sem concat: dep=%d sites=%d (esperado 0/0)\n", d2.dep, d2.sites);
        int fails = 0;
        if (rc != 1) { printf("CONCAT-UNIT=FAIL nao casou a concatenacao\n"); fails++; }
        if (rc2 != 0) { printf("CONCAT-UNIT=FAIL controle negativo casou\n"); fails++; }
        printf("CONCAT-UNIT=%s\n", fails ? "FAIL" : "PASS");
        return fails ? 1 : 0;
    }

    // --concat-scan <blob> : oraculo de CONCATENACAO (registradores + LOP_CONCAT) com tempo em us
    if (!strcmp(argv[1], "--concat-scan")) {
        const char* path = argc > 2 ? argv[2] : "C:/hv/dep_concat.luac";
        FILE* f = fopen(path, "rb");
        if (!f) { printf("CONCAT=FAIL blob ilegivel %s\n", path); return 1; }
        static unsigned char buf[0x100000];
        int n = (int)fread(buf, 1, sizeof(buf), f); fclose(f);
        LdConcatReport d; memset(&d, 0, sizeof(d));
        int rc = lx_check_concat_dependency(buf, n, &d);
        printf("CONCAT blob=%d B dep=%d parse_error=%d sites=%d matched=%d keys=\"%s\" us=%llu\n",
               n, d.dep, d.parse_error, d.sites, d.matched_sites, d.keys, d.us);
        printf("CONCAT=%s\n", rc == 1 ? "YES" : (rc == 0 ? "NO" : "PARSE_ERROR"));
        return rc;
    }

    // --dep-scan <blob> : oraculo de dependencia no blob (tabela de constantes) + tempo em us
    if (!strcmp(argv[1], "--dep-scan")) {
        const char* path = argc > 2 ? argv[2] : "C:/hv/dep_no.luac";
        FILE* f = fopen(path, "rb");
        if (!f) { printf("DEP=FAIL blob ilegivel %s\n", path); return 1; }
        static unsigned char buf[0x100000];
        int n = (int)fread(buf, 1, sizeof(buf), f); fclose(f);
        LdScanReport d; memset(&d, 0, sizeof(d));
        int rc = lx_check_player_dependency(buf, n, &d);
        printf("DEP blob=%d B dep=%d parse_error=%d keys=\"%s\" strings=%u consts=%u us=%llu\n",
               n, d.dep, d.parse_error, d.keys, d.strings, d.consts, d.us);
        printf("DEP=%s\n", rc == 1 ? "YES" : (rc == 0 ? "NO" : "PARSE_ERROR"));
        return rc;
    }

    // --place-id [logdir] : place_id da sessao viva pelo log + timeout que a politica aplicaria
    if (!strcmp(argv[1], "--place-id")) {
        const char* dir = argc > 2 ? argv[2] : NULL;
        int found = 0; char why[220] = {0};
        unsigned long long pid_place = po_place_id_from_log(dir, &found, why, sizeof(why));
        unsigned long long t = po_debounce_timeout_for(pid_place, found);
        printf("PLACE place_id=%llu known=%d timeout_ms=%llu why=\"%s\"\n", pid_place, found, t, why);
        printf("PLACE=%s\n", found ? "OK" : "UNKNOWN");
        return found ? 0 : 2;
    }

    // --census <pid> <module> [state_va] [user_id] : CENSUS_VALIDATION read-only (DataModel->Players->LP)
    if (!strcmp(argv[1], "--census")) {
        DWORD vpid = argc > 2 ? (DWORD)strtoul(argv[2], NULL, 10) : 0;
        const char* mod = argc > 3 ? argv[3] : "RobloxPlayerBeta.exe";
        unsigned long long st = argc > 4 ? strtoull(argv[4], NULL, 0) : 0;
        unsigned long long uid = argc > 5 ? strtoull(argv[5], NULL, 0) : 0;
                unsigned long long phint = argc > 6 ? strtoull(argv[6], NULL, 0) : 0;
                PoCensusReport rep; memset(&rep, 0, sizeof(rep));
                int go = po_census_validation(vpid, mod, st, 0, uid, &rep);
                unsigned long long mval = 0; unsigned int moff = 0; char mwhy[220] = {0};
                int mok = po_place_id_from_memory(vpid, mod, rep.dm, phint, &mval, &moff, mwhy, sizeof(mwhy));
                printf("CENSUS place_mem ok=%d value=%llu off=0x%X hint=%llu why=\"%s\" timeout_ms=%llu\n",
                       mok, mval, moff, phint, mwhy, po_debounce_timeout_for(mval, mok));
        printf("CENSUS status=%s go=%d state=0x%llX gt=0x%llX dm=0x%llX players=0x%llX lp=0x%llX\n",
               rep.status, go, rep.state, rep.gt, rep.dm, rep.players, rep.localplayer);
        printf("CENSUS dm_class=\"%s\" players_name=\"%s\" lp_class=\"%s\" lp_name=\"%s\" kids=%d/%d\n",
               rep.dm_class, rep.players_name, rep.lp_class, rep.lp_name, rep.n_children_dm,
               rep.n_children_players);
        printf("CENSUS parent_off=+0x%llX ok=%d unico=%d hits=%d user_off=+0x%llX ok=%d hits=%d esperado=0x%llX janela=0x%X\n",
                       rep.parent_off, rep.parent_ok, rep.parent_unique, rep.parent_hits, rep.user_off,
                       rep.user_ok, rep.user_hits, rep.expect_user_id, rep.scan_window);
        printf("CENSUS dump64=%s\n", rep.dump_hex);
        printf("CENSUS why=\"%s\" %llu ms\n", rep.why, rep.ms);
        PoCensusGate g; memset(&g, 0, sizeof(g));
        po_census_gate(&rep, NULL, &g);
        printf("CENSUS gate_allow=%d gate_status=%s\n", g.allow, g.status);
        printf("CENSUS=%s\n", go ? "GO" : "NOGO");
        return go ? 0 : 2;                          // 2 = No-Go (ausencia de contexto), nao erro do tool
    }

    // --svc-scan <pid> <module> : READ-ONLY. Censo das strings de servico no .text vivo + refs de codigo
    if (!strcmp(argv[1], "--svc-scan")) {
        DWORD vpid = argc > 2 ? (DWORD)strtoul(argv[2], NULL, 10) : 0;
        const char* mod = argc > 3 ? argv[3] : "RobloxPlayerBeta.exe";
        PoSvcCensus sc; memset(&sc, 0, sizeof(sc));
        int ok = po_service_census(vpid, mod, &sc);
        for (int i = 0; i < sc.n; i++)
            printf("SVC %-18s hits=%u rva0=0x%llX xref_lea=%u xref_qword=%u xref_rva0=0x%llX ctx=\"%s\"\n",
                   sc.h[i].name, sc.h[i].hits, sc.h[i].rva0, sc.h[i].xref_lea, sc.h[i].xref_qword,
                   sc.h[i].xref_rva0, sc.h[i].ctx);
        printf("SVC note=\"%s\" bytes~0x%llX %llu ms\n", sc.note, sc.bytes_scanned, sc.ms);
        printf("SVC=%s\n", ok ? "PASS" : "FAIL");
        return ok ? 0 : 1;
    }

    // --bait-drive <pid> <L> <fcall_rva> [mode] [bait.lua] : aquecimento do VM + medida de páginas
    if (!strcmp(argv[1], "--bait-drive")) {
        DWORD vpid = argc > 2 ? (DWORD)strtoul(argv[2], NULL, 10) : 0;
        unsigned long long L = argc > 3 ? strtoull(argv[3], NULL, 0) : 0;
        unsigned long long fc = argc > 4 ? strtoull(argv[4], NULL, 0) : 0;
        int mode = argc > 5 ? atoi(argv[5]) : 1;
        char src[4096] = "return 1\n";
        if (argc > 6) {
            FILE* f = fopen(argv[6], "rb");
            if (f) { size_t n = fread(src, 1, sizeof(src) - 1, f); src[n] = 0; fclose(f); }
        }
        RcEngine e;
        if (!rcm_open(&e, vpid, "rcm_selftest.exe")) { printf("BAIT=FAIL motor\n"); return 1; }
        LbaitReport rep; memset(&rep, 0, sizeof(rep));
        lbait_run(&e, "rcm_selftest.exe", L, e.base + fc, src, mode, &rep);
        rcm_close(&e);
        printf("BAIT bait_called=%d retorno tt=%d valor=%g | .text %llu -> %llu de %llu B | estavel=%d %llu ms\n",
               rep.bait_called, rep.ret_tt, rep.bait_return, rep.readable_before, rep.readable_after,
               rep.module_text_size, rep.stable, rep.ms);
        printf("BAIT status=\"%s\"\n", rep.status);
        int fails = 0;
        if (!rep.bait_called) { printf("BAIT=FAIL chunk nao executou\n"); fails++; }
        if (rep.readable_after == 0) { printf("BAIT=FAIL leitura de .text zerada\n"); fails++; }
        printf("BAIT=%s (%d falhas)\n", fails ? "FAIL" : "PASS", fails);
        return fails ? 1 : 0;
    }

    // --pr-selftest : classificação do Pfunc com padrões de bytes conhecidos (sem processo)
    if (!strcmp(argv[1], "--pr-selftest")) {
        int fails = 0;
        struct Case { const char* name; unsigned char b[16]; const char* want; int score_pos; };
        Case cases[] = {
            // CallS: mov rsi,[rdx] (48 8B 32) + mov ebx,[rdx+8] (8B 5A 08) + tail jmp (E9)
            { "CallS (f_call)",  {0x48,0x8B,0x32,0x8B,0x5A,0x08,0xE9,0,0,0,0,0,0,0,0,0}, "f_call? (CallS: [rdx]=func, [rdx+8]=nresults)", 1 },
            // closepaux: mov ecx,[rdx] (8B 0A) -- inteiro no topo da struct
            { "closepaux",       {0x8B,0x0A,0x48,0x8B,0xC1,0xC3,0xCC,0,0,0,0,0,0,0,0,0}, "closepaux? ([rdx]=nivel inteiro)", 0 },
            // só ponteiro em [rdx], sem [rdx+8]
            // ptr-only: q0=1 dá score 4 (>0) — a expectativa anterior (<=0) estava errada
            { "ptr-only",        {0x48,0x8B,0x32,0xC3,0xCC,0,0,0,0,0,0,0,0,0,0,0}, "struct com ponteiro em [rdx]", 1 },
            // sem acesso a rdx
            { "sem-[rdx]",       {0x48,0x83,0xEC,0x28,0x33,0xC0,0xC3,0,0,0,0,0,0,0,0,0}, "desconhecido", 0 },
        };
        for (auto& c : cases) {
            PrEntry e; memset(&e, 0, sizeof(e));
            pr_classify_bytes(c.b, 16, &e);
            int score_ok = c.score_pos ? (e.score > 0) : (e.score <= 0);
            printf("PR[%s] q0=%d d0=%d q8=%d d8=%d jmp=%d score=%d verdict=\"%s\" (esperado \"%s\")\n",
                   c.name, e.reads_qword_at_0, e.reads_dword_at_0, e.reads_qword_at_8,
                   e.reads_dword_at_8, e.tail_jmp, e.score, e.verdict, c.want);
            if (strcmp(e.verdict, c.want) != 0 || !score_ok) { printf("PR=FAIL %s\n", c.name); fails++; }
        }
        printf("PR=%s (%d falhas)\n", fails ? "FAIL" : "PASS", fails);
        return fails ? 1 : 0;
    }

    // --cal-drive <pid> <L> <gt> : exercita TODAS as vias negativas do calibrador, corrompendo
    // um campo por vez na VM do alvo e conferindo o código de erro exato.
    if (!strcmp(argv[1], "--cal-drive")) {
        DWORD vpid = argc > 2 ? (DWORD)strtoul(argv[2], NULL, 10) : 0;
        unsigned long long L = argc > 3 ? strtoull(argv[3], NULL, 0) : 0;
        unsigned long long gt = argc > 4 ? strtoull(argv[4], NULL, 0) : 0;
        HANDLE hp = OpenProcess(PROCESS_ALL_ACCESS, FALSE, vpid);
        if (!hp) { printf("CAL=FAIL OpenProcess\n"); return 1; }
        int fails = 0;
        struct Case { const char* want; unsigned long long off; unsigned char v; unsigned long long wide; int is_wide; };
        // ordem: caso nomeado, offset, byte novo (ou qword novo quando is_wide)
        auto run_case = [&](const char* label, const char* want, unsigned long long va,
                            unsigned long long newv, int wide) -> void {
            unsigned char save[8] = {0}; SIZE_T g = 0;
            ReadProcessMemory(hp, (void*)(ULONG_PTR)va, save, wide ? 8 : 1, &g);
            SIZE_T bw = 0;
            WriteProcessMemory(hp, (void*)(ULONG_PTR)va, &newv, wide ? 8 : 1, &bw);
            ScReport sc; memset(&sc, 0, sizeof(sc));
            int ok = sc_validate(hp, L, &sc);
            sc_validate_sample_tstring(vpid, "rcm_selftest.exe", gt, &sc);   // SEMPRE: a amostra de
            // TString só era checada quando o resto falhava, e os casos de TString davam "ok".
            int all = ok && sc.tstring_ok == 1;
            printf("CAL[%s] ok=%d reason=%s (esperado %s)\n", label, all, sc.reason, want);
            if (all || strcmp(sc.reason, want) != 0) { printf("CAL=FAIL %s: veio \"%s\"\n", label, sc.reason); fails++; }
            WriteProcessMemory(hp, (void*)(ULONG_PTR)va, save, wide ? 8 : 1, &bw);   // restaura
        };
        {   // 1. referência: estado bom
            ScReport sc; memset(&sc, 0, sizeof(sc));
            int ok = sc_validate(hp, L, &sc);
            if (ok) sc_validate_sample_tstring(vpid, "rcm_selftest.exe", gt, &sc);
            printf("CAL[ok] lua_state=%d gt=%d tstring=%d %llu ms\n", sc.lua_state_ok, sc.gt_ok, sc.tstring_ok, sc.ms);
            if (!ok || sc.lua_state_ok != 1 || sc.gt_ok != 1 || sc.tstring_ok != 1) { printf("CAL=FAIL referencia\n"); fails++; }
        }
        unsigned long long v7 = 7, v5b = 5, vzero = 0, vbad = 1;
        run_case("L.tt=7",      "INVALID_LUA_STATE_TAG", L + 0x00, v7, 0);
        run_case("L.top=0x10",  "INVALID_TOP",           L + 0x68, 0x10, 1);
        run_case("gt.tt=5",     "INVALID_GT_TAG",        gt + 0x00, v5b, 0);
        run_case("gt.lsize=0",  "INVALID_LSIZENODE",     gt + 0x05, vzero, 0);
        run_case("gt.node=1",   "INVALID_NODE",          gt + 0x28, vbad, 1);
        // ---- TString: usa a chave "typeof" (mesma amostra que a sonda empilha)
        {
            unsigned long long tv = 0, val = 0, ts = 0; int tt = 0;   // ts em 64 bits: com int
            // o ponteiro era truncado (0xFFFFFFFFA7FC0800) e o WriteProcessMemory ia para endereco invalido
            if (tobject_find_global(vpid, "rcm_selftest.exe", gt, "typeof", &tv, &val, &tt)) {
                unsigned char b[16]; SIZE_T g = 0;
                if (ReadProcessMemory(hp, (void*)(ULONG_PTR)(tv + 0x10), b, 16, &g) && g == 16) {
                    memcpy(&ts, b, 8);
                    printf("CAL[tstring] ts=0x%llX (chave \"typeof\")\n", ts);
                    // end-to-end: com o TString da chave corrompido, a resolução do global falha
                    run_case("ts.tt=4", "INVALID_TSTRING_TAG", ts + 0x00, 4, 0);
                    // unitário: os códigos de len/data são do sc_validate_tstring e precisam ser
                    // exercitados direto -- corromper len quebra o próprio tobject_find_global
                    // (que compara len), e o motivo viraria KEY_NOT_FOUND.
                    auto ts_case = [&](const char* label, const char* want, unsigned long long va,
                                       unsigned long long newv, int wide) -> void {
                        unsigned char save[8] = {0}; SIZE_T g2 = 0, bw = 0;
                        ReadProcessMemory(hp, (void*)(ULONG_PTR)va, save, wide ? 8 : 1, &g2);
                        WriteProcessMemory(hp, (void*)(ULONG_PTR)va, &newv, wide ? 8 : 1, &bw);
                        ScReport sc2; memset(&sc2, 0, sizeof(sc2));
                        int ok2 = sc_validate_tstring(hp, ts, &sc2, NULL);
                        printf("CAL[%s] ok=%d reason=%s (esperado %s)\n", label, ok2, sc2.reason, want);
                        if (ok2 || strcmp(sc2.reason, want) != 0) { printf("CAL=FAIL %s: veio \"%s\"\n", label, sc2.reason); fails++; }
                        WriteProcessMemory(hp, (void*)(ULONG_PTR)va, save, wide ? 8 : 1, &bw);
                    };
                    ts_case("ts.len=0",  "INVALID_TSTRING_LEN",  ts + 0x14, 0, 1);
                    ts_case("ts.len=2G", "INVALID_TSTRING_DATA", ts + 0x14, 0x20000000ULL, 1);
                }
            } else printf("CAL=FAIL nao resolvel a chave typeof\n"), fails++;
        }
        CloseHandle(hp);
        printf("CAL=%s (%d falhas)\n", fails ? "FAIL" : "PASS", fails);
        return fails ? 1 : 0;
    }

    // --cv-drive <pid> <L> <gt> <rva_ok> <rva_status> <rva_fault>
    // Prova o DIAGNOSTICO: tres candidatos sinteticos tem de ser classificados em tres classes
    // distintas (VALID com string / INVALID por RAX / INVALID por excecao).
    if (!strcmp(argv[1], "--cv-drive")) {
        DWORD vpid = argc > 2 ? (DWORD)strtoul(argv[2], NULL, 10) : 0;
        unsigned long long L = argc > 3 ? strtoull(argv[3], NULL, 0) : 0;
        unsigned long long gt = argc > 4 ? strtoull(argv[4], NULL, 0) : 0;
        unsigned long long r_ok = argc > 5 ? strtoull(argv[5], NULL, 0) : 0;
        unsigned long long r_st = argc > 6 ? strtoull(argv[6], NULL, 0) : 0;
        unsigned long long r_fl = argc > 7 ? strtoull(argv[7], NULL, 0) : 0;
        RcEngine e;
        if (!rcm_open(&e, vpid, "rcm_selftest.exe")) { printf("CV=FAIL motor\n"); return 1; }
        XsReport xs; memset(&xs, 0, sizeof(xs));
        xs.base = e.base; xs.nodes = 3;
        xs.list[0].func_rva = r_ok; xs.list[0].score = 10;
        xs.list[1].func_rva = r_st; xs.list[1].score = 5;
        xs.list[2].func_rva = r_fl; xs.list[2].score = 1;
        unsigned long long only[3] = { r_ok, r_st, r_fl };
        CvReport cv; memset(&cv, 0, sizeof(cv));
        cv_validate_mod(&e, &xs, "rcm_selftest.exe", L, gt, 0x1234, only, 3, &cv);
        rcm_close(&e);

        int fails = 0;
        // esperado: exatamente 1 VALID, 2 INVALID, com as classes certas
        int nval = 0, nrax = 0, nexc = 0;
        for (int i = 0; i < cv.n_cand; i++) {
            CvProbe* p = &cv.probes[i];
            if (p->status_lua_ok && p->ret_is_string) nval++;
            if (!p->faulted && p->called && !p->status_lua_ok) nrax++;
            if (p->faulted) nexc++;
        }
        printf("CV=validos:%d rax_nao_ok:%d excecoes:%d sondados:%d %llu ms\n",
               nval, nrax, nexc, cv.n_probed, cv.total_ms);
        if (nval != 1) { printf("CV=FAIL esperava 1 valido com string\n"); fails++; }
        if (nrax != 1) { printf("CV=FAIL esperava 1 invalido por RAX\n"); fails++; }
        if (nexc != 1) { printf("CV=FAIL esperava 1 invalido por excecao\n"); fails++; }
        // a string do candidato valido tem de ser lida corretamente ("Instance")
        for (int i = 0; i < cv.n_cand; i++)
            if (cv.probes[i].status_lua_ok && strcmp(cv.probes[i].ret_str, "Instance") != 0) {
                printf("CV=FAIL string do retorno = \"%s\" (esperado \"Instance\")\n", cv.probes[i].ret_str);
                fails++;
            }
        printf("CV=%s\n", fails ? "FAIL" : "PASS");
        return fails ? 1 : 0;
    }

    DWORD pid = (DWORD)strtoul(argv[1], NULL, 10);
    unsigned long long rva_add = argc > 2 ? strtoull(argv[2], NULL, 0) : 0;
    unsigned long long rva_flt = argc > 3 ? strtoull(argv[3], NULL, 0) : 0;
    unsigned long long rva_ret = argc > 4 ? strtoull(argv[4], NULL, 0) : 0;

    RcEngine e;
    if (!rcm_open(&e, pid, "rcm_selftest.exe")) { printf("SELFTEST=FAIL (motor nao abriu)\n"); return 1; }
    int fails = 0;
    RcResult r;

    unsigned long long got = 0;
    int ok = rcm_call(&e, e.base + rva_add, 0x1111, 0x2222, 0x3333, 0x4444, &r, 2000);
    unsigned long long want = 0x1111ULL + 0x2222ULL + 0x3333ULL + 0x4444ULL;
    got = r.rax;
    printf("SELFTEST soma4: chamado=%d fault=%d rax=0x%llX esperado=0x%llX %llu ms ex=0x%llX rip=0x%llX -> %s\n",
           ok, r.faulted, got, want, r.elapsed_ms, r.ex_code, r.ex_rip,
           (ok && !r.faulted && got == want) ? "PASS" : "FAIL");
    if (!(ok && !r.faulted && got == want)) fails++;

    ok = rcm_call(&e, e.base + rva_flt, 0, 0, 0, 0, &r, 2000);
    printf("SELFTEST fault: chamado=%d fault=%d %llu ms -> %s\n",
           ok, r.faulted, r.elapsed_ms, (ok && r.faulted) ? "PASS" : "FAIL");
    if (!(ok && r.faulted)) fails++;

    ok = rcm_call(&e, e.base + rva_ret, 0, 0, 0, 0, &r, 2000);
    printf("SELFTEST ret: chamado=%d fault=%d rax=0x%llX -> %s\n",
           ok, r.faulted, r.rax, (ok && !r.faulted && r.rax == 0x1234) ? "PASS" : "FAIL");
    if (!(ok && !r.faulted && r.rax == 0x1234)) fails++;

    // depois de uma AV capturada, o alvo tem de continuar executando chamadas
    ok = rcm_call(&e, e.base + rva_add, 1, 2, 3, 4, &r, 2000);
    printf("SELFTEST pos-fault: chamado=%d fault=%d rax=%llu esperado=10 -> %s\n",
           ok, r.faulted, r.rax, (ok && !r.faulted && r.rax == 10) ? "PASS" : "FAIL");
    if (!(ok && !r.faulted && r.rax == 10)) fails++;

    HANDLE hp = OpenProcess(SYNCHRONIZE, FALSE, pid);
    int alive = hp && WaitForSingleObject(hp, 0) == WAIT_TIMEOUT;
    if (hp) CloseHandle(hp);
    printf("SELFTEST alvo_vivo=%d\n", alive);
    if (!alive) fails++;

    rcm_close(&e);
    printf("SELFTEST=%s (%d falhas)\n", fails ? "FAIL" : "PASS", fails);
    return fails ? 1 : 0;
}