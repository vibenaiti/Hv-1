// hv_compile.cpp — compila texto Luau para bytecode, no formato que o CLIENTE consome.
//
// Usa a ponte rbx_compiler.cpp (Luau release/745 pinada + encoder de opcode do cliente,
// rbx_bytecode_enc.h). É o passo offline da validação sintética: gera o blob que o `luau_load`
// do cliente aceita, sem precisar de DataModel, rede ou lugar.
//
//   hv_compile.exe <entrada.lua> <saida.luac> [client|raw]
//
// client (default) = blob CODIFICADO (o que o cliente espera); raw = blob cru da VM pinada.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// rbx_compiler.cpp (mesmo projeto, namespace rbx): devolvem 0 em sucesso e escrevem blob/bloblen
namespace rbx {
int compile_source(const char* src, size_t len, char** blob, size_t* bloblen);
int compile_source_client(const char* src, size_t len, char** blob, size_t* bloblen);
// devolve 0 ok | -2 falha | -3 erro de sintaxe com linha/coluna/mensagem preenchidos
int compile_source_client_ex(const char* src, size_t len, char** blob, size_t* bloblen,
                             int* err_line, int* err_col, char* errmsg, size_t errcap);
}

static unsigned long long fnv1a(const unsigned char* p, size_t n) {
    unsigned long long h = 1469598103934665603ULL;
    for (size_t i = 0; i < n; i++) { h ^= p[i]; h *= 1099511628211ULL; }
    return h;
}

int main(int argc, char** argv) {
    if (argc < 3) {
        printf("uso: hv_compile.exe <entrada.lua> <saida.luac> [client|raw]\n");
        return 2;
    }
    const char* in = argv[1];
    const char* out = argv[2];
    int client = (argc > 3 && !strcmp(argv[3], "raw")) ? 0 : 1;

    FILE* f = fopen(in, "rb");
    if (!f) { printf("COMPILE=FAIL entrada ilegivel %s\n", in); return 1; }
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    char* src = (char*)malloc((size_t)n + 1);
    size_t got = fread(src, 1, (size_t)n, f);
    src[got] = 0; fclose(f);

    size_t size = 0;
        char* blob = NULL;
        int err_line = 0, err_col = 0; char errmsg[512] = {0};
        int rc = client ? rbx::compile_source_client_ex(src, got, &blob, &size, &err_line, &err_col,
                                                        errmsg, sizeof(errmsg))
                        : rbx::compile_source(src, got, &blob, &size);
        if (rc != 0 || !blob || size == 0) {
            // erro de sintaxe localizado (rc=-3) traz linha/coluna do Parser do Luau
            printf("COMPILE=FAIL rc=%d line=%d col=%d msg=\"%s\" blob=%p size=%zu (fonte %zu B)\n",
                   rc, err_line, err_col, errmsg, (void*)blob, size, got);
            free(src); return 1;
        }
    FILE* o = fopen(out, "wb");
    if (!o) { printf("COMPILE=FAIL saida nao escrita %s\n", out); free(src); return 1; }
    fwrite(blob, 1, size, o);
    fclose(o);
    printf("COMPILE=OK fonte=%zu B formato=%s blob=%zu B fnv1a=%016llx primeiros16=",
           got, client ? "client" : "raw", size, fnv1a((const unsigned char*)blob, size));
    for (size_t i = 0; i < 16 && i < size; i++) printf("%02X", (unsigned char)blob[i]);
    printf("\n");
    free(src);
    return 0;
}