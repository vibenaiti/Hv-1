// ui_pipe.inc — canal de controle da UI (named pipe \\.\pipe\hv2-ctl).
// Incluido por mo-rbx-ui.cpp: da' ao MCP/agente controle total do executor em execucao.
//
// Protocolo: uma linha JSON por requisicao, uma linha JSON por resposta.
//   {"cmd":"status"}
//   {"cmd":"log","n":80}
//   {"cmd":"exec","code":"print(1)"}
//   {"cmd":"execfile","path":"C:/hv/rbx-scripts/x.lua"}
//   {"cmd":"execurl","url":"https://..."}
//   {"cmd":"ws","value":40}    {"cmd":"jp","value":50}   {"cmd":"lock","on":true}
//   {"cmd":"overlay","on":true} {"cmd":"panel","on":true}
//   {"cmd":"modules"}          {"cmd":"hotkey","vk":0x2D}
//   {"cmd":"quit"}

#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#define RBX_PIPE_NAME "\\\\.\\pipe\\hv2-ctl"
#define RBX_CTL_MAX   (1 << 16)

// ---------- mini JSON: leitura de campos e escape ----------
static int jstr(const char* js, const char* key, char* out, int outsz) {
    if (!js || !key || !out) return 0;
    char pat[96];
    _snprintf_s(pat, sizeof(pat), _TRUNCATE, "\"%s\"", key);
    const char* p = strstr(js, pat);
    if (!p) return 0;
    p = strchr(p + strlen(pat), ':');
    if (!p) return 0;
    while (*p && (*p == ':' || *p == ' ' || *p == '\t')) p++;
    if (*p != '"') return 0;
    p++;
    int o = 0;
    while (*p && *p != '"' && o < outsz - 1) {
        if (*p == '\\' && p[1]) {
            p++;
            switch (*p) {
                case 'n': out[o++] = '\n'; break;
                case 'r': out[o++] = '\r'; break;
                case 't': out[o++] = '\t'; break;
                case '\\': out[o++] = '\\'; break;
                case '"': out[o++] = '"'; break;
                case '/': out[o++] = '/'; break;
                case 'u': out[o++] = '?'; p += 4; break;   // nao usamos unicode no protocolo
                default: out[o++] = *p; break;
            }
            p++;
        } else out[o++] = *p++;
    }
    out[o] = 0;
    return 1;
}

static double jnum(const char* js, const char* key, double def) {
    if (!js || !key) return def;
    char pat[96];
    _snprintf_s(pat, sizeof(pat), _TRUNCATE, "\"%s\"", key);
    const char* p = strstr(js, pat);
    if (!p) return def;
    p = strchr(p + strlen(pat), ':');
    if (!p) return def;
    return atof(p + 1);
}

static int jbool(const char* js, const char* key, int def) {
    if (!js || !key) return def;
    char pat[96];
    _snprintf_s(pat, sizeof(pat), _TRUNCATE, "\"%s\"", key);
    const char* p = strstr(js, pat);
    if (!p) return def;
    p = strchr(p + strlen(pat), ':');
    if (!p) return def;
    while (*p && (*p == ':' || *p == ' ')) p++;
    if (!_strnicmp(p, "true", 4)) return 1;
    if (!_strnicmp(p, "false", 5)) return 0;
    return def;
}

// texto -> string JSON escapada (uma linha)
static void jesc(const char* in, char* out, int outsz) {
    int o = 0;
    if (!in) in = "";
    for (const char* p = in; *p && o < outsz - 8; p++) {
        unsigned char c = (unsigned char)*p;
        if (c == '"' || c == '\\') { out[o++] = '\\'; out[o++] = (char)c; }
        else if (c == '\n') { out[o++] = '\\'; out[o++] = 'n'; }
        else if (c == '\r') { out[o++] = '\\'; out[o++] = 'r'; }
        else if (c == '\t') { out[o++] = '\\'; out[o++] = 't'; }
        else if (c < 32)    { out[o++] = ' '; }
        else out[o++] = (char)c;
    }
    out[o] = 0;
}

// enfileira codigo para o worker de execucao (mesmo caminho do botao EXECUTE)
// caminho do script enfileirado por execfile (vazio p/ exec/execurl): o bundle tem de
// rodar na PASTA DO SCRIPT, senao require("./x") nao resolve (bug medido 2026-11-15)

