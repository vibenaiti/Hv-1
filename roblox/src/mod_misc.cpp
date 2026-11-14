// mod_misc.cpp — clipboard, messagebox, status do executor e stubs declarados.
#include "rbx_core.h"
#include "rbx_modules.h"

#include <windows.h>
#include <string.h>

#include "lua.h"
#include "lualib.h"

namespace rbx {

static int l_setclipboard(lua_State* L) {
    size_t n = 0;
    const char* s = luaL_checklstring(L, 1, &n);
    if (!OpenClipboard(NULL)) return RBX_ERR(L, "clipboard ocupado (err=%lu)", GetLastError());
    EmptyClipboard();
    HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE, n + 1);
    if (!h) { CloseClipboard(); return RBX_ERR(L, "sem memoria"); }
    void* dst = GlobalLock(h);
    memcpy(dst, s, n);
    ((char*)dst)[n] = 0;
    GlobalUnlock(h);
    if (!SetClipboardData(CF_TEXT, h)) { GlobalFree(h); CloseClipboard(); return RBX_ERR(L, "SetClipboardData falhou"); }
    CloseClipboard();
    lua_pushboolean(L, 1);
    return 1;
}

static int l_getclipboard(lua_State* L) {
    if (!OpenClipboard(NULL)) { lua_pushstring(L, ""); return 1; }
    HANDLE h = GetClipboardData(CF_TEXT);
    if (!h) { CloseClipboard(); lua_pushstring(L, ""); return 1; }
    const char* s = (const char*)GlobalLock(h);
    lua_pushstring(L, s ? s : "");
    GlobalUnlock(h);
    CloseClipboard();
    return 1;
}

static int l_messagebox(lua_State* L) {
    const char* text = luaL_checkstring(L, 1);
    const char* cap  = luaL_optstring(L, 2, RBX_EXECUTOR);
    int flags = (int)luaL_optinteger(L, 3, 0);
    lua_pushinteger(L, MessageBoxA(GetActiveWindow(), text, cap, (UINT)flags));
    return 1;
}

static int l_hvversion(lua_State* L) { lua_pushstring(L, RBX_EXECUTOR " " RBX_VERSION); return 1; }

static int l_queue_on_teleport(lua_State* L) {
    (void)L;
    log("[misc] queue_on_teleport indisponivel: sem gancho de teleporte no canal fisico");
    lua_pushboolean(L, 0);
    return 1;
}
static int l_setfpscap(lua_State* L) {
    (void)L;
    log("[misc] setfpscap indisponivel: exigiria escrever no scheduler do cliente");
    lua_pushboolean(L, 0);
    return 1;
}

// printconsole(msg, r, g, b): o Wave tem console com cor; aqui vai para o log do executor
static int l_printconsole(lua_State* L) {
    const char* s = luaL_optstring(L, 1, "");
    log("[console] %s", s ? s : "");
    lua_pushboolean(L, 1);
    return 1;
}

// identidade da thread: nossa VM roda com identidade unica (8). Mudar exigiria in-process.
static int l_get_identity(lua_State* L) { lua_pushinteger(L, 8); return 1; }
static int l_set_identity(lua_State* L) {
    (void)L;
    log("[env] set_thread_identity indisponivel: VM externa com identidade unica (8)");
    lua_pushboolean(L, 0);
    return 1;
}

// executor_status(): tabela honesta de cobertura (mesma fonte do docs/MODULES.md)
static int l_executor_status(lua_State* L) {
    push_status(L);
    return 1;
}

void register_misc(lua_State* L) {
    lua_pushglobaltable(L);
    RBX_REG(L, "setclipboard",       l_setclipboard);
    RBX_REG(L, "writeclipboard",     l_setclipboard);
    RBX_REG(L, "write_clipboard",    l_setclipboard);
    RBX_REG(L, "getclipboard",       l_getclipboard);
    RBX_REG(L, "messagebox",         l_messagebox);
    RBX_REG(L, "hv_version",         l_hvversion);
    RBX_REG(L, "queue_on_teleport",  l_queue_on_teleport);
    RBX_REG(L, "queueonteleport",    l_queue_on_teleport);   // alias Wave/outros executores
    RBX_REG(L, "printconsole",       l_printconsole);
    RBX_REG(L, "get_thread_identity", l_get_identity);
    RBX_REG(L, "set_thread_identity", l_set_identity);
    RBX_REG(L, "setfpscap",          l_setfpscap);
    RBX_REG(L, "executor_status",    l_executor_status);
    lua_pop(L, 1);
}

} // namespace rbx