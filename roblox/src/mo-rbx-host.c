// mo-rbx-host.c — host de scripts Lua estilo executor (Wave-lite) via hv-1. Vertente 012/R4.
// Roda scripts .lua de C:\hv\rbx-scripts\ com API UNC-ish agindo no Roblox via canal físico.
// Scripts definem opcionalmente ontick(dt) chamado a cada 50ms.
// Uso: mo-rbx-host.exe [script.lua ...]  (sem args: roda C:\hv\rbx-scripts\main.lua)
#include <windows.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <tlhelp32.h>
#include "mo_vanguard.h"
#include "lua.h"
#include "lauxlib.h"
#include "lualib.h"

#define OFF_FDM_PTR        0x8d06600
#define OFF_FDM_REALDM     0x1f8
#define OFF_DM_WORKSPACE   0x148
#define OFF_INST_NAME      0x68
#define OFF_INST_CHILDREN  0x70
#define OFF_PLAYERS_LOCAL  0x118
#define OFF_PLAYER_CHAR    0x2a0
#define OFF_PART_PRIM      0x178
#define OFF_PRIM_POS       0xd4
#define OFF_HUM_HEALTH     0x184
#define OFF_HUM_WALKSPEED  0x1c4
#define OFF_HUM_WSCHECK    0x39c
#define OFF_HUM_JUMPPOWER  0x198

static HANDLE g_h = INVALID_HANDLE_VALUE;
static uint32_t g_pid = 0;
static uint64_t g_base = 0;
static lua_State* L = NULL;

static int mo_open(void) {
    g_h = CreateFileA("\\\\.\\NUL", GENERIC_READ | GENERIC_WRITE,
                      FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    return g_h != INVALID_HANDLE_VALUE;
}
static int mo_read(uint64_t va, void* out, uint32_t size) {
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
static uint64_t find_child(uint64_t parent, const char* name) {
    uint64_t arr = r64(parent + OFF_INST_CHILDREN);
    if (!is_ptr(arr)) return 0;
    uint64_t s = r64(arr), e = r64(arr + 8);
    if (!is_ptr(s) || !is_ptr(e) || e <= s) return 0;
    uint64_t n = (e - s) / 8;
    if (n > 2000) return 0;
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
static uint64_t hrp_of(uint64_t chr) { return is_ptr(chr) ? find_child(chr, "HumanoidRootPart") : 0; }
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

// ---------------- API Lua ----------------
static int l_getlocalplayer(lua_State* S) {
    char nm[64] = {0};
    uint64_t lp = localplayer();
    if (is_ptr(lp)) rname(lp, nm, sizeof(nm));
    lua_pushstring(S, nm);
    return 1;
}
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
    uint64_t hrp = hrp_of(chr);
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
    uint64_t hum = humanoid_of(is_ptr(localplayer()) ? r64(localplayer() + OFF_PLAYER_CHAR) : 0);
    if (is_ptr(hum)) { mo_write(hum + OFF_HUM_WALKSPEED, &v, 4); mo_write(hum + OFF_HUM_WSCHECK, &v, 4); }
    lua_pushboolean(S, is_ptr(hum));
    return 1;
}
static int l_setjumppower(lua_State* S) {
    float v = (float)luaL_checknumber(S, 1);
    uint64_t hum = humanoid_of(is_ptr(localplayer()) ? r64(localplayer() + OFF_PLAYER_CHAR) : 0);
    if (is_ptr(hum)) mo_write(hum + OFF_HUM_JUMPPOWER, &v, 4);
    lua_pushboolean(S, is_ptr(hum));
    return 1;
}
static int l_getwalkspeed(lua_State* S) {
    uint64_t hum = humanoid_of(is_ptr(localplayer()) ? r64(localplayer() + OFF_PLAYER_CHAR) : 0);
    lua_pushnumber(S, is_ptr(hum) ? rf(hum + OFF_HUM_WALKSPEED) : -1);
    return 1;
}
static int l_teleport(lua_State* S) {
    float x = (float)luaL_checknumber(S, 1), y = (float)luaL_checknumber(S, 2), z = (float)luaL_checknumber(S, 3);
    uint64_t chr = is_ptr(localplayer()) ? r64(localplayer() + OFF_PLAYER_CHAR) : 0;
    uint64_t hrp = hrp_of(chr);
    uint64_t prim = is_ptr(hrp) ? r64(hrp + OFF_PART_PRIM) : 0;
    int ok = 0;
    if (is_ptr(prim)) { float p[3] = {x, y, z}; ok = mo_write(prim + OFF_PRIM_POS, p, 12); }
    lua_pushboolean(S, ok);
    return 1;
}
static int l_hvversion(lua_State* S) { lua_pushstring(S, "hv-1 rbx-host 0.1"); return 1; }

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

int main(int argc, char** argv) {
    setvbuf(stdout, NULL, _IONBF, 0);
    g_pid = find_rbx_pid();
    if (!g_pid) { fprintf(stderr, "Roblox nao achado\n"); return 1; }
    if (!mo_open()) { fprintf(stderr, "canal falhou\n"); return 1; }
    { MO_CHEAT_ATTACH_REQUEST req; MO_CHEAT_ATTACH_RESPONSE res; DWORD ret = 0;
      memset(&req,0,sizeof(req)); memset(&res,0,sizeof(res));
      req.Magic = MO_REQUEST_MAGIC; req.ProcessId = g_pid;
      if (!DeviceIoControl(g_h, MO_IOCTL_CHEAT_ATTACH, &req, sizeof(req), &res, sizeof(res), &ret, NULL) || res.Status) {
          fprintf(stderr, "attach falhou\n"); return 1; }
      g_base = res.BaseAddress; }
    fprintf(stderr, "[host] pid=%u base=0x%llX\n", g_pid, g_base);

    L = luaL_newstate();
    luaL_openlibs(L);
    lua_register(L, "getlocalplayer", l_getlocalplayer);
    lua_register(L, "getplayers", l_getplayers);
    lua_register(L, "getposition", l_getposition);
    lua_register(L, "gethealth", l_gethealth);
    lua_register(L, "setwalkspeed", l_setwalkspeed);
    lua_register(L, "setjumppower", l_setjumppower);
    lua_register(L, "getwalkspeed", l_getwalkspeed);
    lua_register(L, "teleport", l_teleport);
    lua_register(L, "hv_version", l_hvversion);

    const char* script = (argc > 1) ? argv[1] : "C:\\hv\\rbx-scripts\\main.lua";
    if (luaL_dofile(L, script)) {
        fprintf(stderr, "[host] erro no script: %s\n", lua_tostring(L, -1));
        return 1;
    }
    fprintf(stderr, "[host] %s carregado\n", script);

    // loop ontick
    lua_getglobal(L, "ontick");
    int has_tick = lua_isfunction(L, -1);
    lua_pop(L, 1);
    DWORD t0 = GetTickCount();
    while (has_tick) {
        lua_getglobal(L, "ontick");
        lua_pushnumber(L, (double)(GetTickCount() - t0) / 1000.0);
        t0 = GetTickCount();
        if (lua_pcall(L, 1, 0, 0)) {
            fprintf(stderr, "[host] erro ontick: %s\n", lua_tostring(L, -1));
            break;
        }
        Sleep(50);
    }
    return 0;
}
