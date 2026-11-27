// rbx_debugger.cpp — Script Debugger do Wave IDE (v1.1).
//
// Problema: erro de script do usuario chega como "attempt to index nil with 'CFrame'" sem dizer
// QUAL script e QUAL linha do fonte dele; e o erro que nao passa por pcall some no stderr do host.
//
// O que este modulo faz (tudo medido no --selftest / verify-wave.sh):
//   1. INTERCEPTACAO: `pcall` e `xpcall` do ambiente global sao substituidos por closures que chamam
//      a funcao ORIGINAL (guardada como upvalue) e, quando ela devolve false, registram o erro no
//      ring buffer e no log. O valor devolvido a quem chamou e' EXATAMENTE o que o pcall original
//      devolveria (mesma quantidade de resultados, mesmo objeto de erro) — interceptar nao muda
//      semantica de script.
//   2. TRACEBACK: o erro de topo de script (exec_source) passa por um message handler que registra
//      a mensagem + luaL_traceback e devolve o objeto original intacto.
//   3. MAPEAMENTO BYTECODE -> LINHA: o chunk e' compilado com debugLevel=1 (rbx_compiler.cpp), entao
//      o prefixo "<chunk>:<linha>:" da mensagem vem da tabela de linhas do bytecode. A linha e'
//      convertida em TEXTO do fonte pela tabela de chunks registrada aqui (reg_chunk), e o laudo
//      publica `mapped=0/1` — nunca inventa a linha quando a tabela nao tem o chunk.
//      hv1.debugger.maptest() PROVA a origem da linha: compila o mesmo fonte com debugLevel 1 e 0 e
//      mostra que so' o primeiro carrega linha (medido: 0 sem debug info).
#include "rbx_core.h"

#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

#include "lua.h"
#include "lualib.h"