static int ui_queue_exec(const char* code, const char* why) {
    if (!code || !*code) return 0;
    size_t n = strlen(code);
    char* copy = (char*)malloc(n + 1);
    if (!copy) return 0;
    memcpy(copy, code, n + 1);
    if (g_execCode) free((void*)g_execCode);      // descarta pendencia antiga
    g_execCode = copy;
    g_execReq = 1;
    char msg[160];
    _snprintf_s(msg, sizeof(msg), _TRUNCATE, "[mcp] exec enfileirado (%s, %u bytes)", why ? why : "code", (unsigned)n);
    logline(msg);
    g_logdirty = 1;
    return 1;
}

// contagem de jogadores pelo servico Players (para o status do pipe)
static int ui_count_players(void) {
    uint64_t dm = datamodel();
    uint64_t pl = is_ptr(dm) ? find_child(dm, "Players") : 0;
    if (!is_ptr(pl)) return 0;
    uint64_t arr = r64(pl + OFF_INST_CHILDREN);
    if (!is_ptr(arr)) return 0;
    uint64_t s = r64(arr), e = r64(arr + OFF_INST_CHILD_END);
    if (!is_ptr(s) || !is_ptr(e) || e <= s) return 0;
    uint64_t n = (e - s) / 8;
    return (int)(n > 800 ? 800 : n);
}

