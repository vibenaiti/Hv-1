// flashvictim.cpp — alvo de CONTROLE do modo --inject-flash (bancada local, sem cliente).
//
// O que ele prova, antes de gastar o cliente vivo: que o detour emitido por hv_b1.cpp (a) chega com
// os 5 argumentos na ORDEM da ABI x64 (rcx,rdx,r8,r9,[rsp+0x20]), (b) preserva os registradores
// volateis do ponto de hook, (c) executa UMA vez (one-shot) e (d) devolve o EAX para a secao
// compartilhada. `fake_luau_load` devolve um CODIGO POR ARGUMENTO ERRADO -- um "0" so' sai se todos
// os argumentos chegaram onde a ABI manda.
//
// Uso: flashvictim.exe [rva]   -> imprime o RVA de fake_luau_load e entra em loop de mensagens.
#include <windows.h>
#include <stdio.h>
#include <string.h>

static volatile unsigned long long g_calls = 0;
static volatile unsigned long long g_seen_L = 0, g_seen_size = 0, g_seen_env = 0;
static char g_seen_name[64] = {0};
static unsigned char g_head[8] = {0};

// int fake_luau_load(void* L, const char* chunkname, const char* data, size_t size, int env)
// noinline de proposito: o endereco tem que ser exato para o RVA que o controlador recebe.
__declspec(noinline) int fake_luau_load(void* L, const char* chunkname, const char* data, size_t size, int env) {
    g_calls++;
    g_seen_L = (unsigned long long)(ULONG_PTR)L;
    g_seen_size = (unsigned long long)size;
    g_seen_env = (unsigned long long)env;
    if (chunkname) { strncpy(g_seen_name, chunkname, sizeof(g_seen_name) - 1); }
    if (data && size >= 8) memcpy(g_head, data, 8);
    if (L != (void*)(ULONG_PTR)0xC0FFEEULL) return -1;   // rcx
    if (!chunkname || !chunkname[0]) return -2;          // rdx
    if (!data) return -3;                                // r8
    if (size == 0) return -4;                            // r9
    if (env != 0) return -5;                             // [rsp+0x20]
    return 0;
}

static LRESULT CALLBACK WndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_DESTROY) { PostQuitMessage(0); return 0; }
    return DefWindowProcA(h, m, w, l);
}

int main(void) {
    printf("flashvictim pid=%lu fake_luau_load_rva=0x%llX\n", GetCurrentProcessId(),
           (unsigned long long)((ULONG_PTR)&fake_luau_load - (ULONG_PTR)GetModuleHandleA(NULL)));
    fflush(stdout);
    WNDCLASSA wc; memset(&wc, 0, sizeof(wc));
    wc.lpfnWndProc = WndProc;
    wc.hInstance = GetModuleHandleA(NULL);
    wc.lpszClassName = "HvFlashVictim";
    RegisterClassA(&wc);
    HWND hwnd = CreateWindowExA(0, "HvFlashVictim", "hv flash victim", WS_OVERLAPPEDWINDOW,
                                120, 120, 420, 320, NULL, NULL, wc.hInstance, NULL);
    ShowWindow(hwnd, SW_SHOW);
    for (;;) {
        MSG msg;
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
        Sleep(1);
        // linha de estado a cada ~2 s, sem depender do controlador
        static ULONGLONG last = 0;
        ULONGLONG now = GetTickCount64();
        if (now - last > 2000) {
            last = now;
            printf("STATE calls=%llu L=0x%llX size=%llu env=%llu name=%s head=%02X%02X%02X%02X\n",
                   g_calls, g_seen_L, g_seen_size, g_seen_env, g_seen_name,
                   g_head[0], g_head[1], g_head[2], g_head[3]);
            fflush(stdout);
        }
    }
    return 0;
}