// rbx_composer_lua.cpp — binding Luau do Wave Composer (v1.2). So' host/UI (o hv_dr usa o nucleo
// puro de rbx_composer.cpp, sem headers do Luau).
//
// API exposta:
//   hv1.composer.from_json(str [,nome])  -> fonte Luau (string)  | nil, erro
//   hv1.composer.load(str [,nome])       -> executa o wave e devolve a tabela CORE | nil, erro
//   hv1.composer.load_file(path [,nome]) -> le do sandbox (readfile) e faz load()
//   hv1.composer.primitives(str)         -> lista de kinds que o JSON declara
//   hv1.composer.version()               -> "1.2"
#include "rbx_core.h"
#include "rbx_composer.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "lua.h"
#include "lualib.h"

namespace rbx {

// v1.6b: o briefing usa `hv1.marketplace.publish("my_wave", "1.0")` — sem fonte. Para esse call
// funcionar depois de um compose na MESMA sessao, guardamos a ultima fonte composta por nome.
// (Sem isto o publish so' acha o blob se o wave ja' tiver vindo do hub: medido, era
// "MARKETPLACE_NO_BLOB: nada em C:\hv\marketplace\my_wave.luau".)
#define CPL_MAX 8
#define CPL_SRC_MAX (512 * 1024)
struct ComposedSrc { char name[96]; char* src; size_t len; };
static ComposedSrc g_csrc[CPL_MAX];
static int g_csrc_n = 0;

static void cpl_remember(const char* name, const char* src, size_t len) {
    if (!name || !name[0] || !src || len == 0 || len > CPL_SRC_MAX) return;
    int slot = -1;
    for (int i = 0; i < g_csrc_n; i++) if (!strcmp(g_csrc[i].name, name)) { slot = i; break; }
    if (slot < 0) {
        if (g_csrc_n >= CPL_MAX) slot = 0; else slot = g_csrc_n++;
    }
    if (g_csrc[slot].src) free(g_csrc[slot].src);
    g_csrc[slot].src = (char*)malloc(len);
    if (!g_csrc[slot].src) return;
    memcpy(g_csrc[slot].src, src, len);
    g_csrc[slot].len = len;
    strncpy_s(g_csrc[slot].name, sizeof(g_csrc[slot].name), name, _TRUNCATE);
}

const char* composer_last_source(const char* name, size_t* len) {
    if (len) *len = 0;
    if (!name) return NULL;
    for (int i = 0; i < g_csrc_n; i++)
        if (!strcmp(g_csrc[i].name, name)) { if (len) *len = g_csrc[i].len; return g_csrc[i].src; }
    return NULL;
}

static int l_comp_from_json(lua_State* L) {
    size_t len = 0;
    const char* js = luaL_checklstring(L, 1, &len);
    const char* nm = luaL_optstring(L, 2, "wave");
    char err[256] = {0};
    char* src = NULL;
    size_t slen = 0;
    int np = 0;
    int rc = compose_json(js, len, nm, &src, &slen, &np, err, sizeof(err));
    if (rc != 0 || !src) {
        lua_pushnil(L);
        lua_pushstring(L, err[0] ? err : "COMPOSE_FAIL");
        return 2;
    }
    cpl_remember(nm, src, slen);
    lua_pushlstring(L, src, slen);
    free(src);
    lua_pushinteger(L, np);
    return 2;
}

// executa o wave composto no MESMO VM (o Core Runtime vai inlined, entao nao ha require)
static int l_comp_load(lua_State* L) {
    size_t len = 0;
    const char* js = luaL_checklstring(L, 1, &len);
    const char* nm = luaL_optstring(L, 2, "wave");
    char err[256] = {0};
    char* src = NULL;
    size_t slen = 0;
    int np = 0;
    int rc = compose_json(js, len, nm, &src, &slen, &np, err, sizeof(err));
    if (rc != 0 || !src) {
        lua_pushnil(L);
        lua_pushstring(L, err[0] ? err : "COMPOSE_FAIL");
        return 2;
    }
    cpl_remember(nm, src, slen);          // fica registrado para o publish de 2 argumentos
    char cname[128];
    _snprintf_s(cname, sizeof(cname), _TRUNCATE, "=composed/%s", nm);

    // compila-e-roda com o message handler do debugger (erro de wave composto tambem mapeia linha)
    int base = lua_gettop(L);
    char* blob = NULL;
    size_t blen = 0;
    int c = compile_source_level(src, slen, 1, &blob, &blen);
    debugger_register_chunk(cname, src, slen);
    free(src);
    if (c != 0 || !blob) {
        lua_pushnil(L);
        lua_pushstring(L, "COMPOSE_COMPILE_FAIL (Luau::compile)");
        return 2;
    }
    int lr = luau_load(L, cname, blob, blen, 0);
    free(blob);
    if (lr != 0) {
        const char* e = lua_tostring(L, -1);
        lua_pushnil(L);
        lua_pushstring(L, e ? e : "COMPOSE_LOAD_FAIL");
        return 2;
    }
    lua_pushcclosurek(L, debugger_msgh, "dbg_msgh", 0, NULL);
    lua_insert(L, -2);
    int pr = lua_pcall(L, 0, 1, base + 1);
    lua_remove(L, base + 1);
    if (pr != 0) {
        const char* e = lua_tostring(L, -1);
        lua_pushnil(L);
        lua_pushstring(L, e ? e : "COMPOSE_RUN_FAIL");
        return 2;
    }
    return 1;
}

static int l_comp_load_file(lua_State* L) {
    const char* path = luaL_checkstring(L, 1);
    lua_getglobal(L, "readfile");
    if (!lua_isfunction(L, -1)) { lua_pop(L, 1); lua_pushnil(L); lua_pushstring(L, "COMPOSE_NO_READFILE"); return 2; }
    lua_pushstring(L, path);
    if (lua_pcall(L, 1, 2, 0) != 0) {
        const char* e = lua_tostring(L, -1);
        lua_pushnil(L);
        lua_pushstring(L, e ? e : "COMPOSE_READ_FAIL");
        return 2;
    }
    // pilha: [path, conteudo, motivo]; readfile devolve nil + motivo quando recusa
    if (lua_isnil(L, -2)) {
        const char* why = lua_tostring(L, -1);
        lua_pushnil(L);
        lua_pushstring(L, why ? why : "COMPOSE_READ_FAIL");
        return 2;
    }
    lua_pushvalue(L, -2);      // [path, conteudo, motivo, conteudo]
    lua_replace(L, 1);         // [conteudo, conteudo, motivo]
    lua_settop(L, 1);          // [conteudo]  -> l_comp_load le do indice 1
    return l_comp_load(L);
}

static int l_comp_primitives(lua_State* L) {
    size_t len = 0;
    const char* js = luaL_checklstring(L, 1, &len);
    char err[256] = {0};
    char* src = NULL;
    size_t slen = 0;
    int np = 0;
    int rc = compose_json(js, len, "wave", &src, &slen, &np, err, sizeof(err));
    if (rc != 0 || !src) { lua_pushnil(L); lua_pushstring(L, err[0] ? err : "COMPOSE_FAIL"); return 2; }
    lua_newtable(L);
    // extrai os kinds do texto gerado (linhas "  { kind = \"x\"")
    const char* p = src;
    int idx = 0;
    while ((p = strstr(p, "{ kind = \"")) != NULL) {
        p += 10;
        const char* e = strchr(p, '"');
        if (!e) break;
        lua_pushinteger(L, ++idx);
        lua_pushlstring(L, p, (size_t)(e - p));
        lua_settable(L, -3);
        p = e;
    }
    free(src);
    return 1;
}

static int l_comp_version(lua_State* L) { lua_pushstring(L, "1.2"); return 1; }

// porta para outros TUs (callback do painel): executa um wave composto pelo mesmo caminho de
// hv1.composer.load — mesma compilacao, mesmo message handler, sem duplicar logica.
int composer_load_lua(lua_State* L) { return l_comp_load(L); }

void register_composer(lua_State* L) {
    lua_getglobal(L, "hv1");
    if (!lua_istable(L, -1)) { lua_pop(L, 1); lua_newtable(L); lua_pushvalue(L, -1); lua_setglobal(L, "hv1"); }
    lua_newtable(L);
    RBX_REG(L, "from_json",  l_comp_from_json);
    RBX_REG(L, "load",       l_comp_load);
    RBX_REG(L, "load_file",  l_comp_load_file);
    RBX_REG(L, "primitives", l_comp_primitives);
    RBX_REG(L, "version",    l_comp_version);
    lua_setfield(L, -2, "composer");
    lua_pop(L, 1);
}

} // namespace rbx