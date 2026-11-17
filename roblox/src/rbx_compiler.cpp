// rbx_compiler.cpp — ponte com o compilador Luau (VM release/745) + encoder de opcode do cliente.
//
// O luau_load do VM consome BYTECODE; texto precisa passar por Luau::compile antes.
//
// ENCODER (P1.2a): o cliente executa bytecode cujo byte de opcode foi permutado por
//     encode(op) = kOpLookup[(op * 227) & 0xFF]      (lei provada por opcodes_verify.py:
//     D[L[(op*227)&0xFF]] == op para os 256 opcodes e 227 e' o UNICO multiplicador impar)
// As tabelas vem de rbx_bytecode_enc.h, GERADO por roblox/tool/gen_bytecode_enc.py a partir da
// leitura read-only do processo vivo (build version-4ea8e85481e34f46).
//
// Por que existem DUAS portas de compilacao:
//   compile_source()        -> blob CRU. E' o que a NOSSA VM consome: o Luau open-source pinado em
//                              C:/hv/luau nao tem a tabela D, entao o luau_load daqui nao
//                              decodifica nada. Codificar neste caminho quebraria selftest,
//                              --run, --exec, loadstring e loadfile.
//   compile_source_client() -> blob CODIFICADO, que e' o que o luau_load do CLIENTE espera (P1.2b).
// O blob codificado NAO pode ser decodificado "por fora": encode() roda por funcao sobre a array de
// instrucoes, nao sobre o container inteiro (header e strings nao sao codificados), por isso o
// inverso e' por palavra e so' vale dentro da regiao de instrucoes.
//
// MUST-MEASURE (P1.2b), declarado e NAO suposto: BytecodeBuilder::finalize() chama
// encoder->encode(insns.data(), insns.size()) sobre a array INTEIRA de palavras, o que inclui as
// palavras AUX (constante de LOADK/GETIMPORT, tamanho de NEWTABLE, ...). Ainda nao medimos se o
// decoder do cliente aplica D tambem as palavras AUX; se nao aplicar, codificar AUX corrompe o
// chunk. O selftest cobre ROUND-TRIP POR PALAVRA, nao a semantica do luau_load do cliente.
#include "rbx_core.h"

#include "Luau/Compiler.h"
#include "Luau/BytecodeBuilder.h"
#include "Luau/Bytecode.h"
#include "Luau/BytecodeUtils.h"   // Luau::getOpLength (comprimento de instrucao, inclui AUX)
#include "Luau/Parser.h"          // pre-parse: localiza erro de sintaxe com linha/coluna
#include "Luau/ParseResult.h"
#include "Luau/ParseOptions.h"
#include "Luau/Allocator.h"
#include "Luau/Lexer.h"           // AstNameTable
#include "rbx_bytecode_enc.h"

#include <windows.h>
#include <bcrypt.h>

#include <string>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

#pragma comment(lib, "bcrypt.lib")

namespace rbx {

// A lei em UM lugar, visivel no .text do binario: __declspec(noinline) impede que o otimizador da
// MSVC a dissolva nos chamadores (auditoria por dumpbin /DISASM / scan do imul imm8 0xE3).
__declspec(noinline) uint32_t rbx_encode_word(uint32_t w) {
    return RBX_ENC_WORD(w);
}

uint32_t rbx_decode_word(uint32_t w) {
    return RBX_DEC_WORD(w);
}

// ---- encoder do cliente: vai no 4o argumento de Luau::compile ----
class RbxEncoder : public Luau::BytecodeEncoder {
public:
    void encode(uint32_t* data, size_t count) override {
        for (size_t i = 0; i < count; i++) data[i] = rbx_encode_word(data[i]);
    }
};

// Encoder SELETIVO (variante "O" do A/B de P1.2b): codifica SO' o byte de opcode da PRIMEIRA
// palavra de cada instrucao; as palavras AUX (segunda palavra de GETIMPORT/NEWTABLE/SETLIST/...) e
// os 3 bytes altos de A/B/C ficam intactos. O comprimento de cada instrucao vem de
// Luau::getOpLength, ou seja, da MESMA tabela que o compilador usa -- nao de uma copia nossa.
namespace {
struct EncCensus {
    size_t inst_words = 0;
    size_t aux_words = 0;
};

class AuxScopeEncoder : public Luau::BytecodeEncoder {
public:
    EncCensus* census;
    explicit AuxScopeEncoder(EncCensus* c) : census(c) {}

