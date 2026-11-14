// mo-rbx-ui.c v1.0 — executor estilo Wave (overlay+scripts+Drawing) (colar script e rodar) via hv-1.
// INSERT = abre/fecha painel executor. F6 lock | F5/F7 speed ∓/±5 (Shift=1) | F8 jump | F9 sai.
// Painel: EDIT multiline p/ colar script, EXECUTE (roda), CLEAR, log de print na caixa inferior.
#include <windows.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <tlhelp32.h>
#include <wininet.h>
#include "mo_vanguard.h"
#include "lua.h"
#include "lualib.h"
#include "rbx_core.h"
#include "rbx_modules.h"
#include "rbx_offsets.h"
#include "ui_theme.h"
// Luau: lua_pushcfunction exige nome; adapta
#ifdef lua_pushcfunction
#undef lua_pushcfunction
#endif
#define lua_pushcfunction(L, f) lua_pushcclosurek(L, f, #f, 0, NULL)
#ifndef lua_register
#define lua_register(L, n, f) (lua_pushcfunction(L, f), lua_setglobal(L, n))
#endif
#ifndef lua_pushglobaltable
#define lua_pushglobaltable(L) lua_pushvalue(L, LUA_GLOBALSINDEX)
#endif
static int classname_of(uint64_t inst, char* out, int maxn);
static int l_debug_getupvalues(lua_State* S);
static int l_debug_setupvalue(lua_State* S);

// offsets: ver include/rbx_offsets.h (fonte unica)

