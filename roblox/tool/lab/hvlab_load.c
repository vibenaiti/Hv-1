// hvlab_load.c — payload minimo de bancada: DLL que prova "modulo nosso carregado no alvo".
// DllMain: marca 0x48564C4F414431 ("HVLOAD1") + pid no alto, cria evento nomeado hvlab_load_<pid>,
// guarda o path do modulo. Exports: HvMarker, HvPing, HvPath. Sem thread, sem hook, sem I/O.
#include <windows.h>

static volatile unsigned long long g_marker = 0;
static char g_path[260];
static HANDLE g_ev = NULL;

static void append_udec(char *s, unsigned long v) {
    char tmp[16]; int i = 0;
    if (!v) tmp[i++] = '0';
    while (v) { tmp[i++] = (char)('0' + (v % 10)); v /= 10; }
    while (i > 0) *s++ = tmp[--i];
    *s = 0;
}

BOOL WINAPI DllMain(HINSTANCE h, DWORD reason, LPVOID r) {
    (void)r;
    if (reason == DLL_PROCESS_ATTACH) {
        char name[64] = "hvlab_load_";
        DisableThreadLibraryCalls(h);
        g_marker = 0x48564C4F414431ULL | ((unsigned long long)GetCurrentProcessId() << 32);
        append_udec(name + 11, GetCurrentProcessId());
        g_ev = CreateEventA(NULL, TRUE, TRUE, name);   // handle mantido: objeto nomeado sobrevive
        GetModuleFileNameA(h, g_path, 260);
    }
    return TRUE;
}

__declspec(dllexport) unsigned long long HvMarker(void) { return g_marker; }
__declspec(dllexport) unsigned long long HvPing(void) { return 0x1234; }
__declspec(dllexport) const char *HvPath(void) { return g_path; }