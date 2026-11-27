// rbx_cloud.cpp — Wave Cloud do hv-1 v1.4 ("Sync" layer): sincronizacao por DELTA.
//
// Modelo: um diretorio local de waves (C:\hv\waves) e um ORIGIN HTTP (o "cloud"). O manifesto
// (`manifest.json`) mapeia wave -> sha256. O sync compara os dois manifestos e transfere SO' o que
// diverge: nada de re-subir wave que ja' esta' la' com o mesmo conteudo, nada de baixar o que ja'
// existe igual. E' isso que "delta" significa aqui — e e' medivel: a 2a execucao sem mudanca
// transfere 0 arquivos.
//
// Transporte: WinHTTP direto (GET/PUT). O hub do marketplace (mod_http) so' faz GET; upload precisa de
// PUT com corpo, entao ha um cliente proprio — sem dependencia nova.
//
// Fail-closed: wave local cujo sha nao confere com o manifesto NAO sobe (o manifesto e' recalculado a
// partir dos arquivos antes de qualquer envio; divergencia vira transferencia, nao corrupcao).
#include "rbx_cloud.h"

#include <windows.h>
#include <winhttp.h>
#include <bcrypt.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <string>
#include <vector>

#pragma comment(lib, "winhttp.lib")
#pragma comment(lib, "bcrypt.lib")

namespace rbx {

// sha256 proprio: o hv_dr nao linka rbx_compiler.cpp (nem os headers do Luau), entao esta unidade
// traz a sua implementacao em vez de criar dependencia nova no binario do CLI.
static bool cloud_sha256(const void* data, size_t n, char out[65]) {
    out[0] = 0;
    BCRYPT_ALG_HANDLE alg = NULL;
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, NULL, 0) < 0) return false;
    BCRYPT_HASH_HANDLE h = NULL;
    bool ok = false;
    if (BCryptCreateHash(alg, &h, NULL, 0, NULL, 0, 0) >= 0) {
        unsigned char d[32];
        if (BCryptHashData(h, (PUCHAR)data, (ULONG)n, 0) >= 0 &&
            BCryptFinishHash(h, d, sizeof(d), 0) >= 0) {
            for (int i = 0; i < 32; i++) _snprintf_s(out + i * 2, 3, _TRUNCATE, "%02x", d[i]);
            ok = true;
        }
        BCryptDestroyHash(h);
    }
    BCryptCloseAlgorithmProvider(alg, 0);
    return ok;
}

#define CLOUD_MAX_WAVES 128
#define CLOUD_MAX_BODY  (4u * 1024u * 1024u)

struct WaveEntry {
    char name[96];
    char sha[65];
};

struct Manifest {
    int n;
    WaveEntry e[CLOUD_MAX_WAVES];
};

static void manifest_clear(Manifest* m) { m->n = 0; }

static int manifest_find(const Manifest* m, const char* name) {
    for (int i = 0; i < m->n; i++) if (!_stricmp(m->e[i].name, name)) return i;
    return -1;
}

static void manifest_set(Manifest* m, const char* name, const char* sha) {
    int i = manifest_find(m, name);
    if (i < 0) {
        if (m->n >= CLOUD_MAX_WAVES) return;
        i = m->n++;
        strncpy_s(m->e[i].name, sizeof(m->e[i].name), name, _TRUNCATE);
    }
    strncpy_s(m->e[i].sha, sizeof(m->e[i].sha), sha, _TRUNCATE);
}

// ---------------- utilitarios ----------------
static bool read_all(const char* path, char** out, size_t* len) {
    HANDLE f = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) return false;
    DWORD sz = GetFileSize(f, NULL);
    if (sz == INVALID_FILE_SIZE || sz > CLOUD_MAX_BODY) { CloseHandle(f); return false; }
    char* b = (char*)malloc(sz ? sz : 1);
    if (!b) { CloseHandle(f); return false; }
    DWORD rd = 0;
    BOOL ok = ReadFile(f, b, sz, &rd, NULL);
    CloseHandle(f);
    if (!ok) { free(b); return false; }
    *out = b; *len = rd;
    return true;
}

static bool write_all(const char* path, const char* data, size_t len) {
    char tmp[700];
    _snprintf_s(tmp, sizeof(tmp), _TRUNCATE, "%s.tmp", path);
    HANDLE f = CreateFileA(tmp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) return false;
    DWORD wr = 0;
    BOOL ok = WriteFile(f, data, (DWORD)len, &wr, NULL);
    CloseHandle(f);
    if (!ok || wr != len) { DeleteFileA(tmp); return false; }
    if (!MoveFileExA(tmp, path, MOVEFILE_REPLACE_EXISTING)) { DeleteFileA(tmp); return false; }
    return true;
}