// ---------- hv layer ----------
static HANDLE g_h = INVALID_HANDLE_VALUE;
static uint32_t g_pid = 0;
static uint64_t g_base = 0;
static int g_um = 0;                       // 1 = canal user-mode (sem driver), 0 = canal HV
static char g_chan_msg[192] = {0};
static int mo_open(void) {
    g_h = CreateFileA("\\\\.\\NUL", GENERIC_READ | GENERIC_WRITE,
                      FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    return g_h != INVALID_HANDLE_VALUE;
}
static int mo_read(uint64_t va, void* out, uint32_t size) {
    if (g_um) { SIZE_T got = 0; return ReadProcessMemory(g_h, (LPCVOID)(uintptr_t)va, out, size, &got) != 0 && got == size; }
    MO_CHEAT_RW_REQUEST* req = (MO_CHEAT_RW_REQUEST*)calloc(1, sizeof(*req) + size);
    MO_CHEAT_RW_RESPONSE* res = (MO_CHEAT_RW_RESPONSE*)calloc(1, sizeof(*res) + size);
    DWORD ret = 0; BOOL ok;
    if (!req || !res) { free(req); free(res); return 0; }
    req->Magic = MO_REQUEST_MAGIC; req->ProcessId = g_pid; req->Address = va; req->Size = size;
    ok = DeviceIoControl(g_h, MO_IOCTL_CHEAT_READ, req, sizeof(*req) + size, res, (DWORD)(sizeof(*res) + size), &ret, NULL);
    if (ok && res->Status == 0 && res->Transferred == size) memcpy(out, res->Data, size);
    else ok = FALSE;
    free(req); free(res);
    return ok == TRUE;
}
static int mo_write(uint64_t va, const void* data, uint32_t size) {
    if (g_um) { SIZE_T put = 0; return WriteProcessMemory(g_h, (LPVOID)(uintptr_t)va, data, size, &put) != 0 && put == size; }
    MO_CHEAT_RW_REQUEST* req = (MO_CHEAT_RW_REQUEST*)calloc(1, sizeof(*req) + size);
    MO_CHEAT_RW_RESPONSE* res = (MO_CHEAT_RW_RESPONSE*)calloc(1, sizeof(*res));
    DWORD ret = 0; BOOL ok;
    if (!req || !res) { free(req); free(res); return 0; }
    req->Magic = MO_REQUEST_MAGIC; req->ProcessId = g_pid; req->Address = va; req->Size = size;
    memcpy(req->Data, data, size);
    ok = DeviceIoControl(g_h, MO_IOCTL_CHEAT_WRITE, req, sizeof(*req) + size, res, sizeof(*res), &ret, NULL);
    if (!(ok && res->Status == 0)) ok = FALSE;
    free(req); free(res);
    return ok == TRUE;
}
static uint64_t r64(uint64_t va){ uint64_t v=0; mo_read(va,&v,8); return v; }
static float rf(uint64_t va){ float v=0; mo_read(va,&v,4); return v; }
static int is_ptr(uint64_t v){ return v > 0x10000 && v < 0x7FFFFFFFFFFF; }
static int rstr(uint64_t addr, char* out, int maxn) {
    char buf[32] = {0};
    if (!mo_read(addr, buf, 32)) return 0;
    uint64_t ptr = *(uint64_t*)buf, len = *(uint64_t*)(buf+16), cap = *(uint64_t*)(buf+24);
    if (len == 0 || len > 256) return 0;
    if (cap >= 16) {
        if (!is_ptr(ptr) || !mo_read(ptr, out, (uint32_t)(len < (uint64_t)(maxn-1) ? len : (uint64_t)(maxn-1)))) return 0;
    } else memcpy(out, buf, (size_t)(len < 31 ? len : 31));
    out[len < (uint64_t)(maxn-1) ? len : (maxn-1)] = 0;
    return 1;
}
static int rname(uint64_t inst, char* out, int maxn) {
    uint64_t nc = r64(inst + OFF_INST_NAME);
    return is_ptr(nc) ? rstr(nc, out, maxn) : 0;
}
// compara nomes ignorando espacos e caixa ("Run Service" == "RunService")
static int name_loose_eq(const char* a, const char* b) {
    while (*a || *b) {
        while (*a == ' ' || *a == '_') a++;
        while (*b == ' ' || *b == '_') b++;
        if (!*a && !*b) return 1;
        char ca = (*a >= 'A' && *a <= 'Z') ? (char)(*a + 32) : *a;
        char cb = (*b >= 'A' && *b <= 'Z') ? (char)(*b + 32) : *b;
        if (ca != cb) return 0;
        if (!*a || !*b) return 0;
        a++; b++;
    }
    return 1;
}

// procura filho por CLASSE (GetService recebe nome de classe, nao nome de instancia)
static uint64_t find_child_by_class(uint64_t parent, const char* cls) {
    uint64_t arr = r64(parent + OFF_INST_CHILDREN);
    if (!is_ptr(arr)) return 0;
    uint64_t s = r64(arr), e = r64(arr + OFF_INST_CHILD_END);
    if (!is_ptr(s) || !is_ptr(e) || e <= s) return 0;
    uint64_t n = (e - s) / 8;
    if (n > 4000) n = 4000;
    for (uint64_t i = 0; i < n; i++) {
        uint64_t c = r64(s + i * 8);
        if (!is_ptr(c)) continue;
        char cn[80] = {0};
        if (classname_of(c, cn, sizeof(cn)) && name_loose_eq(cn, cls)) return c;
    }
    return 0;
}

static uint64_t find_child(uint64_t parent, const char* name) {
    uint64_t arr = r64(parent + OFF_INST_CHILDREN);
    if (!is_ptr(arr)) return 0;
    uint64_t s = r64(arr), e = r64(arr + 8);
    if (!is_ptr(s) || !is_ptr(e) || e <= s) return 0;
    uint64_t n = (e - s) / 8; if (n > 2000) return 0;
    for (uint64_t i = 0; i < n; i++) {
        uint64_t inst = r64(s + i * 8);
        if (!is_ptr(inst)) continue;
        char nm[64];
        if (rname(inst, nm, sizeof(nm)) && !_stricmp(nm, name)) return inst;
    }
    return 0;
}
static uint64_t datamodel(void) {
    uint64_t fdm = r64(g_base + OFF_FDM_PTR);
    return is_ptr(fdm) ? r64(fdm + OFF_FDM_REALDM) : 0;
}
static uint64_t localplayer(void) {
    uint64_t dm = datamodel();
    uint64_t players = is_ptr(dm) ? find_child(dm, "Players") : 0;
    return is_ptr(players) ? r64(players + OFF_PLAYERS_LOCAL) : 0;
}
static uint64_t humanoid_of(uint64_t chr) { return is_ptr(chr) ? find_child(chr, "Humanoid") : 0; }
static uint64_t player_by_name(const char* name) {
    uint64_t dm = datamodel();
    uint64_t players = is_ptr(dm) ? find_child(dm, "Players") : 0;
    if (!is_ptr(players)) return 0;
    uint64_t arr = r64(players + OFF_INST_CHILDREN);
    if (!is_ptr(arr)) return 0;
    uint64_t s = r64(arr), e = r64(arr + 8);
    if (!is_ptr(s) || !is_ptr(e) || e <= s) return 0;
    uint64_t n = (e - s) / 8; if (n > 512) return 0;
    for (uint64_t i = 0; i < n; i++) {
        uint64_t pl = r64(s + i * 8);
        if (!is_ptr(pl)) continue;
        char nm[64];
        if (rname(pl, nm, sizeof(nm)) && !_stricmp(nm, name)) return pl;
    }
    return 0;
}
static int find_rbx_pid(void) {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    PROCESSENTRY32 pe; pe.dwSize = sizeof(pe);
    int pid = 0;
    if (Process32First(snap, &pe)) do {
        if (!_stricmp(pe.szExeFile, "RobloxPlayerBeta.exe")) { pid = pe.th32ProcessID; break; }
    } while (Process32Next(snap, &pe));
    CloseHandle(snap);
    return pid;
}

// ---------- Lua ----------
static lua_State* L = NULL;
static char g_logbuf[16384] = {0};
static int g_logdirty = 0;
static void logline(const char* s);
static int  g_schedLog = 0;   // HV2_SCHED_LOG=1 para depurar o scheduler

// log do core (rbx::log) -> log do painel: erro de thread do scheduler deixa de ser invisivel
static void ui_log_sink(const char* s) { logline(s); g_logdirty = 1; }

static void logline(const char* s) {
    size_t cur = strlen(g_logbuf), add = strlen(s) + 3;
    if (cur + add > sizeof(g_logbuf) - 1) {
        memmove(g_logbuf, g_logbuf + sizeof(g_logbuf)/2, sizeof(g_logbuf)/2);
        g_logbuf[sizeof(g_logbuf)/2] = 0;
    }
    strcat(g_logbuf, s); strcat(g_logbuf, "\r\n");
    g_logdirty = 1;
}
static int l_print(lua_State* S) {
    // lua_tostring devolve NULL para booleano/tabela -> antes saia "nil" no lugar de true/false.
    // luaL_tolstring respeita __tostring e cobre todos os tipos; buffer cresce sob demanda.
    int n = lua_gettop(S);
    size_t cap = 256, len = 0;
    char* line = (char*)malloc(cap);
    if (!line) return 0;
    line[0] = 0;
    for (int i = 1; i <= n; i++) {
        size_t l = 0;
        const char* s = luaL_tolstring(S, i, &l);
        if (!s) { s = "nil"; l = 3; }
        while (len + l + 2 > cap) cap *= 2;
        char* nb = (char*)realloc(line, cap);
        if (!nb) { free(line); lua_pop(S, 1); return 0; }
        line = nb;
        memcpy(line + len, s, l);
        len += l;
        line[len] = 0;
        lua_pop(S, 1);              // remove a string que luaL_tolstring empilhou
        if (i < n) { line[len++] = '\t'; line[len] = 0; }
    }
    logline(line);
    free(line);
    return 0;
}
static int l_getlocalplayer(lua_State* S) { char nm[64]={0}; uint64_t lp=localplayer(); if(is_ptr(lp)) rname(lp,nm,sizeof(nm)); lua_pushstring(S,nm); return 1; }
static int l_getplayers(lua_State* S) {
    lua_newtable(S);
    uint64_t dm = datamodel();
    uint64_t players = is_ptr(dm) ? find_child(dm, "Players") : 0;
    if (!is_ptr(players)) return 1;
    uint64_t arr = r64(players + OFF_INST_CHILDREN);
    if (!is_ptr(arr)) return 1;
    uint64_t s = r64(arr), e = r64(arr + 8);
    if (!is_ptr(s) || !is_ptr(e) || e <= s) return 1;
    uint64_t n = (e - s) / 8; if (n > 512) n = 512;
    int idx = 1;
    for (uint64_t i = 0; i < n; i++) {
        uint64_t pl = r64(s + i * 8);
        if (!is_ptr(pl)) continue;
        char nm[64] = {0};
        if (rname(pl, nm, sizeof(nm))) { lua_pushinteger(S, idx++); lua_pushstring(S, nm); lua_settable(S, -3); }
    }
    return 1;
}
static int l_getposition(lua_State* S) {
    const char* who = luaL_optstring(S, 1, NULL);
    uint64_t pl = who ? player_by_name(who) : localplayer();
    uint64_t chr = is_ptr(pl) ? r64(pl + OFF_PLAYER_CHAR) : 0;
    uint64_t hrp = is_ptr(chr) ? find_child(chr, "HumanoidRootPart") : 0;
    uint64_t prim = is_ptr(hrp) ? r64(hrp + OFF_PART_PRIM) : 0;
    float p[3] = {0};
    if (is_ptr(prim)) mo_read(prim + OFF_PRIM_POS, p, 12);
    lua_pushnumber(S, p[0]); lua_pushnumber(S, p[1]); lua_pushnumber(S, p[2]);
    return 3;
}
static int l_gethealth(lua_State* S) {
    const char* who = luaL_optstring(S, 1, NULL);
    uint64_t pl = who ? player_by_name(who) : localplayer();
    uint64_t chr = is_ptr(pl) ? r64(pl + OFF_PLAYER_CHAR) : 0;
    uint64_t hum = humanoid_of(chr);
    lua_pushnumber(S, is_ptr(hum) ? rf(hum + OFF_HUM_HEALTH) : -1);
    return 1;
}
static int l_setwalkspeed(lua_State* S) {
    float v = (float)luaL_checknumber(S, 1);
    uint64_t lp = localplayer();
    uint64_t hum = humanoid_of(is_ptr(lp) ? r64(lp + OFF_PLAYER_CHAR) : 0);
    if (is_ptr(hum)) { mo_write(hum + OFF_HUM_WALKSPEED, &v, 4); mo_write(hum + OFF_HUM_WSCHECK, &v, 4); }
    lua_pushboolean(S, is_ptr(hum));
    return 1;
}
static int l_setjumppower(lua_State* S) {
    float v = (float)luaL_checknumber(S, 1);
    uint64_t lp = localplayer();
    uint64_t hum = humanoid_of(is_ptr(lp) ? r64(lp + OFF_PLAYER_CHAR) : 0);
    if (is_ptr(hum)) mo_write(hum + OFF_HUM_JUMPPOWER, &v, 4);
    lua_pushboolean(S, is_ptr(hum));
    return 1;
}
static int l_getwalkspeed(lua_State* S) {
    uint64_t lp = localplayer();
    uint64_t hum = humanoid_of(is_ptr(lp) ? r64(lp + OFF_PLAYER_CHAR) : 0);
    lua_pushnumber(S, is_ptr(hum) ? rf(hum + OFF_HUM_WALKSPEED) : -1);
    return 1;
}
static int l_teleport(lua_State* S) {
    float x = (float)luaL_checknumber(S, 1), y = (float)luaL_checknumber(S, 2), z = (float)luaL_checknumber(S, 3);
    uint64_t lp = localplayer();
    uint64_t chr = is_ptr(lp) ? r64(lp + OFF_PLAYER_CHAR) : 0;
    uint64_t hrp = is_ptr(chr) ? find_child(chr, "HumanoidRootPart") : 0;
    uint64_t prim = is_ptr(hrp) ? r64(hrp + OFF_PART_PRIM) : 0;
    int ok = 0;
    if (is_ptr(prim)) { float p[3] = {x, y, z}; ok = mo_write(prim + OFF_PRIM_POS, p, 12); }
    lua_pushboolean(S, ok);
    return 1;
}

// ---------- W2S / input extra ----------
static uint64_t find_camera(void) {
    uint64_t dm = datamodel();
    uint64_t ws = is_ptr(dm) ? r64(dm + 0x148) : 0;
    uint64_t arr = is_ptr(ws) ? r64(ws + OFF_INST_CHILDREN) : 0;
    if (!is_ptr(arr)) return 0;
    uint64_t s = r64(arr), e = r64(arr + 8);
    if (!is_ptr(s) || !is_ptr(e) || e <= s) return 0;
    uint64_t n = (e - s) / 8; if (n > 200) n = 200;
    for (uint64_t i = 0; i < n; i++) {
        uint64_t c = r64(s + i * 8);
        if (!is_ptr(c)) continue;
        char cls[40] = {0}; classname_of(c, cls, sizeof(cls));
        if (!strcmp(cls, "Camera")) return c;
    }
    return 0;
}
static BOOL CALLBACK enum_rbx_hwnd(HWND w, LPARAM lp) {
    DWORD pid = 0; GetWindowThreadProcessId(w, &pid);
    if (pid == g_pid && IsWindowVisible(w)) {
        RECT r2; GetClientRect(w, &r2);
        if (r2.right - r2.left > ((RECT*)lp)->right - ((RECT*)lp)->left) *(RECT*)lp = r2;
    }
    return TRUE;
}
// W2S via ViewMatrix do VisualEngine (metodo externo — game-updated a cada frame)
static int w2s_project(float wx, float wy, float wz, float* sx, float* sy) {
    uint64_t ve = r64(g_base + OFF_VE_PTR);
    if (!is_ptr(ve)) return 0;
    float m[16];
    if (!mo_read(ve + OFF_VE_VIEWMATRIX, m, sizeof(m))) return 0;
    // NDC eh resolucao-independente: projeta no tamanho REAL da tela (overlay)
    float sw = (float)GetSystemMetrics(SM_CXSCREEN);
    float sh = (float)GetSystemMetrics(SM_CYSCREEN);
    float qx = wx * m[0] + wy * m[1] + wz * m[2] + m[3];
    float qy = wx * m[4] + wy * m[5] + wz * m[6] + m[7];
    float qw = wx * m[12] + wy * m[13] + wz * m[14] + m[15];
    if (qw < 0.1f) return 0;
    float ndx = qx / qw, ndy = qy / qw;
    *sx = (ndx + 1.0f) * 0.5f * sw;
    *sy = (1.0f - ndy) * 0.5f * sh;
    return 1;
}
static int l_w2s(lua_State* S) {
    float x = (float)luaL_checknumber(S, 1), y = (float)luaL_checknumber(S, 2), z = (float)luaL_checknumber(S, 3);
    float sx = 0, sy = 0;
    int ok = w2s_project(x, y, z, &sx, &sy);
    lua_pushnumber(S, sx); lua_pushnumber(S, sy); lua_pushboolean(S, ok);
    return 3;
}
static int l_jiggle(lua_State* S) {
    INPUT in = {0};
    in.type = INPUT_MOUSE;
    in.mi.dwFlags = MOUSEEVENTF_MOVE;
    in.mi.dx = 1; in.mi.dy = 0;
    SendInput(1, &in, sizeof(in));
    in.mi.dx = -1;
    SendInput(1, &in, sizeof(in));
    lua_pushboolean(S, 1);
    return 1;
}
static int l_fpsunlock(lua_State* S) {
    double target = luaL_optnumber(S, 1, 1000.0);
    uint64_t ts = r64(g_base + OFF_TS_PTR);
    if (!is_ptr(ts)) { lua_pushboolean(S, 0); return 1; }
    // jobs: JobStart(0xc8)..JobEnd(0xd0) — cada job tem MaxFPS em +0xb0
    uint64_t js = r64(ts + OFF_TS_JOBS_START), je = r64(ts + OFF_TS_JOBS_END);
    int n = 0;
    if (is_ptr(js) && is_ptr(je) && je > js) {
        for (uint64_t j = js; j < je; j += 8) {
            uint64_t job = r64(j);
            if (!is_ptr(job)) continue;
            double fps = target;
            if (mo_write(job + OFF_TS_MAXFPS, &fps, 8)) n++;
        }
    }
    lua_pushinteger(S, n);
    return 1;
}
static int l_fullbright(lua_State* S) {
    uint64_t dm = datamodel();
    uint64_t lt = is_ptr(dm) ? find_child(dm, "Lighting") : 0;
    if (!is_ptr(lt)) { lua_pushboolean(S, 0); return 1; }
    float noon = 12.0f; mo_write(lt + 0xb0, &noon, 4);
    float br = 2.0f; mo_write(lt + 0x100, &br, 4);
    float white[3] = {1.0f, 1.0f, 1.0f};
    mo_write(lt + 0xb8, white, 12);
    mo_write(lt + 0xe8, white, 12);
    uint8_t zero = 0; mo_write(lt + 0x12c, &zero, 1);
    float fogend = 100000.0f; mo_write(lt + 0x114, &fogend, 4);
    lua_pushboolean(S, 1);
    return 1;
}
static int l_iskey(lua_State* S) {
    int vk = (int)luaL_checkinteger(S, 1);
    lua_pushboolean(S, (GetAsyncKeyState(vk) & 0x8000) != 0);
    return 1;
}
static int l_getlookvec(lua_State* S) {
    uint64_t cam = find_camera();
    float cf[12] = {0};
    if (is_ptr(cam)) mo_read(cam + 0xc0, cf, sizeof(cf));
    lua_pushnumber(S, -cf[2]); lua_pushnumber(S, -cf[5]); lua_pushnumber(S, -cf[8]);
    return 3;
}

static int l_facepart(lua_State* S);
static int l_getcameracframe(lua_State* S) {
    uint64_t dm = datamodel();
    uint64_t ws = is_ptr(dm) ? r64(dm + 0x148) : 0;
    uint64_t cam = is_ptr(ws) ? r64(ws + 0x4a0) : 0;
    if (!is_ptr(cam)) { lua_pushnil(S); return 1; }
    float cf[12];
    if (!mo_read(cam + 0xc0, cf, sizeof(cf))) { lua_pushnil(S); return 1; }
    for (int i = 0; i < 12; i++) lua_pushnumber(S, cf[i]);
    return 12;
}
static int l_getcamerafov(lua_State* S) {
    uint64_t dm = datamodel();
    uint64_t ws = is_ptr(dm) ? r64(dm + 0x148) : 0;
    uint64_t cam = is_ptr(ws) ? r64(ws + 0x4a0) : 0;
    float fov = 70.0f;
    if (is_ptr(cam)) mo_read(cam + 0x128, &fov, 4);
    lua_pushnumber(S, fov);
    return 1;
}
static int l_facecam(lua_State* S) {
    float tx = (float)luaL_checknumber(S, 1), ty = (float)luaL_checknumber(S, 2), tz = (float)luaL_checknumber(S, 3);
    uint64_t dm = datamodel();
    uint64_t ws = is_ptr(dm) ? r64(dm + 0x148) : 0;
    uint64_t cam = is_ptr(ws) ? r64(ws + 0x4a0) : 0;
    if (!is_ptr(cam)) { lua_pushboolean(S, 0); return 1; }
    float pos[3]; if (!mo_read(cam + 0xe4, pos, 12)) { lua_pushboolean(S, 0); return 1; }
    float lx = tx - pos[0], ly = ty - pos[1], lz = tz - pos[2];
    float m = sqrtf(lx*lx + ly*ly + lz*lz);
    if (m < 0.001f) { lua_pushboolean(S, 0); return 1; }
    lx /= m; ly /= m; lz /= m;
    float rx = lz, ry = 0, rz = -lx;
    float rm = sqrtf(rx*rx + rz*rz);
    if (rm < 0.001f) { rx = 1; rz = 0; rm = 1; }
    rx /= rm; rz /= rm;
    float ux = ry * lz - rz * ly, uy = rz * lx - rx * lz, uz = rx * ly - ry * lx;
    float rot[9] = { rx, ux, -lx, ry, uy, -ly, rz, uz, -lz };
    mo_write(cam + 0xc0, rot, sizeof(rot));
    lua_pushboolean(S, 1);
    return 1;
}
static int l_ghostclick(lua_State* S) {
    int x = (int)luaL_checkinteger(S, 1), y = (int)luaL_checkinteger(S, 2);
    POINT cur; GetCursorPos(&cur);
    SetCursorPos(x, y);
    INPUT in = {0};
    in.type = INPUT_MOUSE;
    in.mi.dwFlags = MOUSEEVENTF_LEFTDOWN;
    SendInput(1, &in, sizeof(in));
    Sleep(10);
    in.mi.dwFlags = MOUSEEVENTF_LEFTUP;
    SendInput(1, &in, sizeof(in));
    SetCursorPos(cur.x, cur.y);
    lua_pushboolean(S, 1);
    return 1;
}
static void executor_api(lua_State* S);
static void lua_setup(void) {
    L = luaL_newstate();
    luaL_openlibs(L);
    lua_pushcfunction(L, l_print); lua_setglobal(L, "print");

    // camada de jogo: depende dos offsets do Roblox, fica na UI
    lua_register(L, "getlocalplayer", l_getlocalplayer);
    lua_register(L, "getplayers", l_getplayers);
    lua_register(L, "getposition", l_getposition);
    lua_register(L, "gethealth", l_gethealth);
    lua_register(L, "setwalkspeed", l_setwalkspeed);
    lua_register(L, "setjumppower", l_setjumppower);
    lua_register(L, "getwalkspeed", l_getwalkspeed);
    lua_register(L, "teleport", l_teleport);
    lua_register(L, "worldtoscreen", l_w2s);
    lua_register(L, "iskey", l_iskey);
    lua_register(L, "getlookvec", l_getlookvec);
    lua_register(L, "fullbright", l_fullbright);
    lua_register(L, "fpsunlock", l_fpsunlock);
    lua_register(L, "jiggle", l_jiggle);
    lua_register(L, "facepart", l_facepart);
    lua_register(L, "getcameracframe", l_getcameracframe);
    lua_register(L, "getcamerafov", l_getcamerafov);
    lua_register(L, "facecam", l_facecam);
    lua_register(L, "ghostclick", l_ghostclick);
    lua_getglobal(L, "debug");
    if (lua_istable(L, -1)) {
        lua_pushcfunction(L, l_debug_getupvalues); lua_setfield(L, -2, "getupvalues");
        lua_pushcfunction(L, l_debug_setupvalue); lua_setfield(L, -2, "setupvalue");
    }
    lua_pop(L, 1);

    // modulos do executor (fs, crypt, http, env, task, console, input, misc, debug)
    rbx::register_all(L);
    executor_api(L);
}


// ---------- executor API (game/Instance/Vector3/loadstring/HttpGet) ----------

static int classname_of(uint64_t inst, char* out, int maxn) {
    uint64_t cd = r64(inst + OFF_INST_CLASSDESC);
    if (!is_ptr(cd)) return 0;
    uint64_t cn = r64(cd + OFF_CLASSDESC_NAME);
    if (!is_ptr(cn)) return 0;
    return rstr(cn, out, maxn);
}

// ---- Vector2/3 ----
typedef struct { float x, y; } V2;
// ---- Vector3 ----
typedef struct { float x, y, z; } V3;
static int v3_new(lua_State* S) {
    float x = (float)luaL_optnumber(S, 1, 0), y = (float)luaL_optnumber(S, 2, 0), z = (float)luaL_optnumber(S, 3, 0);
    V3* v = (V3*)lua_newuserdata(S, sizeof(V3));
    v->x = x; v->y = y; v->z = z;
    luaL_getmetatable(S, "RBX.Vector3"); lua_setmetatable(S, -2);
    return 1;
}
static V3* tov3(lua_State* S, int i) {
    void* u = luaL_checkudata(S, i, "RBX.Vector3");
    return (V3*)u;
}
static int v3_index(lua_State* S) {
    V3* v = tov3(S, 1);
    const char* k = luaL_checkstring(S, 2);
    if (!strcmp(k, "X") || !strcmp(k, "x")) lua_pushnumber(S, v->x);
    else if (!strcmp(k, "Y") || !strcmp(k, "y")) lua_pushnumber(S, v->y);
    else if (!strcmp(k, "Z") || !strcmp(k, "z")) lua_pushnumber(S, v->z);
    else if (!strcmp(k, "Magnitude") || !strcmp(k, "magnitude")) lua_pushnumber(S, sqrt(v->x*v->x + v->y*v->y + v->z*v->z));
    else lua_pushnil(S);
    return 1;
}
static int v3_tostring(lua_State* S) { V3* v = tov3(S, 1); lua_pushfstring(S, "%f, %f, %f", v->x, v->y, v->z); return 1; }
static int v3_add(lua_State* S) { V3* a = tov3(S, 1); V3* b = tov3(S, 2); lua_Number x = a->x+b->x, y = a->y+b->y, z = a->z+b->z; V3* r = (V3*)lua_newuserdata(S, sizeof(V3)); r->x=(float)x; r->y=(float)y; r->z=(float)z; luaL_getmetatable(S, "RBX.Vector3"); lua_setmetatable(S, -2); return 1; }
static int v3_sub(lua_State* S) { V3* a = tov3(S, 1); V3* b = tov3(S, 2); V3* r = (V3*)lua_newuserdata(S, sizeof(V3)); r->x=a->x-b->x; r->y=a->y-b->y; r->z=a->z-b->z; luaL_getmetatable(S, "RBX.Vector3"); lua_setmetatable(S, -2); return 1; }
static int v3_mul(lua_State* S) {
    float x, y, z;
    if (lua_type(S,1)==LUA_TNUMBER) { lua_Number n=lua_tonumber(S,1); V3* b=tov3(S,2); x=(float)(n*b->x); y=(float)(n*b->y); z=(float)(n*b->z); }
    else { V3* a=tov3(S,1); lua_Number n=lua_tonumber(S,2); x=(float)(a->x*n); y=(float)(a->y*n); z=(float)(a->z*n); }
    V3* r = (V3*)lua_newuserdata(S, sizeof(V3));
    r->x=x; r->y=y; r->z=z;
    luaL_getmetatable(S, "RBX.Vector3"); lua_setmetatable(S, -2);
    return 1;
}

// ---- Instance ----
typedef struct { uint64_t va; } RInst;
static int pushinst(lua_State* S, uint64_t va) {
    if (!is_ptr(va)) { lua_pushnil(S); return 1; }
    RInst* r = (RInst*)lua_newuserdata(S, sizeof(RInst));
    r->va = va;
    luaL_getmetatable(S, "RBX.Instance"); lua_setmetatable(S, -2);
    return 1;
}
static RInst* toinst(lua_State* S, int i) { return (RInst*)luaL_checkudata(S, i, "RBX.Instance"); }

static int inst_children_impl(lua_State* S, uint64_t inst) {
    lua_newtable(S);
    uint64_t arr = r64(inst + OFF_INST_CHILDREN);
    if (!is_ptr(arr)) return 1;
    uint64_t s = r64(arr), e = r64(arr + 8);
    if (!is_ptr(s) || !is_ptr(e) || e <= s) return 1;
    uint64_t n = (e - s) / 8; if (n > 2000) n = 2000;
    int idx = 1;
    for (uint64_t i = 0; i < n; i++) {
        uint64_t c = r64(s + i * 8);
        if (!is_ptr(c)) continue;
        lua_pushinteger(S, idx++);
        pushinst(S, c);
        lua_settable(S, -3);
    }
    return 1;
}
static int inst_findfirstchildofclass(lua_State* S) {
    RInst* r = toinst(S, 1);
    const char* want = luaL_checkstring(S, 2);
    uint64_t arr = r64(r->va + OFF_INST_CHILDREN);
    if (is_ptr(arr)) {
        uint64_t s = r64(arr), e = r64(arr + 8);
        if (is_ptr(s) && is_ptr(e) && e > s) {
            uint64_t n = (e - s) / 8; if (n > 500) n = 500;
            for (uint64_t i = 0; i < n; i++) {
                uint64_t c = r64(s + i * 8);
                if (!is_ptr(c)) continue;
                char cls[64] = {0}; classname_of(c, cls, sizeof(cls));
                if (!strcmp(cls, want)) return pushinst(S, c);
            }
        }
    }
    lua_pushnil(S);
    return 1;
}
static int inst_findfirstchild(lua_State* S) {
    RInst* r = toinst(S, 1);
    const char* name = luaL_checkstring(S, 2);
    return pushinst(S, find_child(r->va, name));
}
static int inst_waitforchild(lua_State* S) {
    RInst* r = toinst(S, 1);
    const char* name = luaL_checkstring(S, 2);
    double timeout = luaL_optnumber(S, 3, 5.0);
    DWORD t0 = GetTickCount();
    for (;;) {
        uint64_t c = find_child(r->va, name);
        if (is_ptr(c)) return pushinst(S, c);
        if ((GetTickCount() - t0) / 1000.0 > timeout) { lua_pushnil(S); return 1; }
        Sleep(100);
    }
}
static int inst_getchildren(lua_State* S) { RInst* r = toinst(S, 1); return inst_children_impl(S, r->va); }
static int inst_isa(lua_State* S) {
    RInst* r = toinst(S, 1);
    const char* want = luaL_checkstring(S, 2);
    char cls[64] = {0};
    classname_of(r->va, cls, sizeof(cls));
    lua_pushboolean(S, !_stricmp(cls, want));
    return 1;
}
static int inst_tostring(lua_State* S) {
    RInst* r = toinst(S, 1);
    char nm[64] = {0}; rname(r->va, nm, sizeof(nm));
    lua_pushfstring(S, "%s (0x%llX)", nm[0] ? nm : "Instance", r->va);
    return 1;
}

// rastreio de propriedades/metodos de instancia nao implementados (auditoria).
// Ligado por HV2_TRACE_INST=1: acesso desconhecido vira funcao que loga o nome e chama nil,
// para o script seguir e denunciar exatamente o que falta. Desligado por padrao.
static int g_traceInst = -1;
static int trace_inst_on(void) {
    if (g_traceInst < 0) {
        char v[8] = {0};
        g_traceInst = (GetEnvironmentVariableA("HV2_TRACE_INST", v, sizeof(v)) > 0 && v[0] == '1') ? 1 : 0;
    }
    return g_traceInst;
}
static int inst_trace_call(lua_State* S) {
    const char* k = lua_tostring(S, lua_upvalueindex(1));
    logline("[inst] chamada de metodo ausente: ");
    logline(k ? k : "?");
    g_logdirty = 1;
    lua_pushnil(S);
    return 1;
}

// Capacidade ausente por desenho: criar instancia exige o heap do cliente (in-process).
// Falha com o nome no log E no erro, em vez de "missing method" sem causa.
// primeiro argumento string da pilha (metodo passa self como 1)
static const char* first_string_arg(lua_State* S) {
    for (int i = 1; i <= lua_gettop(S); i++)
        if (lua_type(S, i) == LUA_TSTRING) return lua_tostring(S, i);
    return "?";
}

static int l_instance_new(lua_State* S) {
    const char* cls = first_string_arg(S);
        char msg[192];
        _snprintf_s(msg, sizeof(msg), _TRUNCATE,
                    "[gap] Instance.new(%s) indisponivel: requer o heap do cliente (in-process)", cls);
        logline(msg);
        g_logdirty = 1;
        return (luaL_error(S, "Instance.new indisponivel neste desenho (in-process): %s", cls), 0);
    }

    static int l_getobjects(lua_State* S) {
        const char* asset = first_string_arg(S);
        char msg[192];
        _snprintf_s(msg, sizeof(msg), _TRUNCATE,
                    "[gap] game:GetObjects(%s) indisponivel: requer instanciacao de asset no cliente", asset);
        logline(msg);
        g_logdirty = 1;
        return (luaL_error(S, "game:GetObjects indisponivel neste desenho (in-process)"), 0);
    }

static int inst_ret_true(lua_State* S)  { (void)S; lua_pushboolean(S, 1); return 1; }
static int inst_ret_false(lua_State* S) { (void)S; lua_pushboolean(S, 0); return 1; }

// coleta recursiva de descendentes (limite de profundidade/quantidade para nao travar)
static void collect_desc(uint64_t inst, int depth, int maxdepth, lua_State* S, int* idx) {
    if (depth > maxdepth || *idx > 4000) return;
    uint64_t arr = r64(inst + OFF_INST_CHILDREN);
    if (!is_ptr(arr)) return;
    uint64_t st = r64(arr), en = r64(arr + OFF_INST_CHILD_END);
    if (!is_ptr(st) || !is_ptr(en) || en <= st) return;
    uint64_t n = (en - st) / 8;
    if (n > 2000) n = 2000;
    for (uint64_t i = 0; i < n && *idx < 4000; i++) {
        uint64_t c = r64(st + i * 8);
        if (!is_ptr(c)) continue;
        lua_pushinteger(S, ++(*idx));
        pushinst(S, c);
        lua_settable(S, -3);
        collect_desc(c, depth + 1, maxdepth, S, idx);
    }
}

static int inst_getdescendants(lua_State* S) {
    RInst* r = toinst(S, 1);
    lua_newtable(S);
    int idx = 0;
    collect_desc(r->va, 0, 6, S, &idx);
    return 1;
}

static int inst_getfullname(lua_State* S) {
    RInst* r = toinst(S, 1);
    char parts[24][64];
    int n = 0;
    uint64_t cur = r->va;
    for (int d = 0; d < 24 && is_ptr(cur); d++) {
        char nm[64] = {0};
        rname(cur, nm, sizeof(nm));
        if (!nm[0]) break;
        _snprintf_s(parts[n], 64, _TRUNCATE, "%s", nm);
        n++;
        cur = r64(cur + OFF_INST_PARENT);
    }
    char out[1600] = {0};
    for (int i = n - 1; i >= 0; i--) {
        if (out[0]) strncat_s(out, sizeof(out), ".", _TRUNCATE);
        strncat_s(out, sizeof(out), parts[i], _TRUNCATE);
    }
    lua_pushstring(S, out);
    return 1;
}

// __index: metodos primeiro, depois propriedades
static int inst_index(lua_State* S) {
    RInst* r = toinst(S, 1);
    const char* k = luaL_checkstring(S, 2);
    if (!strcmp(k, "FindFirstChild")) { lua_pushcfunction(S, inst_findfirstchild); return 1; }
    if (!strcmp(k, "FindFirstChildOfClass")) { lua_pushcfunction(S, inst_findfirstchildofclass); return 1; }
    if (!strcmp(k, "WaitForChild")) { lua_pushcfunction(S, inst_waitforchild); return 1; }
    if (!strcmp(k, "GetChildren")) { lua_pushcfunction(S, inst_getchildren); return 1; }
    if (!strcmp(k, "IsA")) { lua_pushcfunction(S, inst_isa); return 1; }
    if (!strcmp(k, "GetDescendants")) { lua_pushcfunction(S, inst_getdescendants); return 1; }
    if (!strcmp(k, "GetFullName")) { lua_pushcfunction(S, inst_getfullname); return 1; }
    if (!strcmp(k, "Name")) { char nm[64]={0}; rname(r->va, nm, sizeof(nm)); lua_pushstring(S, nm); return 1; }
    if (!strcmp(k, "ClassName")) { char c[64]={0}; classname_of(r->va, c, sizeof(c)); lua_pushstring(S, c); return 1; }
    if (!strcmp(k, "Parent")) { return pushinst(S, r64(r->va + 0x60)); }
    if (!strcmp(k, "LocalPlayer")) { return pushinst(S, r64(r->va + 0x118)); }
    char cls[64] = {0};
    classname_of(r->va, cls, sizeof(cls));
    if (!_stricmp(cls, "Humanoid")) {
        if (!strcmp(k, "Health")) { lua_pushnumber(S, rf(r->va + OFF_HUM_HEALTH)); return 1; }
        if (!strcmp(k, "MaxHealth")) { lua_pushnumber(S, rf(r->va + OFF_HUM_MAXHEALTH)); return 1; }
        if (!strcmp(k, "WalkSpeed")) { lua_pushnumber(S, rf(r->va + OFF_HUM_WALKSPEED)); return 1; }
        if (!strcmp(k, "JumpPower")) { lua_pushnumber(S, rf(r->va + OFF_HUM_JUMPPOWER)); return 1; }
    }
    if (!_stricmp(cls, "RunService")) {
        if (!strcmp(k, "IsStudio"))  { lua_pushcfunction(S, inst_ret_false); return 1; }  // cliente vivo
        if (!strcmp(k, "IsClient"))  { lua_pushcfunction(S, inst_ret_true);  return 1; }
        if (!strcmp(k, "IsServer"))  { lua_pushcfunction(S, inst_ret_false); return 1; }
        if (!strcmp(k, "IsRunning")) { lua_pushcfunction(S, inst_ret_true);  return 1; }
    }
    if (!_stricmp(cls, "Player")) {
        if (!strcmp(k, "UserId")) { lua_pushnumber(S, (double)r64(r->va + OFF_PLAYER_USERID)); return 1; }
        if (!strcmp(k, "DisplayName")) { char d[64]={0}; rstr(r->va + OFF_PLAYER_DISPNAME, d, sizeof(d)); lua_pushstring(S, d); return 1; }
        if (!strcmp(k, "Character")) { return pushinst(S, r64(r->va + OFF_PLAYER_CHAR)); }
        if (!strcmp(k, "Team")) { return pushinst(S, r64(r->va + OFF_PLAYER_TEAM)); }
    }
    if (!_stricmp(cls, "DataModel")) {
        if (!strcmp(k, "PlaceId")) { lua_pushnumber(S, (double)r64(r->va + OFF_DM_PLACEID)); return 1; }
        if (!strcmp(k, "JobId")) { char j[80]={0}; rstr(r->va + OFF_DM_JOBID, j, sizeof(j)); lua_pushstring(S, j); return 1; }
        if (!strcmp(k, "Workspace") || !strcmp(k, "workspace")) { return pushinst(S, r64(r->va + OFF_DM_WORKSPACE)); }
    }
    if (!strcmp(k, "Visible")) { uint8_t v = 0; mo_read(r->va + OFF_GUI_VISIBLE, &v, 1); lua_pushboolean(S, v); return 1; }
    if (!strcmp(k, "Position")) {
        uint64_t prim = r64(r->va + OFF_PART_PRIM);
        float p[3] = {0}; if (is_ptr(prim)) mo_read(prim + OFF_PRIM_POS, p, 12);
        V3* v = (V3*)lua_newuserdata(S, sizeof(V3)); v->x = p[0]; v->y = p[1]; v->z = p[2];
        luaL_getmetatable(S, "RBX.Vector3"); lua_setmetatable(S, -2);
        return 1;
    }
    if (!strcmp(k, "Velocity")) {
        uint64_t prim = r64(r->va + OFF_PART_PRIM);
        float p[3] = {0}; if (is_ptr(prim)) mo_read(prim + OFF_PRIM_VEL, p, 12);
        V3* v = (V3*)lua_newuserdata(S, sizeof(V3)); v->x = p[0]; v->y = p[1]; v->z = p[2];
        luaL_getmetatable(S, "RBX.Vector3"); lua_setmetatable(S, -2);
        return 1;
    }
    if (!strcmp(k, "Size")) {
        uint64_t prim = r64(r->va + OFF_PART_PRIM);
        float p[3] = {0}; if (is_ptr(prim)) mo_read(prim + OFF_PRIM_SIZE, p, 12);
        V3* v = (V3*)lua_newuserdata(S, sizeof(V3)); v->x = p[0]; v->y = p[1]; v->z = p[2];
        luaL_getmetatable(S, "RBX.Vector3"); lua_setmetatable(S, -2);
        return 1;
    }
    if (!strcmp(k, "CollisionFlags")) {
        uint64_t prim = r64(r->va + OFF_PART_PRIM);
        uint8_t f = 0; if (is_ptr(prim)) mo_read(prim + OFF_PRIM_FLAGS, &f, 1);
        lua_pushinteger(S, f);
        return 1;
    }
    if (!strcmp(k, "Enabled")) { uint8_t v = 0; mo_read(r->va + OFF_GUI_ENABLED, &v, 1); lua_pushboolean(S, v); return 1; }
    if (!strcmp(k, "AbsolutePosition")) {
        float p[2] = {0}; mo_read(r->va + OFF_GUI_ABSPOS, p, 8);
        V2* v = (V2*)lua_newuserdata(S, sizeof(V2)); v->x = p[0]; v->y = p[1];
        luaL_getmetatable(S, "RBX.Vector2"); lua_setmetatable(S, -2);
        return 1;
    }
    if (!strcmp(k, "AbsoluteSize")) {
        float p[2] = {0}; mo_read(r->va + OFF_GUI_ABSSIZE, p, 8);
        V2* v = (V2*)lua_newuserdata(S, sizeof(V2)); v->x = p[0]; v->y = p[1];
        luaL_getmetatable(S, "RBX.Vector2"); lua_setmetatable(S, -2);
        return 1;
    }
    if (!strcmp(k, "Text")) {
        char t[256] = {0};
        uint64_t tp = r64(r->va + OFF_GUI_TEXT);
        if (is_ptr(tp)) rstr(tp, t, sizeof(t)); else rstr(r->va + OFF_GUI_TEXT, t, sizeof(t));
        lua_pushstring(S, t);
        return 1;
    }
    if (!strcmp(k, "Position")) {
        uint64_t prim = r64(r->va + OFF_PART_PRIM);
        if (is_ptr(prim)) {
            float p[3] = {0}; mo_read(prim + OFF_PRIM_POS, p, 12);
            lua_Number x=p[0], y=p[1], z=p[2];
            V3* v = (V3*)lua_newuserdata(S, sizeof(V3)); v->x=(float)x; v->y=(float)y; v->z=(float)z;
            luaL_getmetatable(S, "RBX.Vector3"); lua_setmetatable(S, -2);
            return 1;
        }
        lua_pushnil(S); return 1;
    }
    if (!strcmp(k, "CurrentCamera")) {
        // via workspace pai
        return pushinst(S, r64(r->va + OFF_WS_CAMERA));
    }
    if (!strcmp(k, "ViewportSize")) {
        float vs[2] = {0};
        mo_read(r->va + OFF_CAM_VIEWPORT, vs, 8);
        V2* v = (V2*)lua_newuserdata(S, sizeof(V2)); v->x = vs[0]; v->y = vs[1];
        luaL_getmetatable(S, "RBX.Vector2"); lua_setmetatable(S, -2);
        return 1;
    }
    if (!strcmp(k, "FieldOfView")) {
        float fov = rf(r->va + OFF_CAM_FOV);
        // build 0.747 expoe o FOV em radianos (1.2217 = 70 graus); API do Roblox usa graus
        if (fov > 0.0f && fov < 3.5f) fov = (float)(fov * 57.2957795);
        lua_pushnumber(S, fov); return 1; }
    if (trace_inst_on()) {
        lua_pushstring(S, k);
        lua_pushcclosurek(S, inst_trace_call, k, 1, NULL);
        return 1;
    }
    lua_pushnil(S);
    return 1;
}
static int inst_newindex(lua_State* S) {
    RInst* r = toinst(S, 1);
    const char* k = luaL_checkstring(S, 2);
    char cls[64] = {0};
    classname_of(r->va, cls, sizeof(cls));
    if (!_stricmp(cls, "Humanoid")) {
        if (!strcmp(k, "WalkSpeed")) { float v=(float)luaL_checknumber(S,3); mo_write(r->va + OFF_HUM_WALKSPEED, &v, 4); mo_write(r->va + OFF_HUM_WSCHECK, &v, 4); return 0; }
        if (!strcmp(k, "JumpPower")) { float v=(float)luaL_checknumber(S,3); mo_write(r->va + OFF_HUM_JUMPPOWER, &v, 4); return 0; }
        if (!strcmp(k, "Health")) { float v=(float)luaL_checknumber(S,3); mo_write(r->va + OFF_HUM_HEALTH, &v, 4); return 0; }
    }
    if (!strcmp(k, "Position")) {
        V3* v = tov3(S, 3);
        uint64_t prim = r64(r->va + OFF_PART_PRIM);
        if (is_ptr(prim)) { float p[3] = {v->x, v->y, v->z}; mo_write(prim + OFF_PRIM_POS, p, 12); }
        return 0;
    }
    if (!strcmp(k, "Velocity") || !strcmp(k, "AssemblyLinearVelocity")) {
        V3* v = tov3(S, 3);
        uint64_t prim = r64(r->va + OFF_PART_PRIM);
        if (is_ptr(prim)) { float p[3] = {v->x, v->y, v->z}; mo_write(prim + 0xe0, p, 12); }
        return 0;
    }
    if (!strcmp(k, "Size")) {
        V3* v = tov3(S, 3);
        uint64_t prim = r64(r->va + OFF_PART_PRIM);
        if (is_ptr(prim)) { float p[3] = {v->x, v->y, v->z}; mo_write(prim + 0x1c4, p, 12); }
        return 0;
    }
    if (!strcmp(k, "CollisionFlags")) {
        uint64_t prim = r64(r->va + OFF_PART_PRIM);
        if (is_ptr(prim)) { uint8_t f = (uint8_t)luaL_checkinteger(S, 3); mo_write(prim + 0x1be, &f, 1); }
        return 0;
    }
    return 0;
}

// ---- game / services ----
static uint64_t g_dm(void) { return datamodel(); }
static int game_getservice(lua_State* S) {
    const char* name = luaL_checkstring(S, 2);
    uint64_t dm = g_dm();
    if (!is_ptr(dm)) { lua_pushnil(S); return 1; }
    // RunService: o compat registra um proxy com RenderStepped/Heartbeat/Stepped reais
    // (alimentados pelo tick do painel); devolvemos ele no lugar da instancia.
    if (name_loose_eq(name, "RunService")) {
        lua_getglobal(S, "__HV2_RUNSVC");
        if (lua_istable(S, -1)) return 1;
        lua_pop(S, 1);
    }
    uint64_t svc = find_child(dm, name);
    if (!is_ptr(svc)) svc = find_child_by_class(dm, name);   // "Run Service" atende "RunService"
    if (!is_ptr(svc) && name_loose_eq(name, "Workspace")) svc = r64(dm + OFF_DM_WORKSPACE);
    if (!is_ptr(svc)) {
        char msg[128];
        _snprintf_s(msg, sizeof(msg), _TRUNCATE, "[svc] GetService(%s) nao encontrado na arvore", name);
        logline(msg);
        g_logdirty = 1;
    }
    return pushinst(S, svc);
}
static int game_index(lua_State* S);
static int game_httpget(lua_State* S) {
    const char* url = luaL_checkstring(S, 2);
    HINTERNET h1 = InternetOpenA("hvrbx/1.0", INTERNET_OPEN_TYPE_DIRECT, NULL, NULL, 0);
    if (!h1) { lua_pushstring(S, ""); return 1; }
    DWORD fl = INTERNET_FLAG_RELOAD | INTERNET_FLAG_NO_CACHE_WRITE;
    if (!_strnicmp(url, "https:", 6)) fl |= INTERNET_FLAG_SECURE;
    HINTERNET h2 = InternetOpenUrlA(h1, url, NULL, 0, fl, 0);
    // buffer dinamico: script externo passa de 1 MiB com facilidade (o 1.0 cortava em 512 KiB)
    const size_t cap = 8u * 1024u * 1024u;
    char* body = (char*)malloc(cap);
    if (!body) { InternetCloseHandle(h1); lua_pushstring(S, ""); lua_pushboolean(S, 0); return 2; }
    size_t total = 0;
    DWORD rd = 0;
    if (h2) {
        do {
            if (!InternetReadFile(h2, body + total, (DWORD)(cap - total), &rd)) break;
            total += rd;
        } while (rd > 0 && total < cap);
        InternetCloseHandle(h2);
    }
    InternetCloseHandle(h1);
    lua_pushlstring(S, body, total);
    lua_pushboolean(S, total >= cap);   // 2o retorno: truncou?
    if (total >= cap) { logline("[http] resposta truncada em 8 MiB"); g_logdirty = 1; }
    free(body);
    return 2;
}
static int game_index(lua_State* S) {
    const char* k = luaL_checkstring(S, 2);
    if (!strcmp(k, "HttpGet") || !strcmp(k, "HttpGetAsync")) { lua_pushcfunction(S, game_httpget); return 1; }
    if (!strcmp(k, "GetService")) { lua_pushcfunction(S, game_getservice); return 1; }
    if (!strcmp(k, "GetObjects")) { lua_pushcfunction(S, l_getobjects); return 1; }
    if (!strcmp(k, "PlaceId")) { uint64_t dm = g_dm(); lua_pushnumber(S, is_ptr(dm) ? (double)r64(dm + OFF_DM_PLACEID) : 0); return 1; }
    if (!strcmp(k, "GameId"))  { uint64_t dm = g_dm(); lua_pushnumber(S, is_ptr(dm) ? (double)r64(dm + OFF_DM_GAMEID) : 0); return 1; }
    if (!strcmp(k, "CreatorId")) { uint64_t dm = g_dm(); lua_pushnumber(S, is_ptr(dm) ? (double)r64(dm + OFF_DM_CREATORID) : 0); return 1; }
    if (!strcmp(k, "JobId")) { uint64_t dm = g_dm(); char j[80]={0}; if (is_ptr(dm)) rstr(dm + OFF_DM_JOBID, j, sizeof(j)); lua_pushstring(S, j); return 1; }
    if (!strcmp(k, "Workspace") || !strcmp(k, "workspace")) { uint64_t dm = g_dm(); return pushinst(S, is_ptr(dm) ? r64(dm + OFF_DM_WORKSPACE) : 0); }
    lua_pushnil(S);
    return 1;
}

// ---- wrappers Luau: texto -> bytecode -> luau_load (compilador do core) ----
static int x_luaL_loadstring(lua_State* S, const char* code) {
    char* blob = NULL;
    size_t blen = 0;
    if (rbx::compile_source(code, strlen(code), &blob, &blen) != 0) {
        lua_pushstring(S, "falha ao compilar");
        return LUA_ERRSYNTAX;
    }
    int r = luau_load(S, "=chunk", blob, blen, 0);
    free(blob);
    return r;
}
static int x_luaL_dostring(lua_State* S, const char* code) {
    int st = x_luaL_loadstring(S, code);
    if (st != 0) return st;
    return lua_pcall(S, 0, LUA_MULTRET, 0);
}
#define luaL_loadstring x_luaL_loadstring
#define luaL_dostring x_luaL_dostring

// wrapper de exec: leva erro assincrono para o log do painel (o scheduler engole)
static void ensure_execwrap(lua_State* S) {
    lua_getglobal(S, "__HV2_WRAP");
    if (lua_isfunction(S, -1)) { lua_pop(S, 1); return; }
    lua_pop(S, 1);
    luaL_dostring(S,
        "__HV2_WRAP = function(f)\n"
        "  return function()\n"
        "    local ok, e = pcall(f)\n"
        "    if not ok then print('[erro]') print(tostring(e)) end\n"
        "    return ok\n"
        "  end\n"
        "end");
}

static int l_debug_getupvalues(lua_State* S) {
    luaL_checktype(S, 1, LUA_TFUNCTION);
    lua_newtable(S);
    for (int i = 1; i <= 60; i++) {
        const char* name = lua_getupvalue(S, 1, i);
        if (!name) break;
        lua_pushstring(S, name);
        lua_pushvalue(S, -2);
        lua_settable(S, -3);
        lua_pop(S, 1);
    }
    return 1;
}
static int l_debug_setupvalue(lua_State* S) {
    luaL_checktype(S, 1, LUA_TFUNCTION);
    int idx = (int)luaL_checkinteger(S, 2);
    lua_pushvalue(S, 3);
    lua_setupvalue(S, 1, idx);
    return 0;
}

static int l_wait(lua_State* S) {
    double s = luaL_optnumber(S, 1, 0.03);
    Sleep((DWORD)(s * 1000));
    lua_pushnumber(S, s);
    return 1;
}
static int l_tick(lua_State* S) { lua_pushnumber(S, (double)GetTickCount64() / 1000.0); return 1; }


static LRESULT CALLBACK WndProc(HWND w, UINT m, WPARAM wp, LPARAM lp);
char g_l1[128] = "...", g_l2[128] = "", g_l3[128] = "", g_l4[128] = "INSERT=executor F6 lock F5/F7 F8 jp F9 sair";
COLORREF g_c1 = RGB(255, 80, 80), g_c2 = RGB(200, 200, 200);

// ---------- Drawing API (ESP overlay) ----------
#define MAX_DRAW 256
enum { D_TEXT=1, D_SQUARE=2, D_LINE=3 };
typedef struct {
    int used, type, visible, filled, center, outline;
    float x1, y1, x2, y2;
    float r, g, b, thickness, size, alpha;
    char text[256];
} DrawObj;
static DrawObj g_draw[MAX_DRAW];
static HWND g_esp = NULL;
static int  g_espEnabled = 1;   // F3: 0 = overlay escondido (nao reexibir no track)
static HWND g_rbxwnd = NULL;

// Color3: r,g,b floats 0..1
static int color3_new(lua_State* S) {
    float r = (float)luaL_optnumber(S, 1, 1), g = (float)luaL_optnumber(S, 2, 1), b = (float)luaL_optnumber(S, 3, 1);
    float* c = (float*)lua_newuserdata(S, 3 * sizeof(float));
    c[0] = r; c[1] = g; c[2] = b;
    luaL_getmetatable(S, "RBX.Color3"); lua_setmetatable(S, -2);
    return 1;
}
static int color3_fromrgb(lua_State* S) {
    float r = (float)luaL_optnumber(S, 1, 255) / 255.0f, g = (float)luaL_optnumber(S, 2, 255) / 255.0f, b = (float)luaL_optnumber(S, 3, 255) / 255.0f;
    float* c = (float*)lua_newuserdata(S, 3 * sizeof(float));
    c[0] = r; c[1] = g; c[2] = b;
    luaL_getmetatable(S, "RBX.Color3"); lua_setmetatable(S, -2);
    return 1;
}
static int color3_index(lua_State* S) {
    float* c = (float*)luaL_checkudata(S, 1, "RBX.Color3");
    const char* k = luaL_checkstring(S, 2);
    if (!strcmp(k, "R")) lua_pushnumber(S, c[0]);
    else if (!strcmp(k, "G")) lua_pushnumber(S, c[1]);
    else if (!strcmp(k, "B")) lua_pushnumber(S, c[2]);
    else lua_pushnil(S);
    return 1;
}
// Vector2
static int v2_new(lua_State* S) {
    float x = (float)luaL_optnumber(S, 1, 0), y = (float)luaL_optnumber(S, 2, 0);
    V2* v = (V2*)lua_newuserdata(S, sizeof(V2));
    v->x = x; v->y = y;
    luaL_getmetatable(S, "RBX.Vector2"); lua_setmetatable(S, -2);
    return 1;
}
static int v2_index(lua_State* S) {
    V2* v = (V2*)luaL_checkudata(S, 1, "RBX.Vector2");
    const char* k = luaL_checkstring(S, 2);
    if (!strcmp(k, "X") || !strcmp(k, "x")) lua_pushnumber(S, v->x);
    else if (!strcmp(k, "Y") || !strcmp(k, "y")) lua_pushnumber(S, v->y);
    else lua_pushnil(S);
    return 1;
}
static V2* tov2(lua_State* S, int i) { return (V2*)luaL_checkudata(S, i, "RBX.Vector2"); }
static float* tocolor(lua_State* S, int i) { return (float*)luaL_checkudata(S, i, "RBX.Color3"); }

static int drawing_new(lua_State* S) {
    const char* type = luaL_checkstring(S, 1);
    int idx = -1;
    for (int i = 0; i < MAX_DRAW; i++) if (!g_draw[i].used) { idx = i; break; }
    if (idx < 0) { lua_pushnil(S); return 1; }
    DrawObj* d = &g_draw[idx];
    memset(d, 0, sizeof(*d));
    d->used = 1; d->visible = 0; d->r = d->g = d->b = 1.0f;
    d->thickness = 1.0f; d->size = 16.0f; d->alpha = 1.0f;
    if (!_stricmp(type, "Text")) d->type = D_TEXT;
    else if (!_stricmp(type, "Square")) d->type = D_SQUARE;
    else if (!_stricmp(type, "Line")) d->type = D_LINE;
    else { lua_pushnil(S); return 1; }
    DrawObj** u = (DrawObj**)lua_newuserdata(S, sizeof(DrawObj*));
    *u = d;
    luaL_getmetatable(S, "RBX.Drawing"); lua_setmetatable(S, -2);
    return 1;
}
static DrawObj* todraw(lua_State* S, int i) { return *(DrawObj**)luaL_checkudata(S, i, "RBX.Drawing"); }
static int draw_index(lua_State* S) {
    DrawObj* d = todraw(S, 1);
    const char* k = luaL_checkstring(S, 2);
    if (!strcmp(k, "Visible")) lua_pushboolean(S, d->visible);
    else if (!strcmp(k, "Text")) lua_pushstring(S, d->text);
    else if (!strcmp(k, "Size")) lua_pushnumber(S, d->size);
    else if (!strcmp(k, "Thickness")) lua_pushnumber(S, d->thickness);
    else if (!strcmp(k, "Filled")) lua_pushboolean(S, d->filled);
    else if (!strcmp(k, "Center")) lua_pushboolean(S, d->center);
    else if (!strcmp(k, "Outline")) lua_pushboolean(S, d->outline);
    else if (!strcmp(k, "Transparency")) lua_pushnumber(S, d->alpha);
    else if (!strcmp(k, "Remove")) lua_pushcfunction(S, NULL); // substituido abaixo
    else lua_pushnil(S);
    if (!strcmp(k, "Remove")) { lua_pop(S, 1); lua_getfield(S, LUA_REGISTRYINDEX, "RBX.DrawingRemove"); }
    return 1;
}
static int draw_newindex(lua_State* S) {
    DrawObj* d = todraw(S, 1);
    const char* k = luaL_checkstring(S, 2);
    if (!strcmp(k, "Visible")) d->visible = lua_toboolean(S, 3);
    else if (!strcmp(k, "Text")) { const char* t = luaL_checkstring(S, 3); strncpy(d->text, t, sizeof(d->text) - 1); }
    else if (!strcmp(k, "Size")) {
        if (lua_type(S, 3) == LUA_TNUMBER) d->size = (float)lua_tonumber(S, 3);
        else { V2* v = tov2(S, 3); d->x2 = v->x; d->y2 = v->y; }
    }
    else if (!strcmp(k, "Position")) { V2* v = tov2(S, 3); d->x1 = v->x; d->y1 = v->y; }
    else if (!strcmp(k, "From")) { V2* v = tov2(S, 3); d->x1 = v->x; d->y1 = v->y; }
    else if (!strcmp(k, "To")) { V2* v = tov2(S, 3); d->x2 = v->x; d->y2 = v->y; }
    else if (!strcmp(k, "Color")) { float* c = tocolor(S, 3); d->r = c[0]; d->g = c[1]; d->b = c[2]; }
    else if (!strcmp(k, "Thickness")) d->thickness = (float)luaL_checknumber(S, 3);
    else if (!strcmp(k, "Filled")) d->filled = lua_toboolean(S, 3);
    else if (!strcmp(k, "Center")) d->center = lua_toboolean(S, 3);
    else if (!strcmp(k, "Outline")) d->outline = lua_toboolean(S, 3);
    else if (!strcmp(k, "Transparency")) d->alpha = (float)luaL_checknumber(S, 3);
    return 0;
}
static int draw_remove(lua_State* S) { DrawObj* d = todraw(S, 1); d->used = 0; return 0; }

static void esp_track(void);
static void esp_debug(void) { }
// cartao de status desenhado no overlay, com a mesma linguagem do painel
static void hud_paint(HDC dc, int x, int y) {
    const int W = 306, H = 110;
    theme::card(dc, RECT{ x, y, x + W, y + H }, theme::PanelBack, theme::Border, 10);
    theme::dot(dc, x + 12, y + 12, 7, g_base ? theme::Ok : theme::Warn);

    static HFONT fT = NULL, fL = NULL;
    if (!fT) fT = CreateFontA(-15, 0, 0, 0, FW_BOLD, 0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                             CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, FF_SWISS, "Segoe UI");
    if (!fL) fL = CreateFontA(-13, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                             CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, FF_MODERN, "Consolas");
    HGDIOBJ of = SelectObject(dc, fT);
    SetBkMode(dc, TRANSPARENT);
    theme::text(dc, x + 26, y + 7, "HV-2  M/O", theme::Text);
    SelectObject(dc, fL);
    theme::text(dc, 0, y + 11, RBX_VERSION, theme::Muted, true, x + W - 12);
    theme::fill(dc, RECT{ x + 14, y + 32, x + W - 12, y + 33 }, theme::BorderSoft);

    int yy = y + 38;
    theme::text(dc, x + 14, yy, g_l1, g_c1); yy += 18;
    theme::text(dc, x + 14, yy, g_l2, g_c2); yy += 18;
    theme::text(dc, x + 14, yy, g_l3, theme::Text); yy += 18;
    theme::text(dc, x + 14, yy, g_l4, theme::Foot);
    SelectObject(dc, of);
}

static void esp_render(void) {
    esp_track();
    esp_debug();
    if (!g_esp) { static int warned = 0; if (!warned) { logline("[esp] janela NULA"); warned = 1; } return; }
    if (!g_espEnabled) return;   // F3 desligado: nada de pintar por cima
    HDC dc = GetDC(g_esp);
    RECT rc; GetClientRect(g_esp, &rc);
    HBRUSH bg = CreateSolidBrush(RGB(1, 1, 1));
    FillRect(dc, &rc, bg);
    DeleteObject(bg);
    SetBkMode(dc, TRANSPARENT);
    for (int i = 0; i < MAX_DRAW; i++) {
        DrawObj* d = &g_draw[i];
        if (!d->used || !d->visible) continue;
        COLORREF col = RGB((int)(d->r * 255), (int)(d->g * 255), (int)(d->b * 255));
        if (d->type == D_TEXT) {
            HFONT f = CreateFontA((int)d->size, 0, 0, 0, FW_BOLD, 0, 0, 0, DEFAULT_CHARSET,
                                  OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, FF_SWISS, "Consolas");
            SelectObject(dc, f);
            int x = (int)d->x1, y = (int)d->y1;
            if (d->center) {
                SIZE sz; GetTextExtentPoint32A(dc, d->text, (int)strlen(d->text), &sz);
                x -= sz.cx / 2;
            }
            if (d->outline) {
                SetTextColor(dc, RGB(0, 0, 0));
                TextOutA(dc, x - 1, y, d->text, (int)strlen(d->text));
                TextOutA(dc, x + 1, y, d->text, (int)strlen(d->text));
                TextOutA(dc, x, y - 1, d->text, (int)strlen(d->text));
                TextOutA(dc, x, y + 1, d->text, (int)strlen(d->text));
            }
            SetTextColor(dc, col);
            TextOutA(dc, x, y, d->text, (int)strlen(d->text));
            DeleteObject(f);
        } else if (d->type == D_SQUARE) {
            RECT r2 = { (LONG)d->x1, (LONG)d->y1, (LONG)(d->x1 + d->x2), (LONG)(d->y1 + d->y2) };
            if (d->filled) {
                HBRUSH b2 = CreateSolidBrush(col);
                FillRect(dc, &r2, b2);
                DeleteObject(b2);
            } else {
                HPEN p = CreatePen(PS_SOLID, (int)d->thickness, col);
                HGDIOBJ old = SelectObject(dc, p);
                HGDIOBJ oldb = SelectObject(dc, GetStockObject(HOLLOW_BRUSH));
                Rectangle(dc, r2.left, r2.top, r2.right, r2.bottom);
                SelectObject(dc, old); SelectObject(dc, oldb);
                DeleteObject(p);
            }
        } else if (d->type == D_LINE) {
            HPEN p = CreatePen(PS_SOLID, (int)d->thickness, col);
            HGDIOBJ old = SelectObject(dc, p);
            MoveToEx(dc, (int)d->x1, (int)d->y1, NULL);
            LineTo(dc, (int)d->x2, (int)d->y2);
            SelectObject(dc, old);
            DeleteObject(p);
        }
    }
    // HUD in-game no padrao NULL
    hud_paint(dc, 12, 12);
    ReleaseDC(g_esp, dc);
}
static BOOL CALLBACK enum_wnd(HWND w, LPARAM l) {
    DWORD pid = 0;
    GetWindowThreadProcessId(w, &pid);
    if (pid == (DWORD)l && IsWindowVisible(w)) {
        RECT rc; GetWindowRect(w, &rc);
        if (rc.right - rc.left > 200 && rc.bottom - rc.top > 200) { g_rbxwnd = w; return FALSE; }
    }
    return TRUE;
}
static void esp_track(void) {
    static DWORD lastfind = 0;
    if (!g_rbxwnd || GetTickCount() - lastfind > 2000) {
        g_rbxwnd = NULL;
        EnumWindows(enum_wnd, (LPARAM)g_pid);
        lastfind = GetTickCount();
    }
    if (!g_esp) return;
    if (!g_rbxwnd || IsIconic(g_rbxwnd)) { ShowWindow(g_esp, SW_HIDE); return; }
    RECT rc; GetClientRect(g_rbxwnd, &rc);
    POINT tl = {0, 0}; ClientToScreen(g_rbxwnd, &tl);
    int w = rc.right - rc.left, h = rc.bottom - rc.top;
    SetWindowPos(g_esp, HWND_TOPMOST, tl.x, tl.y, w, h, SWP_NOACTIVATE | SWP_SHOWWINDOW | SWP_NOREDRAW);
}
static void esp_init(HINSTANCE hi) {
    WNDCLASSA wc = {0};
    wc.lpfnWndProc = WndProc; wc.hInstance = hi; wc.lpszClassName = "hvrbxesp";
    RegisterClassA(&wc);
    g_esp = CreateWindowExA(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        "hvrbxesp", "hvrbxesp", WS_POPUP, 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN), NULL, NULL, hi, NULL);
    SetLayeredWindowAttributes(g_esp, RGB(1, 1, 1), 0, LWA_COLORKEY);
    ShowWindow(g_esp, SW_SHOW);
}
static void drawing_api(lua_State* S) {
    luaL_newmetatable(S, "RBX.Color3");
    lua_pushcfunction(S, color3_index); lua_setfield(S, -2, "__index");
    lua_pop(S, 1);
    lua_newtable(S);
    lua_pushcfunction(S, color3_new); lua_setfield(S, -2, "new");
    lua_pushcfunction(S, color3_fromrgb); lua_setfield(S, -2, "fromRGB");
    lua_setglobal(S, "Color3");
    luaL_newmetatable(S, "RBX.Vector2");
    lua_pushcfunction(S, v2_index); lua_setfield(S, -2, "__index");
    lua_pop(S, 1);
    lua_newtable(S);
    lua_pushcfunction(S, v2_new); lua_setfield(S, -2, "new");
    lua_setglobal(S, "Vector2");
    luaL_newmetatable(S, "RBX.Drawing");
    lua_pushcfunction(S, draw_index); lua_setfield(S, -2, "__index");
    lua_pushcfunction(S, draw_newindex); lua_setfield(S, -2, "__newindex");
    lua_pop(S, 1);
    lua_newtable(S);
    lua_pushcfunction(S, drawing_new); lua_setfield(S, -2, "new");
    lua_setglobal(S, "Drawing");
    // Remove como metodo
    lua_pushcfunction(S, draw_remove); lua_setfield(S, LUA_REGISTRYINDEX, "RBX.DrawingRemove");
    memset(g_draw, 0, sizeof(g_draw));
}