    void encode(uint32_t* data, size_t count) override {
        size_t i = 0;
        while (i < count) {
            // o opcode e' lido ANTES da mutacao: getOpLength consulta a tabela do Luau cru
            unsigned op = data[i] & 0xFFu;
            data[i] = rbx_encode_word(data[i]);
            if (census) census->inst_words++;
            size_t len = (size_t)Luau::getOpLength((LuauOpcode)op);
            if (len < 1 || len > 3) len = 1;      // opcode desconhecido: avanca 1, nao confia
            if (len > 1) {
                if (census) census->aux_words += len - 1;
                i += len - 1;                     // AUX: intocado por desenho
            }
            i++;
        }
    }
};

// Variante W com censo (mesma lei da producao, so' conta as palavras).
class WordScopeEncoder : public Luau::BytecodeEncoder {
public:
    EncCensus* census;
    explicit WordScopeEncoder(EncCensus* c) : census(c) {}

    void encode(uint32_t* data, size_t count) override {
        size_t i = 0;
        while (i < count) {
            unsigned op = data[i] & 0xFFu;
            data[i] = rbx_encode_word(data[i]);
            if (census) census->inst_words++;
            size_t len = (size_t)Luau::getOpLength((LuauOpcode)op);
            if (len < 1 || len > 3) len = 1;
            // variante W: percorre as palavras AUX para conta-las, e as codifica (comportamento atual)
            for (size_t k = 1; k < len; k++) {
                if (i + k >= count) break;
                data[i + k] = rbx_encode_word(data[i + k]);
                if (census) census->aux_words++;
            }
            i += len;
        }
    }
};
} // namespace

// CONTROLE NEGATIVO (variante "a"): codifica SO' as palavras AUX e deixa o byte de opcode CRU.
// E' isomorfo ao mundo "o decoder do cliente decodifica opcode e ignora AUX": o resultado e' um
// blob que a NOSSA VM carrega (opcodes validos) com os indices AUX corrompidos -- o unico jeito
// de medir a divergencia sem um cliente vivo.
class AuxOnlyEncoder : public Luau::BytecodeEncoder {
public:
    EncCensus* census;
    explicit AuxOnlyEncoder(EncCensus* c) : census(c) {}

