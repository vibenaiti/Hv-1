// mod_console.cpp — console de script (UNC console.*) ligado ao log do executor.
#include "rbx_core.h"

#include <windows.h>
#include <string.h>

#include "lua.h"
#include "lualib.h"

namespace rbx {

static bool g_console_open = false;

static int l_create(lua_State* L)  { g_console_open = true;  log("[console] criado");  return 0; }
static int l_show(lua_State* L)    { g_console_open = true;  log("[console] visivel"); return 0; }
static int l_hide(lua_State* L)    { g_console_open = false; return 0; }
static int l_clear(lua_State* L)   { log("[console] limpo"); return 0; }
static int l_destroy(lua_State* L) { g_console_open = false; return 0; }

// consoleinput/rconsoleinput: nao ha stdin interativo no painel. Devolve "" e DIZ isso no log
// (a UNC testa a existencia e o tipo; um valor vazio honesto e melhor que nil silencioso).
static int l_consoleinput(lua_State* L) {
    (void)L;
    log("[console] consoleinput: sem stdin interativo neste desenho; devolvendo string vazia");
    lua_pushstring(L, "");
    return 1;
}

// titulo do console (rconsolename/rconsolesettitle do Wave): guardado e ecoado no log
static char g_console_title[128] = "HV-2";
static int l_name(lua_State* L) {
    const char* s = luaL_optstring(L, 1, "");
    if (s && *s) strncpy_s(g_console_title, sizeof(g_console_title), s, _TRUNCATE);
    log("[console] titulo: %s", g_console_title);
    return 0;
}

static int l_print(lua_State* L) {
    const char* s = luaL_optstring(L, 1, "");
    log("[out] %s", s);
    return 0;
}
static int l_info(lua_State* L) {
    const char* s = luaL_optstring(L, 1, "");
    log("[info] %s", s);
    return 0;
}
static int l_warn(lua_State* L) {
    const char* s = luaL_optstring(L, 1, "");
    log("[warn] %s", s);
    return 0;
}
static int l_err(lua_State* L) {
    const char* s = luaL_optstring(L, 1, "");
    log("[erro] %s", s);
    return 0;
}

void register_console(lua_State* L) {
    lua_pushglobaltable(L);
    RBX_REG(L, "rconsoleprint", l_print);
    RBX_REG(L, "rconsoleinfo",  l_info);
    RBX_REG(L, "rconsolewarn",  l_warn);
    RBX_REG(L, "rconsoleerr",   l_err);
    RBX_REG(L, "rconsoleclear", l_clear);
    RBX_REG(L, "consolecreate", l_create);
    RBX_REG(L, "consoleshow",   l_show);
    RBX_REG(L, "consolehide",   l_hide);
    RBX_REG(L, "rconsolehide",  l_hide);      // alias direto do Wave
    RBX_REG(L, "rconsoledebug", l_info);
    RBX_REG(L, "consoleclear",  l_clear);
    RBX_REG(L, "consoledestroy", l_destroy);
    RBX_REG(L, "rconsolecreate",  l_create);      // aliases diretos do Wave
    RBX_REG(L, "rconsoledestroy", l_destroy);
    RBX_REG(L, "rconsolename",    l_name);
    RBX_REG(L, "rconsolesettitle", l_name);
    RBX_REG(L, "consolesettitle", l_name);        // nomes da UNC
    RBX_REG(L, "consoleprint",    l_print);
    RBX_REG(L, "consoleinput",    l_consoleinput);
    RBX_REG(L, "rconsoleinput",   l_consoleinput);
    RBX_REG(L, "warn",          l_warn);
    lua_pop(L, 1);
}

} // namespace rbx