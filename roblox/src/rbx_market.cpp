// rbx_market.cpp — Virtual Module System do Wave Hub (v1.1).
//
// `require("hv1://marketplace/top_waves")` resolve para um blob publicado no hub, baixado por HTTP
// e cacheado em disco. O require global do Luau nao existe na VM do host, entao e' este modulo quem
// o instala: qualquer script (Ace, wave, modulo de usuario) usa a mesma porta.
//
// CONTRATO (cada item e' verificado em verify-wave.sh):
//   1. CACHE-FIRST: se <root>\<nome>.luau existe e o sidecar .sha256 confere, NENHUMA requisicao de
//      rede e' feita (medido: network=false no segundo require).
//   2. VERIFICADO: o blob baixado SO' entra no cache se o sha256 bater com o sidecar publicado.
//      Sidecar ausente -> MARKET_NO_SHA (fail-closed); sidecar divergente -> MARKET_SHA_MISMATCH e o
//      cache NAO e' escrito. Escrita atomica: .tmp -> MoveFileEx(REPLACE_EXISTING).
//   3. EXECUTADO UMA VEZ: o valor devolvido pelo chunk fica em cache de VM (registry), como o
//      package.loaded do Lua; `require` repetido devolve o MESMO valor.
//   4. Semantica de erro nomeada: MARKET_BAD_SPEC / MARKET_FETCH_FAIL / MARKET_NO_SHA /
//      MARKET_SHA_MISMATCH / MARKET_COMPILE_FAIL / MARKET_RUN_FAIL / MARKET_TOO_BIG.
//
// O download usa o `request` do mod_http (WinHTTP ja' testado, com RBX_HTTP_TIMEOUT_MS): nao existe
// segunda implementacao de HTTP neste repo.
#include "rbx_core.h"

#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

#include "lua.h"
#include "lualib.h"

namespace rbx {

#define MARKET_SPEC_PREFIX "hv1://marketplace/"
#define COMMUNITY_SPEC_PREFIX "hv1://community/"
#define MARKET_MAX_BLOB    (4u * 1024u * 1024u)
#define MARKET_MAX_NAME    96

// estado da ultima resolucao (o que o Ace publica no log)
struct MarketStatus {
    char name[128];
    char path[512];
    char sha[65];
    char origin[512];
    size_t bytes;
    int  network;      // 1 = houve requisicao HTTP nesta resolucao
    int  from_cache;   // 1 = veio do cache local (disco ou VM)
    int  vm_cache;     // 1 = hit no cache de VM (chunk nao re-executado)
    int  status_code;  // HTTP status da ultima resposta
    int  valid;        // 1 = houve uma resolucao
};
static MarketStatus g_last;
static char g_origin[512] = "";

static const char* default_origin() {
    // Hub NAO publicado: o default falha de proposito (MARKET_FETCH_FAIL com erro nomeado) em vez
    // de apontar para um host de terceiro. Quem opera define HV1_MARKETPLACE_URL.
    return "https://hv1.local/marketplace/";
}

static void read_env(const char* var, char* out, size_t cap, const char* dflt) {
    DWORD n = GetEnvironmentVariableA(var, out, (DWORD)cap);
    if (n == 0 || n >= cap) strncpy_s(out, cap, dflt, _TRUNCATE);
}

static const char* market_origin() {
    if (!g_origin[0]) read_env("HV1_MARKETPLACE_URL", g_origin, sizeof(g_origin), default_origin());
    return g_origin;
}

static const char* market_root() {
    static char root[512] = "";
    if (!root[0]) read_env("HV1_MARKETPLACE_DIR", root, sizeof(root), "C:\\hv\\marketplace");
    return root;
}

// ---------------- utilidades ----------------
static int valid_name(const char* n) {
    if (!n || !n[0] || strlen(n) >= MARKET_MAX_NAME) return 0;
    if (strstr(n, "..")) return 0;
    for (const char* p = n; *p; p++) {
        unsigned char c = (unsigned char)*p;
        if (!(isalnum(c) || c == '_' || c == '-' || c == '.' || c == '/' || c == '@')) return 0;
    }
    return 1;
}

// marketplace fica plano (compativel com o cache do v1.1); community ganha subpasta por autor.
static void name_to_path(const char* ns, const char* name, char* out, size_t cap) {
    char tmp[256];
    strncpy_s(tmp, sizeof(tmp), name, _TRUNCATE);
    for (char* p = tmp; *p; p++) if (*p == '/') *p = '\\';
    if (strcmp(ns, "marketplace") == 0) _snprintf_s(out, cap, _TRUNCATE, "%s\\%s.luau", market_root(), tmp);
    else                                _snprintf_s(out, cap, _TRUNCATE, "%s\\%s\\%s.luau", market_root(), ns, tmp);
}

// URL por namespace. HV1_MARKETPLACE_URL aponta para o ENDPOINT do marketplace (ex.:
// http://host/marketplace/); o hub da comunidade e' derivado trocando o ULTIMO segmento por
// "community/", e HV1_COMMUNITY_URL sobrescreve a derivacao.
static void origin_for(const char* ns, char* out, size_t cap) {
    if (!strcmp(ns, "community")) {
        char env[512] = {0};
        DWORD n = GetEnvironmentVariableA("HV1_COMMUNITY_URL", env, (DWORD)sizeof(env));
        if (n > 0 && n < sizeof(env)) { strncpy_s(out, cap, env, _TRUNCATE); return; }
        const char* o = market_origin();
        size_t ol = strlen(o);
        const char* seg = "marketplace/";
        size_t sl = strlen(seg);
        if (ol >= sl && !_stricmp(o + ol - sl, seg)) {
            char prefix[512];
            size_t keep = ol - sl;
            if (keep >= sizeof(prefix)) keep = sizeof(prefix) - 1;
            memcpy(prefix, o, keep);
            prefix[keep] = 0;
            _snprintf_s(out, cap, _TRUNCATE, "%scommunity/", prefix);
        } else {
            _snprintf_s(out, cap, _TRUNCATE, "%scommunity/", o);
        }
        return;
    }
    _snprintf_s(out, cap, _TRUNCATE, "%s", market_origin());
}

static int mkdir_if_missing(const char* path);

// cria a arvore de diretorios de um caminho (o cache da comunidade tem 2 niveis)
static void mkdir_parents(const char* path) {
    char tmp[600];
    strncpy_s(tmp, sizeof(tmp), path, _TRUNCATE);
    for (char* q = tmp + 3; *q; q++) {          // pula "C:\"
        if (*q == '\\') { *q = 0; mkdir_if_missing(tmp); *q = '\\'; }
    }
}

static int read_file(const char* path, char** out, size_t* outlen) {
    HANDLE f = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) return 0;
    DWORD sz = GetFileSize(f, NULL);
    if (sz == INVALID_FILE_SIZE || sz > MARKET_MAX_BLOB) { CloseHandle(f); return 0; }
    char* buf = (char*)malloc(sz ? sz : 1);
    if (!buf) { CloseHandle(f); return 0; }
    DWORD rd = 0;
    BOOL ok = ReadFile(f, buf, sz, &rd, NULL);
    CloseHandle(f);
    if (!ok) { free(buf); return 0; }
    *out = buf;
    *outlen = rd;
    return 1;
}