    void encode(uint32_t* data, size_t count) override {
        size_t i = 0;
        while (i < count) {
            unsigned op = data[i] & 0xFFu;
            if (census) census->inst_words++;
            size_t len = (size_t)Luau::getOpLength((LuauOpcode)op);
            if (len < 1 || len > 3) len = 1;
            for (size_t k = 1; k < len; k++) {
                if (i + k >= count) break;
                data[i + k] = rbx_encode_word(data[i + k]);
                if (census) census->aux_words++;
            }
            i += len;
        }
    }
};

// Encoder parametrizado: SO' para o teste de mutacao (provar que k != 227 NAO restaura).
class KEncoder : public Luau::BytecodeEncoder {
public:
    explicit KEncoder(uint32_t k) : k_(k) {}
    void encode(uint32_t* data, size_t count) override {
        for (size_t i = 0; i < count; i++) {
            uint32_t w = data[i];
            data[i] = (w & ~0xFFu) | (uint32_t)kOpLookup[((w & 0xFFu) * k_) & 0xFFu];
        }
    }
private:
    uint32_t k_;
};

static bool compile_impl_level(const char* src, size_t len, Luau::BytecodeEncoder* enc, int debug_level, std::string* out) {
    Luau::CompileOptions opts;
    opts.optimizationLevel = 1;   // 1 = otimizacoes seguras (mesmo default do studio)
    opts.debugLevel = debug_level; // 1 mantem linha/funcao para traceback; 0 remove a tabela de linhas
    try {
        *out = Luau::compile(std::string(src, len), opts, Luau::ParseOptions(), enc);
    } catch (const std::exception&) {
        return false;
    }
    // blob de erro do Luau comeca com byte 0 (BytecodeBuilder::getError); bytecode valido nao.
    return !out->empty() && (unsigned char)(*out)[0] != 0;
}

static bool compile_impl(const char* src, size_t len, Luau::BytecodeEncoder* enc, std::string* out) {
    return compile_impl_level(src, len, enc, 1, out);
}

static int copy_out(const std::string& s, char** blob, size_t* bloblen) {
    char* buf = (char*)malloc(s.size() ? s.size() : 1);
    if (!buf) return -3;
    memcpy(buf, s.data(), s.size());
    *blob = buf;
    *bloblen = s.size();
    return 0;
}

int compile_source(const char* src, size_t len, char** blob, size_t* bloblen) {
    if (!src || !blob || !bloblen) return -1;
    std::string out;
    if (!compile_impl(src, len, NULL, &out)) {
        *blob = NULL;
        *bloblen = 0;
        return -2;
    }
    return copy_out(out, blob, bloblen);
}

int compile_source_client(const char* src, size_t len, char** blob, size_t* bloblen) {
    return compile_source_variant(src, len, 1, blob, bloblen, NULL, NULL);
}

// Compilacao com debugLevel explicito: e' a prova de que a LINHA de um erro vem da tabela de linhas
// do bytecode (debugLevel=1) e nao de heuristica de texto — com level 0 a mensagem sai sem
// "chunk:linha:". Usado por hv1.debugger.maptest().
int compile_source_level(const char* src, size_t len, int debug_level, char** blob, size_t* bloblen) {
    if (!src || !blob || !bloblen) return -1;
    std::string out;
    if (!compile_impl_level(src, len, NULL, debug_level, &out)) {
        *blob = NULL;
        *bloblen = 0;
        return -2;
    }
    return copy_out(out, blob, bloblen);
}

// Igual ao compile_source_client(), mas quando o fonte tem erro de SINTAXE devolve a localizacao:
// linha/coluna vem do Parser do Luau (ParseError guarda Location), nao de heuristica de texto. O
// compile() engole a excecao e devolve so' string, por isso o pre-parse aqui e' necessario.
//   retorno: 0 = ok | -2 = falha de compilacao sem localizacao | -3 = erro de sintaxe localizado
// Localiza erro de SINTAXE pelo Parser do Luau (o compile() engole a excecao e devolve so' string).
//   retorno: 0 = sem erro de sintaxe | 1 = erro localizado | -1 = excecao
int compile_syntax_error(const char* src, size_t len, int* err_line, int* err_col,
                         char* errmsg, size_t errcap) {
    if (err_line) *err_line = 0;
    if (err_col) *err_col = 0;
    if (errmsg && errcap) errmsg[0] = 0;
    try {
        Luau::Allocator alloc;
        Luau::AstNameTable names(alloc);
        Luau::ParseResult pr = Luau::Parser::parse(src, len, names, alloc, Luau::ParseOptions());
        if (!pr.errors.empty()) {
            const Luau::ParseError& e = pr.errors[0];
            const Luau::Location& loc = e.getLocation();
            // Luau reporta linha 0-based no Location (medido: erro na 3a linha veio como line=2),
            // entao publica 1-based, que e' o que o editor do usuario usa.
            if (err_line) *err_line = (int)loc.begin.line + 1;
            if (err_col) *err_col = (int)loc.begin.column;
            if (errmsg && errcap) {
                // mensagem em UMA linha e sem aspas/escape: ela vai para JSON e para stdout
                size_t o = 0;
                for (const char* p = e.getMessage().c_str(); *p && o + 2 < errcap; p++) {
                    if (*p == '\n' || *p == '\r') { errmsg[o++] = ' '; continue; }
                    if (*p == '"' || *p == '\\') errmsg[o++] = '\'';
                    else errmsg[o++] = *p;
                }
                errmsg[o] = 0;
            }
            return 1;
        }
    } catch (const std::exception& e) {
        if (errmsg && errcap) snprintf(errmsg, errcap, "%s", e.what());
        return -1;
    }
    return 0;
}

// Versao que tambem compila (blob do CLIENTE): mesma localizacao, com o blob codificado.
int compile_source_client_ex(const char* src, size_t len, char** blob, size_t* bloblen,
                             int* err_line, int* err_col, char* errmsg, size_t errcap) {
    if (blob) *blob = NULL;
    if (bloblen) *bloblen = 0;
    int r = compile_syntax_error(src, len, err_line, err_col, errmsg, errcap);
    if (r == 1) return -3;
    if (r < 0) return -2;
    return compile_source_variant(src, len, 1, blob, bloblen, NULL, NULL);
}

int compile_source_variant(const char* src, size_t len, int variant, char** blob, size_t* bloblen,
                           size_t* inst_words, size_t* aux_words) {
    if (!src || !blob || !bloblen) return -1;
    if (inst_words) *inst_words = 0;
    if (aux_words) *aux_words = 0;
    EncCensus census;
    std::string out;
    bool ok;
    switch (variant) {
    case 0: ok = compile_impl(src, len, NULL, &out); break;
    case 1: { WordScopeEncoder enc(&census); ok = compile_impl(src, len, &enc, &out); break; }
    case 2: { AuxScopeEncoder enc(&census);  ok = compile_impl(src, len, &enc, &out); break; }
    case 3: { AuxOnlyEncoder enc(&census);   ok = compile_impl(src, len, &enc, &out); break; }
    default: *blob = NULL; *bloblen = 0; return -1;
    }
    if (!ok) { *blob = NULL; *bloblen = 0; return -2; }
    if (inst_words) *inst_words = census.inst_words;
    if (aux_words)  *aux_words  = census.aux_words;
    return copy_out(out, blob, bloblen);
}

// ---------------- selftest do encoder (roda DENTRO do binario, no --selftest) ----------------
// sha256 hex: exportado (rbx_core.h) — o encoder selftest e o marketplace usam a MESMA implementacao.
bool sha256_hex(const void* data, size_t n, char out[65]) {
    out[0] = 0;
    BCRYPT_ALG_HANDLE alg = NULL;
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, NULL, 0) < 0) return false;
    BCRYPT_HASH_HANDLE h = NULL;
    bool ok = false;
    if (BCryptCreateHash(alg, &h, NULL, 0, NULL, 0, 0) >= 0) {
        unsigned char d[32];
        if (BCryptHashData(h, (PUCHAR)data, (ULONG)n, 0) >= 0 &&
            BCryptFinishHash(h, d, sizeof(d), 0) >= 0) {
            for (int i = 0; i < 32; i++) _snprintf_s(out + i * 2, 3, _TRUNCATE, "%02x", d[i]);
            ok = true;
        }
        BCryptDestroyHash(h);
    }
    BCryptCloseAlgorithmProvider(alg, 0);
    return ok;
}

