// bootstrap_waiter.h — espera o DataModel existir antes de tentar reconstruir o `gt`.
//
// Por que existe: num cliente em bootstrapping (medido: log próprio do cliente com
// `stepDataModelJob: No DM yet` repetido) não há ambiente global, logo não há `TString "typeof"`
// para ancorar nada. Em vez de falhar na primeira tentativa, o waiter consulta o estado do
// processo em intervalos e só desiste no timeout — com erro nomeado.
//
// Duas vias de detecção, em ordem de custo:
//   1. CADEIA DO gt (barata quando o ambiente já existe): reconstrói o `gt` e exige a chave
//      "game" com tag de userdata (tt=8) — que é o DataModel no ambiente global;
//   2. VARREDURA DE TObject (fallback, com teto de tempo): objeto com tt=8 cujo campo aponta para
//      uma string ASCII "Game" ou "DataModel".
#pragma once
#include <windows.h>
#include "gt_reconstructor.h"

#define BW_MAX_POLL 8

struct BwPoll {
    unsigned long long t_ms;        // instante relativo
    unsigned long long ms;          // custo da checagem
    int dm_present;
    char how[24];
};

struct BwReport {
    int dm_present;
    int polls;
    unsigned long long wait_ms;         // tempo total decorrido
    unsigned long long timeout_ms;
    unsigned long long first_hit_ms;    // quando o DM apareceu (0 = nunca)
    char how[24];                       // "gt_chain" | "tobject_scan" | "-"
    unsigned long long gt, state;
    int gt_ok;
    // evidência fraca separada (não decide o veredito): candidatos da varredura de TObject
    long long tobject_candidates, tobject_name_hits;
    int tobject_validated;              // 1 = o candidato passou a validação de vtable na imagem
    unsigned long long tobject_va;
    char tobject_name[32];                          // 1 = a checagem já reconstruiu o gt (reaproveitável)
    GtReport gtrep;
    BwPoll log[BW_MAX_POLL];
    int n_log;
    char error[32];                     // "ERROR_BOOTSTRAP_TIMEOUT" | ""
    char verdict[192];
};

// Checagem única (sem espera). how: como o DM foi detectado. Retorna 1 se presente.
int bw_dm_present(DWORD pid, const char* module, unsigned long long budget_ms,
                  unsigned long long* gt_out, unsigned long long* state_out,
                  int* gt_ok, GtReport* gtrep, char* how, size_t cap);

// Espera o DM aparecer. timeout_ms = 0 -> 60000; poll_ms = 0 -> 2000.
// Preenche gt_out/state_out quando a via barata já reconstruiu o gt (evita refazer).
int bw_wait_dm(DWORD pid, const char* module, unsigned long long timeout_ms,
               unsigned long long poll_ms, unsigned long long* gt_out,
               unsigned long long* state_out, BwReport* out);