static int l_facepart(lua_State* S) {
    RInst* r = toinst(S, 1);
    float tx = (float)luaL_checknumber(S, 2), ty = (float)luaL_checknumber(S, 3), tz = (float)luaL_checknumber(S, 4);
    uint64_t prim = r64(r->va + OFF_PART_PRIM);
    if (!is_ptr(prim)) { lua_pushboolean(S, 0); return 1; }
    float pos[3]; if (!mo_read(prim + OFF_PRIM_POS, pos, 12)) { lua_pushboolean(S, 0); return 1; }
    float lx = tx - pos[0], ly = ty - pos[1], lz = tz - pos[2];
    float m = sqrtf(lx*lx + ly*ly + lz*lz);
    if (m < 0.001f) { lua_pushboolean(S, 0); return 1; }
    lx /= m; ly /= m; lz /= m;
    // base ortonormal: look = (lx,ly,lz); up aproximado (0,1,0)
    float rx = lz, ry = 0, rz = -lx; // right = look x (0,1,0)?? cross(up,look)
    float rm = sqrtf(rx*rx + rz*rz);
    if (rm < 0.001f) { rx = 1; rz = 0; rm = 1; }
    rx /= rm; rz /= rm;
    float ux = ry * lz - rz * ly, uy = rz * lx - rx * lz, uz = rx * ly - ry * lx;
    float rot[9] = { rx, ux, -lx, ry, uy, -ly, rz, uz, -lz };
    mo_write(prim + 0xb0, rot, sizeof(rot));
    lua_pushboolean(S, 1);
    return 1;
}

