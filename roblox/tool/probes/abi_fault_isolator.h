// abi_fault_isolator.h — deriva a ABI de uma função desconhecida a partir de FALHAS REAIS.
//
// Como funciona: a guarda VEH do RcEngine já captura a exceção e devolve o controle. Agora ela
// também grava ExceptionCode, RIP, RCX, RDX, R8 e R9 do instante da falha. Com o RIP, o driver lê
// os bytes da instrução que faltou e decodifica o acesso de memória ([base+disp]); se a base for a
// nossa struct, o deslocamento é um campo a preencher. Preenche, repete, até a chamada voltar sem
// falha (ou estourar o limite de iterações).
#pragma once
#include <windows.h>
#include "lua_candidate_validator.h"

#define AFI_MAX_FAULT 8
#define AFI_MAX_FILL  8

struct AfiFault {
    int valid;
    unsigned long long code, rip, rcx, rdx, r8, r9;
    unsigned long long addr;         // endereco inacessivel (info[1] ou calculado da instrucao)
    unsigned long long nparams;      // NumberParameters do ExceptionRecord
    unsigned long long regs[16];     // GPRs no instante da falha (0=rax .. 15=r15)
    unsigned char insn[16];
    int insn_len;
    int base_reg;              // 0=rax .. 15=r15, -1 = sem base
    char base_name[8];
    long long disp;
    int is_rip_rel;
    char text[64];             // "mov r10,[rdx+0x18]"
};

struct AfiFill {
    unsigned int offset;
    unsigned long long value;
    char why[40];
};

struct AfiReport {
    int iterations;            // chamadas feitas
    int derived;               // 1 = voltou sem falha
    unsigned long long rax_last;
    AfiFault fault[AFI_MAX_FAULT];
    int n_fault;
    AfiFill fill[AFI_MAX_FILL];
    int n_fill;
    unsigned long long ms;
    char status[160];
};

// Decodifica a instrução e extrai o acesso [base+disp]. Pura (testável sem processo).
void afi_decode(const unsigned char* insn, int len, unsigned long long rip, AfiFault* f);

// Uma chamada + decodificação da falha (sem preencher nada).
int afi_probe(RcEngine* e, unsigned long long fn, unsigned long long L, unsigned long long ci,
              unsigned long long timeout_ms, AfiFault* out);

// Laço de derivação: preenche ci+offset conforme as falhas até convergir.
// fill_base_reg: qual registrador é "a nossa struct" (2 = rdx). Outros são ignorados (viram log).
int afi_derive(RcEngine* e, unsigned long long fn, unsigned long long L, unsigned long long ci,
               int fill_base_reg, unsigned long long fill_value, int max_iter, AfiReport* out);