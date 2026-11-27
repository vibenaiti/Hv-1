// hv-bench-target.c — v1.63 E4: ALVO DE BANCADA DESCARTÁVEL (nunca o cliente Roblox).
//
// Contrato com o MCP (bench_target.js):
//   argv: --id <bench_id> --token <tok> --state-dir <dir> --ttl-seconds <N>
//   - marcador "hv-bench-target" presente no binário E no state.json (protocolo de verificação);
//   - aloca um buffer de PADRÃO (4 KiB, conteúdo determinístico com o token) e um gatilho de crash
//     (qword; escrever 0xDEADBEEFCAFEBABE = falha controlada deliberada);
//   - reescreve <dir>\state.json a cada 500 ms (atômico: .tmp + MoveFileEx) com pid/base/build/token/
//     phase/ticks/endereços/uptime — é o protocolo de verificação do alvo;
//   - janela oculta de TOPO + loop PeekMessageW: o hv_load.exe instala o detour em user32!PeekMessageW
//     e precisa do pump (mesmo requisito do cliente: sem pump, nada dispara);
//   - TTL: encerra sozinho com exit 0 (phase=ttl-expired); kill externo é sempre possível (taskkill /f).
//
// Regra central da etapa: este binário é DESCARTÁVEL e isolado; nenhum dado do cliente é usado aqui.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

#define BENCH_MARKER  "hv-bench-target"
#define BENCH_BUILD   "hv-bench-target-v1"
#define CRASH_MAGIC   0xDEADBEEFCAFEBABEull
#define PATTERN_BYTES 4096

static char  g_id[128] = "bench-local";
static char  g_token[128] = "token-local";
static char  g_dir[MAX_PATH] = ".";
static DWORD g_ttl_ms = 300000;
static HMODULE g_self = NULL;
static unsigned char* g_pattern = NULL;      // 4 KiB RW (padrão determinístico)
static volatile uint64_t* g_crash = NULL;    // qword RW: gatilho de crash deliberado
static volatile LONG64 g_ticks = 0;          // ticks do pump (contador próprio, honesto)

static void state_path(char* out, DWORD cap) { _snprintf_s(out, cap, _TRUNCATE, "%s\\state.json", g_dir); }

static void write_state(const char* phase, unsigned long long extra) {
    char p[MAX_PATH], t[MAX_PATH];
    state_path(p, MAX_PATH);
    _snprintf_s(t, MAX_PATH, _TRUNCATE, "%s\\state.json.tmp", g_dir);
    FILE* f = fopen(t, "wb");
    if (!f) { printf("HV-BENCH-TARGET state-write-fail err=%lu\n", GetLastError()); return; }
    fprintf(f,
        "{\"marker\":\"%s\",\"id\":\"%s\",\"pid\":%lu,\"base\":\"0x%llX\",\"build\":\"%s\",\"token\":\"%s\","
        "\"phase\":\"%s\",\"ticks\":%lld,\"pattern_addr\":\"0x%llX\",\"pattern_bytes\":%d,"
        "\"crash_trigger_addr\":\"0x%llX\",\"crash_magic\":\"0x%llX\",\"uptime_ms\":%llu,\"extra\":%llu}\n",
        BENCH_MARKER, g_id, (unsigned long)GetCurrentProcessId(), (unsigned long long)(uintptr_t)g_self,
        BENCH_BUILD, g_token, phase, (long long)g_ticks,
        (unsigned long long)(uintptr_t)g_pattern, PATTERN_BYTES,
        (unsigned long long)(uintptr_t)g_crash, (unsigned long long)CRASH_MAGIC,
        (unsigned long long)GetTickCount64(), extra);
    fclose(f);
    MoveFileExA(t, p, MOVEFILE_REPLACE_EXISTING);
}

static void fill_pattern(void) {
    // padrão determinístico: "HVBENCHPAT:<id>:<token>:" repetido até PATTERN_BYTES
    char seed[300];
    _snprintf_s(seed, sizeof(seed), _TRUNCATE, "HVBENCHPAT:%s:%s:", g_id, g_token);
    size_t n = strlen(seed);
    for (int i = 0; i < PATTERN_BYTES; i++) g_pattern[i] = (unsigned char)seed[i % n];
}

