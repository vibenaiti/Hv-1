// proxyhost.cpp — valida o proxy no sandbox: carrega WebView2Loader.dll da pasta onde ele mora,
// confere os 5 exports e chama CompareBrowserVersions de verdade (encaminhado para a original).
#include <windows.h>
#include <stdio.h>

int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    char dir[MAX_PATH] = {0};
    GetModuleFileNameA(NULL, dir, MAX_PATH);
    for (int i = (int)strlen(dir) - 1; i >= 0; i--)
        if (dir[i] == '\\') { dir[i + 1] = 0; break; }
    char dll[MAX_PATH];
    _snprintf_s(dll, sizeof(dll), _TRUNCATE, "%sWebView2Loader.dll", dir);
    printf("carregando %s\n", dll);
    HMODULE h = LoadLibraryExA(dll, NULL, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!h) { printf("FAIL LoadLibrary err=%lu\n", GetLastError()); return 1; }
    printf("handle=%p\n", (void*)h);

    const char* names[] = {
        "CompareBrowserVersions",
        "CreateCoreWebView2Environment",
        "CreateCoreWebView2EnvironmentWithOptions",
        "GetAvailableCoreWebView2BrowserVersionString",
        "GetAvailableCoreWebView2BrowserVersionStringWithOptions"
    };
    int ok = 0;
    for (int i = 0; i < 5; i++) {
        FARPROC p = GetProcAddress(h, names[i]);
        printf("  %-56s %p\n", names[i], (void*)p);
        if (p) ok++;
    }
    printf("exports ok=%d/5\n", ok);

    typedef HRESULT(WINAPI* pCmp)(LPCWSTR, LPCWSTR, int*);
    pCmp cmp = (pCmp)GetProcAddress(h, "CompareBrowserVersions");
    if (cmp) {
        int r = -999;
        HRESULT hr = cmp(L"120.0.0.0", L"121.0.0.0", &r);
        printf("CompareBrowserVersions(120,121) hr=0x%08lX compare=%d (esperado <0)\n", (unsigned long)hr, r);
    }
    return 0;
}