// luau_resolver.h — resolucao de funcoes do Luau na imagem VIVA do cliente.
//
// Por que nao ha' pattern magico: o `.text` em disco esta cifrado (entropia 8.0, medido), entao
// qualquer assinatura tem de sair da memoria viva. E um padrao de prologo so' identifica funcao se
// for UNICO — prologos genericos (push rbx/rsi/rdi) repetem milhares de vezes. Por isso este modulo
// faz tres coisas e reporta as tres com numero:
//   1. AUTO-TESTE com verdade de campo: procura a AOB de `luaD_throw` que o projeto JA' mediu
//      (RVA 0x266A470, bytes 48 83 EC 58 44 8B C2 48 8B D1 48 8D 4C 24 20 E8). Se o scanner nao
//      acha-la exatamente nessa RVA, o scanner esta' errado e nada mais vale;
//   2. CENSO: conta (e mostra os primeiros) os hits das assinaturas candidatas a lua_getglobal /
//      lua_pcall / luaL_loadstring. Unico = resolvivel; centenas = nao resolve;
//   3. VTABLE do TObject `game`: le o ponteiro e despeja entradas com o RVA de cada uma, que e' a
//      lista concreta de enderecos de metodo daquele objeto.
#pragma once
#include <windows.h>

#define LR_MAX_HITS 8

struct LrHit {
    unsigned long long rva;
    unsigned char pro[16];
};

struct LrPatternResult {
    const char* name;
    unsigned long long total;      // hits encontrados (contados ate' scan_limit)
    int kept;                      // quantos estao em hits[] (<= LR_MAX_HITS)
    LrHit hits[LR_MAX_HITS];
};

struct LrReport {
    unsigned long long base, size, scanned;
    int selftest_ok;               // AOB conhecida achada na RVA esperada
    unsigned long long selftest_rva;
    int n_patterns;
    LrPatternResult pats[4];
    unsigned long long vtable, vt_entries[16];
    int vt_count;
};

// pid/module: alvo. game_obj: TObject do `game` (0 = pular a vtable).
// limit_bytes: quantos bytes do inicio da imagem varrer (a diretiva pede <= 10 MB).
int luau_resolve(DWORD pid, const char* module, unsigned long long game_obj,
                 unsigned long long limit_bytes, LrReport* out);