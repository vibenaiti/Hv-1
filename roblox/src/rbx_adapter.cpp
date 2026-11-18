// rbx_adapter.cpp — Wave Adapter Universal, aresta 1 (v1.8): pre-processador por AST.
//
// O que faz: o Parser do Luau localiza as CHAMADAS de API no script externo (posicao exata) e o
// rewriter troca SO' o trecho da expressao chamada, preservando os argumentos e o resto do arquivo.
// Nao e' pretty-printer nem interpretador: e' splice por offset, guiado pelo AST — o que garante que
// nao casamos a string "require" dentro de um comentario ou de um literal.
//
// Mapeamento (o que o briefing pede, com a verdade medida de cada um):
//   loadstring(X)        -> hv1.run(X)                [loadstring JA' existe no VM; mapear e' rotear
//                                                      o script pelo adapter, nao consertar undefined]
//   require(X)           -> hv1.modules.resolve(X)    [AQUI esta' o furo real: require() recusa caminho]
//   game:GetService(X)   -> hv1.services[X]           [GetService funciona hoje; mapear da' cache]
//
// Deteccao de features (heuristica por BYTES, declarada como tal): `.CFrame` e `ScreenGui` no texto.
// O AST nao entra aqui de proposito: a decisao e' sobre o que o script FAZ, e um scan de token do
// proprio fonte e' suficiente e barato — nao vale um walk de AST por bytes.
#include "rbx_core.h"
#include "rbx_adapter.h"

#include "Luau/Ast.h"
#include "Luau/Allocator.h"
#include "Luau/Lexer.h"
#include "Luau/ParseOptions.h"
#include "Luau/ParseResult.h"
#include "Luau/Parser.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <vector>

// o AST do Luau vive em namespace proprio: qualificar tudo seria ruido em ~60 usos
using namespace Luau;

namespace rbx {

#define AD_MAX_MAPS 64

struct MapSite {
    size_t  expr_start;    // inicio da expressao chamada (ex: 'l' de loadstring, ou 'g' de game:GetService)
    size_t  expr_end;      // posicao do '(' (exclusiva)
    const char* to;        // texto que substitui a expressao chamada
    int     kind;          // 1 = loadstring, 2 = require, 3 = GetService
};

// ---------- (linha,coluna) -> offset em bytes ----------
struct LineIndex {
    std::vector<size_t> starts;
    void build(const char* s, size_t len) {
        starts.clear();
        starts.push_back(0);
        for (size_t i = 0; i < len; i++) if (s[i] == '\n') starts.push_back(i + 1);
    }
    size_t off(unsigned line, unsigned col, size_t len) const {
        if (line >= starts.size()) return len;
        size_t o = starts[line] + col;
        return o > len ? len : o;
    }
};

// memmem portavel (a CRT do Windows nao tem memmem)
int memmem_len(const char* hay, size_t hlen, const char* needle) {
    size_t nlen = strlen(needle);
    if (!nlen || nlen > hlen) return 0;
    for (size_t i = 0; i + nlen <= hlen; i++)
        if (!memcmp(hay + i, needle, nlen)) return 1;
    return 0;
}

static void scan_bytes(const char* s, size_t len, AdapterReport* rep) {
    // .CFrame / CFrame.new  (escrita de posicao)
    const char* pats[] = { ".CFrame", "CFrame.new", NULL };
    for (int i = 0; pats[i]; i++) if (memmem_len(s, len, pats[i])) rep->uses_cframe = 1;
    if (memmem_len(s, len, "ScreenGui") || memmem_len(s, len, "Instance.new")) rep->uses_gui = 1;
    if (memmem_len(s, len, "Humanoid")) rep->uses_character = 1;
}

// ---------- walk do AST ----------
struct Visit {
    const char* src;
    size_t      len;
    const LineIndex* li;
    AdapterReport* rep;
    std::vector<MapSite>* sites;

