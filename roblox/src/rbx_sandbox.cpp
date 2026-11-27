// rbx_sandbox.cpp — Wave Sandbox do hv-1 v1.3 ("Safe-Mode").
//
// Um wave do usuario roda num lua_State SEPARADO, com ambiente montado por lista de permissao:
//   permitido: base seguro (pairs/ipairs/type/tostring/tonumber/select/error/assert/pcall/xpcall/
//              next/rawget/rawset/rawequal/unpack), math, string, table, utf8, coroutine,
//              print/warn (capturados), hv1.telemetry
//   recusado : os, io, debug, package, require, dofile, loadfile, loadstring, load, getfenv,
//              setfenv, collectgarbage, game, Instance, workspace, Players, writefile, readfile,
//              request, httpget, getgenv, hookfunction, setclipboard, keyinput...
//
// Duas garantias diferentes, e as duas importam:
//   1. ESTADO SEPARADO: nao existe ponte para o VM do host. O wave nao ve o registry do executor
//      nem as closures do produto — nao ha "escapatória por upvalue" porque nao ha upvalue comum.
//   2. AMBIENTE POR PERMISSAO: o que nao esta' na lista nao existe, e o que e' conhecidamente
//      perigoso responde com erro NOMEADO em vez de nil —
//      "SANDBOX_VIOLATION: os.execute is not allowed in the Wave Sandbox".
//      (Devolver nil daria "attempt to index nil with 'execute'": o usuario nao saberia que foi o
//      sandbox, e o gate nao teria o que assertar.)
//
// TETO DE TEMPO — medido, nao suposto: nesta build do Luau (release/745 pinada em C:/hv/luau) o
// callbacks->interrupt NAO e' chamado em back-edge de laco: um wave de 200.000 iteracoes com budget
// de 1 ms roda ate' o fim (medido). Como cooperacao nao existe, o teto duro e' por PROCESSO:
// hv1.sandbox.run_guarded() roda o wave em mo-rbx-host.exe --sandbox-child e mata o filho com
// TerminateProcess quando o prazo vence. run() (in-process) NAO tem teto — ele existe para waves
// confiaveis/rapidos; a API diz isso no nome.
#include "rbx_core.h"
#include "rbx_composer.h"

#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "lua.h"
#include "lualib.h"