static void executor_api(lua_State* S) {
    // Vector3
    luaL_newmetatable(S, "RBX.Vector3");
    lua_pushcfunction(S, v3_index); lua_setfield(S, -2, "__index");
    lua_pushcfunction(S, v3_tostring); lua_setfield(S, -2, "__tostring");
    lua_pushcfunction(S, v3_add); lua_setfield(S, -2, "__add");
    lua_pushcfunction(S, v3_sub); lua_setfield(S, -2, "__sub");
    lua_pushcfunction(S, v3_mul); lua_setfield(S, -2, "__mul");
    lua_pop(S, 1);
    lua_newtable(S);
    lua_pushcfunction(S, v3_new); lua_setfield(S, -2, "new");
    lua_setglobal(S, "Vector3");
    // Instance
    luaL_newmetatable(S, "RBX.Instance");
    lua_pushcfunction(S, inst_index); lua_setfield(S, -2, "__index");
    lua_pushcfunction(S, inst_newindex); lua_setfield(S, -2, "__newindex");
    lua_pushcfunction(S, inst_tostring); lua_setfield(S, -2, "__tostring");
    lua_pushstring(S, "Instance"); lua_setfield(S, -2, "__type");
    lua_pop(S, 1);
    // game
    lua_newtable(S);
    lua_newtable(S);
    lua_pushcfunction(S, game_index); lua_setfield(S, -2, "__index");
    lua_setmetatable(S, -2);
    lua_setglobal(S, "game");
    // workspace global
    uint64_t dm = g_dm();
    pushinst(S, is_ptr(dm) ? r64(dm + OFF_DM_WORKSPACE) : 0);
    lua_setglobal(S, "workspace");
    // Instance.new: existe como porta de falha explicita (nao como fake)
    lua_newtable(S);
    lua_pushcfunction(S, l_instance_new); lua_setfield(S, -2, "new");
    lua_setglobal(S, "Instance");
    // funcs — wait PRECISA ceder (task.wait); l_wait (Sleep) fica so como fallback
    lua_getglobal(S, "task");
    if (lua_istable(S, -1)) {
        lua_getfield(S, -1, "wait");
        if (lua_isfunction(S, -1)) { lua_setglobal(S, "wait"); lua_pop(S, 1); }
        else { lua_pop(S, 2); lua_pushcfunction(S, l_wait); lua_setglobal(S, "wait"); }
    } else { lua_pop(S, 1); lua_pushcfunction(S, l_wait); lua_setglobal(S, "wait"); }
    lua_pushcfunction(S, l_tick); lua_setglobal(S, "tick");
    // task: o modulo rbx_task registra spawn/delay/defer/wait/cancel. NAO sobrescrever aqui
    // (era o defeito: a UI criava task = {wait} e matava spawn/delay/defer).
    drawing_api(S);
    ensure_execwrap(S);
}

