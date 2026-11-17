// rbx_integrity.cpp — Integrity Verifier do hv-1 v1.3 ("Anti-Tamper").
//
// Calcula o SHA256 do PROPRIO binario em tempo de execucao e compara com o baseline gravado no
// momento da build (sidecar JSON). Divergencia = SECURITY_VIOLATION e recusa de execucao.
//
// ALCANCE (declarado, nao maquiado): isto detecta TAMPERING EM DISCO — o arquivo foi alterado depois
// da build. Nao detecta patch em MEMORIA de um processo ja rodando: quem consegue escrever na imagem
// pode desviar a checagem antes dela rodar. Contra isso existem as outras camadas (escrita alinhada a
// pagina, DR/VEH, ledger de veredito), e nenhuma delas se chama "imune" por acaso: o nome honesto e'
// "detecta o caso declarado e falha fechado".
//
// Formato do sidecar (C:\hv\hv1_baseline.json):
//   { "binary": "mo-rbx-host.exe", "sha256": "<64 hex>", "built": "2026-11-17T18:00:00" }
#include "rbx_core.h"

#include <windows.h>
#include <bcrypt.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#pragma comment(lib, "bcrypt.lib")

namespace rbx {

#define INTEGRITY_DEFAULT_BASELINE "C:\\hv\\hv1_baseline.json"
#define INTEGRITY_MAX_IMAGE        (64u * 1024u * 1024u)

static const char* baseline_path() {
    static char p[512] = "";
    if (!p[0]) {
        DWORD n = GetEnvironmentVariableA("HV1_BASELINE", p, (DWORD)sizeof(p));
        if (n == 0 || n >= sizeof(p)) strncpy_s(p, sizeof(p), INTEGRITY_DEFAULT_BASELINE, _TRUNCATE);
    }
    return p;
}

// caminho do executavel em execucao (fonte de verdade: GetModuleFileNameA, nao argv[0])
static bool self_path(char* out, size_t cap) {
    DWORD n = GetModuleFileNameA(NULL, out, (DWORD)cap);
    if (n == 0 || n >= cap) { out[0] = 0; return false; }
    return true;
}

// SHA256 de um arquivo por streaming (nao carrega o binario inteiro de uma vez)
static int sha256_file(const char* path, char out[65], char* err, size_t errcap) {
    out[0] = 0;
    HANDLE f = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) {
        if (err) _snprintf_s(err, errcap, _TRUNCATE, "nao foi possivel abrir %s (err=%lu)", path, GetLastError());
        return -1;
    }
    BCRYPT_ALG_HANDLE alg = NULL;
    BCRYPT_HASH_HANDLE h = NULL;
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, NULL, 0) < 0) {
        CloseHandle(f);
        if (err) _snprintf_s(err, errcap, _TRUNCATE, "BCryptOpenAlgorithmProvider falhou");
        return -1;
    }
    int rc = -1;
    if (BCryptCreateHash(alg, &h, NULL, 0, NULL, 0, 0) >= 0) {
        unsigned char buf[64 * 1024];
        DWORD rd = 0;
        bool ok = true;
        unsigned long long total = 0;
        while (ReadFile(f, buf, sizeof(buf), &rd, NULL) && rd > 0) {
            total += rd;
            if (total > INTEGRITY_MAX_IMAGE) { ok = false; break; }
            if (BCryptHashData(h, buf, rd, 0) < 0) { ok = false; break; }
        }
        unsigned char d[32];
        if (ok && BCryptFinishHash(h, d, sizeof(d), 0) >= 0) {
            for (int i = 0; i < 32; i++) _snprintf_s(out + i * 2, 3, _TRUNCATE, "%02x", d[i]);
            rc = 0;
        }
        BCryptDestroyHash(h);
    } else if (err) {
        _snprintf_s(err, errcap, _TRUNCATE, "BCryptCreateHash falhou");
    }
    BCryptCloseAlgorithmProvider(alg, 0);
    CloseHandle(f);
    return rc;
}

