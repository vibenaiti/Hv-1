// rbx_update.cpp — Auto-Update do hv-1 v1.6 ("Self-Healing"): delta por chunk + integrity swap.
//
// Protocolo (formato de LINHAS, nao JSON — o manifesto tem 1 hash por chunk e um parser de 20 linhas
// e' menos codigo e menos risco que um parser de JSON para 500 hashes):
//
//   GET <origin>update/manifest.txt
//     version=1.6
//     sha256=<sha do binario INTEIRO>
//     size=<bytes>
//     chunk=4096
//     c0=<sha do chunk 0>
//     c1=<sha do chunk 1>
//     ...
//   GET <origin>update/chunk/<i>      (so' para os chunks que DIVERGEM do binario local — o delta)
//
// Regras medidas/decididas:
//   - o binario em execucao NAO pode ser substituido no lugar (Windows trava a imagem mapeada): o
//     updater grava `<exe>.new` + verifica o sha do arquivo MONTADO, e o swap acontece na PROXIMA
//     execucao (`--apply-update`, que renomeia self -> .old e .new -> self). E' o que "substitui na
//     proxima execucao" significa de verdade.
//   - integrity swap: o arquivo montado so' e' aceito se o sha256 do TODO bater com o manifesto.
//     Um chunk corrompido invalida o conjunto e nada e' escrito.
//   - bulk transfer (todos os chunks) e' o caso degenerado de um delta grande; o log diz quantos
//     chunks foram baixados e quantos bytes isso custou.
#include "rbx_update.h"

#include <windows.h>
#include <winhttp.h>
#include <bcrypt.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

#pragma comment(lib, "winhttp.lib")
#pragma comment(lib, "bcrypt.lib")

namespace rbx {

static bool up_sha256(const void* data, size_t n, char out[65]) {
    out[0] = 0;
    BCRYPT_ALG_HANDLE alg = NULL;
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, NULL, 0) < 0) return false;
    BCRYPT_HASH_HANDLE h = NULL;
    bool ok = false;
    if (BCryptCreateHash(alg, &h, NULL, 0, NULL, 0, 0) >= 0) {
        unsigned char d[32];
        if (BCryptHashData(h, (PUCHAR)data, (ULONG)n, 0) >= 0 && BCryptFinishHash(h, d, sizeof(d), 0) >= 0) {
            for (int i = 0; i < 32; i++) _snprintf_s(out + i * 2, 3, _TRUNCATE, "%02x", d[i]);
            ok = true;
        }
        BCryptDestroyHash(h);
    }
    BCryptCloseAlgorithmProvider(alg, 0);
    return ok;
}

static bool read_all(const char* path, unsigned char** out, size_t* len) {
    HANDLE f = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) return false;
    DWORD sz = GetFileSize(f, NULL);
    if (sz == INVALID_FILE_SIZE || sz == 0) { CloseHandle(f); return false; }
    unsigned char* b = (unsigned char*)malloc(sz);
    if (!b) { CloseHandle(f); return false; }
    DWORD rd = 0, total = 0;
    while (total < sz && ReadFile(f, b + total, sz - total, &rd, NULL) && rd > 0) total += rd;
    CloseHandle(f);
    *out = b; *len = total;
    return total == sz;
}

static bool write_file(const char* path, const unsigned char* data, size_t len) {
    HANDLE f = CreateFileA(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) return false;
    DWORD wr = 0;
    BOOL ok = WriteFile(f, data, (DWORD)len, &wr, NULL);
    CloseHandle(f);
    return ok && wr == len;
}

