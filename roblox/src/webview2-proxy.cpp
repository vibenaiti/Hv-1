// webview2-proxy.cpp — DLL de carga legitima + proxy das 5 funcoes de WebView2Loader.
//
// PORQUE: o cliente importa WebView2Loader.dll da PROPRIA pasta. Ocupando esse nome, o loader do
// Windows carrega nosso codigo no START do processo — sem patch de codigo, sem RWX, sem thread
// remota, sem modificacao do executavel. E o modelo "carregado como o Wave", porem por canal
// suportado (Fishstrap file mods).
//
// COMPATIBILIDADE: as 5 funcoes originais sao encaminhadas para WebView2Loader_orig.dll (a original,
// renomeada no mesmo diretorio). Em x64 os argumentos vao em rcx/rdx/r8/r9, entao encaminhar 4
// argumentos cobre as assinaturas das 5 funcoes.
#include <windows.h>
#include <stdio.h>
#include <string.h>

static HMODULE g_self = NULL;
static HMODULE g_orig = NULL;
static char g_dir[MAX_PATH] = {0};

static void proof(const char* stage) {
    char host[MAX_PATH] = {0}, mod[MAX_PATH] = {0};
    GetModuleFileNameA(NULL, host, MAX_PATH);
    if (g_self) GetModuleFileNameA(g_self, mod, MAX_PATH);
    HANDLE f = CreateFileA("C:\\hv\\webview2-proxy.log", GENERIC_WRITE, FILE_SHARE_READ, NULL,
                           CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f != INVALID_HANDLE_VALUE) {
        char buf[1024];
        int n = _snprintf_s(buf, sizeof(buf), _TRUNCATE,
            "PROXY-LOADED\r\nstage=%s\r\npid=%lu\r\nhost=%s\r\nhost_base=%p\r\ndll=%s\r\n"
            "thread=%lu\r\norig=%s\r\n",
            stage, GetCurrentProcessId(), host, (void*)GetModuleHandleA(NULL), mod,
            GetCurrentThreadId(), g_orig ? "carregada" : "ausente");
        DWORD w = 0;
        WriteFile(f, buf, (DWORD)n, &w, NULL);
        CloseHandle(f);
    }
}

// carrega a DLL original (no mesmo diretorio da nossa), uma vez
static void ensure_orig(void) {
    if (g_orig) return;
    char path[MAX_PATH];
    if (g_dir[0]) _snprintf_s(path, sizeof(path), _TRUNCATE, "%sWebView2Loader_orig.dll", g_dir);
    else _snprintf_s(path, sizeof(path), _TRUNCATE, "WebView2Loader_orig.dll");
    g_orig = LoadLibraryA(path);
}

static FARPROC orig(const char* name) {
    ensure_orig();
    if (!g_orig) return NULL;
    return GetProcAddress(g_orig, name);
}

// Assinaturas genericas: em x64 os 4 primeiros argumentos vao em rcx/rdx/r8/r9.
#define FWD(name)                                                              \
    typedef HRESULT(WINAPI* pfn_##name)(void*, void*, void*, void*);           \
    extern "C" __declspec(dllexport) HRESULT WINAPI name(void* a, void* b, void* c, void* d) { \
        pfn_##name f = (pfn_##name)orig(#name);                                \
        if (!f) return (HRESULT)0x8007007EL; /* ERROR_MOD_NOT_FOUND */         \
        return f(a, b, c, d);                                                  \
    }

FWD(CompareBrowserVersions)
FWD(CreateCoreWebView2Environment)
FWD(CreateCoreWebView2EnvironmentWithOptions)
FWD(GetAvailableCoreWebView2BrowserVersionString)
FWD(GetAvailableCoreWebView2BrowserVersionStringWithOptions)

BOOL WINAPI DllMain(HINSTANCE h, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_self = h;
        DisableThreadLibraryCalls(h);
        GetModuleFileNameA(h, g_dir, MAX_PATH);
        // corta o nome do arquivo, guardando o diretorio com barra final
        for (int i = (int)strlen(g_dir) - 1; i >= 0; i--) {
            if (g_dir[i] == '\\' || g_dir[i] == '/') { g_dir[i + 1] = 0; break; }
        }
        // Roda na inicializacao do processo, no thread do loader. NAO criar thread (o alvo mata).
        proof("process-attach");
    }
    return TRUE;
}