// escrita atomica: .tmp + MoveFileEx(REPLACE_EXISTING). Devolve 1 se o arquivo final tem os bytes.
static int write_file_atomic(const char* path, const char* data, size_t len) {
    char tmp[600];
    _snprintf_s(tmp, sizeof(tmp), _TRUNCATE, "%s.tmp", path);
    HANDLE f = CreateFileA(tmp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) return 0;
    DWORD wr = 0;
    BOOL ok = WriteFile(f, data, (DWORD)len, &wr, NULL);
    CloseHandle(f);
    if (!ok || wr != len) { DeleteFileA(tmp); return 0; }
    if (!MoveFileExA(tmp, path, MOVEFILE_REPLACE_EXISTING)) { DeleteFileA(tmp); return 0; }
    return 1;
}

static int mkdir_if_missing(const char* path) {
    if (CreateDirectoryA(path, NULL)) return 1;
    return GetLastError() == ERROR_ALREADY_EXISTS;
}

// chama o `request` do mod_http. 1 = recebeu corpo; 0 = falha (err preenchido).
static int http_fetch_ex(lua_State* L, const char* url, const char* method, const char* reqbody, size_t reqlen,
                         char** body, size_t* blen, int* code, char* err, size_t errcap) {
    // out-params sao OPCIONAIS: o publish faz PUT sem querer o corpo de volta (passa NULL).
    // Sem estas guardas a dereferencia e' NULL e o processo morre com exit 139 (medido).
    if (body) *body = NULL;
    if (blen) *blen = 0;
    if (code) *code = 0;
    lua_getglobal(L, "request");
    if (!lua_isfunction(L, -1)) {
        lua_pop(L, 1);
        _snprintf_s(err, errcap, _TRUNCATE, "modulo http ausente (request nao registrado)");
        return 0;
    }
    lua_newtable(L);
    lua_pushstring(L, "Url");    lua_pushstring(L, url); lua_settable(L, -3);
    lua_pushstring(L, "Method"); lua_pushstring(L, method ? method : "GET"); lua_settable(L, -3);
    if (reqbody && reqlen) {
        lua_pushstring(L, "Body");
        lua_pushlstring(L, reqbody, reqlen);
        lua_settable(L, -3);
    }
    if (lua_pcall(L, 1, 1, 0) != 0) {
        const char* e = lua_tostring(L, -1);
        _snprintf_s(err, errcap, _TRUNCATE, "%s", e ? e : "request falhou");
        lua_pop(L, 1);
        return 0;
    }
    int ok = 0;
    lua_getfield(L, -1, "Success"); ok = lua_toboolean(L, -1); lua_pop(L, 1);
    lua_getfield(L, -1, "StatusCode"); *code = (int)lua_tointeger(L, -1); lua_pop(L, 1);
    // 2xx obrigatorio: sem isso um 404 do servidor (que TEM corpo: a pagina de erro) seria aceito como
    // blob do modulo — medido: sem o gate, o erro virava "MARKET_NO_SHA" em vez do erro de rede real.
    if (ok && (*code < 200 || *code >= 300)) ok = 0;
    size_t n = 0;
    lua_getfield(L, -1, "Body");
    const char* b = lua_tolstring(L, -1, &n);
    if (ok && b && n > 0) {
        if (n > MARKET_MAX_BLOB) {
            _snprintf_s(err, errcap, _TRUNCATE, "MARKET_TOO_BIG (%zu B > %u B)", n, MARKET_MAX_BLOB);
            lua_pop(L, 2);
            return 0;
        }
        // malloc(n+1) + terminador: o buffer tem de ser NUL-terminavel. A 1a versao alocava `n` bytes
        // exatos e quem parseava escrevia em buf[len] — overflow de 1 byte no heap que derrubava o
        // processo na alocacao seguinte (medido: rc=127 dentro do marketplace.update).
        char* copy = (char*)malloc(n + 1);
        if (copy && body && blen) { memcpy(copy, b, n); copy[n] = 0; *body = copy; *blen = n; }
        else free(copy);
    }
    lua_pop(L, 2);
    if (!body || !blen) {
        // quem faz PUT nao pede corpo de volta: o sucesso e' o status 2xx, nao o tamanho da resposta
        // (medido: o servidor devolve "ok", mas o chamador passava NULL e a checagem de corpo zerado
        // reprovava um PUT que tinha funcionado).
        if (*code < 200 || *code >= 300) {
            _snprintf_s(err, errcap, _TRUNCATE, "MARKET_HTTP_FAIL (http=%d)", *code);
            return 0;
        }
        return 1;
    }
    if (!*body) {
        _snprintf_s(err, errcap, _TRUNCATE, "MARKET_FETCH_FAIL (http=%d, bytes=0)", *code);
        return 0;
    }
    return 1;
}

