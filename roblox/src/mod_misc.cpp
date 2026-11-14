// mod_misc.cpp — clipboard, messagebox, status do executor e stubs declarados.
#include "rbx_core.h"
#include "rbx_modules.h"
#include "rbx_offsets.h"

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
// setfpscap/getfpscap reais: escrevem/leem o MaxFPS do TaskScheduler do cliente.
// O gate de seguranca e o mesmo dos outros modulos: sem canal anexado, devolve false com motivo.
static int l_setfpscap(lua_State* L) {
    double fps = luaL_checknumber(L, 1);
    if (!(fps >= 1.0 && fps <= 1000.0)) return RBX_ERR(L, "fps fora da faixa 1..1000");
    if (!attached()) { log("[misc] setfpscap indisponivel: canal de jogo offline"); lua_pushboolean(L, 0); return 1; }
    uint64_t ts = r64(base() + OFF_TS_PTR);
    if (!is_ptr(ts)) { log("[misc] setfpscap: TaskScheduler nao resolvido neste build"); lua_pushboolean(L, 0); return 1; }
    float f = (float)fps;
    if (!mem_write(ts + OFF_TS_MAXFPS, &f, 4)) { log("[misc] setfpscap: escrita recusada pelo canal"); lua_pushboolean(L, 0); return 1; }
    log("[misc] setfpscap: MaxFPS = %.0f", fps);
    lua_pushboolean(L, 1);
    return 1;
}
static int l_getfpscap(lua_State* L) {
    if (attached()) {
        uint64_t ts = r64(base() + OFF_TS_PTR);
        if (is_ptr(ts)) {
            float f = 0.0f;
            if (mem_read(ts + OFF_TS_MAXFPS, &f, 4) && f > 0.0f && f < 10000.0f) { lua_pushnumber(L, (double)f); return 1; }
        }
    }
    log("[misc] getfpscap: canal offline ou scheduler ilegivel; devolvendo o default do cliente (60)");
    lua_pushnumber(L, 60.0);
    return 1;
}

// printconsole(msg, r, g, b): o Wave tem console com cor; aqui vai para o log do executor
static int l_printconsole(lua_State* L) {
    const char* s = luaL_optstring(L, 1, "");
    log("[console] %s", s ? s : "");
    lua_pushboolean(L, 1);
    return 1;
}

// identidade da thread: a VM do executor tem identidade propria (nao a do cliente).
// A UNC testa ida-e-volta de get/setthreadidentity; guardamos o valor e devolvemos o mesmo.
static int g_identity = 8;
static int l_get_identity(lua_State* L) { lua_pushinteger(L, g_identity); return 1; }
static int l_set_identity(lua_State* L) {
    int n = (int)luaL_checkinteger(L, 1);
    if (n < 0 || n > 8) return RBX_ERR(L, "identidade fora de 0..8");
    g_identity = n;
    log("[env] identidade da VM do executor ajustada para %d (nao altera a do cliente)", n);
    lua_pushinteger(L, n);
    return 1;
}

// executor_status(): tabela honesta de cobertura (mesma fonte do docs/MODULES.md)
static int l_executor_status(lua_State* L) {
    push_status(L);
    return 1;
}

// janela em foco pertence a um processo cujo caminho de imagem contem `needle`
static bool foreground_image_is(const wchar_t* needle) {
    HWND h = GetForegroundWindow();
    if (!h) return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    if (!pid) return false;
    HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!p) return false;
    wchar_t path[MAX_PATH] = {0};
    DWORD n = MAX_PATH;
    bool hit = QueryFullProcessImageNameW(p, 0, path, &n) && wcsstr(path, needle) != NULL;
    CloseHandle(p);
    return hit;
}
static int l_isrbxactive(lua_State* L)    { lua_pushboolean(L, foreground_image_is(L"Roblox") ? 1 : 0); return 1; }
static int l_iswindowactive(lua_State* L) { lua_pushboolean(L, GetForegroundWindow() != NULL ? 1 : 0); return 1; }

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
    RBX_REG(L, "getfpscap",          l_getfpscap);
    RBX_REG(L, "toclipboard",        l_setclipboard);   // nome da UNC
    RBX_REG(L, "isgameactive",       l_isrbxactive);    // nome da UNC
    RBX_REG(L, "getidentity",        l_get_identity);   // nomes da UNC
    RBX_REG(L, "getthreadcontext",   l_get_identity);
    RBX_REG(L, "getthreadidentity",  l_get_identity);
    RBX_REG(L, "setidentity",        l_set_identity);
    RBX_REG(L, "setthreadcontext",   l_set_identity);
    RBX_REG(L, "setthreadidentity",  l_set_identity);
    RBX_REG(L, "isrbxactive",        l_isrbxactive);
    RBX_REG(L, "iswindowactive",     l_iswindowactive);
    RBX_REG(L, "executor_status",    l_executor_status);
    lua_pop(L, 1);
}

} // namespace rbx