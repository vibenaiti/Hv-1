// callinfo_fingerprinter.h — constrói/preenche a struct que a função desconhecida espera em RDX.
#pragma once
#include <windows.h>
#include "lua_candidate_validator.h"

#define CIF_MAX_FIELDS 8

struct CifField {
    unsigned int offset;
    unsigned long long value;
    char field[24];        // nome inferido ("func?"/"nresults?"/"+0x18")
};

struct CifLayout {
    unsigned long long ci_va;      // endereço da struct no alvo
    unsigned long long ci_size;
    int n;
    CifField f[CIF_MAX_FIELDS];
    int func_offset;               // offset cujo conteúdo é um TValue tt=7 (-1 = não achado)
    char why[128];
};

// Aloca (RWX, zerada) e devolve o endereço; size é arredondado para página.
int cif_alloc(RcEngine* e, unsigned long long size, unsigned long long* va, unsigned long long* real_size);

// Escreve um qword num campo e registra no layout.
int cif_set(RcEngine* e, CifLayout* lay, unsigned int off, unsigned long long val, const char* field);

// Zera todos os campos registrados (para recomeçar a derivação).
void cif_reset_layout(CifLayout* lay);

// Percorre os qwords da struct procurando um TValue com tt==7 (função); devolve o offset ou -1.
int cif_scan_for_function(RcEngine* e, CifLayout* lay, unsigned long long ci, unsigned long long size);