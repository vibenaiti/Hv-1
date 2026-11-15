// mod_instance.cpp - camada de instancia/game do HV-2 (dono unico do global `game`).
// Movida de mo-rbx-ui.cpp em 2026-11-14 (defeito D3: o CLI host nao tinha `game` mesmo com o canal
// aberto, e a UI tinha a unica copia). Regra do projeto: um dono por nome global -> este modulo.
#include "rbx_core.h"
#include "rbx_offsets.h"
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
int push_vector3(lua_State* S, float x, float y, float z);
void register_vector3(lua_State* S);
void register_color3(lua_State* S);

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
    if (!strcmp(k, "Visible")) { uint8_t v = 0; mem_read(r->va + OFF_GUI_VISIBLE, &v, 1); lua_pushboolean(S, v); return 1; }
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
    if (!strcmp(k, "Position")) {
        V3* v = tov3(S, 3);
        uint64_t prim = r64(r->va + OFF_PART_PRIM);
        if (is_ptr(prim)) { float p[3] = {v->x, v->y, v->z}; mem_write(prim + OFF_PRIM_POS, p, 12); }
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
    lua_newtable(S);
    lua_pushcfunction(S, l_instance_new); lua_setfield(S, -2, "new");
    lua_setglobal(S, "Instance");
}

} // namespace rbx
