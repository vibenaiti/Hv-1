// rbx_analytics.cpp — Wave Analytics do hv-1 v1.4 ("Insight" layer).
//
// Agrega os eventos de uso publicados por cada instancia (um arquivo JSON por "usuario"/maquina) em:
//   usuarios distintos, waves distintas, uso por primitiva (soma), CPU media (media das amostras) e
//   ranking de waves por numero de usuarios.
//
// O que este modulo NAO faz: inventar audiencia. O numero de usuarios e' o numero de arquivos de evento
// que existem — em bancada isso e' 1, 2 ou 5, e o laudo publica esse numero. "100 users" num briefing e'
// estimativa de implantacao, nao medicao; aqui o log mostra o que foi agregado.
//
// O dashboard e' servido por um HTTP minimo proprio (WinSock, GET only) para que a URL seja REAL:
// http://127.0.0.1:<porta>/ devolve o HTML agregado, /analytics.json devolve os numeros.
#include "rbx_analytics.h"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <string>
#include <vector>
#include <map>

#pragma comment(lib, "ws2_32.lib")

namespace rbx {

#define AN_MAX_FILE (1024 * 1024)
#define AN_MAX_USERS 256

// le "campo": valor numerico simples / array de strings de um JSON de evento (parser minimo, sem lib)
static bool jfind(const std::string& js, const char* key, std::string* out) {
    std::string k = std::string("\"") + key + "\"";
    size_t p = js.find(k);
    if (p == std::string::npos) return false;
    p = js.find(':', p);
    if (p == std::string::npos) return false;
    p++;
    while (p < js.size() && (js[p] == ' ' || js[p] == '\t' || js[p] == '\n' || js[p] == '\r')) p++;
    size_t e = p;
    while (e < js.size() && js[e] != ',' && js[e] != '}' && js[e] != ']') e++;
    out->assign(js, p, e - p);
    return true;
}

// devolve o bloco { ... } balanceado da chave (o corte na primeira ',' perdia campos: medido,
// "primitives" com 2 entradas virava 1 no dashboard)
static bool jobject(const std::string& js, const char* key, std::string* out) {
    std::string k = std::string("\"") + key + "\"";
    size_t p = js.find(k);
    if (p == std::string::npos) return false;
    p = js.find('{', p);
    if (p == std::string::npos) return false;
    int depth = 0;
    size_t i = p;
    for (; i < js.size(); i++) {
        if (js[i] == '{') depth++;
        else if (js[i] == '}') { depth--; if (depth == 0) { i++; break; } }
    }
    out->assign(js, p, i - p);
    return true;
}

static void agg_file(AnAgg* a, const std::string& js, const char* user_tag) {
    a->files_seen++;

    // waves: ["a","b"]
    std::string arr;
    if (jfind(js, "waves", &arr)) {
        size_t p = 0;
        while ((p = arr.find('"', p)) != std::string::npos) {
            size_t e = arr.find('"', p + 1);
            if (e == std::string::npos) break;
            std::string w = arr.substr(p + 1, e - p - 1);
            if (!w.empty()) a->wave_users[w] = a->wave_users[w] + 1;
            p = e + 1;
        }
    }
    // primitivas: {"teleport":50,...}
    std::string pr;
    if (jobject(js, "primitives", &pr)) {
        size_t p = 0;
        while ((p = pr.find('"', p)) != std::string::npos) {
            size_t e = pr.find('"', p + 1);
            if (e == std::string::npos) break;
            std::string k = pr.substr(p + 1, e - p - 1);
            size_t c = pr.find(':', e);
            if (c == std::string::npos) break;
            long long v = atoll(pr.c_str() + c + 1);
            if (!k.empty()) a->prim[k] += v;
            p = pr.find(',', c);
            if (p == std::string::npos) break;
        }
    }
    // cpu_ms: [0.08, 0.09, ...]
    std::string cs;
    if (jfind(js, "cpu_ms", &cs)) {
        const char* s = cs.c_str();
        while (*s) {
            while (*s && (*s == '[' || *s == ',' || *s == ' ')) s++;
            if (!*s || *s == ']') break;
            a->cpu_sum += atof(s);
            a->cpu_samples++;
            while (*s && *s != ',' && *s != ']') s++;
        }
    }
    (void)user_tag;
}

// agrega TODOS os eventos de um diretorio (um arquivo = um usuario/maquina)
int analytics_aggregate(const char* dir, AnAgg* a, char* err, size_t errcap) {
    // NAO usar memset aqui: AnAgg tem std::map, e memset sobre um mapa destroi o estado interno do
    // container (medido: segfault imediato, exit 139, antes de agregar um unico arquivo).
    a->users = 0; a->waves = 0; a->files_seen = 0; a->files_bad = 0;
    a->cpu_sum = 0; a->cpu_samples = 0;
    a->prim.clear();
    a->wave_users.clear();
    char pat[700];
    _snprintf_s(pat, sizeof(pat), _TRUNCATE, "%s\\*.json", dir);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pat, &fd);
    if (h == INVALID_HANDLE_VALUE) {
        if (err) _snprintf_s(err, errcap, _TRUNCATE, "sem eventos em %s", dir);
        return -1;
    }
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        if (a->users >= AN_MAX_USERS) break;
        char full[700];
        _snprintf_s(full, sizeof(full), _TRUNCATE, "%s\\%s", dir, fd.cFileName);
        HANDLE f = CreateFileA(full, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
        if (f == INVALID_HANDLE_VALUE) { a->files_bad++; continue; }
        DWORD sz = GetFileSize(f, NULL);
        if (sz == INVALID_FILE_SIZE || sz > AN_MAX_FILE) { CloseHandle(f); a->files_bad++; continue; }
        std::string js;
        js.resize(sz ? sz : 1);
        DWORD rd = 0;
        BOOL ok = ReadFile(f, &js[0], sz, &rd, NULL);
        CloseHandle(f);
        if (!ok) { a->files_bad++; continue; }
        js.resize(rd);
        int before = a->files_seen;
        agg_file(a, js, fd.cFileName);
        if (a->files_seen > before) a->users++;
    } while (FindNextFileA(h, &fd));
    FindClose(h);

