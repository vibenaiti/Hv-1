// hv1_native.cpp — modulo nativo (hv-1 v1.12): o Core Runtime roda DENTRO do processo hospedeiro.
//
// O que este modulo faz, na ordem em que o pedido pede:
//   1. STATE DISCOVERY  — acha a cadeia do DataModel DENTRO do processo (leitura direta: aqui nao ha'
//      canal, este codigo E' o hospedeiro). Localiza tambem o modulo base e valida cada ponteiro com
//      VirtualQuery antes de dereferenciar.
//   2. LUAU STATE       — cria a VM do hv-1 NESTE espaco de memoria (mesmos modulos do host: bridge,
//      waves, adapter) e publica `hv1.version = "<versao> native"`.
//   3. TICK HOOK        — hooka a funcao de render/tick do hospedeiro (MinHook) e roda o pump da Ponte
//      e o orquestrador de waves A CADA FRAME dele: o CFrame Lock passa a ser processado pelo proprio
//      loop do alvo, nao por um Sleep(20) de processo externo.
//   4. DROP BOX         — roda script .luau deixado pelo operador e devolve a saida (o `print` da VM
//      in-process). E' o caminho de "executar dentro" sem console do cliente.
//   5. PROVA            — escreve <dir>\dll_proof.txt com pid/base/dm/hook/ticks. O gate le esse arquivo,
//      o `tasklist /m` do Windows e o endereco do objeto criado (lido de FORA com ReadProcessMemory:
//      e' a mesma memoria do hospedeiro, que e' o ponto do modulo nativo).
//
// LIMITE DECLARADO (medido, ver docs/NATIVE.md): contra o RobloxPlayerBeta.exe real este modulo NAO
// carrega — o protetor do cliente intercepta a criacao de thread remota (0xC000071C nas tres rotas:
// LoadLibrary, shellcode sRDI e syscall direta). O modulo e' provado contra um hospedeiro de bancada
// que aceita injecao e fala o MESMO layout de offsets.
#include "rbx_core.h"
#include "rbx_modules.h"
#include "rbx_bridge.h"
#include "rbx_waves.h"
#include "rbx_offsets.h"
#include "rbx_anchored.h"      // v1.38 D1: resolvedor ancorado (in-process)
#include "rbx_version.h"

#include <windows.h>
#include <tlhelp32.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "lua.h"
#include "lualib.h"
#include "MinHook.h"

using namespace rbx;      // o modulo nativo usa o MESMO core do produto (rbx::exec_source/task_step/...)

typedef unsigned int(__stdcall *TickFn)(unsigned int);

static HMODULE    g_self = NULL;
static lua_State* g_L = NULL;
static TickFn     g_tick_orig = NULL;
static void*      g_tick_target = NULL;
static volatile long g_ticks = 0;
static volatile long g_frames = 0;
static int        g_hooked = 0;
static int        g_dm_ok = 0;
static uint64_t   g_dm = 0;
static uint64_t   g_host_base = 0;
static char       g_dir[MAX_PATH] = "C:\\hv\\native";
static char       g_logbuf[64 * 1024];
static size_t     g_loglen = 0;

// ------------------------------------------------------------------ util
static int read_file_all(const char* path, char** out, size_t* outlen) {
    HANDLE f = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) return 0;
    DWORD sz = GetFileSize(f, NULL);
    if (sz == INVALID_FILE_SIZE || sz > 4u * 1024u * 1024u) { CloseHandle(f); return 0; }
    char* b = (char*)malloc(sz + 1);
    if (!b) { CloseHandle(f); return 0; }
    DWORD rd = 0;
    BOOL ok = ReadFile(f, b, sz, &rd, NULL);
    CloseHandle(f);
    if (!ok) { free(b); return 0; }
    b[rd] = 0;
    *out = b; *outlen = rd;
    return 1;
}
static void write_all(const char* path, const char* data, size_t len) {
    HANDLE f = CreateFileA(path, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) return;
    DWORD wr = 0;
    WriteFile(f, data, (DWORD)len, &wr, NULL);
    CloseHandle(f);
}
static int readable(uint64_t va, size_t n) {
    if (!va) return 0;
    MEMORY_BASIC_INFORMATION mbi;
    if (!VirtualQuery((LPCVOID)(uintptr_t)va, &mbi, sizeof(mbi))) return 0;
    if (mbi.State != MEM_COMMIT) return 0;
    if (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) return 0;
    uint64_t end = (uint64_t)(uintptr_t)mbi.BaseAddress + mbi.RegionSize;
    return (va + n) <= end;
}
static uint64_t in64(uint64_t va) { return readable(va, 8) ? *(uint64_t*)(uintptr_t)va : 0; }
static int valid_ptr(uint64_t v) { return v > 0x10000 && v < 0x00007FFFFFFFFFFFULL; }

