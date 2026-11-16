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