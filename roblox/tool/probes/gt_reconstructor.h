// gt_reconstructor.h — reconstrói a tabela global (`gt`) a partir de uma ÂNCORA DE CONTEÚDO,
// sem depender de nenhum offset fixo de tabela/estado.
//
// Cadeia (cada elo é validado por leitura real, não por suposição):
//   1. bytes "typeof" na memória  -> TString (cabeçalho descoberto pelo content_anchor_scanner)
//   2. qword == ts (o TString)    -> TValue de CHAVE (tt==5 em +0x0C) dentro de um nó de tabela
//   3. nó - k*0x20                -> início do vetor de nós (caminhando para trás enquanto os
//                                    vizinhos parecem TValues)
//   4. qword == início do vetor   -> campo `node` da LuaTable: o endereço cujo byte é 6 (tt=table)
//                                    com lsizenode coerente é o `gt` -> offset DESCOBERTO
//   5. valida o gt                -> a tabela contém a chave "typeof" (e conta outras chaves)
//   6. qword == gt                -> o campo do lua_State que aponta para a tabela global; o
//                                    candidato a L é validado por impressão digital da pilha
#pragma once
#include <windows.h>
#include "content_anchor_scanner.h"

#define GT_MAX_REF 256
#define GT_MAX_KEYS 12

struct GtKey {
    char name[24];
    int tt;
    unsigned long long value;
};

struct GtReport {
    // âncora
    CaReport ca;
    unsigned long long anchor_ts, anchor_data;
    int anchor_layout;
    // nós e tabela
    int key_refs;                       // TValues que referenciam o TString
    unsigned long long node_start;
    int node_slots;                     // quantos nós no vetor (caminhando para trás)
    unsigned long long gt;              // tabela global reconstruída
    unsigned int gt_tt_off, gt_lsize_off, gt_node_off;   // MEDIDOS
    int gt_lsizenode;
    int keys_found;
    GtKey key[GT_MAX_KEYS];             // chaves lidas da tabela
    int has_typeof, has_game;
    // estado
    int state_candidates;
    unsigned long long state;           // lua_State encontrado
    unsigned int state_gt_off;          // offset do campo que aponta para gt (MEDIDO)
    int state_tt_value;                 // tag do objeto no offset 0 (MEDIDA)
    int state_stack_ok;
    // escopo e custo
    int scope_region;                   // 1 = buscas 3/4 restritas à região da âncora
    unsigned long long scope_lo, scope_hi;
    // método e custo (medidos separadamente: a varredura da âncora domina)
    int method;                          // 1 = RESTRICTED (janela de ±4 MB da âncora), 2 = GLOBAL
    char method_name[12];
    int window_used;                     // 1 = a navegação coube na janela
    unsigned long long window_lo, window_hi;
    unsigned long long ms_anchor, ms_nav;
    unsigned long long scanned, ms;
    char maps_path[64];
    char error[32];                     // "ERROR_NO_VALID_GT" ou ""
    char verdict[256];
};

// 1 = reconstruiu gt (e, quando possível, o lua_State), 0 = falhou (error preenchido).
int gt_reconstruct(DWORD pid, const char* module, GtReport* out);

// acha endereços 8-alinhados cujo qword == value (escopo opcional em [lo,hi); 0,0 = global)
int gt_find_ptrs(DWORD pid, unsigned long long value, unsigned long long lo, unsigned long long hi,
                 unsigned long long* out, int max, unsigned long long* scanned);