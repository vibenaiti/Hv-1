// rbx_editor.h — Wave Editor (grafo de nodes). Interface sem dependencia de Lua: o hv_dr (CLI) e o
// host (bindings hv1.editor.*, so' com RBX_WITH_LUA) linkam a mesma implementacao.
#pragma once
#include <stddef.h>

namespace rbx {

#define ED_MAX_NODES 32
#define ED_MAX_EDGES 64

struct EdNode {
    int   id;
    char  kind[24];
    int   x, y;
    int   has_target;
    double target[3];
    int   lock;
    double interval;
    char  action[16];
    int   players, hud;
};

struct EdEdge { int from, to; };

struct EdGraph {
    char   name[64];
    int    nnodes;
    EdNode nodes[ED_MAX_NODES];
    int    nedges;
    EdEdge edges[ED_MAX_EDGES];
};

void editor_default(EdGraph* g);
int  editor_node_add(EdGraph* g, const char* kind, int x, int y);
int  editor_edge_add(EdGraph* g, int from, int to);
int  editor_node_count(const EdGraph* g);
// 0 = ok; <0 = erro nomeado em `err` (E_EMPTY/E_NO_PARAM/E_UNKNOWN_KIND/E_DUP_ID/E_DANGLING_EDGE/E_CYCLE)
int  editor_validate(const EdGraph* g, char* err, size_t errcap);
int  editor_to_json(const EdGraph* g, char** out, size_t* outlen);                     // documento do editor
int  editor_to_composer_json(const EdGraph* g, char** out, size_t* outlen, char* err, size_t errcap);  // wave executavel
const char* editor_render(const EdGraph* g, char* out, size_t cap);

} // namespace rbx