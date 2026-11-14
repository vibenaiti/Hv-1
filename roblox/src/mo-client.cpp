// mo-client.cpp — payload in-process do HV-2 (TICK, sem thread), versao WALK.
//
// MEDIDO 2026-11-14: thread remota morre (0xC000071C), SetContextThread cross-process trunca RIP,
// image mapping de DLL nao assinada e recusado (0xC0000005). Hot-patch de funcao quente + mapa manual
// funciona: o codigo roda nas threads do cliente. Este modulo NAO cria thread; expoe HvTick().
//
// Este build anda a arvore do DataModel POR PONTEIRO DIRETO (sem RPM), usando o layout ja provado
// no modulo out-of-process (mo-rbx.c): children = *(inst+0x70) -> {start,end}; nome = *(inst+0x68)
// -> std::string inline; classe = *(*(inst+0x18)+0x8) -> std::string inline.
#include <windows.h>
#include <stdio.h>

#define OFF_FDM_PTR       0x8f8e968
#define OFF_FDM_REALDM    0x1f8
#define OFF_DM_PLACEID    0x1a0
#define OFF_DM_WORKSPACE  0x168
#define OFF_DM_JOBID      0x108
#define OFF_INST_CLASSDESC 0x18
#define OFF_CLASSDESC_NAME 0x8
#define OFF_INST_NAME     0x68
#define OFF_INST_CHILDREN 0x70

static HMODULE g_self = NULL;
static volatile LONG g_ticks = 0;

// ---- leitura segura (SEH): acesso invalido vira 0, nao mata o cliente ----
static int s8(unsigned long long addr, unsigned long long* out) {
    if (addr < 0x10000) return 0;
    __try { *out = *(volatile unsigned long long*)addr; return 1; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}
static unsigned long long r8(unsigned long long addr) {
    unsigned long long v = 0; s8(addr, &v); return v;
}
static int is_ptr(unsigned long long p) { return p > 0x10000 && p < 0x7FFFFFFFFFFFULL; }

// std::string MSVC: chars em +0x0, tamanho em +0x10
static int msstr(unsigned long long base, char* out, int cap) {
    if (!is_ptr(base) || cap < 2) return 0;
    unsigned long long sz = 0;
    if (!s8(base + 0x10, &sz)) return 0;
    if (sz >= (unsigned long long)cap) sz = cap - 1;
    if (!sz) { out[0] = 0; return 1; }
    // MSVC std::string: >=16 chars guarda o buffer em PONTEIRO no inicio do objeto
    if (sz >= 16) {
        unsigned long long buf = 0;
        if (!s8(base, &buf) || !is_ptr(buf)) { out[0] = 0; return 0; }
        base = buf;
    }
    __try {
        volatile char* p = (volatile char*)base;
        for (unsigned long long i = 0; i < sz; i++) out[i] = p[i];
        out[sz] = 0;
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) { out[0] = 0; return 0; }
}

static void class_of(unsigned long long inst, char* out, int cap) {
    unsigned long long cd = r8(inst + OFF_INST_CLASSDESC);
    if (!is_ptr(cd)) { out[0] = 0; return; }
    unsigned long long cn = r8(cd + OFF_CLASSDESC_NAME);
    if (!is_ptr(cn)) { out[0] = 0; return; }
    if (!msstr(cn, out, cap)) out[0] = 0;
}
static void name_of(unsigned long long inst, char* out, int cap) {
    unsigned long long nc = r8(inst + OFF_INST_NAME);
    if (!is_ptr(nc) || !msstr(nc, out, cap)) out[0] = 0;
}

// ---- resultado do walk ----
static long g_nodes = 0, g_players = 0, g_scripts = 0, g_ws_children = 0;
static char g_sample[8][48];
static int g_nsample = 0;
static double g_ms = 0;

static void walk(unsigned long long inst, int depth, long* budget) {
    if (!is_ptr(inst) || depth > 8 || *budget <= 0) return;
    (*budget)--;
    g_nodes++;
    char cls[48] = {0};
    class_of(inst, cls, sizeof(cls));
    if (!strcmp(cls, "Player")) g_players++;
    if (!strcmp(cls, "LocalScript") || !strcmp(cls, "ModuleScript")) g_scripts++;
    if (g_nsample < 8 && cls[0] && strcmp(cls, "Folder") && strcmp(cls, "Model")) {
        int dup = 0;
        for (int i = 0; i < g_nsample; i++) if (!strcmp(g_sample[i], cls)) dup = 1;
        if (!dup) { _snprintf_s(g_sample[g_nsample], 48, _TRUNCATE, "%s", cls); g_nsample++; }
    }
    unsigned long long arr = r8(inst + OFF_INST_CHILDREN);
    if (!is_ptr(arr)) return;
    unsigned long long s = r8(arr), e = r8(arr + 8);
    if (!is_ptr(s) || !is_ptr(e) || e <= s) return;
    unsigned long long n = (e - s) / 8;
    if (n > 4000) return;                 // lista corrompida: aborta em vez de varrer lixo
    for (unsigned long long i = 0; i < n; i++) walk(r8(s + i * 8), depth + 1, budget);
}

static unsigned long long g_dm = 0;

static void do_walk(void) {
    LARGE_INTEGER f, a, b;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&a);
    g_nodes = g_players = g_scripts = g_ws_children = 0; g_nsample = 0;
    unsigned char* host = (unsigned char*)GetModuleHandleA(NULL);
    unsigned long long fake = host ? r8((unsigned long long)(host + OFF_FDM_PTR)) : 0;
    if (!fake) return;
    unsigned long long dm = r8(fake + OFF_FDM_REALDM);
    if (!is_ptr(dm)) return;
    g_dm = dm;
    unsigned long long ws = r8(dm + OFF_DM_WORKSPACE);
    if (is_ptr(ws)) {
        unsigned long long arr = r8(ws + OFF_INST_CHILDREN);
        if (is_ptr(arr)) {
            unsigned long long s = r8(arr), e = r8(arr + 8);
            if (is_ptr(s) && is_ptr(e) && e > s) g_ws_children = (long)((e - s) / 8);
        }
    }
    long budget = 40000;
    walk(dm, 0, &budget);
    QueryPerformanceCounter(&b);
    g_ms = (double)(b.QuadPart - a.QuadPart) * 1000.0 / (double)f.QuadPart;
}

