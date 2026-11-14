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

void register_debug(lua_State* L) {
    lua_pushglobaltable(L);
    lua_getfield(L, -1, "debug");
    if (!lua_istable(L, -1)) { lua_pop(L, 1); lua_newtable(L); }
    RBX_REG(L, "getupvalue",  l_getupvalue);
    RBX_REG(L, "getupvalues", l_getupvalues);
    RBX_REG(L, "setupvalue",  l_setupvalue);
    RBX_REG(L, "getconstants", l_getconstants);
    // alias Lua 5.1: payload ofuscado chama debug.getinfo, Luau so' tem debug.info
    lua_getfield(L, -1, "info");
    if (lua_isfunction(L, -1)) lua_setfield(L, -3, "getinfo");
    else lua_pop(L, 1);
    lua_setfield(L, -2, "debug");
    lua_pop(L, 1);
}

} // namespace rbx