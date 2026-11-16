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
#include "rva_calibrator.h"
#include "gt_reconstructor.h"
#include "bootstrap_waiter.h"
#include "state_fingerprinter.h"
#include "production_optimizer.h"
#include "scenario_handler.h"
#include "telemetry_collector.h"
#include "build_detector.h"

#define PROD_MAX_STAGE 24   // o pipeline tem ~14 estagios; 8 truncava a lista no JSON (medido)
#define PROD_MAX_LAYOUT 16

// códigos de erro (string no JSON, nunca silêncio)
#define PROD_OK             ""
#define PROD_E_OPEN_PROCESS "ERROR_OPEN_PROCESS"
#define PROD_E_NO_MODULE    "ERROR_NO_MODULE"
#define PROD_E_ENGINE       "ERROR_CALL_ENGINE"
#define PROD_E_NO_STATE     "ERROR_NO_STATE"
#define PROD_E_INVALID_VM   "ERROR_INVALID_VM"
#define PROD_E_NO_PFUNC     "ERROR_NO_PFUNC"
#define PROD_E_NO_VALID_RVA "ERROR_NO_VALID_RVA"
#define PROD_E_NO_VALID_GT  "ERROR_NO_VALID_GT"
#define PROD_E_NO_DM        "ERROR_NO_DM"
#define PROD_E_NO_ANCORA    "ERROR_NO_ANCORA"
#define PROD_E_GT_LAYOUT    "ERROR_GT_LAYOUT"
#define PROD_E_BOOTSTRAP    "ERROR_BOOTSTRAP_TIMEOUT"
#define PROD_E_RVA_CAL      "ERROR_RVA_CALIBRATION"
#define PROD_E_TARGET_DIED  "ERROR_TARGET_DIED"
#define PROD_E_STACK_DIRTY  "ERROR_STACK_NOT_RESTORED"
#define PROD_E_LB_UNAVAIL   "ERROR_LOCAL_BOOTSTRAP_UNAVAILABLE"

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
    int use_pfunc_resolver;          // 1 = se a calibração/tabela falharem, tenta o XREF/pfunc (diagnóstico)
    int wait_dm;                     // 1 = espera o DataModel antes de tentar o gt (default quando state_va==0)
    unsigned long long dm_timeout_ms;// 0 -> 60000
    unsigned long long dm_poll_ms;   // 0 -> 2000
    unsigned long long dm_scan_budget_ms;   // teto da varredura TObject por poll (0 -> 4000)
    const char* fp_needle;           // âncora primária do fingerprint (0 -> "typeof")
    // ---- otimização/cenários (v3.5.39)
    int use_cache;                   // 1 (default) = tenta rva_cache/gt_cache antes de gastar tempo
    const char* rva_cache_path;      // 0 -> C:\hv\rva_cache.json
    const char* state_cache_path;    // 0 -> C:\hv\gt_cache.json
    const char* snippet_name;        // 0 -> "hv_snippet"
    const char* abi_cache_path;      // 0 -> C:\hv\abi_cache.json
    unsigned long long net_wait_ms;  // teto da espera de rede no cenário UNSTABLE_NETWORK (0 -> 30000)          // 1 = se a calibração/tabela falharem, tenta o XREF/pfunc (diagnóstico)
    unsigned int poison_mask;        // bit n = pode sondar ci+8n (0 = default seguro: só o offset 0)
    unsigned long long window;       // bytes do Pfunc para atribuir falha in-window
    unsigned long long timeout_ms;   // teto da passada inteira (0 = sem teto)
        const char* local_place;         // !=0 -> roda a fase LOCAL_BOOTSTRAP (probe read-only do loader)
    };

struct ProdReport {
    DWORD pid;
    unsigned long long base, state_va, gt;
    int state_valid;
    unsigned long long f_call_rva, f_call_va;
    char fcall_source[32];           // "pfunc_resolver" | "rva_calibrator" | "table_fallback" | "explicit"
    char fcall_why[96];
    // ---- detecção de build e calibração de RVA (novos)
    BdReport bd;
    RvaCalReport cal;
    int cal_attempted, cal_ok, cal_anchors_found, cal_anchors_validated;
    unsigned long long cal_ms;
    char cal_status[24];             // CALIBRATED | FAILED | SKIPPED
    int table_loaded;                // 1 = entrou a tabela por build (fallback)
    int table_entry;                 // índice usado (-1 = nenhum)
    int fallback_used;               // 1 = usou RVA da tabela
    int fallback_profile_ok;         // 1 = a RVA da tabela re-classificou como CallS
    int fallback_anchor_match;       // 1 = a AOB de luaD_throw casa na RVA da tabela (mesmo binario)
    // ---- reconstrução do gt por âncora de conteúdo (quando o lua_State não veio resolvido)
    GtReport gtrep;                 // laudo completo da reconstrução do gt
    BwReport bw;                    // espera do DataModel
    SfReport sf;                    // diagnóstico quando a reconstrução falha
    char sf_status[24];             // OK | NO_VM | GT_LAYOUT | RECONSTRUCTION_ERROR
    int bootstrap_present;
    // ---- otimização, cenário e telemetria
    PoRvaCache rvaca;
    PoStateCache stca;
    PoAbiCache abica;
    ShReport sh;
    Telemetry tele;
    PoSnippet snip;
    PoLocalBootstrap lb;             // fase LOCAL_BOOTSTRAP (probe read-only; ready nunca e' 1 aqui)
    char rva_source[24];             // "explicit" | "cache" | "calibrator" | "table" | ""
    int cal_failures, gt_failures, net_waited;
    char luau_why[256];              // por que o luau_load não (ou não pôde ser) resolvido
    unsigned long long chain_ms;     // do início ao fim do estágio de execução (cadeia quente)
    int gt_attempted, gt_ok;
    char gt_status[20];              // RECONSTRUCTED | FAILED | SKIPPED
    char state_source[24];           // "caller" | "gt_reconstructor"
    int static_qword_0, static_dword_8;   // classificação estática do Pfunc (CallS?)
    int abi_attempted, abi_derived, abi_iterations, abi_probes;
    unsigned long long abi_ms;
    char abi_status[192];
    AfiReport abi;                   // laudo completo (sondas, fills, top, morte)
    ProdLayoutField layout[PROD_MAX_LAYOUT];
    int n_layout;
    int lx_ok;                       // 1 = chunk carregou E executou
    int exec_aborted;                // 1 = abortado por seguranca (CallS nao validada)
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