// mo-client.cpp — payload in-process do HV-2 (versao TICK, sem thread).
//
// MEDIDO 2026-11-14: thread criada de fora morre (0xC000071C), SetContextThread cross-process trunca
// RIP e image mapping de DLL nao assinada e recusado (0xC0000005). O que funciona e hot-patch de
// funcao quente + mapa manual: o codigo roda nas threads do proprio cliente. Logo este modulo NAO
// cria thread; expoe HvTick(), chamado pelo detour a cada disparo.
//
// Nesta versao o tick tambem le a cadeia do DataModel POR DENTRO (sem ReadProcessMemory), para provar
// que o ponteiro do processo e acessivel diretamente — base para os modulos in-process.
#include <windows.h>
#include <stdio.h>

// offsets pinados (roblox/include/rbx_offsets.h) para version-4ea8e85481e34f46
#define OFF_FDM_PTR     0x8f8e968
#define OFF_FDM_REALDM  0x1f8
#define OFF_DM_PLACEID  0x1a0
#define OFF_DM_GAMEID   0x198
#define OFF_DM_CREATORID 0x190
#define OFF_DM_JOBID    0x108

static HMODULE g_self = NULL;
static volatile LONG g_ticks = 0;
static char g_place[32] = {0};
static char g_job[96] = {0};
static int g_chain_ok = 0;

// leitura segura: qualquer acesso invalido vira "falhou", nao mata o cliente
static int sread_u64(void* addr, unsigned long long* out) {
    __try { *out = *(volatile unsigned long long*)addr; return 1; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}
static int sread_i64(void* addr, long long* out) {
    __try { *out = *(volatile long long*)addr; return 1; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}
static int sread_str(void* addr, char* dst, int cap) {
    __try {
        const char* p = (const char*)addr;
        if (!p) return 0;
        for (int i = 0; i < cap - 1; i++) { dst[i] = p[i]; if (!p[i]) return 1; }
        dst[cap - 1] = 0;
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}

// cadeia: exe_base + OFF_FDM_PTR -> +OFF_FDM_REALDM -> DataModel
static void read_datamodel(void) {
    unsigned char* host = (unsigned char*)GetModuleHandleA(NULL);
    if (!host) return;
    unsigned long long fake = 0, dm = 0;
    if (!sread_u64(host + OFF_FDM_PTR, &fake) || !fake) return;
    if (!sread_u64((void*)(ULONG_PTR)(fake + OFF_FDM_REALDM), &dm) || !dm) return;
    long long place = 0, game = 0, creator = 0;
    sread_i64((void*)(ULONG_PTR)(dm + OFF_DM_PLACEID), &place);
    sread_i64((void*)(ULONG_PTR)(dm + OFF_DM_GAMEID), &game);
    sread_i64((void*)(ULONG_PTR)(dm + OFF_DM_CREATORID), &creator);
    unsigned long long jobp = 0;
    if (sread_u64((void*)(ULONG_PTR)(dm + OFF_DM_JOBID), &jobp) && jobp)
        sread_str((void*)(ULONG_PTR)jobp, g_job, sizeof(g_job));
    _snprintf_s(g_place, sizeof(g_place), _TRUNCATE, "%lld", place);
    g_chain_ok = 1;
    (void)game; (void)creator;
}

static void write_proof(void) {
    char hostpath[MAX_PATH] = {0};
    GetModuleFileNameA(NULL, hostpath, MAX_PATH);
    HANDLE f = CreateFileA("C:\\hv\\inject-proof.log", GENERIC_WRITE, FILE_SHARE_READ, NULL,
                           CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f != INVALID_HANDLE_VALUE) {
        char buf[1200];
        int n = _snprintf_s(buf, sizeof(buf), _TRUNCATE,
            "INJECT-OK\r\npid=%lu\r\nhost=%s\r\nhost_base=%p\r\ninproc_dll=%p\r\nticks=%ld\r\n"
            "thread=%lu\r\nmethod=hotpatch-tick+dmmap\r\ndatamodel=%s\r\nplace_id=%s\r\njob_id=%s\r\n",
            GetCurrentProcessId(), hostpath, (void*)GetModuleHandleA(NULL), (void*)g_self, g_ticks,
            GetCurrentThreadId(), g_chain_ok ? "lido-por-ponteiro-direto" : "nao-lido",
            g_place[0] ? g_place : "?", g_job[0] ? g_job : "?");
        DWORD w = 0;
        WriteFile(f, buf, (DWORD)n, &w, NULL);
        CloseHandle(f);
    }
}

extern "C" __declspec(dllexport) void HvTick(void) {
    g_ticks++;
    if (g_ticks == 1 || (g_ticks % 60) == 0) {
        read_datamodel();
        write_proof();
    }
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