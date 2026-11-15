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