static void write_proof(void) {
    char hostpath[MAX_PATH] = {0};
    GetModuleFileNameA(NULL, hostpath, MAX_PATH);
    // job id: +0x108 guarda PONTEIRO para a std::string (medido: inline devolvia lixo)
    char job[96] = {0};
    if (is_ptr(g_dm)) {
        unsigned long long jp = r8(g_dm + OFF_DM_JOBID);
        if (is_ptr(jp)) msstr(jp, job, sizeof(job));
    }
    char samples[8 * 50] = {0};
    int off = 0;
    for (int i = 0; i < g_nsample; i++)
        off += _snprintf_s(samples + off, sizeof(samples) - off, _TRUNCATE, "%s ", g_sample[i]);

    HANDLE f = CreateFileA("C:\\hv\\inject-proof.log", GENERIC_WRITE, FILE_SHARE_READ, NULL,
                           CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f != INVALID_HANDLE_VALUE) {
        char buf[1600];
        long long place = 0;
        if (is_ptr(g_dm)) place = (long long)r8(g_dm + OFF_DM_PLACEID);
        int n = _snprintf_s(buf, sizeof(buf), _TRUNCATE,
            "INJECT-OK\r\npid=%lu\r\nhost=%s\r\nhost_base=%p\r\ninproc_dll=%p\r\nticks=%ld\r\n"
            "thread=%lu\r\nmethod=hotpatch-tick+dmmap\r\nplace_id=%lld\r\njob_id=%s\r\n"
            "dm=%p\r\nnodes=%ld\r\nworkspace_children=%ld\r\nplayers=%ld\r\nscripts=%ld\r\n"
            "walk_ms=%.2f\r\nclasses=%s\r\n",
            GetCurrentProcessId(), hostpath, (void*)GetModuleHandleA(NULL), (void*)g_self, g_ticks,
            GetCurrentThreadId(), place, job[0] ? job : "?", (void*)g_dm,
            g_nodes, g_ws_children, g_players, g_scripts, g_ms, samples);
        DWORD w = 0;
        WriteFile(f, buf, (DWORD)n, &w, NULL);
        CloseHandle(f);
    }
}

extern "C" __declspec(dllexport) void HvTick(void) {
    g_ticks++;
    if (g_ticks == 30 || (g_ticks % 300) == 0) {   // nao anda a arvore a cada frame
        do_walk();
        write_proof();
    }
}

extern "C" __declspec(dllexport) long HvTicks(void) { return g_ticks; }

BOOL WINAPI DllMain(HINSTANCE h, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_self = h;
        DisableThreadLibraryCalls(h);
    }
    return TRUE;
}