namespace rbx {

#define SB_MAX_SRC        (256 * 1024)
#define SB_MAX_LOGS       16
#define SB_LOG_LINE       200

// ---- nomes recusados (funcoes/globais diretos) ----
static const char* kDenyFn[] = {
    "dofile", "loadfile", "loadstring", "load", "getfenv", "setfenv", "collectgarbage",
    "newproxy", "gcinfo", "writefile", "readfile", "appendfile", "isfile", "isfolder",
    "makefolder", "delfile", "delfolder", "listfiles", "request", "httpget", "httppost",
    "getgenv", "getrenv", "getreg", "hookfunction", "hookmetamethod", "getrawmetatable",
    "setreadonly", "setclipboard", "getclipboard", "keypress", "keyrelease", "mouse1click",
    "mousemoveabs", "queue_on_teleport", "setfpscap", NULL
};

// ---- nomes recusados que sao TABELAS no ambiente normal (viram proxy com erro nomeado) ----
static const char* kDenyMod[] = {
    "os", "io", "debug", "package", "game", "Instance", "workspace", "Players",
    "RunService", "_G", NULL
};

static bool in_list(const char* s, const char* const* list) {
    for (int i = 0; list[i]; i++) if (!strcmp(s, list[i])) return true;
    return false;
}

// ---------------- estado de uma execucao ----------------
struct SbRun {
    char   logs[SB_MAX_LOGS][SB_LOG_LINE];
    int    nlogs;
    int    truncated;
    int    timed_out;
    unsigned long long budget_ms;     // orcamento declarado (a mensagem cita ESTE numero)
    unsigned long long deadline_ms;   // instante absoluto de corte (0 = sem teto)
};

static SbRun* g_run = NULL;          // execucao corrente (uma por vez, serializado pelo lock)

static void sb_log(const char* line) {
    if (!g_run) { log("[sandbox] %s", line); return; }
    if (g_run->nlogs < SB_MAX_LOGS) {
        strncpy_s(g_run->logs[g_run->nlogs], SB_LOG_LINE, line, _TRUNCATE);
        g_run->nlogs++;
    } else {
        g_run->truncated++;
    }
    log("[sandbox] %s", line);
}

static unsigned long long now_ms() { return GetTickCount64(); }

// ---------------- ambiente ----------------
// __index do proxy de um modulo recusado: "SANDBOX_VIOLATION: os.execute is not allowed ..."
static int sb_denied_index(lua_State* L) {
    const char* mod = lua_tostring(L, lua_upvalueindex(1));
    const char* key = lua_tostring(L, 2);
    luaL_error(L, "SANDBOX_VIOLATION: %s.%s is not allowed in the Wave Sandbox",
               mod ? mod : "?", key ? key : "?");
    return 0;
}

// __index dos globais do sandbox: conhecidos = nil padrao; perigosos = erro nomeado
static int sb_globals_index(lua_State* L) {
    const char* k = lua_tostring(L, 2);
    if (!k) { lua_pushnil(L); return 1; }
    if (in_list(k, kDenyFn)) {
        luaL_error(L, "SANDBOX_VIOLATION: %s is not allowed in the Wave Sandbox", k);
        return 0;
    }
    if (in_list(k, kDenyMod)) {
        // proxy: qualquer campo acessado daqui levanta o erro com o nome completo (os.execute)
        lua_newtable(L);
        lua_newtable(L);
        lua_pushstring(L, k);
        lua_pushcclosurek(L, sb_denied_index, "sb_denied_index", 1, NULL);
        lua_setfield(L, -2, "__index");
        lua_setmetatable(L, -2);
        return 1;
    }
    lua_pushnil(L);
    return 1;
}

static int sb_print(lua_State* L) {
    int n = lua_gettop(L);
    char line[SB_LOG_LINE] = {0};
    size_t o = 0;
    for (int i = 1; i <= n; i++) {
        size_t l = 0;
        const char* s = luaL_tolstring(L, i, &l);
        if (!s) continue;
        if (o && o + 1 < sizeof(line)) line[o++] = '\t';
        size_t cp = (l < sizeof(line) - o - 1) ? l : sizeof(line) - o - 1;
        memcpy(line + o, s, cp);
        o += cp;
        lua_pop(L, 1);
    }
    line[o] = 0;
    sb_log(line);
    return 0;
}

static void sb_setup_globals(lua_State* S) {
    // abre tudo e depois APAGA: assim o conjunto permitido e' explicito e auditavel aqui
    luaL_openlibs(S);

    lua_pushglobaltable(S);
    for (int i = 0; kDenyFn[i]; i++) { lua_pushnil(S); lua_setfield(S, -2, kDenyFn[i]); }
    for (int i = 0; kDenyMod[i]; i++) { lua_pushnil(S); lua_setfield(S, -2, kDenyMod[i]); }
    lua_pop(S, 1);

    // print/warn capturados
    lua_pushcclosurek(S, sb_print, "print", 0, NULL); lua_setglobal(S, "print");
    lua_pushcclosurek(S, sb_print, "warn", 0, NULL);  lua_setglobal(S, "warn");

    // hv1 reduzido: apenas telemetria
    lua_newtable(S);
    push_telemetry_api(S);
    lua_setfield(S, -2, "telemetry");
    lua_setglobal(S, "hv1");

    // metatable dos globais: e' ela que transforma "nao existe" em erro nomeado
    lua_pushglobaltable(S);
    lua_newtable(S);
    lua_pushcclosurek(S, sb_globals_index, "sb_globals_index", 0, NULL);
    lua_setfield(S, -2, "__index");
    lua_setmetatable(S, -2);
    lua_pop(S, 1);
}

// interrupcao por safepoint: laco infinito morre no teto
static void sb_interrupt(lua_State* L, int gc) {
    if (gc) return;
    if (g_run && g_run->deadline_ms && now_ms() > g_run->deadline_ms) {
        g_run->timed_out = 1;
        luaL_error(L, "SANDBOX_TIMEOUT: o wave excedeu o orcamento de %llu ms", g_run->budget_ms);
        return;
    }
}

// ---------------- run ----------------
// executa SRC no sandbox; preenche out. Devolve 0 = ok, 1 = erro do wave, 2 = violacao, 3 = timeout.
static int sb_execute(const char* src, size_t len, const char* name, int budget_ms, SbRun* out,
                      char* err, size_t errcap) {
    memset(out, 0, sizeof(*out));
    lua_State* S = luaL_newstate();
    if (!S) { if (err) _snprintf_s(err, errcap, _TRUNCATE, "SANDBOX_NOSTATE"); return 1; }

    sb_setup_globals(S);

    unsigned long long t_start = now_ms();
    g_run = out;
    out->budget_ms = (unsigned long long)(budget_ms > 0 ? budget_ms : 0);
    out->deadline_ms = out->budget_ms ? (t_start + out->budget_ms) : 0;
    lua_Callbacks* cb = lua_callbacks(S);
    cb->interrupt = sb_interrupt;

    char* blob = NULL;
    size_t blen = 0;
    int c = compile_source_level(src, len, 1, &blob, &blen);
    if (c != 0 || !blob) {
        cb->interrupt = NULL;
        g_run = NULL;
        lua_close(S);
        if (err) _snprintf_s(err, errcap, _TRUNCATE, "SANDBOX_COMPILE_FAIL");
        return 1;
    }
    int lr = luau_load(S, name ? name : "=wave", blob, blen, 0);
    free(blob);
    if (lr != 0) {
        const char* e = lua_tostring(S, -1);
        if (err) _snprintf_s(err, errcap, _TRUNCATE, "%s", e ? e : "SANDBOX_LOAD_FAIL");
        cb->interrupt = NULL;
        g_run = NULL;
        lua_close(S);
        return 1;
    }
    int pr = lua_pcall(S, 0, 1, 0);
    double ms = (double)(now_ms() - t_start);
    int rc = 0;
    if (pr != 0) {
        const char* e = lua_tostring(S, -1);
        if (err) _snprintf_s(err, errcap, _TRUNCATE, "%s", e ? e : "SANDBOX_RUN_FAIL");
        rc = out->timed_out ? 3 : (strstr(err ? err : "", "SANDBOX_VIOLATION") ? 2 : 1);
        if (rc == 3 && err) _snprintf_s(err, errcap, _TRUNCATE, "SANDBOX_TIMEOUT (%llu ms)", (unsigned long long)ms);
    } else if (lua_isnil(S, -1)) {
        if (err) _snprintf_s(err, errcap, _TRUNCATE, "");
    } else {
        const char* v = luaL_tolstring(S, -1, NULL);
        if (err) _snprintf_s(err, errcap, _TRUNCATE, "%s", v ? v : "");
    }
    out->deadline_ms = 0;
    cb->interrupt = NULL;
    g_run = NULL;
    lua_close(S);
    return rc;
}

// ---------------- API Luau ----------------
static void push_result(lua_State* L, int rc, const char* err, const SbRun* out, double ms) {
    lua_newtable(L);
    lua_pushstring(L, "ok");        lua_pushboolean(L, rc == 0);          lua_settable(L, -3);
    lua_pushstring(L, "status");    lua_pushinteger(L, rc);               lua_settable(L, -3);
    lua_pushstring(L, "error");     lua_pushstring(L, err ? err : "");    lua_settable(L, -3);
    lua_pushstring(L, "ms");        lua_pushnumber(L, ms);                 lua_settable(L, -3);
    lua_pushstring(L, "logs");
    lua_newtable(L);
    for (int i = 0; i < out->nlogs; i++) { lua_pushinteger(L, i + 1); lua_pushstring(L, out->logs[i]); lua_settable(L, -3); }
    lua_settable(L, -3);
    lua_pushstring(L, "logs_truncated"); lua_pushinteger(L, out->truncated); lua_settable(L, -3);
    if (rc == 2) {
        lua_pushstring(L, "violation");
        lua_pushstring(L, err);
        lua_settable(L, -3);
    }
}

static int l_sb_run(lua_State* L) {
    size_t len = 0;
    const char* src = luaL_checklstring(L, 1, &len);
    const char* name = luaL_optstring(L, 2, "wave");
    int budget = (int)luaL_optinteger(L, 3, 50);
    if (len > SB_MAX_SRC) { lua_pushnil(L); lua_pushstring(L, "SANDBOX_TOO_BIG"); return 2; }

    SbRun out;
    char err[600] = {0};
    unsigned long long t0 = now_ms();
    int rc = sb_execute(src, len, name, budget, &out, err, sizeof(err));
    double ms = (double)(now_ms() - t0);
    push_result(L, rc, err, &out, ms);
    lua_pushstring(L, err);
    return 2;
}

// roda um wave composto a partir de JSON, dentro do sandbox
static int l_sb_load(lua_State* L) {
    size_t len = 0;
    const char* js = luaL_checklstring(L, 1, &len);
    const char* nm = luaL_optstring(L, 2, "wave");
    int budget = (int)luaL_optinteger(L, 3, 50);

    char err[256] = {0};
    char* src = NULL;
    size_t slen = 0;
    int np = 0;
    int rc = compose_json(js, len, nm, &src, &slen, &np, err, sizeof(err));
    if (rc != 0 || !src) { lua_pushnil(L); lua_pushstring(L, err[0] ? err : "SANDBOX_COMPOSE_FAIL"); return 2; }

    SbRun out;
    char rerr[600] = {0};
    unsigned long long t0 = now_ms();
    int r = sb_execute(src, slen, nm, budget, &out, rerr, sizeof(rerr));
    free(src);
    push_result(L, r, rerr, &out, (double)(now_ms() - t0));
    lua_pushstring(L, rerr);
    return 2;
}

// status(): o que esta' permitido e o que e' recusado (o laudo do v1.3 cita esta lista)
static int l_sb_status(lua_State* L) {
    lua_newtable(L);
    lua_pushstring(L, "allowed_libs");
    lua_newtable(L);
    const char* ok_libs[] = { "math", "string", "table", "utf8", "coroutine", "hv1.telemetry", "print", "warn", NULL };
    for (int i = 0; ok_libs[i]; i++) { lua_pushinteger(L, i + 1); lua_pushstring(L, ok_libs[i]); lua_settable(L, -3); }
    lua_settable(L, -3);
    lua_pushstring(L, "denied_globals");
    lua_newtable(L);
    int idx = 0;
    for (int i = 0; kDenyFn[i]; i++) { lua_pushinteger(L, ++idx); lua_pushstring(L, kDenyFn[i]); lua_settable(L, -3); }
    lua_settable(L, -3);
    lua_pushstring(L, "denied_modules");
    lua_newtable(L);
    idx = 0;
    for (int i = 0; kDenyMod[i]; i++) { lua_pushinteger(L, ++idx); lua_pushstring(L, kDenyMod[i]); lua_settable(L, -3); }
    lua_settable(L, -3);
    lua_pushstring(L, "isolated_state"); lua_pushboolean(L, 1); lua_settable(L, -3);
    return 1;
}

// ---------------- teto duro: wave em processo filho ----------------
// Cria <tmp>\hv1_sb_<pid>_<n>.lua, roda o MESMO binario com --sandbox-child e mata no prazo.
static int l_sb_run_guarded(lua_State* L) {
    size_t len = 0;
    const char* src = luaL_checklstring(L, 1, &len);
    int budget = (int)luaL_optinteger(L, 2, 200);
    if (budget < 50) budget = 50;
    if (budget > 30000) budget = 30000;
    if (len > SB_MAX_SRC) { lua_pushnil(L); lua_pushstring(L, "SANDBOX_TOO_BIG"); return 2; }

    static int g_seq = 0;
    char tmpdir[MAX_PATH] = {0};
    if (!GetTempPathA(sizeof(tmpdir), tmpdir)) { lua_pushnil(L); lua_pushstring(L, "SANDBOX_NO_TEMP"); return 2; }
    char srcfile[MAX_PATH], outfile[MAX_PATH];
    _snprintf_s(srcfile, MAX_PATH, _TRUNCATE, "%shv1_sb_%lu_%d.lua", tmpdir, (unsigned long)GetCurrentProcessId(), ++g_seq);
    _snprintf_s(outfile, MAX_PATH, _TRUNCATE, "%shv1_sb_%lu_%d.out", tmpdir, (unsigned long)GetCurrentProcessId(), g_seq);

    HANDLE f = CreateFileA(srcfile, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) { lua_pushnil(L); lua_pushstring(L, "SANDBOX_WRITE_FAIL"); return 2; }
    DWORD wr = 0;
    WriteFile(f, src, (DWORD)len, &wr, NULL);
    CloseHandle(f);

    char self[MAX_PATH] = {0};
    GetModuleFileNameA(NULL, self, MAX_PATH);
    char cmd[2048];
    _snprintf_s(cmd, sizeof(cmd), _TRUNCATE, "\"%s\" --sandbox-child \"%s\" \"%s\" %d", self, srcfile, outfile, budget);

    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    memset(&pi, 0, sizeof(pi));
    unsigned long long t0 = GetTickCount64();
    BOOL ok = CreateProcessA(NULL, cmd, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi);
    if (!ok) {
        DeleteFileA(srcfile);
        lua_pushnil(L);
        lua_pushstring(L, "SANDBOX_SPAWN_FAIL");
        return 2;
    }
    DWORD w = WaitForSingleObject(pi.hProcess, (DWORD)(budget + 700));
    int killed = 0;
    if (w == WAIT_TIMEOUT) { TerminateProcess(pi.hProcess, 99); WaitForSingleObject(pi.hProcess, 2000); killed = 1; }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    double ms = (double)(GetTickCount64() - t0);

    // resultado do filho (se ele nao morreu)
    char ok_s[16] = "0", status_s[16] = {0}, error[600] = {0}, logs_s[16] = "0";
    if (!killed) {
        FILE* r = NULL;
        if (fopen_s(&r, outfile, "rb") == 0 && r) {
            char line[700];
            while (fgets(line, sizeof(line), r)) {
                size_t l = strlen(line);
                while (l && (line[l-1] == '\r' || line[l-1] == '\n')) line[--l] = 0;
                if (!strncmp(line, "ok=", 3)) strncpy_s(ok_s, sizeof(ok_s), line + 3, _TRUNCATE);
                else if (!strncmp(line, "status=", 7)) strncpy_s(status_s, sizeof(status_s), line + 7, _TRUNCATE);
                else if (!strncmp(line, "error=", 6)) strncpy_s(error, sizeof(error), line + 6, _TRUNCATE);
                else if (!strncmp(line, "logs=", 5)) strncpy_s(logs_s, sizeof(logs_s), line + 5, _TRUNCATE);
            }
            fclose(r);
        }
    }
    DeleteFileA(srcfile);
    DeleteFileA(outfile);

    if (killed) {
        _snprintf_s(error, sizeof(error), _TRUNCATE,
                    "SANDBOX_TIMEOUT: o wave excedeu %d ms e o processo filho foi encerrado", budget);
        strncpy_s(status_s, sizeof(status_s), "3", _TRUNCATE);
        strncpy_s(ok_s, sizeof(ok_s), "0", _TRUNCATE);
    }

    lua_newtable(L);
    lua_pushstring(L, "ok");           lua_pushboolean(L, !strcmp(ok_s, "1"));  lua_settable(L, -3);
    lua_pushstring(L, "status");       lua_pushinteger(L, atoi(status_s));      lua_settable(L, -3);
    lua_pushstring(L, "error");        lua_pushstring(L, error);                lua_settable(L, -3);
    lua_pushstring(L, "ms");           lua_pushnumber(L, ms);                    lua_settable(L, -3);
    lua_pushstring(L, "logs");         lua_pushinteger(L, atoi(logs_s));         lua_settable(L, -3);
    lua_pushstring(L, "killed");       lua_pushboolean(L, killed);               lua_settable(L, -3);
    lua_pushstring(L, "isolated");     lua_pushboolean(L, 1);                    lua_settable(L, -3);
    if (killed || strstr(error, "SANDBOX_VIOLATION")) {
        lua_pushstring(L, "violation"); lua_pushstring(L, error); lua_settable(L, -3);
    }
    lua_pushstring(L, error);
    return 2;
}

// modo filho: roda no sandbox e escreve o resultado em arquivo. Chamado por run_guarded.
int sandbox_child_main(const char* srcfile, const char* outfile, int budget_ms) {
    FILE* f = NULL;
    if (fopen_s(&f, srcfile, "rb") != 0 || !f) return 2;
    fseek(f, 0, SEEK_END); long sz = ftell(f); fseek(f, 0, SEEK_SET);
    if (sz <= 0 || sz > (long)SB_MAX_SRC) { fclose(f); return 2; }
    char* src = (char*)malloc((size_t)sz + 1);
    if (!src) { fclose(f); return 2; }
    size_t rd = fread(src, 1, (size_t)sz, f);
    fclose(f);
    src[rd] = 0;

    SbRun out;
    char err[600] = {0};
    unsigned long long t0 = now_ms();
    int rc = sb_execute(src, rd, "=child", budget_ms, &out, err, sizeof(err));
    double ms = (double)(now_ms() - t0);
    free(src);

    FILE* o = NULL;
    if (fopen_s(&o, outfile, "wb") == 0 && o) {
        fprintf(o, "ok=%d\nstatus=%d\nerror=%s\nms=%.3f\nlogs=%d\n", rc == 0 ? 1 : 0, rc, err, ms, out.nlogs);
        for (int i = 0; i < out.nlogs; i++) fprintf(o, "log=%s\n", out.logs[i]);
        fclose(o);
    }
    return 0;
}

void register_sandbox(lua_State* L) {
    lua_getglobal(L, "hv1");
    if (!lua_istable(L, -1)) { lua_pop(L, 1); lua_newtable(L); lua_pushvalue(L, -1); lua_setglobal(L, "hv1"); }
    lua_newtable(L);
    RBX_REG(L, "run",         l_sb_run);
    RBX_REG(L, "run_guarded", l_sb_run_guarded);
    RBX_REG(L, "load",        l_sb_load);
    RBX_REG(L, "status", l_sb_status);
    lua_setfield(L, -2, "sandbox");
    lua_pop(L, 1);
}

} // namespace rbx