// ------------------------------------------------------------------ prova
static void write_proof(void) {
    char vb[64] = {0};
    _snprintf_s(vb, sizeof(vb), _TRUNCATE, "%s native", RBX_EXECUTOR_VERSION);
    char p[MAX_PATH]; char t[MAX_PATH];
    _snprintf_s(p, sizeof(p), _TRUNCATE, "%s\\dll_proof.txt", g_dir);
    char line[1024];
    _snprintf_s(line, sizeof(line), _TRUNCATE,
        "INJECT-OK\r\npid=%lu\r\nhost_base=0x%llX\r\ndll_base=0x%llX\r\nmodule=hv1_native.dll\r\n"
        "hung=%s\r\nhooked=%d\r\ntick_target=0x%llX\r\nvm=%d\r\nhv1_version=%s\r\ndm=0x%llX\r\ndm_ok=%d\r\n"
        "ticks=%ld\r\nframes=%ld\r\nlog_bytes=%u\r\n",
        (unsigned long)GetCurrentProcessId(), (unsigned long long)g_host_base, (unsigned long long)(uintptr_t)g_self,
        g_ticks > 1 ? "sim" : "nao", g_hooked, (unsigned long long)(uintptr_t)g_tick_target,
        g_L ? 1 : 0, vb, (unsigned long long)g_dm, g_dm_ok, g_ticks, g_frames, (unsigned)g_loglen);
    write_all(p, line, strlen(line));
    _snprintf_s(t, sizeof(t), _TRUNCATE, "%s\\dll_log.txt", g_dir);
    write_all(t, g_logbuf, g_loglen);
}

static void native_log(const char* s) {
    size_t n = strlen(s);
    if (g_loglen + n + 2 < sizeof(g_logbuf)) {
        memcpy(g_logbuf + g_loglen, s, n);
        g_loglen += n;
        g_logbuf[g_loglen++] = '\n';
    }
}

// `print` da VM in-process vai para o MESMO log: o stdout do alvo fica em buffer (e o operador nao
// esta' olhando o console dele). Assim o drop box devolve o que o script imprimiu.
static int native_print(lua_State* S) {
    char line[1024] = {0};
    size_t o = 0;
    int n = lua_gettop(S);
    for (int i = 1; i <= n; i++) {
        size_t l = 0;
        const char* s = luaL_tolstring(S, i, &l);
        if (!s) continue;
        if (o && o + 1 < sizeof(line)) line[o++] = '\t';
        size_t cp = (l < sizeof(line) - o - 1) ? l : sizeof(line) - o - 1;
        memcpy(line + o, s, cp);
        o += cp;
        lua_pop(S, 1);
    }
    line[o] = 0;
    native_log(line);
    return 0;
}

// ------------------------------------------------------------------ 1. state discovery
static uint64_t discover_dm(int* ok) {
    uint64_t base = (uint64_t)(uintptr_t)GetModuleHandleA(NULL);
    *ok = 0;
    if (!base) return 0;
    uint64_t holder = base + (uint64_t)OFF_FDM_PTR;      // slot no modulo do hospedeiro
    if (readable(holder, 8)) {
        uint64_t fdm = in64(holder);
        if (valid_ptr(fdm)) {
            uint64_t dm = in64(fdm + OFF_FDM_REALDM);
            if (valid_ptr(dm)) {
                *ok = 1;
                printf("NAT DM path=chain dm=0x%llX\n", (unsigned long long)dm);   // v1.38: qual caminho decidiu
                fflush(stdout);
                return dm;
            }
        }
    }
    // v1.38 D1: cadeia fixa MORTA neste build -> fallback ANCORADO (placeId/universeId do log do cliente,
    // Workspace validado por nome). Mesma logica validada em Python (aob_live.py).
    unsigned long long place = 0, game = 0;
    if (rbx_anchored_log_ids(&place, &game)) {
        unsigned long long dm = rbx_anchored_scan_self(place, game, OFF_DM_PLACEID, OFF_DM_GAMEID,
                                                       OFF_DM_WORKSPACE, OFF_INST_NAME);
        if (valid_ptr(dm)) {
            *ok = 1;
            printf("NAT DM path=anchored dm=0x%llX place=%llu universe=%llu\n",
                   (unsigned long long)dm, place, game);
            fflush(stdout);
            return dm;
        }
    }
    printf("NAT DM path=none (cadeia morta e ancorado sem resultado)\n");
    fflush(stdout);
    return 0;
}

