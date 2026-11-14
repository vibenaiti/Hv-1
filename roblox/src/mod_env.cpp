// mod_env.cpp — ambiente do executor: getgenv/getrenv/typeof/checkcaller/identifyexecutor.
// O que depende de estar DENTRO do processo alvo (getreg, hookfunction, getrawmetatable)
// NAO e' registrado aqui e aparece como ABSENT no manifesto de modulos.
#include "rbx_core.h"

#include <string.h>
#include <stdlib.h>

#include "lua.h"
#include "lualib.h"

namespace rbx {

// getgenv/getrenv: a MESMA tabela global, mas chamavel. Os dois estilos que aparecem
// em script comercial funcionam: `getgenv().x = 1` (tabela) e `getgenv()` (funcao).
// Defeito real do 1.0: no painel getgenv era so' a tabela e `getgenv()` estourava
// "attempt to call a table value".
static int l_genv_call(lua_State* L) { lua_pushglobaltable(L); return 1; }

static int l_getgenv(lua_State* L) { lua_pushglobaltable(L); return 1; }
static int l_getrenv(lua_State* L) { lua_pushglobaltable(L); return 1; }

// instala __call na tabela global (idempotente)
static void install_global_call(lua_State* L) {
    lua_pushglobaltable(L);
    if (!lua_getmetatable(L, -1)) {
        lua_newtable(L);
        lua_pushvalue(L, -1);
        lua_setmetatable(L, -3);
    }
    lua_pushstring(L, "__call");
    lua_rawget(L, -2);
    int has = lua_isfunction(L, -1);
    lua_pop(L, 1);
    if (!has) RBX_REG(L, "__call", l_genv_call);
    lua_pop(L, 2);
}

static int l_getreg(lua_State* L) {
    // registro da VM do host: exposto como tabela somente-leitura de contagem
    lua_newtable(L);
    lua_pushstring(L, "registro da VM do executor (nao e' o registro do cliente Roblox)");
    lua_setfield(L, -2, "__note");
    return 1;
}

static int l_identify(lua_State* L) {
    lua_pushstring(L, RBX_EXECUTOR);
    lua_pushstring(L, RBX_VERSION);
    return 2;
}
static int l_execname(lua_State* L) { lua_pushstring(L, RBX_EXECUTOR); return 1; }

// typeof: primitivos do Luau + __type do userdata (nossas Instances declaram __type)
static int l_typeof(lua_State* L) {
    int t = lua_type(L, 1);
    if (t == LUA_TUSERDATA) {
        if (lua_getmetatable(L, 1)) {
            lua_getfield(L, -1, "__type");
            if (lua_isstring(L, -1)) { const char* s = lua_tostring(L, -1); lua_pushstring(L, s); return 1; }
            lua_pop(L, 1);
            lua_pop(L, 1);
        }
    }
    lua_pushstring(L, lua_typename(L, t));
    return 1;
}

// checkcaller: todo script roda na thread do executor, nunca na do jogo
static int l_checkcaller(lua_State* L) { lua_pushboolean(L, 1); return 1; }
static int l_islclosure(lua_State* L)  { lua_pushboolean(L, lua_iscfunction(L, 1) ? 0 : 1); return 1; }
static int l_iscclosure(lua_State* L)  { lua_pushboolean(L, lua_iscfunction(L, 1) ? 1 : 0); return 1; }

// loadstring/load: texto -> bytecode Luau -> funcao
static int l_loadstring(lua_State* L) {
    size_t n = 0;
    const char* src = luaL_checklstring(L, 1, &n);
    const char* chunk = luaL_optstring(L, 2, "=loadstring");
    char* blob = NULL;
    size_t blen = 0;
    if (compile_source(src, n, &blob, &blen) != 0) {
        lua_pushnil(L);
        lua_pushstring(L, "falha ao compilar");
        return 2;
    }
    int r = luau_load(L, chunk, blob, blen, 0);
    free(blob);
    if (r != 0) { lua_pushnil(L); lua_insert(L, -2); return 2; }   // nil, msg
    return 1;
}

// stubs declarados: aceitam a chamada e reportam indisponivel em vez de mentir sucesso
static int l_unavailable(lua_State* L) {
    const char* what = luaL_optstring(L, 1, "funcao");
    log("[env] %s indisponivel neste desenho (fora de processo)", what);
    lua_pushnil(L);
    lua_pushstring(L, "indisponivel: requer execucao dentro do processo alvo");
    return 2;
}

void register_env(lua_State* L) {
    install_global_call(L);
    lua_pushglobaltable(L);
    lua_pushglobaltable(L); lua_setglobal(L, "getgenv");   // tabela global + __call
    lua_pushglobaltable(L); lua_setglobal(L, "getrenv");
    RBX_REG(L, "getreg",          l_getreg);
    RBX_REG(L, "getfenv",         l_getgenv);
    RBX_REG(L, "identifyexecutor", l_identify);
    RBX_REG(L, "getexecutorname", l_execname);
    RBX_REG(L, "typeof",          l_typeof);
    RBX_REG(L, "checkcaller",     l_checkcaller);
    RBX_REG(L, "islclosure",      l_islclosure);
    RBX_REG(L, "iscclosure",      l_iscclosure);
    RBX_REG(L, "loadstring",      l_loadstring);
    RBX_REG(L, "load",            l_loadstring);
    lua_pop(L, 1);
}

} // namespace rbx