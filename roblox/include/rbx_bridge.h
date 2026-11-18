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
//  4. Event Bus         : hv1.bridge.on/fire/pump  -> sinais do hospedeiro -> handler Luau
//
// Tres arestas do v2.0:
//   5. Adaptive Pumping  : hv1.bridge.pump_adaptive -> Sleep 1 ms (ativo) / 20 ms (inativo) por QPC
//   6. Parent Reconciler : hv1.bridge.reconcile     -> cache de filhos + dtor de userdata (GC hook)
//   7. Wave Orchestrator : hv1.waves / hv1.msg      -> multiplos waves em lua_State isolados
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

// chamadas de API da Ponte por segundo, na janela de 1 s corrente (base do Adaptive Pumping)
double bridge_activity_rate();

// registra SO' a API (tabelas + metatable) num lua_State qualquer. Usado pelos waves, que rodam em
// estados separados: eles precisam da API, mas NAO podem assumir o tick hook nem o g_L do host.
void bridge_register_api(lua_State* L);

// v1.13: escrita do CFrame de uma instancia VIVA (RBX.Instance) por offset + readback — o MESMO
// caminho do hv1.bridge.set_cframe. `cf` tem 12 floats (9 de rotacao + 3 de posicao). BasePart usa o
// primitivo (OFF_PART_PRIM); Camera escreve a posicao onde o engine guarda a dela (OFF_CAM_POS).
// Devolve 1 se a leitura de volta confirmar o valor. Preenche out_readback (12 floats) quando != NULL.
int bridge_write_live_cframe(uint64_t inst_va, const float cf[12], float* out_readback, const char** out_mode);

// registro completo no estado do host (API + g_L + tick hook)
void register_bridge(lua_State* L);

} // namespace rbx
