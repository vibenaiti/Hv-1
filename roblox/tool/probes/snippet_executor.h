// snippet_executor.h — compila (via loadstring, medido: exposto nas globais) e executa o snippet
// no VM vivo, com o candidato validado. Ver .cpp para o que e' medido vs. refutado.
#pragma once
#include <windows.h>
#include "lua_candidate_validator.h"

struct SxReport {
    unsigned long long cand_va;
    unsigned long long cand_rva;
    unsigned long long snippet_va;      // pagina RWX com a TString fabricada
    unsigned int       source_len;
    int  load_attempted;
    int  load_ok;                       // loadstring devolveu funcao
    char load_err[160];                 // mensagem de erro do Luau, quando houve
    unsigned long long load_ms;
    int  ran;                           // o chunk executou
    unsigned long long run_rax;         // status devolvido pelo candidato
    int  run_faulted;
    int  ret_tt;                        // tag do TValue de retorno do chunk
    char test_output[512];              // saida capturada (log do cliente) ou retorno
    char fallback[96];                  // qual caminho foi usado
    int  cal_ok;                        // calibração de estado antes de cada pcall
    char cal_reason[96];
    unsigned long long exec_ms;
};

// Executa `source` no lua_State L usando o candidato cand_va (assinatura lua_pcall).
// log_dir: pasta de logs do cliente (para capturar o print). Pode ser NULL.
int sx_execute(RcEngine* e, unsigned long long L, unsigned long long gt, unsigned long long cand_va,
               const char* source, const char* log_dir, SxReport* out);
// igual, com modulo parametrizado (alvo de controle)
int sx_execute_mod(RcEngine* e, const char* module, unsigned long long L, unsigned long long gt,
                   unsigned long long cand_va, const char* source, const char* log_dir, SxReport* out);