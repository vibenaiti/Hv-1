// mod_bit.cpp — biblioteca `bit` compativel com LuaJIT (Luarmor e hubs antigos usam).
// Implementacao real sobre uint32_t; nao e' stub: cada funcao devolve o valor computado.
#include "rbx_core.h"

#include <stdint.h>
#include <stdio.h>

extern "C" {
}

#include "lua.h"
#include "lualib.h"

namespace rbx {

static uint32_t to_u32(lua_State* L, int idx) {
    double d = luaL_checknumber(L, idx);
    int64_t i = (int64_t)d;
    return (uint32_t)(i & 0xFFFFFFFFu);
}

// LuaJIT devolve inteiro com sinal em 32 bits
static void push_i32(lua_State* L, uint32_t v) { lua_pushnumber(L, (double)(int32_t)v); }

static int l_tobit(lua_State* L)  { push_i32(L, to_u32(L, 1)); return 1; }
static int l_bnot(lua_State* L)   { push_i32(L, ~to_u32(L, 1)); return 1; }
static int l_band(lua_State* L) {
    uint32_t r = to_u32(L, 1);
    for (int i = 2; i <= lua_gettop(L); i++) r &= to_u32(L, i);
    push_i32(L, r); return 1;
}
static int l_bor(lua_State* L) {
    uint32_t r = to_u32(L, 1);
    for (int i = 2; i <= lua_gettop(L); i++) r |= to_u32(L, i);
    push_i32(L, r); return 1;
}
static int l_bxor(lua_State* L) {
    uint32_t r = to_u32(L, 1);
    for (int i = 2; i <= lua_gettop(L); i++) r ^= to_u32(L, i);
    push_i32(L, r); return 1;
}
static int l_lshift(lua_State* L) { push_i32(L, to_u32(L, 1) << (to_u32(L, 2) & 31)); return 1; }
static int l_rshift(lua_State* L) { push_i32(L, to_u32(L, 1) >> (to_u32(L, 2) & 31)); return 1; }
static int l_arshift(lua_State* L) {
    int32_t v = (int32_t)to_u32(L, 1);
    int sh = (int)(to_u32(L, 2) & 31);
    push_i32(L, (uint32_t)(v >> sh));   // >> em int32 e' aritmetico
    return 1;
}
static int l_rol(lua_State* L) {
    uint32_t v = to_u32(L, 1); int sh = (int)(to_u32(L, 2) & 31);
    push_i32(L, sh ? ((v << sh) | (v >> (32 - sh))) : v);
    return 1;
}
static int l_ror(lua_State* L) {
    uint32_t v = to_u32(L, 1); int sh = (int)(to_u32(L, 2) & 31);
    push_i32(L, sh ? ((v >> sh) | (v << (32 - sh))) : v);
    return 1;
}
static int l_bswap(lua_State* L) {
    uint32_t v = to_u32(L, 1);
    push_i32(L, ((v & 0x000000FFu) << 24) | ((v & 0x0000FF00u) << 8) |
                ((v & 0x00FF0000u) >> 8)  | ((v & 0xFF000000u) >> 24));
    return 1;
}
static int l_tohex(lua_State* L) {
    uint32_t v = to_u32(L, 1);
    int n = (int)luaL_optnumber(L, 2, 8);
    if (n < 1) n = 1;
    if (n > 8) n = 8;
    char buf[16];
    _snprintf_s(buf, sizeof(buf), _TRUNCATE, "%08X", v);
    lua_pushstring(L, buf + (8 - n));
    return 1;
}

void register_bit(lua_State* L) {
    lua_newtable(L);
    RBX_REG(L, "tobit",   l_tobit);
    RBX_REG(L, "bnot",    l_bnot);
    RBX_REG(L, "band",    l_band);
    RBX_REG(L, "bor",     l_bor);
    RBX_REG(L, "bxor",    l_bxor);
    RBX_REG(L, "lshift",  l_lshift);
    RBX_REG(L, "rshift",  l_rshift);
    RBX_REG(L, "arshift", l_arshift);
    RBX_REG(L, "rol",     l_rol);
    RBX_REG(L, "ror",     l_ror);
    RBX_REG(L, "bswap",   l_bswap);
    RBX_REG(L, "tohex",   l_tohex);
    lua_setglobal(L, "bit");
}

} // namespace rbx