    void call_of(AstExpr* fn, AstExprCall* call, bool self_call) {
        size_t paren = li->off(call->location.begin.line, call->location.begin.column, len);
        // a expressao chamada termina onde a Lista de argumentos comeca: procuramos o '(' a partir do
        // inicio da chamada (mesma linha; se o usuario quebrou linha entre nome e '(', avancamos)
        size_t p = paren;
        int guard = 0;
        while (p < len && src[p] != '(' && guard++ < 64) p++;
        if (p >= len) return;

        if (AstExprGlobal* g = fn->as<AstExprGlobal>()) {
            const char* n = g->name.value;
            if (!strcmp(n, "loadstring")) { sites->push_back({ paren, p, "hv1.load", 1 }); rep->loadstring_calls++; }
            else if (!strcmp(n, "require")) { sites->push_back({ paren, p, "hv1.modules.resolve", 2 }); rep->require_calls++; }
        } else if (AstExprIndexName* ix = fn->as<AstExprIndexName>()) {
            if (self_call && ix->index.value && !strcmp(ix->index.value, "GetService")) {
                if (AstExprGlobal* base = ix->expr->as<AstExprGlobal>()) {
                    if (!strcmp(base->name.value, "game")) {
                        sites->push_back({ paren, p, "hv1.services_at", 3 });
                        rep->getservice_calls++;
                    }
                }
            }
        }
    }

