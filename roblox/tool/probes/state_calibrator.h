// state_calibrator.h — calibração de estado do Luau vivo: valida TODO campo por leitura antes de
// qualquer chamada. Ver .cpp para o que é medido e por que.
#pragma once
#include <windows.h>

#define SC_MAX_TV 6

struct ScReport {
    // entradas lidas
    unsigned long long L, gt, top, node;
    unsigned int tt_byte;            // L+0x00
    unsigned int gt_tt;              // gt+0x00
    unsigned int lsizenode;          // gt+0x05
    unsigned long long node_count;   // 1<<lsizenode
    // veredito por bloco
    int lua_state_ok;                // 1 = VALID, 0 = INVALID, -1 = não verificado
    int gt_ok;
    int tstring_ok;                  // -1 = não aplicável nesta chamada
    char reason[192];                // primeiro motivo de invalidação ("INVALID_TOP", etc.)
    char tstring_info[160];          // ts=0x.. tt=5 len=.. data=0x..
    unsigned long long ms;           // custo da calibração
};

// lua_State + gt
int sc_validate(HANDLE hp, unsigned long long L, ScReport* out);

// amostra de TString: valida o TString da chave "typeof" no gt
int sc_validate_sample_tstring(DWORD pid, const char* module, unsigned long long gt, ScReport* out);

// valida UM TString: tt@0x00==5, len@0x14 != 0, data@0x18 legível
int sc_validate_tstring(HANDLE hp, unsigned long long ts, ScReport* out, unsigned long long* data_out);

// dump dos últimos n TValues da pilha (para diagnosticar rax estranho)
void sc_dump_stack(HANDLE hp, unsigned long long L, int n, char* out, size_t cap);

// formata um TValue cru em "tt=5 str=\"game\" (0x..)" / "tt=7 fn 0x.." / "tt=3 num 1.5"
void sc_fmt_tvalue(HANDLE hp, unsigned long long tv_va, char* out, size_t cap);