static int http_fetch(lua_State* L, const char* url, char** body, size_t* blen, int* code, char* err, size_t errcap) {
    return http_fetch_ex(L, url, "GET", NULL, 0, body, blen, code, err, errcap);
}

static void sha_of(const char* data, size_t len, char out[65]) {
    if (!sha256_hex(data, len, out)) out[0] = 0;
}

// Le uma linha de um <nome>.index SEM escrever no buffer do HTTP (posicao + buffer local).
// Devolve 1 enquanto houver linha. Tolerante a quebra CR/LF e a ultima linha sem quebra.
static int index_next_line(const char* buf, size_t len, size_t* pos, char* out, size_t cap) {
    size_t n = 0;
    for (size_t i = *pos; i < len; i++) {
        char c = buf[i];
        if (c == 10 || c == 13) {          // 10 = LF, 13 = CR (codigos: sem escape no fonte)
            *pos = i + 1;
            if (n) { out[n] = 0; return 1; }
            continue;
        }
        if (n < cap - 1) out[n++] = c;
    }
    *pos = len;
    if (n) { out[n] = 0; return 1; }
    return 0;
}

// ---------------- require ----------------
static int g_loaded_ref = LUA_NOREF;   // tabela nome -> valor devolvido
static int l_require_impl(lua_State* L);

// Luau nao tem luaL_ref: lua_ref(L, idx) NAO desempilha (ver rbx_task.cpp:77).
static void push_loaded(lua_State* L) {
    if (g_loaded_ref == LUA_NOREF) {
        lua_newtable(L);
        g_loaded_ref = lua_ref(L, -1);
        return;                                  // a tabela ja' esta' no topo
    }
    lua_rawgeti(L, LUA_REGISTRYINDEX, g_loaded_ref);
}

static int l_require(lua_State* L) {
    // require dispara pcall (http_fetch) por dentro: sem o guarda de profundidade o tempo dele
    // entraria em DOIS slots e o total do frame sairia maior que o frame (visto: 112%).
    int outer = prof_hook_enter();
    unsigned long long t_req = outer ? prof_now() : 0;
    int r = l_require_impl(L);
    prof_hook_leave(outer, PROF_SLOT_REQUIRE, t_req);
    return r;
}