// resposta de um comando do pipe
static void ctl_dispatch(const char* req, char* resp, int respsz) {
    char cmd[32] = {0};
    jstr(req, "cmd", cmd, sizeof(cmd));

    if (!strcmp(cmd, "status")) {
        uint64_t dm = datamodel();
        char job[96] = {0};
        if (is_ptr(dm)) rstr(dm + OFF_DM_JOBID, job, sizeof(job));
        _snprintf_s(resp, respsz, _TRUNCATE,
            "{\"ok\":true,\"executor\":\"" RBX_EXECUTOR "\",\"version\":\"" RBX_VERSION "\","
            "\"pid\":%u,\"base\":\"0x%llX\",\"attached\":%s,\"panel_open\":%d,\"overlay\":%d,"
            "\"ws_target\":%.1f,\"ws_lock\":%d,\"place_id\":%llu,\"job_id\":\"%s\",\"players\":%d}",
            g_pid, (unsigned long long)g_base, g_base ? "true" : "false", g_panelOpen, g_espEnabled,
            g_wsTarget, g_lockOn,
            is_ptr(dm) ? (unsigned long long)r64(dm + OFF_DM_PLACEID) : 0ULL, job, ui_count_players());
        return;
    }
    if (!strcmp(cmd, "log")) {
        int n = (int)jnum(req, "n", 80);
        if (n < 1) n = 1; if (n > 400) n = 400;
        // ultimas n linhas do buffer de log
        size_t len = strlen(g_logbuf);
        char* start = g_logbuf;
        int lines = 0;
        for (char* p = g_logbuf + len; p > g_logbuf; p--) {
            if (p[-1] == '\n') { if (++lines > n) { start = p; break; } }
        }
        char* esc = (char*)malloc(len * 2 + 8);
        if (!esc) { _snprintf_s(resp, respsz, _TRUNCATE, "{\"ok\":false,\"error\":\"sem memoria\"}"); return; }
        jesc(start, esc, (int)(len * 2 + 4));
        _snprintf_s(resp, respsz, _TRUNCATE, "{\"ok\":true,\"lines\":%d,\"log\":\"%s\"}", lines, esc);
        free(esc);
        return;
    }
    if (!strcmp(cmd, "exec")) {
        char* code = (char*)malloc(RBX_CTL_MAX);
        if (!code) { _snprintf_s(resp, respsz, _TRUNCATE, "{\"ok\":false,\"error\":\"sem memoria\"}"); return; }
        int ok = jstr(req, "code", code, RBX_CTL_MAX);
        g_execSrcPath[0] = 0;
        int q = ok ? ui_queue_exec(code, "code") : 0;
        _snprintf_s(resp, respsz, _TRUNCATE, "{\"ok\":%s,\"queued\":%s,\"bytes\":%u}",
                    ok ? "true" : "false", q ? "true" : "false", (unsigned)strlen(code));
        free(code);
        return;
    }
    if (!strcmp(cmd, "execfile")) {
        char path[MAX_PATH] = {0};
        if (!jstr(req, "path", path, sizeof(path))) { _snprintf_s(resp, respsz, _TRUNCATE, "{\"ok\":false,\"error\":\"path ausente\"}"); return; }
        HANDLE f = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
        if (f == INVALID_HANDLE_VALUE) { _snprintf_s(resp, respsz, _TRUNCATE, "{\"ok\":false,\"error\":\"nao abriu %s\"}", path); return; }
        DWORD sz = GetFileSize(f, NULL);
        char* buf = (char*)malloc(sz + 1);
        DWORD rd = 0;
        ReadFile(f, buf, sz, &rd, NULL);
        buf[rd] = 0;
        CloseHandle(f);
        strncpy_s(g_execSrcPath, sizeof(g_execSrcPath), path, _TRUNCATE);
        int q = ui_queue_exec(buf, path);
        _snprintf_s(resp, respsz, _TRUNCATE, "{\"ok\":true,\"queued\":%s,\"bytes\":%lu,\"path\":\"%s\"}", q ? "true" : "false", (unsigned long)rd, path);
        free(buf);
        return;
    }
    if (!strcmp(cmd, "execurl")) {
        char url[1024] = {0};
        if (!jstr(req, "url", url, sizeof(url))) { _snprintf_s(resp, respsz, _TRUNCATE, "{\"ok\":false,\"error\":\"url ausente\"}"); return; }
        char* snippet = (char*)malloc(strlen(url) + 200);
        _snprintf_s(snippet, strlen(url) + 200, _TRUNCATE,
                    "local __s = game:HttpGet(\"%s\")\nlocal __f = loadstring(__s)\nif not __f then return print(\"[mcp] payload nao compilou\") end\n__f()", url);
        g_execSrcPath[0] = 0;
        int q = ui_queue_exec(snippet, "url");
        _snprintf_s(resp, respsz, _TRUNCATE, "{\"ok\":true,\"queued\":%s,\"url\":\"%s\"}", q ? "true" : "false", url);
        free(snippet);
        return;
    }
    if (!strcmp(cmd, "ws")) {
        g_wsTarget = (float)jnum(req, "value", g_wsTarget);
        g_lockOn = jbool(req, "lock", 1);
        _snprintf_s(resp, respsz, _TRUNCATE, "{\"ok\":true,\"ws_target\":%.1f,\"lock\":%d}", g_wsTarget, g_lockOn);
        return;
    }
    if (!strcmp(cmd, "jp")) {
        int idx = (int)jnum(req, "index", -1);
        if (idx >= 0 && idx < 4) { g_jpIdx = idx; g_jpOn = idx != 0; }
        _snprintf_s(resp, respsz, _TRUNCATE, "{\"ok\":true,\"jp_index\":%d,\"jp_on\":%d}", g_jpIdx, g_jpOn);
        return;
    }
    if (!strcmp(cmd, "lock")) {
        g_lockOn = jbool(req, "on", g_lockOn);
        _snprintf_s(resp, respsz, _TRUNCATE, "{\"ok\":true,\"lock\":%d}", g_lockOn);
        return;
    }
    if (!strcmp(cmd, "overlay")) {
        g_espEnabled = jbool(req, "on", g_espEnabled);
        if (g_esp) ShowWindow(g_esp, g_espEnabled ? SW_SHOW : SW_HIDE);
        _snprintf_s(resp, respsz, _TRUNCATE, "{\"ok\":true,\"overlay\":%d}", g_espEnabled);
        return;
    }
    if (!strcmp(cmd, "panel")) {
        g_panelOpen = jbool(req, "on", g_panelOpen);
        if (g_panel) ShowWindow(g_panel, g_panelOpen ? SW_SHOW : SW_HIDE);
        _snprintf_s(resp, respsz, _TRUNCATE, "{\"ok\":true,\"panel_open\":%d}", g_panelOpen);
        return;
    }
    if (!strcmp(cmd, "tab")) {
        int idx = (int)jnum(req, "index", -1);
        g_tab = (idx < 0 || idx > 2) ? g_tab : idx;
        if (g_panel) { panel_layout(); InvalidateRect(g_panel, NULL, TRUE); }
        _snprintf_s(resp, respsz, _TRUNCATE, "{\"ok\":true,\"tab\":%d}", g_tab);
        return;
    }
    if (!strcmp(cmd, "modules")) {
        EnterCriticalSection(&g_luaLock);
        lua_getglobal(L, "executor_status");
        int ok = lua_isfunction(L, -1);
        if (ok) {
            int rc = lua_pcall(L, 0, 1, 0);
            if (rc != 0) { ok = 0; lua_pop(L, 1); }
        } else lua_pop(L, 1);
        char* raw = (char*)malloc(RBX_CTL_MAX);
        raw[0] = 0;
        if (ok) {
            // serializa tabela -> JSON simples
            int o = 0;
            o += _snprintf_s(raw + o, RBX_CTL_MAX - o, _TRUNCATE, "{");
            lua_pushnil(L);
            int first = 1;
            while (lua_next(L, -2)) {
                const char* k = lua_tostring(L, -2);
                lua_getfield(L, -1, "state");
                const char* st = lua_tostring(L, -1);
                lua_getfield(L, -2, "note");
                const char* nt = lua_tostring(L, -1);
                lua_getfield(L, -3, "funcs");
                int nf = lua_istable(L, -1) ? (int)lua_objlen(L, -1) : 0;
                o += _snprintf_s(raw + o, RBX_CTL_MAX - o, _TRUNCATE, "%s\"%s\":{\"state\":\"%s\",\"funcs\":%d,\"note\":\"%s\"}",
                                 first ? "" : ",", k ? k : "?", st ? st : "?", nf, nt ? nt : "");
                first = 0;
                lua_pop(L, 3);
                lua_pop(L, 1);
            }
            o += _snprintf_s(raw + o, RBX_CTL_MAX - o, _TRUNCATE, "}");
            lua_pop(L, 1);
            _snprintf_s(resp, respsz, _TRUNCATE, "{\"ok\":true,\"modules\":%s}", raw);
        } else {
            _snprintf_s(resp, respsz, _TRUNCATE, "{\"ok\":false,\"error\":\"executor_status indisponivel\"}");
        }
        LeaveCriticalSection(&g_luaLock);
        free(raw);
        return;
    }
    if (!strcmp(cmd, "hotkey")) {
        int vk = (int)jnum(req, "vk", 0);
        if (vk > 0) { keybd_event((BYTE)vk, 0, 0, 0); keybd_event((BYTE)vk, 0, KEYEVENTF_KEYUP, 0); }
        _snprintf_s(resp, respsz, _TRUNCATE, "{\"ok\":true,\"vk\":%d}", vk);
        return;
    }
    if (!strcmp(cmd, "quit")) {
        _snprintf_s(resp, respsz, _TRUNCATE, "{\"ok\":true,\"bye\":true}");
        PostQuitMessage(0);
        return;
    }
    _snprintf_s(resp, respsz, _TRUNCATE, "{\"ok\":false,\"error\":\"comando desconhecido: %s\"}", cmd);
}

