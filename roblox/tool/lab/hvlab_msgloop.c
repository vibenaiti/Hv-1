// hvlab_msgloop.c — controle de bancada: janela message-only + loop GetMessage, para exercitar
// win32u!NtUserGetMessage do mesmo jeito que o pump do cliente. Posta-se WM_NULL para acordar.
#include <windows.h>
static LRESULT CALLBACK WndProc(HWND h, UINT m, WPARAM wp, LPARAM lp) { return DefWindowProcW(h, m, wp, lp); }
int main(void) {
    WNDCLASSW wc;
    MSG m;
    HWND h;
    ZeroMemory(&wc, sizeof(wc));
    wc.lpfnWndProc = WndProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"HvLabMsg";
    RegisterClassW(&wc);
    h = CreateWindowExW(0, L"HvLabMsg", L"hvlab", 0, 0, 0, 0, 0, HWND_MESSAGE, NULL, wc.hInstance, NULL);
    SetTimer(h, 1, 1, NULL);   // WM_TIMER a cada 1 ms: o loop volta em GetMessage sem poke externo
    while (GetMessageW(&m, NULL, 0, 0) > 0) { TranslateMessage(&m); DispatchMessageW(&m); }
    return 0;
}