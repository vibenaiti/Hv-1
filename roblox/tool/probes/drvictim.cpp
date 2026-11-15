// drvictim.cpp — alvo de CONTROLE do interceptor por hardware breakpoint.
//
// Chama uma funcao quente com argumentos CONHECIDOS, para provar que o par (VEH in-process +
// SetThreadContext de fora) entrega RCX/RDX/R8/R9 exatos — antes de armar em qualquer coisa do
// cliente. A funcao e' marcada noinline e o RVA e' impresso no inicio.
//
// Uso: drvictim.exe    -> imprime "hot_rva=0x..." e entra em loop de mensagens chamando hot()
#include <windows.h>
#include <stdio.h>
#include <string.h>

static volatile unsigned long long g_calls = 0;
static volatile unsigned long long g_rcx = 0, g_rdx = 0;

// argumentos: rcx = 0xA1A1A1A1, rdx = ponteiro do buffer, r8 = 0xC3C3, r9 = 0xD4D4
__declspec(noinline) unsigned long long hot(unsigned long long a, void* p, unsigned long long c, unsigned long long d) {
    g_calls++;
    g_rcx = a;
    g_rdx = (unsigned long long)(ULONG_PTR)p;
    return a ^ c ^ d ^ (unsigned long long)(ULONG_PTR)p;
}

static LRESULT CALLBACK WndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_DESTROY) { PostQuitMessage(0); return 0; }
    return DefWindowProcA(h, m, w, l);
}

int main(void) {
    static unsigned char buf[64];
    memset(buf, 0x5A, sizeof(buf));
    printf("drvictim pid=%lu hot_rva=0x%llX buf_va=0x%llX\n", GetCurrentProcessId(),
           (unsigned long long)((ULONG_PTR)&hot - (ULONG_PTR)GetModuleHandleA(NULL)),
           (unsigned long long)(ULONG_PTR)buf);
    fflush(stdout);

    WNDCLASSA wc; memset(&wc, 0, sizeof(wc));
    wc.lpfnWndProc = WndProc;
    wc.hInstance = GetModuleHandleA(NULL);
    wc.lpszClassName = "HvDrVictim";
    RegisterClassA(&wc);
    HWND hwnd = CreateWindowExA(0, "HvDrVictim", "hv dr victim", WS_OVERLAPPEDWINDOW,
                                140, 140, 400, 300, NULL, NULL, wc.hInstance, NULL);
    ShowWindow(hwnd, SW_SHOW);

    for (;;) {
        MSG msg;
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
        hot(0xA1A1A1A1ULL, buf, 0xC3C3ULL, 0xD4D4ULL);
        Sleep(2);
        static ULONGLONG last = 0;
        ULONGLONG now = GetTickCount64();
        if (now - last > 2000) {
            last = now;
            printf("STATE calls=%llu last_arg=0x%llX\n", g_calls, g_rcx);
            fflush(stdout);
        }
    }
    return 0;
}