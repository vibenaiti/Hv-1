// lua_executor.h — execução de chunk Lua via f_call (dispatch), sem lua_pcall.
//
// Por que f_call e não lua_pcall: medido (P1.4/P1.5) — nenhum dos 12–13 nós aceita a assinatura
// de lua_pcall, e luaD_pcall não existe como corpo separado. O Pfunc do nó 0x268EC90 lê
// [rdx]=ponteiro e [rdx+8]=inteiro, que é a struct CallS{StkId func; int nresults}: f_call.
// Chamar f_call(L, &CallS) é chamar a função que está no slot, sem proteção — o que dá execução.
#pragma once
#include <windows.h>
#include "lua_candidate_validator.h"
#include "abi_fault_isolator.h"
#include "production_optimizer.h"

struct LxReport {
    unsigned long long f_call_va;
    int   cal_ok;
    char  cal_reason[96];
    int   load_called;               // f_call(loadstring, src) executou
    int   loaded;                    // retornou função (tt=7)
    char  load_err[128];
    int   run_called;                // f_call(chunk) executou
    int   ran;                       // chunk devolveu algo
    int   ret_tt;
    char  test_output[320];
    unsigned long long ms;
    unsigned long long stack_top;    // top ao final (para diagnóstico)
    // derivação de ABI (opcional, --derive-abi): offsets descobertos por fault isolation
    int abi_attempted, abi_derived, abi_iterations, n_abi_offsets;
    int abi_abort;                   // 1 = execucao abortada porque o isolamento nao validou a CallS
    unsigned int abi_offsets[8];
    unsigned long long abi_ms;
    char abi_status[128];
};

// e: motor de chamada; module: nome do executável alvo; fcall_va: VA de f_call
int lx_execute(RcEngine* e, const char* module, unsigned long long L, unsigned long long gt,
               unsigned long long fcall_va, const char* source, const char* log_dir, LxReport* out);
// igual, com derivação de ABI antes da execução (cada iteração é uma chamada REAL em f_call)
int lx_execute_derive(RcEngine* e, const char* module, unsigned long long L, unsigned long long gt,
                      unsigned long long fcall_va, const char* source, const char* log_dir,
                      int derive, LxReport* out);
// Derivar-por-sonda e executar na MESMA passada: a CallS é montada com a chamada real
// (func = slot da função), então a sonda de envenenamento só mexe em campos da struct — nunca na
// VM — e o resultado é atribuído por janela de RIP ou proveniência. abi_out recebe o laudo.
// poison_mask: bit n libera sondar ci+8n; window: tamanho do Pfunc para atribuição in-window.
int lx_execute_abi(RcEngine* e, const char* module, unsigned long long L, unsigned long long gt,
                   unsigned long long fcall_va, const char* source, const char* log_dir,
                   int isolate, unsigned int poison_mask, unsigned long long window,
                   AfiReport* abi_out, LxReport* out);
// igual, com cache de layout da ABI: se o cache validar na struct viva, a sonda é dispensada.
int lx_execute_abi_cached(RcEngine* e, const char* module, unsigned long long L, unsigned long long gt,
                          unsigned long long fcall_va, const char* source, const char* log_dir,
                          int isolate, unsigned int poison_mask, unsigned long long window,
                          PoAbiCache* abi_cache, AfiReport* abi_out, LxReport* out);