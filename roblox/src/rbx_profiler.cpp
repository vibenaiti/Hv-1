// rbx_profiler.cpp — Performance Profiler do hv-1 v1.2 ("Host Hygiene").
//
// Mede o tempo de CPU gasto DENTRO de cada hook do executor, com QueryPerformanceCounter
// (GetTickCount64 tem passo de 15,6 ms: mediria zero para tudo aqui).
//
// Hooks instrumentados (todos no caminho quente do produto):
//   pcall / xpcall  — o wrapper do Script Debugger (inclui a chamada original)
//   require         — resolucao do Virtual Module System (cache de VM, disco ou rede)
//   heartbeat/tick  — o tick hook (instance_pump: sinais + relogio do HUD)
//
// Duas metricas diferentes, e a confusao entre elas e' o que faz um profiler mentir:
//   cpu_ms   = soma do tempo gasto DENTRO dos hooks desde o ultimo frame (custo do executor)
//   frame_ms = tempo de relogio entre dois frames (base do % de overhead)
// HV_CPU e' cpu_ms/frame. "1,2 ms/frame" com frame de 16,7 ms = 7,2 % — o numero isolado nao diz
// nada, entao o relatorio publica os dois.
#include "rbx_core.h"

#include <windows.h>
#include <stdio.h>
#include <string.h>

#include "lua.h"
#include "lualib.h"