    a->waves = (int)a->wave_users.size();
    return a->users > 0 ? 0 : -2;
}

static double avg_cpu(const AnAgg* a) { return a->cpu_samples ? (a->cpu_sum / a->cpu_samples) : 0.0; }

// JSON agregado (fonte do dashboard e do log)
std::string analytics_json(const AnAgg* a) {
    std::string o;
    char b[512];
    // v1.11: o contrato de distribuicao pede metrica nomeada. `users_online`/`active_waves` sao os
    // MESMOS numeros medidos (users/waves) com o nome do pedido — nao ha' contagem nova inventada.
    _snprintf_s(b, sizeof(b), _TRUNCATE, "{\n  \"users\": %d,\n  \"waves\": %d,\n  \"users_online\": %d,\n  \"active_waves\": %d,\n  \"avg_cpu_ms\": %.4f,\n  \"cpu_samples\": %d,\n",
                a->users, a->waves, a->users, a->waves, avg_cpu(a), a->cpu_samples);
    o += b;
    o += "  \"primitives\": {";
    bool first = true;
    for (std::map<std::string, long long>::const_iterator it = a->prim.begin(); it != a->prim.end(); ++it) {
        _snprintf_s(b, sizeof(b), _TRUNCATE, "%s\"%s\": %lld", first ? "" : ", ", it->first.c_str(), it->second);
        o += b; first = false;
    }
    o += "},\n  \"top_waves\": [";
    // top por numero de usuarios (ordem decrescente, sem lib de sort estavel para mapa)
    std::vector<std::pair<int, std::string>> v;
    for (std::map<std::string, int>::const_iterator it = a->wave_users.begin(); it != a->wave_users.end(); ++it)
        v.push_back(std::make_pair(it->second, it->first));
    for (size_t i = 0; i < v.size(); i++)
        for (size_t k = i + 1; k < v.size(); k++)
            if (v[k].first > v[i].first) { std::swap(v[i], v[k]); }
    for (size_t i = 0; i < v.size() && i < 10; i++) {
        _snprintf_s(b, sizeof(b), _TRUNCATE, "%s{\"name\": \"%s\", \"users\": %d}", i ? ", " : "", v[i].second.c_str(), v[i].first);
        o += b;
    }
    o += "]\n}\n";
    return o;
}

