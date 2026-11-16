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
    WNDCLASSA wc; memset(&wc, 0, sizeof(wc));
    wc.lpfnWndProc = WndProc; wc.hInstance = GetModuleHandleA(NULL); wc.lpszClassName = "RcmVmVictim";
    RegisterClassA(&wc);
    CreateWindowExA(0, "RcmVmVictim", "rcm vm victim", WS_OVERLAPPEDWINDOW, 0, 0, 320, 200, NULL, NULL, wc.hInstance, NULL);
    VmLuaInfo vi; memset(&vi, 0, sizeof(vi));
    if (!vmlua_build(&vi)) { printf("VMVICTIM=FAIL vmlua_build\n"); return 1; }
    printf("VMVICTIM pid=%lu L=0x%llX gt=0x%llX ok=0x%llX status=0x%llX fault=0x%llX fcall=0x%llX die=0x%llX anchor=0x%llX profile=0x%llX load5=0x%llX\n",
           GetCurrentProcessId(), vi.l, vi.gt, vi.rva_ok, vi.rva_status, vi.rva_fault, vi.rva_f_call,
           (unsigned long long)(ULONG_PTR)afi_die_fn - (unsigned long long)(ULONG_PTR)GetModuleHandleA(NULL),
           (unsigned long long)(ULONG_PTR)g_selftest_anchor - (unsigned long long)(ULONG_PTR)GetModuleHandleA(NULL),
           (unsigned long long)(ULONG_PTR)g_selftest_calls_profile - (unsigned long long)(ULONG_PTR)GetModuleHandleA(NULL),
           vi.rva_load5);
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