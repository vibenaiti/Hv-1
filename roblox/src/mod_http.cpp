// mod_http.cpp — request({Url=...,Method=...,Body=...,Headers={...}}) via WinHTTP.
// Devolve sempre a mesma forma: {Success, StatusCode, StatusMessage, Headers, Body, Error}.
#include "rbx_core.h"

#include <windows.h>
#include <winhttp.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

#include "lua.h"
#include "lualib.h"

#pragma comment(lib, "winhttp.lib")

namespace rbx {

#define HTTP_MAX_BODY (8u * 1024u * 1024u)

// timeout configuravel por ambiente (RBX_HTTP_TIMEOUT_MS); selftest usa valor curto
static int http_timeout_ms() {
    char buf[32];
    DWORD n = GetEnvironmentVariableA("RBX_HTTP_TIMEOUT_MS", buf, sizeof(buf));
    if (n > 0) {
        int v = atoi(buf);
        if (v >= 50 && v <= 60000) return v;
    }
    return 3000;
}

static void push_result(lua_State* L, bool ok, int code, const char* msg, const char* body, size_t blen, const char* err, const char* rawheaders) {
    lua_newtable(L);
    lua_pushstring(L, "Success");  lua_pushboolean(L, ok ? 1 : 0); lua_settable(L, -3);
    lua_pushstring(L, "StatusCode"); lua_pushinteger(L, code);     lua_settable(L, -3);
    lua_pushstring(L, "StatusMessage"); lua_pushstring(L, msg ? msg : ""); lua_settable(L, -3);
    lua_pushstring(L, "Body");     lua_pushlstring(L, body ? body : "", body ? blen : 0); lua_settable(L, -3);
    if (!ok) { lua_pushstring(L, "Error"); lua_pushstring(L, err ? err : "erro"); lua_settable(L, -3); }

    lua_pushstring(L, "Headers");
    lua_newtable(L);
    if (rawheaders) {
        const char* p = rawheaders;
        while (*p) {
            const char* eol = strstr(p, "\r\n");
            if (!eol) break;
            const char* colon = (const char*)memchr(p, ':', (size_t)(eol - p));
            if (colon && colon > p) {
                char key[128];
                size_t kl = (size_t)(colon - p);
                if (kl > sizeof(key) - 1) kl = sizeof(key) - 1;
                for (size_t i = 0; i < kl; i++) key[i] = (char)tolower((unsigned char)p[i]);
                key[kl] = 0;
                const char* v = colon + 1;
                while (v < eol && *v == ' ') v++;
                lua_pushlstring(L, key, kl);
                lua_pushlstring(L, v, (size_t)(eol - v));
                lua_settable(L, -3);
            }
            p = eol + 2;
        }
    }
    lua_settable(L, -3);
}

static int l_request(lua_State* L);   // definido abaixo

// httpget(url) -> corpo (estilo syn/wave)
static int l_httpget(lua_State* L) {
    const char* url = luaL_checkstring(L, 1);
    lua_settop(L, 0);
    lua_newtable(L);
    lua_pushstring(L, "Url");    lua_pushstring(L, url);     lua_settable(L, -3);
    lua_pushstring(L, "Method"); lua_pushstring(L, "GET");   lua_settable(L, -3);
    l_request(L);                       // empilha {Success,StatusCode,...}
    lua_getfield(L, -1, "Body");
    lua_remove(L, -2);                  // descarta a tabela, deixa so' o corpo
    return 1;
}

// httppost(url, body, content_type) -> tabela no formato request()
static int l_httppost(lua_State* L) {
    const char* url = luaL_checkstring(L, 1);
    size_t blen = 0;
    const char* body = luaL_optlstring(L, 2, "", &blen);
    const char* ctype = luaL_optstring(L, 3, "application/json");
    lua_settop(L, 0);
    lua_newtable(L);
    lua_pushstring(L, "Url");    lua_pushstring(L, url);          lua_settable(L, -3);
    lua_pushstring(L, "Method"); lua_pushstring(L, "POST");       lua_settable(L, -3);
    lua_pushstring(L, "Body");   lua_pushlstring(L, body, blen);  lua_settable(L, -3);
    lua_pushstring(L, "Headers");
    lua_newtable(L);
    lua_pushstring(L, "Content-Type"); lua_pushstring(L, ctype);  lua_settable(L, -3);
    lua_settable(L, -3);
    return l_request(L);
}

static int l_request(lua_State* L) {
    if (!lua_istable(L, 1)) return RBX_ERR(L, "request: esperava tabela {Url=...}");

    char url[2048] = {0};
    lua_getfield(L, 1, "Url");
    const char* u = lua_tostring(L, -1);
    if (!u) { lua_pop(L, 1); return RBX_ERR(L, "request: campo Url ausente"); }
    strncpy_s(url, sizeof(url), u, _TRUNCATE);
    lua_pop(L, 1);

    char method[16] = "GET";
    lua_getfield(L, 1, "Method");
    const char* m = lua_tostring(L, -1);
    if (m) strncpy_s(method, sizeof(method), m, _TRUNCATE);
    lua_pop(L, 1);

    size_t blen = 0;
    const char* body = NULL;
    lua_getfield(L, 1, "Body");
    if (lua_isstring(L, -1)) body = lua_tolstring(L, -1, &blen);
    lua_pop(L, 1);

    // headers -> "K: V\r\n"
    char hdrs[4096] = {0};
    lua_getfield(L, 1, "Headers");
    if (lua_istable(L, -1)) {
        lua_pushnil(L);
        while (lua_next(L, -2)) {
            const char* k = lua_tostring(L, -2);
            const char* v = lua_tostring(L, -1);
            if (k && v) {
                size_t need = strlen(k) + strlen(v) + 4;
                if (strlen(hdrs) + need < sizeof(hdrs)) {
                    strncat_s(hdrs, sizeof(hdrs), k, _TRUNCATE);
                    strncat_s(hdrs, sizeof(hdrs), ": ", _TRUNCATE);
                    strncat_s(hdrs, sizeof(hdrs), v, _TRUNCATE);
                    strncat_s(hdrs, sizeof(hdrs), "\r\n", _TRUNCATE);
                }
            }
            lua_pop(L, 1);
        }
    }
    lua_pop(L, 1);

    wchar_t wurl[2048];
    if (!MultiByteToWideChar(CP_UTF8, 0, url, -1, wurl, 2048)) {
        push_result(L, false, 0, "", NULL, 0, "url invalida", NULL);
        return 1;
    }

    URL_COMPONENTS uc;
    memset(&uc, 0, sizeof(uc));
    uc.dwStructSize = sizeof(uc);
    wchar_t host[256] = {0}, path[1600] = {0};
    uc.lpszHostName = host; uc.dwHostNameLength = 255;
    uc.lpszUrlPath  = path; uc.dwUrlPathLength  = 1599;
    if (!WinHttpCrackUrl(wurl, 0, 0, &uc)) {
        push_result(L, false, 0, "", NULL, 0, "url nao reconhecida", NULL);
        return 1;
    }

    HINTERNET hS = WinHttpOpen(L"HV-2/2.0", WINHTTP_ACCESS_TYPE_NO_PROXY,
                               WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!hS) { push_result(L, false, 0, "", NULL, 0, "WinHttpOpen falhou", NULL); return 1; }

    int tmo = http_timeout_ms();
    WinHttpSetTimeouts(hS, tmo, tmo, tmo, tmo * 2);   // falha rapida: sem WPAD, sem retry longo
    HINTERNET hC = WinHttpConnect(hS, host, uc.nPort, 0);
    if (!hC) { WinHttpCloseHandle(hS); push_result(L, false, 0, "", NULL, 0, "connect falhou", NULL); return 1; }

    wchar_t wmethod[16];
    MultiByteToWideChar(CP_UTF8, 0, method, -1, wmethod, 16);
    DWORD flags = (uc.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
    HINTERNET hR = WinHttpOpenRequest(hC, wmethod, path[0] ? path : L"/", NULL,
                                      WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
    if (!hR) {
        WinHttpCloseHandle(hC); WinHttpCloseHandle(hS);
        push_result(L, false, 0, "", NULL, 0, "open request falhou", NULL);
        return 1;
    }

    wchar_t whdrs[4096];
    MultiByteToWideChar(CP_UTF8, 0, hdrs, -1, whdrs, 4096);
    BOOL ok = WinHttpSendRequest(hR, hdrs[0] ? whdrs : WINHTTP_NO_ADDITIONAL_HEADERS,
                                 hdrs[0] ? (DWORD)-1L : 0,
                                 (LPVOID)body, (DWORD)blen, (DWORD)blen, 0);
    if (ok) ok = WinHttpReceiveResponse(hR, NULL);
    if (!ok) {
        DWORD e = GetLastError();
        char err[128];
        _snprintf_s(err, sizeof(err), _TRUNCATE, "envio/recebimento falhou (err=%lu)", e);
        WinHttpCloseHandle(hR); WinHttpCloseHandle(hC); WinHttpCloseHandle(hS);
        push_result(L, false, 0, "", NULL, 0, err, NULL);
        return 1;
    }

    DWORD code = 0, sz = sizeof(code);
    WinHttpQueryHeaders(hR, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                        WINHTTP_HEADER_NAME_BY_INDEX, &code, &sz, WINHTTP_NO_HEADER_INDEX);

    wchar_t wmsg[256] = {0};
    sz = sizeof(wmsg);
    WinHttpQueryHeaders(hR, WINHTTP_QUERY_STATUS_TEXT, WINHTTP_HEADER_NAME_BY_INDEX,
                        wmsg, &sz, WINHTTP_NO_HEADER_INDEX);
    char msg[256] = {0};
    WideCharToMultiByte(CP_UTF8, 0, wmsg, -1, msg, sizeof(msg), NULL, NULL);

    char* raw = (char*)malloc(16384);
    raw[0] = 0;
    if (raw) {
        DWORD rsz = 16384;
        wchar_t* wraw = (wchar_t*)malloc(32768);
        if (wraw) {
            DWORD wsz = 32768;
            if (WinHttpQueryHeaders(hR, WINHTTP_QUERY_RAW_HEADERS_CRLF, WINHTTP_HEADER_NAME_BY_INDEX, wraw, &wsz, WINHTTP_NO_HEADER_INDEX))
                WideCharToMultiByte(CP_UTF8, 0, wraw, -1, raw, 16384, NULL, NULL);
            free(wraw);
        }
    }

    char* bodybuf = (char*)malloc(HTTP_MAX_BODY);
    size_t total = 0;
    if (bodybuf) {
        for (;;) {
            DWORD got = 0;
            if (!WinHttpReadData(hR, bodybuf + total, (DWORD)(HTTP_MAX_BODY - total), &got) || got == 0) break;
            total += got;
            if (total >= HTTP_MAX_BODY) break;
        }
    }

    push_result(L, true, (int)code, msg, bodybuf, total, NULL, raw);

    free(bodybuf);
    free(raw);
    WinHttpCloseHandle(hR);
    WinHttpCloseHandle(hC);
    WinHttpCloseHandle(hS);
    return 1;
}

void register_http(lua_State* L) {
    lua_pushglobaltable(L);
    RBX_REG(L, "request",      l_request);
    RBX_REG(L, "http_request", l_request);
    RBX_REG(L, "httpget",      l_httpget);
    RBX_REG(L, "httppost",     l_httppost);
    lua_pop(L, 1);

    // tabela http.* — o Wave expoe http.Request (mesmo backend, nome qualificado)
    lua_newtable(L);
    RBX_REG(L, "Request", l_request);
    RBX_REG(L, "request", l_request);
    RBX_REG(L, "Get",     l_httpget);
    lua_setglobal(L, "http");
}

} // namespace rbx