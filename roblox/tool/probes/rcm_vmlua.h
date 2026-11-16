// rcm_vmlua.h — VM Lua sintética para o alvo de controle (ver rcm_vmlua.cpp).
#pragma once

struct VmLuaInfo {
    unsigned long long l;         // lua_State fake
    unsigned long long gt;        // LuaTable fake com "typeof" e "game"
    unsigned long long stack;     // topo da pilha fake
    unsigned long long rva_ok;    // "candidato" que devolve LUA_OK + string
    unsigned long long rva_status;// devolve 7
    unsigned long long rva_fault; // provoca AV
    unsigned long long rva_loadstring;  // "loadstring" sintetico
    unsigned long long rva_chunk;       // chunk compilado sintetico
    unsigned long long rva_f_call;      // f_call sintetico (despacha CallS)
    unsigned long long rva_load5;       // "luau_load" sintetico de 5 argumentos (teste do shim)
};

int vmlua_build(VmLuaInfo* info);