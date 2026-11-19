// win32k_bench.cpp — v1.23: alvo de bancada DETERMINISTICO para o vetor "Win32k synchronous dispatch".
//
// Cria uma janela real, faz pump de mensagens e LOGA cada mensagem recebida (msg/ wparam/ lparam).
// Serve para responder, por medicao, a pergunta da spec: uma mensagem customizada (0x04D3) com
// WParam = ponteiro remoto faz o alvo executar codigo?
//
// Saida (stdout, uma linha por evento):
//   WB pid=<pid> hwnd=0x... class=HvBenchWnd
//   WB MSG msg=0x.... wparam=0x... lparam=0x...
//   WB CANARY exec=0            (numero de vezes que um "stub" foi executado; sempre 0 aqui)
//   WB ALIVE t=<ms>
//
// Uso: win32k_bench.exe <ms>
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static long g_msgs = 0;
static long g_custom = 0;

static LRESULT CALLBACK wnd_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    g_msgs++;
    if (msg == 0x04D3) {
        g_custom++;
        printf("WB CUSTOM msg=0x%04X wparam=0x%llX lparam=0x%llX (recebida; executar o ponteiro NAO e' papel do WndProc)\n",
               msg, (unsigned long long)wp, (unsigned long long)lp);
        fflush(stdout);
        return 0;
    }
    if (msg == WM_CLOSE) { PostQuitMessage(0); return 0; }
    return DefWindowProcA(h, msg, wp, lp);
}

int main(int argc, char** argv) {
    // Controle POSITIVO: --send 0xHWND  -> entrega 0x04D3 pelo caminho normal do user32
    // (prova que a janela/pump do alvo estao vivos e que a bancada mede entrega de verdade)
    if (argc > 2 && !strcmp(argv[1], "--send")) {
        HWND h = (HWND)(uintptr_t)_strtoui64(argv[2], NULL, 0);
        DWORD_PTR res = 0;
        LRESULT r = SendMessageTimeoutA(h, 0x04D3, 0x1111, 0x2222, SMTO_NORMAL, 2000, &res);
        printf("CTL send hwnd=0x%llX ok=%lld result=0x%llX err=%lu\n",
               (unsigned long long)(uintptr_t)h, (long long)r, (unsigned long long)res,
               r ? 0UL : GetLastError());
        return r ? 0 : 3;
    }
    int ms = (argc > 1) ? atoi(argv[1]) : 15000;
    // v1.32 M2: crash PROVOCADO e deterministico, para provar que a captura do VEH grava
    // EXC_CODE/RIP/RSP/TID (controle positivo). Sem isso, "0 eventos" nao distingue VEH quebrado
    // de ausencia de excecao.
    if (argc > 2 && !strcmp(argv[1], "--crash-after")) {
        int delay = atoi(argv[2]);
        printf("WB CRASH_ARMED pid=%lu in_ms=%d\n", GetCurrentProcessId(), delay);
        fflush(stdout);
        Sleep(delay);
        printf("WB CRASH_NOW pid=%lu tick=%llu\n", GetCurrentProcessId(), (unsigned long long)GetTickCount64());
        fflush(stdout);
        *(volatile int*)(uintptr_t)0 = 1;      // AV em endereco 0 (RIP conhecido pelo log)
        printf("WB CRASH_SURVIVED pid=%lu (nao deveria imprimir)\n", GetCurrentProcessId());
        return 0;
    }
    WNDCLASSA wc; memset(&wc, 0, sizeof(wc));
    wc.lpfnWndProc = wnd_proc;
    wc.hInstance = GetModuleHandleA(NULL);
    wc.lpszClassName = "HvBenchWnd";
    wc.hCursor = LoadCursorA(NULL, (LPCSTR)IDC_ARROW);
    if (!RegisterClassA(&wc)) { printf("WB FAIL: RegisterClass err=%lu\n", GetLastError()); return 2; }
    HWND h = CreateWindowExA(0, "HvBenchWnd", "hv1 win32k bench", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                             100, 100, 420, 240, NULL, NULL, wc.hInstance, NULL);
    if (!h) { printf("WB FAIL: CreateWindow err=%lu\n", GetLastError()); return 3; }
    printf("WB pid=%lu hwnd=0x%llX class=HvBenchWnd\n", GetCurrentProcessId(), (unsigned long long)(uintptr_t)h);
    fflush(stdout);

    ULONGLONG t0 = GetTickCount64();
    MSG m;
    while (GetTickCount64() - t0 < (ULONGLONG)ms) {
        while (PeekMessageA(&m, NULL, 0, 0, PM_REMOVE)) {
            TranslateMessage(&m);
            DispatchMessageA(&m);
        }
        Sleep(10);
    }
    printf("WB DONE msgs=%ld custom=%ld canary_exec=0\n", g_msgs, g_custom);
    fflush(stdout);
    DestroyWindow(h);
    return 0;
}