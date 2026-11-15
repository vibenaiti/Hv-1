// pfunc_resolver.h — acha o Pfunc que cada nó passa a luaD_rawrunprotected e classifica por
// ESTRUTURA (é o que separa f_call de closepaux/parser/resume sem chamar nada).
#pragma once
#include <windows.h>
#include "luau_xref_scanner.h"

#define PR_MAX 32

struct PrEntry {
    unsigned long long node_rva;      // nó que chama rawrun
    unsigned long long call_rva;      // o `call rawrun` dentro dele
    unsigned long long pfunc_rva;     // alvo do `lea rdx,[rip+d]` imediatamente antes
    unsigned int first8[8];           // primeiros bytes do Pfunc
    int reads_qword_at_0;             // 48 8B /r com rm=rdx -> [rdx] ponteiro  (CallS)
    int reads_dword_at_0;             // 8B /r com rm=rdx  -> [rdx] inteiro  (nível/status)
    int reads_qword_at_8;             // [rdx+8] ponteiro
    int reads_dword_at_8;             // [rdx+8] inteiro (nresults)
    int tail_jmp;                     // termina em jmp (tail-call para luaD_call/execute)
    int score;                        // ranking para f_call
    const char* verdict;              // "f_call?", "closepaux?", "desconhecido"
};

struct PrReport {
    int n;
    PrEntry e[PR_MAX];
    unsigned long long f_call_rva;    // 0 = não resolvido
    const char* best_why;
    unsigned long long ms;            // custo da resolução (campo novo; medido na próxima rodada)
};

// Lê e classifica. Não chama nada: só leitura de imagem.
int pr_resolve(DWORD pid, const char* module, const XsReport* xs, PrReport* out);

// Classificação pura (sem memória): usada pelo resolver e por teste unitário.
void pr_classify_bytes(const unsigned char* b, size_t n, PrEntry* e);