static int l_require_impl(lua_State* L) {
    const char* spec = luaL_checkstring(L, 1);
    int refresh = 0;
    if (lua_istable(L, 2)) {
        lua_getfield(L, 2, "refresh");
        refresh = lua_toboolean(L, -1) ? 1 : 0;
        lua_pop(L, 1);
    }

    // v1.2: dois namespaces. "hv1://marketplace/<nome>" e "hv1://community/<autor>/<wave>".
    const char* ns = NULL;
    const char* name = NULL;
    size_t plen = strlen(MARKET_SPEC_PREFIX);
    size_t clen = strlen(COMMUNITY_SPEC_PREFIX);
    if (strncmp(spec, MARKET_SPEC_PREFIX, plen) == 0) { ns = "marketplace"; name = spec + plen; }
    else if (strncmp(spec, COMMUNITY_SPEC_PREFIX, clen) == 0) { ns = "community"; name = spec + clen; }
    else return RBX_ERR(L, "require: esquema nao suportado '%s' (esperado hv1://marketplace/<nome> ou hv1://community/<autor>/<wave>)", spec);
    if (!valid_name(name)) return RBX_ERR(L, "MARKET_BAD_SPEC: nome invalido '%s'", name);
    if (!strcmp(ns, "community") && !strchr(name, '/'))
        return RBX_ERR(L, "MARKET_BAD_SPEC: community exige <autor>/<wave> (recebido '%s')", name);
    char key[192];
    _snprintf_s(key, sizeof(key), _TRUNCATE, "%s/%s", ns, name);

    // cache de VM: mesmo valor devolvido, sem re-executar
    if (!refresh) {
        push_loaded(L);
        lua_getfield(L, -1, key);
        if (!lua_isnil(L, -1)) {
            // hit no cache de VM: mesmo valor, zero disco, zero rede. O status tem de dizer isso.
            char path[512];
            name_to_path(ns, name, path, sizeof(path));
            g_last.name[0] = 0; strncpy_s(g_last.name, sizeof(g_last.name), name, _TRUNCATE);
            strncpy_s(g_last.path, sizeof(g_last.path), path, _TRUNCATE);
            strncpy_s(g_last.origin, sizeof(g_last.origin), market_origin(), _TRUNCATE);
            g_last.network = 0;
            g_last.from_cache = 1;
            g_last.vm_cache = 1;
            g_last.status_code = 0;
            g_last.bytes = 0;
            g_last.sha[0] = 0;
            g_last.valid = 1;
            return 1;                          // deixa o valor no topo
        }
        lua_pop(L, 2);
    }

    char path[512];
    name_to_path(ns, name, path, sizeof(path));
    char shpath[600];
    _snprintf_s(shpath, sizeof(shpath), _TRUNCATE, "%s.sha256", path);

    char* blob = NULL;
    size_t blen = 0;
    int from_cache = 0, network = 0, code = 0;
    char sha[65] = {0};
    char err[256] = {0};

    // 1) cache-first VERIFICADO: o cache so' vale se o sha do blob bater com o sidecar local.
    //    Cache corrompido ou sem sidecar NAO e' usado: vira cache miss, os dois arquivos sao apagados
    //    e o blob e' re-baixado (auto-heal). Confiar no arquivo entregaria a quem escreve em disco o
    //    poder de trocar o modulo — o sidecar existe exatamente para isso.
    if (!refresh && read_file(path, &blob, &blen)) {
        char h[65];
        sha_of(blob, blen, h);
        char* shb = NULL;
        size_t shl = 0;
        int good = 0;
        if (read_file(shpath, &shb, &shl)) {
            char want[65];
            size_t k = 0;
            while (k < shl && k < 64 && isxdigit((unsigned char)shb[k])) { want[k] = (char)tolower((unsigned char)shb[k]); k++; }
            want[k] = 0;
            good = (k == 64 && !strcmp(want, h));
        }
        if (shb) free(shb);
        if (good) {
            from_cache = 1;
            strncpy_s(sha, sizeof(sha), h, _TRUNCATE);
        } else {
            free(blob);
            blob = NULL;
            blen = 0;
            DeleteFileA(path);
            DeleteFileA(shpath);
        }
    }
    if (!blob) {
        // 2) download do hub
        mkdir_if_missing(market_root());
        char url[768];
        char base[512];
        origin_for(ns, base, sizeof(base));
        // v1.6b: "hv1://marketplace/<nome>@<versao>" mora em waves/<nome>@<versao>.luau (o caminho que
        // o publish usa). Sem versao, o caminho plano historico (<nome>.luau) continua valendo.
        if (strchr(name, '@')) _snprintf_s(url, sizeof(url), _TRUNCATE, "%swaves/%s.luau", base, name);
        else                   _snprintf_s(url, sizeof(url), _TRUNCATE, "%s%s.luau", base, name);
        network = 1;
        if (!http_fetch(L, url, &blob, &blen, &code, err, sizeof(err))) {
            if (blob) { free(blob); blob = NULL; }
            return RBX_ERR(L, "%s", err[0] ? err : "MARKET_FETCH_FAIL");
        }
    }

    sha_of(blob, blen, sha);

    // 3) verificacao do sha publicado (fail-closed)
    //    O sidecar so' e' GRAVADO depois que o blob passa na verificacao. Gravar antes deixava o
    //    cache envenenado quando o sha publicado era errado: medido no gate, o sidecar 0000... ficou
    //    no cache sem blob e a carga seguinte (hub BOM) morria em MARKET_SHA_MISMATCH.
    char published[65] = {0};
    {
        char* shb = NULL;
        size_t shl = 0;
        if (!read_file(shpath, &shb, &shl)) {
            if (network) {
                char surl[800];
                char sbase[512];
                origin_for(ns, sbase, sizeof(sbase));
                if (strchr(name, '@')) _snprintf_s(surl, sizeof(surl), _TRUNCATE, "%swaves/%s.luau.sha256", sbase, name);
                else                   _snprintf_s(surl, sizeof(surl), _TRUNCATE, "%s%s.luau.sha256", sbase, name);
                int c2 = 0;
                char e2[256] = {0};
                char* remote = NULL;
                size_t rl = 0;
                if (http_fetch(L, surl, &remote, &rl, &c2, e2, sizeof(e2))) {
                    size_t k = 0;
                    while (k < rl && k < 64 && isxdigit((unsigned char)remote[k])) { published[k] = (char)tolower((unsigned char)remote[k]); k++; }
                    published[k] = 0;
                    if (k != 64) published[0] = 0;
                    free(remote);
                }
            }
        } else if (shl > 0) {
            size_t k = 0;
            while (k < shl && k < 64 && isxdigit((unsigned char)shb[k])) { published[k] = (char)tolower((unsigned char)shb[k]); k++; }
            published[k] = 0;
            if (k != 64) published[0] = 0;
        }
        if (shb) free(shb);

        if (!published[0]) {
            const char* allow = getenv("HV1_MARKET_ALLOW_UNVERIFIED");
            if (!allow || strcmp(allow, "1") != 0) {
                free(blob);
                return RBX_ERR(L, "MARKET_NO_SHA: '%s' sem sidecar .sha256 publicado (recusa fail-closed)", name);
            }
        } else if (strcmp(published, sha) != 0) {
            free(blob);
            return RBX_ERR(L, "MARKET_SHA_MISMATCH: '%s' sha do blob=%s publicado=%s", name, sha, published);
        }
    }

    // 4) grava no cache (so' depois de verificar): blob e, se havia sha publicado, o sidecar
    if (network || refresh) {
        mkdir_if_missing(market_root());
        mkdir_parents(path);
        if (!write_file_atomic(path, blob, blen)) {
            free(blob);
            return RBX_ERR(L, "MARKET_WRITE_FAIL: nao foi possivel gravar %s", path);
        }
        if (published[0]) write_file_atomic(shpath, published, strlen(published));
    }

    // 5) compila + executa
    char* bc = NULL;
    size_t bclen = 0;
    int c = compile_source_level(blob, blen, 1, &bc, &bclen);
    if (c != 0 || !bc) {
        free(blob);
        return RBX_ERR(L, "MARKET_COMPILE_FAIL: '%s'", name);
    }
    // o fonte entra na tabela do debugger: erro de modulo do hub tambem mapeia linha
    debugger_register_chunk(path, blob, blen);

    int st = lua_gettop(L);                        // [spec, opts?]
    int lr = luau_load(L, path, bc, bclen, 0);
    free(bc);
    if (lr != 0) {
        const char* e = lua_tostring(L, -1);
        if (blob) free(blob);
        lua_settop(L, st);
        return RBX_ERR(L, "MARKET_RUN_FAIL: '%s' load: %s", name, e ? e : "?");
    }
    lua_pushcclosurek(L, debugger_msgh, "dbg_msgh", 0, NULL);
    lua_insert(L, -2);                              // [spec, opts?, msgh, fn]
    int pr = lua_pcall(L, 0, 1, st + 1);
    lua_remove(L, st + 1);
    if (pr != 0) {
        const char* e = lua_tostring(L, -1);
        if (blob) free(blob);
        lua_settop(L, st);
        return RBX_ERR(L, "MARKET_RUN_FAIL: '%s' %s", name, e ? e : "?");
    }
    if (blob) free(blob);

    // 6) registra no cache de VM e no status
    if (lua_isnil(L, -1)) { lua_pop(L, 1); lua_pushboolean(L, 1); }

    memset(&g_last, 0, sizeof(g_last));
    g_last.vm_cache = 0;
    strncpy_s(g_last.name, sizeof(g_last.name), name, _TRUNCATE);
    strncpy_s(g_last.path, sizeof(g_last.path), path, _TRUNCATE);
    strncpy_s(g_last.sha, sizeof(g_last.sha), sha, _TRUNCATE);
    strncpy_s(g_last.origin, sizeof(g_last.origin), market_origin(), _TRUNCATE);
    g_last.bytes = blen;
    g_last.network = network;
    g_last.from_cache = from_cache && !refresh;
    g_last.status_code = code;
    g_last.valid = 1;

    // guarda COPIAS do valor: [spec, opts?, valor, valor]
    lua_pushvalue(L, -1);
    push_loaded(L);                                  // [spec, opts?, valor, valor, loaded]
    lua_pushstring(L, key);
    lua_pushvalue(L, -3);                            // valor
    lua_settable(L, -3);                             // loaded[key] = valor
    lua_pop(L, 2);                                   // tira loaded e a copia do nome

    // formato pedido no v1.2: "MARKET_RESOLVED: <ns>/<nome> -> 2.1KB blob"
    log("MARKET_RESOLVED: %s -> %.1fKB blob", key, (double)blen / 1024.0);
    return 1;                                        // devolve o valor
}

