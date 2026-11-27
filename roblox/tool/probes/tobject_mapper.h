// tobject_mapper.h — mapeia o layout do TObject do `game` SEM presumir vtable em +0x00.
//
// Medido na sessao anterior (probe_game_layout.py, cliente 18144): o TValue do global `game`
// (TT_VAL=8) NAO tem ponteiro de imagem em +0x00 — os campos sao ponteiros de heap. Por isso este
// modulo varre os 8 primeiros qwords e, para cada ponteiro de heap, entra UM nivel no objeto
// apontado e procura ali um qword que caia na imagem cujas ENTRADAS tambem caiam na imagem
// (definicao operacional de vtable). Nome: procura ponteiro para string ASCII "Game"/"DataModel".
#pragma once
#include <windows.h>

#define TM_MAX_FIELDS 32
#define TM_NO_OFFSET  0xFFFFFFFFu

struct TmField {
    unsigned int off;
    unsigned long long val;
    int kind;                 // 0=pequeno/zero 1=imagem 2=heap 3=outro
    char ascii[40];           // se o valor aponta para string legivel, guarda o prefixo
};

struct TmReport {
    unsigned long long obj, base, image_size;
    unsigned char head[16];
    int fields;
    TmField f[TM_MAX_FIELDS];
    unsigned int vtable_offset;      // TM_NO_OFFSET = nao achado
    unsigned long long vtable;
    int vt_count, vt_in_image;
    unsigned long long vt_entries[8];
    unsigned int name_offset;        // TM_NO_OFFSET = nao achado
    char name_str[64];
    // um nivel abaixo: primeiro campo de heap do `game` que tem vtable propria
    unsigned long long sub_obj;
    unsigned int sub_vtable_offset;
    unsigned long long sub_vtable;
    int sub_vt_in_image;
};

int tobject_map(DWORD pid, const char* module, unsigned long long game_obj, TmReport* out);

// Acha o TValue de uma chave string na tabela de globais (LuaTable medido: tt@0, node@0x28).
// Devolve 1 e preenche tvalue_addr (endereco do TValue de VALOR na tabela), value e tt.
int tobject_find_global(DWORD pid, const char* module, unsigned long long gt, const char* key,
                        unsigned long long* tvalue_addr, unsigned long long* value, int* tt);