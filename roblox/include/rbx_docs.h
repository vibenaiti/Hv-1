// rbx_docs.h — Wave Documentation (help contextual por primitiva). Nucleo puro: sem dependencia de Lua.
#pragma once
#include <stddef.h>

namespace rbx {

struct PrimDoc {
    const char* kind;
    const char* params;
    const char* example;
    const char* help;
};

const PrimDoc* docs_find(const char* kind);
int  docs_count();
const char* docs_kind(int i);
const char* docs_line(const char* kind, char* out, size_t cap);      // "DOCS_OK: ..."
const char* docs_help(const char* kind);
const char* docs_params(const char* kind);
const char* docs_example(const char* kind);
const char* docs_tooltip(const char* kind, char* out, size_t cap);   // multi-linha (painel)

} // namespace rbx