// ---------- exec assincrono (script roda em worker thread; UI nao congela) ----------
static int   g_hasTick = 0;
static CRITICAL_SECTION g_luaLock;
static volatile char* g_execCode = NULL;
static volatile int g_execReq = 0;
static char* maybe_bundle(const char* code);

static DWORD WINAPI exec_worker(LPVOID p) {
    for (;;) {
        while (!g_execReq) Sleep(50);
        g_execReq = 0;
        char* code = (char*)g_execCode;
        g_execCode = NULL;
        if (!code) continue;
        EnterCriticalSection(&g_luaLock);
        // compat primeiro
        HANDLE cf = CreateFileA("C:\\hv\\rbx-scripts\\compat.lua", GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
        logline(cf != INVALID_HANDLE_VALUE ? "[compat] arquivo ok" : "[compat] arquivo FALHOU");
        if (cf != INVALID_HANDLE_VALUE) {
            DWORD csz = GetFileSize(cf, NULL);
            if (csz > 0 && csz < 100000) {
                static char cbuf[100001];
                DWORD cr = 0; ReadFile(cf, cbuf, csz, &cr, NULL); cbuf[cr] = 0;
                int rc = luaL_dostring(L, cbuf);
                char m2[32]; _snprintf(m2, sizeof(m2), "[compat] rc=%d", rc); logline(m2);
                if (rc) { const char* e2 = lua_tostring(L, -1); logline("[compat erro]"); logline(e2 ? e2 : "?"); lua_pop(L, 1); }
            } else logline("[compat] tamanho ruim");
            CloseHandle(cf);
        }
        // autoload: scripts em rbx-scripts\autoload\*.lua rodam ANTES do script do usuario
        {
            char pattern[MAX_PATH];
            _snprintf_s(pattern, sizeof(pattern), _TRUNCATE, "%s\\autoload\\*.lua", RBX_SCRIPTS_ROOT);
            WIN32_FIND_DATAA fd;
            HANDLE ah = FindFirstFileA(pattern, &fd);
            if (ah != INVALID_HANDLE_VALUE) {
                do {
                    if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
                    char ap[MAX_PATH];
                    _snprintf_s(ap, sizeof(ap), _TRUNCATE, "%s\\autoload\\%s", RBX_SCRIPTS_ROOT, fd.cFileName);
                    HANDLE af = CreateFileA(ap, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
                    if (af == INVALID_HANDLE_VALUE) continue;
                    DWORD asz = GetFileSize(af, NULL);
                    char* abuf = (char*)malloc(asz + 1);
                    DWORD ard = 0;
                    ReadFile(af, abuf, asz, &ard, NULL);
                    abuf[ard] = 0;
                    CloseHandle(af);
                    if (luaL_dostring(L, abuf)) {
                        const char* ae = lua_tostring(L, -1);
                        logline("[auto erro]"); logline(ae ? ae : "?");
                        lua_pop(L, 1);
                    } else {
                        char am[96];
                        _snprintf_s(am, sizeof(am), _TRUNCATE, "[auto] %s ok", fd.cFileName);
                        logline(am);
                    }
                    free(abuf);
                } while (FindNextFileA(ah, &fd));
                FindClose(ah);
            }
        }

        char* bundled = maybe_bundle(code);
        const char* toexec = bundled ? bundled : code;
        // compila; se ok, roda DENTRO de uma thread do scheduler (task.spawn) —
        // sem isso wait()/task.wait() bloqueiam o worker e o tick da UI nunca roda.
        if (luaL_loadstring(L, toexec) != 0) {
            const char* e = lua_tostring(L, -1);
            logline("[erro]"); logline(e ? e : "?");
            lua_pop(L, 1);
        } else {
            // envolve em pcall para que erro assincrono chegue no log do painel
            lua_getglobal(L, "__HV2_WRAP");
            if (lua_isfunction(L, -1)) {
                lua_pushvalue(L, -2);            // funcao compilada
                if (lua_pcall(L, 1, 1, 0) == 0) { lua_remove(L, -2); }  // troca fn -> wrapped
                else { lua_pop(L, 2); logline("[erro wrap]"); }
            } else lua_pop(L, 1);

            lua_getglobal(L, "task");
            int spawned = 0;
            if (lua_istable(L, -1)) {
                lua_getfield(L, -1, "spawn");
                if (lua_isfunction(L, -1)) {
                    lua_pushvalue(L, -3);        // wrapped
                    if (lua_pcall(L, 1, 0, 0) == 0) spawned = 1;
                    else { const char* e = lua_tostring(L, -1); logline("[erro spawn]"); logline(e ? e : "?"); lua_pop(L, 1); }
                } else lua_pop(L, 1);
            }
            lua_pop(L, 1);                       // task table
            if (spawned) {
                lua_settop(L, 0);
                logline("[exec] ok (scheduler)");
            } else if (lua_gettop(L) >= 1) {      // fallback sincrono
                if (lua_pcall(L, 1, 0, 0)) {
                    const char* e = lua_tostring(L, -1);
                    logline("[erro]"); logline(e ? e : "?");
                    lua_pop(L, 1);
                } else logline("[exec] ok");
            }
            lua_getglobal(L, "ontick");
            g_hasTick = lua_isfunction(L, -1);
            lua_pop(L, 1);
        }
        free(bundled);
        free(code);
        g_logdirty = 1;
        LeaveCriticalSection(&g_luaLock);
    }
    return 0;
}


// ---------- compilador: bundle de require("./x") via rbxcc ----------
// Só dispara quando o script realmente usa require de caminho; caso contrario
// o custo do subprocesso nao existe.
static char* maybe_bundle(const char* code) {
    if (!strstr(code, "require(\"./") && !strstr(code, "require('./") &&
        !strstr(code, "require(\"../") && !strstr(code, "require('../")) return NULL;

    // roda DENTRO da pasta de scripts: require("./x") e' resolvido relativo ao arquivo
        char in[MAX_PATH], out[MAX_PATH];
        _snprintf(in, sizeof(in), "%s\\_ui_exec.luau", RBX_SCRIPTS_ROOT);
        _snprintf(out, sizeof(out), "%s\\_ui_exec.bundle.lua", RBX_SCRIPTS_ROOT);

        CreateDirectoryA(RBX_SCRIPTS_ROOT, NULL);
        HANDLE f = CreateFileA(in, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) return NULL;
    DWORD wr = 0;
    WriteFile(f, code, (DWORD)strlen(code), &wr, NULL);
    CloseHandle(f);

    char rbxcc[MAX_PATH];
    _snprintf(rbxcc, sizeof(rbxcc), "C:\\hv\\rbxcc.exe bundle \"%s\" \"%s\"", in, out);
    STARTUPINFOA si; PROCESS_INFORMATION pi;
    memset(&si, 0, sizeof(si)); si.cb = sizeof(si);
    memset(&pi, 0, sizeof(pi));
    if (!CreateProcessA(NULL, rbxcc, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) {
        logline("[build] rbxcc nao iniciou");
        return NULL;
    }
    WaitForSingleObject(pi.hProcess, 15000);
    DWORD rc = 1;
    GetExitCodeProcess(pi.hProcess, &rc);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    if (rc != 0) { logline("[build] bundle falhou (rbxcc rc!=0)"); return NULL; }

    HANDLE g = CreateFileA(out, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (g == INVALID_HANDLE_VALUE) return NULL;
    DWORD sz = GetFileSize(g, NULL);
    char* buf = (char*)malloc(sz + 1);
    if (!buf) { CloseHandle(g); return NULL; }
    DWORD rd = 0;
    ReadFile(g, buf, sz, &rd, NULL);
    CloseHandle(g);
    buf[rd] = 0;
    char msg[96];
    _snprintf(msg, sizeof(msg), "[build] bundle ok (%lu bytes)", (unsigned long)rd);
    logline(msg);
    return buf;
}

// ---------- estado mod ----------
static int   g_lockOn = 1;
static float g_wsTarget = 55.0f;
static float g_jpTargets[] = {40.0f, 60.0f, 80.0f, 120.0f};
static int   g_jpIdx = 0;
static int   g_jpOn = 0;

// ---------- painel (globais exigidos por ui_pipe.inc e ui_panel.inc) ----------
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "wininet.lib")
static HWND g_panel = NULL;
static HWND g_edit = NULL, g_out = NULL, g_list = NULL, g_url = NULL, g_lib = NULL;
static HWND g_btnRunLib = NULL, g_btnFetch = NULL, g_btnAuto = NULL;
static HWND g_btnExec = NULL, g_btnClear = NULL, g_btnLoad = NULL, g_btnSave = NULL;
static HWND g_btnRun = NULL, g_btnRefresh = NULL, g_btnRunUrl = NULL;
static int  g_panelOpen = 0;
static int  g_tab = 0;      // 0 = EXECUTOR, 1 = SCRIPTS, 2 = INFO

// painel: funcoes definidas em ui_panel.inc, usadas antes por ui_pipe.inc
static void panel_layout(void);

// canal de controle (MCP/agente): definido em ui_pipe.inc
#include "ui_pipe.inc"
#include "ui_panel.inc"

int WINAPI WinMain(HINSTANCE hi, HINSTANCE hp, LPSTR cl, int cs) {
    // 1. canal: sem HV mapeado nao ha o que fazer, e' falha explicita com instrucao
    if (!mo_open()) {
        MessageBoxA(NULL,
            "Canal Null indisponivel (driver nao mapeado).\n\n"
            "Rode como admin:  C:\\hvstack_v2\\hv-up.bat\n"
            "Depois abra o executor de novo.",
            "HV-2 M/O " RBX_VERSION, MB_OK | MB_ICONERROR);
        return 1;
    }

    // 2. cliente: se o Roblox ainda nao esta aberto, espera (ate 10 min) em vez de sair mudo
    g_pid = find_rbx_pid();
    if (!g_pid) {
        MessageBoxA(NULL,
            "RobloxPlayerBeta.exe nao encontrado.\n\n"
            "Abra o Roblox e entre num jogo; o executor anexa sozinho quando o cliente aparecer.",
            "HV-2 M/O " RBX_VERSION, MB_OK | MB_ICONINFORMATION);
        for (int i = 0; i < 600 && !g_pid; i++) { g_pid = find_rbx_pid(); if (!g_pid) Sleep(1000); }
        if (!g_pid) {
            MessageBoxA(NULL, "Roblox nao apareceu em 10 min. Abra o jogo e execute o executor de novo.",
                        "HV-2 M/O " RBX_VERSION, MB_OK | MB_ICONERROR);
            return 1;
        }
    }

    // 3. attach no processo: canal HV (driver) e, se indisponivel, canal user-mode (sem driver)
    { MO_CHEAT_ATTACH_REQUEST req; MO_CHEAT_ATTACH_RESPONSE res; DWORD ret = 0;
      memset(&req,0,sizeof(req)); memset(&res,0,sizeof(res));
      req.Magic = MO_REQUEST_MAGIC; req.ProcessId = g_pid;
      if (!DeviceIoControl(g_h, MO_IOCTL_CHEAT_ATTACH, &req, sizeof(req), &res, sizeof(res), &ret, NULL) || res.Status) {
          // fallback user-mode: OpenProcess + PEB. Usavel quando o cliente NAO esta protegido.
          if (g_h != INVALID_HANDLE_VALUE) { CloseHandle(g_h); g_h = INVALID_HANDLE_VALUE; }
          HANDLE ph = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ | PROCESS_VM_WRITE | PROCESS_VM_OPERATION, FALSE, g_pid);
          if (!ph) {
              char m[256];
              _snprintf(m, sizeof(m), "attach HV falhou (status=%lu) e OpenProcess falhou (err=%lu, pid=%u).\n\nSem driver o cliente precisa estar sem protecao (Hyperion).", res.Status, GetLastError(), g_pid);
              MessageBoxA(NULL, m, "HV-2 M/O " RBX_VERSION, MB_OK | MB_ICONERROR);
              return 1;
          }
          struct { void* R1; void* Peb; void* R2[2]; unsigned __int64 U; void* R3; } pbi;
          memset(&pbi, 0, sizeof(pbi));
          ULONG rl = 0;
          typedef LONG (NTAPI *NtQIP_t)(HANDLE, ULONG, void*, ULONG, PULONG);
          NtQIP_t q = (NtQIP_t)GetProcAddress(GetModuleHandleA("ntdll.dll"), "NtQueryInformationProcess");
          uint64_t img = 0; SIZE_T got = 0;
          if (!q || q(ph, 0, &pbi, sizeof(pbi), &rl) < 0 || !pbi.Peb ||
              !ReadProcessMemory(ph, (LPCVOID)((uint64_t)pbi.Peb + 0x10), &img, 8, &got) || got != 8 || !img) {
              char m[256];
              _snprintf(m, sizeof(m), "attach user-mode falhou: PEB.ImageBaseAddress ilegivel (pid=%u).", g_pid);
              MessageBoxA(NULL, m, "HV-2 M/O " RBX_VERSION, MB_OK | MB_ICONERROR);
              return 1;
          }
          g_h = ph; g_base = img; g_um = 1;
          rbx::chan_open(rbx::CHAN_UM, g_pid);   // sincroniza o canal do CORE com o do painel
          _snprintf(g_chan_msg, sizeof(g_chan_msg), "[chan] user-mode ativo (sem driver): pid=%u base=0x%llX", g_pid, (unsigned long long)g_base);
      } else {
          g_base = res.BaseAddress;
          rbx::chan_open(rbx::CHAN_HV, g_pid);   // idem: modulos do core passam a ler o cliente
      } }
    { const char* sl = getenv("HV2_SCHED_LOG"); g_schedLog = sl && sl[0] == '1'; }
    rbx::set_log(ui_log_sink);
    if (g_chan_msg[0]) rbx::log("%s", g_chan_msg);
    lua_setup();
    InitializeCriticalSection(&g_luaLock);
    CreateThread(NULL, 0, exec_worker, NULL, 0, NULL);
    ctl_pipe_start();   // canal de controle do agente (named pipe hv2-ctl)
    esp_init(hi);
    MSG msg; DWORD last = 0;
    panel_toggle(hi); // abre por padrao
    for (;;) {
        while (PeekMessageA(&msg, NULL, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) goto out;
            TranslateMessage(&msg);
            DispatchMessageA(&msg);
        }
        DWORD now = GetTickCount();
        if (now - last >= 50) {
            last = now;
            if (GetAsyncKeyState(VK_F9) & 1) break;
            if (GetAsyncKeyState(VK_F3) & 1) { g_espEnabled = !g_espEnabled; if (g_esp) ShowWindow(g_esp, g_espEnabled ? SW_SHOW : SW_HIDE); }
            if ((GetAsyncKeyState(VK_INSERT) & 1) || (GetAsyncKeyState(VK_F4) & 1) || (GetAsyncKeyState(VK_HOME) & 1)) panel_toggle(hi);
            if (GetAsyncKeyState(VK_F6) & 1) g_lockOn = !g_lockOn;
            if (GetAsyncKeyState(VK_F7) & 1) g_wsTarget += (GetAsyncKeyState(VK_SHIFT) & 0x8000) ? 1.0f : 5.0f;
            if (GetAsyncKeyState(VK_F5) & 1) g_wsTarget -= (GetAsyncKeyState(VK_SHIFT) & 0x8000) ? 1.0f : 5.0f;
            if (g_wsTarget < 0) g_wsTarget = 0;
            if (GetAsyncKeyState(VK_F8) & 1) { g_jpIdx = (g_jpIdx + 1) % 4; g_jpOn = g_jpIdx != 0; }

            uint64_t dm = datamodel();
            uint64_t players = is_ptr(dm) ? find_child(dm, "Players") : 0;
            uint64_t lp = is_ptr(players) ? r64(players + OFF_PLAYERS_LOCAL) : 0;
            uint64_t chr = is_ptr(lp) ? r64(lp + OFF_PLAYER_CHAR) : 0;
            uint64_t hum = is_ptr(chr) ? find_child(chr, "Humanoid") : 0;
            uint64_t hrp = is_ptr(chr) ? find_child(chr, "HumanoidRootPart") : 0;
            float ws = -1, jp = -1, hp = -1, px = 0, py = 0, pz = 0;
            int pcount = 0;
            if (is_ptr(hum)) {
                ws = rf(hum + OFF_HUM_WALKSPEED);
                jp = rf(hum + OFF_HUM_JUMPPOWER);
                hp = rf(hum + OFF_HUM_HEALTH);
                float tws = g_wsTarget, tjp = g_jpTargets[g_jpIdx];
                if (g_lockOn && ws != tws) {
                    mo_write(hum + OFF_HUM_WALKSPEED, &tws, 4);
                    mo_write(hum + OFF_HUM_WSCHECK, &tws, 4);
                }
                if (g_jpOn && jp != tjp) mo_write(hum + OFF_HUM_JUMPPOWER, &tjp, 4);
                ws = rf(hum + OFF_HUM_WALKSPEED);
                jp = rf(hum + OFF_HUM_JUMPPOWER);
            }
            if (is_ptr(hrp)) {
                uint64_t prim = r64(hrp + OFF_PART_PRIM);
                if (is_ptr(prim)) { mo_read(prim + OFF_PRIM_POS, &px, 4); mo_read(prim + OFF_PRIM_POS + 4, &py, 4); mo_read(prim + OFF_PRIM_POS + 8, &pz, 4); }
            }
            if (is_ptr(players)) {
                uint64_t arr = r64(players + OFF_INST_CHILDREN);
                uint64_t s = is_ptr(arr) ? r64(arr) : 0, e = is_ptr(arr) ? r64(arr + 8) : 0;
                if (is_ptr(s) && is_ptr(e) && e > s) pcount = (int)((e - s) / 8);
            }
            int locked = g_lockOn && ws == g_wsTarget;
            g_c1 = locked ? RGB(80, 255, 120) : (g_lockOn ? RGB(255, 200, 60) : RGB(255, 80, 80));
            _snprintf(g_l1, sizeof(g_l1), "WS %.1f >> %.1f %s", ws, g_wsTarget,
                      g_lockOn ? (locked ? "[LOCK]" : "[...]") : "[OFF]");
            g_c2 = g_jpOn ? RGB(80, 255, 120) : RGB(160, 160, 160);
            _snprintf(g_l2, sizeof(g_l2), "JP %.1f >> %.0f %s  HP %.0f", jp, g_jpTargets[g_jpIdx], g_jpOn ? "[LOCK]" : "[off]", hp);
            _snprintf(g_l3, sizeof(g_l3), "players %d  pos %.0f %.0f %.0f", pcount, px, py, pz);
            esp_render();
            // um unico estado Lua: compatPump, scheduler e ontick sob o mesmo lock
            EnterCriticalSection(&g_luaLock);
            lua_getglobal(L, "__compatPump");
            if (lua_isfunction(L, -1)) { lua_pushnumber(L, 0.05); if (lua_pcall(L, 1, 0, 0)) { const char* pe = lua_tostring(L, -1); logline("[erro pump]"); logline(pe ? pe : "?"); lua_pop(L, 1); } }
            else lua_pop(L, 1);

            // scheduler (task.spawn/delay/defer/wait) no tick da UI
            rbx::task_step((double)GetTickCount64() / 1000.0);
            if (g_schedLog) {
                char m[80];
                _snprintf_s(m, sizeof(m), _TRUNCATE, "[sched] pend=%d", rbx::task_pending());
                logline(m);
            }

            if (g_hasTick) {
                static DWORD t0 = 0;
                DWORD dt = t0 ? now - t0 : 50; t0 = now;
                lua_getglobal(L, "ontick");
                lua_pushnumber(L, (double)dt / 1000.0);
                if (lua_pcall(L, 1, 0, 0)) {
                    const char* e = lua_tostring(L, -1);
                    logline("[erro ontick]"); logline(e ? e : "?");
                    lua_pop(L, 1);
                    g_hasTick = 0;
                }
            }
            LeaveCriticalSection(&g_luaLock);
            if (g_logdirty && g_out) {
                // log e' UTF-8; o controle e' Unicode
                { static wchar_t wlog[16384];
                  MultiByteToWideChar(CP_UTF8, 0, g_logbuf, -1, wlog, 16384);
                  SetWindowTextW(g_out, wlog); }
                SendMessageA(g_out, EM_SETSEL, (WPARAM)-1, (LPARAM)-1);
                                { int n = GetWindowTextLengthW(g_out);
                                  SendMessageW(g_out, EM_SETSEL, (WPARAM)n, (LPARAM)n);
                                  SendMessageW(g_out, EM_SCROLLCARET, 0, 0); }
                g_logdirty = 0;
            }
            if (g_panel) panel_refresh();   // footer ao vivo + aba INFO
        }
        Sleep(10);
    }
out:
    if (g_esp) DestroyWindow(g_esp);
    if (g_panel) DestroyWindow(g_panel);
    return 0;
}