// Sidecar = JSON-LINES: uma entrada por binario do produto.
//   {"binary":"mo-rbx-host.exe","sha256":"...","built":"..."}
//   {"binary":"mo-rbx-ui.exe","sha256":"...","built":"..."}
// Cada binario procura a entrada do SEU nome. Sidecar de um binario so' (ou ausente) = sem baseline
// para o outro — e' o que impede o painel de aceitar o hash do CLI (medido: com baseline unico o
// painel recusava a si mesmo).
static bool read_baseline_for(const char* me, const char* path, char sha[65], char built[64]) {
    if (sha) sha[0] = 0;
    if (built) built[0] = 0;
    if (!me || !me[0]) return false;
    FILE* f = NULL;
    if (fopen_s(&f, path, "rb") != 0 || !f) return false;

    char want[192];
    _snprintf_s(want, sizeof(want), _TRUNCATE, "\"binary\":\"%s\"", me);
    char want2[192];
    _snprintf_s(want2, sizeof(want2), _TRUNCATE, "\"binary\": \"%s\"", me);

    char line[1024];
    bool found = false;
    while (!found && fgets(line, sizeof(line), f)) {
        if (!strstr(line, want) && !strstr(line, want2)) continue;
        const char* p = strstr(line, "\"sha256\"");
        if (!p) continue;
        p = strchr(p, ':');
        if (!p) continue;
        p++;
        while (*p == ' ' || *p == '\t') p++;
        if (*p != '"') continue;
        p++;
        const char* e = strchr(p, '"');
        if (!e) continue;
        size_t len = (size_t)(e - p);
        if (len > 64) len = 64;
        if (sha) { memcpy(sha, p, len); sha[len] = 0; for (char* q = sha; *q; q++) *q = (char)tolower((unsigned char)*q); }

        const char* b = strstr(line, "\"built\"");
        if (b && built) {
            b = strchr(b, ':');
            if (b) {
                b++;
                while (*b == ' ' || *b == '\t') b++;
                if (*b == '"') {
                    b++;
                    const char* be = strchr(b, '"');
                    if (be) {
                        size_t bl = (size_t)(be - b);
                        if (bl > 62) bl = 62;
                        memcpy(built, b, bl);
                        built[bl] = 0;
                    }
                }
            }
        }
        found = true;
    }
    fclose(f);
    return found && sha && sha[0];
}

// Resultado estruturado para o laudo e para o gate.
struct IntegrityResult {
    int  status;        // 0 = ok | 1 = baseline ausente | 2 = mismatch | -1 = erro de IO/hash
    char self_path[512];
    char self_sha[65];
    char base_sha[65];
    char base_bin[128];
    char base_built[64];
    char baseline[512];
    char err[256];
};

static void integrity_run(IntegrityResult* r) {
    memset(r, 0, sizeof(*r));
    strncpy_s(r->baseline, sizeof(r->baseline), baseline_path(), _TRUNCATE);
    if (!self_path(r->self_path, sizeof(r->self_path))) {
        r->status = -1;
        _snprintf_s(r->err, sizeof(r->err), _TRUNCATE, "GetModuleFileName falhou (err=%lu)", GetLastError());
        return;
    }
    if (sha256_file(r->self_path, r->self_sha, r->err, sizeof(r->err)) != 0) { r->status = -1; return; }
    const char* selfbase = strrchr(r->self_path, '\\');
    const char* selfbase2 = strrchr(r->self_path, '/');
    if (selfbase2 && (!selfbase || selfbase2 > selfbase)) selfbase = selfbase2;
    selfbase = selfbase ? selfbase + 1 : r->self_path;
    char bsha[65], bbuilt[64];
    if (!read_baseline_for(selfbase, r->baseline, bsha, bbuilt)) {
        r->status = 1;
        _snprintf_s(r->err, sizeof(r->err), _TRUNCATE, "sem entrada para '%s' em %s", selfbase, r->baseline);
        return;
    }
    strncpy_s(r->base_sha, sizeof(r->base_sha), bsha, _TRUNCATE);
    strncpy_s(r->base_bin, sizeof(r->base_bin), selfbase, _TRUNCATE);
    strncpy_s(r->base_built, sizeof(r->base_built), bbuilt, _TRUNCATE);
    r->status = (_stricmp(bsha, r->self_sha) == 0) ? 0 : 2;
}

// Grava/atualiza a entrada de UM arquivo (o proprio exe por padrao; ou outro binario do produto,
// ex.: o painel, que nao tem CLI para se auto-registrar).
int integrity_write_baseline_for(const char* target, const char* path_opt);
int integrity_write_baseline_for(const char* target, const char* path_opt) {
    IntegrityResult r;
    memset(&r, 0, sizeof(r));
    const char* out = path_opt ? path_opt : baseline_path();
    char self[512], sha[65], err[256] = {0};
    if (target && target[0]) strncpy_s(self, sizeof(self), target, _TRUNCATE);
    else if (!self_path(self, sizeof(self))) return -1;
    if (sha256_file(self, sha, err, sizeof(err)) != 0) return -2;

    // separador pode ser '\\' ou '/': um caminho em '/' (como o gate passa) virava nome de entrada
    // com o caminho INTEIRO e o binario depois nao achava a propria entrada (medido).
    const char* bs = strrchr(self, '\\');
    const char* fs = strrchr(self, '/');
    const char* base = self;
    if (bs) base = bs + 1;
    if (fs && fs + 1 > base) base = fs + 1;

    char stamp[32];
    time_t t = time(NULL);
    struct tm tmv;
    gmtime_s(&tmv, &t);
    strftime(stamp, sizeof(stamp), "%Y-%m-%dT%H:%M:%SZ", &tmv);

    // upsert: le as linhas existentes, descarta a MINHA e regrava (preserva a do outro binario)
    char kept[8192] = {0};
    FILE* rf = NULL;
    if (fopen_s(&rf, out, "rb") == 0 && rf) {
        char line[1024];
        char want[192];
        _snprintf_s(want, sizeof(want), _TRUNCATE, "\"binary\":\"%s\"", base);
        char want2[192];
        _snprintf_s(want2, sizeof(want2), _TRUNCATE, "\"binary\": \"%s\"", base);
        while (fgets(line, sizeof(line), rf)) {
            if (strstr(line, want) || strstr(line, want2)) continue;
            if (line[0] == '{' && strlen(kept) + strlen(line) + 2 < sizeof(kept)) {
                strncat_s(kept, sizeof(kept), line, _TRUNCATE);
                if (line[strlen(line) - 1] != '\n') strncat_s(kept, sizeof(kept), "\n", _TRUNCATE);
            }
        }
        fclose(rf);
    }
    FILE* f = NULL;
    if (fopen_s(&f, out, "wb") != 0 || !f) return -3;
    if (kept[0]) fputs(kept, f);
    fprintf(f, "{\"binary\":\"%s\",\"sha256\":\"%s\",\"built\":\"%s\"}\n", base, sha, stamp);
    fclose(f);
    return 0;
}