namespace rbx {

// ---------------- relogio ----------------
static unsigned long long g_freq = 0;

static void ensure_freq() {
    if (!g_freq) {
        LARGE_INTEGER f;
        if (QueryPerformanceFrequency(&f) && f.QuadPart > 0) g_freq = (unsigned long long)f.QuadPart;
        else g_freq = 1;
    }
}

unsigned long long prof_now() {
    ensure_freq();
    LARGE_INTEGER c;
    QueryPerformanceCounter(&c);
    return (unsigned long long)c.QuadPart;
}

// ns a partir de duas leituras
static unsigned long long to_ns(unsigned long long d) {
    ensure_freq();
    return (unsigned long long)((double)d * 1e9 / (double)g_freq);
}

// ---------------- slots ----------------
// slots vem de rbx_core.h (PROF_SLOT_*): um enum so', sem constante duplicada entre unidades.

struct Slot {
    const char* name;
    unsigned long long calls;
    unsigned long long ns_total;
    unsigned long long ns_frame;   // acumulado no frame corrente
    unsigned long long ns_max;
    unsigned long long ns_last;
};

static Slot g_slots[PROF_SLOT_N] = {
    { "pcall",     0, 0, 0, 0, 0 },
    { "xpcall",    0, 0, 0, 0, 0 },
    { "require",   0, 0, 0, 0, 0 },
    { "heartbeat", 0, 0, 0, 0, 0 },
};

static unsigned long long g_frames = 0;
static unsigned long long g_last_frame_qpc = 0;
static double g_last_frame_ms = 0.0;
static double g_cpu_ms_frame = 0.0;
static double g_cpu_ms_max = 0.0;
static double g_overhead_pct = 0.0;

// fecha o frame: consome o acumulado e zera o contador por frame.
static void frame_close() {
    unsigned long long ns = 0;
    for (int i = 0; i < PROF_SLOT_N; i++) { ns += g_slots[i].ns_frame; g_slots[i].ns_frame = 0; }
    g_cpu_ms_frame = (double)ns / 1e6;
    if (g_cpu_ms_frame > g_cpu_ms_max) g_cpu_ms_max = g_cpu_ms_frame;
    g_overhead_pct = (g_last_frame_ms > 0.0) ? (g_cpu_ms_frame / g_last_frame_ms) * 100.0 : 0.0;
    g_frames++;
}

unsigned long long prof_ns_since(unsigned long long t0) { return to_ns(prof_now() - t0); }

// Aninhamento: pcall/require chamados dentro de outro hook contariam o mesmo tempo duas vezes.
// Só o MAIS EXTERNO registra. O teto de 8 protege contra longjmp (lua_error) que atravessa o hook
// sem passar pelo decremento — sem ele o contador ficaria preso > 0 e o profiler pararia de medir.
static int g_depth = 0;

int prof_hook_enter() {
    if (g_depth > 8) g_depth = 0;
    int outer = (g_depth == 0);
    g_depth++;
    return outer;
}

void prof_hook_leave(int outer, int slot, unsigned long long t0) {
    if (g_depth > 0) g_depth--;
    if (outer && slot >= 0) prof_add(slot, prof_ns_since(t0));
}

void prof_add(int slot, unsigned long long ns) {
    if (slot < 0 || slot >= PROF_SLOT_N) return;
    Slot* s = &g_slots[slot];
    s->calls++;
    s->ns_total += ns;
    s->ns_frame += ns;
    s->ns_last = ns;
    if (ns > s->ns_max) s->ns_max = ns;
}

int prof_slot(const char* name) {
    for (int i = 0; i < PROF_SLOT_N; i++) if (!strcmp(g_slots[i].name, name)) return i;
    return -1;
}

// marca um frame: chamado pelo HUD uma vez por frame/tick.
double prof_frame_mark() {
    unsigned long long now = prof_now();
    double fms = 0.0;
    if (g_last_frame_qpc) {
        fms = (double)to_ns(now - g_last_frame_qpc) / 1e6;
    }
    g_last_frame_qpc = now;
    g_last_frame_ms = fms;
    frame_close();
    return fms;
}

// ultima amostra de cpu por frame (usada pela telemetria ao publicar o evento)
double prof_last_cpu_ms() { return g_cpu_ms_frame; }

// ---------------- API Luau ----------------
static void push_slot(lua_State* L, const Slot* s) {
    lua_newtable(L);
    lua_pushstring(L, "calls");    lua_pushinteger(L, (lua_Integer)s->calls);            lua_settable(L, -3);
    lua_pushstring(L, "total_ms"); lua_pushnumber(L, (double)s->ns_total / 1e6);         lua_settable(L, -3);
    lua_pushstring(L, "max_ms");   lua_pushnumber(L, (double)s->ns_max / 1e6);           lua_settable(L, -3);
    lua_pushstring(L, "last_us");  lua_pushnumber(L, (double)s->ns_last / 1e3);          lua_settable(L, -3);
}

static int l_prof_report(lua_State* L) {
    lua_newtable(L);
    lua_pushstring(L, "frames");        lua_pushinteger(L, (lua_Integer)g_frames);        lua_settable(L, -3);
    lua_pushstring(L, "frame_ms");      lua_pushnumber(L, g_last_frame_ms);               lua_settable(L, -3);
    lua_pushstring(L, "cpu_ms");        lua_pushnumber(L, g_cpu_ms_frame);                lua_settable(L, -3);
    lua_pushstring(L, "cpu_ms_max");    lua_pushnumber(L, g_cpu_ms_max);                  lua_settable(L, -3);
    lua_pushstring(L, "overhead_pct");  lua_pushnumber(L, g_overhead_pct);                lua_settable(L, -3);
    lua_pushstring(L, "hooks");
    lua_newtable(L);
    for (int i = 0; i < PROF_SLOT_N; i++) {
        lua_pushstring(L, g_slots[i].name);
        push_slot(L, &g_slots[i]);
        lua_settable(L, -3);
    }
    lua_settable(L, -3);
    return 1;
}

// hud(): a string que vai para o HUD. Sem frame medido ainda, devolve n/d (nao inventa 0.0).
static int l_prof_hud(lua_State* L) {
    char b[128];
    if (g_frames == 0) _snprintf_s(b, sizeof(b), _TRUNCATE, "HV_CPU: n/d");
    else _snprintf_s(b, sizeof(b), _TRUNCATE, "HV_CPU: %.2fms/frame", g_cpu_ms_frame);
    lua_pushstring(L, b);
    return 1;
}

static int l_prof_frame(lua_State* L) {
    double fms = prof_frame_mark();
    lua_newtable(L);
    lua_pushstring(L, "frame_ms");  lua_pushnumber(L, fms);           lua_settable(L, -3);
    lua_pushstring(L, "cpu_ms");    lua_pushnumber(L, g_cpu_ms_frame); lua_settable(L, -3);
    return 1;
}

static int l_prof_reset(lua_State* L) {
    for (int i = 0; i < PROF_SLOT_N; i++) {
        g_slots[i].calls = 0; g_slots[i].ns_total = 0; g_slots[i].ns_frame = 0;
        g_slots[i].ns_max = 0; g_slots[i].ns_last = 0;
    }
    g_frames = 0; g_last_frame_qpc = 0; g_last_frame_ms = 0.0;
    g_cpu_ms_frame = 0.0; g_cpu_ms_max = 0.0; g_overhead_pct = 0.0;
    lua_pushboolean(L, 1);
    return 1;
}

// stress(n): exercita um corpo com o MESMO perfil do caminho quente n vezes e devolve o custo do
// lote. NAO escreve em slot nenhum: o tempo e' sintetico e cair no slot "pcall" faria o relatorio
// seguinte atribuir ao produto um custo que nao houve (medido no proprio gate: o total do slot
// subia so' por causa do stress).
static int l_prof_stress(lua_State* L) {
    int n = (int)luaL_optinteger(L, 1, 100);
    if (n < 1) n = 1;
    if (n > 100000) n = 100000;
    unsigned long long t0 = prof_now();
    volatile double acc = 0;
    for (int i = 0; i < n; i++) {
        // corpo sintetico com o mesmo perfil do hook (chamada + formatacao)
        char b[64];
        _snprintf_s(b, sizeof(b), _TRUNCATE, "s%d", i);
        acc += (double)(unsigned char)b[0];
    }
    unsigned long long total = to_ns(prof_now() - t0);
    (void)acc;
    lua_newtable(L);
    lua_pushstring(L, "n");        lua_pushinteger(L, n);                       lua_settable(L, -3);
    lua_pushstring(L, "total_ms"); lua_pushnumber(L, (double)total / 1e6);      lua_settable(L, -3);
    lua_pushstring(L, "per_call_us"); lua_pushnumber(L, (double)total / 1e3 / (double)n); lua_settable(L, -3);
    return 1;
}

void register_profiler(lua_State* L) {
    ensure_freq();
    lua_getglobal(L, "hv1");
    if (!lua_istable(L, -1)) { lua_pop(L, 1); lua_newtable(L); lua_pushvalue(L, -1); lua_setglobal(L, "hv1"); }
    lua_newtable(L);
    RBX_REG(L, "report", l_prof_report);
    RBX_REG(L, "hud",    l_prof_hud);
    RBX_REG(L, "frame",  l_prof_frame);
    RBX_REG(L, "reset",  l_prof_reset);
    RBX_REG(L, "stress", l_prof_stress);
    lua_setfield(L, -2, "profiler");
    lua_pop(L, 1);
}

} // namespace rbx