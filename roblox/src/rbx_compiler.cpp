// rbx_compiler.cpp — ponte com o compilador Luau (VM release/745).
// O luau_load do VM consome BYTECODE; texto precisa passar por Luau::compile antes.
// O blob devolvido pode conter um erro codificado: luau_load decodifica e reporta.
#include "rbx_core.h"

#include "Luau/Compiler.h"

#include <string>
#include <stdlib.h>
#include <string.h>

namespace rbx {

int compile_source(const char* src, size_t len, char** blob, size_t* bloblen) {
    if (!src || !blob || !bloblen) return -1;

    Luau::CompileOptions opts;
    opts.optimizationLevel = 1;   // 1 = otimizacoes seguras (mesmo default do studio)
    opts.debugLevel = 1;          // mantem linha/funcao para traceback

    std::string out;
    try {
        out = Luau::compile(std::string(src, len), opts);
    } catch (const std::exception& e) {
        *blob = NULL;
        *bloblen = 0;
        return -2;
    }

    char* buf = (char*)malloc(out.size() ? out.size() : 1);
    if (!buf) return -3;
    memcpy(buf, out.data(), out.size());
    *blob = buf;
    *bloblen = out.size();
    return 0;
}

} // namespace rbx