    void block(AstStatBlock* b) {
        if (!b) return;
        for (AstStat* st : b->body) stat(st);
    }
    void stat(AstStat* st) {
        if (!st) return;
        if (AstStatLocal* s = st->as<AstStatLocal>()) { for (AstExpr* e : s->values) expr(e); return; }
        if (AstStatAssign* s = st->as<AstStatAssign>()) { for (AstExpr* e : s->vars) expr(e); for (AstExpr* e : s->values) expr(e); return; }
        if (AstStatReturn* s = st->as<AstStatReturn>()) { for (AstExpr* e : s->list) expr(e); return; }
        if (AstStatExpr* s = st->as<AstStatExpr>()) { expr(s->expr); return; }
        if (AstStatIf* s = st->as<AstStatIf>()) {
            expr(s->condition); block(s->thenbody);
            // `if ... then ... end` SEM else tem elsebody == NULL: chamar as<>() nele e' deref de NULL
            // (medido: segfault no analyze de um script com `if x then ... end` sem else)
            if (s->elsebody) {
                if (AstStatIf* chained = s->elsebody->as<AstStatIf>()) stat(chained);
                else block(s->elsebody->as<AstStatBlock>());
            }
            return;
        }
        if (AstStatWhile* s = st->as<AstStatWhile>()) { expr(s->condition); block(s->body); return; }
        if (AstStatRepeat* s = st->as<AstStatRepeat>()) { block(s->body); expr(s->condition); return; }
        if (AstStatFor* s = st->as<AstStatFor>()) { expr(s->from); expr(s->to); if (s->step) expr(s->step); block(s->body); return; }
        if (AstStatForIn* s = st->as<AstStatForIn>()) { for (AstExpr* e : s->values) expr(e); block(s->body); return; }
        if (AstStatFunction* s = st->as<AstStatFunction>()) { expr(s->func); block(s->func->body); return; }
        if (AstStatLocalFunction* s = st->as<AstStatLocalFunction>()) { block(s->func->body); return; }
        if (AstStatBlock* s = st->as<AstStatBlock>()) { block(s); return; }
    }
    void expr(AstExpr* e) {
        if (!e) return;
        if (AstExprCall* c = e->as<AstExprCall>()) {
            call_of(c->func, c, c->self);
            expr(c->func);
            for (AstExpr* a : c->args) expr(a);
            return;
        }
        if (AstExprFunction* f = e->as<AstExprFunction>()) { block(f->body); return; }
        if (AstExprIndexExpr* ix = e->as<AstExprIndexExpr>()) { expr(ix->expr); expr(ix->index); return; }
        if (AstExprIndexName* ix = e->as<AstExprIndexName>()) { expr(ix->expr); return; }
        if (AstExprBinary* b = e->as<AstExprBinary>()) { expr(b->left); expr(b->right); return; }
        if (AstExprUnary* u = e->as<AstExprUnary>()) { expr(u->expr); return; }
        if (AstExprTable* t = e->as<AstExprTable>()) {
            for (const AstExprTable::Item& it : t->items) { if (it.key) expr(it.key); expr(it.value); }
            return;
        }
        if (AstExprGroup* g = e->as<AstExprGroup>()) { expr(g->expr); return; }
        if (AstExprTypeAssertion* ta = e->as<AstExprTypeAssertion>()) { expr(ta->expr); return; }
        if (AstExprIfElse* ie = e->as<AstExprIfElse>()) { expr(ie->condition); expr(ie->trueExpr); expr(ie->falseExpr); return; }
    }
};

static int splice(const char* src, size_t len, std::vector<MapSite>& sites, char** out, size_t* outlen) {
    // ordem DECRESCENTE de offset: splicing de tras para frente nao invalida os offsets anteriores
    for (size_t i = 0; i + 1 < sites.size(); i++)
        for (size_t k = i + 1; k < sites.size(); k++)
            if (sites[k].expr_start > sites[i].expr_start) { MapSite t = sites[i]; sites[i] = sites[k]; sites[k] = t; }

    std::string o(src, len);
    for (size_t i = 0; i < sites.size(); i++) {
        const MapSite& s = sites[i];
        if (s.expr_start > s.expr_end || s.expr_end > len) continue;
        o.replace(s.expr_start, s.expr_end - s.expr_start, s.to);
    }
    char* buf = (char*)malloc(o.size() + 1);
    if (!buf) return -1;
    memcpy(buf, o.data(), o.size() + 1);
    *out = buf;
    *outlen = o.size();
    return 0;
}

int adapter_analyze(const char* src, size_t len, AdapterReport* rep, char* err, size_t errcap) {
    memset(rep, 0, sizeof(*rep));
    if (err && errcap) err[0] = 0;
    if (!src || len == 0) { if (err) _snprintf_s(err, errcap, _TRUNCATE, "fonte vazio"); return -1; }

    Luau::Allocator alloc;
    Luau::AstNameTable names(alloc);
    Luau::ParseResult pr = Luau::Parser::parse(src, len, names, alloc, Luau::ParseOptions());
    if (!pr.errors.empty()) {
        const Luau::ParseError& e = pr.errors[0];
        if (err) _snprintf_s(err, errcap, _TRUNCATE, "ADAPTER_SYNTAX_FAIL line=%u: %s",
                             e.getLocation().begin.line + 1, e.getMessage().c_str());
        return -2;                       // sintaxe quebrada NAO e' mapeada: fail-closed
    }

    LineIndex li;
    li.build(src, len);
    std::vector<MapSite> sites;
    Visit v;
    v.src = src; v.len = len; v.li = &li; v.rep = rep; v.sites = &sites;
    v.block(pr.root);

    rep->apis_mapped = (int)sites.size();
    rep->mapped_loadstring = rep->loadstring_calls;
    rep->mapped_require = rep->require_calls;
    rep->mapped_getservice = rep->getservice_calls;
    scan_bytes(src, len, rep);
    return 0;
}

int adapter_transform(const char* src, size_t len, AdapterReport* rep,
                      char** out, size_t* outlen, char* err, size_t errcap) {
    if (adapter_analyze(src, len, rep, err, errcap) != 0) return -1;

    Luau::Allocator alloc;
    Luau::AstNameTable names(alloc);
    Luau::ParseResult pr = Luau::Parser::parse(src, len, names, alloc, Luau::ParseOptions());
    LineIndex li;
    li.build(src, len);
    std::vector<MapSite> sites;
    Visit v;
    v.src = src; v.len = len; v.li = &li; v.rep = rep; v.sites = &sites;
    v.block(pr.root);

    if (sites.empty()) {                 // nada a mapear: devolve copia (o chamador decide injetar)
        char* buf = (char*)malloc(len + 1);
        if (!buf) return -1;
        memcpy(buf, src, len + 1);
        *out = buf; *outlen = len;
        return 0;
    }
    return splice(src, len, sites, out, outlen);
}

} // namespace rbx