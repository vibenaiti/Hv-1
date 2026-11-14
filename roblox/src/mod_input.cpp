// mod_input.cpp — input de teclado/mouse por SendInput (nivel de SO, sem tocar no processo).
// Substitui o `system("mo-input.exe ...")` do 1.0: um CreateProcess por tecla era caro e fragil.
#include "rbx_core.h"

#include <windows.h>
#include <string.h>

#include "lua.h"
#include "lualib.h"

namespace rbx {

static int key_to_vk(const char* k) {
    if (!k || !*k) return 0;
    static const struct { const char* name; int vk; } names[] = {
        {"space", VK_SPACE}, {"enter", VK_RETURN}, {"return", VK_RETURN}, {"tab", VK_TAB},
        {"escape", VK_ESCAPE}, {"esc", VK_ESCAPE}, {"backspace", VK_BACK}, {"delete", VK_DELETE},
        {"insert", VK_INSERT}, {"home", VK_HOME}, {"end", VK_END},
        {"pageup", VK_PRIOR}, {"pagedown", VK_NEXT},
        {"up", VK_UP}, {"down", VK_DOWN}, {"left", VK_LEFT}, {"right", VK_RIGHT},
        {"shift", VK_SHIFT}, {"lshift", VK_LSHIFT}, {"rshift", VK_RSHIFT},
        {"control", VK_CONTROL}, {"ctrl", VK_CONTROL}, {"lcontrol", VK_LCONTROL}, {"rcontrol", VK_RCONTROL},
        {"alt", VK_MENU}, {"lalt", VK_LMENU}, {"ralt", VK_RMENU},
        {"capslock", VK_CAPITAL}, {"numlock", VK_NUMLOCK}, {"scrolllock", VK_SCROLL},
        {"f1", VK_F1}, {"f2", VK_F2}, {"f3", VK_F3}, {"f4", VK_F4}, {"f5", VK_F5}, {"f6", VK_F6},
        {"f7", VK_F7}, {"f8", VK_F8}, {"f9", VK_F9}, {"f10", VK_F10}, {"f11", VK_F11}, {"f12", VK_F12},
    };
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++)
        if (!_stricmp(k, names[i].name)) return names[i].vk;

    if (strlen(k) == 1) {
        SHORT v = VkKeyScanA(k[0]);
        if (v != -1) return v & 0xFF;
        if (k[0] >= 'a' && k[0] <= 'z') return k[0] - 'a' + 'A';
        if (k[0] >= 'A' && k[0] <= 'Z') return k[0];
        if (k[0] >= '0' && k[0] <= '9') return k[0];
    }
    return (int)strtoul(k, NULL, 16);   // aceita VK numerico/hex (ex.: "0x1B")
}

static void key_send(int vk, bool up) {
    INPUT in;
    memset(&in, 0, sizeof(in));
    in.type = INPUT_KEYBOARD;
    in.ki.wVk = (WORD)vk;
    in.ki.wScan = (WORD)MapVirtualKeyA((UINT)vk, MAPVK_VK_TO_VSC);
    in.ki.dwFlags = up ? KEYEVENTF_KEYUP : 0;
    SendInput(1, &in, sizeof(in));
}

static int l_keypress(lua_State* L) {
    int vk = key_to_vk(luaL_checkstring(L, 1));
    if (!vk) return RBX_ERR(L, "tecla desconhecida");
    key_send(vk, false);
    key_send(vk, true);
    lua_pushboolean(L, 1);
    return 1;
}
static int l_keydown(lua_State* L) {
    int vk = key_to_vk(luaL_checkstring(L, 1));
    if (!vk) return RBX_ERR(L, "tecla desconhecida");
    key_send(vk, false);
    lua_pushboolean(L, 1);
    return 1;
}
static int l_keyup(lua_State* L) {
    int vk = key_to_vk(luaL_checkstring(L, 1));
    if (!vk) return RBX_ERR(L, "tecla desconhecida");
    key_send(vk, true);
    lua_pushboolean(L, 1);
    return 1;
}
static int l_iskeydown(lua_State* L) {
    int vk = key_to_vk(luaL_checkstring(L, 1));
    lua_pushboolean(L, vk && (GetAsyncKeyState(vk) & 0x8000));
    return 1;
}

