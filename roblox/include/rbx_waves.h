// rbx_waves.h — Wave Orchestrator + Message Bus (hv-1 v2.0).
//
// Por que lua_State SEPARADO por wave (e nao uma tabela de namespace):
//   no Luau deste build nao existe setfenv/getfenv nem _ENV, entao "namespace" por tabela nao isola
//   nada — um wave enxergaria os globais do outro e do host. O unico isolamento REAL disponivel e'
//   de ESTADO: cada wave tem seu proprio lua_State (globais, registry e pilha proprios). O que fica
//   compartilhado e' so' o que passa pela Ponte (heap de objetos) e pelo Message Bus — explicitos.
#pragma once
#include "rbx_core.h"

namespace rbx {

// um passo do orquestrador: retoma os waves cujo prazo venceu. Devolve o numero de retomadas.
// Chamado pelo pump (adaptativo ou simples) para que os waves andem DURANTE o loop do host.
int waves_tick_step();

// estado Lua de um wave pelo nome (NULL se nao existe). Usado pelo gc_collect da Ponte.
lua_State* waves_state_of(const char* name);

// true se existe pelo menos um wave registrado
int waves_active();

void register_waves(lua_State* L);

} // namespace rbx
