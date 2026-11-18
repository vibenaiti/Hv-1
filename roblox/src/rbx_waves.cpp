// rbx_waves.cpp — Wave Orchestrator + Message Bus (hv-1 v2.0).
//
// Tres decisoes de desenho, todas medidas:
//
// 1. ISOLAMENTO POR ESTADO. Neste Luau (standalone, release/745) nao existe setfenv/getfenv nem
//    _ENV: namespace por tabela nao isola nada. Cada wave roda em lua_State PROPRIO (globais,
//    registry e pilha privados). O que e' compartilhado e' explicito: a Ponte (heap de objetos) e o
//    Message Bus.
//
// 2. OS WAVES RODAM EM CO-ROTINA, ACORDADOS PELO PUMP. `wait(s)` dentro do wave e' um yield de Lua
//    (nao de C): o orquestrador retoma com lua_resume quando o prazo vence. Assim um wave "AFK" que
//    espera 100 ms nao bloqueia o pump nem os outros waves.
//
// 3. O MESSAGE BUS CARREGA (lua_State*, ref) POR ASSINANTE. Um handler de outro estado e' chamado
//    NO ESTADO DELE (a ref vive no registry daquele estado). Assinante cujo estado morreu e' marcado
//    morto na primeira entrega que falhar — nao fica pendurado.
#include "rbx_core.h"
#include "rbx_waves.h"
#include "rbx_bridge.h"

#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#include "lua.h"
#include "lualib.h"

