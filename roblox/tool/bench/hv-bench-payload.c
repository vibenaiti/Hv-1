// hv-bench-payload.c — v1.63 E4: PAYLOAD de teste da bancada (DLL mapeada pelo hv_load.exe).
//
// É o efeito observável do cenário inject_payload_roundtrip: o hv_load faz manual-map desta DLL no
// alvo de bancada e chama HvBoot() a cada PeekMessageW (o entry point NÃO é chamado — o detour do
// hv_load evita o entry por design, "CRT de imagem mapeada travou o thread, medido"). Cada disparo
// materializa C:\hv\bench\proof\payload-<pid>.json com pid, base mapeada, contagem de ticks e
// instantes — prova lida de FORA do processo pelo bench_run.
//
// SEM CRT, DE PROPÓSITO: a primeira versão usava CRT estático e o alvo morreu no primeiro disparo do
// detour (0xC0000005, medido). Aqui: /ENTRY:DllMain + /NODEFAULTLIB + só kernel32 — o DllMain existe
// como entry (contrato de DLL), mas quem prova execução é o HvBoot.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

typedef unsigned long long u64;

static volatile long long g_ticks = 0;
static u64 g_t0 = 0;

// ---------------------------------------------------------------- helpers sem CRT
static char* put_str(char* p, const char* s) { while (*s) *p++ = *s++; return p; }
static char* put_u64(char* p, u64 v) {
    char t[24]; int n = 0;
    if (!v) { *p++ = '0'; return p; }
    while (v) { t[n++] = (char)('0' + (v % 10)); v /= 10; }
    while (n) *p++ = t[--n];
    return p;
}
static char* put_hex(char* p, u64 v) {
    *p++ = '0'; *p++ = 'x';
    int started = 0;
    for (int sh = 60; sh >= 0; sh -= 4) {
        int d = (int)((v >> sh) & 0xF);
        if (!started && !d && sh) continue;
        started = 1;
        *p++ = (char)(d < 10 ? '0' + d : 'A' + (d - 10));
    }
    return p;
}

static void write_proof(const char* why) {
    // path: C:\hv\bench\proof\payload-<pid>.json(.tmp)
    char path[220], tmp[228];
    char* p = path;
    p = put_str(p, "C:\\hv\\bench\\proof\\payload-");
    p = put_u64(p, (u64)GetCurrentProcessId());
    int i = (int)(p - path);
    const char* ext = ".json"; int k = 0; while (ext[k]) { path[i + k] = ext[k]; k++; } path[i + k] = 0;
    int j = 0; while (path[j]) { tmp[j] = path[j]; j++; }
    const char* suf = ".tmp"; int m = 0; while (suf[m]) { tmp[j + m] = suf[m]; m++; } tmp[j + m] = 0;

    u64 base = 0;
    MEMORY_BASIC_INFORMATION mbi;
    if (VirtualQuery((LPCVOID)&write_proof, &mbi, sizeof(mbi))) base = (u64)(ULONG_PTR)mbi.AllocationBase;

    char buf[512]; char* b = buf;
    b = put_str(b, "{\"marker\":\"hv-bench-payload\",\"pid\":");
    b = put_u64(b, (u64)GetCurrentProcessId());
    b = put_str(b, ",\"base\":\""); b = put_hex(b, base); b = put_str(b, "\",\"ticks\":");
    b = put_u64(b, (u64)g_ticks);
    b = put_str(b, ",\"first_ts_ms\":");
    b = put_u64(b, g_t0);
    b = put_str(b, ",\"last_ts_ms\":");
    b = put_u64(b, GetTickCount64());
    b = put_str(b, ",\"why\":\""); b = put_str(b, why); b = put_str(b, "\"}\n");
    *b = 0;

    HANDLE f = CreateFileA(tmp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) return;
    DWORD wrote = 0;
    WriteFile(f, buf, (DWORD)(b - buf), &wrote, NULL);
    CloseHandle(f);
    MoveFileExA(tmp, path, MOVEFILE_REPLACE_EXISTING);
}

// entry point da DLL (/ENTRY:DllMain). O hv_load NÃO o chama (por design); existe como contrato.
BOOL WINAPI DllMain(HINSTANCE h, DWORD reason, LPVOID reserved) {
    (void)h; (void)reason; (void)reserved;
    if (!g_t0) g_t0 = GetTickCount64();
    write_proof("dllmain");
    return TRUE;
}

// export chamado pelo detour do hv_load a cada PeekMessageW do alvo (rcx=st do injector; ignorado)
__declspec(dllexport) void HvBoot(void) {
    if (!g_t0) g_t0 = GetTickCount64();
    long long n = InterlockedIncrement64(&g_ticks);
    if (n == 1 || (n % 64) == 0) write_proof("hvboot");
}