static int l_status(lua_State* L) {
    lua_newtable(L);
    lua_pushstring(L, "name");        lua_pushstring(L, g_last.name);      lua_settable(L, -3);
    lua_pushstring(L, "path");        lua_pushstring(L, g_last.path);      lua_settable(L, -3);
    lua_pushstring(L, "sha256");      lua_pushstring(L, g_last.sha);       lua_settable(L, -3);
    lua_pushstring(L, "origin");      lua_pushstring(L, g_last.origin);    lua_settable(L, -3);
    lua_pushstring(L, "cache_dir");   lua_pushstring(L, market_root());    lua_settable(L, -3);
    lua_pushstring(L, "bytes");       lua_pushinteger(L, (lua_Integer)g_last.bytes); lua_settable(L, -3);
    lua_pushstring(L, "network");     lua_pushboolean(L, g_last.network);  lua_settable(L, -3);
    lua_pushstring(L, "from_cache");  lua_pushboolean(L, g_last.from_cache); lua_settable(L, -3);
    lua_pushstring(L, "vm_cache");    lua_pushboolean(L, g_last.vm_cache);   lua_settable(L, -3);
    lua_pushstring(L, "status_code"); lua_pushinteger(L, g_last.status_code); lua_settable(L, -3);
    lua_pushstring(L, "valid");       lua_pushboolean(L, g_last.valid);    lua_settable(L, -3);
    return 1;
}

static int l_origin(lua_State* L) {
    if (lua_gettop(L) >= 1 && lua_isstring(L, 1)) {
        strncpy_s(g_origin, sizeof(g_origin), lua_tostring(L, 1), _TRUNCATE);
    }
    lua_pushstring(L, market_origin());
    return 1;
}

static int l_root(lua_State* L) { lua_pushstring(L, market_root()); return 1; }

// remove o cache em disco e o de VM (o proximo require volta a baixar)
static int l_clear(lua_State* L) {
    const char* name = NULL;
    int n = 0;
    if (lua_gettop(L) >= 1 && lua_isstring(L, 1)) name = lua_tostring(L, 1);
    if (name && valid_name(name)) {
        // limpa as DUAS leituras possiveis do mesmo nome (marketplace e community) e as chaves de VM
        const char* nss[2] = { "marketplace", "community" };
        for (int k = 0; k < 2; k++) {
            char p[512];
            name_to_path(nss[k], name, p, sizeof(p));
            if (DeleteFileA(p)) n++;
            char sh[600];
            _snprintf_s(sh, sizeof(sh), _TRUNCATE, "%s.sha256", p);
            if (DeleteFileA(sh)) n++;
            push_loaded(L);
            lua_pushfstring(L, "%s/%s", nss[k], name);
            lua_pushnil(L);
            lua_settable(L, -3);
            lua_pop(L, 1);
        }
    }
    lua_pushinteger(L, n);
    return 1;
}

