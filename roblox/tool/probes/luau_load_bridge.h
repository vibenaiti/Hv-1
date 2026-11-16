// luau_load_bridge.h — validação SEMÂNTICA offline: carrega bytecode no lua_State e executa, sem
// DataModel, sem rede e sem lugar.
//
// Dois problemas reais que este módulo resolve (medidos, não supostos):
//   1. o transporte do projeto passa 4 argumentos; `luau_load(L, chunkname, data, size, env)` tem 5.
//      Solução: um shim de 24 bytes que mora na página RWX do motor e coloca env=0 no slot certo
//      ([rsp+0x20] antes do call) antes de chamar luau_load.
//   2. o `luau_load` empurra a função resultante na pilha do Lua. A disciplina de pilha é explícita:
//      topo salvo antes, 16 bytes do slot preservados, restaurados no fim — inclusive em falha.
//
// O blob vem do hv_compile.exe (ponte rbx_compiler + encoder de opcode do cliente).
#pragma once
#include <windows.h>
#include "lua_candidate_validator.h"

struct LbReport {
    int emitted;                       // 1 = shim de 5 args escrito na página do motor
    unsigned long long shim_va, load_va, scratch_va;
    int blob_len;
    unsigned long long top_before, top_after;
    int load_called;                   // o detour executou
    unsigned long long load_rax;       // 0 = LUA_OK
    unsigned long long load_ex;        // código de exceção, se houve
    int func_found, func_tt;           // TValue de função empurrado pelo luau_load
    int call_called;
    unsigned long long call_rax, call_ex;
    int ret_tt;                        // tag do retorno do chunk
    double ret_num;
    double expected;
    int value_ok;                      // retorno == esperado
    int stack_restored;                // topo e slot restaurados
    unsigned long long ms;
    char status[192];
};

// Lê o blob e calcula um digest estável para o laudo.
int lb_load_blob_file(const char* path, unsigned char* out, int cap, int* len,
                      unsigned long long* digest, char* sha_txt, size_t sha_cap);

// Emite o shim de 5 argumentos em `code_va` (dentro da página RWX do motor) chamando `load_va`.
int lb_emit_shim5(RcEngine* e, unsigned long long code_va, unsigned long long load_va,
                  unsigned long long* shim_va);

// Carrega `blob` como chunk, executa e confere o retorno. `load_va` = luau_load (ou o shim já emitido).
int lb_run_blob(RcEngine* e, unsigned long long L, unsigned long long load_va,
                unsigned long long fcall_va, const unsigned char* blob, int blob_len,
                double expect, LbReport* out);