// rbx_bridge.h — Ponte de Execucao In-Process (v1.9), aresta 4 do Wave Adapter.
//
// O que a Ponte e': um ponto UNICO onde os objetos criados por um wave passam a ter contraparte de
// memoria no processo hospedeiro (o proprio runtime hv-1, mo-rbx-host.exe) e, quando o canal do
// cliente esta' aberto, no HEAP DO CLIENTE (leitura/escrita por offset com readback).
//
// Quatro arestas, como no briefing:
//   1. Instance Factory  : hv1.bridge.create_instance -> slot no heap do hospedeiro (remote_ref real)
//   2. Service Router    : hv1.bridge.get_service   -> DataModel do cliente, com cache
//   3. CFrame Bridge     : hv1.bridge.set_cframe    -> 12 floats no primitivo (9 rot + 3 pos) + readback
//   4. Event Bus         : hv1.bridge.on/fire/pump  -> sinais do hospedeiro -> handler Luau
//
// Regra de qualidade do briefing — "nenhum objeto na VM do hv-1 sem correspondente no heap" — e'
// imposta pelo fato de create_instance SEMPRE alocar um BrSlot antes de devolver o proxy Lua.
#pragma once
#include "rbx_core.h"

namespace rbx {

// tick do bridge (Event Bus + CFrame Lock). Registrado como segundo tick hook; devolve o numero de
// acoes executadas neste passo (0 = nada pendente).
int bridge_pump();

// true quando o canal do cliente esta' aberto (CHAN_UM/CHAN_HV)
int bridge_live();

void register_bridge(lua_State* L);

} // namespace rbx
