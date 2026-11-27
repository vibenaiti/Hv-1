// abi_fault_isolator.h — deriva a ABI de uma função desconhecida a partir de FALHAS REAIS.
//
// Dois instrumentos, com papéis distintos:
//
//   afi_derive()   — PREENCHIMENTO CEGO: struct zerada, chama, apanha a falha, decodifica a
//                    instrução, descobre o campo, preenche, repete. Serve para função cujo
//                    argumento é uma struct de ponteiros que a função desreferencia (prova:
//                    afi_test_fn no alvo de controle, 2 campos em 3 iterações).
//
//   afi_isolate()  — SONDA DE ENVENENAMENTO ORDENADA: a struct chega SEMEADA (valores reais,
//                    chamada válida), então a linha de base não falha. Depois, um qword por vez é
//                    envenenado com 0xDEADBEEF0000 (canônico e NÃO mapeado): se a chamada falhar,
//                    a falha é atribuída àquele offset — por janela de RIP (falhou DENTRO do
//                    Pfunc) ou por proveniência (o endereço inacessível é o veneno que escrevi).
//                    Cada sonda restaura o valor original e confere que L->top não mudou: nenhuma
//                    sonda pode deixar a VM alterada. É o instrumento que serve para f_call, onde
//                    preenchimento cego preencheria o ponteiro de função com lixo.
//
// O offset só é reportado como derivado quando a falha é ATRIBUÍDA (janela ou proveniência).
// Falha "a jusante" (o veneno foi lido como ponteiro e a falha aconteceu depois) é reportada como
// downstream e NÃO vira offset — sem chute.
#pragma once
#include <windows.h>
#include "lua_candidate_validator.h"

#define AFI_MAX_FAULT 8
#define AFI_MAX_FILL  8
#define AFI_MAX_PROBE 16
#define AFI_MAX_ORIGIN 8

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
    int index_reg;             // SIB index (-1 = sem index)
    int scale;                 // 1/2/4/8 quando index_reg >= 0
    long long disp;
    int is_rip_rel;
    int mem_write;             // 1 = o operando de memoria e' destino (escrita)
    int base_from_addr;        // 1 = base corrigida conferindo addr == regs[r]+disp
    char text[64];             // "mov r10,[rdx+0x18]"
};

struct AfiFill {
    unsigned int offset;
    unsigned long long value;
    char why[48];
};

// valor lido de ci+offset na semeadura -> usado para atribuir falhas de 2o nivel
struct AfiOrigin {
    unsigned long long value;
    unsigned int offset;
    int depth;                 // 0 = valor lido direto de ci
};

struct AfiProbe {
    unsigned int offset;
    unsigned long long orig, poison;
    int called, faulted;
    unsigned long long rip, addr;
    int status;                // 1 = offset desreferenciado (atribuido), 0 = sem falha, -1 = downstream
    char attrib[72];           // "in-window: [rdx+0x18]" | "provenance: endereco == veneno" | ...
};

struct AfiReport {
    int iterations;            // chamadas feitas
    int derived;               // 1 = voltou sem falha
    unsigned long long rax_last;
    AfiFault fault[AFI_MAX_FAULT];
    int n_fault;
    AfiFill fill[AFI_MAX_FILL];
    int n_fill;
    AfiProbe probe[AFI_MAX_PROBE];
    int n_probe;
    int n_derived_offsets;     // sondas com status==1
    AfiOrigin origin[AFI_MAX_ORIGIN];
    int n_origin;
    unsigned long long top_before, top_after;
    int stack_intact;          // 1 = L->top igual antes/depois das sondas
    int target_dead;           // 1 = o alvo morreu durante a derivação (estado parcial preservado)
    unsigned long long ms;
    char status[192];
};

// Decodifica a instrução e extrai o acesso [base(+index*scale)+disp]. Pura (testável sem processo).
void afi_decode(const unsigned char* insn, int len, unsigned long long rip, AfiFault* f);

// Uma chamada + decodificação da falha (sem preencher nada).
int afi_probe(RcEngine* e, unsigned long long fn, unsigned long long L, unsigned long long ci,
              unsigned long long timeout_ms, AfiFault* out);

// Laço de derivação cego: preenche ci+offset conforme as falhas até convergir.
// fill_base_reg: qual registrador é "a nossa struct" (2 = rdx). Outros viram log.
int afi_derive(RcEngine* e, unsigned long long fn, unsigned long long L, unsigned long long ci,
               int fill_base_reg, unsigned long long fill_value, int max_iter, AfiReport* out);

// Sonda ordenada sobre struct SEMEADA. poison_mask: bit n = pode envenenar ci+8n.
// window: tamanho em bytes do Pfunc a partir de fn; falha com RIP dentro dessa janela é
// atribuída ao offset direto, sem depender de o sistema preencher ExceptionInformation.
int afi_isolate(RcEngine* e, unsigned long long fn, unsigned long long L, unsigned long long ci,
                unsigned int size, unsigned long long window, unsigned int poison_mask,
                AfiReport* out);

// 1 = processo ainda vivo, 0 = morto.
int afi_alive(RcEngine* e);