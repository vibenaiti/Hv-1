// lua_candidate_validator.h — valida candidato a lua_pcall EM RUNTIME no cliente vivo, com
// guarda de falhas. Ver lua_candidate_validator.cpp para o desenho e as medicoes.
#pragma once
#include <windows.h>
#include "luau_xref_scanner.h"

#define RCM_MAX_CAND 32

// Motor de chamada remota: uma pagina RWX no alvo com trampolim (bytes roubados do hook),
// detour no unico ponto gravavel (user32!PeekMessageW), guarda VEH e bloco de dados.
struct RcEngine {
    DWORD pid;
    HANDLE hp;
    unsigned long long base, bend;
    unsigned long long dp;        // bloco de dados (RW)
    unsigned long long code;      // pagina de codigo (RWX)
    unsigned long long hook_va;
    unsigned char orig[32];
    int stolen;
    int opened;
};

struct RcResult {
    int hits;                     // quantas vezes o detour executou a chamada
    int faulted;                  // 1 = guarda VEH apanhou excecao durante a chamada
    unsigned long long rax;
    unsigned long long elapsed_ms;
    unsigned long long ex_code;   // codigo NTSTATUS da excecao capturada
    unsigned long long ex_rip;    // RIP que faltou (dentro do cliente, nao do nosso stub)
    unsigned long long ex_rcx, ex_rdx, ex_r8, ex_r9;   // registradores no instante da falha
    unsigned long long ex_addr;                        // ExceptionInformation[1] (AV)
    unsigned long long ex_nparams;                     // NumberParameters (0 = info nao preenchida)
    unsigned long long ex_rax, ex_rbx, ex_rsi, ex_rdi, ex_rbp;
};

// Abre o motor (processo ja aberto por quem chama NAO e' reaproveitado: abrimos o nosso).
int  rcm_open(RcEngine* e, DWORD pid, const char* modname);
void rcm_close(RcEngine* e);
// Chama fn(a1,a2,a3,a4) uma vez. Grava resultado em out. Retorna 1 se o detour executou.
int  rcm_call(RcEngine* e, unsigned long long fn, unsigned long long a1, unsigned long long a2,
              unsigned long long a3, unsigned long long a4, RcResult* out, int timeout_ms);

// ---- validacao de candidatos ----
struct CvProbe {
    unsigned long long rva;
    unsigned long long va;
    int score;                    // do scanner
    int called;                   // detour executou
    int measured;                 // 0 = sem medicao (cliente nao bombeou PeekMessageW)
    int faulted;                  // excecao capturada pela guarda
    unsigned long long rax;
    unsigned long long ex_code;   // NTSTATUS da excecao (0 = nao houve)
    unsigned long long ex_rip;    // onde faltou (dentro do callee, nao do nosso stub)
    int status_lua_ok;            // rax == 0
    int ret_is_string;            // TValue de retorno e' string
    char ret_str[64];             // conteudo do TValue de retorno
    int ret_tt;                   // tag do TValue de retorno (-1 = ilegivel)
    unsigned long long ret_raw0, ret_raw1;   // 16 bytes crus do TValue de retorno
    unsigned long long top_before, top_after;
    unsigned long long gt;
    unsigned long long ms;
    char note[120];
    char stack_dump[384];         // últimos 4 TValues quando rax != 0
};

struct CvReport {
    int n_cand;                   // candidatos aceitos no gate relaxado
    int n_probed;                 // quantos foram realmente chamados
    int n_valid;                  // quantos devolveram LUA_OK *e* string legivel
    unsigned long long valid_rva;
    unsigned long long total_ms;
    int range_only_38_40mb;       // quantos caem na faixa 38-40 MB que a diretiva pede
    // calibração de estado (roda antes de qualquer chamada)
    int cal_lua_state_ok, cal_gt_ok, cal_tstring_ok, cal_ms;
    unsigned long long cal_top;
    char cal_reason[192];
    CvProbe probes[RCM_MAX_CAND];
};

// Prova de fumaça: chama typeof(game) por cada candidato. Válido = rax==0 e retorno string.
int cv_validate(RcEngine* e, const XsReport* xs, unsigned long long L, unsigned long long gt,
                unsigned long long game_obj, CvReport* out);
// only != NULL: sonda SO' os RVAs da lista (escolha deliberada, sem varredura cega)
int cv_validate_ex(RcEngine* e, const XsReport* xs, unsigned long long L, unsigned long long gt,
                   unsigned long long game_obj, const unsigned long long* only, int n_only,
                   CvReport* out);
// mesma coisa com o nome do modulo parametrizado (o alvo de controle nao e' Roblox)
int cv_validate_mod(RcEngine* e, const XsReport* xs, const char* module, unsigned long long L,
                    unsigned long long gt, unsigned long long game_obj,
                    const unsigned long long* only, int n_only, CvReport* out);