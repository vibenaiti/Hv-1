// rbx_instance.h - camada de instancia/game (dono unico dos globais game/workspace/Instance).
// Implementacao em src/mod_instance.cpp. Extraida de mo-rbx-ui.cpp em 2026-11-14 para o CLI host
// tambem ter `game` (defeito D3 do docs/COMPAT-HARNESS.md).
#pragma once
#include "rbx_core.h"

namespace rbx {

struct RInst { uint64_t va; };
struct V2 { float x, y; };
struct V3 { float x, y, z; };

// instancia
int      push_instance(lua_State* L, uint64_t va);
uint64_t instance_va(lua_State* L, int idx);

// helpers de leitura (uma implementacao, usada por UI e host)
int      read_msvc_str(uint64_t addr, char* out, int maxn);
int      name_loose_eq(const char* a, const char* b);
uint64_t find_child(uint64_t parent, const char* name);
uint64_t find_child_by_class(uint64_t parent, const char* cls);
int      classname_of(uint64_t inst, char* out, int maxn);

int  push_vector3(lua_State* L, float x, float y, float z);
void register_vector3(lua_State* L);
void register_color3(lua_State* L);
void register_aux_values(lua_State* L);

// registro dos globais (idempotente por estado: cria a metatable RBX.Instance)
void register_instance(lua_State* L);

} // namespace rbx
