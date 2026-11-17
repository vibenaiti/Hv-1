// rbx_editor.cpp — Wave Editor do hv-1 v1.4 ("IDE" layer): modelo de grafo de nodes.
//
// O que este arquivo E': o MODELO do editor — nodes, portas (entrada/saida), arestas, validacao e
// serializacao para o JSON que o Wave Composer ja' consome. E' ele que o painel arrasta (o mesmo
// modelo, chamado pelos mesmos botoes) e e' ele que a CLI exercita em `hv_dr --editor`.
//
// O que este arquivo NAO E': um framework de renderizacao. "Drag-and-drop" de verdade precisa de
// janela e mouse; aqui a geometria (x,y) e' DADO do node e o desenho de texto (render) prova a
// topologia. Quem arrasta e' o painel Win32; o que o teste pode medir sem GUI e' o grafo, o JSON e a
// validacao — e e' isso que este modulo entrega, sem fingir evento de mouse.
//
// Regras de validacao (todas com erro nomeado, nenhuma silenciosa):
//   E_UNKNOWN_KIND, E_DUP_ID, E_NO_PARAM, E_BAD_TARGET, E_DANGLING_EDGE, E_CYCLE, E_EMPTY
#include "rbx_composer.h"
#include "rbx_editor.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <vector>

#define ED_MAX_NODES 32
#define ED_MAX_EDGES 64