static void mouse_flags(DWORD flags) {
    INPUT in;
    memset(&in, 0, sizeof(in));
    in.type = INPUT_MOUSE;
    in.mi.dwFlags = flags;
    SendInput(1, &in, sizeof(in));
}
static int l_mouse1click(lua_State* L) {
    mouse_flags(MOUSEEVENTF_LEFTDOWN);
    mouse_flags(MOUSEEVENTF_LEFTUP);
    lua_pushboolean(L, 1);
    return 1;
}
static int l_mouse1press(lua_State* L)   { mouse_flags(MOUSEEVENTF_LEFTDOWN);  lua_pushboolean(L, 1); return 1; }
static int l_mouse1release(lua_State* L) { mouse_flags(MOUSEEVENTF_LEFTUP);    lua_pushboolean(L, 1); return 1; }
static int l_mouse2click(lua_State* L) {
    mouse_flags(MOUSEEVENTF_RIGHTDOWN);
    mouse_flags(MOUSEEVENTF_RIGHTUP);
    lua_pushboolean(L, 1);
    return 1;
}
static int l_mouse2press(lua_State* L)   { mouse_flags(MOUSEEVENTF_RIGHTDOWN); lua_pushboolean(L, 1); return 1; }
static int l_mouse2release(lua_State* L) { mouse_flags(MOUSEEVENTF_RIGHTUP);   lua_pushboolean(L, 1); return 1; }

static int l_mousemoveabs(lua_State* L) {
    int x = (int)luaL_checkinteger(L, 1), y = (int)luaL_checkinteger(L, 2);
    lua_pushboolean(L, SetCursorPos(x, y) != 0);
    return 1;
}
static int l_mousemoverel(lua_State* L) {
    int dx = (int)luaL_checkinteger(L, 1), dy = (int)luaL_checkinteger(L, 2);
    INPUT in;
    memset(&in, 0, sizeof(in));
    in.type = INPUT_MOUSE;
    in.mi.dx = dx;
    in.mi.dy = dy;
    in.mi.dwFlags = MOUSEEVENTF_MOVE;
    lua_pushboolean(L, SendInput(1, &in, sizeof(in)) == 1);
    return 1;
}
static int l_mousescroll(lua_State* L) {
    int d = (int)luaL_checkinteger(L, 1);
    INPUT in;
    memset(&in, 0, sizeof(in));
    in.type = INPUT_MOUSE;
    in.mi.mouseData = (DWORD)(d * WHEEL_DELTA);
    in.mi.dwFlags = MOUSEEVENTF_WHEEL;
    lua_pushboolean(L, SendInput(1, &in, sizeof(in)) == 1);
    return 1;
}

void register_input(lua_State* L) {
    lua_pushglobaltable(L);
    RBX_REG(L, "keypress",   l_keypress);
    RBX_REG(L, "keyrelease", l_keyup);
    RBX_REG(L, "keyclick",   l_keypress);
    RBX_REG(L, "keydown",    l_keydown);
    RBX_REG(L, "keyup",      l_keyup);
    RBX_REG(L, "iskeydown",  l_iskeydown);
    RBX_REG(L, "click",      l_mouse1click);
    RBX_REG(L, "mousedown",  l_mouse1press);
    RBX_REG(L, "mouseup",    l_mouse1release);
    RBX_REG(L, "mouse1click",    l_mouse1click);
    RBX_REG(L, "mouse1press",    l_mouse1press);
    RBX_REG(L, "mouse1release",  l_mouse1release);
    RBX_REG(L, "mouse2click",    l_mouse2click);
    RBX_REG(L, "mouse2press",    l_mouse2press);
    RBX_REG(L, "mouse2release",  l_mouse2release);
    RBX_REG(L, "mousemoveabs",   l_mousemoveabs);
    RBX_REG(L, "mousemoverel",   l_mousemoverel);
    RBX_REG(L, "mousescroll",    l_mousescroll);
    lua_pop(L, 1);
}

} // namespace rbx