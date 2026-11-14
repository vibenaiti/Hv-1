// mod_debug.cpp — subset de debug realizavel com a API publica do Luau.
// getupvalue/setupvalue funcionam em qualquer closure da NOSSA VM; constantes e protos
// do cliente nao existem aqui e estao declarados como ABSENT no manifesto.
#include "rbx_core.h"

#include <stdlib.h>

#include "lua.h"
#include "lualib.h"

namespace rbx {

static int l_getupvalue(lua_State* L) {
    luaL_checktype(L, 1, LUA_TFUNCTION);
    int n = (int)luaL_checkinteger(L, 2);
    const char* name = lua_getupvalue(L, 1, n);   // empilha valor
    if (!name) { lua_pushnil(L); return 1; }
    lua_pushstring(L, name);                      // valor, nome
    return 2;
}

static int l_getupvalues(lua_State* L) {
    luaL_checktype(L, 1, LUA_TFUNCTION);
    lua_newtable(L);
    int n = 0;
    for (int i = 1; ; i++) {
        const char* name = lua_getupvalue(L, 1, i);
        if (!name) break;
        lua_pushinteger(L, ++n);
        lua_pushvalue(L, -2);
        lua_settable(L, -4);
        lua_pop(L, 1);   // valor
    }
    return 1;
}

static int l_setupvalue(lua_State* L) {
    luaL_checktype(L, 1, LUA_TFUNCTION);
    int n = (int)luaL_checkinteger(L, 2);
    lua_settop(L, 3);
    const char* name = lua_setupvalue(L, 1, n);
    if (!name) { lua_pushnil(L); return 1; }
    lua_pushstring(L, name);
    return 1;
}

static int l_getconstants(lua_State* L) {
    (void)L;
    log("[debug] getconstants indisponivel: API C do Luau nao expoe constantes do proto");
    lua_pushnil(L);
    return 1;
}

// debug.getinfo (UNC / Lua 5.1): aceita FUNCAO e devolve tabela com os campos que o padrao testa.
// O debug.info do Luau so' aceita nivel/indice, entao montamos a tabela a partir dele.
static void set_info_str(lua_State* L, int tbl, const char* k, const char* v) {
    lua_pushstring(L, v ? v : "");
    lua_setfield(L, tbl, k);
}
static void set_info_int(lua_State* L, int tbl, const char* k, int v) {
    lua_pushinteger(L, v);
    lua_setfield(L, tbl, k);
}

static int l_getinfo(lua_State* L) {
    if (lua_isfunction(L, 1)) {
        int nups = 0;
        for (int i = 1;; i++) {
            const char* nm = lua_getupvalue(L, 1, i);
            if (!nm) break;
            lua_pop(L, 1);
            nups++;
        }
        lua_newtable(L);
        int t = lua_gettop(L);
        lua_pushvalue(L, 1);
        lua_setfield(L, t, "func");
        set_info_int(L, t, "nups", nups);
        set_info_str(L, t, "what", lua_iscfunction(L, 1) ? "C" : "Lua");

        lua_getglobal(L, "debug");
        lua_getfield(L, -1, "info");
        lua_pushvalue(L, 1);
        lua_pushstring(L, "sln");
        if (lua_pcall(L, 2, 3, 0) == 0) {
            const char* nm = lua_tostring(L, -1);
            int line = (int)lua_tointeger(L, -2);
            const char* src = lua_tostring(L, -3);
            lua_pop(L, 3);
            set_info_str(L, t, "source", src);
            set_info_str(L, t, "short_src", src);
            set_info_int(L, t, "currentline", line);
            set_info_str(L, t, "name", nm);
        } else {
            lua_pop(L, 1);
            set_info_str(L, t, "source", "?");
            set_info_str(L, t, "short_src", "?");
            set_info_int(L, t, "currentline", -1);
            set_info_str(L, t, "name", "");
        }
        lua_getglobal(L, "debug");
        lua_getfield(L, -1, "info");
        lua_pushvalue(L, 1);
        lua_pushstring(L, "a");
        if (lua_pcall(L, 2, 2, 0) == 0) {
            int isvararg = (int)lua_tointeger(L, -1);
            int numparams = (int)lua_tointeger(L, -2);
            lua_pop(L, 2);
            set_info_int(L, t, "numparams", numparams);
            set_info_int(L, t, "is_vararg", isvararg);
        } else {
            lua_pop(L, 1);
            set_info_int(L, t, "numparams", -1);
            set_info_int(L, t, "is_vararg", -1);
        }
        lua_pushvalue(L, t);
        return 1;
    }
    // nao-funcao: repassa para o debug.info nativo (nivel numerico)
    lua_getglobal(L, "debug");
    lua_getfield(L, -1, "info");
    lua_pushvalue(L, 1);
    lua_pushvalue(L, 2);
    lua_call(L, 2, LUA_MULTRET);
    return 1;
}

// Nomes da UNC que a API C do Luau nao permite implementar. Registrados para falhar COM NOME
// (em vez de "attempt to call a nil value" sem contexto).
static int l_absent_debug(lua_State* L) {
    log("[debug] funcao indisponivel: API C do Luau nao expoe proto/stack/constantes do cliente");
    lua_pushnil(L);
    return 1;
}

void register_debug(lua_State* L) {
    lua_pushglobaltable(L);
    lua_getfield(L, -1, "debug");
    if (!lua_istable(L, -1)) { lua_pop(L, 1); lua_newtable(L); }
    RBX_REG(L, "getupvalue",  l_getupvalue);
    RBX_REG(L, "getupvalues", l_getupvalues);
    RBX_REG(L, "setupvalue",  l_setupvalue);
    RBX_REG(L, "getconstants", l_getconstants);
    RBX_REG(L, "getconstant",  l_absent_debug);
    RBX_REG(L, "setconstant",  l_absent_debug);
    RBX_REG(L, "getproto",     l_absent_debug);
    RBX_REG(L, "getprotos",    l_absent_debug);
    RBX_REG(L, "getstack",     l_absent_debug);
    RBX_REG(L, "setstack",     l_absent_debug);
    // alias Lua 5.1: payload ofuscado chama debug.getinfo, Luau so' tem debug.info.
    // Implementacao propria (aceita funcao, devolve tabela) em vez de alias cru.
    RBX_REG(L, "getinfo", l_getinfo);
    lua_setfield(L, -2, "debug");
    lua_pop(L, 1);
}

} // namespace rbx