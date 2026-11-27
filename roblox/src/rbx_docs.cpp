// rbx_docs.cpp — Wave Documentation do hv-1 v1.6: help contextual por primitiva.
//
// Fonte UNICA do texto: o painel (tooltip do node selecionado), a CLI (`hv_dr --docs`) e a API
// (`hv1.docs.*`) leem desta tabela. Documentacao que existe em tres lugares diverge em duas semanas;
// por isso aqui so' ha uma.
//
// Nucleo puro (sem Lua): o hv_dr linka para `--docs`, o host linka para expor hv1.docs e o painel
// linka para o tooltip.
#include "rbx_docs.h"

#include <stdio.h>
#include <string.h>

namespace rbx {

static const PrimDoc kDocs[] = {
    { "teleport", "target, lock",
      "{\"kind\":\"teleport\",\"target\":[0,100,0],\"lock\":true}",
      "Teleporta o personagem para o alvo; lock=true reescreve o CFrame todo frame (CFrame Lock)." },
    { "afk", "interval, action",
      "{\"kind\":\"afk\",\"interval\":5,\"action\":\"jump\"}",
      "Anti-AFK: a cada interval segundos executa action (jump = pula, move = anda 0.1 stud)." },
    { "mirror", "players, hud",
      "{\"kind\":\"mirror\",\"players\":true,\"hud\":true}",
      "Le o estado replicado de todos os jogadores; hud=true imprime uma linha por jogador." },
    { NULL, NULL, NULL, NULL }
};

const PrimDoc* docs_find(const char* kind) {
    if (!kind) return NULL;
    for (int i = 0; kDocs[i].kind; i++)
        if (!strcmp(kDocs[i].kind, kind)) return &kDocs[i];
    return NULL;
}

int docs_count() { int n = 0; while (kDocs[n].kind) n++; return n; }

const char* docs_kind(int i) { return (i >= 0 && i < docs_count()) ? kDocs[i].kind : NULL; }

// linha pronta para o log/CLI (o formato que o gate asserta)
const char* docs_line(const char* kind, char* out, size_t cap) {
    const PrimDoc* d = docs_find(kind);
    if (!d) {
        _snprintf_s(out, cap, _TRUNCATE, "DOCS_FAIL: primitiva desconhecida '%s'", kind ? kind : "?");
        return out;
    }
    _snprintf_s(out, cap, _TRUNCATE, "DOCS_OK: %s primitive, params={%s}, example=%s", d->kind, d->params, d->example);
    return out;
}

const char* docs_help(const char* kind) {
    const PrimDoc* d = docs_find(kind);
    return d ? d->help : NULL;
}

const char* docs_params(const char* kind) {
    const PrimDoc* d = docs_find(kind);
    return d ? d->params : NULL;
}

const char* docs_example(const char* kind) {
    const PrimDoc* d = docs_find(kind);
    return d ? d->example : NULL;
}

// tooltip do painel: varias linhas, quebradas no cap
const char* docs_tooltip(const char* kind, char* out, size_t cap) {
    const PrimDoc* d = docs_find(kind);
    if (!d) { _snprintf_s(out, cap, _TRUNCATE, "sem documentacao para '%s'", kind ? kind : "?"); return out; }
    _snprintf_s(out, cap, _TRUNCATE, "%s: params={%s}\n%s\nexemplo: %s", d->kind, d->params, d->help, d->example);
    return out;
}

} // namespace rbx