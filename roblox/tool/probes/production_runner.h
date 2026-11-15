// production_runner.h — orquestra a execução de produção em UMA passada:
//
//   abrir processo -> validar lua_State/VM -> resolver f_call (pfunc_resolver) ->
//   isolar a ABI da struct de dispatch por falha real -> executar o snippet via f_call ->
//   escrever JSON (inclusive parcial, se o alvo morrer no meio).
//
// Mecanismo de execução no alvo: NÃO é LoadLibrary/CRT — é o desvio em user32!PeekMessageW
// (RcEngine), o único vetor de chamada validado neste projeto: a chamada tem de acontecer na
// thread de mensagem do cliente. Injetar dr_interceptor.dll serve para hooks por hardware
// breakpoint (outro modo), não para chamar função arbitrária.
#pragma once
#include <windows.h>
#include "lua_candidate_validator.h"
#include "abi_fault_isolator.h"
#include "lua_executor.h"

#define PROD_MAX_STAGE 8
#define PROD_MAX_LAYOUT 16

// códigos de erro (string no JSON, nunca silêncio)
#define PROD_OK             ""
#define PROD_E_OPEN_PROCESS "ERROR_OPEN_PROCESS"
#define PROD_E_NO_MODULE    "ERROR_NO_MODULE"
#define PROD_E_ENGINE       "ERROR_CALL_ENGINE"
#define PROD_E_NO_STATE     "ERROR_NO_STATE"
#define PROD_E_INVALID_VM   "ERROR_INVALID_VM"
#define PROD_E_NO_PFUNC     "ERROR_NO_PFUNC"
#define PROD_E_TARGET_DIED  "ERROR_TARGET_DIED"
#define PROD_E_STACK_DIRTY  "ERROR_STACK_NOT_RESTORED"

struct ProdStage {
    const char* name;
    int ok;
    unsigned long long ms;
    char note[160];
};

struct ProdLayoutField {
    unsigned int offset;
    unsigned long long value;
    const char* field;      // "func (StkId)" / "+0x08" ...
    const char* source;     // "fault" (sonda atribuída) | "static" (classificação do Pfunc) | "seed"
    char evidence[96];
};

struct ProdOpts {
    DWORD pid;
    const char* module;              // nome do executável alvo (para rcm_open/module_range)
    const char* snippet;
    const char* log_dir;
    const char* out_json;
    unsigned long long state_va;     // 0 -> ERROR_NO_STATE (quem resolve é o hv_dr/state_calibrator)
    unsigned long long f_call_rva;   // 0 -> resolver por pfunc_resolver; !=0 -> explícito (teste)
    int armed;                       // 1 = autoriza a chamada real
    int derive_abi;                  // 1 = isolar a ABI por sonda de envenenamento
    unsigned int poison_mask;        // bit n = pode sondar ci+8n (0 = default seguro: só o offset 0)
    unsigned long long window;       // bytes do Pfunc para atribuir falha in-window
    unsigned long long timeout_ms;   // teto da passada inteira (0 = sem teto)
};

struct ProdReport {
    DWORD pid;
    unsigned long long base, state_va, gt;
    int state_valid;
    unsigned long long f_call_rva, f_call_va;
    char fcall_source[32];           // "pfunc_resolver" | "explicit"
    char fcall_why[96];
    int static_qword_0, static_dword_8;   // classificação estática do Pfunc (CallS?)
    int abi_attempted, abi_derived, abi_iterations, abi_probes;
    unsigned long long abi_ms;
    char abi_status[192];
    AfiReport abi;                   // laudo completo (sondas, fills, top, morte)
    ProdLayoutField layout[PROD_MAX_LAYOUT];
    int n_layout;
    int lx_ok;                       // 1 = chunk carregou E executou
    int loaded, ran, ret_tt;
    char lua_exec_status[288];
    char test_output[512];
    unsigned long long exec_ms;
    int target_alive, target_dead, stack_intact;
    unsigned long long total_ms;
    char error[48];
    char status[32];                 // SUCCESS | FAILED | READY_NOT_ARMED
    ProdStage st[PROD_MAX_STAGE];
    int n_st;
};

// Executa o fluxo. Sempre preenche o que foi medido; em falha, chama prod_write_json com o
// estado parcial antes de retornar.
int prod_run(const ProdOpts* o, ProdReport* r);

// Escreve o JSON no schema de produção. Retorna 1 em sucesso.
int prod_write_json(const ProdOpts* o, const ProdReport* r);