// ---------------- v1.5: marketplace publico com VERSAO ----------------
// Convencao de nomes no hub (sem JSON de indice para o blob):
//   <origin>waves/<nome>@<versao>.luau          blob publicado
//   <origin>waves/<nome>@<versao>.luau.sha256   sha do blob (verificacao no download)
//   <origin>waves/<nome>.index                  uma versao por linha (texto: append trivial)
// "Outra conta" = outro diretorio/cache com o MESMO origin; o flush do cache e' o download.
static bool valid_version(const char* v) {
    if (!v || !*v || strlen(v) > 16) return false;
    int dots = 0;
    for (const char* p = v; *p; p++) {
        if (*p == '.') { dots++; continue; }
        if (*p < '0' || *p > '9') return false;
    }
    return dots == 1;
}

static int l_publish(lua_State* L) {
    const char* name = luaL_checkstring(L, 1);
    const char* ver  = luaL_checkstring(L, 2);
    size_t slen = 0;
    const char* src = luaL_optlstring(L, 3, NULL, &slen);
    if (!valid_name(name)) return RBX_ERR(L, "MARKETPLACE_BAD_NAME: '%s'", name);
    if (!valid_version(ver)) return RBX_ERR(L, "MARKETPLACE_BAD_VERSION: '%s' (esperado MAJOR.MINOR)", ver);

    // O 3o argumento e' o CONTEUDO do wave (o que hv1.composer.from_json devolve) ou um caminho de
    // arquivo. Fonte com quebra de linha = conteudo; uma linha so' e' tentada como caminho primeiro.
    char* blob = NULL;
    size_t blen = 0;
    char path[512];
    if (src && slen) {
        if (!strchr(src, '\n')) {
            _snprintf_s(path, sizeof(path), _TRUNCATE, "%s", src);
            if (!read_file(path, &blob, &blen) || !blob) blob = NULL;
        }
        if (!blob) {
            blob = (char*)malloc(slen);
            if (!blob) return RBX_ERR(L, "MARKETPLACE_NO_MEM");
            memcpy(blob, src, slen);
            blen = slen;
            _snprintf_s(path, sizeof(path), _TRUNCATE, "(conteudo inline, %llu B)", (unsigned long long)slen);
        }
    } else {
        name_to_path("marketplace", name, path, sizeof(path));
        if (!read_file(path, &blob, &blen) || !blob) {
            // 2a porta (v1.6b): a ultima fonte composta com esse nome NESTA sessao. E' o que faz o
            // call do briefing (`publish("my_wave","1.0")`, sem fonte) funcionar logo depois de compor.
            blob = NULL;
            size_t lsrc = 0;
            const char* l = composer_last_source(name, &lsrc);
            if (l && lsrc) {
                blob = (char*)malloc(lsrc);
                if (blob) { memcpy(blob, l, lsrc); blen = lsrc; _snprintf_s(path, sizeof(path), _TRUNCATE, "(ultimo composto na sessao, %llu B)", (unsigned long long)lsrc); }
            }
            if (!blob) return RBX_ERR(L, "MARKETPLACE_NO_BLOB: nada em %s (nem fonte composta nesta sessao)", path);
        }
    }
    char sha[65] = {0};
    sha_of(blob, blen, sha);

    char base[512];
    origin_for("marketplace", base, sizeof(base));
    char url[1024], surl[1024], iurl[1024];
    _snprintf_s(url, sizeof(url), _TRUNCATE, "%swaves/%s@%s.luau", base, name, ver);
    _snprintf_s(surl, sizeof(surl), _TRUNCATE, "%swaves/%s@%s.luau.sha256", base, name, ver);
    _snprintf_s(iurl, sizeof(iurl), _TRUNCATE, "%swaves/%s.index", base, name);

    int code = 0;
    char err[256] = {0};
    char* rb = NULL;
    size_t rl = 0;
    if (!http_fetch_ex(L, url, "PUT", blob, blen, NULL, NULL, &code, err, sizeof(err)) || code < 200 || code >= 300) {
        free(blob);
        return RBX_ERR(L, "MARKETPLACE_PUT_FAIL: %s (http=%d %s)", name, code, err);
    }
    http_fetch_ex(L, surl, "PUT", sha, 64, NULL, NULL, &code, err, sizeof(err));
    free(blob);

    // indice de versoes: le, acrescenta se faltar, regrava
    char idx[2048] = {0};
    size_t ilen = 0;
    if (http_fetch_ex(L, iurl, "GET", NULL, 0, &rb, &rl, &code, err, sizeof(err)) && rb) {
        size_t cp = rl < sizeof(idx) - 1 ? rl : sizeof(idx) - 1;
        memcpy(idx, rb, cp);
        idx[cp] = 0;
        ilen = cp;
        free(rb);
    }
    char needle[64];
    _snprintf_s(needle, sizeof(needle), _TRUNCATE, "%s\n", ver);
    char needle2[64];
    _snprintf_s(needle2, sizeof(needle2), _TRUNCATE, "%s", ver);
    bool has = (strstr(idx, needle) != NULL) || (ilen && !strcmp(idx, needle2));
    if (!has) {
        size_t nl = strlen(ver);
        if (ilen + nl + 2 < sizeof(idx)) {
            memcpy(idx + ilen, ver, nl);
            idx[ilen + nl] = '\n';
            idx[ilen + nl + 1] = 0;
            ilen += nl + 1;
        }
        http_fetch_ex(L, iurl, "PUT", idx, ilen, NULL, NULL, &code, err, sizeof(err));
    }

    log("MARKETPLACE_OK: %s@%s published to global hub (%llu B, sha=%s)", name, ver, (unsigned long long)blen, sha);
    lua_newtable(L);
    lua_pushstring(L, "name");    lua_pushstring(L, name);   lua_settable(L, -3);
    lua_pushstring(L, "version"); lua_pushstring(L, ver);    lua_settable(L, -3);
    lua_pushstring(L, "sha256");  lua_pushstring(L, sha);    lua_settable(L, -3);
    lua_pushstring(L, "bytes");   lua_pushinteger(L, (lua_Integer)blen); lua_settable(L, -3);
    lua_pushstring(L, "url");     lua_pushstring(L, url);    lua_settable(L, -3);
    return 1;
}

