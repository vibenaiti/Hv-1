// rbx_composer.h — Wave Composer (JSON -> Luau). SEM dependencia de Lua/Luau nesta interface:
// o hv_dr (CLI) e o host (VM) linkam a mesma implementacao, e o hv_dr nao inclui headers do Luau.
#pragma once

#include <stddef.h>
#include <stdint.h>

namespace rbx {

// Compila um wave JSON em fonte Luau autocontido (Core Runtime inlined).
//   retorno: 0 = ok | -1 = JSON invalido | -2 = primitiva invalida | -3 = nenhuma primitiva
//   out_src  = malloc (quem chama libera) | n_prims = numero REAL de primitivas do JSON
int compose_json(const char* json, size_t len, const char* name,
                 char** out_src, size_t* out_len, int* n_prims, char* err, size_t errcap);

} // namespace rbx