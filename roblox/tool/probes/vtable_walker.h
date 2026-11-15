// vtable_walker.h — procura a vtable real a partir do TValue do `game` (nada presumido).
#pragma once
#include <windows.h>

struct VwReport {
    unsigned long long tvalue, tt;
    int candidates;                       // campos que parecem ponteiro de objeto (heap)
    unsigned long long cand[8];
    int vt_found;                         // quantos candidatos tinham qword apontando p/ a imagem
    unsigned long long vtable;            // a que achou (0 = nenhuma)
    int vt_count, vt_in_module;
    unsigned long long vt_entries[16];
};

// module: nome do executavel alvo. tvalue: endereco do TValue do global `game`.
int vtable_walk(DWORD pid, const char* module, unsigned long long tvalue, VwReport* out);