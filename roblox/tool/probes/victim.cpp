// victim.cpp — alvo de controle da bancada: janela Win32 com message loop classico.
// Serve para medir hot-patch sem ambiguidade sobre qual API o alvo usa.
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>

static LRESULT CALLBACK WndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_DESTROY) { PostQuitMessage(0); return 0; }
    return DefWindowProcA(h, m, w, l);
}

int main(int argc, char** argv) {
    // modo console puro: alternativa ao loop de mensagens (para testar hooks em Sleep)
    if (argc > 1 && !strcmp(argv[1], "sleep")) {
        printf("victim(sleep) pid=%lu\n", GetCurrentProcessId());
        for (;;) Sleep(100);
    }
    // modo spinw: chama PeekMessageW em laco apertado — o hook do hv_load e em PeekMessageW
    if (argc > 1 && !strcmp(argv[1], "spinw")) {
        printf("victim(spinw) pid=%lu\n", GetCurrentProcessId());
        for (;;) { MSG m; PeekMessageW(&m, NULL, 0, 0, PM_REMOVE); Sleep(1); }
    }
    // modo spinw-crash: spinw que provoca uma AV nao tratada depois de 2.5 s.
    // Existe para exercitar a captura de crash do payload (exc-<pid>-<tick>.json), que ate 2026-11-14
    // estava implementada e nunca tinha sido disparada.
    if (argc > 1 && !strcmp(argv[1], "spinw-crash")) {
        printf("victim(spinw-crash) pid=%lu\n", GetCurrentProcessId());
        fflush(stdout);
        // atraso configuravel: hv_load leva ~3 s para mapear a imagem, entao 2500 ms fazia o alvo
        // morrer NO MEIO da injecao e o dump saia intermitente (medido: 2/5 e 3/5 validos).
        int delay = (argc > 2) ? atoi(argv[2]) : 2500;
        if (delay < 500) delay = 500;
        ULONGLONG t0 = GetTickCount64();
        while (GetTickCount64() - t0 < (ULONGLONG)delay) { MSG m; PeekMessageW(&m, NULL, 0, 0, PM_REMOVE); Sleep(1); }
        printf("victim: provocando AV agora\n");
        fflush(stdout);
        *(volatile int*)0 = 1;
    }
    // modo spin: chama PeekMessageA em laco apertado — prova se o hot-patch dispara
    if (argc > 1 && !strcmp(argv[1], "spin")) {
        printf("victim(spin) pid=%lu\n", GetCurrentProcessId());
        for (;;) { MSG m; PeekMessageA(&m, NULL, 0, 0, PM_REMOVE); Sleep(1); }
    }
    WNDCLASSA wc; memset(&wc, 0, sizeof(wc));
    wc.lpfnWndProc = WndProc;
    wc.hInstance = GetModuleHandleA(NULL);
    wc.lpszClassName = "HvVictim";
    RegisterClassA(&wc);
    HWND hwnd = CreateWindowExA(0, "HvVictim", "hv victim", WS_OVERLAPPEDWINDOW,
                                100, 100, 400, 300, NULL, NULL, wc.hInstance, NULL);
    ShowWindow(hwnd, SW_SHOW);
    printf("victim(gui) pid=%lu hwnd=%p\n", GetCurrentProcessId(), (void*)hwnd);
    MSG msg;
    while (GetMessageA(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageA(&msg);
    }
    return 0;
}