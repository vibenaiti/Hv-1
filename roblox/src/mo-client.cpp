// mo-client.cpp — payload injetado (prova de execucao DENTRO do processo alvo).
// Ao ser carregada, grava a prova e o estado do hospedeiro. Base para o executor in-process.
#include <windows.h>
#include <stdio.h>

static HMODULE g_self = NULL;

static DWORD WINAPI work(LPVOID) {
    char mod[MAX_PATH] = {0};
    GetModuleFileNameA(g_self, mod, MAX_PATH);
    char host[MAX_PATH] = {0};
    GetModuleFileNameA(NULL, host, MAX_PATH);

    HANDLE f = CreateFileA("C:\\hv\\inject-proof.log", GENERIC_WRITE, FILE_SHARE_READ, NULL,
                           CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f != INVALID_HANDLE_VALUE) {
        char buf[768];
        int n = _snprintf_s(buf, sizeof(buf), _TRUNCATE,
            "INJECT-OK\r\npid=%lu\r\nhost=%s\r\nhost_base=%p\r\ndll=%s\r\n",
            GetCurrentProcessId(), host, (void*)GetModuleHandleA(NULL), mod);
        DWORD w = 0;
        WriteFile(f, buf, (DWORD)n, &w, NULL);
        CloseHandle(f);
    }
    return 0;
}

BOOL WINAPI DllMain(HINSTANCE h, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_self = h;
        DisableThreadLibraryCalls(h);
        CreateThread(NULL, 0, work, NULL, 0, NULL);
    }
    return TRUE;
}

// Export necessario para SetWindowsHookEx: o alvo carrega esta DLL pelo loader dele e chama este
// proc com o mesmo RVA. E o caminho de injecao "legitimo" (nao cria thread, nao usa APC).
extern "C" __declspec(dllexport) LRESULT CALLBACK HvHookProc(int nCode, WPARAM wParam, LPARAM lParam) {
    return CallNextHookEx(NULL, nCode, wParam, lParam);
}