static int g_ep = 0, g_ef = 0;

static void eck(int cond, const char* name) {
    if (cond) { g_ep++; printf("PASS enc %s\n", name); }
    else      { g_ef++; printf("FAIL enc %s\n", name); }
}

// Resultado do round-trip. A prova e' POR BYTE de opcode, nao por indice de palavra: no container
// de bytecode a array de instrucoes NAO comeca em offset multiplo de 4 (header/string tables vem
// antes), entao "palavra i do blob" nao e' "palavra i de instrucao". A equivalencia por palavra sai
// de duas medidas que nao dependem de alinhamento:
//   bad_bytes        = bytes que o decoder NAO restaura (tem de ser 0)
//   opcode_only_viol = bytes alterados cujos 3 vizinhos seguintes tambem mudaram (tem de ser 0;
//                      como o encoder so' toca o byte baixo, os 3 altos tem de ficar intactos)
struct RoundTrip {
    size_t bytes;
    size_t changed_bytes, bad_bytes, opcode_only_viol;
    // censo das instrucoes que carregam AUX, contadas nos bytes de opcode que o encoder tocou
    int    aux_loadk, aux_getimport, aux_newtable;
    bool   byte_equal;
};

static RoundTrip roundtrip(const std::string& raw, const std::string& enc) {
    RoundTrip r;
    memset(&r, 0, sizeof(r));
    r.bytes = raw.size();
    if (raw.size() != enc.size()) return r;
    std::string restored = enc;
    for (size_t p = 0; p < raw.size(); p++) {
        unsigned char rb = (unsigned char)raw[p], eb = (unsigned char)enc[p];
        if (rb == eb) continue;
        r.changed_bytes++;
        unsigned char db = kOpDecode[eb];
        if (db != rb) r.bad_bytes++;
        restored[p] = (char)db;
        // no blob cru este byte e' o opcode Luau: censo das instrucoes com palavra AUX
        if (rb == (unsigned char)LOP_LOADK) r.aux_loadk++;
        if (rb == (unsigned char)LOP_GETIMPORT) r.aux_getimport++;
        if (rb == (unsigned char)LOP_NEWTABLE) r.aux_newtable++;
        // os 3 bytes seguintes pertencem a mesma palavra (A/B/C) e tem de estar intactos
        for (size_t q = p + 1; q < p + 4 && q < raw.size(); q++)
            if (raw[q] != enc[q]) { r.opcode_only_viol++; break; }
    }
    r.byte_equal = (restored == raw);
    return r;
}