static DWORD WINAPI ctl_pipe_thread(LPVOID) {
    static char req[RBX_CTL_MAX];
    static char resp[RBX_CTL_MAX];
    for (;;) {
        HANDLE h = CreateNamedPipeA(RBX_PIPE_NAME, PIPE_ACCESS_DUPLEX,
                                    PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_WAIT,
                                    4, RBX_CTL_MAX, RBX_CTL_MAX, 0, NULL);
        if (h == INVALID_HANDLE_VALUE) { Sleep(1000); continue; }
        if (!ConnectNamedPipe(h, NULL) && GetLastError() != ERROR_PIPE_CONNECTED) { CloseHandle(h); continue; }

        DWORD rd = 0;
        req[0] = 0;
        if (ReadFile(h, req, RBX_CTL_MAX - 1, &rd, NULL) && rd > 0) {
            req[rd] = 0;
            while (rd > 0 && (req[rd - 1] == '\n' || req[rd - 1] == '\r')) req[--rd] = 0;
            resp[0] = 0;
            ctl_dispatch(req, resp, RBX_CTL_MAX);
            DWORD wr = 0;
            WriteFile(h, resp, (DWORD)strlen(resp), &wr, NULL);
        }
        FlushFileBuffers(h);
        DisconnectNamedPipe(h);
        CloseHandle(h);
    }
    return 0;
}

static void ctl_pipe_start(void) {
    CreateThread(NULL, 0, ctl_pipe_thread, NULL, 0, NULL);
}