namespace rbx {

// ---------------- tabela de chunks (fonte -> linhas) ----------------
#define DBG_MAX_CHUNKS 32
#define DBG_MAX_SRC    (256 * 1024)

struct ChunkEntry {
    char   name[128];
    char*  src;
    size_t len;
    int    nlines;
    int    used;
};

static ChunkEntry g_chunks[DBG_MAX_CHUNKS];
static int        g_nchunks = 0;

static int count_lines(const char* s, size_t len) {
    if (!s) return 0;
    int n = 1;
    for (size_t i = 0; i < len; i++) if (s[i] == '\n') n++;
    return n;
}

// Registra o fonte de um chunk para mapear linha -> texto. Re-registrar o mesmo nome substitui.
void debugger_register_chunk(const char* chunkname, const char* src, size_t len) {
    if (!chunkname || !src || len == 0 || len > DBG_MAX_SRC) return;
    int slot = -1;
    for (int i = 0; i < g_nchunks; i++) {
        if (!strcmp(g_chunks[i].name, chunkname)) { slot = i; break; }
    }
    if (slot < 0) {
        if (g_nchunks < DBG_MAX_CHUNKS) slot = g_nchunks++;
        else slot = 0;                       // ring: o mais antigo cede o lugar
    }
    ChunkEntry* e = &g_chunks[slot];
    if (e->src) { free(e->src); e->src = NULL; }
    e->src = (char*)malloc(len + 1);
    if (!e->src) { e->len = 0; e->nlines = 0; return; }
    memcpy(e->src, src, len);
    e->src[len] = 0;
    e->len = len;
    e->nlines = count_lines(src, len);
    strncpy_s(e->name, sizeof(e->name), chunkname, _TRUNCATE);
    e->used = 1;
}

// Acha o chunk pelo id que o Luau imprimiu. O engine TRUNCA ids longos (luaO_chunkid), entao a
// comparacao aceita: (a) nome exato; (b) id que e' sufixo do nome registrado; (c) nome que
// COMECA pelo id (id truncado). Se nada casar devolve NULL — e o laudo diz mapped=0.
static ChunkEntry* find_chunk(const char* rawid) {
    if (!rawid || !rawid[0]) return NULL;
    // Luau/Lua normalizam o chunkname: um nome sem '@' ou '=' vira  [string "<nome truncado>"].
    // Sem desembrulhar isso, o mapeamento nunca acha o chunk que o proprio exec_source registrou
    // (medido: mapped=0 com a linha certa antes deste ajuste).
    char id[160];
    strncpy_s(id, sizeof(id), rawid, _TRUNCATE);
    if (!strncmp(id, "[string \"", 9)) {
        char tmp[160];
        strncpy_s(tmp, sizeof(tmp), id + 9, _TRUNCATE);
        size_t n = strlen(tmp);
        if (n > 2 && tmp[n - 1] == ']' && tmp[n - 2] == '"') tmp[n - 2] = 0;
        strncpy_s(id, sizeof(id), tmp, _TRUNCATE);
    } else if (id[0] == '@' || id[0] == '=') {
        memmove(id, id + 1, strlen(id));
    }

    for (int i = 0; i < g_nchunks; i++)
        if (!strcmp(g_chunks[i].name, id)) return &g_chunks[i];
    size_t il = strlen(id);
    if (il >= 4) {
        for (int i = 0; i < g_nchunks; i++) {
            size_t nl = strlen(g_chunks[i].name);
            if (nl > il && !strcmp(g_chunks[i].name + (nl - il), id)) return &g_chunks[i];
        }
    }
    for (int i = 0; i < g_nchunks; i++) {
        if (!strncmp(g_chunks[i].name, id, il)) return &g_chunks[i];
    }
    return NULL;
}

// linha 1-based -> texto (sem \n final, com \r removido). 0 se fora do chunk.
static int chunk_line_text(ChunkEntry* e, int line, char* out, size_t cap) {
    if (!e || !e->src || line < 1 || line > e->nlines) return 0;
    const char* p = e->src;
    int cur = 1;
    while (cur < line && *p) { if (*p == '\n') cur++; p++; }
    if (cur != line) return 0;
    size_t o = 0;
    while (*p && *p != '\n' && o + 1 < cap) {
        if (*p != '\r') out[o++] = *p;
        p++;
    }
    out[o] = 0;
    return 1;
}

// ---------------- ring buffer de erros ----------------
#define DBG_RING 64

struct DbgError {
    int  seq;
    int  line;
    int  mapped;
    char chunk[128];
    char msg[512];
    char srcline[256];
    char trace[1024];
};

static DbgError g_ring[DBG_RING];
static int      g_nring = 0;     // total ja' registrado
static int      g_verbose = 1;

static void one_line(char* s) { for (char* p = s; *p; p++) if (*p == '\n' || *p == '\r') *p = ' '; }

// "chunk:linha: msg" -> chunk / linha / msg.
// Regra de aceitacao: o chunk candidato (prefixo ate' ":<digitos>: ") nao pode conter ':' fora do
// padrao de letra de drive ("C:/", "C:\\"). Medido: sem essa regra, um handler de xpcall que prefixa
// "H:" fazia "H:exec:1: boom" ser lido como chunk="H:exec". Mensagem reescrita por handler de
// usuario nao e' mapeada (line=0, mapped=0) — fail-closed, nunca um chunk inventado.
static int valid_chunk_part(const char* c, size_t n) {
    if (n == 0 || n > 127) return 0;
    for (size_t i = 0; i < n; i++) {
        if (c[i] != ':') continue;
        // "C:/" ou "C:\\" em QUALQUER posicao (o id do chunk vem embrulhado: [string "C:/x.luau"])
        int drive = (i >= 1) && ((c[i - 1] >= 'A' && c[i - 1] <= 'z') || (c[i - 1] >= 'a' && c[i - 1] <= 'z'))
                    && (i + 1 < n) && (c[i + 1] == '/' || c[i + 1] == '\\');
        if (!drive) return 0;
    }
    return 1;
}

static int parse_pos(const char* s, char* chunk, size_t cap, int* line, const char** msgp) {
    *line = 0; chunk[0] = 0; *msgp = s;
    if (!s) return 0;
    for (const char* p = s; *p; p++) {
        if (*p != ':' || p == s) continue;
        const char* q = p + 1;
        if (!isdigit((unsigned char)*q)) continue;
        int v = 0;
        const char* d = q;
        while (isdigit((unsigned char)*d)) { if (v < 100000) v = v * 10 + (*d - '0'); d++; }
        if (!(d[0] == ':' && d[1] == ' ')) continue;
        size_t n = (size_t)(p - s);
        if (!valid_chunk_part(s, n)) continue;
        if (n >= cap) continue;
        memcpy(chunk, s, n);
        chunk[n] = 0;
        *line = v;
        *msgp = d + 2;
        return 1;
    }
    return 0;
}

// Registra um erro (objeto Lua no indice idx) e devolve o ponteiro para a entrada, ou NULL.
static const DbgError* dbg_record(lua_State* L, int idx) {
    char raw[768];
    if (lua_isstring(L, idx)) {
        const char* s = lua_tostring(L, idx);
        strncpy_s(raw, sizeof(raw), s ? s : "?", _TRUNCATE);
    } else {
        _snprintf_s(raw, sizeof(raw), _TRUNCATE, "erro nao-string (tipo %s)", luaL_typename(L, idx));
    }

    DbgError* e = &g_ring[g_nring % DBG_RING];
    g_nring++;
    memset(e, 0, sizeof(*e));
    e->seq = g_nring;

    char chunk[128];
    int line = 0;
    const char* msg = raw;
    parse_pos(raw, chunk, sizeof(chunk), &line, &msg);
    strncpy_s(e->chunk, sizeof(e->chunk), chunk, _TRUNCATE);
    strncpy_s(e->msg, sizeof(e->msg), msg, _TRUNCATE);
    one_line(e->msg);
    e->line = line;

    ChunkEntry* c = find_chunk(chunk);
    e->mapped = chunk_line_text(c, line, e->srcline, sizeof(e->srcline));
    if (e->mapped) one_line(e->srcline);

    // traceback: a mensagem vai na frente, como o luaL_traceback do Lua 5.x
    luaL_traceback(L, L, NULL, 1);
    const char* tb = lua_tostring(L, -1);
    strncpy_s(e->trace, sizeof(e->trace), tb ? tb : "", _TRUNCATE);
    lua_pop(L, 1);
    one_line(e->trace);

    if (g_verbose) {
        // Formato de aceitacao do v1.1: "SCRIPT_ERROR: line N: <mensagem>"
        log("SCRIPT_ERROR: line %d: %s", e->line, e->msg);
        if (e->chunk[0]) log("  chunk=%s mapped=%d", e->chunk, e->mapped);
        if (e->mapped)   log("  fonte: %.110s", e->srcline);
        if (e->trace[0]) log("  trace: %s", e->trace);
    }
    return e;
}

// Message handler do exec_source: registra e devolve o objeto de erro INTACTO (semantica preservada).
int debugger_msgh(lua_State* L) {
    if (lua_gettop(L) >= 1) dbg_record(L, 1);
    lua_settop(L, 1);
    return 1;
}

// ---------------- hooks de pcall / xpcall ----------------
// Contador de profundidade em prof_hook_enter/leave (rbx_profiler.cpp): um pcall DENTRO de outro
// pcall/require contaria o mesmo tempo duas vezes. Medido: sem isto o HV_CPU dava 112% do frame, o
// que e' fisicamente impossivel e denuncia a contagem dupla.
// As closures recebem a funcao original como upvalue 1: chamamos a ORIGINAL, nunca a nossa.
static int dbg_pcall(lua_State* L) {
    int outer = prof_hook_enter();
    unsigned long long t0 = outer ? prof_now() : 0;
    int nargs = lua_gettop(L);
    lua_pushvalue(L, lua_upvalueindex(1));    // original
    lua_insert(L, 1);                         // [orig, f, args...]
    int rc = lua_pcall(L, nargs, LUA_MULTRET, 0);
    if (rc != 0) { lua_error(L); return 0; }  // o proprio pcall original falhou: repassa (noreturn)
    if (lua_gettop(L) >= 2 && !lua_toboolean(L, 1)) {
        char buf[768];
        if (lua_isstring(L, 2)) { strncpy_s(buf, sizeof(buf), lua_tostring(L, 2), _TRUNCATE); }
        else _snprintf_s(buf, sizeof(buf), _TRUNCATE, "erro nao-string (tipo %s)", luaL_typename(L, 2));
        // registra a partir de uma copia (nao toca na pilha de resultados)
        lua_pushstring(L, buf);
        dbg_record(L, -1);
        lua_pop(L, 1);
    }
    prof_hook_leave(outer, PROF_SLOT_PCALL, t0);
    return lua_gettop(L);                     // true, resultados... | false, erro
}

static int dbg_xpcall(lua_State* L) {
    int outer = prof_hook_enter();
    unsigned long long t0 = outer ? prof_now() : 0;
    int nargs = lua_gettop(L);
    lua_pushvalue(L, lua_upvalueindex(1));
    lua_insert(L, 1);
    int rc = lua_pcall(L, nargs, LUA_MULTRET, 0);
    if (rc != 0) { lua_error(L); return 0; }
    if (lua_gettop(L) >= 2 && !lua_toboolean(L, 1)) {
        char buf[768];
        if (lua_isstring(L, 2)) { strncpy_s(buf, sizeof(buf), lua_tostring(L, 2), _TRUNCATE); }
        else _snprintf_s(buf, sizeof(buf), _TRUNCATE, "erro nao-string (tipo %s)", luaL_typename(L, 2));
        lua_pushstring(L, buf);
        dbg_record(L, -1);
        lua_pop(L, 1);
    }
    prof_hook_leave(outer, PROF_SLOT_XPCALL, t0);
    return lua_gettop(L);
}

static void install_hook(lua_State* L, const char* name, lua_CFunction fn) {
    lua_getglobal(L, name);
    if (!lua_isfunction(L, -1)) { lua_pop(L, 1); return; }
    lua_pushcclosurek(L, fn, name, 1, NULL);   // upvalue = original
    lua_setglobal(L, name);
}

// ---------------- API Luau ----------------
static void push_entry(lua_State* L, const DbgError* e) {
    lua_newtable(L);
    lua_pushstring(L, "seq");     lua_pushinteger(L, e->seq);      lua_settable(L, -3);
    lua_pushstring(L, "line");    lua_pushinteger(L, e->line);     lua_settable(L, -3);
    lua_pushstring(L, "mapped");  lua_pushboolean(L, e->mapped);   lua_settable(L, -3);
    lua_pushstring(L, "chunk");   lua_pushstring(L, e->chunk);     lua_settable(L, -3);
    lua_pushstring(L, "message"); lua_pushstring(L, e->msg);       lua_settable(L, -3);
    lua_pushstring(L, "source_line"); lua_pushstring(L, e->srcline); lua_settable(L, -3);
    lua_pushstring(L, "trace");   lua_pushstring(L, e->trace);     lua_settable(L, -3);
    char full[900];
    _snprintf_s(full, sizeof(full), _TRUNCATE, "SCRIPT_ERROR: line %d: %s", e->line, e->msg);
    lua_pushstring(L, "text"); lua_pushstring(L, full); lua_settable(L, -3);
}

static int l_dbg_errors(lua_State* L) {
    int n = g_nring < DBG_RING ? g_nring : DBG_RING;
    lua_newtable(L);
    for (int i = 0; i < n; i++) {
        int slot = (g_nring - n + i) % DBG_RING;
        if (slot < 0) slot += DBG_RING;
        lua_pushinteger(L, i + 1);
        push_entry(L, &g_ring[slot]);
        lua_settable(L, -3);
    }
    return 1;
}

static int l_dbg_last(lua_State* L) {
    if (g_nring == 0) { lua_pushnil(L); return 1; }
    int slot = (g_nring - 1) % DBG_RING;
    push_entry(L, &g_ring[slot]);
    return 1;
}

static int l_dbg_count(lua_State* L) { lua_pushinteger(L, g_nring); return 1; }
static int l_dbg_clear(lua_State* L) { g_nring = 0; memset(g_ring, 0, sizeof(g_ring)); lua_pushinteger(L, 0); return 1; }

static int l_dbg_verbose(lua_State* L) {
    int prev = g_verbose;
    if (lua_gettop(L) >= 1 && !lua_isnil(L, 1)) g_verbose = lua_toboolean(L, 1) ? 1 : 0;
    lua_pushboolean(L, prev);
    return 1;
}

static int l_dbg_chunk(lua_State* L) {
    const char* name = luaL_checkstring(L, 1);
    size_t len = 0;
    const char* src = luaL_checklstring(L, 2, &len);
    debugger_register_chunk(name, src, len);
    ChunkEntry* e = find_chunk(name);
    lua_pushinteger(L, e ? e->nlines : 0);
    return 1;
}

static int l_dbg_source_line(lua_State* L) {
    const char* name = luaL_checkstring(L, 1);
    int line = (int)luaL_checkinteger(L, 2);
    char out[256];
    if (!chunk_line_text(find_chunk(name), line, out, sizeof(out))) { lua_pushnil(L); return 1; }
    lua_pushstring(L, out);
    return 1;
}

// maptest(src): prova que a linha vem da tabela de debug do BYTECODE.
// Compila o mesmo fonte com debugLevel 1 (producao) e 0 (sem debug info) e executa os dois.
static int l_dbg_maptest(lua_State* L) {
    size_t len = 0;
    const char* src = luaL_checklstring(L, 1, &len);
    const char* cname = luaL_optstring(L, 2, "maptest");

    int line_with = 0, line_without = 0;
    char msg_with[512] = {0}, msg_without[512] = {0};

    for (int level = 1; level >= 0; level--) {
        char* blob = NULL;
        size_t blen = 0;
        if (compile_source_level(src, len, level, &blob, &blen) != 0 || !blob) continue;
        int st = lua_gettop(L);
        int r = luau_load(L, cname, blob, blen, 0);
        free(blob);
        if (r != 0) { lua_settop(L, st); continue; }
        r = lua_pcall(L, 0, 0, 0);
        char chunk[128]; int line = 0; const char* m = "";
        if (r != 0) {
            const char* err = lua_tostring(L, -1);
            parse_pos(err, chunk, sizeof(chunk), &line, &m);
            if (level == 1) { line_with = line; strncpy_s(msg_with, sizeof(msg_with), m, _TRUNCATE); }
            else            { line_without = line; strncpy_s(msg_without, sizeof(msg_without), m, _TRUNCATE); }
            lua_pop(L, 1);
        }
        lua_settop(L, st);
    }

    lua_newtable(L);
    lua_pushstring(L, "with_debug");    lua_pushinteger(L, line_with);    lua_settable(L, -3);
    lua_pushstring(L, "without_debug"); lua_pushinteger(L, line_without); lua_settable(L, -3);
    lua_pushstring(L, "msg_with");      lua_pushstring(L, msg_with);      lua_settable(L, -3);
    lua_pushstring(L, "msg_without");   lua_pushstring(L, msg_without);   lua_settable(L, -3);
    return 1;
}

// trace(src [,chunkname]): compila e executa sob o message handler do debugger. Devolve
// ok, resultados... | ok=false, erro. E' o que o Ace usa para exercitar o debugger num fonte
// cujas linhas sao conhecidas (e nao "a linha do proprio Ace", que muda a cada edicao).
static int l_dbg_trace(lua_State* L) {
    size_t len = 0;
    const char* src = luaL_checklstring(L, 1, &len);
    const char* cname = luaL_optstring(L, 2, "=trace");
    int nargs = lua_gettop(L);

    debugger_register_chunk(cname, src, len);

    char* blob = NULL;
    size_t blen = 0;
    int c = compile_source_level(src, len, 1, &blob, &blen);
    if (c != 0 || !blob) {
        lua_settop(L, nargs);
        lua_pushboolean(L, 0);
        lua_pushstring(L, "falha ao compilar (Luau::compile)");
        return 2;
    }
    int lr = luau_load(L, cname, blob, blen, 0);
    free(blob);
    if (lr != 0) {
        const char* e = lua_tostring(L, -1);
        lua_settop(L, nargs);
        lua_pushboolean(L, 0);
        lua_pushstring(L, e ? e : "?");
        return 2;
    }
    lua_pushcclosurek(L, debugger_msgh, "dbg_msgh", 0, NULL);
    lua_insert(L, nargs + 1);                       // [args..., msgh, fn]
    int pr = lua_pcall(L, 0, LUA_MULTRET, nargs + 1);
    lua_remove(L, nargs + 1);                       // [args..., resultados]
    if (pr != 0) {
        const char* e = lua_tostring(L, -1);
        lua_settop(L, nargs);
        lua_pushboolean(L, 0);
        lua_pushstring(L, e ? e : "?");
        return 2;
    }
    lua_pushboolean(L, 1);
    lua_insert(L, nargs + 1);                       // [args..., true, resultados...]
    int nres = lua_gettop(L) - nargs;
    return nres > 0 ? nres : 1;
}

void register_debugger(lua_State* L) {
    install_hook(L, "pcall", dbg_pcall);
    install_hook(L, "xpcall", dbg_xpcall);

    // hv1.debugger
    lua_getglobal(L, "hv1");
    if (!lua_istable(L, -1)) { lua_pop(L, 1); lua_newtable(L); lua_pushvalue(L, -1); lua_setglobal(L, "hv1"); }
    lua_newtable(L);
    RBX_REG(L, "errors",      l_dbg_errors);
    RBX_REG(L, "last",        l_dbg_last);
    RBX_REG(L, "count",       l_dbg_count);
    RBX_REG(L, "clear",       l_dbg_clear);
    RBX_REG(L, "verbose",     l_dbg_verbose);
    RBX_REG(L, "chunk",       l_dbg_chunk);
    RBX_REG(L, "source_line", l_dbg_source_line);
    RBX_REG(L, "maptest",     l_dbg_maptest);
    RBX_REG(L, "trace",       l_dbg_trace);
    lua_setfield(L, -2, "debugger");
    lua_pop(L, 1);
}

} // namespace rbx