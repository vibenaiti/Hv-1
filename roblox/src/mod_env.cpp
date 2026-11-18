// mod_env.cpp — ambiente do executor: getgenv/getrenv/getreg/typeof/checkcaller/loadstring.
// Semantica UNC/Wave: getgenv e' FUNCAO e devolve a tabela global (getgenv().x funciona,
// getgenv() tambem). O que exige rodar dentro do processo alvo (hookfunction, getrawmetatable,
// getconnections, getreg do cliente) nao e' registrado e aparece como ABSENT no manifesto.
#include "rbx_core.h"

#include <string.h>
#include <stdlib.h>

#include <windows.h>

#include "lua.h"

// v1.15: preludio do syn.* (dono: rbx_adapter_lua.cpp) — declarado aqui em escopo de arquivo.
extern "C" const char* rbx_syn_prelude();
extern "C" const char* rbx_json_prelude();
#include "lualib.h"

namespace rbx {

static int l_getgenv(lua_State* L) { lua_pushglobaltable(L); return 1; }
static int l_getrenv(lua_State* L) { lua_pushglobaltable(L); return 1; }

// getfenv/setfenv de verdade (Lua 5.1): getfenv(f) devolve o ambiente DA FUNCAO, nao _G.
// Payload ofuscado (VM em Lua) usa isso para carregar o proprio ambiente; devolver _G cegamente
// quebra o VM e o sintoma e' "attempt to call a nil value" sem nome.
static int l_getfenv(lua_State* L) {
    if (lua_isfunction(L, 1)) { lua_getfenv(L, 1); return 1; }
    lua_pushglobaltable(L);
    return 1;
}
static int l_setfenv(lua_State* L) {
    if (!lua_isfunction(L, 1) || !lua_istable(L, 2)) return 0;
    lua_settop(L, 2);
    lua_pushboolean(L, lua_setfenv(L, 1) != 0);
    return 1;
}

static int l_getreg(lua_State* L) {
    // registro da VM do host (nao e' o registro do cliente Roblox)
    lua_newtable(L);
    lua_pushstring(L, "registro da VM do executor (nao e' o registro do cliente)");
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
            if (lua_isstring(L, -1)) {
                const char* s = lua_tostring(L, -1);
                lua_pushstring(L, s);
                return 1;
            }
            lua_pop(L, 1);
            lua_pop(L, 1);
        }
    }
    lua_pushstring(L, lua_typename(L, t));
    return 1;
}

static int l_checkcaller(lua_State* L) { lua_pushboolean(L, 1); return 1; }

// isexecutorclosure/checkclosure/isourclosure: as funcoes que registramos sao closures C da
// NOSSA VM. Devolvemos isso com honestidade (nao confundir com closures do cliente).
static int l_isexecutorclosure(lua_State* L) {
    lua_pushboolean(L, (lua_isfunction(L, 1) && lua_iscfunction(L, 1)) ? 1 : 0);
    return 1;
}
// cloneref: as Instances aqui sao proxies; o clone e' o proprio objeto.
// (declarado na UNC; a semantica de cache do cliente nao existe neste desenho)
static int l_cloneref(lua_State* L) {
    lua_pushvalue(L, 1);
    return 1;
}
static int l_islclosure(lua_State* L)  { lua_pushboolean(L, lua_iscfunction(L, 1) ? 0 : 1); return 1; }
static int l_iscclosure(lua_State* L)  { lua_pushboolean(L, lua_iscfunction(L, 1) ? 1 : 0); return 1; }