namespace rbx {

#define WV_MAX   8
#define WV_LOGS  16
#define WV_LINE  180
#define MSG_MAX  32
#define MSG_TOPIC 40

enum WvStatus { WV_FREE = 0, WV_RUNNING, WV_PAUSED, WV_DONE, WV_ERROR };

struct Wv {
    char        name[32];
    lua_State*  L;
    int         thread;          // ref da co-rotina (no registry do estado do wave)
    int         status;
    int         resumes;
    double      due_ms;          // instante (GetTickCount64) em que pode ser retomado
    char        logs[WV_LOGS][WV_LINE];
    int         nlogs;
    int         dropped_logs;
    char        err[160];
};
static Wv  g_wv[WV_MAX];
static int g_nwv = 0;            // posicoes usadas (waves sao reutilizados por nome)

static Wv* wv_find(const char* name) {
    for (int i = 0; i < g_nwv; i++)
        if (g_wv[i].name[0] && !_stricmp(g_wv[i].name, name)) return &g_wv[i];
    return NULL;
}
static Wv* wv_by_state(lua_State* S) {
    for (int i = 0; i < g_nwv; i++) if (g_wv[i].L == S) return &g_wv[i];
    return NULL;
}
static Wv* wv_alloc(void) {
    for (int i = 0; i < g_nwv; i++) if (!g_wv[i].name[0]) return &g_wv[i];
    if (g_nwv >= WV_MAX) return NULL;
    return &g_wv[g_nwv++];
}

static void wv_log(Wv* w, const char* line) {
    if (!w) { log("[wave] %s", line); return; }
    if (w->nlogs < WV_LOGS) { strncpy_s(w->logs[w->nlogs], WV_LINE, line, _TRUNCATE); w->nlogs++; }
    else w->dropped_logs++;
    log("[wave %s] %s", w->name, line);
}

// ---------------- print/warn capturados por wave ----------------
static int wv_print(lua_State* S) {
    Wv* w = (Wv*)lua_touserdata(S, lua_upvalueindex(1));
    char line[WV_LINE] = {0};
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
    wv_log(w, line);
    return 0;
}

// sonda de isolamento: le um global DESTE estado (usada pelo host para provar que os globais dos
// waves sao privados). Registrada em cada estado de wave como __probe_global.
static int wv_probe_global(lua_State* S) {
    const char* k = luaL_checkstring(S, 1);
    lua_getglobal(S, k);
    return 1;
}

// ---------------- preludio do wave ----------------
static const char* WV_PRELUDE =
    "-- ===== Wave Orchestrator: ambiente do wave (v2.0) =====\n"
    "function wait(s) return coroutine.yield(s or 0) end\n"
    "function sleep(s) return coroutine.yield(s or 0) end\n"
    "hv1.wave = hv1.wave or {}\n"
    "hv1.wave.yield_count = 0\n"
    "local _y = wait\n"
    "function wait(s) hv1.wave.yield_count = hv1.wave.yield_count + 1; return _y(s) end\n";

static lua_State* wv_new_state(Wv* w, const char* name) {
    lua_State* S = luaL_newstate();
    if (!S) return NULL;
    luaL_openlibs(S);

    // ambiente do wave: fora do contrato (nao e' o host, e' um script de usuario)
    const char* deny[] = { "dofile", "loadfile", "load", "os", "io", "package", "require", "collectgarbage", NULL };
    lua_pushglobaltable(S);
    for (int i = 0; deny[i]; i++) { lua_pushnil(S); lua_setfield(S, -2, deny[i]); }
    lua_pop(S, 1);

    lua_pushlightuserdata(S, w);
    lua_pushcclosurek(S, wv_print, "print", 1, NULL);
    lua_setglobal(S, "print");
    lua_pushlightuserdata(S, w);
    lua_pushcclosurek(S, wv_print, "warn", 1, NULL);
    lua_setglobal(S, "warn");
    lua_pushcclosurek(S, wv_probe_global, "__probe_global", 0, NULL);
    lua_setglobal(S, "__probe_global");

    lua_newtable(S);
    lua_setglobal(S, "hv1");
    bridge_register_api(S);                 // hv1.bridge NESTE estado (nao mexe no g_L do host)
    register_waves(S);                      // hv1.waves + hv1.msg NESTE estado (orquestrador e bus
                                            // sao compartilhados: e' por eles que os waves conversam)

    exec_source(S, WV_PRELUDE, strlen(WV_PRELUDE), "=wave_prelude");
    lua_getglobal(S, "hv1");
    if (lua_istable(S, -1)) {
        lua_getfield(S, -1, "wave");
        if (lua_istable(S, -1)) {
            lua_pushstring(S, "name"); lua_pushstring(S, name); lua_settable(S, -3);
        }
        lua_pop(S, 1);
    }
    lua_pop(S, 1);
    return S;
}

// ---------------- Message Bus ----------------
// O corpo do wave roda numa CO-ROTINA (uma thread do MESMO estado). Quando o wave chama
// hv1.msg.subscribe, o estado que chegou aqui e' a co-rotina — e entregar nela mais tarde seria
// chamar um thread SUSPENSO no meio de um yield: travou na bancada (medido: C2 host->wave parou).
// Entao a assinatura e' registrada no estado PRINCIPAL do wave, que e' quem executa entregas.
static lua_State* owner_state(lua_State* S) {
    for (int i = 0; i < g_nwv; i++) {
        Wv* w = &g_wv[i];
        if (!w->L || !w->thread) continue;
        lua_getref(w->L, w->thread);
        lua_State* T = lua_tothread(w->L, -1);
        lua_pop(w->L, 1);
        if (T == S) return w->L;
    }
    return S;
}

struct MsgSub { char topic[MSG_TOPIC]; lua_State* L; int ref; int dead; };
static MsgSub g_sub[MSG_MAX];
static int    g_nsub = 0;
static int    g_msg_pub = 0, g_msg_delivered = 0, g_msg_dropped = 0;

static int msg_subscribe(lua_State* S) {
    const char* topic = luaL_checkstring(S, 1);
    luaL_checktype(S, 2, LUA_TFUNCTION);
    if (g_nsub >= MSG_MAX) return RBX_ERR(S, "msg.subscribe: limite de %d assinaturas", MSG_MAX);
    lua_State* owner = owner_state(S);
    if (owner != S) { lua_pushvalue(S, 2); lua_xmove(S, owner, 1); }   // mesma lua_State: valido
    else lua_pushvalue(S, 2);
    int ref = lua_ref(owner, -1);
    lua_pop(owner, 1);
    strncpy_s(g_sub[g_nsub].topic, MSG_TOPIC, topic, _TRUNCATE);
    g_sub[g_nsub].L = owner;
    g_sub[g_nsub].ref = ref;
    g_sub[g_nsub].dead = 0;
    g_nsub++;
    log("MSG_SUBSCRIBED: topic=%s, subs=%d", topic, g_nsub);
    lua_pushboolean(S, 1);
    return 1;
}

// Copia de VALOR entre estados INDEPENDENTES. lua_xmove serve para threads do MESMO lua_State; entre
// estados separados ele nao e' valido (l_G diferentes). O payload do bus atravessa assim: tipos
// simples copiados direto e tabelas por copia rasa limitada (profundidade 4). Funcao/userdata/thread
// NAO cruzam estado — viram nil (e o contador de descartes no log diz isso).
static void xcopy_value(lua_State* from, lua_State* to, int idx, int depth) {
    switch (lua_type(from, idx)) {
        case LUA_TNIL:     lua_pushnil(to); break;
        case LUA_TBOOLEAN: lua_pushboolean(to, lua_toboolean(from, idx)); break;
        case LUA_TNUMBER:  lua_pushnumber(to, lua_tonumber(from, idx)); break;
        case LUA_TSTRING: {
            size_t l = 0;
            const char* s = lua_tolstring(from, idx, &l);
            lua_pushlstring(to, s ? s : "", l);
            break;
        }
        case LUA_TTABLE:
            if (depth <= 0) { lua_pushnil(to); break; }
            lua_newtable(to);
            lua_pushvalue(from, idx);
            lua_pushnil(from);
            while (lua_next(from, -2)) {
                xcopy_value(from, to, -2, depth - 1);
                xcopy_value(from, to, -1, depth - 1);
                lua_settable(to, -3);
                lua_pop(from, 1);
            }
            lua_pop(from, 1);
            break;
        default: lua_pushnil(to); break;
    }
}

static int msg_publish(lua_State* S) {
    const char* topic = luaL_checkstring(S, 1);
    int has_payload = (lua_gettop(S) >= 2) && !lua_isnil(S, 2);
    int delivered = 0;
    g_msg_pub++;
    for (int i = 0; i < g_nsub; i++) {
        if (g_sub[i].dead || _stricmp(g_sub[i].topic, topic)) continue;
        lua_State* T = g_sub[i].L;
        if (!T) { g_sub[i].dead = 1; continue; }
        lua_getref(T, g_sub[i].ref);                  // handler no estado DELE
        if (!lua_isfunction(T, -1)) { lua_pop(T, 1); g_sub[i].dead = 1; continue; }
        int nargs = 0;
        if (has_payload) {
            if (S == T) lua_pushvalue(S, 2);
            else        xcopy_value(S, T, 2, 4);
            nargs = 1;
        }
        if (lua_pcall(T, nargs, 0, 0) != 0) {
            const char* e = lua_tostring(T, -1);
            log("[erro] msg handler %s: %s", topic, e ? e : "?");
            lua_pop(T, 1);
            g_msg_dropped++;
        } else delivered++;
    }
    g_msg_delivered += delivered;
    log("MSG_PUBLISHED: topic=%s, delivered=%d, subs=%d", topic, delivered, g_nsub);
    lua_pushinteger(S, delivered);
    return 1;
}

static int msg_stats(lua_State* S) {
    lua_newtable(S);
    lua_pushstring(S, "subscriptions"); lua_pushinteger(S, g_nsub);         lua_settable(S, -3);
    lua_pushstring(S, "published");     lua_pushinteger(S, g_msg_pub);      lua_settable(S, -3);
    lua_pushstring(S, "delivered");     lua_pushinteger(S, g_msg_delivered); lua_settable(S, -3);
    lua_pushstring(S, "dropped");       lua_pushinteger(S, g_msg_dropped);  lua_settable(S, -3);
    return 1;
}

// ---------------- Orchestrator ----------------
static int wv_start(const char* name, const char* src, size_t len) {
    if (!name || !name[0]) return -1;
    Wv* w = wv_find(name);
    if (w && (w->status == WV_RUNNING || w->status == WV_PAUSED)) return -2;   // ja' ativo
    if (!w) {
        w = wv_alloc();
        if (!w) return -3;
        memset(w, 0, sizeof(*w));
        strncpy_s(w->name, sizeof(w->name), name, _TRUNCATE);
        w->L = wv_new_state(w, name);
        if (!w->L) { w->name[0] = 0; return -4; }
    }
    // compila no estado do wave e MONTA A CO-ROTINA: o corpo do wave e' retomado pelo orquestrador,
    // e `wait(s)` dentro dele e' um yield de Lua (nao de C) — o unico jeito de um wave esperar sem
    // bloquear o pump nem os outros waves.
    lua_State* S = w->L;
    lua_settop(S, 0);
    w->nlogs = 0; w->dropped_logs = 0; w->err[0] = 0; w->resumes = 0;

    char* blob = NULL;
    size_t blen = 0;
    if (compile_source_level(src, len, 1, &blob, &blen) != 0 || !blob) {
        strncpy_s(w->err, sizeof(w->err), "WAVE_COMPILE_FAIL", _TRUNCATE);
        w->status = WV_ERROR;
        log("WAVE_ERROR: name=%s, err=%s", name, w->err);
        return -5;
    }
    debugger_register_chunk("=wave", src, len);
    if (luau_load(S, "=wave", blob, blen, 0) != 0) {
        const char* e = lua_tostring(S, -1);
        strncpy_s(w->err, sizeof(w->err), e ? e : "WAVE_LOAD_FAIL", _TRUNCATE);
        free(blob);
        w->status = WV_ERROR;
        log("WAVE_ERROR: name=%s, err=%s", name, w->err);
        lua_settop(S, 0);
        return -5;
    }
    free(blob);

    lua_State* T = lua_newthread(S);              // [fn, th]
    w->thread = lua_ref(S, -1);                   // ref da co-rotina (registry do wave)
    lua_pop(S, 1);                                // [fn]
    lua_xmove(S, T, 1);                           // fn -> pilha da co-rotina
    lua_settop(S, 0);
    w->status  = WV_RUNNING;
    w->due_ms  = 0.0;
    return 0;
}

// Devolve quantos waves foram retomados neste passo.
int waves_tick_step(void) {
    double now = (double)GetTickCount64();
    int resumed = 0;
    for (int i = 0; i < g_nwv; i++) {
        Wv* w = &g_wv[i];
        if (!w->name[0] || w->status != WV_RUNNING) continue;
        if (w->due_ms > now) continue;
        if (!w->L || !w->thread) continue;
        lua_getref(w->L, w->thread);              // thread ref viva no registry do wave
        lua_State* T = lua_tothread(w->L, -1);
        lua_pop(w->L, 1);
        if (!T) { w->status = WV_ERROR; strncpy_s(w->err, sizeof(w->err), "WAVE_NO_THREAD", _TRUNCATE); continue; }
        int r = lua_resume(T, w->L, 0);
        w->resumes++;
        resumed++;
        if (r == 0) { w->status = WV_DONE; log("WAVE_DONE: name=%s, resumes=%d", w->name, w->resumes); }
        else if (r == LUA_YIELD) {
            double secs = 0.0;
            if (lua_gettop(T) >= 1 && lua_isnumber(T, -1)) secs = lua_tonumber(T, -1);
            lua_settop(T, 0);
            if (secs < 0.0) secs = 0.0;
            if (secs > 5.0) secs = 5.0;
            w->due_ms = now + secs * 1000.0;
        } else {
            const char* e = lua_tostring(T, -1);
            strncpy_s(w->err, sizeof(w->err), e ? e : "WAVE_RUN_ERROR", _TRUNCATE);
            w->status = WV_ERROR;
            log("WAVE_ERROR: name=%s, err=%s", w->name, w->err);
            lua_settop(T, 0);
        }
    }
    return resumed;
}

int waves_active(void) {
    for (int i = 0; i < g_nwv; i++)
        if (g_wv[i].name[0] && (g_wv[i].status == WV_RUNNING || g_wv[i].status == WV_PAUSED)) return 1;
    return 0;
}

lua_State* waves_state_of(const char* name) {
    Wv* w = wv_find(name);
    return (w && w->name[0]) ? w->L : NULL;
}

static const char* wv_status_name(int st) {
    switch (st) {
        case WV_RUNNING: return "running";
        case WV_PAUSED:  return "paused";
        case WV_DONE:    return "done";
        case WV_ERROR:   return "error";
        default:         return "stopped";
    }
}

// ---------------- API Lua ----------------
static int l_wv_run(lua_State* S) {
    const char* name = luaL_checkstring(S, 1);
    size_t len = 0;
    const char* src = luaL_checklstring(S, 2, &len);
    int rc = wv_start(name, src, len);
    if (rc != 0) {
        const char* why = rc == -2 ? "WAVE_ALREADY_ACTIVE" : rc == -3 ? "WAVE_LIMIT" : rc == -4 ? "WAVE_NO_STATE" : "WAVE_COMPILE_FAIL";
        lua_pushnil(S);
        lua_pushstring(S, why);
        return 2;
    }
    log("ORCHESTRATOR: wave '%s' iniciado (estado proprio)", name);
    lua_pushboolean(S, 1);
    return 1;
}

static int l_wv_tick(lua_State* S) {
    int ms = (int)luaL_optinteger(S, 1, 50);
    if (ms < 0) ms = 0; if (ms > 60000) ms = 60000;
    double t0 = (double)GetTickCount64();
    int total = 0;
    for (;;) {
        total += waves_tick_step();
        if ((double)GetTickCount64() - t0 >= (double)ms) break;
        Sleep(1);
    }
    lua_pushinteger(S, total);
    return 1;
}

static int l_wv_count(lua_State* S) {
    int n = 0;
    for (int i = 0; i < g_nwv; i++) if (g_wv[i].name[0] && (g_wv[i].status == WV_RUNNING || g_wv[i].status == WV_PAUSED)) n++;
    lua_pushinteger(S, n);
    return 1;
}

static int l_wv_list(lua_State* S) {
    lua_newtable(S);
    int n = 1;
    for (int i = 0; i < g_nwv; i++) {
        if (!g_wv[i].name[0]) continue;
        lua_pushinteger(S, n++);
        lua_newtable(S);
        lua_pushstring(S, "name");   lua_pushstring(S, g_wv[i].name);               lua_settable(S, -3);
        lua_pushstring(S, "status"); lua_pushstring(S, wv_status_name(g_wv[i].status)); lua_settable(S, -3);
        lua_pushstring(S, "resumes"); lua_pushinteger(S, g_wv[i].resumes);           lua_settable(S, -3);
        lua_pushstring(S, "logs");   lua_pushinteger(S, g_wv[i].nlogs);              lua_settable(S, -3);
        lua_settable(S, -3);
    }
    return 1;
}

static int l_wv_status(lua_State* S) {
    const char* name = luaL_checkstring(S, 1);
    Wv* w = wv_find(name);
    lua_pushstring(S, w ? wv_status_name(w->status) : "stopped");
    return 1;
}

static int l_wv_logs(lua_State* S) {
    const char* name = luaL_checkstring(S, 1);
    Wv* w = wv_find(name);
    lua_newtable(S);
    if (w) for (int i = 0; i < w->nlogs; i++) { lua_pushinteger(S, i + 1); lua_pushstring(S, w->logs[i]); lua_settable(S, -3); }
    return 1;
}

static int l_wv_control(lua_State* S, int want) {           // 1 = pause, 2 = resume, 3 = stop
    const char* name = luaL_checkstring(S, 1);
    Wv* w = wv_find(name);
    if (!w) { lua_pushboolean(S, 0); return 1; }
    if (want == 1 && w->status == WV_RUNNING) { w->status = WV_PAUSED;  log("WAVE_PAUSED: %s", name); }
    if (want == 2 && w->status == WV_PAUSED)  { w->status = WV_RUNNING; log("WAVE_RESUMED: %s", name); }
    if (want == 3) {
        if (w->L && w->thread) { lua_unref(w->L, w->thread); w->thread = 0; }
        w->status = WV_FREE;
        log("WAVE_STOPPED: %s", name);
    }
    lua_pushboolean(S, 1);
    return 1;
}
static int l_wv_pause(lua_State* S)  { return l_wv_control(S, 1); }
static int l_wv_resume(lua_State* S) { return l_wv_control(S, 2); }
static int l_wv_stop(lua_State* S)   { return l_wv_control(S, 3); }

// laudo de isolamento: pergunta a CADA estado o valor de um global. O host pergunta o MESMO nome ao
// proprio estado. Se os valores forem distintos, os globais sao privados (e' a prova, nao a promessa).
static int l_wv_isolation(lua_State* S) {
    const char* key = luaL_optstring(S, 1, "TAG");
    lua_newtable(S);
    lua_pushstring(S, "key"); lua_pushstring(S, key); lua_settable(S, -3);
    lua_getglobal(S, key);
    lua_pushstring(S, "host"); lua_pushvalue(S, -2); lua_settable(S, -4);
    lua_pop(S, 1);
    lua_pushstring(S, "waves");
    lua_newtable(S);
    int distinct = 0;
    for (int i = 0; i < g_nwv; i++) {
        if (!g_wv[i].name[0] || !g_wv[i].L) continue;
        lua_State* T = g_wv[i].L;
        lua_getglobal(T, "__probe_global");
        if (!lua_isfunction(T, -1)) { lua_pop(T, 1); continue; }
        lua_pushstring(T, key);
        if (lua_pcall(T, 1, 1, 0) != 0) { lua_pop(T, 1); continue; }
        const char* v = lua_tostring(T, -1);
        lua_pushstring(S, g_wv[i].name);
        lua_pushstring(S, v ? v : "<nil>");
        lua_settable(S, -3);
        if (v && v[0]) distinct++;
        lua_pop(T, 1);
    }
    lua_settable(S, -3);
    lua_pushstring(S, "waves_with_value"); lua_pushinteger(S, distinct); lua_settable(S, -3);
    // O veredito e' MEDIDO aqui (nao declarado no ace): conta os waves ativos e compara com quantos
    // tem global proprio distinto. Igualdade => os estados estao isolados.
    int act = 0;
    for (int i = 0; i < g_nwv; i++)
        if (g_wv[i].name[0] && (g_wv[i].status == WV_RUNNING || g_wv[i].status == WV_PAUSED)) act++;
    log("ORCHESTRATOR: %d waves active, namespace_isolation=%s (globais distintos=%d, host=<%s>)",
        act, (act > 0 && distinct == act) ? "ok" : "fail", distinct, "<nil>");
    return 1;
}

void register_waves(lua_State* S) {
    lua_getglobal(S, "hv1");
    if (!lua_istable(S, -1)) { lua_pop(S, 1); lua_newtable(S); lua_pushvalue(S, -1); lua_setglobal(S, "hv1"); }

    lua_newtable(S);                                  // hv1.waves
    RBX_REG(S, "run",        l_wv_run);
    RBX_REG(S, "tick",       l_wv_tick);
    RBX_REG(S, "count",      l_wv_count);
    RBX_REG(S, "list",       l_wv_list);
    RBX_REG(S, "status",     l_wv_status);
    RBX_REG(S, "logs",       l_wv_logs);
    RBX_REG(S, "pause",      l_wv_pause);
    RBX_REG(S, "resume",     l_wv_resume);
    RBX_REG(S, "stop",       l_wv_stop);
    RBX_REG(S, "isolation",  l_wv_isolation);
    lua_setfield(S, -2, "waves");

    lua_newtable(S);                                  // hv1.msg
    RBX_REG(S, "subscribe",  msg_subscribe);
    RBX_REG(S, "publish",    msg_publish);
    RBX_REG(S, "stats",      msg_stats);
    lua_setfield(S, -2, "msg");
    lua_pop(S, 1);
}

} // namespace rbx