// ------------------------------------------------------------------ 4. drop box
// O operador deixa <dir>\drop.luau + <dir>\drop.ready; a VM in-process executa no proximo frame e
// escreve <dir>\drop.out. E' o caminho de "rodar dentro" (o que o pedido chama de DevConsole):
// a saida do VM in-process e' o que aparece aqui.
static void drain_dropbox(void) {
    char ready[MAX_PATH], src[MAX_PATH], out[MAX_PATH];
    _snprintf_s(ready, sizeof(ready), _TRUNCATE, "%s\\drop.ready", g_dir);
    if (GetFileAttributesA(ready) == INVALID_FILE_ATTRIBUTES) return;
    _snprintf_s(src, sizeof(src), _TRUNCATE, "%s\\drop.luau", g_dir);
    _snprintf_s(out, sizeof(out), _TRUNCATE, "%s\\drop.out", g_dir);
    DeleteFileA(ready);
    char* code = NULL;
    size_t len = 0;
    if (!read_file_all(src, &code, &len)) {
        write_all(out, "DROP_FAIL: nao li drop.luau\n", 28);
        return;
    }
    g_loglen = 0;                                   // a saida desta rodada e' o log
    int rc = g_L ? exec_source(g_L, code, len, "=native_drop") : 99;
    free(code);
    if (rc != 0 && g_L) {
        const char* e = lua_tostring(g_L, -1);
        char b[512];
        _snprintf_s(b, sizeof(b), _TRUNCATE, "DROP_ERROR: %s", e ? e : "?");
        native_log(b);
        lua_pop(g_L, 1);
    }
    char hdr[256];
    _snprintf_s(hdr, sizeof(hdr), _TRUNCATE, "DROP-RESULT rc=%d pid=%lu ticks=%ld\n",
                rc, (unsigned long)GetCurrentProcessId(), g_ticks);
    write_all(out, hdr, strlen(hdr));
    HANDLE f = CreateFileA(out, FILE_APPEND_DATA, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (f != INVALID_HANDLE_VALUE) {
        DWORD wr = 0;
        WriteFile(f, g_logbuf, (DWORD)g_loglen, &wr, NULL);
        CloseHandle(f);
    }
}

// ------------------------------------------------------------------ 3. tick hook (o RenderLoop do alvo)
static unsigned int __stdcall tick_detour(unsigned int frame) {
    g_frames = (long)frame;
    g_ticks++;
    if (g_L) {
        task_step((double)GetTickCount64() / 1000.0);   // instancia/game (instance_pump) + Ponte
        waves_tick_step();                             // orquestrador de waves no MESMO frame
    }
    drain_dropbox();
    if ((g_ticks & 31) == 0) write_proof();
    if (g_tick_orig) return g_tick_orig(frame);
    return frame + 1;
}

static int read_tick_target(char* path, void** out) {
    char* s = NULL;
    size_t n = 0;
    if (!read_file_all(path, &s, &n)) return 0;
    // formato: tick=0x7ff6...
    char* p = strstr(s, "tick=0x");
    int ok = 0;
    if (p) {
        uint64_t v = _strtoui64(p + 5, NULL, 16);
        if (v) { *out = (void*)(uintptr_t)v; ok = 1; }
    }
    free(s);
    return ok;
}

// ------------------------------------------------------------------ 5. VM in-process
static void publish_hv1(void) {
    lua_getglobal(g_L, "hv1");
    if (!lua_istable(g_L, -1)) { lua_pop(g_L, 1); lua_newtable(g_L); lua_pushvalue(g_L, -1); lua_setglobal(g_L, "hv1"); }
    char vb[64] = {0};
    _snprintf_s(vb, sizeof(vb), _TRUNCATE, "%s native", RBX_EXECUTOR_VERSION);
    lua_pushstring(g_L, "version");  lua_pushstring(g_L, vb);  lua_settable(g_L, -3);
    lua_pushstring(g_L, "native");   lua_pushboolean(g_L, 1);  lua_settable(g_L, -3);
    lua_pushstring(g_L, "pid");      lua_pushinteger(g_L, (lua_Integer)GetCurrentProcessId()); lua_settable(g_L, -3);
    lua_pushstring(g_L, "host_base"); lua_pushnumber(g_L, (double)g_host_base); lua_settable(g_L, -3);
    lua_pushstring(g_L, "dll_base"); lua_pushnumber(g_L, (double)(uintptr_t)g_self); lua_settable(g_L, -3);
    lua_pushstring(g_L, "dm");       lua_pushnumber(g_L, (double)g_dm); lua_settable(g_L, -3);
    lua_pop(g_L, 1);
    native_log("HV1_NATIVE: Core Runtime registrado na VM in-process (hv1.version publicado)");
}

static DWORD WINAPI boot(LPVOID) {
    char dir[MAX_PATH] = {0};
    DWORD n = GetEnvironmentVariableA("HV1_NATIVE_DIR", dir, sizeof(dir));
    if (n > 0 && n < sizeof(dir)) strncpy_s(g_dir, sizeof(g_dir), dir, _TRUNCATE);

    g_host_base = (uint64_t)(uintptr_t)GetModuleHandleA(NULL);
    set_local_base(g_host_base);        // v1.12: modo NATIVO — a Ponte le/escreve NESTE processo
    g_dm = discover_dm(&g_dm_ok);

    g_L = luaL_newstate();
    if (g_L) {
        luaL_openlibs(g_L);
        set_log(native_log);          // o `print`/log do VM in-process vai para dll_log.txt
        register_all(g_L);            // modulos do produto: bridge, waves, adapter, instantancia...
        lua_pushcclosurek(g_L, native_print, "print", 0, NULL);
        lua_setglobal(g_L, "print");
        lua_pushcclosurek(g_L, native_print, "warn", 0, NULL);
        lua_setglobal(g_L, "warn");
        publish_hv1();
    }

    char tp[MAX_PATH];
    _snprintf_s(tp, sizeof(tp), _TRUNCATE, "%s\\tick.addr", g_dir);
    if (read_tick_target(tp, &g_tick_target)) {
        if (MH_Initialize() == MH_OK && MH_CreateHook(g_tick_target, (LPVOID)&tick_detour, (LPVOID*)&g_tick_orig) == MH_OK) {
            if (MH_EnableHook(g_tick_target) == MH_OK) g_hooked = 1;
        }
    }
    char l[256];
    _snprintf_s(l, sizeof(l), _TRUNCATE, "HV1_NATIVE: host_base=0x%llX dm=0x%llX dm_ok=%d hooked=%d",
                (unsigned long long)g_host_base, (unsigned long long)g_dm, g_dm_ok, g_hooked);
    native_log(l);
    write_proof();
    return 0;
}

static DWORD WINAPI shutdown(LPVOID) {
    write_proof();
    if (g_hooked && g_tick_target) MH_DisableHook(g_tick_target);
    MH_Uninitialize();
    return 0;
}

BOOL APIENTRY DllMain(HMODULE h, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_self = h;
        DisableThreadLibraryCalls(h);
        CreateThread(NULL, 0, boot, NULL, 0, NULL);
    } else if (reason == DLL_PROCESS_DETACH) {
        write_proof();
    }
    return TRUE;
}

// ------------------------------------------------------------------ exports (controle do gate)
extern "C" __declspec(dllexport) long __cdecl HvNativeTicks(void) { return g_ticks; }
extern "C" __declspec(dllexport) long __cdecl HvNativeHookOk(void) { return g_hooked; }
extern "C" __declspec(dllexport) unsigned long long __cdecl HvNativeDm(void) { return g_dm; }
extern "C" __declspec(dllexport) int __cdecl HvNativeExec(const char* code) {
    if (!g_L || !code) return 99;
    g_loglen = 0;
    int rc = exec_source(g_L, code, strlen(code), "=native_exec");
    if (rc != 0) { const char* e = lua_tostring(g_L, -1); native_log(e ? e : "?"); lua_pop(g_L, 1); }
    return rc;
}