namespace rbx {

// ---------------- defaults ----------------
static void node_teleport(EdNode* n, int id, int x, int y, double tx, double ty, double tz, int lock) {
    memset(n, 0, sizeof(*n));
    n->id = id; strncpy_s(n->kind, sizeof(n->kind), "teleport", _TRUNCATE);
    n->x = x; n->y = y;
    n->has_target = 1; n->target[0] = tx; n->target[1] = ty; n->target[2] = tz; n->lock = lock;
}

static void node_afk(EdNode* n, int id, int x, int y, double interval, const char* action) {
    memset(n, 0, sizeof(*n));
    n->id = id; strncpy_s(n->kind, sizeof(n->kind), "afk", _TRUNCATE);
    n->x = x; n->y = y; n->interval = interval;
    strncpy_s(n->action, sizeof(n->action), action ? action : "jump", _TRUNCATE);
}

static void node_mirror(EdNode* n, int id, int x, int y, int players, int hud) {
    memset(n, 0, sizeof(*n));
    n->id = id; strncpy_s(n->kind, sizeof(n->kind), "mirror", _TRUNCATE);
    n->x = x; n->y = y; n->players = players; n->hud = hud;
}

// grafo padrao do editor: a cadeia teleport -> afk -> mirror (o "hello world" do composer)
void editor_default(EdGraph* g) {
    memset(g, 0, sizeof(*g));
    strncpy_s(g->name, sizeof(g->name), "edited_wave", _TRUNCATE);
    node_teleport(&g->nodes[0], 1, 40, 80, 0, 100, 0, 1);
    node_afk(&g->nodes[1], 2, 260, 80, 5, "jump");
    node_mirror(&g->nodes[2], 3, 480, 80, 1, 1);
    g->nnodes = 3;
    g->edges[0].from = 1; g->edges[0].to = 2;
    g->edges[1].from = 2; g->edges[1].to = 3;
    g->nedges = 2;
}

int editor_node_add(EdGraph* g, const char* kind, int x, int y) {
    if (!g || g->nnodes >= ED_MAX_NODES) return -1;
    int id = 1;
    for (int i = 0; i < g->nnodes; i++) if (g->nodes[i].id >= id) id = g->nodes[i].id + 1;
    EdNode* n = &g->nodes[g->nnodes++];
    if (!strcmp(kind, "teleport"))      node_teleport(n, id, x, y, 0, 100, 0, 1);
    else if (!strcmp(kind, "afk"))      node_afk(n, id, x, y, 5, "jump");
    else if (!strcmp(kind, "mirror"))   node_mirror(n, id, x, y, 1, 1);
    else { g->nnodes--; return -2; }
    return id;
}

int editor_edge_add(EdGraph* g, int from, int to) {
    if (!g || g->nedges >= ED_MAX_EDGES) return -1;
    g->edges[g->nedges].from = from;
    g->edges[g->nedges].to = to;
    g->nedges++;
    return 0;
}

// ---------------- validacao ----------------
static int idx_of(const EdGraph* g, int id) {
    for (int i = 0; i < g->nnodes; i++) if (g->nodes[i].id == id) return i;
    return -1;
}

// campos obrigatorios por kind (o mesmo contrato do composer) + aresta valida + ciclo
int editor_validate(const EdGraph* g, char* err, size_t errcap) {
    if (err && errcap) err[0] = 0;
    if (!g || g->nnodes == 0) { if (err) _snprintf_s(err, errcap, _TRUNCATE, "E_EMPTY"); return -1; }

    for (int i = 0; i < g->nnodes; i++) {
        const EdNode* n = &g->nodes[i];
        if (!strcmp(n->kind, "teleport")) {
            if (!n->has_target) { if (err) _snprintf_s(err, errcap, _TRUNCATE, "E_NO_PARAM node=%d kind=teleport campo=target", n->id); return -2; }
        } else if (!strcmp(n->kind, "afk")) {
            if (n->interval <= 0) { if (err) _snprintf_s(err, errcap, _TRUNCATE, "E_NO_PARAM node=%d kind=afk campo=interval", n->id); return -2; }
            if (strcmp(n->action, "jump") && strcmp(n->action, "move")) {
                if (err) _snprintf_s(err, errcap, _TRUNCATE, "E_NO_PARAM node=%d kind=afk campo=action", n->id);
                return -2;
            }
        } else if (strcmp(n->kind, "mirror") != 0) {
            if (err) _snprintf_s(err, errcap, _TRUNCATE, "E_UNKNOWN_KIND node=%d kind=%s", n->id, n->kind);
            return -3;
        }
        for (int k = i + 1; k < g->nnodes; k++)
            if (g->nodes[k].id == n->id) {
                if (err) _snprintf_s(err, errcap, _TRUNCATE, "E_DUP_ID id=%d", n->id);
                return -4;
            }
    }

    for (int e = 0; e < g->nedges; e++) {
        if (idx_of(g, g->edges[e].from) < 0 || idx_of(g, g->edges[e].to) < 0) {
            if (err) _snprintf_s(err, errcap, _TRUNCATE, "E_DANGLING_EDGE %d->%d", g->edges[e].from, g->edges[e].to);
            return -5;
        }
        if (g->edges[e].from == g->edges[e].to) {
            if (err) _snprintf_s(err, errcap, _TRUNCATE, "E_CYCLE node=%d (auto-aresta)", g->edges[e].from);
            return -6;
        }
    }

    // ciclo: caminhamento por cor (0 branco / 1 cinza / 2 preto) sobre as arestas
    int color[ED_MAX_NODES] = {0};
    for (int s = 0; s < g->nnodes; s++) {
        if (color[s]) continue;
        int stack[ED_MAX_NODES * 2], sp = 0;
        stack[sp++] = s;
        while (sp) {
            int cur = stack[sp - 1];
            if (color[cur] == 0) color[cur] = 1;
            int advanced = 0;
            for (int e = 0; e < g->nedges; e++) {
                if (g->edges[e].from != g->nodes[cur].id) continue;
                int nx = idx_of(g, g->edges[e].to);
                if (nx < 0) continue;
                if (color[nx] == 1) {
                    if (err) _snprintf_s(err, errcap, _TRUNCATE, "E_CYCLE node=%d->%d", g->nodes[cur].id, g->nodes[nx].id);
                    return -6;
                }
                if (color[nx] == 0) { stack[sp++] = nx; advanced = 1; break; }
            }
            if (!advanced) { color[cur] = 2; sp--; }
            if (sp >= ED_MAX_NODES * 2) break;
        }
    }
    return 0;
}

// ---------------- serializacao ----------------
// JSON do EDITOR (com posicoes e arestas: o que o painel reabre)
int editor_to_json(const EdGraph* g, char** out, size_t* outlen) {
    std::string o;
    char b[256];
    o += "{\n  \"name\": ";
    o += '"'; o += g->name; o += '"';
    o += ",\n  \"nodes\": [\n";
    for (int i = 0; i < g->nnodes; i++) {
        const EdNode* n = &g->nodes[i];
        _snprintf_s(b, sizeof(b), _TRUNCATE, "    { \"id\": %d, \"kind\": \"%s\", \"x\": %d, \"y\": %d", n->id, n->kind, n->x, n->y);
        o += b;
        if (!strcmp(n->kind, "teleport")) {
            _snprintf_s(b, sizeof(b), _TRUNCATE, ", \"target\": [%g, %g, %g], \"lock\": %s",
                        n->target[0], n->target[1], n->target[2], n->lock ? "true" : "false");
            o += b;
        } else if (!strcmp(n->kind, "afk")) {
            _snprintf_s(b, sizeof(b), _TRUNCATE, ", \"interval\": %g, \"action\": \"%s\"", n->interval, n->action);
            o += b;
        } else {
            _snprintf_s(b, sizeof(b), _TRUNCATE, ", \"players\": %s, \"hud\": %s",
                        n->players ? "true" : "false", n->hud ? "true" : "false");
            o += b;
        }
        o += (i + 1 < g->nnodes) ? " },\n" : " }\n";
    }
    o += "  ],\n  \"edges\": [\n";
    for (int e = 0; e < g->nedges; e++) {
        _snprintf_s(b, sizeof(b), _TRUNCATE, "    { \"from\": %d, \"to\": %d }%s\n",
                    g->edges[e].from, g->edges[e].to, (e + 1 < g->nedges) ? "," : "");
        o += b;
    }
    o += "  ]\n}\n";
    char* buf = (char*)malloc(o.size() + 1);
    if (!buf) return -1;
    memcpy(buf, o.data(), o.size() + 1);
    *out = buf;
    *outlen = o.size();
    return 0;
}

// JSON do COMPOSER (o que o Wave Composer consome): primitivas na ORDEM da cadeia de arestas.
// Sem arestas, usa a ordem dos nodes. E' a ponte editor -> wave executavel.
int editor_to_composer_json(const EdGraph* g, char** out, size_t* outlen, char* err, size_t errcap) {
    if (editor_validate(g, err, errcap) != 0) return -1;

    int order[ED_MAX_NODES], on = 0;
    // cadeia: comeca em node sem entrada; segue as arestas; resto entra na ordem declarada
    int has_in[ED_MAX_NODES] = {0};
    for (int e = 0; e < g->nedges; e++) {
        int t = idx_of(g, g->edges[e].to);
        if (t >= 0) has_in[t] = 1;
    }
    for (int s = 0; s < g->nnodes; s++) {
        if (has_in[s]) continue;
        int cur = s;
        int guard = 0;
        while (cur >= 0 && guard++ < ED_MAX_NODES && on < ED_MAX_NODES) {
            order[on++] = cur;
            int next = -1;
            for (int e = 0; e < g->nedges; e++) if (g->edges[e].from == g->nodes[cur].id) { next = idx_of(g, g->edges[e].to); break; }
            cur = next;
        }
    }
    for (int i = 0; i < g->nnodes && on < ED_MAX_NODES; i++) {
        bool seen = false;
        for (int k = 0; k < on; k++) if (order[k] == i) seen = true;
        if (!seen) order[on++] = i;
    }

    std::string o;
    char b[320];
    o += "{\n  \"name\": \"";
    o += g->name;
    o += "\",\n  \"primitives\": [\n";
    for (int i = 0; i < on; i++) {
        const EdNode* n = &g->nodes[order[i]];
        _snprintf_s(b, sizeof(b), _TRUNCATE, "    { \"kind\": \"%s\"", n->kind);
        o += b;
        if (!strcmp(n->kind, "teleport")) {
            _snprintf_s(b, sizeof(b), _TRUNCATE, ", \"target\": [%g, %g, %g], \"lock\": %s",
                        n->target[0], n->target[1], n->target[2], n->lock ? "true" : "false");
            o += b;
        } else if (!strcmp(n->kind, "afk")) {
            _snprintf_s(b, sizeof(b), _TRUNCATE, ", \"interval\": %g, \"action\": \"%s\"", n->interval, n->action);
            o += b;
        } else {
            _snprintf_s(b, sizeof(b), _TRUNCATE, ", \"players\": %s, \"hud\": %s",
                        n->players ? "true" : "false", n->hud ? "true" : "false");
            o += b;
        }
        o += (i + 1 < on) ? " },\n" : " }\n";
    }
    o += "  ]\n}\n";
    char* buf = (char*)malloc(o.size() + 1);
    if (!buf) return -1;
    memcpy(buf, o.data(), o.size() + 1);
    *out = buf;
    *outlen = o.size();
    return 0;
}

// ---------------- render (o "canvas" de texto) ----------------
// Desenha a topologia: cada node com seus parametros e uma linha por aresta. E' o que o log mostra
// quando nao ha janela — prova a CONEXAO, nao finge pixel.
const char* editor_render(const EdGraph* g, char* out, size_t cap) {
    size_t o = 0;
    o += (size_t)_snprintf_s(out + o, cap - o, _TRUNCATE, "WAVE %s (%d nodes, %d edges)\n", g->name, g->nnodes, g->nedges);
    for (int i = 0; i < g->nnodes; i++) {
        const EdNode* n = &g->nodes[i];
        const char* label = "";
        char params[200] = {0};
        if (!strcmp(n->kind, "teleport"))
            _snprintf_s(params, sizeof(params), _TRUNCATE, "target=[%g,%g,%g], lock=%s",
                        n->target[0], n->target[1], n->target[2], n->lock ? "true" : "false");
        else if (!strcmp(n->kind, "afk"))
            _snprintf_s(params, sizeof(params), _TRUNCATE, "interval=%g, action=%s", n->interval, n->action);
        else
            _snprintf_s(params, sizeof(params), _TRUNCATE, "players=%s, hud=%s",
                        n->players ? "true" : "false", n->hud ? "true" : "false");
        label = "";
        o += (size_t)_snprintf_s(out + o, cap - o, _TRUNCATE, "  [%d] %s@(%d,%d) %s\n", n->id, n->kind, n->x, n->y, params);
        for (int e = 0; e < g->nedges; e++)
            if (g->edges[e].from == n->id)
                o += (size_t)_snprintf_s(out + o, cap - o, _TRUNCATE, "      |-> [%d]\n", g->edges[e].to);
        (void)label;
        if (o + 200 >= cap) break;
    }
    return out;
}

int editor_node_count(const EdGraph* g) { return g ? g->nnodes : 0; }

} // namespace rbx