static int l_versions(lua_State* L) {
    const char* name = luaL_checkstring(L, 1);
    char base[512];
    origin_for("marketplace", base, sizeof(base));
    char iurl[1024];
    _snprintf_s(iurl, sizeof(iurl), _TRUNCATE, "%swaves/%s.index", base, name);
    int code = 0;
    char err[256] = {0};
    char* rb = NULL;
    size_t rl = 0;
    lua_newtable(L);
    if (!http_fetch_ex(L, iurl, "GET", NULL, 0, &rb, &rl, &code, err, sizeof(err)) || !rb || code != 200) {
        free(rb);
        return 1;                       // sem indice = sem versoes publicadas
    }
    int n = 0;
    size_t pos = 0;
    char line[64];
    while (index_next_line(rb, rl, &pos, line, sizeof(line))) {
        if (*line) { lua_pushinteger(L, ++n); lua_pushstring(L, line); lua_settable(L, -3); }
    }
    free(rb);
    return 1;
}

// corpo compartilhado por install e update: baixa o blob, confere o sha publicado, grava blob +
// sidecar (fail-closed) e empilha a tabela do resultado. Erros sobem por luaL_error, como no install.
static int market_install_body(lua_State* L, const char* name, const char* ver) {
    char base[512];
    origin_for("marketplace", base, sizeof(base));
    char url[1024], surl[1024];
    _snprintf_s(url, sizeof(url), _TRUNCATE, "%swaves/%s@%s.luau", base, name, ver);
    _snprintf_s(surl, sizeof(surl), _TRUNCATE, "%swaves/%s@%s.luau.sha256", base, name, ver);

    int code = 0;
    char err[256] = {0};
    char* blob = NULL;
    size_t blen = 0;
    if (!http_fetch_ex(L, url, "GET", NULL, 0, &blob, &blen, &code, err, sizeof(err)) || !blob || code != 200) {
        free(blob);
        return RBX_ERR(L, "MARKETPLACE_DOWNLOAD_FAIL: %s@%s (http=%d %s)", name, ver, code, err);
    }
    char sha[65] = {0};
    sha_of(blob, blen, sha);
    char* shb = NULL;
    size_t shl = 0;
    int ok = 0;
    if (http_fetch_ex(L, surl, "GET", NULL, 0, &shb, &shl, &code, err, sizeof(err)) && shb) {
        char want[65];
        size_t k = 0;
        while (k < shl && k < 64 && isxdigit((unsigned char)shb[k])) { want[k] = (char)tolower((unsigned char)shb[k]); k++; }
        want[k] = 0;
        ok = (k == 64 && !strcmp(want, sha));
        free(shb);
    }
    if (!ok) { free(blob); return RBX_ERR(L, "MARKETPLACE_SHA_MISMATCH: %s@%s", name, ver); }

    char dest[600];
    _snprintf_s(dest, sizeof(dest), _TRUNCATE, "%s\\%s@%s.luau", market_root(), name, ver);
    mkdir_if_missing(market_root());
    mkdir_parents(dest);
    if (!write_file_atomic(dest, blob, blen)) { free(blob); return RBX_ERR(L, "MARKETPLACE_WRITE_FAIL: %s", dest); }
    free(blob);
    // O SIDECAR e' obrigatorio: a leitura do cache e' fail-closed (blob sem .sha256 = cache nao
    // confiavel -> vai para a rede). Sem gravar aqui, um wave INSTALADO nao podia ser required
    // offline e o usuario via MARKET_FETCH_FAIL num wave que ele proprio instalou (medido).
    {
        char shdest[700];
        _snprintf_s(shdest, sizeof(shdest), _TRUNCATE, "%s.sha256", dest);
        write_file_atomic(shdest, sha, strlen(sha));
    }
    log("MARKETPLACE_OK: %s@%s installed, sha=%s (%s)", name, ver, sha, dest);
    lua_newtable(L);
    lua_pushstring(L, "name");    lua_pushstring(L, name);  lua_settable(L, -3);
    lua_pushstring(L, "version"); lua_pushstring(L, ver);   lua_settable(L, -3);
    lua_pushstring(L, "sha256");  lua_pushstring(L, sha);   lua_settable(L, -3);
    lua_pushstring(L, "path");    lua_pushstring(L, dest);  lua_settable(L, -3);
    lua_pushstring(L, "bytes");   lua_pushinteger(L, (lua_Integer)blen); lua_settable(L, -3);
    return 1;
}

// ---------------- v1.11: install / UPDATE versionado ----------------
static void ver_num(const char* v, int* maj, int* min) {
    *maj = 0; *min = 0;
    if (!v) return;
    const char* dot = strchr(v, '.');
    if (!dot) { *maj = atoi(v); return; }
    char a[16] = {0};
    size_t n = (size_t)(dot - v);
    if (n >= sizeof(a)) n = sizeof(a) - 1;
    memcpy(a, v, n);
    *maj = atoi(a);
    *min = atoi(dot + 1);
}
// 1 = a > b, 0 = iguais, -1 = a < b
static int ver_cmp(const char* a, const char* b) {
    int am, an, bm, bn;
    ver_num(a, &am, &an);
    ver_num(b, &bm, &bn);
    if (am != bm) return am > bm ? 1 : -1;
    if (an != bn) return an > bn ? 1 : -1;
    return 0;
}

