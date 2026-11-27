// luau_bait.h — o "bait" de aquecimento do VM e a medida de páginas legíveis.
//
// O que ele faz, e o que ele NÃO garante:
//   * faz: executa o chunk de aquecimento (roblox/tool/baits/vm_warm.lua) DENTRO do cliente, pelo
//     caminho já validado (loadstring -> f_call -> chunk), para que os caminhos de código do
//     interpretador e da API sejam efetivamente executados;
//   * mede: quantos bytes de .text do módulo são legíveis ANTES e DEPOIS, e a escolha da calibração
//     antes/depois — se aquecer estabiliza as páginas, a escolha tem de repetir;
//   * NÃO garante: estabilidade permanente. Medido no mesmo processo (P1.17): 27.185.152 ->
//     26.923.008 B de .text legível em três calibrações seguidas, com o candidato CallS
//     DESAPARECENDO na segunda — ou seja, páginas deixam de ser legíveis também. Aquecimento sem
//     medida seria venda de fé.
#pragma once
#include <windows.h>
#include "lua_candidate_validator.h"

struct LbaitReport {
    int bait_called;                     // o chunk de aquecimento executou
    double bait_return;                  // retorno do chunk (para provar que rodou de fato)
    int ret_tt;
    unsigned long long readable_before, readable_after;   // bytes de .text legíveis
    unsigned long long module_text_size;
    unsigned long long rva_before, rva_after;             // escolha da calibração (pfunc CallS)
    int calib_before_ok, calib_after_ok;
    int stable;                          // 1 = mesma RVA antes/depois
    unsigned long long ms;
    char status[192];
};

// Conta quantos bytes da .text do módulo são legíveis AGORA (mesma disciplina do calibrador:
// página a página, porque há páginas ilegíveis intercaladas).
unsigned long long lbait_readable_text(DWORD pid, const char* module, unsigned long long* text_size);

// Executa o chunk de aquecimento e mede antes/depois. `fcall_va` = dispatcher; `source` = chunk.
// mode 1: só mede páginas; mode 2: mede páginas e compara a escolha da calibração estrutural.
int lbait_run(RcEngine* e, const char* module, unsigned long long L, unsigned long long fcall_va,
              const char* source, int mode, LbaitReport* out);

// ---------------- modo PIN: censo por pagina ----------------
// Uma entrada por pagina de .text; `present[i]==1` so quando os 0x1000 B inteiros foram lidos.
// O hash e FNV-1a de 64 bits sobre os bytes DA PAGINA (ordem de RVA), entao "mesmo hash" significa
// "mesmos bytes", nao "mesma quantidade de bytes legiveis".
struct LbaitPages {
    unsigned pages;
    unsigned long long text_rva, text_size;
    unsigned char* present;
    unsigned long long* hash;
    unsigned bytes_read;
    unsigned long long ms;
    char err[96];
};

int  lbait_pages_measure(DWORD pid, const char* module, LbaitPages* out);   // malloca present/hash
void lbait_pages_free(LbaitPages* p);

struct LbaitPinDelta {
    unsigned newly_readable;    // ilegivel antes, legivel depois (decifrou/tornou acessivel)
    unsigned lost;              // legivel antes, ilegivel depois
    unsigned changed;           // legivel nos dois, CONTEUDO diferente
    unsigned stable;            // legivel nos dois, mesmos bytes
};
void lbait_pages_diff(const LbaitPages* a, const LbaitPages* b, LbaitPinDelta* d);

// Hash de uma faixa arbitraria (nao precisa ser pagina inteira): devolve bytes lidos; 0 = nada.
unsigned long long lbait_range_hash(DWORD pid, const char* module, unsigned long long rva,
                                    size_t n, int* read_ok);

// Classificacao de UM alvo: 1 = PINNED (legivel nos dois e mesmos bytes);
// 0 = NAO_PINNED (legivel nos dois com conteudo diferente, ou ficou legivel so depois);
// -1 = NUNCA_LEGIVEL (nao da para afirmar nada sobre a pagina).
int lbait_pin_classify(int read_before, int read_after, int same_hash);

// Agrega N alvos em um veredito: 1 = PINNED (todos 1 e nenhuma pagina mudou),
// 0 = PARCIAL (algum alvo legivel mas nao todos estaveis), -1 = NOT_PINNED.
int lbait_pin_aggregate(int n_targets, const int* classes, unsigned pages_changed);

struct LbaitPinReport {
    int n_targets;
    struct { unsigned long long rva; int read_before, read_after; unsigned long long h_before, h_after;
             int cls; } t[4];
    LbaitPinDelta delta;
    unsigned pages_before, pages_after;
    unsigned long long bytes_before, bytes_after;
    int verdict;                          // 1 PINNED, 0 PARCIAL, -1 NOT_PINNED
    unsigned long long ms;
    char status[256];
};

// --pin: censo por pagina -> executa o bait -> censo por pagina -> veredito por alvo.
// `targets` = RVAs das funcoes criticas (rawrun, f_call, luau_load): o que se quer provar e'
// que a PAGINA dessas funcoes ficou legivel e NAO mudou durante o aquecimento.
int lbait_pin_run(RcEngine* e, const char* module, unsigned long long L, unsigned long long fcall_va,
                  const char* source, const unsigned long long* targets, int n_targets,
                  LbaitReport* out, LbaitPinReport* pin);