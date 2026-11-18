// rbx_wavedbg.cpp — Wave Debugger do hv-1 v1.6: breakpoint por node, pausa e inspecao de estado.
//
// Como a pausa funciona de verdade (sem fingir um debugger de processo): o Core Runtime gerado pelo
// composer chama `hv1.wavedbg.hit(kind, estado)` ANTES de executar cada primitiva. Se houver
// breakpoint armado para aquele kind, o runtime NAO executa o node e devolve o controle com o estado
// congelado. O driver (script, painel ou Ace) inspeciona `hv1.wavedbg.state()` e chama
// `hv1.wavedbg.resume()` para continuar.
//
// Semantica declarada: o breakpoint e' ONE-SHOT (arma -> para uma vez -> desarma). `rearm()` arma de
// novo. Isso evita o loop infinito de parar no mesmo node a cada tick, que e' o que um breakpoint
// "para sempre" faria num laco cooperativo sem stepping real.
#include "rbx_core.h"

#include <stdio.h>
#include <string.h>

#include "lua.h"
#include "lualib.h"

namespace rbx {

#define WDBG_MAX_BP 16
#define WDBG_STATE_CAP 512

struct WBreak {
    char kind[24];
    int  armed;
    int  hits;
};

static WBreak g_bp[WDBG_MAX_BP];
static int    g_bp_n = 0;

static int  g_paused = 0;
static char g_paused_kind[24] = {0};
static char g_state[WDBG_STATE_CAP] = {0};
static int  g_log_lines = 0;

void wavedbg_break_set(const char* kind) {
    if (!kind || !kind[0]) return;
    for (int i = 0; i < g_bp_n; i++)
        if (!strcmp(g_bp[i].kind, kind)) { g_bp[i].armed = 1; return; }
    if (g_bp_n >= WDBG_MAX_BP) return;
    strncpy_s(g_bp[g_bp_n].kind, sizeof(g_bp[g_bp_n].kind), kind, _TRUNCATE);
    g_bp[g_bp_n].armed = 1;
    g_bp[g_bp_n].hits = 0;
    g_bp_n++;
}

int wavedbg_break_clear(const char* kind) {
    if (!kind || !kind[0]) { g_bp_n = 0; return 0; }
    for (int i = 0; i < g_bp_n; i++)
        if (!strcmp(g_bp[i].kind, kind)) { g_bp[i].armed = 0; return 1; }
    return 0;
}

int wavedbg_break_rearm(const char* kind) {
    for (int i = 0; i < g_bp_n; i++)
        if (!kind || !strcmp(g_bp[i].kind, kind)) { g_bp[i].armed = 1; }
    return g_bp_n;
}

int wavedbg_break_count() { return g_bp_n; }

int wavedbg_paused() { return g_paused; }
const char* wavedbg_paused_kind() { return g_paused_kind; }
const char* wavedbg_state() { return g_state; }

// chamado pelo Core Runtime ANTES do node: 1 = pause aqui (nao execute)
int wavedbg_hit(const char* kind, const char* state) {
    if (!kind) return 0;
    for (int i = 0; i < g_bp_n; i++) {
        if (_stricmp(g_bp[i].kind, kind) != 0) continue;
        if (!g_bp[i].armed) return 0;
        g_bp[i].armed = 0;                   // one-shot: desarma ao parar
        g_bp[i].hits++;
        g_paused = 1;
        strncpy_s(g_paused_kind, sizeof(g_paused_kind), kind, _TRUNCATE);
        strncpy_s(g_state, sizeof(g_state), state ? state : "{}", _TRUNCATE);
        log("DEBUGGER: paused at node '%s', state=%s", kind, g_state);
        g_log_lines++;
        return 1;
    }
    return 0;
}

int wavedbg_resume() {
    if (!g_paused) return 0;
    log("DEBUGGER: resumed from node '%s'", g_paused_kind);
    g_paused = 0;
    g_paused_kind[0] = 0;
    return 1;
}

void wavedbg_reset() {
    g_bp_n = 0; g_paused = 0; g_paused_kind[0] = 0; g_state[0] = 0; g_log_lines = 0;
}

// ---------------- API Luau ----------------
static int l_wb_breakpoint(lua_State* L) {
    const char* k = luaL_checkstring(L, 1);
    wavedbg_break_set(k);
    lua_pushinteger(L, wavedbg_break_count());
    return 1;
}
static int l_wb_clear(lua_State* L) {
    const char* k = luaL_optstring(L, 1, NULL);
    lua_pushinteger(L, wavedbg_break_clear(k));
    return 1;
}
static int l_wb_rearm(lua_State* L) {
    const char* k = luaL_optstring(L, 1, NULL);
    lua_pushinteger(L, wavedbg_break_rearm(k));
    return 1;
}
static int l_wb_hit(lua_State* L) {
    const char* k = luaL_checkstring(L, 1);
    const char* st = luaL_optstring(L, 2, "{}");
    lua_pushboolean(L, wavedbg_hit(k, st));
    return 1;
}
static int l_wb_paused(lua_State* L) { lua_pushboolean(L, wavedbg_paused()); return 1; }
static int l_wb_resume(lua_State* L) { lua_pushboolean(L, wavedbg_resume()); return 1; }
static int l_wb_state(lua_State* L) { lua_pushstring(L, wavedbg_state()); return 1; }
static int l_wb_paused_kind(lua_State* L) { lua_pushstring(L, wavedbg_paused_kind()); return 1; }
static int l_wb_reset(lua_State* L) { wavedbg_reset(); lua_pushboolean(L, 1); return 1; }

void register_wavedbg(lua_State* L) {
    lua_getglobal(L, "hv1");
    if (!lua_istable(L, -1)) { lua_pop(L, 1); lua_newtable(L); lua_pushvalue(L, -1); lua_setglobal(L, "hv1"); }
    lua_newtable(L);
    RBX_REG(L, "breakpoint",  l_wb_breakpoint);
    RBX_REG(L, "clear",       l_wb_clear);
    RBX_REG(L, "rearm",       l_wb_rearm);
    RBX_REG(L, "hit",         l_wb_hit);
    RBX_REG(L, "paused",      l_wb_paused);
    RBX_REG(L, "paused_kind", l_wb_paused_kind);
    RBX_REG(L, "state",       l_wb_state);
    RBX_REG(L, "resume",      l_wb_resume);
    RBX_REG(L, "reset",       l_wb_reset);
    lua_setfield(L, -2, "wavedbg");
    lua_pop(L, 1);
}

} // namespace rbx