static void mkdirs(const char* path) {
    char tmp[700];
    strncpy_s(tmp, sizeof(tmp), path, _TRUNCATE);
    for (char* q = tmp + 3; *q; q++) {
        if (*q == '\\' || *q == '/') {
            char c = *q; *q = 0;
            CreateDirectoryA(tmp, NULL);
            *q = c;
        }
    }
    CreateDirectoryA(tmp, NULL);
}

// ---------------- HTTP (GET/PUT) ----------------
static bool http_req(const char* url, const char* method, const char* body, size_t blen,
                     char** out, size_t* outlen, int* code, char* err, size_t errcap) {
    if (out) *out = NULL;
    if (outlen) *outlen = 0;
    if (code) *code = 0;

    wchar_t wurl[2048];
    if (!MultiByteToWideChar(CP_UTF8, 0, url, -1, wurl, 2048)) { if (err) _snprintf_s(err, errcap, _TRUNCATE, "url invalida"); return false; }

    URL_COMPONENTS uc;
    memset(&uc, 0, sizeof(uc));
    uc.dwStructSize = sizeof(uc);
    wchar_t host[256] = {0}, path[1600] = {0};
    uc.lpszHostName = host; uc.dwHostNameLength = 255;
    uc.lpszUrlPath = path;  uc.dwUrlPathLength = 1599;
    if (!WinHttpCrackUrl(wurl, 0, 0, &uc)) { if (err) _snprintf_s(err, errcap, _TRUNCATE, "url nao reconhecida"); return false; }

    HINTERNET hs = WinHttpOpen(L"HV-1/1.4", WINHTTP_ACCESS_TYPE_NO_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!hs) { if (err) _snprintf_s(err, errcap, _TRUNCATE, "WinHttpOpen falhou"); return false; }
    WinHttpSetTimeouts(hs, 3000, 3000, 3000, 6000);
    HINTERNET hc = WinHttpConnect(hs, host, uc.nPort, 0);
    if (!hc) { WinHttpCloseHandle(hs); if (err) _snprintf_s(err, errcap, _TRUNCATE, "connect falhou"); return false; }

    wchar_t wm[8];
    MultiByteToWideChar(CP_UTF8, 0, method, -1, wm, 8);
    DWORD flags = (uc.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
    HINTERNET hr = WinHttpOpenRequest(hc, wm, path[0] ? path : L"/", NULL, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
    if (!hr) { WinHttpCloseHandle(hc); WinHttpCloseHandle(hs); if (err) _snprintf_s(err, errcap, _TRUNCATE, "open request falhou"); return false; }

    BOOL ok = WinHttpSendRequest(hr, WINHTTP_NO_ADDITIONAL_HEADERS, 0, (LPVOID)body, (DWORD)blen, (DWORD)blen, 0);
    if (ok) ok = WinHttpReceiveResponse(hr, NULL);
    if (!ok) {
        if (err) _snprintf_s(err, errcap, _TRUNCATE, "envio/recebimento falhou (err=%lu)", GetLastError());
        WinHttpCloseHandle(hr); WinHttpCloseHandle(hc); WinHttpCloseHandle(hs);
        return false;
    }
    DWORD c = 0, sz = sizeof(c);
    WinHttpQueryHeaders(hr, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &c, &sz, WINHTTP_NO_HEADER_INDEX);
    if (code) *code = (int)c;

    char* buf = (char*)malloc(CLOUD_MAX_BODY);
    size_t total = 0;
    if (buf) {
        for (;;) {
            DWORD got = 0;
            if (!WinHttpReadData(hr, buf + total, (DWORD)(CLOUD_MAX_BODY - total), &got) || got == 0) break;
            total += got;
            if (total >= CLOUD_MAX_BODY) break;
        }
    }
    WinHttpCloseHandle(hr); WinHttpCloseHandle(hc); WinHttpCloseHandle(hs);
    if (out) { *out = buf; *outlen = total; }
    else free(buf);
    return (c >= 200 && c < 300);
}

// ---------------- manifesto ----------------
static void manifest_from_json(const char* js, size_t len, Manifest* m) {
    manifest_clear(m);
    // formato: {"waves":{"nome":"sha", ...}}
    const char* p = js;
    const char* end = js + len;
    while ((p = strstr(p, "\"")) != NULL && p < end) {
        p++;
        const char* ke = strchr(p, '"');
        if (!ke) break;
        std::string name(p, (size_t)(ke - p));
        const char* c = strchr(ke, ':');
        if (!c) break;
        c++;
        while (*c == ' ' || *c == '\t' || *c == '\n' || *c == '\r') c++;
        if (*c != '"') { p = ke + 1; continue; }
        c++;
        const char* ve = strchr(c, '"');
        if (!ve) break;
        std::string sha(c, (size_t)(ve - c));
        if (sha.size() == 64 && name != "waves") manifest_set(m, name.c_str(), sha.c_str());
        p = ve + 1;
    }
}

static std::string manifest_to_json(const Manifest* m) {
    std::string o = "{\n  \"waves\": {\n";
    char b[256];
    for (int i = 0; i < m->n; i++) {
        _snprintf_s(b, sizeof(b), _TRUNCATE, "    \"%s\": \"%s\"%s\n", m->e[i].name, m->e[i].sha,
                    (i + 1 < m->n) ? "," : "");
        o += b;
    }
    o += "  }\n}\n";
    return o;
}

// manifesto LOCAL derivado dos arquivos (nao confia em manifesto em disco: o disco e' a verdade)
static void scan_local(const char* root, Manifest* m) {
    manifest_clear(m);
    char pat[700];
    _snprintf_s(pat, sizeof(pat), _TRUNCATE, "%s\\*.luau", root);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pat, &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        char full[700];
        _snprintf_s(full, sizeof(full), _TRUNCATE, "%s\\%s", root, fd.cFileName);
        char* data = NULL;
        size_t len = 0;
        if (!read_all(full, &data, &len)) continue;
        char sha[65] = {0};
        cloud_sha256(data, len, sha);
        free(data);
        char name[96];
        strncpy_s(name, sizeof(name), fd.cFileName, _TRUNCATE);
        size_t nl = strlen(name);
        if (nl > 5 && !_stricmp(name + nl - 5, ".luau")) name[nl - 5] = 0;
        manifest_set(m, name, sha);
    } while (FindNextFileA(h, &fd));
    FindClose(h);
}

// Sincroniza: sobe o que diverge, baixa o que falta/difere. Devolve contagem REAL de transferencias.
int cloud_sync(const char* root, const char* origin, CloudResult* res, char* logbuf, size_t logcap) {
    memset(res, 0, sizeof(*res));
    if (logbuf && logcap) logbuf[0] = 0;
    mkdirs(root);

    Manifest local;
    scan_local(root, &local);

    // manifesto remoto
    char murl[1024];
    _snprintf_s(murl, sizeof(murl), _TRUNCATE, "%smanifest.json", origin);
    char* rjs = NULL;
    size_t rlen = 0;
    int code = 0;
    Manifest remote;
    manifest_clear(&remote);
    char err[256] = {0};
    if (http_req(murl, "GET", NULL, 0, &rjs, &rlen, &code, err, sizeof(err)) && rjs) {
        manifest_from_json(rjs, rlen, &remote);
        res->manifest_ok = 1;
    } else if (code == 404) {
        res->manifest_ok = 1;          // origin vazio: primeiro sync
    } else {
        _snprintf_s(res->err, sizeof(res->err), _TRUNCATE, "manifesto remoto indisponivel (http=%d %s)", code, err);
    }
    free(rjs);

    // 1) UPLOAD: local que o remoto nao tem ou tem diferente
    for (int i = 0; i < local.n; i++) {
        int r = manifest_find(&remote, local.e[i].name);
        if (r >= 0 && !_stricmp(remote.e[r].sha, local.e[i].sha)) { res->unchanged++; continue; }
        char path[700], url[1024];
        _snprintf_s(path, sizeof(path), _TRUNCATE, "%s\\%s.luau", root, local.e[i].name);
        _snprintf_s(url, sizeof(url), _TRUNCATE, "%swaves/%s.luau", origin, local.e[i].name);
        char* data = NULL;
        size_t len = 0;
        if (!read_all(path, &data, &len)) { res->failed++; continue; }
        int c2 = 0;
        char e2[256] = {0};
        bool ok = http_req(url, "PUT", data, len, NULL, NULL, &c2, e2, sizeof(e2));
        free(data);
        if (ok) { res->uploaded++; manifest_set(&remote, local.e[i].name, local.e[i].sha); }
        else { res->failed++; }
    }

    // 2) DOWNLOAD: remoto que o local nao tem ou tem diferente
    for (int i = 0; i < remote.n; i++) {
        int l = manifest_find(&local, remote.e[i].name);
        if (l >= 0 && !_stricmp(local.e[l].sha, remote.e[i].sha)) continue;
        char url[1024], path[700];
        _snprintf_s(url, sizeof(url), _TRUNCATE, "%swaves/%s.luau", origin, remote.e[i].name);
        _snprintf_s(path, sizeof(path), _TRUNCATE, "%s\\%s.luau", root, remote.e[i].name);
        char* data = NULL;
        size_t len = 0;
        int c2 = 0;
        char e2[256] = {0};
        if (http_req(url, "GET", NULL, 0, &data, &len, &c2, e2, sizeof(e2)) && data) {
            // verifica contra o sha do manifesto ANTES de gravar
            char sha[65] = {0};
            cloud_sha256(data, len, sha);
            if (!_stricmp(sha, remote.e[i].sha)) {
                if (write_all(path, data, len)) { res->downloaded++; manifest_set(&local, remote.e[i].name, sha); }
                else res->failed++;
            } else {
                res->failed++;         // blob divergente do manifesto: nao grava
            }
            free(data);
        } else {
            res->failed++;
        }
    }

    // 3) manifesto publicado (o origin passa a conhecer o estado consolidado)
    if (res->manifest_ok) {
        std::string mj = manifest_to_json(&local);
        char mput[1024];
        _snprintf_s(mput, sizeof(mput), _TRUNCATE, "%smanifest.json", origin);
        int c3 = 0;
        char e3[256] = {0};
        http_req(mput, "PUT", mj.data(), mj.size(), NULL, NULL, &c3, e3, sizeof(e3));
    }

    if (logbuf && logcap) {
        _snprintf_s(logbuf, logcap, _TRUNCATE,
                    "CLOUD_SYNC: %d waves uploaded, %d wave downloaded, integrity=%s (unchanged=%d failed=%d manifest_ok=%d)",
                    res->uploaded, res->downloaded, res->manifest_ok ? "OK" : "FAIL",
                    res->unchanged, res->failed, res->manifest_ok);
    }
    return res->failed == 0 ? 0 : 1;
}

// ---------------- v1.5: sync ASSINCRONO ----------------
// O chamador (script Lua, game thread) nao pode ficar parado esperando HTTP. O job roda numa thread
// propria e publica o resultado por estado: 0 = idle, 1 = rodando, 2 = concluido.
// Um job por vez (segundo sync com um em andamento devolve BUSY, nao enfileira).
struct CloudJob {
    volatile LONG state;
    CloudResult   res;
    char          log[512];
    char          root[512];
    char          origin[512];
    HANDLE        thread;
    DWORD         started_ms;
};

static CloudJob g_job = { 0, {0,0,0,0,0,{0}}, {0}, {0}, {0}, NULL, 0 };

static DWORD WINAPI cloud_job_thread(LPVOID arg) {
    CloudJob* j = (CloudJob*)arg;
    CloudResult res;
    char line[512];
    cloud_sync(j->root, j->origin, &res, line, sizeof(line));
    memcpy(&j->res, &res, sizeof(res));
    strncpy_s(j->log, sizeof(j->log), line, _TRUNCATE);
    InterlockedExchange(&j->state, 2);
    return 0;
}

int cloud_sync_async(const char* root, const char* origin) {
    if (InterlockedCompareExchange(&g_job.state, 1, 0) != 0) return 1;   // BUSY
    strncpy_s(g_job.root, sizeof(g_job.root), root ? root : "C:\\hv\\waves", _TRUNCATE);
    strncpy_s(g_job.origin, sizeof(g_job.origin), origin ? origin : "http://127.0.0.1:8796/", _TRUNCATE);
    memset(&g_job.res, 0, sizeof(g_job.res));
    g_job.log[0] = 0;
    g_job.started_ms = GetTickCount();
    if (g_job.thread) { CloseHandle(g_job.thread); g_job.thread = NULL; }
    g_job.thread = CreateThread(NULL, 0, cloud_job_thread, &g_job, 0, NULL);
    if (!g_job.thread) { InterlockedExchange(&g_job.state, 0); return 2; }
    return 0;
}

int cloud_job_state() { return (int)InterlockedCompareExchange(&g_job.state, g_job.state, g_job.state); }

int cloud_job_snapshot(CloudResult* out, char* log, size_t logcap) {
    int st = g_job.state;
    if (out) memcpy(out, &g_job.res, sizeof(*out));
    if (log && logcap) strncpy_s(log, logcap, g_job.log, _TRUNCATE);
    return st;
}

} // namespace rbx