// rbx_adapter.h — Wave Adapter Universal, aresta 1 (v1.8): pre-processador por AST.
// Nucleo puro de Lua (usa o Parser do Luau): host/UI. O relatorio e' o que o log ADAPTER_OK publica.
#pragma once
#include <stddef.h>

namespace rbx {

struct AdapterReport {
    int apis_mapped;          // total de chamadas reescritas
    int loadstring_calls;     // loadstring(X)      -> hv1.run(X)
    int require_calls;        // require(X)         -> hv1.modules.resolve(X)
    int getservice_calls;     // game:GetService(X) -> hv1.services_at(X)
    int mapped_loadstring, mapped_require, mapped_getservice;
    int uses_cframe;          // heuristica por bytes: o script escreve posicao
    int uses_gui;             // heuristica por bytes: o script cria UI
    int uses_character;
};

int memmem_len(const char* hay, size_t hlen, const char* needle);
// analisa (AST) e devolve o relatorio; -2 = sintaxe quebrada (fail-closed, nada e' mapeado)
int adapter_analyze(const char* src, size_t len, AdapterReport* rep, char* err, size_t errcap);
// analisa + reescreve as chamadas por splice de offset. `out` = malloc (quem chama libera).
int adapter_transform(const char* src, size_t len, AdapterReport* rep,
                      char** out, size_t* outlen, char* err, size_t errcap);

} // namespace rbx
