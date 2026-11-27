// throw_rva.cpp — imprime a RVA e os 16 primeiros bytes de luaD_throw (e de luaD_pcall/lua_newstate como
// cross-check) DENTRO deste binario, para (a) servir de gabarito do derivador de offsets e (b) gerar a AOB
// de conteudo que o derivador usa no cliente. Nao toca o cliente.
#include <cstdint>
#include <cstdio>
#include <windows.h>

#include "lua.h"
#include "lstate.h"
#include "ldo.h"

// nao esta' em ldo.h nesta arvore (definido em ldo.cpp)
[[noreturn]] void luaD_throw(lua_State* L, int errcode);

int main()
{
    uintptr_t base = (uintptr_t)GetModuleHandleA(NULL);
    struct Sym { const char* n; uintptr_t a; };
    Sym syms[] = {
        { "luaD_throw", (uintptr_t)(void*)&luaD_throw },
        { "luaD_pcall", (uintptr_t)(void*)&luaD_pcall },
        { "lua_newstate", (uintptr_t)(void*)&lua_newstate },
    };
    for (auto& s : syms)
    {
        unsigned char* p = (unsigned char*)s.a;
        printf("SYM %s base=0x%llX va=0x%llX rva=0x%llX bytes=", s.n, (unsigned long long)base,
            (unsigned long long)s.a, (unsigned long long)(s.a - base));
        for (int i = 0; i < 16; i++)
            printf("%02X", p[i]);
        printf("\n");
    }
    return 0;
}