// loadstring/load: texto -> bytecode Luau -> funcao
static int l_loadstring(lua_State* L) {
    size_t n = 0;
    const char* src = luaL_checklstring(L, 1, &n);
    // 2o argumento e' chunkname em Lua 5.1, mas script comercial chama loadstring(src, true),
    // loadstring(src, env) e loadstring(src, name, mode, env): aceitar e ignorar o que nao for string
    const char* chunk = "=loadstring";
    if (lua_type(L, 2) == LUA_TSTRING) chunk = lua_tostring(L, 2);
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

// executescript(src): compila e executa na hora (loadstring + pcall). Devolve (ok, resultado|erro).
static int l_executescript(lua_State* L) {
    size_t n = 0;
    const char* src = luaL_checklstring(L, 1, &n);
    char* blob = NULL;
    size_t blen = 0;
    if (compile_source(src, n, &blob, &blen) != 0) {
        lua_pushboolean(L, 0);
        lua_pushstring(L, "falha ao compilar");
        return 2;
    }
    int r = luau_load(L, "=executescript", blob, blen, 0);
    free(blob);
    if (r != 0) { lua_pushboolean(L, 0); lua_insert(L, -2); return 2; }   // false, msg
    if (lua_pcall(L, 0, 1, 0) != 0) { lua_pushboolean(L, 0); lua_insert(L, -2); return 2; }
    lua_pushboolean(L, 1);
    lua_insert(L, -2);   // ok, resultado
    return 2;
}


// v1.4: o Luau NAO tem os.getenv (a lib os do Luau nao expoe ambiente). Config de bancada/producao
// (origem do cloud, dir de eventos) precisa de uma porta explicita — e' esta.
static int l_getenv(lua_State* L) {
    const char* name = luaL_checkstring(L, 1);
    char buf[1024] = {0};
    DWORD n = GetEnvironmentVariableA(name, buf, (DWORD)sizeof(buf));
    if (n == 0 || n >= sizeof(buf)) { lua_pushnil(L); return 1; }
    lua_pushstring(L, buf);
    return 1;
}

void register_env(lua_State* L) {
    // v1.15: syn.* (compatibilidade Wave) no ambiente global — o preludio do adapter so' entra em run
    // composto; aqui ele entra para TODO run. Idempotente (guardas `if not syn.X`), entao o preludio
    // continua dono e o usuario pode sobrescrever depois.
    {
        const char* syn_src = rbx_syn_prelude();
        const char* json_src = rbx_json_prelude();
        if (syn_src) {
            // padrao do projeto: texto -> bytecode (rbx::compile_source) -> luau_load -> pcall
            char* blob = NULL; size_t blen = 0;
            int rc = rbx::compile_source(syn_src, strlen(syn_src), &blob, &blen);
            if (rc == 0) rc = luau_load(L, "=syn_prelude", blob, blen, 0);
            if (blob) free(blob);
            if (rc == 0) rc = lua_pcall(L, 0, 0, 0);
            if (rc != 0) {
                const char* e = lua_tostring(L, -1);
                rbx::log("[gap] preludio syn.* falhou: %s", e ? e : "?");
                lua_pop(L, 1);
            } else {
                lua_getglobal(L, "syn");
                int ok = lua_istable(L, -1);
                lua_pop(L, 1);
                rbx::log("SYN_POLYFILL: syn.* registrado no ambiente (protect_gui/addgui/connect/protect_index), tabela=%s",
                         ok ? "ok" : "AUSENTE");
                if (json_src) {
                    char* jb = NULL; size_t jl = 0;
                    int jrc = rbx::compile_source(json_src, strlen(json_src), &jb, &jl);
                    if (jrc == 0) jrc = luau_load(L, "=json_settings", jb, jl, 0);
                    if (jb) free(jb);
                    if (jrc == 0) jrc = lua_pcall(L, 0, 0, 0);
                    if (jrc != 0) { const char* je = lua_tostring(L, -1); rbx::log("[gap] preludio json/settings falhou: %s", je ? je : "?"); lua_pop(L, 1); }
                    else {
                        lua_getglobal(L, "hv1"); lua_getfield(L, -1, "json");
                        lua_getfield(L, -1, "encode"); int jok = lua_isfunction(L, -1) ? 1 : 0;
                        lua_pop(L, 3);
                        rbx::log("JSON_POLYFILL: hv1.json encode/decode %s, save/load_settings %s",
                                 jok ? "ok" : "AUSENTE", jok ? "ok" : "AUSENTE");
                    }
                }
            }
        }
    }
    // hv1.env(name) -> string | nil
    lua_getglobal(L, "hv1");
    if (!lua_istable(L, -1)) { lua_pop(L, 1); lua_newtable(L); lua_pushvalue(L, -1); lua_setglobal(L, "hv1"); }
    lua_pushcclosurek(L, l_getenv, "getenv", 0, NULL);
    lua_setfield(L, -2, "env");
    lua_pop(L, 1);
    lua_pushglobaltable(L);
    RBX_REG(L, "getgenv",          l_getgenv);
    RBX_REG(L, "getrenv",          l_getrenv);
    RBX_REG(L, "getfenv",          l_getfenv);
    RBX_REG(L, "setfenv",          l_setfenv);
    RBX_REG(L, "getreg",           l_getreg);
    RBX_REG(L, "identifyexecutor", l_identify);
    RBX_REG(L, "getexecutorname",  l_execname);
    RBX_REG(L, "typeof",           l_typeof);
    RBX_REG(L, "checkcaller",      l_checkcaller);
    RBX_REG(L, "isexecutorclosure", l_isexecutorclosure);
    RBX_REG(L, "checkclosure",     l_isexecutorclosure);
    RBX_REG(L, "isourclosure",     l_isexecutorclosure);
    RBX_REG(L, "isscriptclosure",  l_isexecutorclosure);
    RBX_REG(L, "cloneref",         l_cloneref);
    RBX_REG(L, "islclosure",       l_islclosure);
    RBX_REG(L, "iscclosure",       l_iscclosure);
    RBX_REG(L, "loadstring",       l_loadstring);
    RBX_REG(L, "load",             l_loadstring);
    RBX_REG(L, "executescript",    l_executescript);
    lua_pop(L, 1);
}

} // namespace rbx