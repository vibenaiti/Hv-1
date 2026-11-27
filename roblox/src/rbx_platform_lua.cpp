// rbx_platform_lua.cpp — bindings Luau do v1.4 (editor, cloud, analytics).
//
// So' host/UI (RBX_WITH_LUA): o hv_dr usa os nucleos puros (rbx_editor/rbx_cloud/rbx_analytics) sem
// headers do Luau. Um arquivo so' para os tres bindings, porque nenhum deles tem estado proprio — sao
// tradutores de struct para tabela Lua.
//
// API exposta:
//   hv1.editor.default()                  -> handle do grafo padrao (3 nodes)
//   hv1.editor.add_node(kind, x, y)       -> id (ou nil, erro)
//   hv1.editor.connect(from, to)          -> true | nil, erro
//   hv1.editor.validate()                 -> true, "OK" | false, "E_..."
//   hv1.editor.render()                   -> string (topologia em texto)
//   hv1.editor.to_composer_json()         -> string JSON (o que o composer consome)
//   hv1.editor.nodes()                    -> array {id, kind, x, y, params}
//   hv1.editor.reset(g)
//   hv1.cloud.sync(root, origin)          -> {uploaded, downloaded, unchanged, failed, log}
//   hv1.analytics.aggregate(dir)          -> {users, waves, avg_cpu_ms, primitives{}, top_waves{{name,users}}}
//   hv1.analytics.hud()                   -> "ANALYTICS: users=N waves=M avg_cpu=X.XXms/frame"
#include "rbx_core.h"
#include "rbx_editor.h"
#include "rbx_cloud.h"
#include "rbx_analytics.h"
#include "rbx_panel.h"
#include "rbx_docs.h"
#include <windows.h>

#include "rbx_update.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "lua.h"
#include "lualib.h"