static const char* integrity_verdict(char* out, size_t cap);

// 1 = baseline confere. Preenche `why` com o veredito (mesmo quando falha).
int integrity_self_ok(char* why, size_t cap) {
    IntegrityResult r;
    integrity_run(&r);
    if (why) integrity_verdict(why, cap);
    return r.status == 0 ? 1 : 0;
}

int integrity_write_baseline(const char* path_opt) { return integrity_write_baseline_for(NULL, path_opt); }

// veredito em texto (uma linha) — o formato que o gate e o log usam
const char* integrity_verdict(char* out, size_t cap) {
    IntegrityResult r;
    integrity_run(&r);
    switch (r.status) {
        case 0:
            _snprintf_s(out, cap, _TRUNCATE, "SECURITY_OK: INTEGRITY_VERIFIED (%s sha256=%s)",
                        r.base_bin[0] ? r.base_bin : "?", r.self_sha);
            break;
        case 2:
            _snprintf_s(out, cap, _TRUNCATE,
                        "SECURITY_VIOLATION: INTEGRITY_CHECK_FAILED (baseline mismatch: esperado=%s obtido=%s)",
                        r.base_sha, r.self_sha);
            break;
        case 1:
            _snprintf_s(out, cap, _TRUNCATE, "SECURITY_VIOLATION: INTEGRITY_NO_BASELINE (%s)", r.baseline);
            break;
        default:
            _snprintf_s(out, cap, _TRUNCATE, "SECURITY_VIOLATION: INTEGRITY_IO_ERROR (%s)", r.err);
            break;
    }
    return out;
}

// ---------------- API Luau ----------------
static int l_int_status(lua_State* L) {
    IntegrityResult r;
    integrity_run(&r);
    lua_newtable(L);
    lua_pushstring(L, "ok");         lua_pushboolean(L, r.status == 0);            lua_settable(L, -3);
    lua_pushstring(L, "status");     lua_pushinteger(L, r.status);                  lua_settable(L, -3);
    lua_pushstring(L, "binary");     lua_pushstring(L, r.self_path);                lua_settable(L, -3);
    lua_pushstring(L, "sha256");     lua_pushstring(L, r.self_sha);                 lua_settable(L, -3);
    lua_pushstring(L, "baseline");   lua_pushstring(L, r.baseline);                 lua_settable(L, -3);
    lua_pushstring(L, "baseline_sha256"); lua_pushstring(L, r.base_sha);            lua_settable(L, -3);
    lua_pushstring(L, "baseline_binary"); lua_pushstring(L, r.base_bin);            lua_settable(L, -3);
    lua_pushstring(L, "baseline_built");  lua_pushstring(L, r.base_built);          lua_settable(L, -3);
    lua_pushstring(L, "error");      lua_pushstring(L, r.err);                      lua_settable(L, -3);
    char v[512];
    lua_pushstring(L, "verdict");    lua_pushstring(L, integrity_verdict(v, sizeof(v))); lua_settable(L, -3);
    return 1;
}

// verify(): devolve ok + veredito; NAO recusa (quem recusa e' o main antes de executar script)
static int l_int_verify(lua_State* L) {
    IntegrityResult r;
    integrity_run(&r);
    char v[512];
    integrity_verdict(v, sizeof(v));
    lua_pushboolean(L, r.status == 0);
    lua_pushstring(L, v);
    return 2;
}

void register_integrity(lua_State* L) {
    lua_getglobal(L, "hv1");
    if (!lua_istable(L, -1)) { lua_pop(L, 1); lua_newtable(L); lua_pushvalue(L, -1); lua_setglobal(L, "hv1"); }
    lua_newtable(L);
    RBX_REG(L, "status", l_int_status);
    RBX_REG(L, "verify", l_int_verify);
    lua_setfield(L, -2, "integrity");
    lua_pop(L, 1);
}

} // namespace rbx