static LRESULT CALLBACK WndProc(HWND h, UINT m, WPARAM w, LPARAM l) { return DefWindowProcW(h, m, w, l); }

static void crash_now(void) {
    // falha CONTROLADA e REAL: AV não tratado (o processo morre com 0xC0000005 como qualquer crash).
    // A fase 'crash-begin' fica gravada ANTES — é a evidência que o observador (bench_run) procura.
    write_state("crash-begin", (unsigned long long)(uintptr_t)g_crash);
    fflush(NULL);
    printf("HV-BENCH-TARGET crash-begin addr=0x%llX\n", (unsigned long long)(uintptr_t)g_crash);
    fflush(stdout);
    *(volatile int*)0 = 1;   // fim: access violation deliberada
}

int main(int argc, char** argv) {
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--id") && i + 1 < argc) _snprintf_s(g_id, sizeof(g_id), _TRUNCATE, "%s", argv[++i]);
        else if (!strcmp(argv[i], "--token") && i + 1 < argc) _snprintf_s(g_token, sizeof(g_token), _TRUNCATE, "%s", argv[++i]);
        else if (!strcmp(argv[i], "--state-dir") && i + 1 < argc) _snprintf_s(g_dir, sizeof(g_dir), _TRUNCATE, "%s", argv[++i]);
        else if (!strcmp(argv[i], "--ttl-seconds") && i + 1 < argc) {
            int s = atoi(argv[++i]);
            if (s >= 1 && s <= 86400) g_ttl_ms = (DWORD)s * 1000u;
        }
    }
    g_self = GetModuleHandleA(NULL);
    printf("HV-BENCH-TARGET start id=%s pid=%lu base=0x%llX ttl_ms=%lu marker=%s\n",
        g_id, (unsigned long)GetCurrentProcessId(), (unsigned long long)(uintptr_t)g_self, (unsigned long)g_ttl_ms, BENCH_MARKER);

    // buffers do protocolo de bancada
    g_pattern = (unsigned char*)VirtualAlloc(NULL, PATTERN_BYTES, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    g_crash = (volatile uint64_t*)VirtualAlloc(NULL, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!g_pattern || !g_crash) { printf("HV-BENCH-TARGET alloc-fail\n"); return 2; }
    fill_pattern();
    *g_crash = 0;

    // janela oculta de TOPO (o hv_load enumera janelas do pid para bombear WM_NULL/WM_PAINT)
    WNDCLASSW wc; memset(&wc, 0, sizeof(wc));
    wc.lpfnWndProc = WndProc; wc.hInstance = g_self; wc.lpszClassName = L"HvBenchTargetWnd";
    if (!RegisterClassW(&wc)) { printf("HV-BENCH-TARGET class-fail err=%lu\n", GetLastError()); return 2; }
    HWND hw = CreateWindowExW(0, L"HvBenchTargetWnd", L"hv-bench-target", WS_OVERLAPPED, 0, 0, 64, 64, NULL, NULL, g_self, NULL);
    if (!hw) { printf("HV-BENCH-TARGET window-fail err=%lu\n", GetLastError()); return 2; }

    write_state("running", 0);
    printf("HV-BENCH-TARGET running window=0x%llX pattern=0x%llX crash=0x%llX\n",
        (unsigned long long)(uintptr_t)hw, (unsigned long long)(uintptr_t)g_pattern, (unsigned long long)(uintptr_t)g_crash);
    fflush(stdout);

    ULONGLONG t0 = GetTickCount64();
    ULONGLONG tstate = 0;
    MSG msg;
    for (;;) {
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
        g_ticks++;
        if (*g_crash == CRASH_MAGIC) crash_now();          // não retorna
        ULONGLONG now = GetTickCount64();
        if (now - tstate >= 500) { tstate = now; write_state("running", 0); }
        if (now - t0 >= g_ttl_ms) { write_state("ttl-expired", 0); printf("HV-BENCH-TARGET ttl-expired\n"); return 0; }
        Sleep(1);
    }
}
