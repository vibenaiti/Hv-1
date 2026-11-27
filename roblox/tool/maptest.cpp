// maptest.cpp — v1.24: DLL de PROVA para o mapeador manual.
//
// Sem CRT (link /NODEFAULTLIB /ENTRY:DllMain): so' importa CreateEventA/SetEvent/GetCurrentProcessId
// de kernel32, que sao exatamente os imports que o mapeador resolve pela IAT usando o PEB do alvo.
// No DLL_PROCESS_ATTACH cria e sinaliza o evento "Global\hv124_map_<pid>": se o injetor conseguir
// ABRIR esse evento pelo nome, o DllMain da imagem MAPEADA A MAO rodou de fato.
#include <windows.h>

// Ponteiro absoluto em .data -> OBRIGA a imagem a ter .reloc (IMAGE_REL_BASED_DIR64). Sem relocations
// aplicadas, esta chamada pula para o vazio: o evento nao nasce e o teste distingue "mapper quebrado"
// de "DLL nao executou".
static int __cdecl add1(int x) { return x + 1; }
typedef int(__cdecl* FNP)(int);
FNP g_tab[2] = { add1, add1 };
volatile int g_marker = 0;

BOOL WINAPI DllMain(HINSTANCE hinst, DWORD reason, LPVOID reserved) {
    (void)hinst; (void)reserved;
    if (reason == DLL_PROCESS_ATTACH) {
        int via_tab = g_tab[0](41);      // reloc quebrada -> salta para endereco invalido aqui
        g_marker = via_tab;
        if (via_tab != 42) return TRUE;  // nao cria o evento: a causa fica identificavel
        char buf[64];
        const char* pre = "Global\\hv124_map_";
        int i = 0;
        unsigned long pid = (unsigned long)GetCurrentProcessId();
        while (pre[i] && i < 32) { buf[i] = pre[i]; i++; }
        char tmp[16];
        int n = 0;
        if (!pid) tmp[n++] = '0';
        while (pid) { tmp[n++] = (char)('0' + (pid % 10)); pid /= 10; }
        while (n) buf[i++] = tmp[--n];
        buf[i] = 0;
        HANDLE ev = CreateEventA(NULL, TRUE, FALSE, buf);
        if (ev) SetEvent(ev);
    }
    return TRUE;
}