// GET simples para memoria
static bool up_get(const char* url, unsigned char** out, size_t* len, int* code, char* err, size_t errcap) {
    if (out) *out = NULL;
    if (len) *len = 0;
    if (code) *code = 0;
    wchar_t wurl[2048];
    if (!MultiByteToWideChar(CP_UTF8, 0, url, -1, wurl, 2048)) { if (err) _snprintf_s(err, errcap, _TRUNCATE, "url invalida"); return false; }
    URL_COMPONENTS uc;
    memset(&uc, 0, sizeof(uc));
    uc.dwStructSize = sizeof(uc);
    wchar_t host[256] = {0}, path[1600] = {0};
    uc.lpszHostName = host; uc.dwHostNameLength = 255;
    uc.lpszUrlPath = path; uc.dwUrlPathLength = 1599;
    if (!WinHttpCrackUrl(wurl, 0, 0, &uc)) { if (err) _snprintf_s(err, errcap, _TRUNCATE, "url nao reconhecida"); return false; }

    HINTERNET hs = WinHttpOpen(L"HV-1-updater/1.6", WINHTTP_ACCESS_TYPE_NO_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!hs) { if (err) _snprintf_s(err, errcap, _TRUNCATE, "WinHttpOpen falhou"); return false; }
    WinHttpSetTimeouts(hs, 3000, 3000, 3000, 8000);
    HINTERNET hc = WinHttpConnect(hs, host, uc.nPort, 0);
    HINTERNET hr = hc ? WinHttpOpenRequest(hc, L"GET", path[0] ? path : L"/", NULL, WINHTTP_NO_REFERER,
                                           WINHTTP_DEFAULT_ACCEPT_TYPES,
                                           (uc.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0) : NULL;
    bool ok = false;
    if (hr && WinHttpSendRequest(hr, WINHTTP_NO_ADDITIONAL_HEADERS, 0, NULL, 0, 0, 0) && WinHttpReceiveResponse(hr, NULL)) {
        DWORD c = 0, sz = sizeof(c);
        WinHttpQueryHeaders(hr, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &c, &sz, WINHTTP_NO_HEADER_INDEX);
        if (code) *code = (int)c;
        size_t cap = 64 * 1024 * 1024, total = 0;
        unsigned char* buf = (unsigned char*)malloc(cap);
        if (buf) {
            for (;;) {
                DWORD got = 0;
                if (!WinHttpReadData(hr, buf + total, (DWORD)(cap - total), &got) || got == 0) break;
                total += got;
                if (total >= cap) break;
            }
            ok = (c == 200);
            if (ok) { *out = buf; *len = total; }
            else free(buf);
        }
    } else if (err) {
        _snprintf_s(err, errcap, _TRUNCATE, "requisicao falhou (err=%lu)", GetLastError());
    }
    if (hr) WinHttpCloseHandle(hr);
    if (hc) WinHttpCloseHandle(hc);
    WinHttpCloseHandle(hs);
    return ok;
}

// ---------------- manifesto ----------------
static bool manifest_parse(const char* txt, size_t len, UpdateManifest* m) {
    memset(m, 0, sizeof(*m));
    const char* p = txt;
    const char* end = txt + len;
    while (p < end) {
        const char* eol = p;
        while (eol < end && *eol != '\n' && *eol != '\r') eol++;
        std::string line(p, (size_t)(eol - p));
        p = eol;
        while (p < end && (*p == '\n' || *p == '\r')) p++;
        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string k = line.substr(0, eq), v = line.substr(eq + 1);
        if (k == "version")      strncpy_s(m->version, sizeof(m->version), v.c_str(), _TRUNCATE);
        else if (k == "sha256")  strncpy_s(m->sha, sizeof(m->sha), v.c_str(), _TRUNCATE);
        else if (k == "size")    m->size = _strtoui64(v.c_str(), NULL, 10);
        else if (k == "chunk")   m->chunk_size = atoi(v.c_str());
        else if (k.size() > 1 && k[0] == 'c' && isdigit((unsigned char)k[1])) {
            int idx = atoi(k.c_str() + 1);
            if (idx >= 0 && idx < UP_MAX_CHUNKS) {
                strncpy_s(m->chunk_sha[idx], sizeof(m->chunk_sha[idx]), v.c_str(), _TRUNCATE);
                if (idx + 1 > m->nchunks) m->nchunks = idx + 1;
            }
        }
    }
    return m->sha[0] && m->size > 0 && m->chunk_size >= 512 && m->nchunks > 0;
}

int update_manifest_fetch(const char* origin, UpdateManifest* m, char* err, size_t errcap) {
    char url[1024];
    _snprintf_s(url, sizeof(url), _TRUNCATE, "%supdate/manifest.txt", origin);
    unsigned char* body = NULL;
    size_t blen = 0;
    int code = 0;
    if (!up_get(url, &body, &blen, &code, err, errcap)) {
        if (err && !err[0]) _snprintf_s(err, errcap, _TRUNCATE, "manifesto indisponivel (http=%d)", code);
        free(body);
        return -1;
    }
    bool ok = manifest_parse((const char*)body, blen, m);
    free(body);
    if (!ok) { if (err) _snprintf_s(err, errcap, _TRUNCATE, "manifesto invalido"); return -2; }
    return 0;
}

// ---------------- check (delta) ----------------
int update_check(const char* self_path, const char* origin, int dry_run, UpdateCheck* res, char* log, size_t logcap) {
    memset(res, 0, sizeof(*res));
    if (log && logcap) log[0] = 0;
    strncpy_s(res->origin, sizeof(res->origin), origin ? origin : "", _TRUNCATE);

    UpdateManifest m;
    char err[256] = {0};
    if (update_manifest_fetch(origin, &m, err, sizeof(err)) != 0) {
        _snprintf_s(res->err, sizeof(res->err), _TRUNCATE, "%s", err[0] ? err : "UPDATE_NO_MANIFEST");
        if (log) _snprintf_s(log, logcap, _TRUNCATE, "UPDATE_FAIL: %s", res->err);
        return -1;
    }
    strncpy_s(res->version, sizeof(res->version), m.version, _TRUNCATE);
    strncpy_s(res->expected_sha, sizeof(res->expected_sha), m.sha, _TRUNCATE);
    res->total_size = m.size;

    // binario local
    unsigned char* cur = NULL;
    size_t curlen = 0;
    if (!read_all(self_path, &cur, &curlen)) {
        _snprintf_s(res->err, sizeof(res->err), _TRUNCATE, "nao foi possivel ler %s", self_path);
        if (log) _snprintf_s(log, logcap, _TRUNCATE, "UPDATE_FAIL: %s", res->err);
        return -1;
    }
    char cursha[65] = {0};
    up_sha256(cur, curlen, cursha);
    strncpy_s(res->local_sha, sizeof(res->local_sha), cursha, _TRUNCATE);
    res->local_size = (unsigned long long)curlen;

    if (!_stricmp(cursha, m.sha)) {
        free(cur);
        _snprintf_s(log ? log : err, log ? logcap : sizeof(err), _TRUNCATE,
                    "UPDATE_OK: %s -> %s ja' aplicado (integrity=OK, delta=0B)", res->version, res->version);
        res->up_to_date = 1;
        return 0;
    }

    // monta o novo arquivo chunk a chunk; baixa SO' o que diverge
    unsigned char* neu = (unsigned char*)malloc(m.size);
    if (!neu) { free(cur); _snprintf_s(res->err, sizeof(res->err), _TRUNCATE, "sem memoria"); return -1; }
    memset(neu, 0, m.size);
    size_t copiavel = curlen < m.size ? curlen : m.size;
    memcpy(neu, cur, copiavel);
    free(cur);

    int diffs = 0;
    for (int i = 0; i < m.nchunks; i++) {
        size_t off = (size_t)i * (size_t)m.chunk_size;
        if (off >= m.size) break;
        size_t len = m.size - off;
        if (len > (size_t)m.chunk_size) len = (size_t)m.chunk_size;

        char local_sha[65] = {0};
        if (off < copiavel) {
            size_t L = len;
            if (off + L > copiavel) L = copiavel - off;
            up_sha256(neu + off, L, local_sha);
        }
        if (local_sha[0] && !_stricmp(local_sha, m.chunk_sha[i])) { res->chunks_same++; continue; }

        char curl[1024];
        _snprintf_s(curl, sizeof(curl), _TRUNCATE, "%supdate/chunk/%d", origin, i);
        unsigned char* cb = NULL;
        size_t cl = 0;
        int code = 0;
        char e2[256] = {0};
        if (!up_get(curl, &cb, &cl, &code, e2, sizeof(e2)) || cl != len) {
            free(cb); free(neu);
            _snprintf_s(res->err, sizeof(res->err), _TRUNCATE, "chunk %d falhou (http=%d %s)", i, code, e2);
            if (log) _snprintf_s(log, logcap, _TRUNCATE, "UPDATE_FAIL: %s", res->err);
            return -1;
        }
        char csha[65] = {0};
        up_sha256(cb, cl, csha);
        if (_stricmp(csha, m.chunk_sha[i])) {           // chunk corrompido no transporte: nada e' escrito
            free(cb); free(neu);
            _snprintf_s(res->err, sizeof(res->err), _TRUNCATE, "chunk %d com sha divergente", i);
            if (log) _snprintf_s(log, logcap, _TRUNCATE, "SECURITY_VIOLATION: UPDATE_INTEGRITY_FAILED (chunk %d)", i);
            return -2;
        }
        memcpy(neu + off, cb, cl);
        free(cb);
        res->delta_bytes += cl;
        diffs++;
    }
    res->chunks_changed = diffs;

    // integrity do arquivo MONTADO: so' grava se o sha do todo bater
    char newsha[65] = {0};
    up_sha256(neu, m.size, newsha);
    if (_stricmp(newsha, m.sha)) {
        free(neu);
        _snprintf_s(res->err, sizeof(res->err), _TRUNCATE, "sha do arquivo montado diverge do manifesto");
        if (log) _snprintf_s(log, logcap, _TRUNCATE,
                             "SECURITY_VIOLATION: UPDATE_INTEGRITY_FAILED (montado=%s esperado=%s)", newsha, m.sha);
        return -3;
    }

    if (dry_run) {
        // "check" VERIFICA e nao escreve: deixar um .new para tras faria o proximo start trocar o
        // binario por causa de um comando que so' queria saber se ha update (medido: um check do host
        // contra um manifesto de outra build montaria um binario de OUTRA ferramenta).
        free(neu);
        res->up_to_date = 0;
        _snprintf_s(log ? log : err, log ? logcap : sizeof(err), _TRUNCATE,
                    "UPDATE_OK: -> %s, delta=%lluKB, integrity=OK (dry-run: nada escrito, %d/%d chunks baixados)",
                    res->version, res->delta_bytes / 1024, res->chunks_changed, m.nchunks);
        return 0;
    }
    char newpath[600];
    _snprintf_s(newpath, sizeof(newpath), _TRUNCATE, "%s.new", self_path);
    if (!write_file(newpath, neu, m.size)) {
        free(neu);
        _snprintf_s(res->err, sizeof(res->err), _TRUNCATE, "nao foi possivel gravar %s", newpath);
        if (log) _snprintf_s(log, logcap, _TRUNCATE, "UPDATE_FAIL: %s", res->err);
        return -1;
    }
    free(neu);
    strncpy_s(res->staged_path, sizeof(res->staged_path), newpath, _TRUNCATE);
    res->written = 1;

    _snprintf_s(log ? log : err, log ? logcap : sizeof(err), _TRUNCATE,
                "UPDATE_OK: -> %s, delta=%lluKB, integrity=OK (chunks=%d/%d baixados, total=%llu B)",
                res->version, res->delta_bytes / 1024, res->chunks_changed, m.nchunks, res->total_size);
    return 0;
}

// ---------------- apply (swap na proxima execucao) ----------------
int update_apply(const char* self_path, char* log, size_t logcap) {
    char newpath[600], oldpath[600];
    _snprintf_s(newpath, sizeof(newpath), _TRUNCATE, "%s.new", self_path);
    _snprintf_s(oldpath, sizeof(oldpath), _TRUNCATE, "%s.old", self_path);

    unsigned char* nb = NULL;
    size_t nlen = 0;
    if (!read_all(newpath, &nb, &nlen)) {
        if (log) _snprintf_s(log, logcap, _TRUNCATE, "UPDATE_APPLY: nada em %s", newpath);
        return 1;
    }
    char sha[65] = {0};
    up_sha256(nb, nlen, sha);
    free(nb);

    // 1) self -> .old  (renomear a imagem EM EXECUCAO e' permitido no Windows; substituir nao)
    DeleteFileA(oldpath);
    if (!MoveFileExA(self_path, oldpath, MOVEFILE_REPLACE_EXISTING)) {
        if (log) _snprintf_s(log, logcap, _TRUNCATE, "UPDATE_APPLY_FAIL: rename self err=%lu", GetLastError());
        return -1;
    }
    // 2) .new -> self
    if (!MoveFileExA(newpath, self_path, MOVEFILE_REPLACE_EXISTING)) {
        MoveFileExA(oldpath, self_path, MOVEFILE_REPLACE_EXISTING);   // rollback
        if (log) _snprintf_s(log, logcap, _TRUNCATE, "UPDATE_APPLY_FAIL: rename new err=%lu (rollback feito)", GetLastError());
        return -1;
    }
    // 3) .old e' deixado para o proximo start limpar (o arquivo ainda pode estar mapeado)
    if (log) _snprintf_s(log, logcap, _TRUNCATE,
                         "UPDATE_APPLY: swap concluido (sha=%s, %llu B); .old sera' removido no proximo start", sha, (unsigned long long)nlen);
    return 0;
}

int update_pending(const char* self_path, char* staged, size_t cap) {
    char newpath[600];
    _snprintf_s(newpath, sizeof(newpath), _TRUNCATE, "%s.new", self_path);
    DWORD a = GetFileAttributesA(newpath);
    if (a == INVALID_FILE_ATTRIBUTES) return 0;
    if (staged && cap) strncpy_s(staged, cap, newpath, _TRUNCATE);
    return 1;
}

// limpeza pos-swap: o .old desta mesma execucao (a imagem antiga) pode sair agora
void update_cleanup_old(const char* self_path, char* log, size_t logcap) {
    char oldpath[600];
    _snprintf_s(oldpath, sizeof(oldpath), _TRUNCATE, "%s.old", self_path);
    if (GetFileAttributesA(oldpath) != INVALID_FILE_ATTRIBUTES) {
        if (DeleteFileA(oldpath)) {
            if (log) _snprintf_s(log, logcap, _TRUNCATE, "UPDATE_CLEANUP: %s removido", oldpath);
        }
    }
}

} // namespace rbx