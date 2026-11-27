// rbx_bridge_api.h — ponte MINIMA entre a camada de instancia (mod_instance.cpp) e a Ponte (rbx_bridge.cpp).
// Motivo (medido 2026-11-21, v1.57): o projeto do dono cria objetos HOST-SIDE via `hv1.bridge.install_factory`
// e depois os passa para APIs da camada de instancia (CollectionService:AddTag, GetChildren, Parent...). Essas
// APIs exigiam `RBX.Instance` (VA viva) e estouravam com `RBX.Instance expected, got Instance`.
#pragma once
#include <stdint.h>
extern "C" {
#include "lua.h"
}
namespace rbx {
// Devolve o identificador canonico de um objeto criado pela Ponte (RBX.BridgeInst).
// true  -> *out recebe remote_ref (VA no cliente) ou, quando o objeto so' existe no heap do host, um id
//          sintetico estavel (bit 63 ligado + indice do slot), que serve de chave para tags/relacoes.
// false -> o valor nao e' um objeto da Ponte.
bool bridge_ref_of(lua_State* S, int idx, uint64_t* out);
// v1.58: empilha o objeto de sinal do evento `ev` para a chave `key` (VA viva ou id do host).
// false = nome nao e' evento conhecido (o chamador devolve o que faria antes).
bool bridge_event_signal(lua_State* S, uint64_t key, const char* ev);
// v1.59: leitura tolerante de UDim2/Color3 (implementadas em mod_instance.cpp, donas dos tipos).
bool rbx_udim2_parts(lua_State* S, int i, float* sx, float* ox, float* sy, float* oy);
bool rbx_color3_parts(lua_State* S, int i, float* r, float* g, float* b);

// v1.59: retrato de um slot de UI para o RENDERER (POD; o renderer nao ve BrSlot).
struct BridgeUiSlot {
    uint64_t ref, parent;
    char     cls[48];
    char     name[48];
    char     text[256];
    float    x, y, w, h;            // Position/Size em px (offset), relativo ao pai
    float    scale_x, scale_y;      // parte Scale de Size
    float    textsize;
    uint32_t visible, bgcol, txtcol, stroke_col;
};
// Copia ate' `max` slots de UI vivos; devolve quantos copiou (-1 = erro).
int bridge_ui_snapshot(BridgeUiSlot* out, int max);
// v1.59: quem linka o renderer GDI registra aqui (o DLL nativo nao linka GDI).
void bridge_set_slot_render(int (*fn)(void*, int, int, void*));
} // namespace rbx
