// mo-client.cpp — payload in-process do HV-2, versao TICK (sem thread).
// MEDIDO em 2026-11-14: Hyperion mata thread criada de fora (NtCreateThreadEx devolve OK mas a
// thread termina com STATUS_INVALID_THREAD 0xC000071C) e NtSetContextThread cross-process trunca
// o RIP. O caminho que funciona e hot-patch de funcao quente: o codigo roda nas threads que ja
// existem. Portanto este modulo NAO cria thread: exporta HvTick(), chamado pelo detour.
#include <windows.h>
#include <stdio.h>

static HMODULE g_self = NULL;
static volatile LONG g_ticks = 0;

// Escreve a prova, de dentro do processo hospedeiro.
static void write_proof(void) {
    char host[MAX_PATH] = {0}, mod[MAX_PATH] = {0};
    GetModuleFileNameA(NULL, host, MAX_PATH);
    GetModuleFileNameA(g_self, mod, MAX_PATH);
    HANDLE f = CreateFileA("C:\\hv\\inject-proof.log", GENERIC_WRITE, FILE_SHARE_READ, NULL,
                           CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f != INVALID_HANDLE_VALUE) {
        char buf[1024];
        int n = _snprintf_s(buf, sizeof(buf), _TRUNCATE,
            "INJECT-OK\r\npid=%lu\r\nhost=%s\r\nhost_base=%p\r\ndll=%s\r\nticks=%ld\r\n"
            "method=hotpatch-tick\r\nthread=%lu\r\n",
            GetCurrentProcessId(), host, (void*)GetModuleHandleA(NULL), mod, g_ticks,
            GetCurrentThreadId());
        DWORD w = 0;
        WriteFile(f, buf, (DWORD)n, &w, NULL);
        CloseHandle(f);
    }
}

// Chamado a cada disparo do detour. Orcamento por tick: nao travar o alvo.
extern "C" __declspec(dllexport) void HvTick(void) {
    g_ticks++;
    if (g_ticks == 1 || (g_ticks % 60) == 0) write_proof();
}

extern "C" __declspec(dllexport) long HvTicks(void) { return g_ticks; }

BOOL WINAPI DllMain(HINSTANCE h, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_self = h;
        DisableThreadLibraryCalls(h);
        // NAO cria thread: medido que o alvo mata thread nova.
    }
    return TRUE;
}