namespace rbx {

// um grafo por VM (o editor e' estado de sessao, nao variavel global frouxa)
static EdGraph g_ed;
static bool    g_ed_init = false;
static AnAgg   g_an;
static bool    g_an_valid = false;

static EdGraph* ed(lua_State* L, int idx) {
    if (!g_ed_init) { editor_default(&g_ed); g_ed_init = true; }
    return &g_ed;
}

static void push_params(lua_State* L, const EdNode* n) {
    lua_newtable(L);
    if (!strcmp(n->kind, "teleport")) {
        lua_pushstring(L, "target");
        lua_newtable(L);
        for (int i = 0; i < 3; i++) { lua_pushinteger(L, i + 1); lua_pushnumber(L, n->target[i]); lua_settable(L, -3); }
        lua_settable(L, -3);
        lua_pushstring(L, "lock"); lua_pushboolean(L, n->lock); lua_settable(L, -3);
    } else if (!strcmp(n->kind, "afk")) {
        lua_pushstring(L, "interval"); lua_pushnumber(L, n->interval); lua_settable(L, -3);
        lua_pushstring(L, "action");   lua_pushstring(L, n->action);   lua_settable(L, -3);
    } else {
        lua_pushstring(L, "players"); lua_pushboolean(L, n->players); lua_settable(L, -3);
        lua_pushstring(L, "hud");     lua_pushboolean(L, n->hud);     lua_settable(L, -3);
    }
}

static int l_ed_default(lua_State* L) {
    editor_default(&g_ed);
    g_ed_init = true;
    lua_pushinteger(L, g_ed.nnodes);
    return 1;
}

static int l_ed_reset(lua_State* L) { editor_default(&g_ed); g_ed_init = true; lua_pushboolean(L, 1); return 1; }

static int l_ed_add(lua_State* L) {
    const char* kind = luaL_checkstring(L, 1);
    int x = (int)luaL_optinteger(L, 2, 0);
    int y = (int)luaL_optinteger(L, 3, 0);
    if (!g_ed_init) { editor_default(&g_ed); g_ed_init = true; }
    int id = editor_node_add(&g_ed, kind, x, y);
    if (id < 0) { lua_pushnil(L); lua_pushfstring(L, "E_UNKNOWN_KIND kind=%s", kind); return 2; }
    lua_pushinteger(L, id);
    return 1;
}

static int l_ed_connect(lua_State* L) {
    int a = (int)luaL_checkinteger(L, 1);
    int b = (int)luaL_checkinteger(L, 2);
    if (!g_ed_init) { editor_default(&g_ed); g_ed_init = true; }
    if (editor_edge_add(&g_ed, a, b) != 0) { lua_pushnil(L); lua_pushstring(L, "E_EDGE_LIMIT"); return 2; }
    char err[160] = {0};
    if (editor_validate(&g_ed, err, sizeof(err)) != 0) {
        g_ed.nedges--;                     // aresta que invalida o grafo nao fica
        lua_pushnil(L);
        lua_pushstring(L, err);
        return 2;
    }
    lua_pushboolean(L, 1);
    return 1;
}

static int l_ed_validate(lua_State* L) {
    if (!g_ed_init) { editor_default(&g_ed); g_ed_init = true; }
    char err[160] = {0};
    int rc = editor_validate(&g_ed, err, sizeof(err));
    lua_pushboolean(L, rc == 0);
    lua_pushstring(L, rc == 0 ? "OK" : err);
    return 2;
}

static int l_ed_render(lua_State* L) {
    if (!g_ed_init) { editor_default(&g_ed); g_ed_init = true; }
    char buf[2048];
    lua_pushstring(L, editor_render(&g_ed, buf, sizeof(buf)));
    return 1;
}

static int l_ed_json(lua_State* L) {
    if (!g_ed_init) { editor_default(&g_ed); g_ed_init = true; }
    char* js = NULL; size_t len = 0;
    char err[160] = {0};
    if (editor_to_composer_json(&g_ed, &js, &len, err, sizeof(err)) != 0) {
        lua_pushnil(L); lua_pushstring(L, err); return 2;
    }
    lua_pushlstring(L, js, len);
    free(js);
    return 1;
}

static int l_ed_nodes(lua_State* L) {
    if (!g_ed_init) { editor_default(&g_ed); g_ed_init = true; }
    lua_newtable(L);
    for (int i = 0; i < g_ed.nnodes; i++) {
        lua_pushinteger(L, i + 1);
        lua_newtable(L);
        lua_pushstring(L, "id");   lua_pushinteger(L, g_ed.nodes[i].id);         lua_settable(L, -3);
        lua_pushstring(L, "kind"); lua_pushstring(L, g_ed.nodes[i].kind);        lua_settable(L, -3);
        lua_pushstring(L, "x");    lua_pushinteger(L, g_ed.nodes[i].x);          lua_settable(L, -3);
        lua_pushstring(L, "y");    lua_pushinteger(L, g_ed.nodes[i].y);          lua_settable(L, -3);
        lua_pushstring(L, "params"); push_params(L, &g_ed.nodes[i]);             lua_settable(L, -3);
        lua_settable(L, -3);
    }
    return 1;
}

// ---------------- cloud ----------------
static int l_cloud_sync(lua_State* L) {
    const char* root = luaL_optstring(L, 1, "C:\\hv\\waves");
    const char* origin = luaL_optstring(L, 2, "http://127.0.0.1:8796/");
    CloudResult res;
    char line[512];
    int rc = cloud_sync(root, origin, &res, line, sizeof(line));
    lua_newtable(L);
    lua_pushstring(L, "uploaded");   lua_pushinteger(L, res.uploaded);   lua_settable(L, -3);
    lua_pushstring(L, "downloaded"); lua_pushinteger(L, res.downloaded); lua_settable(L, -3);
    lua_pushstring(L, "unchanged");  lua_pushinteger(L, res.unchanged);  lua_settable(L, -3);
    lua_pushstring(L, "failed");     lua_pushinteger(L, res.failed);     lua_settable(L, -3);
    lua_pushstring(L, "log");        lua_pushstring(L, line);            lua_settable(L, -3);
    lua_pushstring(L, "ok");         lua_pushboolean(L, rc == 0);        lua_settable(L, -3);
    return 1;
}

// v1.5: sync assincrono — dispara e devolve; o script continua rodando (o polling e' hv1.cloud.status)
static int l_cloud_sync_async(lua_State* L) {
    const char* root = luaL_optstring(L, 1, "C:\\hv\\waves");
    const char* origin = luaL_optstring(L, 2, "http://127.0.0.1:8796/");
    int rc = cloud_sync_async(root, origin);
    lua_pushboolean(L, rc == 0);
    lua_pushinteger(L, rc);          // 0 = iniciado | 1 = BUSY | 2 = sem thread
    return 2;
}

static int l_cloud_status(lua_State* L) {
    CloudResult res;
    char logbuf[512];
    int st = cloud_job_snapshot(&res, logbuf, sizeof(logbuf));
    lua_newtable(L);
    lua_pushstring(L, "state");      lua_pushinteger(L, st);              lua_settable(L, -3);
    lua_pushstring(L, "running");    lua_pushboolean(L, st == 1);         lua_settable(L, -3);
    lua_pushstring(L, "done");       lua_pushboolean(L, st == 2);         lua_settable(L, -3);
    lua_pushstring(L, "uploaded");   lua_pushinteger(L, res.uploaded);    lua_settable(L, -3);
    lua_pushstring(L, "downloaded"); lua_pushinteger(L, res.downloaded);  lua_settable(L, -3);
    lua_pushstring(L, "unchanged");  lua_pushinteger(L, res.unchanged);   lua_settable(L, -3);
    lua_pushstring(L, "failed");     lua_pushinteger(L, res.failed);      lua_settable(L, -3);
    lua_pushstring(L, "log");        lua_pushstring(L, logbuf);           lua_settable(L, -3);
    return 1;
}

// ---------------- analytics ----------------
static void push_agg(lua_State* L) {
    lua_newtable(L);
    lua_pushstring(L, "users");   lua_pushinteger(L, g_an.users);   lua_settable(L, -3);
    lua_pushstring(L, "waves");   lua_pushinteger(L, g_an.waves);   lua_settable(L, -3);
    lua_pushstring(L, "avg_cpu_ms");
    lua_pushnumber(L, g_an.cpu_samples ? (g_an.cpu_sum / g_an.cpu_samples) : 0.0);
    lua_settable(L, -3);
    lua_pushstring(L, "primitives");
    lua_newtable(L);
    for (std::map<std::string, long long>::const_iterator it = g_an.prim.begin(); it != g_an.prim.end(); ++it) {
        lua_pushlstring(L, it->first.data(), it->first.size());
        lua_pushinteger(L, (lua_Integer)it->second);
        lua_settable(L, -3);
    }
    lua_settable(L, -3);
    lua_pushstring(L, "top_waves");
    lua_newtable(L);
    int i = 0;
    for (std::map<std::string, int>::const_iterator it = g_an.wave_users.begin(); it != g_an.wave_users.end(); ++it) {
        lua_pushinteger(L, ++i);
        lua_newtable(L);
        lua_pushstring(L, "name");  lua_pushlstring(L, it->first.data(), it->first.size()); lua_settable(L, -3);
        lua_pushstring(L, "users"); lua_pushinteger(L, it->second);                          lua_settable(L, -3);
        lua_settable(L, -3);
    }
    lua_settable(L, -3);
}

static int l_an_aggregate(lua_State* L) {
    const char* dir = luaL_optstring(L, 1, "C:\\hv\\analytics\\events");
    char err[256] = {0};
    int rc = analytics_aggregate(dir, &g_an, err, sizeof(err));
    g_an_valid = (rc == 0);
    if (rc != 0) { lua_pushnil(L); lua_pushstring(L, err[0] ? err : "ANALYTICS_NO_EVENTS"); return 2; }
    push_agg(L);
    return 1;
}

static int l_an_hud(lua_State* L) {
    if (!g_an_valid) { lua_pushstring(L, "ANALYTICS: n/d (rode aggregate)"); return 1; }
    double avg = g_an.cpu_samples ? (g_an.cpu_sum / g_an.cpu_samples) : 0.0;
    lua_pushfstring(L, "ANALYTICS: users=%d waves=%d avg_cpu=%.2fms/frame", g_an.users, g_an.waves, avg);
    return 1;
}

// v1.5: o painel NATIVO exposto na API. Roda o roteiro deterministico (janela real + mesmos
// handlers + salvamento) e devolve o relatorio. E' o que o Ace usa para "criar um wave na UI".
static int l_panel_script(lua_State* L) {
    if (!g_ed_init) { editor_default(&g_ed); g_ed_init = true; }
    PanelReport rep;
    int rc = panel_run_script(&g_ed, &rep);
    // [Executar wave] clicado -> executa AGORA (fora do WndProc), pelo mesmo caminho da API publica
    if (rep.run_clicked) {
        char* js = NULL;
        size_t jlen = 0;
        char e2[200] = {0};
        if (editor_to_composer_json(&g_ed, &js, &jlen, e2, sizeof(e2)) == 0) {
            lua_getglobal(L, "hv1");
            lua_getfield(L, -1, "composer");
            lua_getfield(L, -1, "load");
            lua_pushlstring(L, js, jlen);
            lua_pushstring(L, "panel_wave");
            int pr = lua_pcall(L, 2, 2, 0);
            char line[256];
            if (pr == 0 && !lua_isnil(L, -2)) {
                rep.ran = 1;
                // carregar o chunk nao EXECUTA as primitivas: chama CORE:start() (Heartbeat) e um tick
                // para que o clique realmente rode o wave — e a telemetria prove isso.
                lua_pushvalue(L, -2);
                lua_getfield(L, -1, "start");
                if (lua_isfunction(L, -1)) {
                    lua_pushvalue(L, -2);
                    if (lua_pcall(L, 1, 2, 0) != 0) lua_pop(L, 1);
                    else lua_pop(L, 2);
                } else lua_pop(L, 2);
                lua_getfield(L, -1, "tick");
                if (lua_isfunction(L, -1)) {
                    lua_pushvalue(L, -2);
                    lua_pushnumber(L, 0.016);
                    if (lua_pcall(L, 2, 1, 0) != 0) lua_pop(L, 1);
                    else lua_pop(L, 1);
                } else lua_pop(L, 1);
                lua_pop(L, 1);   // copia do CORE
                lua_getglobal(L, "hv1");
                lua_getfield(L, -1, "telemetry");
                lua_getfield(L, -1, "hud");
                char tel[256] = {0};
                if (lua_isfunction(L, -1)) {
                    if (lua_pcall(L, 0, 1, 0) == 0) {
                        const char* t = lua_tostring(L, -1);
                        if (t) strncpy_s(tel, sizeof(tel), t, _TRUNCATE);
                        lua_pop(L, 1);
                    } else lua_pop(L, 1);
                } else lua_pop(L, 1);
                lua_pop(L, 2);   // telemetry + hv1
                _snprintf_s(line, sizeof(line), _TRUNCATE,
                            "PANEL_RUN: wave executado na VM (nodes=%d, %llu B) | %s",
                            g_ed.nnodes, (unsigned long long)jlen, tel[0] ? tel : "sem telemetria");
                lua_pop(L, 2);
            } else {
                const char* e = lua_tostring(L, -1);
                _snprintf_s(line, sizeof(line), _TRUNCATE, "PANEL_RUN_FAIL: %s", e ? e : "?");
                lua_pop(L, 3);
            }
            log("%s", line);
            panel_set_run_result(line);
            strncpy_s(rep.run_result, sizeof(rep.run_result), line, _TRUNCATE);
        }
        free(js);
    }
    lua_newtable(L);
    lua_pushstring(L, "ok");          lua_pushboolean(L, rc == 0);        lua_settable(L, -3);
    lua_pushstring(L, "nodes_drawn"); lua_pushinteger(L, rep.nodes_drawn); lua_settable(L, -3);
    lua_pushstring(L, "edges_drawn"); lua_pushinteger(L, rep.edges_drawn); lua_settable(L, -3);
    lua_pushstring(L, "dragged");     lua_pushboolean(L, rep.dragged);     lua_settable(L, -3);
    lua_pushstring(L, "drag_dx");     lua_pushinteger(L, rep.drag_dx);     lua_settable(L, -3);
    lua_pushstring(L, "edited");      lua_pushboolean(L, rep.edited);      lua_settable(L, -3);
    lua_pushstring(L, "edit_from");   lua_pushnumber(L, rep.edit_from);    lua_settable(L, -3);
    lua_pushstring(L, "edit_to");     lua_pushnumber(L, rep.edit_to);      lua_settable(L, -3);
    lua_pushstring(L, "saved");       lua_pushboolean(L, rep.saved);       lua_settable(L, -3);
    lua_pushstring(L, "save_path");   lua_pushstring(L, rep.save_path);    lua_settable(L, -3);
    lua_pushstring(L, "capture");     lua_pushstring(L, rep.capture_path); lua_settable(L, -3);
    lua_pushstring(L, "imgui");       lua_pushboolean(L, rep.imgui_present); lua_settable(L, -3);
    lua_pushstring(L, "run_clicked"); lua_pushboolean(L, rep.run_clicked); lua_settable(L, -3);
    lua_pushstring(L, "ran");         lua_pushboolean(L, rep.ran);         lua_settable(L, -3);
    lua_pushstring(L, "run_result");  lua_pushstring(L, rep.run_result);   lua_settable(L, -3);
    return 1;
}

void register_editor(lua_State* L) {
    lua_getglobal(L, "hv1");
    if (!lua_istable(L, -1)) { lua_pop(L, 1); lua_newtable(L); lua_pushvalue(L, -1); lua_setglobal(L, "hv1"); }
    lua_newtable(L);
    RBX_REG(L, "default",           l_ed_default);
    RBX_REG(L, "reset",             l_ed_reset);
    RBX_REG(L, "add_node",          l_ed_add);
    RBX_REG(L, "connect",           l_ed_connect);
    RBX_REG(L, "validate",          l_ed_validate);
    RBX_REG(L, "render",            l_ed_render);
    RBX_REG(L, "to_composer_json",  l_ed_json);
    RBX_REG(L, "nodes",             l_ed_nodes);

    lua_getglobal(L, "hv1");
    lua_newtable(L);
    RBX_REG(L, "script", l_panel_script);
    lua_setfield(L, -2, "panel");
    lua_pop(L, 1);
    lua_setfield(L, -2, "editor");
    lua_pop(L, 1);
}

// v1.6: documentacao contextual (mesma fonte que o tooltip do painel)
static int l_docs_for_node(lua_State* L) {
    const char* kind = luaL_checkstring(L, 1);
    char line[512];
    lua_pushstring(L, docs_line(kind, line, sizeof(line)));
    lua_pushstring(L, docs_params(kind) ? docs_params(kind) : "");
    lua_pushstring(L, docs_example(kind) ? docs_example(kind) : "");
    lua_pushstring(L, docs_help(kind) ? docs_help(kind) : "");
    return 4;
}
static int l_docs_all(lua_State* L) {
    lua_newtable(L);
    int n = docs_count();
    for (int i = 0; i < n; i++) {
        lua_pushinteger(L, i + 1);
        lua_pushstring(L, docs_kind(i));
        lua_settable(L, -3);
    }
    return 1;
}
static int l_docs_tooltip(lua_State* L) {
    const char* kind = luaL_checkstring(L, 1);
    char buf[512];
    lua_pushstring(L, docs_tooltip(kind, buf, sizeof(buf)));
    return 1;
}

void register_docs(lua_State* L) {
    lua_getglobal(L, "hv1");
    if (!lua_istable(L, -1)) { lua_pop(L, 1); lua_newtable(L); lua_pushvalue(L, -1); lua_setglobal(L, "hv1"); }
    lua_newtable(L);
    RBX_REG(L, "for_node", l_docs_for_node);
    RBX_REG(L, "all",      l_docs_all);
    RBX_REG(L, "tooltip",  l_docs_tooltip);
    lua_setfield(L, -2, "docs");
    lua_pop(L, 1);
}

// v1.6: auto-update exposto na API (mesma engine do `hv_dr --check-update`)
static void push_update(lua_State* L, const UpdateCheck& r, const char* logline) {
    lua_newtable(L);
    lua_pushstring(L, "version");   lua_pushstring(L, r.version);        lua_settable(L, -3);
    lua_pushstring(L, "up_to_date"); lua_pushboolean(L, r.up_to_date);    lua_settable(L, -3);
    lua_pushstring(L, "local_sha"); lua_pushstring(L, r.local_sha);      lua_settable(L, -3);
    lua_pushstring(L, "expected_sha"); lua_pushstring(L, r.expected_sha); lua_settable(L, -3);
    lua_pushstring(L, "local_size"); lua_pushinteger(L, (lua_Integer)r.local_size); lua_settable(L, -3);
    lua_pushstring(L, "total_size"); lua_pushinteger(L, (lua_Integer)r.total_size); lua_settable(L, -3);
    lua_pushstring(L, "delta_bytes"); lua_pushinteger(L, (lua_Integer)r.delta_bytes); lua_settable(L, -3);
    lua_pushstring(L, "chunks_changed"); lua_pushinteger(L, r.chunks_changed); lua_settable(L, -3);
    lua_pushstring(L, "chunks_total");   lua_pushinteger(L, r.chunks_changed + r.chunks_same); lua_settable(L, -3);
    lua_pushstring(L, "written");   lua_pushboolean(L, r.written);        lua_settable(L, -3);
    lua_pushstring(L, "staged_path"); lua_pushstring(L, r.staged_path);   lua_settable(L, -3);
    lua_pushstring(L, "error");     lua_pushstring(L, r.err);             lua_settable(L, -3);
    lua_pushstring(L, "log");       lua_pushstring(L, logline ? logline : ""); lua_settable(L, -3);
}

static int l_upd_check(lua_State* L) {
    const char* origin = luaL_optstring(L, 1, "http://127.0.0.1:8799/");
    int dry = lua_toboolean(L, 2) ? 1 : 0;      // default: SEGURO (check nao escreve nada)
    char self[MAX_PATH] = {0};
    GetModuleFileNameA(NULL, self, MAX_PATH);
    UpdateCheck res;
    char line[512];
    update_check(self, origin, dry, &res, line, sizeof(line));
    push_update(L, res, line);
    lua_pushstring(L, line);
    return 2;
}
static int l_upd_apply(lua_State* L) {
    char self[MAX_PATH] = {0};
    GetModuleFileNameA(NULL, self, MAX_PATH);
    char line[512];
    int rc = update_apply(self, line, sizeof(line));
    lua_pushboolean(L, rc == 0);
    lua_pushstring(L, line);
    return 2;
}
static int l_upd_pending(lua_State* L) {
    char self[MAX_PATH] = {0};
    GetModuleFileNameA(NULL, self, MAX_PATH);
    char staged[600] = {0};
    int p = update_pending(self, staged, sizeof(staged));
    lua_pushboolean(L, p);
    lua_pushstring(L, staged);
    return 2;
}

void register_update(lua_State* L) {
    lua_getglobal(L, "hv1");
    if (!lua_istable(L, -1)) { lua_pop(L, 1); lua_newtable(L); lua_pushvalue(L, -1); lua_setglobal(L, "hv1"); }
    lua_newtable(L);
    RBX_REG(L, "check",   l_upd_check);
    RBX_REG(L, "apply",   l_upd_apply);
    RBX_REG(L, "pending", l_upd_pending);
    lua_setfield(L, -2, "update");
    lua_pop(L, 1);
}

void register_platform(lua_State* L) {
    lua_getglobal(L, "hv1");
    if (!lua_istable(L, -1)) { lua_pop(L, 1); lua_newtable(L); lua_pushvalue(L, -1); lua_setglobal(L, "hv1"); }

    lua_newtable(L);
    RBX_REG(L, "sync",       l_cloud_sync);
    RBX_REG(L, "sync_async", l_cloud_sync_async);
    RBX_REG(L, "status",     l_cloud_status);
    lua_setfield(L, -2, "cloud");

    lua_newtable(L);
    RBX_REG(L, "aggregate", l_an_aggregate);
    RBX_REG(L, "hud",       l_an_hud);
    lua_setfield(L, -2, "analytics");

    lua_pop(L, 1);
}

} // namespace rbx