// mod_instance.cpp - camada de instancia/game do HV-2 (dono unico do global `game`).
// Movida de mo-rbx-ui.cpp em 2026-11-14 (defeito D3: o CLI host nao tinha `game` mesmo com o canal
// aberto, e a UI tinha a unica copia). Regra do projeto: um dono por nome global -> este modulo.
#include "rbx_core.h"
#include "rbx_offsets.h"
#include "rbx_bridge.h"
#include "rbx_bridge_api.h"      // v1.13: a escrita de CFrame do objeto vivo tem UM dono (a Ponte)
#include <windows.h>
#include <wininet.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>

namespace rbx {

struct RInst { uint64_t va; };
struct V2 { float x, y; };
struct V3 { float x, y, z; };

// forward decls (as definicoes vem abaixo, na ordem em que foram movidas)
int      push_instance(lua_State* S, uint64_t va);
uint64_t instance_va(lua_State* S, int i);
int      read_msvc_str(uint64_t addr, char* out, int maxn);
int      name_loose_eq(const char* a, const char* b);
uint64_t find_child(uint64_t parent, const char* name);
uint64_t find_child_by_class(uint64_t parent, const char* cls);
int      classname_of(uint64_t inst, char* out, int maxn);
static int pushinst(lua_State* S, uint64_t va) { return push_instance(S, va); }

// decls usadas pelo inst_index antes da definicao (bloco Camera/CFrame/Vector2 fica depois)
static int v2_push(lua_State* S, float x, float y);
static int cf_push(lua_State* S, float x, float y, float z);
static int cf_push12(lua_State* S, const float cf[12]);     // v1.15
static int cf_from_ud(lua_State* S, int i, float cf[12]);   // v1.15
static void cf_ident12(float cf[12]);                       // v1.15
// v1.15: a Ponte (rbx_bridge.cpp) precisa dos 12 floats do CFrame; o tipo e' deste modulo.
extern "C" int rbx_cf_from_ud(lua_State* S, int i, float cf[12]) { return cf_from_ud(S, i, cf); }
extern "C" int rbx_bridge_signal_proxy(lua_State* S, unsigned long long va, const char* cls, const char* key);
static int cam_wtvp(lua_State* S);
static int inst_getmodelcframe(lua_State* S);
static int bc_push(lua_State* S, uint32_t n);
static int cs_addtag(lua_State* S); static int cs_gettagged(lua_State* S);
static int cs_removetag(lua_State* S); static int cs_gettags(lua_State* S); static int cs_hastag(lua_State* S);
int push_vector3(lua_State* S, float x, float y, float z);
void register_vector3(lua_State* S);
void register_color3(lua_State* S);
void register_aux_values(lua_State* S);

// ---- Vector2/3 (movido do UI: dono unico da metatable RBX.Vector3) ----
// ---- Vector2/3 ----
// ---- Vector3 ----
int push_vector3(lua_State* S, float x, float y, float z) {
    V3* v = (V3*)lua_newuserdata(S, sizeof(V3)); v->x = x; v->y = y; v->z = z;
    luaL_getmetatable(S, "RBX.Vector3"); lua_setmetatable(S, -2);
    return 1;
}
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


// ---- Color3 (gap medido no sweep do corpus 2026-11-14: `Color3.fromRGB` derrubava
// RayVoid/rayfield-source/rayfield-library/77084002576266/moonhook-arsenal) ----
struct C3 { float r, g, b; };
static C3* toc3(lua_State* S, int i) { return (C3*)luaL_checkudata(S, i, "RBX.Color3"); }
static int c3_push(lua_State* S, float r, float g, float b) {
    C3* c = (C3*)lua_newuserdata(S, sizeof(C3)); c->r = r; c->g = g; c->b = b;
    luaL_getmetatable(S, "RBX.Color3"); lua_setmetatable(S, -2);
    return 1;
}
static int c3_new(lua_State* S) {
    return c3_push(S, (float)luaL_optnumber(S, 1, 0), (float)luaL_optnumber(S, 2, 0), (float)luaL_optnumber(S, 3, 0));
}
static int c3_fromrgb(lua_State* S) {
    return c3_push(S, (float)(luaL_checknumber(S, 1) / 255.0), (float)(luaL_checknumber(S, 2) / 255.0),
                   (float)(luaL_checknumber(S, 3) / 255.0));
}
static void hsv2rgb(double h, double s, double v, float* r, float* g, float* b) {
    h = fmod(h, 1.0); if (h < 0) h += 1.0;
    double i = floor(h * 6.0), f = h * 6.0 - i, p = v * (1 - s), q = v * (1 - f * s), t = v * (1 - (1 - f) * s);
    double rr, gg, bb;
    switch (((int)i) % 6) {
        case 0: rr = v; gg = t; bb = p; break;
        case 1: rr = q; gg = v; bb = p; break;
        case 2: rr = p; gg = v; bb = t; break;
        case 3: rr = p; gg = q; bb = v; break;
        case 4: rr = t; gg = p; bb = v; break;
        default: rr = v; gg = p; bb = q; break;
    }
    *r = (float)rr; *g = (float)gg; *b = (float)bb;
}
static int c3_fromhsv(lua_State* S) {
    float r, g, b;
    hsv2rgb(luaL_checknumber(S, 1), luaL_checknumber(S, 2), luaL_checknumber(S, 3), &r, &g, &b);
    return c3_push(S, r, g, b);
}
static int c3_index(lua_State* S) {
    C3* c = toc3(S, 1);
    const char* k = luaL_checkstring(S, 2);
    if (!strcmp(k, "R")) lua_pushnumber(S, c->r);
    else if (!strcmp(k, "G")) lua_pushnumber(S, c->g);
    else if (!strcmp(k, "B")) lua_pushnumber(S, c->b);
    else lua_pushnil(S);
    return 1;
}
static int c3_tostring(lua_State* S) { C3* c = toc3(S, 1); lua_pushfstring(S, "%f, %f, %f", c->r, c->g, c->b); return 1; }
static int c3_eq(lua_State* S) {
    C3* a = toc3(S, 1); C3* b = toc3(S, 2);
    lua_pushboolean(S, a->r == b->r && a->g == b->g && a->b == b->b);
    return 1;
}


// ---- Rect / UDim / UDim2 (gaps medidos no sweep: lib/windui.lua:38 pede Rect.new) ----
struct RT { float x, y, w, h; };
static RT* tort(lua_State* S, int i) { return (RT*)luaL_checkudata(S, i, "RBX.Rect"); }
static int rt_push(lua_State* S, float x, float y, float w, float h) {
    RT* r = (RT*)lua_newuserdata(S, sizeof(RT)); r->x = x; r->y = y; r->w = w; r->h = h;
    luaL_getmetatable(S, "RBX.Rect"); lua_setmetatable(S, -2); return 1;
}
static int rt_new(lua_State* S) {
    return rt_push(S, (float)luaL_optnumber(S,1,0), (float)luaL_optnumber(S,2,0),
                      (float)luaL_optnumber(S,3,0), (float)luaL_optnumber(S,4,0));
}
static int rt_index(lua_State* S) {
    RT* r = tort(S, 1); const char* k = luaL_checkstring(S, 2);
    if (!strcmp(k,"X")||!strcmp(k,"x")) lua_pushnumber(S, r->x);
    else if (!strcmp(k,"Y")||!strcmp(k,"y")) lua_pushnumber(S, r->y);
    else if (!strcmp(k,"Width")) lua_pushnumber(S, r->w);
    else if (!strcmp(k,"Height")) lua_pushnumber(S, r->h);
    else lua_pushnil(S);
    return 1;
}
static int rt_tostring(lua_State* S) { RT* r = tort(S,1); lua_pushfstring(S, "%f, %f, %f, %f", r->x, r->y, r->w, r->h); return 1; }

struct UD { float s, o; };
static int ud_new(lua_State* S) {
    UD* u = (UD*)lua_newuserdata(S, sizeof(UD));
    u->s = (float)luaL_optnumber(S,1,0); u->o = (float)luaL_optnumber(S,2,0);
    luaL_getmetatable(S, "RBX.UDim"); lua_setmetatable(S, -2); return 1;
}
static UD* toud(lua_State* S, int i) { return (UD*)luaL_checkudata(S, i, "RBX.UDim"); }
static int ud_index(lua_State* S) {
    UD* u = toud(S,1); const char* k = luaL_checkstring(S,2);
    if (!strcmp(k,"Scale")) lua_pushnumber(S, u->s);
    else if (!strcmp(k,"Offset")) lua_pushnumber(S, u->o);
    else lua_pushnil(S);
    return 1;
}
struct UD2 { UD x, y; };
static UD2* toud2(lua_State* S, int i) { return (UD2*)luaL_checkudata(S, i, "RBX.UDim2"); }
static int ud2_push(lua_State* S, UD x, UD y) {
    UD2* u = (UD2*)lua_newuserdata(S, sizeof(UD2)); u->x = x; u->y = y;
    luaL_getmetatable(S, "RBX.UDim2"); lua_setmetatable(S, -2); return 1;
}
static int ud2_new(lua_State* S) {
    UD x = { (float)luaL_optnumber(S,1,0), (float)luaL_optnumber(S,2,0) };
    UD y = { (float)luaL_optnumber(S,3,0), (float)luaL_optnumber(S,4,0) };
    return ud2_push(S, x, y);
}
static int ud2_fromscale(lua_State* S) {
    UD x = { (float)luaL_optnumber(S,1,0), 0 }, y = { (float)luaL_optnumber(S,2,0), 0 };
    return ud2_push(S, x, y);
}
static int ud2_fromoffset(lua_State* S) {
    UD x = { 0, (float)luaL_optnumber(S,1,0) }, y = { 0, (float)luaL_optnumber(S,2,0) };
    return ud2_push(S, x, y);
}
static int ud2_index(lua_State* S) {
    UD2* u = toud2(S,1); const char* k = luaL_checkstring(S,2);
    if (!strcmp(k,"X")) { UD* d = (UD*)lua_newuserdata(S, sizeof(UD)); *d = u->x; luaL_getmetatable(S,"RBX.UDim"); lua_setmetatable(S,-2); return 1; }
    if (!strcmp(k,"Y")) { UD* d = (UD*)lua_newuserdata(S, sizeof(UD)); *d = u->y; luaL_getmetatable(S,"RBX.UDim"); lua_setmetatable(S,-2); return 1; }
    lua_pushnil(S); return 1;
}



// ---- sinais (gap medido: ESP do corpus para em players.PlayerAdded:Connect; RunService vinha nil)
// Disparam de verdade: PlayerAdded (jogador novo) e Heartbeat/RenderStepped/Stepped (por tick do
// scheduler). Outro nome recebe conexao valida que NAO dispara, com o nome no log (gap nomeado).
enum { SIG_PLAYERADDED = 0, SIG_HEARTBEAT, SIG_RENDERSTEPPED, SIG_STEPPED,
       SIG_PLAYERREMOVING, SIG_CHARACTERADDED, SIG_CHARACTERREMOVING, SIG_DIED,
       SIG_CHILDADDED, SIG_CHILDREMOVED, SIG_DESCENDANTADDED, SIG_DESCENDANTREMOVING,
       SIG_CHANGED, SIG_ANCESTRYCHANGED, SIG_TOUCHED, SIG_TOUCHEDENDED,
       SIG_INPUTBEGAN, SIG_INPUTCHANGED, SIG_INPUTENDED, SIG_ACTIVATED, SIG_TRIGGERED,
       SIG_DESTROYING, SIG_STATECHANGED, SIG__N };
static const char* SIG_NAMES[SIG__N] = {
    "PlayerAdded", "Heartbeat", "RenderStepped", "Stepped",
    "PlayerRemoving", "CharacterAdded", "CharacterRemoving", "Died",
    "ChildAdded", "ChildRemoved", "DescendantAdded", "DescendantRemoving",
    "Changed", "AncestryChanged", "Touched", "TouchedEnded",
    "InputBegan", "InputChanged", "InputEnded", "Activated", "Triggered",
    "Destroying", "StateChanged"
};
#define MAX_CONN 128
struct Conn { uint64_t owner; int ref; int dead; int sig; };
static Conn g_conn[MAX_CONN];
static int  g_nconn = 0;
static lua_State* g_sigL = NULL;
static uint64_t g_seen[MAX_CONN];
static int  g_nseen = 0;

static int sig_index_of(const char* k) {
    for (int i = 0; i < SIG__N; i++) if (!strcmp(k, SIG_NAMES[i])) return i;
    return -1;
}
static int conn_disconnect(lua_State* S);
static int conn_add(lua_State* S, uint64_t owner, const char* name, int fnidx);
static int sig_connect_impl(lua_State* S);
static int sig_wait(lua_State* S);

static int sig_push(lua_State* S, uint64_t owner, const char* name) {
    lua_newtable(S);
    lua_pushnumber(S, (double)owner); lua_setfield(S, -2, "__va");
    lua_pushstring(S, name);          lua_setfield(S, -2, "__name");
    luaL_getmetatable(S, "RBX.Signal"); lua_setmetatable(S, -2);
    return 1;
}
static int conn_push(lua_State* S, int ref) {
    lua_newtable(S);
    lua_pushinteger(S, ref); lua_setfield(S, -2, "__ref");
    luaL_getmetatable(S, "RBX.Connection"); lua_setmetatable(S, -2);
    return 1;
}
static int conn_disconnect(lua_State* S) {
    lua_getfield(S, 1, "__ref"); int ref = (int)lua_tointeger(S, -1); lua_pop(S, 1);
    for (int i = 0; i < g_nconn; i++) if (g_conn[i].ref == ref) g_conn[i].dead = 1;
    lua_pushboolean(S, 1);
    return 1;
}
static int conn_index(lua_State* S) {
    const char* k = luaL_checkstring(S, 2);
    if (!strcmp(k, "Disconnect") || !strcmp(k, "disconnect")) { lua_pushcfunction(S, conn_disconnect); return 1; }
    if (!strcmp(k, "Connected")) { lua_pushboolean(S, 1); return 1; }
    lua_pushnil(S);
    return 1;
}
static int sig_connect_impl(lua_State* S) {
    lua_getfield(S, 1, "__va");   uint64_t va = (uint64_t)lua_tonumber(S, -1); lua_pop(S, 1);
    lua_getfield(S, 1, "__name"); const char* nm = lua_tostring(S, -1);        lua_pop(S, 1);
    return conn_add(S, va, nm ? nm : "", 2);
}
static int sig_wait(lua_State* S) {
    lua_getfield(S, 1, "__name"); const char* nm = lua_tostring(S, -1); lua_pop(S, 1);
    rbx::log("[gap] %s:Wait() nao implementado; use :Connect", nm ? nm : "?");
    lua_pushnil(S);
    return 1;
}
static void sig_fire(lua_State* S, int ref, uint64_t arg_inst, int has_arg) {
    rbx::push_ref_value(S, ref);
    if (!lua_isfunction(S, -1)) { lua_pop(S, 1); return; }
    if (has_arg) pushinst(S, arg_inst);
    if (lua_pcall(S, has_arg ? 1 : 0, 0, 0) != 0) {
        const char* er = lua_tostring(S, -1);
        // limite: um erro por frame inundava o log (medido: centenas de linhas iguais).
        // Registra a 1a ocorrencia de cada mensagem e depois a cada 120 falhas.
        static char last[192] = {0};
        static int same = 0;
        if (!er) er = "?";
        if (strncmp(last, er, sizeof(last) - 1) != 0) {
            strncpy_s(last, sizeof(last), er, _TRUNCATE);
            same = 0;
            rbx::log("[erro] sinal: %s", er);
        } else if (++same % 120 == 0) {
            rbx::log("[erro] sinal (x%d): %s", same + 1, er);
        }
        lua_pop(S, 1);
    }
}
static void instance_pump(void) {
    lua_State* S = g_sigL;
    if (!S || !attached()) return;
    for (int i = 0; i < g_nconn; i++) {
        if (g_conn[i].dead) continue;
        if (g_conn[i].sig == SIG_HEARTBEAT || g_conn[i].sig == SIG_RENDERSTEPPED || g_conn[i].sig == SIG_STEPPED)
            sig_fire(S, g_conn[i].ref, 0, 0);
    }
    for (int i = 0; i < g_nconn; i++) {
        if (g_conn[i].dead || g_conn[i].sig != SIG_PLAYERADDED) continue;
        uint64_t svc = g_conn[i].owner;
        char cn[64] = {0};
        if (!classname_of(svc, cn, sizeof(cn)) || _stricmp(cn, "Players")) continue;
        uint64_t arr = r64(svc + OFF_INST_CHILDREN);
        if (!is_ptr(arr)) continue;
        uint64_t st = 0, en = 0;
        mem_read(arr, &st, 8); mem_read(arr + 8, &en, 8);
        if (!is_ptr(st) || !is_ptr(en) || en <= st) continue;
        uint64_t n = (en - st) / 8; if (n > 128) n = 128;
        for (uint64_t j = 0; j < n; j++) {
            uint64_t c = r64(st + j * 8);
            if (!is_ptr(c)) continue;
            char pc[64] = {0};
            if (!classname_of(c, pc, sizeof(pc)) || _stricmp(pc, "Player")) continue;
            int seen = 0;
            for (int k2 = 0; k2 < g_nseen; k2++) if (g_seen[k2] == c) { seen = 1; break; }
            if (seen) continue;
            if (g_nseen < MAX_CONN) g_seen[g_nseen++] = c;
            sig_fire(S, g_conn[i].ref, c, 1);
        }
    }
}


// ---- BindToRenderStep / UnbindFromRenderStep + Enum sintetico (gaps medidos no ESP do corpus) ----
static int inst_getpropchanged(lua_State* S) {   // (propriedade) -> sinal Changed nomeado
    const char* p = luaL_checkstring(S, 2);
    RInst* r = (RInst*)luaL_checkudata(S, 1, "RBX.Instance");
    rbx::log("[gap] GetPropertyChangedSignal(%s): devolve sinal Changed (nao dispara)", p);
    return sig_push(S, r->va, "Changed");
}

static int conn_add(lua_State* S, uint64_t owner, const char* name, int fnidx) {
    if (!lua_isfunction(S, fnidx)) return RBX_ERR(S, "Connect espera uma funcao");
    if (!attached()) return RBX_ERR(S, "%s exige canal de jogo aberto", name);
    int sig = sig_index_of(name);
    if (g_nconn >= MAX_CONN) return RBX_ERR(S, "Connect: limite de %d conexoes", MAX_CONN);
    lua_pushvalue(S, fnidx); int ref = lua_ref(S, -1); lua_pop(S, 1);
    g_conn[g_nconn].owner = owner; g_conn[g_nconn].ref = ref; g_conn[g_nconn].dead = 0;
    g_conn[g_nconn].sig = sig; g_nconn++;
    return conn_push(S, ref);
}
static int rs_bind(lua_State* S) {          // self, nome, prioridade, funcao
    return conn_add(S, instance_va(S, 1), "RenderStepped", 4);
}
static int rs_unbind(lua_State* S) {        // self, nome -> desliga todas as conexoes do dono
    uint64_t ova = instance_va(S, 1);
    for (int i = 0; i < g_nconn; i++) if (g_conn[i].owner == ova) g_conn[i].dead = 1;
    lua_pushnil(S);
    return 1;
}
static int g_enum_seq = 0;
static int enum_item_index(lua_State* S) {  // Enum.<X>.<Y> -> {Name=Y, Value=n}
    const char* k = luaL_checkstring(S, 2);
    lua_newtable(S);
    lua_pushstring(S, k);       lua_setfield(S, -2, "Name");
    lua_pushstring(S, k);       lua_setfield(S, -2, "EnumType");
    lua_pushinteger(S, ++g_enum_seq); lua_setfield(S, -2, "Value");
    return 1;
}
static int enum_index(lua_State* S) {       // Enum.<X> -> tabela (criada sob demanda)
    const char* k = luaL_checkstring(S, 2);
    static char seen[32][48]; static int nseen = 0;
    int known = 0;
    for (int i = 0; i < nseen; i++) if (!strcmp(seen[i], k)) { known = 1; break; }
    if (!known && nseen < 32) {
        strncpy_s(seen[nseen++], sizeof(seen[0]), k, _TRUNCATE);
        rbx::log("[gap] Enum.%s: valores sinteticos (so .Value numerico e .Name)", k);
    }
    lua_newtable(S);
    lua_newtable(S);
    lua_pushcfunction(S, enum_item_index); lua_setfield(S, -2, "__index");
    lua_setmetatable(S, -2);
    return 1;
}


void register_aux_values(lua_State* S) {
    luaL_newmetatable(S, "RBX.Rect");
    lua_pushcfunction(S, rt_index);    lua_setfield(S, -2, "__index");
    lua_pushcfunction(S, rt_tostring); lua_setfield(S, -2, "__tostring");
    lua_pushstring(S, "Rect");        lua_setfield(S, -2, "__type");
    lua_pop(S, 1);
    lua_newtable(S);
    lua_pushcfunction(S, rt_new); lua_setfield(S, -2, "new");
    lua_setglobal(S, "Rect");
    luaL_newmetatable(S, "RBX.UDim");
    lua_pushcfunction(S, ud_index); lua_setfield(S, -2, "__index");
    lua_pop(S, 1);
    lua_newtable(S);
    lua_pushcfunction(S, ud_new); lua_setfield(S, -2, "new");
    lua_setglobal(S, "UDim");
    luaL_newmetatable(S, "RBX.UDim2");
    lua_pushcfunction(S, ud2_index); lua_setfield(S, -2, "__index");
    lua_pop(S, 1);
    lua_newtable(S);
    lua_pushcfunction(S, ud2_new);       lua_setfield(S, -2, "new");
    lua_pushcfunction(S, ud2_fromscale); lua_setfield(S, -2, "fromScale");
    lua_pushcfunction(S, ud2_fromoffset);lua_setfield(S, -2, "fromOffset");
    lua_setglobal(S, "UDim2");
}

void register_color3(lua_State* S) {
    luaL_newmetatable(S, "RBX.Color3");
    lua_pushcfunction(S, c3_index);    lua_setfield(S, -2, "__index");
    lua_pushcfunction(S, c3_tostring); lua_setfield(S, -2, "__tostring");
    lua_pushcfunction(S, c3_eq);       lua_setfield(S, -2, "__eq");
    lua_pushstring(S, "Color3");      lua_setfield(S, -2, "__type");
    lua_pop(S, 1);
    lua_newtable(S);
    lua_pushcfunction(S, c3_new);     lua_setfield(S, -2, "new");
    lua_pushcfunction(S, c3_fromrgb); lua_setfield(S, -2, "fromRGB");
    lua_pushcfunction(S, c3_fromhsv); lua_setfield(S, -2, "fromHSV");
    lua_setglobal(S, "Color3");
}

void register_vector3(lua_State* S) {
    luaL_newmetatable(S, "RBX.Vector3");
    lua_pushcfunction(S, v3_index);    lua_setfield(S, -2, "__index");
    lua_pushcfunction(S, v3_tostring); lua_setfield(S, -2, "__tostring");
    lua_pushcfunction(S, v3_add);      lua_setfield(S, -2, "__add");
    lua_pushcfunction(S, v3_sub);      lua_setfield(S, -2, "__sub");
    lua_pushcfunction(S, v3_mul);      lua_setfield(S, -2, "__mul");
    lua_pop(S, 1);
    lua_newtable(S);
    lua_pushcfunction(S, v3_new); lua_setfield(S, -2, "new");
    lua_setglobal(S, "Vector3");
}


int read_msvc_str(uint64_t addr, char* out, int maxn) {
    char buf[32] = {0};
    if (!mem_read(addr, buf, 32)) return 0;
    uint64_t ptr = *(uint64_t*)buf, len = *(uint64_t*)(buf+16), cap = *(uint64_t*)(buf+24);
    if (len == 0 || len > 256) return 0;
    if (cap >= 16) {
        if (!is_ptr(ptr) || !mem_read(ptr, out, (uint32_t)(len < (uint64_t)(maxn-1) ? len : (uint64_t)(maxn-1)))) return 0;
    } else memcpy(out, buf, (size_t)(len < 31 ? len : 31));
    out[len < (uint64_t)(maxn-1) ? len : (maxn-1)] = 0;
    return 1;
}
static int rstr(uint64_t a, char* o, int n) { return read_msvc_str(a, o, n); }
static int rname(uint64_t inst, char* out, int maxn) {
    uint64_t nc = r64(inst + OFF_INST_NAME);
    return is_ptr(nc) ? rstr(nc, out, maxn) : 0;
}
// compara nomes ignorando espacos e caixa ("Run Service" == "RunService")
int name_loose_eq(const char* a, const char* b) {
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
uint64_t find_child_by_class(uint64_t parent, const char* cls) {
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

uint64_t find_child(uint64_t parent, const char* name) {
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
int classname_of(uint64_t inst, char* out, int maxn) {
    uint64_t cd = r64(inst + OFF_INST_CLASSDESC);
    if (!is_ptr(cd)) return 0;
    uint64_t cn = r64(cd + OFF_CLASSDESC_NAME);
    if (!is_ptr(cn)) return 0;
    return rstr(cn, out, maxn);
}
// ---- Instance ----
int push_instance(lua_State* S, uint64_t va) {
    if (!is_ptr(va)) { lua_pushnil(S); return 1; }
    RInst* r = (RInst*)lua_newuserdata(S, sizeof(RInst));
    r->va = va;
    luaL_getmetatable(S, "RBX.Instance"); lua_setmetatable(S, -2);
    return 1;
}
uint64_t instance_va(lua_State* S, int i) { RInst* r = (RInst*)luaL_checkudata(S, i, "RBX.Instance"); return r->va; }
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
    rbx::log("[inst] chamada de metodo ausente: ");
    rbx::log(k ? k : "?");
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
        rbx::log(msg);
        return (luaL_error(S, "Instance.new indisponivel neste desenho (in-process): %s", cls), 0);
    }

    static int l_getobjects(lua_State* S) {
        const char* asset = first_string_arg(S);
        char msg[192];
        _snprintf_s(msg, sizeof(msg), _TRUNCATE,
                    "[gap] game:GetObjects(%s) indisponivel: requer instanciacao de asset no cliente", asset);
        rbx::log(msg);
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
// ---- Players: GetPlayers / GetPlayerFromCharacter (gap medido: ESP do corpus falhava em
// "attempt to call missing method 'GetPlayers' of Instance") ----
static void push_players_table(lua_State* S, uint64_t svc) {
    lua_newtable(S);
    uint64_t arr = r64(svc + OFF_INST_CHILDREN);
    if (!mem_read(svc + OFF_INST_CHILDREN, &arr, 8) || !is_ptr(arr)) return;
    uint64_t s = 0, e = 0;
    mem_read(arr, &s, 8); mem_read(arr + 8, &e, 8);
    if (!is_ptr(s) || !is_ptr(e) || e <= s) return;
    uint64_t n = (e - s) / 8; if (n > 256) n = 256;
    int idx = 1;
    for (uint64_t i = 0; i < n; i++) {
        uint64_t c = r64(s + i * 8);
        if (!is_ptr(c)) continue;
        char cn[64] = {0};
        if (!classname_of(c, cn, sizeof(cn)) || _stricmp(cn, "Player")) continue;
        lua_pushinteger(S, idx++);
        pushinst(S, c);
        lua_settable(S, -3);
    }
}
static int inst_getplayers(lua_State* S) {
    RInst* r = toinst(S, 1);
    push_players_table(S, r->va);
    return 1;
}
static int inst_getplayerfromchar(lua_State* S) {
    RInst* r = toinst(S, 1);
    RInst* ch = toinst(S, 2);
    uint64_t arr = r64(r->va + OFF_INST_CHILDREN);
    if (!is_ptr(arr)) { lua_pushnil(S); return 1; }
    uint64_t st = 0, en = 0;
    mem_read(arr, &st, 8); mem_read(arr + 8, &en, 8);
    if (!is_ptr(st) || !is_ptr(en) || en <= st) { lua_pushnil(S); return 1; }
    uint64_t n = (en - st) / 8; if (n > 256) n = 256;
    for (uint64_t i = 0; i < n; i++) {
        uint64_t c = r64(st + i * 8);
        if (!is_ptr(c)) continue;
        char cn[64] = {0};
        if (!classname_of(c, cn, sizeof(cn)) || _stricmp(cn, "Player")) continue;
        if (r64(c + OFF_PLAYER_CHAR) == ch->va) { pushinst(S, c); return 1; }
    }
    lua_pushnil(S);
    return 1;
}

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
    // v1.21: os sinais que a PONTE implementa vem DELA (senao o registrador do mod_instance cria um
    // sinal proprio e o dispatcher da Ponte nunca ve o handler: medido, connects=0 com handler rodando).
    {   char cls_here[64] = {0};
        if (classname_of(r->va, cls_here, sizeof(cls_here)) &&
            rbx_bridge_signal_proxy(S, r->va, cls_here, k)) return 1;
        // v1.58: nao estava na lista de sinais da Ponte -> evento generico (MessageOut, InputBegan...,
        // com Connect/Once/Disconnect). Medido: LogService.MessageOut era nil em objeto vivo.
        if (bridge_event_signal(S, r->va, k)) return 1;
    }
    { int si = sig_index_of(k); if (si >= 0) return sig_push(S, r->va, SIG_NAMES[si]); }
    if (!strcmp(k, "GetPropertyChangedSignal")) { lua_pushcfunction(S, inst_getpropchanged); return 1; }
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
        if (!strcmp(k, "BindToRenderStep"))   { lua_pushcfunction(S, rs_bind);   return 1; }
        if (!strcmp(k, "UnbindFromRenderStep")){ lua_pushcfunction(S, rs_unbind); return 1; }
    }

    if (!_stricmp(cls, "Players")) {
        if (!strcmp(k, "GetPlayers"))            { lua_pushcfunction(S, inst_getplayers); return 1; }
        if (!strcmp(k, "GetPlayerFromCharacter")){ lua_pushcfunction(S, inst_getplayerfromchar); return 1; }
        if (!strcmp(k, "LocalPlayer"))          { return pushinst(S, r64(r->va + OFF_PLAYERS_LOCAL)); }
    }
    if (!_stricmp(cls, "CollectionService")) {
        if (!strcmp(k,"AddTag"))     { lua_pushcfunction(S, cs_addtag);     return 1; }
        if (!strcmp(k,"GetTagged"))  { lua_pushcfunction(S, cs_gettagged);  return 1; }
        if (!strcmp(k,"RemoveTag"))  { lua_pushcfunction(S, cs_removetag);  return 1; }
        if (!strcmp(k,"GetTags"))    { lua_pushcfunction(S, cs_gettags);    return 1; }
        if (!strcmp(k,"HasTag"))     { lua_pushcfunction(S, cs_hastag);     return 1; }
    }
    if (!_stricmp(cls, "Camera")) {
        if (!strcmp(k,"WorldToViewportPoint") || !strcmp(k,"WorldToScreenPoint")) { lua_pushcfunction(S, cam_wtvp); return 1; }
        if (!strcmp(k,"Position")) { float p[3]={0,0,0}; mem_read(r->va + OFF_CAM_POS, p, 12);
            V3* v=(V3*)lua_newuserdata(S,sizeof(V3)); v->x=p[0]; v->y=p[1]; v->z=p[2];
            luaL_getmetatable(S,"RBX.Vector3"); lua_setmetatable(S,-2); return 1; }
        if (!strcmp(k,"ViewportSize")) { float p[2]={0,0}; mem_read(r->va + OFF_CAM_VIEWPORTSIZE, p, 8); return v2_push(S, p[0], p[1]); }
        if (!strcmp(k,"FieldOfView")) { lua_pushnumber(S, rf(r->va + OFF_CAM_FOV) * 57.29577951308232); return 1; }  // engine guarda radianos; API expoe GRAUS
        if (!strcmp(k,"CFrame")) { float p[3]={0,0,0}; mem_read(r->va + OFF_CAM_POS, p, 12); return cf_push(S, p[0], p[1], p[2]); }
    }
    if (!_stricmp(cls, "Model") || !_stricmp(cls, "Tool") || !_stricmp(cls, "Accessory")) {
        if (!strcmp(k,"GetModelCFrame") || !strcmp(k,"GetPivot")) { lua_pushcfunction(S, inst_getmodelcframe); return 1; }
        if (!strcmp(k,"PrimaryPart")) { return pushinst(S, r64(r->va + OFF_MODEL_PRIMARY)); }
    }
    if (!strcmp(k, "CurrentCamera")) { return pushinst(S, r64(r->va + OFF_WS_CAMERA)); }
    if (!_stricmp(cls, "Player")) {
        if (!strcmp(k, "UserId")) { lua_pushnumber(S, (double)r64(r->va + OFF_PLAYER_USERID)); return 1; }
        if (!strcmp(k, "TeamColor")) { return bc_push(S, (uint32_t)r32(r->va + OFF_PLAYER_TEAMCOLOR)); }
        if (!strcmp(k, "Team")) { return pushinst(S, r64(r->va + OFF_PLAYER_TEAM)); }
        if (!strcmp(k, "DisplayName")) { char d[64]={0}; rstr(r->va + OFF_PLAYER_DISPNAME, d, sizeof(d)); lua_pushstring(S, d); return 1; }
        if (!strcmp(k, "Character")) { return pushinst(S, r64(r->va + OFF_PLAYER_CHAR)); }
        if (!strcmp(k, "Team")) { return pushinst(S, r64(r->va + OFF_PLAYER_TEAM)); }
    }
    if (!_stricmp(cls, "DataModel")) {
        if (!strcmp(k, "PlaceId")) { lua_pushnumber(S, (double)r64(r->va + OFF_DM_PLACEID)); return 1; }
        if (!strcmp(k, "JobId")) { char j[80]={0}; rstr(r->va + OFF_DM_JOBID, j, sizeof(j)); lua_pushstring(S, j); return 1; }
        if (!strcmp(k, "Workspace") || !strcmp(k, "workspace")) { return pushinst(S, r64(r->va + OFF_DM_WORKSPACE)); }
    }
    if (!strcmp(k, "Visible")) { uint8_t v = 0; mem_read(r->va + OFF_GUI_VISIBLE, &v, 1); lua_pushboolean(S, v); return 1; }
    if (!strcmp(k, "CFrame")) {                       // v1.15: BasePart — 9 floats de rotacao + 3 de posicao
        uint64_t prim = r64(r->va + OFF_PART_PRIM);
        if (is_ptr(prim)) {
            float cf[12]; cf_ident12(cf);
            if (mem_read(prim + OFF_PRIM_ROT, cf, 36) && mem_read(prim + OFF_PRIM_POS, cf + 9, 12))
                return cf_push12(S, cf);
        }
        lua_pushnil(S);
        return 1;
    }
    if (!strcmp(k, "Position")) {
        uint64_t prim = r64(r->va + OFF_PART_PRIM);
        float p[3] = {0}; if (is_ptr(prim)) mem_read(prim + OFF_PRIM_POS, p, 12);
        V3* v = (V3*)lua_newuserdata(S, sizeof(V3)); v->x = p[0]; v->y = p[1]; v->z = p[2];
        luaL_getmetatable(S, "RBX.Vector3"); lua_setmetatable(S, -2);
        return 1;
    }
    if (!strcmp(k, "Velocity")) {
        uint64_t prim = r64(r->va + OFF_PART_PRIM);
        float p[3] = {0}; if (is_ptr(prim)) mem_read(prim + OFF_PRIM_VEL, p, 12);
        V3* v = (V3*)lua_newuserdata(S, sizeof(V3)); v->x = p[0]; v->y = p[1]; v->z = p[2];
        luaL_getmetatable(S, "RBX.Vector3"); lua_setmetatable(S, -2);
        return 1;
    }
    if (!strcmp(k, "Size")) {
        uint64_t prim = r64(r->va + OFF_PART_PRIM);
        float p[3] = {0}; if (is_ptr(prim)) mem_read(prim + OFF_PRIM_SIZE, p, 12);
        V3* v = (V3*)lua_newuserdata(S, sizeof(V3)); v->x = p[0]; v->y = p[1]; v->z = p[2];
        luaL_getmetatable(S, "RBX.Vector3"); lua_setmetatable(S, -2);
        return 1;
    }
    if (!strcmp(k, "CollisionFlags")) {
        uint64_t prim = r64(r->va + OFF_PART_PRIM);
        uint8_t f = 0; if (is_ptr(prim)) mem_read(prim + OFF_PRIM_FLAGS, &f, 1);
        lua_pushinteger(S, f);
        return 1;
    }
    if (!strcmp(k, "Enabled")) { uint8_t v = 0; mem_read(r->va + OFF_GUI_ENABLED, &v, 1); lua_pushboolean(S, v); return 1; }
    if (!strcmp(k, "AbsolutePosition")) {
        float p[2] = {0}; mem_read(r->va + OFF_GUI_ABSPOS, p, 8);
        V2* v = (V2*)lua_newuserdata(S, sizeof(V2)); v->x = p[0]; v->y = p[1];
        luaL_getmetatable(S, "RBX.Vector2"); lua_setmetatable(S, -2);
        return 1;
    }
    if (!strcmp(k, "AbsoluteSize")) {
        float p[2] = {0}; mem_read(r->va + OFF_GUI_ABSSIZE, p, 8);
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
            float p[3] = {0}; mem_read(prim + OFF_PRIM_POS, p, 12);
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
        mem_read(r->va + OFF_CAM_VIEWPORT, vs, 8);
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
// comparacao de metatable sem luaL_testudata (nao existe no Luau): tolerante a outro userdata
static int ud_is(lua_State* S, int i, const char* tname) {
    if (lua_type(S, i) != LUA_TUSERDATA) return 0;
    if (!lua_getmetatable(S, i)) return 0;
    luaL_getmetatable(S, tname);
    int eq = lua_rawequal(S, -1, -2);
    lua_pop(S, 2);
    return eq;
}

static int inst_newindex(lua_State* S) {
    RInst* r = toinst(S, 1);
    const char* k = luaL_checkstring(S, 2);
    char cls[64] = {0};
    classname_of(r->va, cls, sizeof(cls));
    if (!_stricmp(cls, "Humanoid")) {
        if (!strcmp(k, "WalkSpeed")) { float v=(float)luaL_checknumber(S,3); mem_write(r->va + OFF_HUM_WALKSPEED, &v, 4); mem_write(r->va + OFF_HUM_WSCHECK, &v, 4); return 0; }
        if (!strcmp(k, "JumpPower")) { float v=(float)luaL_checknumber(S,3); mem_write(r->va + OFF_HUM_JUMPPOWER, &v, 4); return 0; }
        if (!strcmp(k, "Health")) { float v=(float)luaL_checknumber(S,3); mem_write(r->va + OFF_HUM_HEALTH, &v, 4); return 0; }
    }
    // v1.13: CFrame e' VALUE TYPE no script, mas o engine NAO tem "objeto CFrame": ele guarda 12 floats
    // contiguos (9 de rotacao + 3 de posicao) no primitivo da BasePart (ou a posicao da Camera no
    // offset dela). Entao `part.CFrame = cf` e' escrita NESSES CAMPOS do objeto vivo, com READBACK
    // para saber o que o motor aceitou. O caminho e' o MESMO do hv1.bridge.set_cframe (um dono so').
    if (!strcmp(k, "CFrame")) {
        if (ud_is(S, 3, "RBX.CFrame") || ud_is(S, 3, "RBX.Vector3")) {
            float cf[12];
            if (!cf_from_ud(S, 3, cf)) {                 // Vector3 -> posicao com rotacao identidade
                V3* v = tov3(S, 3);
                cf_ident12(cf);
                cf[9] = v->x; cf[10] = v->y; cf[11] = v->z;
            }
            float rb[12] = {0};
            const char* mode = "?";
            int ok = bridge_write_live_cframe(r->va, cf, rb, &mode);
            log("CFRAME_BRIDGE: target=%.1f,%.1f,%.1f rot=[%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f] (assign em %s/%s), remote_ref=0x%llX, write_ok=%s, readback=%s",
                cf[9], cf[10], cf[11], cf[0], cf[1], cf[2], cf[3], cf[4], cf[5], cf[6], cf[7], cf[8],
                cls, mode, (unsigned long long)r->va, ok ? "true" : "false",
                ok ? "ok" : "FAIL");
            lua_pushboolean(S, ok);
            return 1;
        }
        return 0;
    }
    if (!strcmp(k, "Position")) {
        V3* v = tov3(S, 3);
        uint64_t prim = r64(r->va + OFF_PART_PRIM);
        if (is_ptr(prim)) {
            float p[3] = {v->x, v->y, v->z};
            int w = mem_write(prim + OFF_PRIM_POS, p, 12);
            float rb[3] = {0};
            int rd = mem_read(prim + OFF_PRIM_POS, rb, 12);
            int ok = (w && rd && rb[0] == p[0] && rb[1] == p[1] && rb[2] == p[2]);
            log("CFRAME_BRIDGE: target=%.1f,%.1f,%.1f (assign .Position), remote_ref=0x%llX, write_ok=%s, readback=%s",
                p[0], p[1], p[2], (unsigned long long)r->va, w ? "true" : "false", ok ? "ok" : "FAIL");
        }
        return 0;
    }
    if (!strcmp(k, "Velocity") || !strcmp(k, "AssemblyLinearVelocity")) {
        V3* v = tov3(S, 3);
        uint64_t prim = r64(r->va + OFF_PART_PRIM);
        if (is_ptr(prim)) { float p[3] = {v->x, v->y, v->z}; mem_write(prim + 0xe0, p, 12); }
        return 0;
    }
    if (!strcmp(k, "Size")) {
        V3* v = tov3(S, 3);
        uint64_t prim = r64(r->va + OFF_PART_PRIM);
        if (is_ptr(prim)) { float p[3] = {v->x, v->y, v->z}; mem_write(prim + 0x1c4, p, 12); }
        return 0;
    }
    if (!strcmp(k, "CollisionFlags")) {
        uint64_t prim = r64(r->va + OFF_PART_PRIM);
        if (is_ptr(prim)) { uint8_t f = (uint8_t)luaL_checkinteger(S, 3); mem_write(prim + 0x1be, &f, 1); }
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
    // RunService: era devolvido o proxy __HV2_RUNSVC do compat (tabela, sem BindToRenderStep).
    // Agora a propria camada de instancia serve os sinais (Heartbeat/RenderStepped/Stepped/
    // BindToRenderStep) -> uma dona so (medido: ESP do corpus parava em BindToRenderStep).
    (void)0;
    uint64_t svc = find_child(dm, name);
    if (!is_ptr(svc)) svc = find_child_by_class(dm, name);   // "Run Service" atende "RunService"
    if (!is_ptr(svc) && name_loose_eq(name, "Workspace")) svc = r64(dm + OFF_DM_WORKSPACE);
    if (!is_ptr(svc)) {
        char msg[128];
        _snprintf_s(msg, sizeof(msg), _TRUNCATE, "[svc] GetService(%s) nao encontrado na arvore", name);
        rbx::log(msg);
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
    if (total >= cap) { rbx::log("[http] resposta truncada em 8 MiB"); }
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

// ---- registro (dono unico dos globais game/workspace/Instance) ----
// ---- Vector2: o modulo criava userdata "RBX.Vector2" mas NUNCA registrava a metatable nem o
// global (defeito medido: Vector2.new era nil e os Vector2 de GUI vinham sem metatable) ----
static V2* tov2(lua_State* S, int i) { return (V2*)luaL_checkudata(S, i, "RBX.Vector2"); }
static int v2_push(lua_State* S, float x, float y) {
    V2* v = (V2*)lua_newuserdata(S, sizeof(V2)); v->x = x; v->y = y;
    luaL_getmetatable(S, "RBX.Vector2"); lua_setmetatable(S, -2);
    return 1;
}
static int v2_new(lua_State* S) {
    return v2_push(S, (float)luaL_optnumber(S,1,0), (float)luaL_optnumber(S,2,0));
}
static int v2_index(lua_State* S) {
    V2* v = tov2(S,1); const char* k = luaL_checkstring(S,2);
    if (!strcmp(k,"X")) lua_pushnumber(S, v->x);
    else if (!strcmp(k,"Y")) lua_pushnumber(S, v->y);
    else if (!strcmp(k,"Magnitude")) lua_pushnumber(S, sqrt(v->x*v->x + v->y*v->y));
    else lua_pushnil(S);
    return 1;
}
static int v2_tostring(lua_State* S) { V2* v = tov2(S,1); lua_pushfstring(S, "%f, %f", v->x, v->y); return 1; }

// ---- CFrame (v1.15: VALUE TYPE COMPLETO — 12 floats: 9 de rotacao + 3 de posicao) ----
// O layout e' o do primitivo do engine (OFF_PRIM_ROT = 9 floats row-major, OFF_PRIM_POS = 3 floats).
// Antes desta versao o shim guardava SO posicao e a escrita zerava a rotacao em identidade — medido no
// Grim: `CFrame.Angles` era nil e `hrp.CFrame = newCF` perdia a rotacao.
struct CF { float m[12]; };                    // m[0..8] rotacao (row-major), m[9..11] posicao
static int g_cframe_warned = 0;
static CF* tocf(lua_State* S, int i) { return (CF*)luaL_checkudata(S, i, "RBX.CFrame"); }
static int cf_push12(lua_State* S, const float cf[12]) {
    CF* c = (CF*)lua_newuserdata(S, sizeof(CF));
    memcpy(c->m, cf, sizeof(c->m));
    luaL_getmetatable(S, "RBX.CFrame"); lua_setmetatable(S, -2);
    return 1;
}
static void cf_ident12(float cf[12]) {
    static const float id[12] = {1,0,0, 0,1,0, 0,0,1, 0,0,0};
    memcpy(cf, id, sizeof(id));
}
static int cf_push(lua_State* S, float x, float y, float z) {
    float cf[12]; cf_ident12(cf); cf[9] = x; cf[10] = y; cf[11] = z;
    if (!g_cframe_warned) { g_cframe_warned = 1; rbx::log("[gap] CFrame.new(x,y,z) sem rotacao: identidade explicita (use CFrame.Angles)"); }
    return cf_push12(S, cf);
}
// extrai os 12 floats de um userdata RBX.CFrame (0 quando o valor nao e' CFrame)
static int cf_from_ud(lua_State* S, int i, float cf[12]) {
    if (!ud_is(S, i, "RBX.CFrame")) return 0;
    memcpy(cf, tocf(S, i)->m, sizeof(float) * 12);
    return 1;
}
// rotacao: row-major do engine == (Right, Up, -Look) por coluna
static void cf_axes(const float cf[12], float right[3], float up[3], float look[3]) {
    right[0] = cf[0]; right[1] = cf[3]; right[2] = cf[6];
    up[0]    = cf[1]; up[1]    = cf[4]; up[2]    = cf[7];
    look[0]  = -cf[2]; look[1] = -cf[5]; look[2] = -cf[8];
}
static void cf_mul3(const float a[9], const float b[9], float out[9]) {
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 3; c++)
            out[r * 3 + c] = a[r * 3 + 0] * b[0 + c] + a[r * 3 + 1] * b[3 + c] + a[r * 3 + 2] * b[6 + c];
}
static int cf_new(lua_State* S) {
    int n = lua_gettop(S);
    if (lua_type(S, 1) == LUA_TUSERDATA) { V3* v = (V3*)luaL_checkudata(S, 1, "RBX.Vector3"); return cf_push(S, v->x, v->y, v->z); }
    float cf[12]; cf_ident12(cf);
    if (n >= 12) {                                  // CFrame.new(x,y,z, r00..r22) — forma completa do engine
        cf[9] = (float)luaL_checknumber(S, 1); cf[10] = (float)luaL_checknumber(S, 2); cf[11] = (float)luaL_checknumber(S, 3);
        for (int i = 0; i < 9; i++) cf[i] = (float)luaL_checknumber(S, 4 + i);
    } else {
        cf[9]  = (float)luaL_optnumber(S, 1, 0);
        cf[10] = (float)luaL_optnumber(S, 2, 0);
        cf[11] = (float)luaL_optnumber(S, 3, 0);
    }
    return cf_push12(S, cf);
}
// CFrame.Angles(rx, ry, rz) = Rx * Ry * Rz (convencao do Roblox)
static int cf_angles(lua_State* S) {
    float x = (float)luaL_optnumber(S, 1, 0), y = (float)luaL_optnumber(S, 2, 0), z = (float)luaL_optnumber(S, 3, 0);
    float cx = cosf(x), sx = sinf(x), cy = cosf(y), sy = sinf(y), cz = cosf(z), sz = sinf(z);
    float Rx[9] = {1,0,0, 0,cx,-sx, 0,sx,cx};
    float Ry[9] = {cy,0,sy, 0,1,0, -sy,0,cy};
    float Rz[9] = {cz,-sz,0, sz,cz,0, 0,0,1};
    float t[9], r[9];
    cf_mul3(Rx, Ry, t);
    cf_mul3(t, Rz, r);
    float cf[12]; cf_ident12(cf);
    for (int i = 0; i < 9; i++) cf[i] = r[i];
    return cf_push12(S, cf);
}
// ---- v1.16: algebra de CFrame (aimbot/camera lock) ----
// Rotation.isso tudo opera sobre a MESMA representacao do primitivo: m[0..8] row-major (colunas = Right,
// Up, Back=-Look) e m[9..11] posicao. Nada aqui guarda estado alem do proprio userdata.
static void cf_norm3(float v[3]) {
    float n = sqrtf(v[0]*v[0] + v[1]*v[1] + v[2]*v[2]);
    if (n > 1e-20f) { v[0] /= n; v[1] /= n; v[2] /= n; }
}
static void cf_cross3(const float a[3], const float b[3], float out[3]) {
    out[0] = a[1]*b[2] - a[2]*b[1];
    out[1] = a[2]*b[0] - a[0]*b[2];
    out[2] = a[0]*b[1] - a[1]*b[0];
}
static void cf_dot3(const float a[3], const float b[3], float* out) { *out = a[0]*b[0] + a[1]*b[1] + a[2]*b[2]; }
static void cf_vec3(const float p[3], const float q[3], float out[3]) { out[0]=p[0]-q[0]; out[1]=p[1]-q[1]; out[2]=p[2]-q[2]; }
// CFrame.lookAt(pos, alvo [, up]) — alinha -Z (LookVector) com (alvo - pos)
// v1.17: base ORTONORMAL por Gram-Schmidt e politica para o caso DEGENERADO (visao paralela ao up): o
// up de referencia e' trocado por outro eixo (Y -> Z -> X) em vez de cair num "right fixo" arbitrario.
static int cf_lookat(lua_State* S) {
    V3* pos = tov3(S, 1);
    V3* tgt = tov3(S, 2);
    float up[3] = {0, 1, 0};
    if (ud_is(S, 3, "RBX.Vector3")) { V3* u = tov3(S, 3); up[0] = u->x; up[1] = u->y; up[2] = u->z; }
    cf_norm3(up);
    float back[3] = { pos->x - tgt->x, pos->y - tgt->y, pos->z - tgt->z };   // -Look
    cf_norm3(back);
    if (fabsf(back[0]) < 1e-12f && fabsf(back[1]) < 1e-12f && fabsf(back[2]) < 1e-12f) { lua_pushnil(S); return 1; }
    float right[3];
    cf_cross3(up, back, right);
    float rn = sqrtf(right[0]*right[0] + right[1]*right[1] + right[2]*right[2]);
    if (rn < 1e-6f) {                                  // DEGENERADO: visao paralela ao up de referencia
        // escolhe o eixo alternativo: se o up informado e' (quase) Y, usa Z; senao usa Y
        float alt[3] = {0, 0, 1};
        if (fabsf(up[1]) < 0.9f) { alt[0] = 0; alt[1] = 1; alt[2] = 0; }
        if (fabsf(up[2]) > 0.9f)  { alt[0] = 1; alt[1] = 0; alt[2] = 0; }
        cf_cross3(alt, back, right);
        rn = sqrtf(right[0]*right[0] + right[1]*right[1] + right[2]*right[2]);
        if (rn < 1e-6f) { right[0] = 1; right[1] = 0; right[2] = 0; rn = 1; }
    }
    cf_norm3(right);
    float upo[3]; cf_cross3(back, right, upo);         // Gram-Schmidt: up' = back x right (ortonormal)
    cf_norm3(upo);
    float cf[12] = { right[0], upo[0], back[0],
                     right[1], upo[1], back[1],
                     right[2], upo[2], back[2],
                     pos->x, pos->y, pos->z };
    return cf_push12(S, cf);
}
// cf:ToWorldSpace(v) = pos + R*v   |   cf:ToObjectSpace(v) = R^T*(v - pos)
static int cf_toworld(lua_State* S) {
    float cf[12];
    if (!cf_from_ud(S, 1, cf) || !ud_is(S, 2, "RBX.Vector3")) { lua_pushnil(S); return 1; }
    V3* v = tov3(S, 2);
    float p[3] = { cf[9] + cf[0]*v->x + cf[1]*v->y + cf[2]*v->z,
                   cf[10] + cf[3]*v->x + cf[4]*v->y + cf[5]*v->z,
                   cf[11] + cf[6]*v->x + cf[7]*v->y + cf[8]*v->z };
    V3* o = (V3*)lua_newuserdata(S, sizeof(V3)); o->x = p[0]; o->y = p[1]; o->z = p[2];
    luaL_getmetatable(S, "RBX.Vector3"); lua_setmetatable(S, -2);
    return 1;
}
static int cf_toobject(lua_State* S) {
    float cf[12];
    if (!cf_from_ud(S, 1, cf) || !ud_is(S, 2, "RBX.Vector3")) { lua_pushnil(S); return 1; }
    V3* v = tov3(S, 2);
    float d[3] = { v->x - cf[9], v->y - cf[10], v->z - cf[11] };
    float p[3] = { cf[0]*d[0] + cf[3]*d[1] + cf[6]*d[2],      // R^T (linhas = colunas da original)
                   cf[1]*d[0] + cf[4]*d[1] + cf[7]*d[2],
                   cf[2]*d[0] + cf[5]*d[1] + cf[8]*d[2] };
    V3* o = (V3*)lua_newuserdata(S, sizeof(V3)); o->x = p[0]; o->y = p[1]; o->z = p[2];
    luaL_getmetatable(S, "RBX.Vector3"); lua_setmetatable(S, -2);
    return 1;
}
// CFrame.inverse(cf) / cf:Inverse(): rotacao transposta + posicao ajustada
static int cf_inverse(lua_State* S) {
    float cf[12];
    int arg = ud_is(S, 1, "RBX.CFrame") ? 1 : 2;                // chamada como metodo (self na 1) ou funcao
    if (!cf_from_ud(S, arg, cf)) { lua_pushnil(S); return 1; }
    if (arg == 2 && !ud_is(S, 1, "RBX.CFrame")) { lua_pushnil(S); return 1; }
    float out[12] = { cf[0], cf[3], cf[6],
                      cf[1], cf[4], cf[7],
                      cf[2], cf[5], cf[8], 0, 0, 0 };
    out[9]  = -(cf[0]*cf[9] + cf[3]*cf[10] + cf[6]*cf[11]);
    out[10] = -(cf[1]*cf[9] + cf[4]*cf[10] + cf[7]*cf[11]);
    out[11] = -(cf[2]*cf[9] + cf[5]*cf[10] + cf[8]*cf[11]);
    return cf_push12(S, out);
}
// a * b (CFrame * CFrame): posicao = a.p + a.R * b.p ; rotacao = a.R * b.R
static int cf_mul(lua_State* S) {
    float a[12], b[12];
    if (!cf_from_ud(S, 1, a)) { lua_pushnil(S); return 1; }
    if (!cf_from_ud(S, 2, b)) {                           // CFrame * Vector3 -> Vector3 transformado
        if (ud_is(S, 2, "RBX.Vector3")) {
            V3* v = tov3(S, 2);
            float p[3] = { a[9] + a[0]*v->x + a[1]*v->y + a[2]*v->z,
                           a[10] + a[3]*v->x + a[4]*v->y + a[5]*v->z,
                           a[11] + a[6]*v->x + a[7]*v->y + a[8]*v->z };
            V3* o = (V3*)lua_newuserdata(S, sizeof(V3)); o->x = p[0]; o->y = p[1]; o->z = p[2];
            luaL_getmetatable(S, "RBX.Vector3"); lua_setmetatable(S, -2);
            return 1;
        }
        lua_pushnil(S); return 1;
    }
    float out[12];
    cf_mul3(a, b, out);
    out[9]  = a[9]  + a[0]*b[9] + a[1]*b[10] + a[2]*b[11];
    out[10] = a[10] + a[3]*b[9] + a[4]*b[10] + a[5]*b[11];
    out[11] = a[11] + a[6]*b[9] + a[7]*b[10] + a[8]*b[11];
    return cf_push12(S, out);
}
static int cf_index(lua_State* S) {
    CF* c = tocf(S, 1); const char* k = luaL_checkstring(S, 2);
    if (!strcmp(k,"X")) lua_pushnumber(S, c->m[9]);
    else if (!strcmp(k,"Y")) lua_pushnumber(S, c->m[10]);
    else if (!strcmp(k,"Z")) lua_pushnumber(S, c->m[11]);
    else if (!strcmp(k,"Position") || !strcmp(k,"p")) {
        V3* v = (V3*)lua_newuserdata(S, sizeof(V3)); v->x = c->m[9]; v->y = c->m[10]; v->z = c->m[11];
        luaL_getmetatable(S, "RBX.Vector3"); lua_setmetatable(S, -2);
    } else if (!strcmp(k,"RightVector") || !strcmp(k,"UpVector") || !strcmp(k,"LookVector")) {
        float right[3], up[3], look[3]; cf_axes(c->m, right, up, look);
        const float* src = !strcmp(k,"RightVector") ? right : (!strcmp(k,"UpVector") ? up : look);
        V3* v = (V3*)lua_newuserdata(S, sizeof(V3)); v->x = src[0]; v->y = src[1]; v->z = src[2];
        luaL_getmetatable(S, "RBX.Vector3"); lua_setmetatable(S, -2);
    } else if (!strcmp(k,"ToWorldSpace")) { lua_pushcfunction(S, cf_toworld); }      // v1.16
    else if (!strcmp(k,"ToObjectSpace"))  { lua_pushcfunction(S, cf_toobject); }     // v1.16
    else if (!strcmp(k,"Inverse"))        { lua_pushcfunction(S, cf_inverse); }      // v1.16
    else lua_pushnil(S);
    return 1;
}
static int cf_tostring(lua_State* S) {
    CF* c = tocf(S, 1);
    lua_pushfstring(S, "%f, %f, %f, %f, %f, %f, %f, %f, %f, %f, %f, %f",
        c->m[0], c->m[1], c->m[2], c->m[3], c->m[4], c->m[5], c->m[6], c->m[7], c->m[8], c->m[9], c->m[10], c->m[11]);
    return 1;
}

// ---- Camera / Model (usados pelo ESP externo do corpus) ----
static int part_position(uint64_t part, float out[3]) {
    uint64_t prim = r64(part + OFF_PART_PRIM);
    if (!is_ptr(prim)) return 0;
    return mem_read(prim + OFF_PRIM_POS, out, 12) ? 1 : 0;
}
static uint64_t first_base_part(uint64_t model) {
    uint64_t pp = r64(model + OFF_MODEL_PRIMARY);
    if (is_ptr(pp)) return pp;
    uint64_t hrp = find_child(model, "HumanoidRootPart");
    if (is_ptr(hrp)) return hrp;
    uint64_t arr = r64(model + OFF_INST_CHILDREN);
    if (!is_ptr(arr)) return 0;
    uint64_t st = 0, en = 0;
    mem_read(arr, &st, 8); mem_read(arr + 8, &en, 8);
    if (!is_ptr(st) || !is_ptr(en) || en <= st) return 0;
    uint64_t n = (en - st) / 8; if (n > 256) n = 256;
    for (uint64_t i = 0; i < n; i++) {
        uint64_t c = r64(st + i * 8);
        if (!is_ptr(c)) continue;
        char cn[64] = {0};
        if (!classname_of(c, cn, sizeof(cn))) continue;
        if (!strncmp(cn,"Part",4) || !strncmp(cn,"MeshPart",8) || !strncmp(cn,"WedgePart",9) ||
            !strncmp(cn,"UnionOperation",14) || !strncmp(cn,"TrussPart",9) || !strncmp(cn,"CornerWedgePart",15)) return c;
    }
    return 0;
}
static int inst_getmodelcframe(lua_State* S) {
    RInst* r = toinst(S, 1);
    float p[3] = {0, 0, 0};
    uint64_t part = first_base_part(r->va);
    if (is_ptr(part)) part_position(part, p);
    return cf_push(S, p[0], p[1], p[2]);
}
static int cam_wtvp(lua_State* S) {   // (Vector3) -> Vector3(x,y na tela; z = depth), visivel
    // Contrato da API real: WorldToViewportPoint devolve Vector3 (Z = profundidade) e boolean.
    // A 1a versao devolveu Vector2+bool+numero e o script quebrava em `a.Z` (medido).
    RInst* r = toinst(S, 1);
    V3* v = (V3*)luaL_checkudata(S, 2, "RBX.Vector3");
    float sx = 0, sy = 0, d = 0;
    int ok = rbx::world_to_screen(v->x, v->y, v->z, &sx, &sy, &d) ? 1 : 0;
    (void)r;
    V3* o = (V3*)lua_newuserdata(S, sizeof(V3));
    o->x = sx; o->y = sy; o->z = ok ? d : 0.0f;
    luaL_getmetatable(S, "RBX.Vector3"); lua_setmetatable(S, -2);
    lua_pushboolean(S, ok);
    return 2;
}


// ---- BrickColor (bloqueio medido: ESP usa player.TeamColor.Color) ----
// .Number e' o valor real lido do cliente. A COR e' sintetica: nao temos a paleta oficial do engine
// aqui, entao derivamos um cinza do numero e avisamos no log — cor de time e' cosmética, mas o
// numero e' dado real. Nao invento paleta.
struct BC { uint32_t n; };
static BC* tobc(lua_State* S, int i) { return (BC*)luaL_checkudata(S, i, "RBX.BrickColor"); }
static int g_bc_warned = 0;
static int bc_push(lua_State* S, uint32_t n) {
    BC* b = (BC*)lua_newuserdata(S, sizeof(BC)); b->n = n;
    luaL_getmetatable(S, "RBX.BrickColor"); lua_setmetatable(S, -2);
    if (!g_bc_warned) { g_bc_warned = 1; rbx::log("[gap] BrickColor: .Number e' real; .Color e' cinza sintetico (paleta oficial ausente)"); }
    return 1;
}
static int bc_new(lua_State* S) { return bc_push(S, (uint32_t)luaL_optnumber(S, 1, 0)); }
static int bc_index(lua_State* S) {
    BC* b = tobc(S, 1); const char* k = luaL_checkstring(S, 2);
    if (!strcmp(k, "Number")) { lua_pushnumber(S, b->n); return 1; }
    if (!strcmp(k, "Name"))   { lua_pushfstring(S, "BrickColor%d", b->n); return 1; }
    if (!strcmp(k, "Color") || !strcmp(k, "color")) {
        float g = (float)((b->n % 64) / 63.0);   // sintetico, documentado acima
        C3* c = (C3*)lua_newuserdata(S, sizeof(C3));
        c->r = g; c->g = g; c->b = g;
        luaL_getmetatable(S, "RBX.Color3"); lua_setmetatable(S, -2);
        return 1;
    }
    lua_pushnil(S);
    return 1;
}
static int bc_tostring(lua_State* S) { BC* b = tobc(S, 1); lua_pushfstring(S, "BrickColor(%u)", b->n); return 1; }


// ---- CollectionService: registro LOCAL de tags ----
// Bloqueio medido no projeto do dono: `CollectionService:GetTagged` (main.luau:224). As tags do JOGO
// nao sao visiveis por leitura de ponteiro (o registro de tags do engine nao esta mapeado), entao este
// e' um registro NOSSO: AddTag/GetTagged/RemoveTag/GetTags/HasTag funcionam para tags criadas pelo
// proprio script (que e' o uso real: marcar a GUI que ele criou). O limite vai para o log uma vez.
#define MAX_TAGS 256
struct TagRec { uint64_t inst; char tag[40]; };
static TagRec g_tags[MAX_TAGS];
static int g_ntags = 0;
static int g_tag_warned = 0;
static void tag_warn_once(void) {
    if (!g_tag_warned) { g_tag_warned = 1; rbx::log("[gap] CollectionService: registro LOCAL (tags do jogo nao sao visiveis daqui)"); }
}
// v1.57: identidade de QUALQUER instancia — viva (RBX.Instance) ou criada pela Ponte (RBX.BridgeInst).
// luaL_testudata nao existe nesta Luau: mesma semantica com getmetatable + rawequal.
static void* testudata_named(lua_State* S, int i, const char* tname) {
    if (!lua_getmetatable(S, i)) { lua_pop(S, 1); return NULL; }
    luaL_getmetatable(S, tname);
    int eq = lua_rawequal(S, -1, -2);
    lua_pop(S, 2);
    return eq ? lua_touserdata(S, i) : NULL;
}
// v1.59: leitura de UDim2/Color3 SEM estourar quando o valor nao e
// do tipo (o renderer pergunta por varios campos em objetos de UI).
bool rbx_udim2_parts(lua_State* S, int i, float* sx, float* ox, float* sy, float* oy) {
    UD2* u = (UD2*)testudata_named(S, i, "RBX.UDim2");
    if (!u) return false;
    *sx = u->x.s; *ox = u->x.o; *sy = u->y.s; *oy = u->y.o;
    return true;
}
bool rbx_color3_parts(lua_State* S, int i, float* r, float* g, float* b) {
    void* u = testudata_named(S, i, "RBX.Color3");
    if (!u) return false;
    C3* c = (C3*)u;
    *r = c->r; *g = c->g; *b = c->b;
    return true;
}

static uint64_t any_ref(lua_State* S, int i) {
    uint64_t v = 0;
    if (bridge_ref_of(S, i, &v)) return v;
    void* u = testudata_named(S, i, "RBX.Instance");
    return u ? ((RInst*)u)->va : 0;
}

static int cs_addtag(lua_State* S) {              // self, inst, tag
    tag_warn_once();
    uint64_t i = any_ref(S, 2);
    const char* t = luaL_checkstring(S, 3);
    for (int k = 0; k < g_ntags; k++)
        if (g_tags[k].inst == i && !strcmp(g_tags[k].tag, t)) { lua_pushboolean(S, 1); return 1; }
    if (g_ntags < MAX_TAGS) {
        g_tags[g_ntags].inst = i;
        strncpy_s(g_tags[g_ntags].tag, sizeof(g_tags[0].tag), t, _TRUNCATE);
        g_ntags++;
    }
    lua_pushboolean(S, 1);
    return 1;
}
static int cs_gettagged(lua_State* S) {           // self, tag -> {inst...}
    tag_warn_once();
    const char* t = luaL_checkstring(S, 2);
    lua_newtable(S);
    int idx = 1;
    for (int k = 0; k < g_ntags; k++)
        if (!strcmp(g_tags[k].tag, t)) {
            lua_pushinteger(S, idx++);
            pushinst(S, g_tags[k].inst);
            lua_settable(S, -3);
        }
    return 1;
}
static int cs_removetag(lua_State* S) {           // self, inst, tag
    tag_warn_once();
    uint64_t i = any_ref(S, 2);
    const char* t = luaL_checkstring(S, 3);
    for (int k = 0; k < g_ntags; k++)
        if (g_tags[k].inst == i && !strcmp(g_tags[k].tag, t)) {
            g_tags[k] = g_tags[--g_ntags];
            break;
        }
    lua_pushboolean(S, 1);
    return 1;
}
static int cs_gettags(lua_State* S) {             // self, inst -> {tag...}
    tag_warn_once();
    uint64_t i = any_ref(S, 2);
    lua_newtable(S);
    int idx = 1;
    for (int k = 0; k < g_ntags; k++)
        if (g_tags[k].inst == i) {
            lua_pushinteger(S, idx++);
            lua_pushstring(S, g_tags[k].tag);
            lua_settable(S, -3);
        }
    return 1;
}
static int cs_hastag(lua_State* S) {              // self, inst, tag -> bool
    tag_warn_once();
    uint64_t i = any_ref(S, 2);
    const char* t = luaL_checkstring(S, 3);
    for (int k = 0; k < g_ntags; k++)
        if (g_tags[k].inst == i && !strcmp(g_tags[k].tag, t)) { lua_pushboolean(S, 1); return 1; }
    lua_pushboolean(S, 0);
    return 1;
}

void register_instance(lua_State* S) {
    luaL_newmetatable(S, "RBX.Instance");
    lua_pushcfunction(S, inst_index);    lua_setfield(S, -2, "__index");
    lua_pushcfunction(S, inst_newindex); lua_setfield(S, -2, "__newindex");
    lua_pushcfunction(S, inst_tostring); lua_setfield(S, -2, "__tostring");
    lua_pushstring(S, "Instance");       lua_setfield(S, -2, "__type");
    lua_pop(S, 1);

    lua_newtable(S);
    lua_newtable(S);
    lua_pushcfunction(S, game_index); lua_setfield(S, -2, "__index");
    lua_setmetatable(S, -2);
    lua_setglobal(S, "game");

    uint64_t dm = g_dm();
    pushinst(S, is_ptr(dm) ? r64(dm + OFF_DM_WORKSPACE) : 0);
    lua_setglobal(S, "workspace");

    // Instance.new: porta de falha explicita (nao um fake que mente)
    // Instance.new: porta de falha explicita (nao um fake que mente)
    lua_newtable(S);
    lua_pushcfunction(S, l_instance_new); lua_setfield(S, -2, "new");
    lua_setglobal(S, "Instance");
    luaL_newmetatable(S, "RBX.BrickColor");
    lua_pushcfunction(S, bc_index);    lua_setfield(S, -2, "__index");
    lua_pushcfunction(S, bc_tostring); lua_setfield(S, -2, "__tostring");
    lua_pushstring(S, "BrickColor");   lua_setfield(S, -2, "__type");
    lua_pop(S, 1);
    lua_newtable(S);
    lua_pushcfunction(S, bc_new); lua_setfield(S, -2, "new");
    lua_setglobal(S, "BrickColor");
    luaL_newmetatable(S, "RBX.Vector2");
    lua_pushcfunction(S, v2_index);    lua_setfield(S, -2, "__index");
    lua_pushcfunction(S, v2_tostring); lua_setfield(S, -2, "__tostring");
    lua_pushstring(S, "Vector2");      lua_setfield(S, -2, "__type");
    lua_pop(S, 1);
    lua_newtable(S);
    lua_pushcfunction(S, v2_new); lua_setfield(S, -2, "new");
    lua_setglobal(S, "Vector2");
    luaL_newmetatable(S, "RBX.CFrame");
    lua_pushcfunction(S, cf_index);    lua_setfield(S, -2, "__index");
    lua_pushcfunction(S, cf_tostring); lua_setfield(S, -2, "__tostring");
    lua_pushcfunction(S, cf_mul);      lua_setfield(S, -2, "__mul");      // v1.15: CFrame * CFrame / * Vector3
    lua_pushstring(S, "CFrame");       lua_setfield(S, -2, "__type");
    lua_pop(S, 1);
    lua_newtable(S);
    lua_pushcfunction(S, cf_new); lua_setfield(S, -2, "new");
    lua_pushcfunction(S, cf_angles); lua_setfield(S, -2, "Angles");            // v1.15
    lua_pushcfunction(S, cf_angles); lua_setfield(S, -2, "fromEulerAnglesXYZ");// alias do engine
    lua_pushcfunction(S, cf_angles); lua_setfield(S, -2, "fromEulerAnglesYXZ");
    lua_pushcfunction(S, cf_lookat);  lua_setfield(S, -2, "lookAt");           // v1.16
    lua_pushcfunction(S, cf_inverse); lua_setfield(S, -2, "inverse");          // v1.16
    lua_pushcfunction(S, cf_inverse); lua_setfield(S, -2, "Inverse");
    lua_setglobal(S, "CFrame");
    luaL_newmetatable(S, "RBX.Signal");
    lua_newtable(S);
    lua_pushcfunction(S, sig_connect_impl); lua_setfield(S, -2, "Connect");
    lua_pushcfunction(S, sig_connect_impl); lua_setfield(S, -2, "Once");
    lua_pushcfunction(S, sig_wait);         lua_setfield(S, -2, "Wait");
    lua_setfield(S, -2, "__index");
    lua_pop(S, 1);
    luaL_newmetatable(S, "RBX.Connection");
    lua_pushcfunction(S, conn_index); lua_setfield(S, -2, "__index");
    lua_pop(S, 1);
    lua_newtable(S);
    lua_newtable(S);
    lua_pushcfunction(S, enum_index); lua_setfield(S, -2, "__index");
    lua_setmetatable(S, -2);
    lua_setglobal(S, "Enum");
    g_sigL = S;
    set_tick_hook(instance_pump);
}

} // namespace rbx
