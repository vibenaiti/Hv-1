// rbx_telemetry.cpp — Wave Telemetry do hv-1 v1.3 ("Insight").
//
// Telemetria COMPORTAMENTAL: quantas vezes cada primitiva rodou. Nao e' CPU (isso e' o profiler do
// v1.2) — e' uso. O contador e' alimentado no ponto em que a primitiva EXECUTA (o Core Runtime gerado
// pelo composer chama hv1.telemetry.record(kind)), nao no parser do JSON: um wave que declara
// "mirror" e nunca chega a rodar a primitiva nao conta como uso.
//
// API:
//   hv1.telemetry.record(kind)  -> nome canonico normalizado; devolve o total do kind
//   hv1.telemetry.report()      -> { kind = count, ... , total = N }
//   hv1.telemetry.top(n)        -> array { {kind=..., count=...}, ... } (desc; empate = ordem de nome)
//   hv1.telemetry.hud()         -> "TELEMETRY: teleport=50, afk=20, mirror=0"
//   hv1.telemetry.reset()
#include "rbx_core.h"

#include <stdio.h>
#include <string.h>
#include <ctype.h>

#include "lua.h"
#include "lualib.h"

namespace rbx {

#define TEL_MAX_KINDS 16
#define TEL_NAME_MAX  32

struct TelCounter {
    char name[TEL_NAME_MAX];
    unsigned long long count;
    unsigned long long first_seen;
};

static TelCounter g_tel[TEL_MAX_KINDS];
static char  g_waves[8][64];      // waves executadas (nome do CORE), na ordem em que apareceram
static int   g_wave_n = 0;
static int g_tel_n = 0;
static unsigned long long g_tel_seq = 0;

// nomes canonicos que o produto conhece; qualquer outro nome e' aceito mas fica depois no HUD
static const char* kCanon[] = { "teleport", "afk", "mirror", NULL };

static void normalize(const char* in, char* out, size_t cap) {
    size_t o = 0;
    for (const char* p = in; *p && o + 1 < cap; p++) {
        unsigned char c = (unsigned char)*p;
        if (isalnum(c) || c == '_' || c == '-') out[o++] = (char)tolower(c);
    }
    out[o] = 0;
    if (!out[0]) strncpy_s(out, cap, "unknown", _TRUNCATE);
}

unsigned long long telemetry_record(const char* kind) {
    char n[TEL_NAME_MAX];
    if (!kind) return 0;
    normalize(kind, n, sizeof(n));
    for (int i = 0; i < g_tel_n; i++) {
        if (!strcmp(g_tel[i].name, n)) { g_tel[i].count++; return g_tel[i].count; }
    }
    if (g_tel_n >= TEL_MAX_KINDS) return 0;          // teto: nao cresce sem limite por wave hostil
    strncpy_s(g_tel[g_tel_n].name, sizeof(g_tel[g_tel_n].name), n, _TRUNCATE);
    g_tel[g_tel_n].count = 1;
    g_tel[g_tel_n].first_seen = ++g_tel_seq;
    g_tel_n++;
    return 1;
}

void telemetry_reset() { g_tel_n = 0; g_tel_seq = 0; g_wave_n = 0; memset(g_tel, 0, sizeof(g_tel)); memset(g_waves, 0, sizeof(g_waves)); }

// wave executada: e' o que o analytics agrega como "wave popular"
void telemetry_wave(const char* name) {
    if (!name || !name[0]) return;
    for (int i = 0; i < g_wave_n; i++) if (!strcmp(g_waves[i], name)) return;
    if (g_wave_n >= 8) return;
    strncpy_s(g_waves[g_wave_n], sizeof(g_waves[g_wave_n]), name, _TRUNCATE);
    g_wave_n++;
}

// publica o evento desta instancia (um arquivo = um usuario). E' o insumo do analytics.
int telemetry_publish(const char* path, const char* user) {
    FILE* f = NULL;
    if (fopen_s(&f, path, "wb") != 0 || !f) return -1;
    fprintf(f, "{\n  \"user\": \"%s\",\n  \"waves\": [", user && user[0] ? user : "local");
    for (int i = 0; i < g_wave_n; i++) fprintf(f, "%s\"%s\"", i ? ", " : "", g_waves[i]);
    fprintf(f, "],\n  \"primitives\": {");
    for (int i = 0; i < g_tel_n; i++) fprintf(f, "%s\"%s\": %llu", i ? ", " : "", g_tel[i].name, g_tel[i].count);
    fprintf(f, "},\n  \"cpu_ms\": [%.4f]\n}\n", prof_last_cpu_ms());
    fclose(f);
    return 0;
}

unsigned long long telemetry_total() {
    unsigned long long t = 0;
    for (int i = 0; i < g_tel_n; i++) t += g_tel[i].count;
    return t;
}

// HUD: teleport, afk, mirror primeiro (os tres do contrato), depois os demais em ordem de nome.
// Um kind conhecido que nunca rodou aparece com 0 — e' o que o contrato do v1.3 pede
// ("TELEMETRY: teleport=50, afk=20, mirror=0").
const char* telemetry_hud(char* out, size_t cap) {
    size_t o = 0;
    o += (size_t)_snprintf_s(out + o, cap - o, _TRUNCATE, "TELEMETRY:");
    bool any = false;
    for (int k = 0; kCanon[k]; k++) {
        unsigned long long c = 0;
        for (int i = 0; i < g_tel_n; i++) if (!strcmp(g_tel[i].name, kCanon[k])) { c = g_tel[i].count; break; }
        o += (size_t)_snprintf_s(out + o, cap - o, _TRUNCATE, "%s %s=%llu", any ? "," : "", kCanon[k], c);
        any = true;
    }
    for (int i = 0; i < g_tel_n; i++) {
        bool canon = false;
        for (int k = 0; kCanon[k]; k++) if (!strcmp(g_tel[i].name, kCanon[k])) canon = true;
        if (canon) continue;
        o += (size_t)_snprintf_s(out + o, cap - o, _TRUNCATE, "%s %s=%llu", any ? "," : "", g_tel[i].name, g_tel[i].count);
        any = true;
        if (o + 64 >= cap) break;
    }
    if (!any) _snprintf_s(out + o, cap - o, _TRUNCATE, " (vazio)");
    return out;
}

// ---------------- API Luau ----------------
static int l_tel_record(lua_State* L) {
    const char* k = luaL_checkstring(L, 1);
    int n = (int)luaL_optinteger(L, 2, 1);
    if (n < 1) n = 1;
    unsigned long long last = 0;
    for (int i = 0; i < n; i++) last = telemetry_record(k);
    lua_pushinteger(L, (lua_Integer)last);
    return 1;
}

static int l_tel_report(lua_State* L) {
    lua_newtable(L);
    for (int i = 0; i < g_tel_n; i++) {
        lua_pushstring(L, g_tel[i].name);
        lua_pushinteger(L, (lua_Integer)g_tel[i].count);
        lua_settable(L, -3);
    }
    lua_pushstring(L, "total");
    lua_pushinteger(L, (lua_Integer)telemetry_total());
    lua_settable(L, -3);
    return 1;
}

static int l_tel_top(lua_State* L) {
    int want = (int)luaL_optinteger(L, 1, 3);
    if (want < 1) want = 1;
    if (want > TEL_MAX_KINDS) want = TEL_MAX_KINDS;

    // indice ordenado (desc por count; empate = first_seen) em buffer local, sem alocar
    int idx[TEL_MAX_KINDS];
    int n = g_tel_n;
    for (int i = 0; i < n; i++) idx[i] = i;
    for (int i = 1; i < n; i++) {
        int v = idx[i], j = i - 1;
        while (j >= 0 && (g_tel[idx[j]].count < g_tel[v].count ||
                          (g_tel[idx[j]].count == g_tel[v].count && g_tel[idx[j]].first_seen > g_tel[v].first_seen))) {
            idx[j + 1] = idx[j]; j--;
        }
        idx[j + 1] = v;
    }
    lua_newtable(L);
    for (int i = 0; i < n && i < want; i++) {
        lua_pushinteger(L, i + 1);
        lua_newtable(L);
        lua_pushstring(L, "kind");  lua_pushstring(L, g_tel[idx[i]].name);                 lua_settable(L, -3);
        lua_pushstring(L, "count"); lua_pushinteger(L, (lua_Integer)g_tel[idx[i]].count);  lua_settable(L, -3);
        lua_settable(L, -3);
    }
    return 1;
}

static int l_tel_hud(lua_State* L) {
    char b[512];
    lua_pushstring(L, telemetry_hud(b, sizeof(b)));
    return 1;
}

static int l_tel_reset(lua_State* L) { telemetry_reset(); lua_pushboolean(L, 1); return 1; }

static int l_tel_wave(lua_State* L) {
    const char* n = luaL_checkstring(L, 1);
    telemetry_wave(n);
    lua_pushinteger(L, g_wave_n);
    return 1;
}

static int l_tel_publish(lua_State* L) {
    const char* path = luaL_checkstring(L, 1);
    const char* user = luaL_optstring(L, 2, "local");
    int rc = telemetry_publish(path, user);
    lua_pushboolean(L, rc == 0);
    if (rc != 0) lua_pushstring(L, "TELEMETRY_PUBLISH_FAIL");
    return rc == 0 ? 1 : 2;
}

// push_telemetry_api: empilha UMA tabela com a API. Usada pelo host e pelo sandbox (que so' expoe
// este subconjunto de hv1).
void push_telemetry_api(lua_State* L) {
    lua_newtable(L);
    RBX_REG(L, "record", l_tel_record);
    RBX_REG(L, "report", l_tel_report);
    RBX_REG(L, "top",    l_tel_top);
    RBX_REG(L, "hud",    l_tel_hud);
    RBX_REG(L, "reset",  l_tel_reset);
    RBX_REG(L, "wave",   l_tel_wave);
    RBX_REG(L, "publish", l_tel_publish);
}

void register_telemetry(lua_State* L) {
    lua_getglobal(L, "hv1");
    if (!lua_istable(L, -1)) { lua_pop(L, 1); lua_newtable(L); lua_pushvalue(L, -1); lua_setglobal(L, "hv1"); }
    push_telemetry_api(L);
    lua_setfield(L, -2, "telemetry");
    lua_pop(L, 1);
}

} // namespace rbx