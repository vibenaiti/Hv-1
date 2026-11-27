// rva_calibrator.h — acha as âncoras do Luau por ESTRUTURA, sem nenhuma RVA fixa.
//
// Por que não "âncora + delta fixo" (a receita da diretiva): o delta entre funções é layout do
// linker, e muda quando o binário muda. O que é estável é o CONTEÚDO e a FORMA:
//   - `luaD_throw` tem uma sequência de instruções de campo (`sub rsp,imm8; mov r8d,edx;
//     mov rdx,rcx; lea rcx,[rsp+0x20]; call`) — AOB de 16 bytes, com variante flexível;
//   - `luaD_rawrunprotected` é o ALVO de muitos `call` cujo 3º argumento é uma CONSTANTE:
//     `lea rdx,[rip+Pfunc]` imediatamente antes do call. Isso é a assinatura que não depende de
//     endereço nenhum: (in-degree alto) + (Pfunc constante) + (Pfunc pequeno dentro do .text);
//   - `f_call` é um desses Pfuncs e o ÚNICO cuja estrutura de argumento é CallS:
//     lê [rdx] como ponteiro (qword) e [rdx+8] como inteiro (dword).
//
// A calibração devolve as RVAs medidas, com o número de ocorrências de cada assinatura. Se qualquer
// invariante falhar, `error` = "ERROR_RVA_CALIBRATION" e nenhuma RVA é publicada.
#pragma once
#include <windows.h>

#define RC_MAX_ANCHORS 4
#define RC_MAX_PFUNC   12
#define RC_MAX_CAND    8

struct RcAnchor {
    const char* name;              // "luaD_throw"
    unsigned long long rva;
    int method;                    // 1 = AOB exata, 2 = pattern flexível, 3 = grafo (in-degree+lea)
    int hits;                      // ocorrências da assinatura na .text inteira
    int validated;
    char note[128];
};

struct RcPfunc {
    unsigned long long rva;
    int q0, d0, q8, d8, tail_jmp, score;
    const char* verdict;
};

struct RvaCalReport {
    unsigned long long base, text_rva, text_size, scanned, ms;
    RcAnchor anchor[RC_MAX_ANCHORS];
    int n_anchor;
    // grafo
    int e8_sites, call_targets, rawrun_callsites, rawrun_lea_sites, rawrun_candidates;
    unsigned long long rawrun_rva, throw_rva, f_call_rva;
    long long delta_rawrun_throw;   // medido; comparado com o delta da build de referência
    int delta_matches_reference;    // 1 = mesmo delta da 0.747 (0x30)
    RcPfunc pfunc[RC_MAX_PFUNC];
    int n_pfunc;
    int f_call_candidates;          // quantos Pfuncs classificam como CallS
    int ambiguous;                  // 1 = mais de um candidato com o mesmo score
    char error[48];                 // "ERROR_RVA_CALIBRATION" ou ""
    char verdict[256];
};

// 1 = calibrou (rawrun + f_call publicados), 0 = falhou (error preenchido).
int rva_calibrate(DWORD pid, const char* module, RvaCalReport* out);