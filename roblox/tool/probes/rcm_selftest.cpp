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

static volatile long long g_calls = 0;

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
    printf("VMVICTIM pid=%lu L=0x%llX gt=0x%llX ok=0x%llX status=0x%llX fault=0x%llX\n",
           GetCurrentProcessId(), vi.l, vi.gt, vi.rva_ok, vi.rva_status, vi.rva_fault);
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
    printf("VICTIM pid=%lu base=0x%llX soma4=0x%llX fault=0x%llX ret=0x%llX\n",
           GetCurrentProcessId(), base,
           (unsigned long long)(ULONG_PTR)soma4 - base,
           (unsigned long long)(ULONG_PTR)fault - base,
           (unsigned long long)(ULONG_PTR)ret - base);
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