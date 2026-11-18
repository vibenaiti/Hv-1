// rbx_modules.h — declaracoes de registro por modulo (mantidas fora de rbx_core.h
// para o core nao conhecer modulos concretos).
#pragma once
#include "rbx_core.h"

namespace rbx {
void register_fs(lua_State* L);
void register_crypt(lua_State* L);
void register_http(lua_State* L);
void register_env(lua_State* L);
void register_task(lua_State* L);
void register_console(lua_State* L);
void register_input(lua_State* L);
void register_misc(lua_State* L);
void register_debug(lua_State* L);
void register_bit(lua_State* L);
void register_instance(lua_State* L);
void register_debugger(lua_State* L);
void register_market(lua_State* L);
void register_composer(lua_State* L);
void register_profiler(lua_State* L);
void register_integrity(lua_State* L);
void register_sandbox(lua_State* L);
void register_telemetry(lua_State* L);
void register_editor(lua_State* L);
void register_platform(lua_State* L);
void register_wavedbg(lua_State* L);
void register_docs(lua_State* L);
void register_update(lua_State* L);
void register_adapter(lua_State* L);
void register_bridge(lua_State* L);
void register_waves(lua_State* L);
}