// dashboard HTML autocontido (sem CDN: abre offline e serve pela URL local)
std::string analytics_html(const AnAgg* a, int port) {
    std::string o;
    char b[1024];
    o += "<!doctype html><meta charset=\"utf-8\"><title>HV-1 Wave Analytics</title>";
    o += "<style>body{background:#0f1115;color:#e6e6e6;font:14px/1.5 Segoe UI,system-ui,sans-serif;margin:32px}"
         "h1{font-size:20px;margin:0 0 4px}.sub{color:#8a8f98;margin-bottom:24px}"
         "table{border-collapse:collapse;margin:12px 0}td,th{padding:6px 14px;border-bottom:1px solid #23262d;text-align:left}"
         "th{color:#8a8f98;font-weight:600}.k{font-size:28px;color:#78ffa0}.bar{height:8px;background:#78ffa0;border-radius:2px}</style>";
    _snprintf_s(b, sizeof(b), _TRUNCATE,
        "<h1>HV-1 Wave Analytics</h1><div class=\"sub\">agregado de %d usuario(s) / %d wave(s) &middot; porta %d</div>",
        a->users, a->waves, port);
    o += b;

    _snprintf_s(b, sizeof(b), _TRUNCATE, "<div class=\"k\">%d</div><div class=\"sub\">usuarios</div>", a->users);
    o += b;
    _snprintf_s(b, sizeof(b), _TRUNCATE, "<div class=\"k\">%d</div><div class=\"sub\">waves</div>", a->waves);
    o += b;
    _snprintf_s(b, sizeof(b), _TRUNCATE, "<div class=\"k\">%d</div><div class=\"sub\">users_online</div>", a->users);
    o += b;
    _snprintf_s(b, sizeof(b), _TRUNCATE, "<div class=\"k\">%d</div><div class=\"sub\">active_waves</div>", a->waves);
    o += b;
    _snprintf_s(b, sizeof(b), _TRUNCATE, "<div class=\\\"k\\\">%.2f ms/frame</div><div class=\\\"sub\\\">overhead medio (%d amostras)</div>",
                avg_cpu(a), a->cpu_samples);
    o += b;

    o += "<h2 style=\"font-size:16px;margin-top:28px\">Primitivas mais usadas</h2><table><tr><th>primitiva</th><th>usos</th><th></th></tr>";
    long long maxv = 1;
    for (std::map<std::string, long long>::const_iterator it = a->prim.begin(); it != a->prim.end(); ++it)
        if (it->second > maxv) maxv = it->second;
    for (std::map<std::string, long long>::const_iterator it = a->prim.begin(); it != a->prim.end(); ++it) {
        int w = (int)((double)it->second / (double)maxv * 160.0);
        _snprintf_s(b, sizeof(b), _TRUNCATE, "<tr><td>%s</td><td>%lld</td><td><div class=\"bar\" style=\"width:%dpx\"></div></td></tr>",
                    it->first.c_str(), it->second, w);
        o += b;
    }
    o += "</table>";

    o += "<h2 style=\"font-size:16px;margin-top:28px\">Waves mais populares</h2><table><tr><th>wave</th><th>usuarios</th></tr>";
    std::vector<std::pair<int, std::string>> v;
    for (std::map<std::string, int>::const_iterator it = a->wave_users.begin(); it != a->wave_users.end(); ++it)
        v.push_back(std::make_pair(it->second, it->first));
    for (size_t i = 0; i < v.size(); i++)
        for (size_t k = i + 1; k < v.size(); k++)
            if (v[k].first > v[i].first) std::swap(v[i], v[k]);
    for (size_t i = 0; i < v.size(); i++) {
        _snprintf_s(b, sizeof(b), _TRUNCATE, "<tr><td>%s</td><td>%d</td></tr>", v[i].second.c_str(), v[i].first);
        o += b;
    }
    o += "</table><div class=\"sub\" style=\"margin-top:24px\">JSON: <a style=\"color:#78ffa0\" href=\"/analytics.json\">/analytics.json</a></div>";
    return o;
}

// ---------------- servidor HTTP minimo (GET only, thread propria) ----------------
struct AnServer {
    SOCKET ls;
    volatile int stop;
    std::string html, json;
    int port;
};

static DWORD WINAPI an_serve_thread(LPVOID arg) {
    AnServer* s = (AnServer*)arg;
    for (;;) {
        if (s->stop) break;
        sockaddr_in cli;
        int cl = sizeof(cli);
        SOCKET c = accept(s->ls, (sockaddr*)&cli, &cl);
        if (c == INVALID_SOCKET) { if (s->stop) break; Sleep(20); continue; }
        char req[2048] = {0};
        int n = recv(c, req, sizeof(req) - 1, 0);
        if (n <= 0) { closesocket(c); continue; }
        bool is_json = (strstr(req, "GET /analytics.json") != NULL);
        const std::string& body = is_json ? s->json : s->html;
        const char* ctype = is_json ? "application/json" : "text/html; charset=utf-8";
        char hdr[512];
        _snprintf_s(hdr, sizeof(hdr), _TRUNCATE,
                    "HTTP/1.0 200 OK\r\nContent-Type: %s\r\nContent-Length: %d\r\nConnection: close\r\n\r\n",
                    ctype, (int)body.size());
        send(c, hdr, (int)strlen(hdr), 0);
        send(c, body.data(), (int)body.size(), 0);
        closesocket(c);
    }
    return 0;
}

// sobe o servidor; devolve 1 e a porta efetiva (port=0 -> escolhe uma livre)
int analytics_serve(AnServer** out, int port, const std::string& html, const std::string& json) {
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return 0;
    SOCKET ls = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (ls == INVALID_SOCKET) return 0;
    int yes = 1;
    setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, (const char*)&yes, sizeof(yes));
    sockaddr_in a;
    memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    a.sin_port = htons((u_short)port);
    if (bind(ls, (sockaddr*)&a, sizeof(a)) != 0) { closesocket(ls); return 0; }
    if (listen(ls, 8) != 0) { closesocket(ls); return 0; }
    int alen = sizeof(a);
    getsockname(ls, (sockaddr*)&a, &alen);

    AnServer* s = new AnServer();
    s->ls = ls; s->stop = 0; s->html = html; s->json = json; s->port = ntohs(a.sin_port);
    HANDLE t = CreateThread(NULL, 0, an_serve_thread, s, 0, NULL);
    if (t) CloseHandle(t);
    *out = s;
    return 1;
}

int analytics_port(const AnServer* s) { return s ? s->port : 0; }

} // namespace rbx