int enc_selftest(int* pass, int* fail) {
    g_ep = g_ef = 0;
    printf("== selftest encoder de opcode (P1.2a, dentro do binario) ==\n");
    char h[65];

    // (1) a lei nos 256 opcodes, pelas funcoes de producao (nao por literais)
    int law = 0;
    for (uint32_t op = 0; op < 256; op++)
        if (rbx_decode_word(rbx_encode_word(op)) == op) law++;
    printf("  [enc] D[L[(op*227)&0xFF]]==op: %d/256 (mult=%u)\n", law, RBX_ENC_MULT);
    eck(law == 256, "test_encoding_law_256_256");

    // (2) chunk real com AUX (LOADK, GETIMPORT, NEWTABLE): encoded != raw e inverso por palavra
    static const char kChunk[] =
        "local t = {1, 2, 3, 'quatro'}\n"
        "local n = math.floor(3.5)\n"
        "t.x = n\n"
        "t.y = string.len('abc')\n"
        "return #t + t.x + t.y\n";
    std::string raw, enc;
    bool okc = compile_impl(kChunk, sizeof(kChunk) - 1, NULL, &raw);
    if (okc) { RbxEncoder e; okc = compile_impl(kChunk, sizeof(kChunk) - 1, &e, &enc); }
    RoundTrip rt;
    memset(&rt, 0, sizeof(rt));
    if (okc) {
        rt = roundtrip(raw, enc);
        sha256_hex(raw.data(), raw.size(), h);
        printf("  [enc] chunk: %zu bytes, %zu bytes de opcode codificados, %zu sem inverso, %zu violacoes de A/B/C\n",
               rt.bytes, rt.changed_bytes, rt.bad_bytes, rt.opcode_only_viol);
        printf("  [enc] AUX presentes (contados nos opcodes tocados): LOADK=%d GETIMPORT=%d NEWTABLE=%d\n",
               rt.aux_loadk, rt.aux_getimport, rt.aux_newtable);
        printf("  [enc] sha256 cru     = %s\n", h);
        sha256_hex(enc.data(), enc.size(), h);
        printf("  [enc] sha256 encoded = %s\n", h);
    }
    eck(okc && raw != enc && rt.changed_bytes > 0 && rt.bad_bytes == 0 &&
        rt.opcode_only_viol == 0 && rt.byte_equal &&
        rt.aux_loadk > 0 && rt.aux_getimport > 0 && rt.aux_newtable > 0,
        "test_encoding_chunk_roundtrip_aux (encoded!=raw, decode(encoded)==raw byte a byte)");
    eck(okc && rt.bytes > 0 && raw.size() == enc.size(),
        "test_encoding_blob_size_preserved");

    // (3) test_encoding_identity_materialization: 'return 1' com e sem encoder
    static const char kOne[] = "return 1";
    std::string r1, e1;
    bool ok1 = compile_impl(kOne, sizeof(kOne) - 1, NULL, &r1);
    if (ok1) { RbxEncoder e; ok1 = compile_impl(kOne, sizeof(kOne) - 1, &e, &e1); }
    RoundTrip t1;
    memset(&t1, 0, sizeof(t1));
    if (ok1) {
        t1 = roundtrip(r1, e1);
        printf("  [enc] 'return 1': %zu bytes, %zu de opcode codificados, %zu sem inverso, %zu violacoes de A/B/C, tamanho %s\n",
               t1.bytes, t1.changed_bytes, t1.bad_bytes, t1.opcode_only_viol,
               r1.size() == e1.size() ? "preservado" : "ALTERADO");
    }
    eck(ok1 && r1 != e1 && r1.size() == e1.size() && t1.changed_bytes > 0 &&
        t1.bad_bytes == 0 && t1.opcode_only_viol == 0 && t1.byte_equal,
        "test_encoding_identity_materialization");

    // (4) mutacao: com k=1 o inverso TEM de falhar (senao a lei esta sendo ignorada)
    std::string ek1;
    bool okk = false;
    if (ok1) { KEncoder k1(1); okk = compile_impl(kOne, sizeof(kOne) - 1, &k1, &ek1); }
    RoundTrip tk;
    memset(&tk, 0, sizeof(tk));
    if (okk) {
        tk = roundtrip(r1, ek1);
        printf("  [enc] mutacao k=1: %zu bytes alterados, %zu NAO restauram pelo decoder (esperado > 0)\n",
               tk.changed_bytes, tk.bad_bytes);
        sha256_hex(r1.data(), r1.size(), h);   printf("  [enc] sha256 raw        = %s\n", h);
        sha256_hex(e1.data(), e1.size(), h);   printf("  [enc] sha256 enc (k=227)= %s\n", h);
        sha256_hex(ek1.data(), ek1.size(), h); printf("  [enc] sha256 enc (k=1)  = %s\n", h);
    }
    eck(okk && tk.changed_bytes > 0 && tk.bad_bytes > 0 && !tk.byte_equal,
        "test_encoding_mutation_k1_not_inverse");

    // (5) EQUIVALENCIA DE PRODUCAO: compile_source_client() usa WordScopeEncoder; os testes acima
    // usam RbxEncoder (mapeia toda palavra, cego). Se os dois divergirem, o blob de producao deixa
    // de ser o que os testes provam. Sem este teste a classe que produz o blob do cliente tem zero
    // cobertura (achado da revisao de 2026-11-15).
    char* pub = NULL; size_t publen = 0;
    int rcp = compile_source_client(kChunk, sizeof(kChunk) - 1, &pub, &publen);
    bool same = (rcp == 0 && pub && publen == enc.size() && memcmp(pub, enc.data(), publen) == 0);
    if (pub) free(pub);
    printf("  [enc] compile_source_client == RbxEncoder: %s (%zu B)\n", same ? "identico" : "DIVERGENTE", publen);
    eck(same, "test_encoding_client_path_equals_blind_encoder");

    if (pass) *pass = g_ep;
    if (fail) *fail = g_ef;
    return g_ef == 0 ? 0 : 1;
}

} // namespace rbx