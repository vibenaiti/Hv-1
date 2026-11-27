// rbx_task.cpp — scheduler cooperativo para task.spawn/delay/defer/cancel/wait.
// Uma thread Luau por task; refs guardados com lua_ref (Luau) e liberados no fim.
// O loop do host/UI chama rbx::task_step(now) a cada frame/tick.
#include "rbx_core.h"

#include "lua.h"
#include "lualib.h"

#include <stdlib.h>
#include <string.h>
#include <stdio.h>

namespace rbx {

struct TaskSlot {
    int    ref;      // referencia no registry da thread
    double due;      // quando retomar
    int    dead;
    int    nargs;    // args ja empilhados na thread (task.spawn(fn, a, b) -> 2)
};

static TaskSlot* g_slots = NULL;
static int       g_count = 0;
static int       g_cap   = 0;
static lua_State* g_main = NULL;

static int slot_alloc(lua_State* L, int threadref, double due, int nargs) {
    for (int i = 0; i < g_count; i++) {
        if (g_slots[i].dead) {
            g_slots[i].ref = threadref; g_slots[i].due = due; g_slots[i].dead = 0;
            g_slots[i].nargs = nargs;
            return i;
        }
    }
    if (g_count == g_cap) {
        int nc = g_cap ? g_cap * 2 : 16;
        TaskSlot* ns = (TaskSlot*)realloc(g_slots, sizeof(TaskSlot) * (size_t)nc);
        if (!ns) return -1;
        g_slots = ns;
        g_cap = nc;
    }
    g_slots[g_count].ref = threadref;
    g_slots[g_count].due = due;
    g_slots[g_count].dead = 0;
    g_slots[g_count].nargs = nargs;
    return g_count++;
}

static void slot_kill(lua_State* L, int idx) {
    if (idx < 0 || idx >= g_count) return;
    if (!g_slots[idx].dead) lua_unref(L, g_slots[idx].ref);
    g_slots[idx].dead = 1;
}

void task_init(lua_State* L) {
    g_main = L;
    free(g_slots);
    g_slots = NULL;
    g_count = g_cap = 0;
}

int task_pending() {
    int n = 0;
    for (int i = 0; i < g_count; i++) if (!g_slots[i].dead) n++;
    return n;
}

// empilha thread da referencia
static void push_ref(lua_State* L, int ref) { lua_rawgeti(L, LUA_REGISTRYINDEX, ref); }

// cria thread com a funcao em fnidx e nargs argumentos, devolve ref no registry
static int make_thread(lua_State* L, int fnidx, int nargs) {
    lua_State* th = lua_newthread(L);
    lua_pushvalue(L, fnidx);
    lua_xmove(L, th, 1);
    for (int i = 0; i < nargs; i++) { lua_pushvalue(L, fnidx + 1 + i); lua_xmove(L, th, 1); }
    int ref = lua_ref(L, -1);   // ref da thread
    lua_pop(L, 1);              // remove thread da pilha principal
    return ref;
}

static int l_task_spawn(lua_State* L) {
    luaL_checktype(L, 1, LUA_TFUNCTION);
    int ref = make_thread(L, 1, lua_gettop(L) - 1);
    if (slot_alloc(L, ref, -1.0, lua_gettop(L) - 1) < 0) luaL_error(L, "task.spawn: sem memoria"); // -1 = proximo step
    return 0;
}

static int l_task_delay(lua_State* L) {
    double t = luaL_checknumber(L, 1);
    luaL_checktype(L, 2, LUA_TFUNCTION);
    int ref = make_thread(L, 2, lua_gettop(L) - 2);
    if (slot_alloc(L, ref, t, lua_gettop(L) - 2) < 0) luaL_error(L, "task.delay: sem memoria");
    return 0;
}

static int l_task_defer(lua_State* L) {
    luaL_checktype(L, 1, LUA_TFUNCTION);
    int ref = make_thread(L, 1, lua_gettop(L) - 1);
    if (slot_alloc(L, ref, -2.0, lua_gettop(L) - 1) < 0) luaL_error(L, "task.defer: sem memoria"); // -2 = fim da fila
    return 0;
}

static int l_task_wait(lua_State* L) {
    double t = luaL_optnumber(L, 1, 0.0);
    // MESMO com t<=0 precisa ceder: senao "while true do wait() end" vira busy loop
    // e trava o worker (e o tick da UI, que alimenta RunService/compat).
    if (t < 0.001) t = 0.001;
    lua_pushnumber(L, t);
    return lua_yield(L, 1);
}

static int l_task_cancel(lua_State* L) {
    luaL_checktype(L, 1, LUA_TTHREAD);
    for (int i = 0; i < g_count; i++) {
        if (g_slots[i].dead) continue;
        push_ref(L, g_slots[i].ref);
        bool same = lua_rawequal(L, -1, 1) != 0;
        lua_pop(L, 1);
        if (same) { slot_kill(L, i); lua_pushboolean(L, 1); return 1; }
    }
    lua_pushboolean(L, 0);
    return 1;
}

static int l_step_test(lua_State* L) {
    static double vclock = 0.0;
    double dt = luaL_optnumber(L, 1, 0.01);
    vclock += dt;
    lua_pushinteger(L, task_step(vclock));
    return 1;
}

static void (*g_tick_hook)(void) = NULL;
static void (*g_tick_hook2)(void) = NULL;   // v1.9: 2o hook (bridge_pump). Um slot so' fazia o
                                            // segundo registro APAGAR o primeiro (o instance_pump
                                            // morria quando a Ponte subia, e os sinais do cliente
                                            // emudeceram sem nenhum erro visivel).
void set_tick_hook(void (*fn)(void)) { g_tick_hook = fn; }
void add_tick_hook(void (*fn)(void)) { g_tick_hook2 = fn; }

void push_ref_value(lua_State* L, int ref) { push_ref(L, ref); }

int task_step(double now_s) {
    if (g_tick_hook) {
        unsigned long long t_tick = prof_now();
        g_tick_hook();
        prof_add(PROF_SLOT_TICK, prof_ns_since(t_tick));
    }
    if (g_tick_hook2) g_tick_hook2();
    if (!g_main) return 0;
    lua_State* L = g_main;
    int resumed = 0;

    for (int i = 0; i < g_count; i++) {
        if (g_slots[i].dead) continue;
        double due = g_slots[i].due;
        // -1 roda imediatamente (spawn), -2 roda no fim da fila (defer)
        if (due > 0.0 && due > now_s) continue;

        push_ref(L, g_slots[i].ref);
        lua_State* th = lua_tothread(L, -1);
        if (!th) { lua_pop(L, 1); slot_kill(L, i); continue; }

        // lua_resume espera a FUNCAO + nargs ja empilhados: sem isso o argumento
        // passa a ser tratado como a propria funcao ("attempt to call a number value").
        int nargs = g_slots[i].nargs;
        if (lua_status(th) == LUA_YIELD) {
            // retoma passando o tempo decorrido como resultado do yield
            double elapsed = (now_s > due && due > 0.0) ? now_s - due : 0.0;
            lua_pushnumber(th, elapsed);
            nargs = 1;
        }
        int r = lua_resume(th, L, nargs);
        g_slots[i].nargs = 1;                // daqui pra frente: 1 valor (elapsed) na retomada
        resumed++;

        if (r == 0) {                       // terminou
            lua_pop(L, 1);
            slot_kill(L, i);
        } else if (r == LUA_YIELD) {        // pediu espera
            double wait = 0.0;
            if (lua_gettop(th) >= 1 && lua_isnumber(th, -1)) wait = lua_tonumber(th, -1);
            lua_settop(th, 0);
            g_slots[i].due = now_s + (wait > 0 ? wait : 0.001);
            lua_pop(L, 1);
        } else {                            // erro
            const char* e = lua_gettop(th) ? lua_tostring(th, -1) : "erro desconhecido";
            log("[task] erro: %s", e ? e : "?");
            lua_settop(th, 0);
            lua_pop(L, 1);
            slot_kill(L, i);
        }
    }
    return resumed;
}

void register_task(lua_State* L) {
    task_init(L);
    lua_pushglobaltable(L);
    lua_getfield(L, -1, "task");
    if (!lua_istable(L, -1)) { lua_pop(L, 1); lua_newtable(L); }
    RBX_REG(L, "spawn",  l_task_spawn);
    RBX_REG(L, "delay",  l_task_delay);
    RBX_REG(L, "defer",  l_task_defer);
    RBX_REG(L, "wait",   l_task_wait);
    RBX_REG(L, "cancel", l_task_cancel);
    lua_setfield(L, -2, "task");
    RBX_REG(L, "task_step_test", l_step_test);
    lua_pop(L, 1);
}

} // namespace rbx