// versao instalada de maior numero em <root>\<nome>@*.luau (a que o update compara). "" = nenhuma.
static void market_installed_newest(const char* name, char* out, size_t cap) {
    out[0] = 0;
    char pattern[700];
    _snprintf_s(pattern, sizeof(pattern), _TRUNCATE, "%s\\%s@*.luau", market_root(), name);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    size_t nlen = strlen(name);
    do {
        const char* f = fd.cFileName;
        if (strncmp(f, name, nlen) != 0 || f[nlen] != '@') continue;
        const char* v = f + nlen + 1;
        size_t vl = strlen(v);
        if (vl < 6 || strcmp(v + vl - 5, ".luau") != 0) continue;   // tira o sufixo .luau
        char ver[24] = {0};
        size_t k = vl - 5;
        if (k >= sizeof(ver)) k = sizeof(ver) - 1;
        memcpy(ver, v, k);
        if (!valid_version(ver)) continue;
        if (!out[0] || ver_cmp(ver, out) > 0) strncpy_s(out, cap, ver, _TRUNCATE);
    } while (FindNextFileA(h, &fd));
    FindClose(h);
}

static int l_install(lua_State* L) {
    const char* name = luaL_checkstring(L, 1);
    const char* ver  = luaL_checkstring(L, 2);
    if (!valid_name(name) || !valid_version(ver)) return RBX_ERR(L, "MARKETPLACE_BAD_SPEC: %s@%s", name, ver);
    return market_install_body(L, name, ver);
}

// hv1.marketplace.update(nome): descobre a MAIOR versao publicada no hub, compara com a instalada e
// instala so' quando ha' versao nova (o mesmo caminho verificado do install). Devolve a tabela do
// install acrescida de from/updated.
static int l_update(lua_State* L) {
    const char* name = luaL_checkstring(L, 1);
    if (!valid_name(name)) return RBX_ERR(L, "MARKETPLACE_BAD_NAME: '%s'", name);

    char base[512];
    origin_for("marketplace", base, sizeof(base));
    char iurl[1024];
    _snprintf_s(iurl, sizeof(iurl), _TRUNCATE, "%swaves/%s.index", base, name);
    int code = 0;
    char err[256] = {0};
    char* rb = NULL;
    size_t rl = 0;
    char newest[24] = {0};
    int count = 0;
    if (http_fetch_ex(L, iurl, "GET", NULL, 0, &rb, &rl, &code, err, sizeof(err)) && rb && code == 200) {
        char* line = rb;
        for (size_t i = 0; i <= rl; i++) {
            if (i == rl || rb[i] == '\n') {
                rb[i] = 0;
                if (*line && valid_version(line)) {
                    count++;
                    if (!newest[0] || ver_cmp(line, newest) > 0) strncpy_s(newest, sizeof(newest), line, _TRUNCATE);
                }
                line = rb + i + 1;
            }
        }
    }
    free(rb);
    if (!newest[0]) return RBX_ERR(L, "MARKETPLACE_NO_VERSIONS: '%s' sem versao publicada no hub", name);

    char cur[24] = {0};
    market_installed_newest(name, cur, sizeof(cur));
    int cmp = cur[0] ? ver_cmp(newest, cur) : 1;
    if (cmp <= 0) {
        log("MARKETPLACE_UP_TO_DATE: %s@%s (hub tem %s, %d versoes)", name, cur, newest, count);
        lua_newtable(L);
        lua_pushstring(L, "name");      lua_pushstring(L, name);     lua_settable(L, -3);
        lua_pushstring(L, "version");   lua_pushstring(L, cur);      lua_settable(L, -3);
        lua_pushstring(L, "updated");   lua_pushboolean(L, 0);       lua_settable(L, -3);
        lua_pushstring(L, "hub_newest");lua_pushstring(L, newest);   lua_settable(L, -3);
        return 1;
    }
    int n = market_install_body(L, name, newest);      // empilha a tabela do install
    if (n == 1 && lua_istable(L, -1)) {
        lua_pushstring(L, "updated"); lua_pushboolean(L, 1);                    lua_settable(L, -3);
        lua_pushstring(L, "from");    lua_pushstring(L, cur[0] ? cur : "none"); lua_settable(L, -3);
    }
    log("MARKETPLACE_UPDATE: %s %s -> %s (hub tem %d versoes)", name, cur[0] ? cur : "(none)", newest, count);
    return n;
}

void register_market(lua_State* L) {
    lua_newtable(L);
    RBX_REG(L, "status", l_status);
    RBX_REG(L, "origin", l_origin);
    RBX_REG(L, "root",   l_root);
    RBX_REG(L, "clear",  l_clear);
    RBX_REG(L, "publish",  l_publish);
    RBX_REG(L, "versions", l_versions);
    RBX_REG(L, "install",  l_install);
    RBX_REG(L, "update",   l_update);

    lua_getglobal(L, "hv1");
    if (!lua_istable(L, -1)) { lua_pop(L, 1); lua_newtable(L); lua_pushvalue(L, -1); lua_setglobal(L, "hv1"); }
    lua_pushvalue(L, -2);
    lua_setfield(L, -2, "marketplace");
    lua_pop(L, 1);

    lua_setglobal(L, "hv1_marketplace");

    // require global: a porta e' esta.
    lua_pushcclosurek(L, l_require, "require", 0, NULL);
    lua_setglobal(L, "require");
}

} // namespace rbx