// hv2ctl_ops.cpp — primitivas forenses do HV-2 (needle/chain/valid/offsets/threads/protmap/tick/diff/snap).
// Chamado por hv2ctl.cpp quando o comando nao e' um dos livianos (status/probe/read/...).
//
// REGRAS EMBUTIDAS (custaram rotas inteiras):
//  1. Toda resposta carrega sessao {base, build, sid, dm, ts} — numero de outra sessao e' laudo errado.
//  2. Nenhum count=0 vale sem CONTROLE POSITIVO plantado (hv_valid --plant). Sem controle -> exit 5.
//  3. Verdito nomeado: 0=ok 3=sem_premissa 4=falso_positivo 5=instrumento_invalido.
//  4. Saida grande vai para arquivo; a linha JSON traz o caminho e um sample.
//
// Uso (resumo):
//   hv2ctl smap
//   hv2ctl protmap [--free] [--min-mb N]
//   hv2ctl needle <qword-hex|bytes-hex|texto> [--type qword|hex|str] [--max N] [--chunk N]
//                 [--max-bytes B] [--prot rw|rx|any] [--mem private|image|any] [--align N] [--tick ms]
//   hv2ctl chain <start> <+0xoff|*+0xoff|+0xoff:u32> ... [--tick ms]
//   hv2ctl valid <tstring|classname|proto|luatable|lua_state> <va> [--plant] [--k off] ...
//   hv2ctl offsets check OFF_A,OFF_B,... | offsets record NAME=VA [--note "..."] | offsets list
//   hv2ctl threads [--full] [--max N] [--stack-words N] [--tick ms]
//   hv2ctl tick [--ms N] [--dry]
//   hv2ctl snap [--file X] [--parts] [--max N]
//   hv2ctl diff --file X
//   hv2ctl restore --file X [--dry]
//   hv2ctl ts <va>            (= valid tstring)
//   hv2ctl dm                (probe minimo com envelope de sessao)
#include "rbx_core.h"
#include "rbx_offsets.h"

#include <windows.h>
#include <tlhelp32.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <stdlib.h>
#include <stdint.h>
#include <math.h>
#include <time.h>
#include <string>
#include <vector>
#include <algorithm>

#define OPS_UNHANDLED (-1000000)
#define V_OK 0
#define V_NOPREMISE 3
#define V_FALSEPOS 4
#define V_BADINSTR 5

// ---------------------------------------------------------------- sink
struct Sink {
    std::string s;
    bool spill = false;
    std::string path;
    size_t limit = 48 * 1024;
    void put(const char* fmt, ...) {
        char tmp[4096];
        va_list ap; va_start(ap, fmt);
        int n = _vsnprintf_s(tmp, sizeof(tmp), _TRUNCATE, fmt, ap);
        va_end(ap);
        if (n > 0) s.append(tmp, (size_t)n);
    }
};

static void jesc(std::string& o, const char* in, size_t n) {
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)in[i];
        if (c == '"' || c == '\\') { o.push_back('\\'); o.push_back((char)c); }
        else if (c >= 32 && c < 127) o.push_back((char)c);
        else { char b[8]; _snprintf_s(b, sizeof(b), _TRUNCATE, "\\u%04X", c); o.append(b); }
    }
}

static std::string jstr(const char* in) {
    std::string o; if (in) jesc(o, in, strlen(in)); return o;
}

static std::string iso_now() {
    SYSTEMTIME st; GetLocalTime(&st);
    char b[40];
    _snprintf_s(b, sizeof(b), _TRUNCATE, "%04u-%02u-%02uT%02u:%02u:%02u",
                st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    return std::string(b);
}

// ---------------------------------------------------------------- processo alvo
struct Target {
    HANDLE h = NULL;
    uint32_t pid = 0;
    uint64_t base = 0;
    uint32_t image_size = 0;
    char build[128] = {0};
    char exe[MAX_PATH] = {0};
    uint32_t tds = 0;   // PE TimeDateStamp da imagem carregada
    unsigned long long start = 0;   // FILETIME de criacao: identifica a SESSAO
};

static Target g_t;

static bool pe_field(const unsigned char* mz, size_t n, uint32_t off, uint32_t* out) {
    if (n < off + 4) return false;
    memcpy(out, mz + off, 4);
    return true;
}

static bool target_open(Target* t, std::string* err) {
    if (t->h) return true;
    uint32_t pid = rbx::pid();
    if (!pid) { if (err) *err = "pid=0"; return false; }
    t->pid = pid;
    t->h = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ | PROCESS_VM_WRITE | PROCESS_VM_OPERATION, FALSE, pid);
    if (!t->h) { char b[128]; _snprintf_s(b, sizeof(b), _TRUNCATE, "OpenProcess err=%lu", GetLastError()); if (err) *err = b; return false; }
    t->base = rbx::base();
    // build id: ...\Versions\version-<hash>\RobloxPlayerBeta.exe
    char path[MAX_PATH] = {0}; DWORD n = sizeof(path);
    if (QueryFullProcessImageNameA(t->h, 0, path, &n)) {
        std::string p(path);
        size_t a = p.find_last_of("\\/");
        _snprintf_s(t->exe, sizeof(t->exe), _TRUNCATE, "%s", path);
        // O Fishstrap NAO usa ...\Versions\version-<hash>\: o caminho e' ...\Fishstrap\Versions\WindowsPlayer\.
        // Id de build confiavel e' o que o loader usa: PE TimeDateStamp + SizeOfImage (medidos abaixo).
        _snprintf_s(t->build, sizeof(t->build), _TRUNCATE, "pendente");
    } else {
        _snprintf_s(t->build, sizeof(t->build), _TRUNCATE, "desconhecida");
    }
    FILETIME c, e, k, u;
    if (GetProcessTimes(t->h, &c, &e, &k, &u))
        t->start = ((unsigned long long)c.dwHighDateTime << 32) | c.dwLowDateTime;
    unsigned char hdr[0x1000] = {0};
    SIZE_T got = 0;
    if (ReadProcessMemory(t->h, (LPCVOID)t->base, hdr, sizeof(hdr), &got) && got >= 0x100) {
        uint32_t lfanew = 0;
        if (pe_field(hdr, got, 0x3C, &lfanew) && lfanew + 0x60 < got) {
            uint32_t sizeimg = 0;
            if (pe_field(hdr, got, lfanew + 0x50, &sizeimg)) t->image_size = sizeimg;
            uint32_t tds = 0;
            if (pe_field(hdr, got, lfanew + 0x08, &tds)) {
                t->tds = tds;
                _snprintf_s(t->build, sizeof(t->build), _TRUNCATE, "pe-%08X-%u", tds, t->image_size);
            }
        }
    }
    return true;
}

static void emit_session(Sink* k) {
    std::string o;
    k->put(",\"sess\":{\"base\":\"0x%llX\",\"build\":\"", (unsigned long long)g_t.base);
    jesc(o, g_t.build, strlen(g_t.build)); k->put("%s", o.c_str());
    FILETIME nowft; GetSystemTimeAsFileTime(&nowft);
    unsigned long long now = ((unsigned long long)nowft.dwHighDateTime << 32) | nowft.dwLowDateTime;
    unsigned long long age = (g_t.start && now > g_t.start) ? (now - g_t.start) / 10000000ULL : 0;
    std::string ex; jesc(ex, g_t.exe, strlen(g_t.exe));
    k->put("\",\"exe\":\"%s\",\"sid\":\"%llX\",\"pid\":%u,\"dm\":\"0x%llX\",\"ts\":\"%s\",\"age_s\":%llu}",
           ex.c_str(), g_t.start, g_t.pid, (unsigned long long)rbx::datamodel_cached(), iso_now().c_str(), age);
}

// ------------------------------------------------ ancora persistente do DataModel (v1.65 #1)
// Defeito medido: cada tool MCP e' um processo novo; dm_cheap() refazia cadeia fixa/varredura ancorada
// (~220 ms p95) em TODA chamada. A ancora e' um ARQUIVO, nao um daemon: (a) nao deixa processo orfao;
// (b) qualquer consumidor (MCP/CLI/bancada) reusa; (c) cada leitura e' revalidada por pid+sid+build_hash
// + CONTEUDO (place_id lido do DM). Build novo ou sessao nova invalida na hora. Save atomico.
static std::string anchor_path() {
    const char* p = getenv("HV2_DM_ANCHOR");
    if (p && *p) return std::string(p);
    const char* r = getenv("HV_ROOT");
    return std::string(r && *r ? r : "C:\\hv") + "\\hv2mcp-dm-anchor.txt";
}

struct DmAnchor {
    bool existed = false;
    bool present = false;
    uint32_t pid = 0;
    unsigned long long sid = 0;
    char build[128] = {0};
    uint64_t dm = 0, place = 0, game = 0, ws = 0;
    char job[96] = {0}, srv[64] = {0};
    unsigned long long ts = 0;
    unsigned long long dhash = 0;   // v1.66: hash FNV-1a de campos estaveis do DM
    char reject[64] = "missing";
};

static uint64_t fnv1a64(const unsigned char* p, size_t n, uint64_t h) {
    for (size_t i = 0; i < n; i++) { h ^= (uint64_t)p[i]; h *= 1099511628211ULL; }
    return h;
}

// v1.66: hash do CONTEUDO do DM (vftable + job_id + server + workspace + place/game), nao so place_id.
// Detecta reuso/alteracao silenciosa do bloco; 0 = leitura indisponivel (nunca vira "hash valido").
static uint64_t dm_content_hash(uint64_t dm) {
    if (!rbx::is_ptr(dm)) return 0;
    unsigned char b[64];
    uint64_t h = 1469598103934665603ULL;
    if (!rbx::mem_read(dm, b, 8)) return 0;
    h = fnv1a64(b, 8, h);
    if (!rbx::mem_read(dm + OFF_DM_JOBID, b, 64)) return 0;
    h = fnv1a64(b, 64, h);
    if (!rbx::mem_read(dm + OFF_DM_SERVERIP, b, 64)) return 0;
    h = fnv1a64(b, 64, h);
    if (!rbx::mem_read(dm + OFF_DM_WORKSPACE, b, 8)) return 0;
    h = fnv1a64(b, 8, h);
    uint64_t place = rbx::r64(dm + OFF_DM_PLACEID);
    uint64_t game = rbx::r64(dm + OFF_DM_GAMEID);
    h = fnv1a64((const unsigned char*)&place, 8, h);
    h = fnv1a64((const unsigned char*)&game, 8, h);
    return h ? h : 1;
}

static void anchor_save(uint64_t dm);   // proto: anchor_valid renova a idade regravando

static bool anchor_load(DmAnchor* a) {
    *a = DmAnchor();
    FILE* f = NULL;
    if (fopen_s(&f, anchor_path().c_str(), "rb") != 0 || !f) return false;
    a->existed = true;
    char line[512];
    bool ver = false, took_dm = false;
    while (fgets(line, sizeof(line), f)) {
        char* nl = strchr(line, '\n'); if (nl) *nl = 0;
        char* cr = strchr(line, '\r'); if (cr) *cr = 0;
        if (!strcmp(line, "hv2dm=1")) { ver = true; continue; }
        char* eq = strchr(line, '=');
        if (!eq) continue;
        *eq = 0;
        const char* k = line; const char* v = eq + 1;
        if      (!strcmp(k, "pid"))   a->pid = (uint32_t)strtoul(v, NULL, 10);
        else if (!strcmp(k, "sid"))   a->sid = _strtoui64(v, NULL, 16);
        else if (!strcmp(k, "build")) _snprintf_s(a->build, sizeof(a->build), _TRUNCATE, "%s", v);
        else if (!strcmp(k, "dm"))    { a->dm = _strtoui64(v, NULL, 16); took_dm = true; }
        else if (!strcmp(k, "place")) a->place = _strtoui64(v, NULL, 10);
        else if (!strcmp(k, "game"))  a->game = _strtoui64(v, NULL, 10);
        else if (!strcmp(k, "ws"))    a->ws = _strtoui64(v, NULL, 16);
        else if (!strcmp(k, "job"))   _snprintf_s(a->job, sizeof(a->job), _TRUNCATE, "%s", v);
        else if (!strcmp(k, "srv"))   _snprintf_s(a->srv, sizeof(a->srv), _TRUNCATE, "%s", v);
        else if (!strcmp(k, "ts"))    a->ts = _strtoui64(v, NULL, 10);
        else if (!strcmp(k, "dhash")) a->dhash = _strtoui64(v, NULL, 16);
    }
    fclose(f);
    a->present = ver && took_dm && a->dm != 0;
    if (!a->present) _snprintf_s(a->reject, sizeof(a->reject), _TRUNCATE, "corrupt");
    return a->present;
}

// Rejeicao e' NOMEADA (build_changed/session_changed/pid_changed/content_mismatch/content_hash_*).
// v1.66 (R3): idade maxima > max_age_ms -> revalida por log(place)+hash e RENOVA ts sem varredura;
// se o log mudou (teleport) ou nao esta disponivel, rejeita e o chamador reancora pela varredura.
static uint64_t anchor_valid(DmAnchor* a, unsigned long long max_age_ms, bool* revalidated) {
    if (revalidated) *revalidated = false;
    if (!a->present) { _snprintf_s(a->reject, sizeof(a->reject), _TRUNCATE, "corrupt"); return 0; }
    if (a->pid != g_t.pid) { _snprintf_s(a->reject, sizeof(a->reject), _TRUNCATE, "pid_changed"); return 0; }
    if (a->sid != g_t.start) { _snprintf_s(a->reject, sizeof(a->reject), _TRUNCATE, "session_changed"); return 0; }
    if (!a->build[0] || _stricmp(a->build, g_t.build)) { _snprintf_s(a->reject, sizeof(a->reject), _TRUNCATE, "build_changed"); return 0; }
    if (!rbx::is_ptr(a->dm)) { _snprintf_s(a->reject, sizeof(a->reject), _TRUNCATE, "bad_pointer"); return 0; }
    uint64_t place = rbx::r64(a->dm + OFF_DM_PLACEID);
    uint64_t ws = rbx::r64(a->dm + OFF_DM_WORKSPACE);
    if (place != a->place) { _snprintf_s(a->reject, sizeof(a->reject), _TRUNCATE, "content_mismatch"); return 0; }
    if (!rbx::is_ptr(ws)) { _snprintf_s(a->reject, sizeof(a->reject), _TRUNCATE, "workspace_invalid"); return 0; }
    if (!a->dhash) { _snprintf_s(a->reject, sizeof(a->reject), _TRUNCATE, "content_hash_missing"); return 0; }
    uint64_t h = dm_content_hash(a->dm);
    if (!h || h != a->dhash) { _snprintf_s(a->reject, sizeof(a->reject), _TRUNCATE, "content_hash_mismatch"); return 0; }
    unsigned long long now_s = (unsigned long long)time(NULL);
    unsigned long long age_ms = (a->ts && now_s > a->ts) ? (now_s - a->ts) * 1000ULL : 0;
    if (max_age_ms && age_ms > max_age_ms) {
        uint64_t lplace = 0, lgame = 0;
        bool ids = rbx::log_ids(&lplace, &lgame);
        if (!ids) { _snprintf_s(a->reject, sizeof(a->reject), _TRUNCATE, "anchor_expired_log_unavailable"); return 0; }
        if (lplace != a->place) { _snprintf_s(a->reject, sizeof(a->reject), _TRUNCATE, "place_changed"); return 0; }
        a->ts = now_s;
        anchor_save(a->dm);   // regrava ts + dhash atuais; nenhum byte do alvo e' tocado
        if (revalidated) *revalidated = true;
    }
    _snprintf_s(a->reject, sizeof(a->reject), _TRUNCATE, "ok");
    return a->dm;
}

static void anchor_save(uint64_t dm) {
    if (!rbx::is_ptr(dm)) return;
    DmAnchor a;
    a.pid = g_t.pid; a.sid = g_t.start; a.dm = dm;
    _snprintf_s(a.build, sizeof(a.build), _TRUNCATE, "%s", g_t.build);
    a.place = rbx::r64(dm + OFF_DM_PLACEID);
    a.game = rbx::r64(dm + OFF_DM_GAMEID);
    a.ws = rbx::r64(dm + OFF_DM_WORKSPACE);
    rbx::read_str(dm + OFF_DM_JOBID, a.job, sizeof(a.job));
    rbx::read_str(dm + OFF_DM_SERVERIP, a.srv, sizeof(a.srv));
    a.ts = (unsigned long long)time(NULL);
    a.dhash = dm_content_hash(dm);
    for (char* p = a.job; *p; p++) if (*p == '\r' || *p == '\n') *p = ' ';
    for (char* p = a.srv; *p; p++) if (*p == '\r' || *p == '\n') *p = ' ';
    std::string path = anchor_path();
    std::string tmp = path + ".tmp." + std::to_string((unsigned long)GetCurrentProcessId());
    FILE* f = NULL;
    if (fopen_s(&f, tmp.c_str(), "wb") != 0 || !f) return;
    fprintf(f, "hv2dm=1\npid=%u\nsid=%llX\nbuild=%s\ndm=0x%llX\nplace=%llu\ngame=%llu\nws=0x%llX\njob=%s\nsrv=%s\nts=%llu\ndhash=0x%llX\n",
            a.pid, a.sid, a.build, (unsigned long long)a.dm, (unsigned long long)a.place,
            (unsigned long long)a.game, (unsigned long long)a.ws, a.job, a.srv, a.ts,
            (unsigned long long)a.dhash);
    fclose(f);
    MoveFileExA(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
}

static unsigned long long dm_default_max_age_ms() {
    const char* e = getenv("HV2_DM_MAX_AGE_MS");
    if (e && *e) { unsigned long long v = _strtoui64(e, NULL, 10); if (v) return v; }
    return 5000;
}

// dm: ancora -> cache da sessao -> cadeia fixa -> varredura ancorada.
// `why`: anchor | anchor_missing | build_changed | session_changed | pid_changed | content_mismatch |
//        workspace_invalid | content_hash_missing | content_hash_mismatch | anchor_expired_log_unavailable |
//        place_changed | corrupt | bad_pointer
static uint64_t dm_cheap_ex(const char** why, bool* anchor_hit, unsigned long long* captured_ms,
                            unsigned long long max_age_ms, bool* revalidated, bool no_rescan) {
    static char whybuf[64];   // o rotulo tem de sobreviver ao retorno (a.reject e' local)
    if (why) *why = "anchor_missing";
    if (anchor_hit) *anchor_hit = false;
    if (captured_ms) *captured_ms = 0;
    if (revalidated) *revalidated = false;
    DmAnchor a;
    if (anchor_load(&a)) {
        uint64_t v = anchor_valid(&a, max_age_ms, revalidated);
        if (rbx::is_ptr(v)) {
            rbx::set_datamodel_cached(v);
            if (why) *why = "anchor";
            if (anchor_hit) *anchor_hit = true;
            if (captured_ms) *captured_ms = a.ts * 1000ULL;
            return v;
        }
        if (why) { _snprintf_s(whybuf, sizeof(whybuf), _TRUNCATE, "%s", a.reject); *why = whybuf; }
    } else if (a.existed) {
        if (why) *why = "corrupt";
    }
    // v1.67: validacao PURA da ancora (teste/diagnostico). Nao dispara cadeia/varredura ancorada —
    // o rescan de ~1,8 GB e' o que o selftest nao precisa fazer para provar build/hash/idade.
    if (no_rescan) return 0;
    uint64_t c = rbx::datamodel_cached();
    if (rbx::is_ptr(c)) { anchor_save(c); if (captured_ms) *captured_ms = (unsigned long long)time(NULL) * 1000ULL; return c; }
    uint64_t d = rbx::datamodel();   // cadeia fixa + varredura ancorada com prova de conteudo
    if (rbx::is_ptr(d)) {
        rbx::set_datamodel_cached(d);
        anchor_save(d);
        if (captured_ms) *captured_ms = (unsigned long long)time(NULL) * 1000ULL;
    }
    return rbx::is_ptr(d) ? d : 0;
}
static uint64_t dm_cheap() { return dm_cheap_ex(NULL, NULL, NULL, dm_default_max_age_ms(), NULL, false); }

// ---------------------------------------------------------------- regioes
struct Reg { uint64_t base, size; uint32_t state, type, prot; };

static bool next_region(HANDLE h, uint64_t addr, Reg* r) {
    MEMORY_BASIC_INFORMATION mbi;
    if (!VirtualQueryEx(h, (LPCVOID)(uintptr_t)addr, &mbi, sizeof(mbi))) return false;
    r->base = (uint64_t)(uintptr_t)mbi.BaseAddress;
    r->size = (uint64_t)mbi.RegionSize;
    r->state = mbi.State; r->type = mbi.Type; r->prot = mbi.Protect;
    return r->size > 0;
}

static bool prot_readable(uint32_t p) {
    if (p & PAGE_GUARD) return false;
    uint32_t b = p & 0xFF;
    return b == PAGE_READONLY || b == PAGE_READWRITE || b == PAGE_WRITECOPY ||
           b == PAGE_EXECUTE_READ || b == PAGE_EXECUTE_READWRITE || b == PAGE_EXECUTE_WRITECOPY;
}
static bool prot_exec(uint32_t p) {
    uint32_t b = p & 0xFF;
    return b == PAGE_EXECUTE || b == PAGE_EXECUTE_READ || b == PAGE_EXECUTE_READWRITE || b == PAGE_EXECUTE_WRITECOPY;
}
static const char* prot_name(uint32_t p, char* buf, int n) {
    const char* base = "?";
    switch (p & 0xFF) {
        case PAGE_NOACCESS: base = "NA"; break;
        case PAGE_READONLY: base = "R"; break;
        case PAGE_READWRITE: base = "RW"; break;
        case PAGE_WRITECOPY: base = "WC"; break;
        case PAGE_EXECUTE: base = "X"; break;
        case PAGE_EXECUTE_READ: base = "RX"; break;
        case PAGE_EXECUTE_READWRITE: base = "RWX"; break;
        case PAGE_EXECUTE_WRITECOPY: base = "XWC"; break;
        default: break;
    }
    char fl[16] = {0};
    if (p & PAGE_GUARD) strcat_s(fl, sizeof(fl), "|G");
    if (p & PAGE_NOCACHE) strcat_s(fl, sizeof(fl), "|N");
    _snprintf_s(buf, n, _TRUNCATE, "%s%s", base, fl);
    return buf;
}
static const char* type_name(uint32_t t) {
    switch (t) {
        case MEM_IMAGE: return "image";
        case MEM_MAPPED: return "mapped";
        case MEM_PRIVATE: return "private";
        case MEM_FREE: return "free";
        default: return "reserved";
    }
}

// ---------------------------------------------------------------- bulk read (1 MiB+ por chamada)
static uint32_t bulk_read(HANDLE h, uint64_t va, void* out, uint32_t n) {
    SIZE_T got = 0;
    if (ReadProcessMemory(h, (LPCVOID)(uintptr_t)va, out, n, &got)) return (uint32_t)got;
    return (uint32_t)got;   // parcial ainda conta
}

// ---------------------------------------------------------------- tick bait (cooperativo)
// O bait de CFrame mantem o cliente em tick: sem ele, amostrar VM em rajada e' loteria.
struct TickState { volatile LONG stop = 0; volatile LONG iters = 0; volatile LONG overrides = 0; HANDLE th = NULL; uint64_t prim = 0; };
static TickState g_tick;
static unsigned long long g_tick_until = 0;

static DWORD WINAPI tick_thread(LPVOID) {
    float rot[9];
    unsigned int flip = 0;
    while (!InterlockedCompareExchange(&g_tick.stop, 0, 0)) {
        if (g_tick.prim && ReadProcessMemory(g_t.h, (LPCVOID)(uintptr_t)(g_tick.prim + OFF_PRIM_ROT), rot, 12, NULL)) {
            if (!(flip & 1)) rot[0] += 0.0001f; else rot[0] -= 0.0001f;
            SIZE_T w = 0;
            if (WriteProcessMemory(g_t.h, (LPVOID)(uintptr_t)(g_tick.prim + OFF_PRIM_ROT), rot, 12, &w)) {
                float back[3] = {0};
                if (ReadProcessMemory(g_t.h, (LPCVOID)(uintptr_t)(g_tick.prim + OFF_PRIM_ROT), back, 12, NULL)) {
                    if (fabsf(back[0] - rot[0]) > 1e-6f) InterlockedIncrement(&g_tick.overrides);
                }
            }
            flip++;
        }
        InterlockedIncrement(&g_tick.iters);
        Sleep(16);
    }
    return 0;
}

static uint64_t local_prim() {
    uint64_t dm = dm_cheap(); if (!dm) return 0;
    uint64_t ws = rbx::r64(dm + OFF_DM_WORKSPACE); if (!rbx::is_ptr(ws)) return 0;
    // Players.LocalPlayer.Character.HumanoidRootPart.Primitive
    uint64_t ch = rbx::r64(ws + OFF_INST_CHILDREN);
    if (!rbx::is_ptr(ch)) return 0;
    uint64_t s = rbx::r64(ch), e = rbx::r64(ch + OFF_INST_CHILD_END);
    if (!rbx::is_ptr(s) || !rbx::is_ptr(e) || e <= s) return 0;
    uint64_t n = (e - s) / 8; if (n > 4000) n = 4000;
    for (uint64_t i = 0; i < n; i++) {
        uint64_t c = rbx::r64(s + i * 8);
        if (!rbx::is_ptr(c)) continue;
        char nm[64] = {0}, cls[48] = {0};
        uint64_t np = rbx::r64(c + OFF_INST_NAME);
        bool ok = rbx::is_ptr(np) ? rbx::read_str(np, nm, sizeof(nm)) : rbx::read_str(c + OFF_INST_NAME, nm, sizeof(nm));
        if (!ok || strcmp(nm, "Players")) continue;
        uint64_t lp = rbx::r64(c + OFF_PLAYERS_LOCAL);
        if (!rbx::is_ptr(lp)) return 0;
        uint64_t chr = rbx::r64(lp + OFF_PLAYER_CHAR);
        if (!rbx::is_ptr(chr)) return 0;
        uint64_t ca = rbx::r64(chr + OFF_INST_CHILDREN);
        if (!rbx::is_ptr(ca)) return 0;
        uint64_t cs = rbx::r64(ca), ce = rbx::r64(ca + OFF_INST_CHILD_END);
        if (!rbx::is_ptr(cs) || !rbx::is_ptr(ce) || ce <= cs) return 0;
        uint64_t cn = (ce - cs) / 8; if (cn > 200) cn = 200;
        for (uint64_t k = 0; k < cn; k++) {
            uint64_t p = rbx::r64(cs + k * 8);
            if (!rbx::is_ptr(p)) continue;
            char pn[64] = {0};
            uint64_t np2 = rbx::r64(p + OFF_INST_NAME);
            bool ok2 = rbx::is_ptr(np2) ? rbx::read_str(np2, pn, sizeof(pn)) : rbx::read_str(p + OFF_INST_NAME, pn, sizeof(pn));
            if (!ok2 || strcmp(pn, "HumanoidRootPart")) continue;
            uint64_t prim = rbx::r64(p + OFF_PRIM_POS - OFF_PRIM_POS + OFF_PART_PRIM);
            return rbx::is_ptr(prim) ? prim : 0;
        }
        return 0;
    }
    return 0;
}

static bool tick_begin(int ms, bool dry) {
    if (ms <= 0) return false;
    g_tick.stop = 0; g_tick.iters = 0; g_tick.overrides = 0;
    g_tick.prim = dry ? 0 : local_prim();
    g_tick_until = GetTickCount64() + (unsigned long long)ms;
    g_tick.th = CreateThread(NULL, 0, tick_thread, NULL, 0, NULL);
    return g_tick.th != NULL;
}
static void tick_end(Sink* k) {
    if (!g_tick.th) return;
    InterlockedExchange(&g_tick.stop, 1);
    WaitForSingleObject(g_tick.th, 2000);
    CloseHandle(g_tick.th); g_tick.th = NULL;
    k->put(",\"tick\":{\"prim\":\"0x%llX\",\"iters\":%ld,\"engine_overrides\":%ld}",
           (unsigned long long)g_tick.prim, (long)g_tick.iters, (long)g_tick.overrides);
}

// ---------------------------------------------------------------- args
static const char* flag(int argc, char** argv, const char* name) {
    for (int i = 0; i < argc; i++) if (!strcmp(argv[i], name) && i + 1 < argc) return argv[i + 1];
    return NULL;
}
static bool has_flag(int argc, char** argv, const char* name) {
    for (int i = 0; i < argc; i++) if (!strcmp(argv[i], name)) return true;
    return false;
}
static bool has(int argc, char** argv, const char* name) {
    for (int i = 0; i < argc; i++) if (!strcmp(argv[i], name)) return true;
    return false;
}
static unsigned long long flag_u64(int argc, char** argv, const char* name, unsigned long long def) {
    const char* v = flag(argc, argv, name);
    return v ? _strtoui64(v, NULL, 0) : def;
}
static int flag_int(int argc, char** argv, const char* name, int def) {
    const char* v = flag(argc, argv, name);
    return v ? (int)strtol(v, NULL, 0) : def;
}
static const char* first_pos(int argc, char** argv) {
    for (int i = 2; i < argc; i++) if (argv[i][0] != '-') return argv[i];
    return NULL;
}

// saida final: se passar do limite, grava arquivo e devolve sample + caminho
static int emit(Sink* k, int verdict, const char* verdict_name) {
    // fecha o objeto: quem chamou ja escreveu {"ok":...,...}
    if (k->s.size() > k->limit) {
        char p[MAX_PATH];
        _snprintf_s(p, sizeof(p), _TRUNCATE, "C:\\hv\\hv2out\\%s-%04llu.json", "ops",
                    (unsigned long long)(GetTickCount64() % 100000));
        CreateDirectoryA("C:\\hv\\hv2out", NULL);
        FILE* f = NULL;
        fopen_s(&f, p, "wb");
        if (f) { fwrite(k->s.data(), 1, k->s.size(), f); fclose(f); }
        // v1.65: o spill devolve um envelope JSON VALIDO (antes o head cortado no meio de um array
        // produzia JSON invalido e o consumidor via "instrumento_invalido"). Detalhe completo no arquivo.
        std::string preview = k->s.substr(0, 1200);
        std::string pj; jesc(pj, preview.c_str(), preview.size());
        printf("{\"ok\":true,\"truncated\":true,\"bytes\":%zu,\"log\":\"%s\",\"verdict\":\"%s\",\"preview\":\"%s\"}\n",
               k->s.size(), jstr(p).c_str(), verdict_name, pj.c_str());
    } else {
        printf("%s}\n", k->s.c_str());
    }
    fflush(stdout);
    return verdict;
}

static int verdict_of(int code) { return code; }

// ================================================================ smap
static int cmd_smap(int argc, char** argv) {
    Sink k;
    k.put("{\"ok\":true,\"verdict\":\"ok\",\"cmd\":\"smap\"");
    unsigned threads = 0, regions = 0, committed = 0;
    unsigned long long mb_committed = 0, mb_reserved = 0, mb_free = 0;
    uint64_t addr = 0; Reg r;
    while (next_region(g_t.h, addr, &r)) {
        regions++;
        if (r.state == MEM_COMMIT) { committed++; mb_committed += r.size >> 20; }
        else if (r.state == MEM_RESERVE) mb_reserved += r.size >> 20;
        else if (r.state == MEM_FREE) mb_free += r.size >> 20;
        addr = r.base + r.size;
        if (addr > 0x00007FFFFFFFFFFFULL) break;
    }
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snap != INVALID_HANDLE_VALUE) {
        THREADENTRY32 te; te.dwSize = sizeof(te);
        if (Thread32First(snap, &te)) do { if (te.th32OwnerProcessID == g_t.pid) threads++; } while (Thread32Next(snap, &te));
        CloseHandle(snap);
    }
    uint64_t dm = dm_cheap();
    char pn[16];
    k.put(",\"regions\":%u,\"committed\":%u,\"threads\":%u,\"mb\":{\"commit\":%llu,\"reserve\":%llu,\"free\":%llu}",
          regions, committed, threads, mb_committed, mb_reserved, mb_free);
    k.put(",\"image\":{\"base\":\"0x%llX\",\"size\":%u,\"prot\":\"%s\"}",
          (unsigned long long)g_t.base, g_t.image_size, prot_name(PAGE_EXECUTE_READ, pn, sizeof(pn)));
    k.put(",\"dm_cheap\":\"0x%llX\",\"dm_chain_live\":%s", (unsigned long long)dm, rbx::is_ptr(dm) ? "true" : "false");
    emit_session(&k);
    return emit(&k, V_OK, "ok");
}

// ================================================================ protmap
static int cmd_protmap(int argc, char** argv) {
    unsigned long long t0 = GetTickCount64();
    bool want_free = has(argc, argv, "--free");
    int min_mb = flag_int(argc, argv, "--min-mb", 0);
    struct Agg { uint32_t state, type, prot; unsigned long long mb; unsigned count; };
    std::vector<Agg> agg;
    uint64_t addr = 0; Reg r;
    while (next_region(g_t.h, addr, &r)) {
        if (!want_free && r.state == MEM_FREE) { addr = r.base + r.size; if (addr > 0x00007FFFFFFFFFFFULL) break; continue; }
        bool found = false;
        for (auto& a : agg) if (a.state == r.state && a.type == r.type && a.prot == r.prot) { a.mb += r.size >> 20; a.count++; found = true; break; }
        if (!found) agg.push_back(Agg{ r.state, r.type, r.prot, r.size >> 20, 1 });
        addr = r.base + r.size;
        if (addr > 0x00007FFFFFFFFFFFULL) break;
    }
    std::sort(agg.begin(), agg.end(), [](const Agg& a, const Agg& b) { return a.mb > b.mb; });
    Sink k;
    k.put("{\"ok\":true,\"verdict\":\"ok\",\"cmd\":\"protmap\",\"ms\":%llu,\"lines\":[", (unsigned long long)(GetTickCount64() - t0));
    unsigned long long tot = 0; int emitted = 0;
    for (auto& a : agg) {
        if ((int)a.mb < min_mb) continue;
        char pn[24];
        k.put("%s{\"state\":\"%s\",\"type\":\"%s\",\"protect\":\"%s\",\"protect_raw\":\"0x%X\",\"mb\":%llu,\"regions\":%u}",
              emitted ? "," : "", a.state == MEM_COMMIT ? "commit" : (a.state == MEM_RESERVE ? "reserve" : "free"),
              type_name(a.type), prot_name(a.prot, pn, sizeof(pn)), a.prot, a.mb, a.count);
        tot += a.mb; emitted++;
    }
    k.put("],\"total_mb\":%llu,\"groups\":%d", tot, emitted);
    emit_session(&k);
    return emit(&k, V_OK, "ok");
}

// ================================================================ needle
// ------------------------------------------------ oraculo do needle (v1.65 #4)
// needle responde "onde esta o padrao"; o oraculo responde "QUAL desses slots e' o objeto cujo campo casa
// com o probe". Sem ele o operador gastava 1 leitura/escrita de sondagem por candidato (3 no caso medido).
// O esperado vem do probe (dm) ou de --oracle-eq (teste/replay). Tudo dentro do MESMO processo: 1 chamada.
struct OracleSpec {
    bool on = false;
    bool expected_ok = false;
    bool has_eq = false;
    bool truncated = false;
    std::string field, hop, type, eq, exp_s;
    uint64_t exp_q = 0;
    uint64_t dm = 0;
    uint64_t va_match = 0;
    int max_checks = 8192;
    unsigned long long checked = 0, matched = 0, read_fail = 0;
};

// spec: "" | "+0x1a0" | "*+0x1a0" | "*+0x18+0x10"  ('*' inicial dereferencia o VA do hit)
static uint64_t follow_spec(uint64_t va, const std::string& spec, bool* ok) {
    *ok = true;
    size_t i = 0;
    if (!spec.empty() && spec[0] == '*') { va = rbx::r64(va); if (!rbx::is_ptr(va)) { *ok = false; return 0; } i = 1; }
    while (i < spec.size()) {
        if (spec[i] != '+') { *ok = false; return 0; }
        i++;
        size_t j = i;
        while (j < spec.size() && spec[j] != '+' && spec[j] != ':') j++;
        std::string tok = spec.substr(i, j - i);
        va += _strtoui64(tok.c_str(), NULL, 16);
        i = j;
    }
    return va;
}

static bool oracle_expected(OracleSpec* o) {
    if (o->has_eq) {
        if (o->type.empty()) o->type = "qword";
        if (o->type == "str") o->exp_s = o->eq;
        else o->exp_q = _strtoui64(o->eq.c_str(), NULL, 0);
        o->expected_ok = true;
        return true;
    }
    o->dm = dm_cheap();
    if (!rbx::is_ptr(o->dm)) return false;
    const std::string f = o->field;
    if (f == "datamodel" || f == "dm") o->exp_q = o->dm;
    else if (f == "workspace") o->exp_q = rbx::r64(o->dm + OFF_DM_WORKSPACE);
    else if (f == "place_id") o->exp_q = rbx::r64(o->dm + OFF_DM_PLACEID);
    else if (f == "game_id") o->exp_q = rbx::r64(o->dm + OFF_DM_GAMEID);
    else if (f == "job_id") { char b[96] = {0}; rbx::read_str(o->dm + OFF_DM_JOBID, b, sizeof(b)); o->exp_s = b; o->type = "str"; }
    else if (f == "server") { char b[64] = {0}; rbx::read_str(o->dm + OFF_DM_SERVERIP, b, sizeof(b)); o->exp_s = b; o->type = "str"; }
    else return false;
    if (o->type.empty()) o->type = "qword";
    o->expected_ok = true;
    return true;
}

static bool oracle_match(OracleSpec* o, uint64_t hit) {
    bool ok = false;
    uint64_t at = follow_spec(hit, o->hop, &ok);
    if (!ok) { o->read_fail++; return false; }
    if (o->type == "str") {
        char b[128] = {0};
        if (!rbx::read_str(at, b, sizeof(b))) { o->read_fail++; return false; }
        return !o->exp_s.empty() && o->exp_s == std::string(b);
    }
    uint64_t v = (o->type == "u32") ? (uint64_t)rbx::r32(at) : rbx::r64(at);
    if (v == 0 && o->exp_q != 0) { o->read_fail++; return false; }   // leitura falhou != valor zero
    return v == o->exp_q;
}

struct Hit { uint64_t va; uint64_t rbase; uint32_t rprot; uint32_t rtype; bool reread; };

static int cmd_needle(int argc, char** argv) {
    const char* pat = NULL; const char* type = "qword";
    for (int i = 2; i < argc; i++) {
        if (argv[i][0] == '-') { if (!strcmp(argv[i], "--type") || !strcmp(argv[i], "--max") || !strcmp(argv[i], "--chunk") ||
            !strcmp(argv[i], "--max-bytes") || !strcmp(argv[i], "--prot") || !strcmp(argv[i], "--mem") ||
            !strcmp(argv[i], "--align") || !strcmp(argv[i], "--tick") || !strcmp(argv[i], "--oracle") ||
            !strcmp(argv[i], "--oracle-hop") || !strcmp(argv[i], "--oracle-type") || !strcmp(argv[i], "--oracle-eq") ||
            !strcmp(argv[i], "--oracle-max") || !strcmp(argv[i], "--start") || !strcmp(argv[i], "--end") ||
            !strcmp(argv[i], "--cursor") || !strcmp(argv[i], "--page")) i++; continue; }
        if (!pat) pat = argv[i];
    }
    const char* tv = flag(argc, argv, "--type"); if (tv) type = tv;
    if (!pat) { printf("{\"ok\":false,\"verdict\":\"instrumento_invalido\",\"error\":\"falta o padrao\"}\n"); return V_BADINSTR; }

    std::vector<unsigned char> pb;
    if (!_stricmp(type, "qword")) {
        char tmp[32] = {0};
        const char* s = pat;
        if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) s += 2;
        _snprintf_s(tmp, sizeof(tmp), _TRUNCATE, "%s", s);
        unsigned long long v = _strtoui64(tmp, NULL, 16);
        pb.resize(8); memcpy(pb.data(), &v, 8);
    } else if (!_stricmp(type, "hex")) {
        size_t hl = strlen(pat);
        if (hl < 2 || (hl & 1)) { printf("{\"ok\":false,\"verdict\":\"instrumento_invalido\",\"error\":\"hex invalido\"}\n"); return V_BADINSTR; }
        for (size_t i = 0; i < hl; i += 2) { char b[3] = { pat[i], pat[i + 1], 0 }; pb.push_back((unsigned char)strtoul(b, NULL, 16)); }
    } else if (!_stricmp(type, "str")) {
        pb.assign((const unsigned char*)pat, (const unsigned char*)pat + strlen(pat));
    } else { printf("{\"ok\":false,\"verdict\":\"instrumento_invalido\",\"error\":\"type invalido\"}\n"); return V_BADINSTR; }

    int cap = flag_int(argc, argv, "--max", 64);
    unsigned chunk = (unsigned)flag_u64(argc, argv, "--chunk", 1u << 20);
    if (chunk < 0x1000) chunk = 0x1000;
    if (chunk > 16u << 20) chunk = 16u << 20;
    unsigned long long maxb = flag_u64(argc, argv, "--max-bytes", 0);
    int align = flag_int(argc, argv, "--align", !_stricmp(type, "qword") ? 8 : 1);
    const char* protf = flag(argc, argv, "--prot");
    const char* memf = flag(argc, argv, "--mem");
    int tickms = flag_int(argc, argv, "--tick", 0);

    // v1.65 #4: oraculo resolvido ANTES da varredura (esperado do probe ou --oracle-eq)
    OracleSpec orc;
    const char* ov = flag(argc, argv, "--oracle");
    if (ov && *ov) {
        orc.on = true; orc.field = ov;
        const char* oh = flag(argc, argv, "--oracle-hop"); if (oh) orc.hop = oh;
        const char* ot = flag(argc, argv, "--oracle-type"); if (ot) orc.type = ot;
        const char* oe = flag(argc, argv, "--oracle-eq"); if (oe) { orc.has_eq = true; orc.eq = oe; }
        orc.max_checks = flag_int(argc, argv, "--oracle-max", 8192);
        if (orc.max_checks < 1) orc.max_checks = 1;
        if (!oracle_expected(&orc)) {
            printf("{\"ok\":false,\"verdict\":\"sem_premissa\",\"error\":\"ERROR_ORACLE_SEM_PROBE\",\"field\":\"%s\",\"destrava\":\"hv_probe/hv_dm antes do oraculo, ou --oracle-eq <valor>\"}\n", ov);
            return V_NOPREMISE;
        }
    }
    uint64_t startva = flag_u64(argc, argv, "--start", 0);
    uint64_t endva = flag_u64(argc, argv, "--end", 0);
    // v1.65 #5: paginacao AQUI (antes do spill de 48 KB). Sem --page o payload e' o de sempre.
    int page_cursor = flag_int(argc, argv, "--cursor", 0);
    int page_n = flag_int(argc, argv, "--page", 0);
    if (page_cursor < 0) page_cursor = 0;
    if (page_n < 0) page_n = 0;

    unsigned long long t0 = GetTickCount64();
    if (tickms > 0) tick_begin(tickms, false);

    std::vector<unsigned char> buf;
    unsigned long long scanned = 0, readable = 0;
    unsigned reads_ok = 0, reads_fail = 0, hits_total = 0;
    std::vector<Hit> hits;
    // v1.65: a varredura comeca no --start (quando dado): nao percorre o espaco inteiro para achar a
    // primeira regiao do intervalo.
    uint64_t addr = startva ? startva : 0; Reg r;
    size_t patlen = pb.size();
    while (next_region(g_t.h, addr, &r)) {
        if (endva && r.base >= endva) break;
        uint64_t rbeg = r.base, rend = r.base + r.size;
        if (startva && rend <= startva) { addr = rend; continue; }
        if (startva > rbeg) rbeg = startva;
        if (endva && endva < rend) rend = endva;
        if (r.state == MEM_COMMIT && prot_readable(r.prot)) {
            bool pf = true;
            if (protf) {
                if (!_stricmp(protf, "rw")) pf = (r.prot & 0xFF) == PAGE_READWRITE;
                else if (!_stricmp(protf, "rx")) pf = prot_exec(r.prot);
            }
            bool mf = true;
            if (memf) {
                if (!_stricmp(memf, "private")) mf = r.type == MEM_PRIVATE;
                else if (!_stricmp(memf, "image")) mf = r.type == MEM_IMAGE;
            }
            uint64_t rspan = (rend > rbeg) ? (rend - rbeg) : 0;
            if (pf && mf && rspan) {
                readable += rspan;
                for (uint64_t off = 0; off < rspan; off += chunk) {
                    if (maxb && scanned >= maxb) break;
                    size_t want = (size_t)((rspan - off > chunk) ? chunk : (rspan - off));
                    if (want > (16u << 20)) want = 16u << 20;
                    buf.resize(want + patlen);
                    uint32_t got = bulk_read(g_t.h, rbeg + off, buf.data(), (uint32_t)(want + patlen - 1));
                    scanned += got;
                    if (got < want) { reads_fail++; } else { reads_ok++; }
                    if (got >= patlen) {
                        for (uint32_t i = 0; i + patlen <= got; i += (uint32_t)align) {
                            if (memcmp(buf.data() + i, pb.data(), patlen)) continue;
                            hits_total++;
                            uint64_t hva = rbeg + off + i;
                            bool match = true;
                            if (orc.on && orc.expected_ok) {
                                if (orc.checked >= (unsigned long long)orc.max_checks) { orc.truncated = true; match = false; }
                                else {
                                    orc.checked++;
                                    match = oracle_match(&orc, hva);
                                    if (match) { orc.matched++; if (!orc.va_match) orc.va_match = hva; }
                                }
                            }
                            if (match && (int)hits.size() < cap) {
                                Hit h; h.va = hva; h.rbase = r.base; h.rprot = r.prot; h.rtype = r.type;
                                unsigned char chk[16] = {0};
                                SIZE_T g2 = 0;
                                h.reread = ReadProcessMemory(g_t.h, (LPCVOID)(uintptr_t)h.va, chk, patlen, &g2) && g2 == patlen && !memcmp(chk, pb.data(), patlen);
                                hits.push_back(h);
                            }
                        }
                    }
                    if (got < want) break;   // regiao parcialmente ilegivel: nao insiste
                }
            }
        }
        addr = r.base + r.size;
        if (addr > 0x00007FFFFFFFFFFFULL) break;
        if (maxb && scanned >= maxb) break;
    }

    unsigned long long ms = GetTickCount64() - t0;
    double cov = readable ? (double)scanned / (double)readable : 0.0;
    bool verified = true;
    for (auto& h : hits) if (!h.reread) verified = false;

    Sink k;
    k.put("{\"ok\":true,\"cmd\":\"needle\",\"type\":\"%s\",\"pattern\":\"", type);
    { std::string o; o.reserve(patlen * 2); char b[4];
      for (size_t i = 0; i < patlen; i++) { _snprintf_s(b, sizeof(b), _TRUNCATE, "%02X", pb[i]); o.append(b); }
      k.put("%s\",\"pat_len\":%zu", o.c_str(), patlen); }
    k.put(",\"hits\":%llu,\"hits_returned\":%zu,\"cap\":%d,\"coverage\":{\"mb_scanned\":%.1f,\"mb_readable\":%.1f,\"ratio\":%.3f}",
          hits_total, hits.size(), cap, scanned / 1048576.0, readable / 1048576.0, cov);
    k.put(",\"io\":{\"reads_ok\":%u,\"reads_fail\":%u,\"chunk\":%u,\"ms\":%llu,\"mb_per_s\":%.1f}",
          reads_ok, reads_fail, chunk, ms, ms ? (scanned / 1048576.0) / (ms / 1000.0) : 0.0);
    if (startva || endva) k.put(",\"range\":{\"start\":\"0x%llX\",\"end\":\"0x%llX\"}", (unsigned long long)startva, (unsigned long long)endva);
    if (orc.on) {
        std::string expo;
        if (orc.type == "str") expo = jstr(orc.exp_s.c_str());
        else { char b[32]; _snprintf_s(b, sizeof(b), _TRUNCATE, "0x%llX", (unsigned long long)orc.exp_q); expo = b; }
        k.put(",\"oracle\":{\"field\":\"%s\",\"hop\":\"%s\",\"type\":\"%s\",\"expected\":\"%s\",\"checked\":%llu,\"matched\":%llu,\"read_fail\":%llu,\"max_checks\":%d,\"truncated_checks\":%s,\"va\":\"0x%llX\"}",
              orc.field.c_str(), orc.hop.c_str(), orc.type.c_str(), expo.c_str(), orc.checked, orc.matched, orc.read_fail,
              orc.max_checks, orc.truncated ? "true" : "false", (unsigned long long)orc.va_match);
        // v1.66 (R4): truncamento NUNCA silencioso. Diz o que houve e como restringir.
        if (orc.truncated) {
            k.put(",\"warning\":\"ORACLE_TRUNCATED\",\"destrava\":\"aumentar --oracle-max ou restringir o universo com --start/--end\"");
        }
    }
    size_t pstart = (size_t)page_cursor;
    if (pstart > hits.size()) pstart = hits.size();
    size_t pend = hits.size(); if (page_n > 0) { size_t want = pstart + (size_t)page_n; if (want < pend) pend = want; }
    bool paged = (page_cursor > 0) || (page_n > 0);
    if (paged) {
        k.put(",\"slots_total\":%zu,\"page\":{\"cursor\":%zu,\"returned\":%zu,\"total\":%zu,\"next_cursor\":",
              hits.size(), pstart, pend - pstart, hits.size());
        if (pend < hits.size()) k.put("%zu}", pend); else k.put("null}");
    }
    k.put(",\"slots\":[");
    bool firstSlot = true;
    for (size_t i = pstart; i < pend; i++) {
        char pn[24];
        k.put("%s{\"va\":\"0x%llX\",\"region\":\"0x%llX\",\"protect\":\"%s\",\"type\":\"%s\",\"reread_ok\":%s}",
              firstSlot ? "" : ",", (unsigned long long)hits[i].va, (unsigned long long)hits[i].rbase,
              prot_name(hits[i].rprot, pn, sizeof(pn)), type_name(hits[i].rtype), hits[i].reread ? "true" : "false");
        firstSlot = false;
    }
    k.put("]");
    tick_end(&k);
    emit_session(&k);
    const char* verdict = "ok";
    const char* errcode = NULL;
    int v = V_OK;
    if (orc.on && orc.expected_ok && orc.matched == 0) { verdict = "sem_premissa"; v = V_NOPREMISE; errcode = "ORACLE_SEM_MATCH"; }
    else if (hits_total && !verified) { verdict = "falso_positivo"; v = V_FALSEPOS; }
    else if (!hits_total && cov < 0.2) { verdict = "sem_premissa"; v = V_NOPREMISE; errcode = "COVERAGE_BAIXA"; }
    k.put(",\"verdict\":\"%s\"", verdict);
    if (errcode) k.put(",\"error\":\"%s\"", errcode);
    return emit(&k, v, verdict);
}

// ================================================================ chain
// hop: +0x78     -> le qword em cur+0x78 e segue
//      *+0x78    -> mesma coisa (explicito)
//      +0x78:u32 -> le u32 em cur+0x78 e NAO segue (valor final)
//      +0x78:hex32 -> le 32 bytes em hex (valor final)
struct HopSpec { uint64_t off; char type[8]; bool deref; bool term; };

static bool parse_hop(const char* s, HopSpec* h) {
    memset(h, 0, sizeof(*h));
    if (*s == '*') s++;
    if (*s == '+') s++;
    char num[32] = {0}; const char* q = strchr(s, ':');
    if (q) { size_t l = (size_t)(q - s); if (l >= sizeof(num)) l = sizeof(num) - 1; memcpy(num, s, l); _snprintf_s(h->type, sizeof(h->type), _TRUNCATE, "%s", q + 1); }
    else _snprintf_s(num, sizeof(num), _TRUNCATE, "%s", s);
    h->off = _strtoui64(num, NULL, 0);
    h->deref = true; h->term = q != NULL;
    return true;
}

static int cmd_chain(int argc, char** argv) {
    // start: 0xVA | modulo+0xNN | modulo!export
    const char* start = NULL;
    std::vector<HopSpec> hops;
    for (int i = 2; i < argc; i++) {
        if (argv[i][0] == '-') { if (!strcmp(argv[i], "--tick")) i++; continue; }
        if (!start) { start = argv[i]; continue; }
        HopSpec h; parse_hop(argv[i], &h); hops.push_back(h);
    }
    if (!start) { printf("{\"ok\":false,\"verdict\":\"instrumento_invalido\",\"error\":\"falta o endereco inicial\"}\n"); return V_BADINSTR; }
    uint64_t cur = 0;
    char startkind[16] = "va";
    if (!strncmp(start, "0x", 2) || !strncmp(start, "0X", 2)) cur = _strtoui64(start + 2, NULL, 16);
    else if (strchr(start, '!')) {
        // modulo!export: resolve pelo proprio modulo carregado nesta sessao (base local) — recusa se o
        // modulo nao estiver no mesmo build; explico o motivo em vez de inventar VA.
        printf("{\"ok\":false,\"verdict\":\"sem_premissa\",\"error\":\"symbol nao resolvido: %s (sem PDB/export index nesta build)\"}\n", start);
        return V_NOPREMISE;
    } else {
        char mod[64] = {0}; const char* plus = strchr(start, '+');
        size_t ml = plus ? (size_t)(plus - start) : strlen(start);
        if (ml >= sizeof(mod)) ml = sizeof(mod) - 1;
        memcpy(mod, start, ml);
        uint64_t off = plus ? _strtoui64(plus + 1, NULL, 0) : 0;
        // modulos do alvo via PEB: procura pelo nome e soma o offset
        if (!_stricmp(mod, "base") || !_stricmp(mod, "rbx")) cur = g_t.base + off;
        else {
            printf("{\"ok\":false,\"verdict\":\"sem_premissa\",\"error\":\"modulo desconhecido: %s\"}\n", mod);
            return V_NOPREMISE;
        }
        _snprintf_s(startkind, sizeof(startkind), _TRUNCATE, "image");
    }
    int tickms = flag_int(argc, argv, "--tick", 0);
    if (tickms > 0) tick_begin(tickms, false);

    Sink k;
    k.put("{\"ok\":true,\"cmd\":\"chain\",\"start\":\"0x%llX\",\"start_kind\":\"%s\",\"hops\":[", (unsigned long long)cur, startkind);
    int bad = -1;
    for (size_t i = 0; i < hops.size(); i++) {
        HopSpec& h = hops[i];
        uint64_t va = cur + h.off;
        Reg r; bool have = next_region(g_t.h, va, &r) && va >= r.base && va < r.base + r.size;
        uint32_t prot = have ? r.prot : 0;
        bool rd = prot_readable(prot);
        unsigned char b[64] = {0};
        SIZE_T got = 0;
        int want = 8;
        if (!strcmp(h.type, "u32")) want = 4;
        else if (!strncmp(h.type, "hex", 3)) want = atoi(h.type + 3);
        if (want < 1 || want > 64) want = 8;
        bool ok = rd && ReadProcessMemory(g_t.h, (LPCVOID)(uintptr_t)va, b, want, &got) && (int)got == want;
        char pn[24], hx[160] = {0};
        for (int j = 0; j < want && j < 64; j++) { char t[4]; _snprintf_s(t, sizeof(t), _TRUNCATE, "%02X", b[j]); strcat_s(hx, sizeof(hx), t); }
        uint64_t val = 0;
        if (ok && want == 8) memcpy(&val, b, 8);
        else if (ok && want == 4) { uint32_t v32; memcpy(&v32, b, 4); val = v32; }
        k.put("%s{\"hop\":%zu,\"off\":\"+0x%llX\",\"va\":\"0x%llX\",\"protect\":\"%s\",\"type\":\"%s\",\"readable\":%s,\"hex\":\"%s\"",
              i ? "," : "", i, (unsigned long long)h.off, (unsigned long long)va,
              have ? prot_name(prot, pn, sizeof(pn)) : "sem_regiao", have ? type_name(r.type) : "?",
              ok ? "true" : "false", ok ? hx : "");
        if (ok && want == 8) k.put(",\"u64\":\"0x%llX\"", (unsigned long long)val);
        if (ok && want == 4) k.put(",\"u32\":%llu", (unsigned long long)val);
        k.put("}");
        if (!ok) { bad = (int)i; break; }
        if (h.term) break;
        cur = val;
    }
    k.put("],\"final\":\"0x%llX\"", (unsigned long long)cur);
    tick_end(&k);
    emit_session(&k);
    k.put(",\"verdict\":\"%s\"", bad >= 0 ? "sem_premissa" : "ok");
    if (bad >= 0) k.put(",\"failed_hop\":%d", bad);
    return emit(&k, bad >= 0 ? V_NOPREMISE : V_OK, "chain");
}

// ================================================================ valid
static bool printable_ratio(const unsigned char* b, size_t n, double* ratio) {
    if (!n) return false;
    size_t ok = 0;
    for (size_t i = 0; i < n; i++) if (b[i] >= 32 && b[i] < 127) ok++;
    *ratio = (double)ok / (double)n;
    return true;
}

// valida uma TString em `va`. rule A: len@0x0C data@0x10 (a que fechou a ROTA A); rule B: len@0x10 data@0x14.
static bool valid_tstring(HANDLE h, uint64_t va, char* rule, size_t rulesz, int* len_out, double* pratio, bool* nul_ok) {
    const int cand[2][2] = { {0x0C, 0x10}, {0x10, 0x14} };
    for (int i = 0; i < 2; i++) {
        uint32_t len = 0;
        if (!ReadProcessMemory(h, (LPCVOID)(uintptr_t)(va + cand[i][0]), &len, 4, NULL)) continue;
        if (len == 0 || len > 0x40000) continue;
        unsigned char body[64] = {0};
        size_t want = len < 64 ? len : 64;
        SIZE_T got = 0;
        if (!ReadProcessMemory(h, (LPCVOID)(uintptr_t)(va + cand[i][1]), body, want, &got) || got != want) continue;
        double pr = 0; printable_ratio(body, want, &pr);
        unsigned char nul = 0xFF;
        bool noread = !ReadProcessMemory(h, (LPCVOID)(uintptr_t)(va + cand[i][1] + len), &nul, 1, NULL);
        if (pr < 0.75 && want >= 8) continue;
        if (noread) continue;
        if (nul != 0) continue;         // sem NUL em data+len: nao e' TString
        _snprintf_s(rule, rulesz, _TRUNCATE, i == 0 ? "len@0x0C,data@0x10" : "len@0x10,data@0x14");
        *len_out = (int)len; *pratio = pr; *nul_ok = true;
        return true;
    }
    return false;
}

static bool valid_classname(HANDLE h, uint64_t va, char* out, size_t n) {
    uint64_t cd = 0;
    if (!ReadProcessMemory(h, (LPCVOID)(uintptr_t)(va + OFF_INST_CLASSDESC), &cd, 8, NULL) || !rbx::is_ptr(cd)) return false;
    uint64_t np = 0;
    if (!ReadProcessMemory(h, (LPCVOID)(uintptr_t)(cd + OFF_CLASSDESC_NAME), &np, 8, NULL)) return false;
    // o nome pode estar inline (POD) ou ser ponteiro: aceita as duas formas e marca qual
    if (rbx::read_str(np, out, (int)n)) return true;
    if (rbx::read_str(cd + OFF_CLASSDESC_NAME, out, (int)n)) return true;
    return false;
}

static int cmd_valid(int argc, char** argv) {
    // posicionais: valid <validador> <va>  (flags com valor sao puladas)
    const char* what = NULL; const char* vahex = NULL;
    for (int i = 2; i < argc; i++) {
        if (argv[i][0] == '-') {
            if (!strcmp(argv[i], "--k") || !strcmp(argv[i], "--sizek") || !strcmp(argv[i], "--code") ||
                !strcmp(argv[i], "--sizecode") || !strcmp(argv[i], "--max")) i++;
            continue;
        }
        if (!what) what = argv[i];
        else if (!vahex) vahex = argv[i];
    }
    if (!what) { printf("{\"ok\":false,\"verdict\":\"instrumento_invalido\",\"error\":\"validador ausente\"}\n"); return V_BADINSTR; }
    if (!vahex) { printf("{\"ok\":false,\"verdict\":\"instrumento_invalido\",\"error\":\"VA ausente\"}\n"); return V_BADINSTR; }
    uint64_t va = _strtoui64(vahex, NULL, 0);
    bool plant = has(argc, argv, "--plant");

    int planted_ok = -1, planted_neg = -1;   // -1 = nao executado
    uint64_t plant_va = 0;

    if (plant) {
        if (!_stricmp(what, "tstring")) {
            unsigned char page[0x1000];
            memset(page, 0, sizeof(page));
            const char* s = "HV2_TSTRING_PROBE";
            uint32_t len = (uint32_t)strlen(s);
            memcpy(page + 0x0C, &len, 4);
            memcpy(page + 0x10, s, len);
            void* mem = VirtualAllocEx(g_t.h, NULL, 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
            if (mem && WriteProcessMemory(g_t.h, mem, page, sizeof(page), NULL)) {
                plant_va = (uint64_t)(uintptr_t)mem;
                char rule[48]; int l2 = 0; double pr = 0; bool nul = false;
                planted_ok = valid_tstring(g_t.h, plant_va, rule, sizeof(rule), &l2, &pr, &nul) ? 1 : 0;
                // controle negativo: pagina zerada (len=0 -> tem de ser rejeitada)
                memset(page, 0, sizeof(page));
                WriteProcessMemory(g_t.h, mem, page, sizeof(page), NULL);
                planted_neg = valid_tstring(g_t.h, plant_va, rule, sizeof(rule), &l2, &pr, &nul) ? 0 : 1;
            }
        } else if (!_stricmp(what, "classname")) {
            unsigned char page[0x1000];
            memset(page, 0, sizeof(page));
            const char* cls = "HV2PlantedClass";
            void* mem = VirtualAllocEx(g_t.h, NULL, 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
            void* mem2 = VirtualAllocEx(g_t.h, NULL, 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
            if (mem && mem2) {
                plant_va = (uint64_t)(uintptr_t)mem;
                uint64_t inst = plant_va, cd = (uint64_t)(uintptr_t)mem2;
                uint64_t nameptr = inst + 0x100;
                WriteProcessMemory(g_t.h, (LPVOID)(uintptr_t)(inst + OFF_INST_CLASSDESC), &cd, 8, NULL);
                WriteProcessMemory(g_t.h, (LPVOID)(uintptr_t)(cd + OFF_CLASSDESC_NAME), &nameptr, 8, NULL);
                WriteProcessMemory(g_t.h, (LPVOID)(uintptr_t)nameptr, cls, strlen(cls) + 1, NULL);
                char got[64] = {0};
                planted_ok = valid_classname(g_t.h, inst, got, sizeof(got)) ? 1 : 0;
                // negativo: classdesc zerada
                uint64_t zero = 0;
                WriteProcessMemory(g_t.h, (LPVOID)(uintptr_t)(inst + OFF_INST_CLASSDESC), &zero, 8, NULL);
                planted_neg = valid_classname(g_t.h, inst, got, sizeof(got)) ? 0 : 1;
            }
        }
    }

    Sink k;
    k.put("{\"ok\":true,\"cmd\":\"valid\",\"validator\":\"%s\",\"va\":\"0x%llX\",\"plant\":%s", what,
          (unsigned long long)va, plant ? "true" : "false");
    int v = V_OK;
    const char* verdict = "ok";
    bool accepted = false;

    if (!_stricmp(what, "tstring") || !_stricmp(what, "ts")) {
        char rule[48] = {0}; int len = 0; double pr = 0; bool nul = false;
        accepted = valid_tstring(g_t.h, va, rule, sizeof(rule), &len, &pr, &nul);
        if (accepted) {
            unsigned char body[65] = {0};
            SIZE_T got = 0;
            ReadProcessMemory(g_t.h, (LPCVOID)(uintptr_t)(va + (strstr(rule, "0x0C") ? 0x10 : 0x14)), body, len < 64 ? len : 64, &got);
            k.put(",\"accepted\":true,\"rule\":\"%s\",\"len\":%d,\"printable\":%.3f,\"nul_at_len\":true,\"text\":\"", rule, len, pr);
            std::string o; jesc(o, (const char*)body, got); k.put("%s\",\"bytes_hex\":\"", o.c_str());
            char hx[140] = {0}; for (int i = 0; i < (int)got && i < 64; i++) { char t[4]; _snprintf_s(t, sizeof(t), _TRUNCATE, "%02X", body[i]); strcat_s(hx, sizeof(hx), t); }
            k.put("%s\"", hx);
        } else k.put(",\"accepted\":false");
    } else if (!_stricmp(what, "classname")) {
        char nm[64] = {0};
        accepted = valid_classname(g_t.h, va, nm, sizeof(nm));
        k.put(",\"accepted\":%s", accepted ? "true" : "false");
        if (accepted) { std::string o; jesc(o, nm, strlen(nm)); k.put(",\"class\":\"%s\"", o.c_str()); }
    } else if (!_stricmp(what, "proto")) {
        // inv: k < sizek, code legivel, 0 < sizecode < 8 MiB. Offsets sao declarados (--k/--sizek/--code/--sizecode).
        uint64_t ok_ = flag_u64(argc, argv, "--k", 0x20), ok_sz = flag_u64(argc, argv, "--sizek", 0x28);
        uint64_t oc = flag_u64(argc, argv, "--code", 0x30), oc_sz = flag_u64(argc, argv, "--sizecode", 0x38);
        uint32_t k_, sizek; uint64_t code; uint32_t sizecode;
        bool r1 = ReadProcessMemory(g_t.h, (LPCVOID)(uintptr_t)(va + ok_), &k_, 4, NULL) != 0;
        bool r2 = ReadProcessMemory(g_t.h, (LPCVOID)(uintptr_t)(va + ok_sz), &sizek, 4, NULL) != 0;
        bool r3 = ReadProcessMemory(g_t.h, (LPCVOID)(uintptr_t)(va + oc), &code, 8, NULL) != 0;
        bool r4 = ReadProcessMemory(g_t.h, (LPCVOID)(uintptr_t)(va + oc_sz), &sizecode, 4, NULL) != 0;
        Reg rr; bool inreg = next_region(g_t.h, code, &rr) && code >= rr.base && code < rr.base + rr.size;
        accepted = r1 && r2 && r3 && r4 && k_ < sizek && sizecode > 0 && sizecode < (8u << 20) && inreg && prot_exec(rr.prot);
        k.put(",\"accepted\":%s,\"fields\":{\"k\":%u,\"sizek\":%u,\"code\":\"0x%llX\",\"sizecode\":%u},\"offsets\":{\"k\":\"0x%llX\",\"sizek\":\"0x%llX\",\"code\":\"0x%llX\",\"sizecode\":\"0x%llX\"},\"code_exec\":%s",
              accepted ? "true" : "false", r1 ? k_ : 0, r2 ? sizek : 0, (unsigned long long)(r3 ? code : 0), r4 ? sizecode : 0,
              (unsigned long long)ok_, (unsigned long long)ok_sz, (unsigned long long)oc, (unsigned long long)oc_sz,
              (inreg && prot_exec(rr.prot)) ? "true" : "false");
    } else if (!_stricmp(what, "luatable")) {
        uint64_t arr = 0; uint32_t n = 0;
        bool r1 = ReadProcessMemory(g_t.h, (LPCVOID)(uintptr_t)(va + 0x08), &arr, 8, NULL) != 0;
        bool r2 = ReadProcessMemory(g_t.h, (LPCVOID)(uintptr_t)(va + 0x10), &n, 4, NULL) != 0;
        accepted = r1 && r2 && (rbx::is_ptr(arr) || arr == 0) && n < (1u << 20);
        k.put(",\"accepted\":%s,\"fields\":{\"array\":\"0x%llX\",\"size\":%u}", accepted ? "true" : "false", (unsigned long long)arr, n);
    } else if (!_stricmp(what, "lua_state")) {
        // lua_State: pilha legivel e topo >= base (invariante fraca, mas falsificavel)
        uint64_t stk = 0, top = 0, base = 0;
        bool r1 = ReadProcessMemory(g_t.h, (LPCVOID)(uintptr_t)(va + 0x10), &stk, 8, NULL) != 0;
        bool r2 = ReadProcessMemory(g_t.h, (LPCVOID)(uintptr_t)(va + 0x18), &top, 8, NULL) != 0;
        bool r3 = ReadProcessMemory(g_t.h, (LPCVOID)(uintptr_t)(va + 0x20), &base, 8, NULL) != 0;
        accepted = r1 && r2 && r3 && rbx::is_ptr(stk) && top >= base && (top - base) < (1 << 24);
        k.put(",\"accepted\":%s,\"fields\":{\"stack\":\"0x%llX\",\"top\":\"0x%llX\",\"base\":\"0x%llX\"}",
              accepted ? "true" : "false", (unsigned long long)stk, (unsigned long long)top, (unsigned long long)base);
    } else {
        printf("{\"ok\":false,\"verdict\":\"instrumento_invalido\",\"error\":\"validador desconhecido: %s\"}\n", what);
        return V_BADINSTR;
    }

    if (plant) {
        k.put(",\"control\":{\"plant_va\":\"0x%llX\",\"positive_accepted\":%s,\"negative_rejected\":%s}",
              (unsigned long long)plant_va,
              planted_ok == 1 ? "true" : (planted_ok == 0 ? "false" : "null"),
              planted_neg == 1 ? "true" : (planted_neg == 0 ? "false" : "null"));
        k.put(",\"instrument_validated\":%s", (planted_ok == 1 && planted_neg == 1) ? "true" : "false");
    }
    // regra embutida: recusar veredito "nao e'" sem controle positivo
    if (!accepted) {
        if (!plant || planted_ok != 1 || planted_neg != 1) { verdict = "instrumento_invalido"; v = V_BADINSTR; }
        else { verdict = "sem_premissa"; v = V_NOPREMISE; }
    }
    k.put(",\"verdict\":\"%s\"", verdict);
    emit_session(&k);
    int rc = emit(&k, v, verdict);
    if (plant_va) VirtualFreeEx(g_t.h, (LPVOID)(uintptr_t)plant_va, 0, MEM_RELEASE);
    return rc;
}

// ================================================================ offsets
struct OffCheck { const char* name; const char* kind; uint32_t off; };
// registro de offsets medidos: estado live|dead + a evidencia que matou
static int cmd_offsets(int argc, char** argv) {
    const char* sub = first_pos(argc, argv);
    const char* regpath = "C:\\hv\\hv-offsets.jsonl";
    if (sub && !_stricmp(sub, "list")) {
        Sink k;
        k.put("{\"ok\":true,\"cmd\":\"offsets\",\"sub\":\"list\",\"file\":\"%s\",\"lines\":[", jstr(regpath).c_str());
        FILE* f = NULL; fopen_s(&f, regpath, "rb");
        int n = 0;
        if (f) {
            char line[1024];
            while (fgets(line, sizeof(line), f)) {
                size_t l = strlen(line); while (l && (line[l - 1] == '\n' || line[l - 1] == '\r')) line[--l] = 0;
                if (!l) continue;
                k.put("%s%s", n ? "," : "", line);
                n++;
            }
            fclose(f);
        }
        k.put("],\"count\":%d", n);
        emit_session(&k);
        return emit(&k, V_OK, "ok");
    }
    if (sub && !_stricmp(sub, "record")) {
        const char* nth = NULL;
        for (int i = 3; i < argc; i++) if (argv[i][0] != '-') { nth = argv[i]; break; }
        if (!nth) { printf("{\"ok\":false,\"verdict\":\"instrumento_invalido\",\"error\":\"uso: offsets record NAME=VA\"}\n"); return V_BADINSTR; }
        char nm[64] = {0};
        const char* eq = strchr(nth, '=');
        size_t l = eq ? (size_t)(eq - nth) : strlen(nth);
        if (l >= sizeof(nm)) l = sizeof(nm) - 1;
        memcpy(nm, nth, l);
        uint64_t va = eq ? _strtoui64(eq + 1, NULL, 0) : 0;
        unsigned char b[16] = {0};
        SIZE_T got = 0;
        bool rd = ReadProcessMemory(g_t.h, (LPCVOID)(uintptr_t)va, b, 8, &got) && got == 8;
        char hx[40] = {0};
        for (int i = 0; i < 8; i++) { char t[4]; _snprintf_s(t, sizeof(t), _TRUNCATE, "%02X", b[i]); strcat_s(hx, sizeof(hx), t); }
        Sink k;
        k.put("{\"ok\":true,\"cmd\":\"offsets\",\"sub\":\"record\",\"name\":\"%s\",\"va\":\"0x%llX\",\"readable\":%s,\"hex\":\"%s\"",
              nm, (unsigned long long)va, rd ? "true" : "false", rd ? hx : "");
        if (rd) {
            FILE* f = NULL; fopen_s(&f, regpath, "ab");
            if (f) {
                fprintf(f, "{\"name\":\"%s\",\"va\":\"0x%llX\",\"hex\":\"%s\",\"base\":\"0x%llX\",\"build\":\"%s\",\"sid\":\"%llX\",\"ts\":\"%s\"}\n",
                        nm, (unsigned long long)va, hx, (unsigned long long)g_t.base, g_t.build, g_t.start, iso_now().c_str());
                fclose(f);
            }
        }
        emit_session(&k);
        k.put(",\"verdict\":\"%s\"", rd ? "ok" : "sem_premissa");
        return emit(&k, rd ? V_OK : V_NOPREMISE, "ok");
    }
    // check: nomes separados por virgula
    const char* list = NULL;
    for (int i = 3; i < argc; i++) if (argv[i][0] != '-') { list = argv[i]; break; }
    if (!list) { printf("{\"ok\":false,\"verdict\":\"instrumento_invalido\",\"error\":\"uso: offsets check OFF_A,OFF_B\"}\n"); return V_BADINSTR; }
    struct Entry { const char* name; const char* kind; uint64_t off; };
    static const Entry table[] = {
        { "OFF_TS_PTR",        "ptr",   OFF_TS_PTR },
        { "OFF_TS_MAXFPS",     "u32",   OFF_TS_MAXFPS },
        { "OFF_TS_JOBS_START", "ptr",   OFF_TS_JOBS_START },
        { "OFF_TS_JOBS_END",   "ptr",   OFF_TS_JOBS_END },
        { "OFF_DM_SCRCTX",     "ptr",   OFF_DM_SCRCTX },
        { "OFF_DM_PLACEID",    "u64vs", OFF_DM_PLACEID },
        { "OFF_DM_GAMEID",     "u64vs", OFF_DM_GAMEID },
        { "OFF_DM_WORKSPACE",  "ptrws", OFF_DM_WORKSPACE },
        { "OFF_DM_JOBID",      "str",   OFF_DM_JOBID },
        { "OFF_FDM_PTR",       "ptr",   OFF_FDM_PTR },
        { "OFF_FDM_REALDM",    "ptr",   OFF_FDM_REALDM },
        { "OFF_VE_PTR",        "ptr",   OFF_VE_PTR },
        { "OFF_INST_CHILDREN", "ptr",   OFF_INST_CHILDREN },
        { "OFF_INST_NAME",     "ptr",   OFF_INST_NAME },
        { "OFF_SCR_BC_PTR",    "ptr",   OFF_SCR_BC_PTR },
        { "OFF_PART_PRIM",     "ptr",   OFF_PART_PRIM },
        { "OFF_PRIM_POS",      "flt3",  OFF_PRIM_POS },
        { "OFF_HUM_WALKSPEED", "flt",   OFF_HUM_WALKSPEED },
    };
    uint64_t dm = dm_cheap();
    Sink k;
    k.put("{\"ok\":true,\"cmd\":\"offsets\",\"sub\":\"check\",\"dm\":\"0x%llX\",\"checks\":[", (unsigned long long)dm);
    int first = 1, dead = 0, live = 0, unknown = 0;
    std::string s(list);
    size_t p = 0;
    while (p <= s.size()) {
        size_t q = s.find(',', p);
        if (q == std::string::npos) q = s.size();
        std::string name = s.substr(p, q - p);
        p = q + 1;
        if (name.empty()) continue;
        const Entry* e = NULL;
        for (auto& t : table) if (!_stricmp(t.name, name.c_str())) { e = &t; break; }
        if (!e) {
            if (!first) k.put(",");
            k.put("{\"name\":\"%s\",\"verdict\":\"desconhecido\",\"evidence\":\"nao esta na tabela\"}", name.c_str());
            unknown++; first = 0;
            continue;
        }
        // base de aplicacao: OFF_FDM/OFF_TS/OFF_VE sao da imagem; o resto e' relativo ao DM
        bool imgrel = !strncmp(e->name, "OFF_FDM", 7) || !strncmp(e->name, "OFF_TS", 6) || !strncmp(e->name, "OFF_VE", 6);
        uint64_t va = imgrel ? g_t.base + e->off : (dm ? dm + e->off : 0);
        bool readable = false; char hx[80] = {0}; uint64_t v = 0;
        if (va) {
            unsigned char b[16] = {0}; SIZE_T got = 0;
            readable = ReadProcessMemory(g_t.h, (LPCVOID)(uintptr_t)va, b, 8, &got) && got == 8;
            if (readable) { memcpy(&v, b, 8); for (int i = 0; i < 8; i++) { char t[4]; _snprintf_s(t, sizeof(t), _TRUNCATE, "%02X", b[i]); strcat_s(hx, sizeof(hx), t); } }
        }
        const char* verdict = "unknown"; std::string ev;
        if (!va) { verdict = "unknown"; ev = "sem base (dm nao resolvido)"; unknown++; }
        else if (!readable) { verdict = "dead"; ev = "ilegivel"; dead++; }
        else if (!strcmp(e->kind, "ptr")) {
            if (rbx::is_ptr(v)) { verdict = "live"; ev = "ponteiro plausivel"; live++; }
            else { verdict = "dead"; char t[96]; _snprintf_s(t, sizeof(t), _TRUNCATE, "*(0x%llX)=0x%llX nao e' ponteiro", (unsigned long long)va, (unsigned long long)v); ev = t; dead++; }
        } else if (!strcmp(e->kind, "u32")) {
            uint32_t v32; memcpy(&v32, &v, 4);
            if (v32 > 0 && v32 < 1000) { verdict = "live"; ev = "valor plausivel (fps)"; live++; }
            else { verdict = "dead"; char t[96]; _snprintf_s(t, sizeof(t), _TRUNCATE, "*(0x%llX)=%u fora de 0..1000", (unsigned long long)va, v32); ev = t; dead++; }
        } else if (!strcmp(e->kind, "u64vs")) {
            uint64_t place = dm ? rbx::r64(dm + OFF_DM_PLACEID) : 0;
            if (v != 0 && v < 0xFFFFFFFFULL) { verdict = "live"; ev = "id plausivel"; live++; }
            else { verdict = "dead"; char t[96]; _snprintf_s(t, sizeof(t), _TRUNCATE, "*(0x%llX)=0x%llX implausivel", (unsigned long long)va, (unsigned long long)v); ev = t; dead++; }
            (void)place;
        } else if (!strcmp(e->kind, "ptrws")) {
            char nm[64] = {0};
            uint64_t nptr = rbx::r64(v + OFF_INST_NAME);
            bool named = rbx::is_ptr(nptr) ? rbx::read_str(nptr, nm, sizeof(nm)) : rbx::read_str(v + OFF_INST_NAME, nm, sizeof(nm));
            if (rbx::is_ptr(v) && named && !strcmp(nm, "Workspace")) { verdict = "live"; ev = "aponta para Workspace"; live++; }
            else { verdict = "dead"; ev = "nao aponta para Workspace"; dead++; }
        } else if (!strcmp(e->kind, "str")) {
            char txt[96] = {0};
            bool ok = rbx::read_str(va, txt, sizeof(txt));
            if (ok && txt[0]) { verdict = "live"; ev = "string legivel"; live++; }
            else { verdict = "dead"; ev = "string ilegivel/vazia"; dead++; }
        } else if (!strcmp(e->kind, "flt3")) {
            float f[3]; memcpy(f, &v, 8);
            if (fabsf(f[0]) < 1e6f) { verdict = "live"; char t[96]; _snprintf_s(t, sizeof(t), _TRUNCATE, "float3 plausivel %.2f", f[0]); ev = t; live++; }
            else { verdict = "dead"; ev = "float3 implausivel"; dead++; }
        } else if (!strcmp(e->kind, "flt")) {
            float f; memcpy(&f, &v, 4);
            if (f > 0.0f && f < 5000.0f) { verdict = "live"; char t[96]; _snprintf_s(t, sizeof(t), _TRUNCATE, "float plausivel %.2f", f); ev = t; live++; }
            else { verdict = "dead"; ev = "float implausivel"; dead++; }
        }
        if (!first) k.put(",");
        k.put("{\"name\":\"%s\",\"off\":\"0x%X\",\"base\":\"%s\",\"va\":\"0x%llX\",\"hex\":\"%s\",\"verdict\":\"%s\",\"evidence\":\"%s\"}",
              e->name, e->off, imgrel ? "image" : "dm", (unsigned long long)va, hx, verdict, ev.c_str());
        first = 0;
    }
    k.put("],\"live\":%d,\"dead\":%d,\"unknown\":%d", live, dead, unknown);
    emit_session(&k);
    const char* verdict = dead ? "sem_premissa" : "ok";
    k.put(",\"verdict\":\"%s\"", verdict);
    return emit(&k, dead ? V_NOPREMISE : V_OK, verdict);
}

// ================================================================ modulos (PEB)
struct Mod { uint64_t base, size; char name[96]; };

static bool walk_modules(std::vector<Mod>* out) {
    typedef LONG(NTAPI* NtQIP_t)(HANDLE, ULONG, void*, ULONG, PULONG);
    NtQIP_t q = (NtQIP_t)GetProcAddress(GetModuleHandleA("ntdll.dll"), "NtQueryInformationProcess");
    if (!q) return false;
    struct PBI { void* r1; void* peb; void* r2[2]; unsigned long long pid; void* r3; } pbi;
    memset(&pbi, 0, sizeof(pbi));
    ULONG rl = 0;
    if (q(g_t.h, 0, &pbi, sizeof(pbi), &rl) < 0 || !pbi.peb) return false;
    uint64_t ldr = 0;
    if (!ReadProcessMemory(g_t.h, (LPCVOID)((uint64_t)pbi.peb + 0x18), &ldr, 8, NULL) || !ldr) return false;
    uint64_t head = 0;
    if (!ReadProcessMemory(g_t.h, (LPCVOID)(ldr + 0x10), &head, 8, NULL) || !head) return false;
    uint64_t e = head;
    for (int i = 0; i < 512; i++) {
        uint64_t flink = 0, dllbase = 0, sizeimg = 0;
        if (!ReadProcessMemory(g_t.h, (LPCVOID)(uintptr_t)e, &flink, 8, NULL) || !flink) break;
        if (!ReadProcessMemory(g_t.h, (LPCVOID)(uintptr_t)(e + 0x30), &dllbase, 8, NULL)) break;
        if (!ReadProcessMemory(g_t.h, (LPCVOID)(uintptr_t)(e + 0x40), &sizeimg, 8, NULL)) break;
        unsigned short blen = 0; uint64_t bbuf = 0;
        ReadProcessMemory(g_t.h, (LPCVOID)(uintptr_t)(e + 0x58), &blen, 2, NULL);
        ReadProcessMemory(g_t.h, (LPCVOID)(uintptr_t)(e + 0x60), &bbuf, 8, NULL);
        Mod m; memset(&m, 0, sizeof(m));
        m.base = dllbase; m.size = sizeimg;
        if (bbuf && blen) {
            wchar_t w[96] = {0};
            int n = blen / 2; if (n > 95) n = 95;
            if (ReadProcessMemory(g_t.h, (LPCVOID)(uintptr_t)bbuf, w, n * 2, NULL))
                WideCharToMultiByte(CP_ACP, 0, w, n, m.name, sizeof(m.name) - 1, NULL, NULL);
        }
        if (m.base) out->push_back(m);
        if (flink == head) break;
        e = flink;
    }
    return !out->empty();
}

// ================================================================ .pdata
struct FuncRange { uint32_t begin, end, unwind; };

static uint32_t g_pd_rva = 0, g_pd_size = 0, g_pd_magic = 0;
static const char* g_pd_src = "memoria";
static char g_pd_why[160] = "";

// .pdata: tenta a cabeca PE EM MEMORIA e cai para o arquivo em disco do MESMO build.
// MEDIDO 2026-11-20: o Hyperion zera o DataDirectory[3] (ExceptionTable) na imagem mapeada
// (dd3 lido em base+0x1F0 = 00000000 00000000), entao "sem .pdata" nao e' ausencia de tabela —
// e' cabeca higienizada. O arquivo em disco e' a unica fonte fiel; o TimeDateStamp confere o build.
static bool pdata_from_memory(std::vector<FuncRange>* out) {
    unsigned char hdr[0x1000] = {0};
    SIZE_T got = 0;
    if (!ReadProcessMemory(g_t.h, (LPCVOID)(uintptr_t)g_t.base, hdr, sizeof(hdr), &got) || got < 0x200) {
        _snprintf_s(g_pd_why, sizeof(g_pd_why), _TRUNCATE, "cabeca ilegivel (got=%zu)", (size_t)got); return false; }
    uint32_t lfanew = 0; memcpy(&lfanew, hdr + 0x3C, 4);
    if (lfanew + 0xA8 > got) { _snprintf_s(g_pd_why, sizeof(g_pd_why), _TRUNCATE, "lfanew=0x%X fora de got=%zu", lfanew, (size_t)got); return false; }
    uint16_t magic = 0; memcpy(&magic, hdr + lfanew + 0x18, 2);
    uint64_t dd0 = (magic == 0x20B) ? (lfanew + 0x88) : (lfanew + 0x78);
    uint64_t ddoff = dd0 + 8 * 3;
    uint32_t exrva = 0, exsize = 0;
    memcpy(&exrva, hdr + ddoff, 4); memcpy(&exsize, hdr + ddoff + 4, 4);
    g_pd_rva = exrva; g_pd_size = exsize; g_pd_magic = magic;
    if (!exrva || !exsize || exsize > (24u << 20)) {
        _snprintf_s(g_pd_why, sizeof(g_pd_why), _TRUNCATE, "dd3 na cabeca mapeada: rva=0x%X size=%u (cabeca higienizada)", exrva, exsize); return false; }
    std::vector<unsigned char> buf(exsize);
    SIZE_T g2 = 0;
    if (!ReadProcessMemory(g_t.h, (LPCVOID)(uintptr_t)(g_t.base + exrva), buf.data(), exsize, &g2) || g2 < 12) return false;
    for (size_t i = 0; i + 12 <= g2; i += 12) {
        FuncRange f;
        memcpy(&f.begin, buf.data() + i, 4);
        memcpy(&f.end, buf.data() + i + 4, 4);
        memcpy(&f.unwind, buf.data() + i + 8, 4);
        if (f.begin && f.end > f.begin) out->push_back(f);
    }
    return !out->empty();
}

static bool pdata_from_file(std::vector<FuncRange>* out) {
    if (!g_t.exe[0]) { _snprintf_s(g_pd_why, sizeof(g_pd_why), _TRUNCATE, "caminho do exe vazio"); return false; }
    FILE* f = NULL; fopen_s(&f, g_t.exe, "rb");
    if (!f) { _snprintf_s(g_pd_why, sizeof(g_pd_why), _TRUNCATE, "arquivo nao aberto: %s", g_t.exe); return false; }
    unsigned char hdr[0x1000];
    size_t got = fread(hdr, 1, sizeof(hdr), f);
    if (got < 0x200) { fclose(f); return false; }
    uint32_t lfanew = 0; memcpy(&lfanew, hdr + 0x3C, 4);
    if (lfanew + 0x100 > got) { fclose(f); return false; }
    uint32_t tds = 0; memcpy(&tds, hdr + lfanew + 0x08, 4);
    if (g_t.tds && tds != g_t.tds) { _snprintf_s(g_pd_why, sizeof(g_pd_why), _TRUNCATE, "build do arquivo difere (file=%08X img=%08X)", tds, g_t.tds); fclose(f); return false; }
    uint16_t magic = 0; memcpy(&magic, hdr + lfanew + 0x18, 2);
    uint64_t dd0 = (magic == 0x20B) ? (lfanew + 0x88) : (lfanew + 0x78);
    uint32_t exrva = 0, exsize = 0;
    memcpy(&exrva, hdr + dd0 + 24, 4); memcpy(&exsize, hdr + dd0 + 28, 4);
    g_pd_rva = exrva; g_pd_size = exsize; g_pd_magic = magic;
    if (!exrva || !exsize || exsize > (24u << 20)) { _snprintf_s(g_pd_why, sizeof(g_pd_why), _TRUNCATE, "dd3 no arquivo: rva=0x%X size=%u", exrva, exsize); fclose(f); return false; }
    uint16_t nsec = 0; memcpy(&nsec, hdr + lfanew + 0x06, 2);
    uint16_t optsz = 0; memcpy(&optsz, hdr + lfanew + 0x14, 2);
    size_t secoff = (size_t)lfanew + 0x18 + optsz;
    uint32_t rawptr = 0; bool found = false;
    for (int i = 0; i < nsec && secoff + 40 <= got; i++, secoff += 40) {
        uint32_t vsz = 0, va = 0, rawsz = 0, rp = 0;
        memcpy(&vsz, hdr + secoff + 0x08, 4);
        memcpy(&va, hdr + secoff + 0x0C, 4);
        memcpy(&rawsz, hdr + secoff + 0x10, 4);
        memcpy(&rp, hdr + secoff + 0x14, 4);
        uint32_t span = vsz > rawsz ? vsz : rawsz;
        if (exrva >= va && exrva < va + span) { rawptr = rp + (exrva - va); found = true; break; }
    }
    if (!found) { _snprintf_s(g_pd_why, sizeof(g_pd_why), _TRUNCATE, "secao de .pdata nao achada (exrva=0x%X)", exrva); fclose(f); return false; }
    std::vector<unsigned char> buf(exsize);
    if (fseek(f, (long)rawptr, SEEK_SET) != 0 || fread(buf.data(), 1, exsize, f) != exsize) { fclose(f); return false; }
    fclose(f);
    for (size_t i = 0; i + 12 <= exsize; i += 12) {
        FuncRange fr;
        memcpy(&fr.begin, buf.data() + i, 4);
        memcpy(&fr.end, buf.data() + i + 4, 4);
        memcpy(&fr.unwind, buf.data() + i + 8, 4);
        if (fr.begin && fr.end > fr.begin) out->push_back(fr);
    }
    g_pd_src = "arquivo";
    return !out->empty();
}

static bool load_pdata(uint64_t modbase, std::vector<FuncRange>* out) {
    if (pdata_from_memory(out)) { g_pd_src = "memoria"; return true; }
    out->clear();
    return pdata_from_file(out);
}

// ================================================================ threads
static int cmd_threads(int argc, char** argv) {
    unsigned long long t0 = GetTickCount64();
    int cap = flag_int(argc, argv, "--max", 400);
    int words = flag_int(argc, argv, "--stack-words", 256);
    int tickms = flag_int(argc, argv, "--tick", 0);
    if (tickms > 0) tick_begin(tickms, false);

    std::vector<Mod> mods;
    walk_modules(&mods);
    std::vector<FuncRange> pdata;
    bool pdata_ok = load_pdata(g_t.base, &pdata);
    auto in_func = [&](uint64_t va, FuncRange* out) -> bool {
        uint32_t rva = (uint32_t)(va - g_t.base);
        size_t lo = 0, hi = pdata.size();
        while (lo < hi) {
            size_t mid = (lo + hi) / 2;
            if (pdata[mid].begin <= rva) { if (rva < pdata[mid].end) { if (out) *out = pdata[mid]; return true; } lo = mid + 1; }
            else hi = mid;
        }
        return false;
    };

    Sink k;
    k.put("{\"ok\":true,\"cmd\":\"threads\",\"pdata\":{\"entries\":%zu,\"loaded\":%s,\"source\":\"%s\",\"rva\":\"0x%X\",\"size\":%u,\"magic\":\"0x%X\",\"why\":\"%s\"},\"modules\":%zu,\"threads\":[",
          pdata.size(), pdata_ok ? "true" : "false", g_pd_src, g_pd_rva, g_pd_size, g_pd_magic, jstr(g_pd_why).c_str(), mods.size());
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    int total = 0, in_mod = 0, other = 0, failed = 0, emitted = 0;
    int counterproof_err = 0;
    bool counterproof_done = false;
    if (snap != INVALID_HANDLE_VALUE) {
        THREADENTRY32 te; te.dwSize = sizeof(te);
        if (Thread32First(snap, &te)) do {
            if (te.th32OwnerProcessID != g_t.pid) continue;
            total++;
            if (emitted >= cap) continue;
            HANDLE ht = OpenThread(THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION | THREAD_SUSPEND_RESUME, FALSE, te.th32ThreadID);
            if (!ht) { failed++; continue; }
            __declspec(align(16)) CONTEXT ctx;
            memset(&ctx, 0, sizeof(ctx));
            ctx.ContextFlags = CONTEXT_FULL;
            bool ok = GetThreadContext(ht, &ctx) != 0;
            DWORD err = ok ? 0 : GetLastError();
            if (!counterproof_done) {
                // contraprova: CONTEXT desalinhado (buffer+8) tem de falhar com err=998
                char raw[sizeof(CONTEXT) + 32];
                CONTEXT* mis = (CONTEXT*)(raw + 8);
                if (((uintptr_t)mis & 15) != 0) {
                    memset(mis, 0, sizeof(CONTEXT));
                    mis->ContextFlags = CONTEXT_FULL;
                    ++mis->ContextFlags;   // garante desalinhamento observavel do ponteiro
                    if (!GetThreadContext(ht, mis)) counterproof_err = (int)GetLastError();
                    counterproof_done = true;
                }
            }
            const char* where = "fora_modulo";
            char modname[96] = "";
            for (auto& m : mods) {
                if (ctx.Rip >= m.base && ctx.Rip < m.base + m.size) {
                    where = "modulo"; _snprintf_s(modname, sizeof(modname), _TRUNCATE, "%s", m.name);
                    if (m.base == g_t.base) in_mod++; else other++;
                    break;
                }
            }
            if (strcmp(where, "modulo")) other++;
            FuncRange fr; bool hasf = in_func(ctx.Rip, &fr);
            // stack scan: candidatos a return address. Com .pdata valido, o candidato tem de cair
            // DENTRO de uma funcao da tabela; sem .pdata deste build (dd3 zerado), cai para faixa RX
            // de modulo — e o campo frame_mode diz qual regra foi usada (nao confundir os dois).
            uint64_t frames[16]; int nf = 0;
            if (words > 0) {
                std::vector<uint64_t> stk((size_t)words);
                SIZE_T got = 0;
                if (ReadProcessMemory(g_t.h, (LPCVOID)(uintptr_t)ctx.Rsp, stk.data(), words * 8, &got) && got >= 8) {
                    for (size_t i = 0; i < got / 8 && nf < 16; i++) {
                        uint64_t v = stk[i];
                        if (v < g_t.base) continue;
                        if (pdata_ok) {
                            FuncRange f2;
                            if (in_func(v - 1, &f2) || in_func(v, &f2)) frames[nf++] = v;
                        } else {
                            bool in_mod_rx = false;
                            for (auto& m : mods) {
                                if (v > m.base && v < m.base + m.size) {
                                    Reg rr;
                                    if (next_region(g_t.h, v, &rr) && prot_exec(rr.prot)) { in_mod_rx = true; }
                                    break;
                                }
                            }
                            if (in_mod_rx) frames[nf++] = v;
                        }
                    }
                }
            }
            if (emitted) k.put(",");
            k.put("{\"tid\":%u,\"rip\":\"0x%llX\",\"rsp\":\"0x%llX\",\"ctx_ok\":%s", te.th32ThreadID,
                  (unsigned long long)ctx.Rip, (unsigned long long)ctx.Rsp, ok ? "true" : "false");
            if (!ok) k.put(",\"err\":%lu", err);
            k.put(",\"where\":\"%s\",\"module\":\"%s\"", where, modname);
            if (hasf) k.put(",\"func\":{\"rva\":\"0x%X\",\"range\":[\"0x%X\",\"0x%X\"],\"unwind\":\"0x%X\",\"leaf\":%s}",
                            fr.begin, fr.begin, fr.end, fr.unwind, (fr.unwind == 0) ? "true" : "false");
            k.put(",\"frames_scan\":%d,\"frame_mode\":\"%s\"}", nf, pdata_ok ? "pdata" : "rx_scan");
            emitted++;
            CloseHandle(ht);
        } while (Thread32Next(snap, &te));
        CloseHandle(snap);
    }
    k.put("],\"count\":%d,\"returned\":%d,\"in_module\":%d,\"outside\":%d,\"ctx_failed\":%d,\"ms\":%llu",
          total, emitted, in_mod, other, failed, (unsigned long long)(GetTickCount64() - t0));
    k.put(",\"counterproof\":{\"unaligned_err\":%d,\"expected\":998,\"ok\":%s}", counterproof_err,
          counterproof_err == 998 ? "true" : "false");
    tick_end(&k);
    emit_session(&k);
    const char* verdict = (failed && !emitted) ? "instrumento_invalido" : "ok";
    k.put(",\"verdict\":\"%s\"", verdict);
    return emit(&k, (failed && !emitted) ? V_BADINSTR : V_OK, verdict);
}

// ================================================================ tick
static int cmd_tick(int argc, char** argv) {
    int ms = flag_int(argc, argv, "--ms", 2000);
    bool dry = has(argc, argv, "--dry");
    unsigned long long t0 = GetTickCount64();
    if (!tick_begin(ms, dry)) { printf("{\"ok\":false,\"verdict\":\"instrumento_invalido\",\"error\":\"thread de bait nao subiu\"}\n"); return V_BADINSTR; }
    Sleep((DWORD)ms);
    Sink k;
    k.put("{\"ok\":true,\"cmd\":\"tick\"");
    tick_end(&k);
    k.put(",\"ms\":%llu", (unsigned long long)(GetTickCount64() - t0));
    emit_session(&k);
    k.put(",\"verdict\":\"ok\"");
    return emit(&k, V_OK, "ok");
}

// ================================================================ snap / diff / restore
static int cmd_snap(int argc, char** argv) {
    const char* file = flag(argc, argv, "--file");
    char def[MAX_PATH];
    _snprintf_s(def, sizeof(def), _TRUNCATE, "C:\\hv\\hv2out\\snap-%llX.json", g_t.start);
    if (!file) file = def;
    CreateDirectoryA("C:\\hv\\hv2out", NULL);
    bool parts = has(argc, argv, "--parts");
    int cap = flag_int(argc, argv, "--max", 400);
    FILE* f = NULL;
    fopen_s(&f, file, "wb");
    if (!f) { printf("{\"ok\":false,\"verdict\":\"instrumento_invalido\",\"error\":\"nao gravou %s\"}\n", file); return V_BADINSTR; }
    fprintf(f, "{\"sid\":\"%llX\",\"base\":\"0x%llX\",\"build\":\"%s\",\"ts\":\"%s\"", g_t.start, (unsigned long long)g_t.base, g_t.build, iso_now().c_str());
    if (parts) {
        int n = 0;
        fprintf(f, ",\"parts\":[");
        uint64_t chr = 0;
        // personagem do local player
        {
            uint64_t dm = dm_cheap();
            // F5: services (Players/Workspace/...) sao filhos do DATAMODEL; o antigo ws+children nunca
            // continha "Players" -> snap --parts sempre vazio; o off OFF_PLAYERS_LOCAL (0x118) segue valido.
            uint64_t arr = rbx::is_ptr(dm) ? rbx::r64(dm + OFF_INST_CHILDREN) : 0;
            uint64_t s = rbx::is_ptr(arr) ? rbx::r64(arr) : 0, e = rbx::is_ptr(arr) ? rbx::r64(arr + OFF_INST_CHILD_END) : 0;
            int cnt = (rbx::is_ptr(s) && rbx::is_ptr(e) && e > s) ? (int)((e - s) / 8) : 0;
            for (int i = 0; i < cnt && !chr; i++) {
                uint64_t c = rbx::r64(s + i * 8);
                if (!rbx::is_ptr(c)) continue;
                char nm[64] = {0};
                uint64_t np = rbx::r64(c + OFF_INST_NAME);
                if (!(rbx::is_ptr(np) ? rbx::read_str(np, nm, sizeof(nm)) : rbx::read_str(c + OFF_INST_NAME, nm, sizeof(nm)))) continue;
                if (strcmp(nm, "Players")) continue;
                uint64_t lp = rbx::r64(c + OFF_PLAYERS_LOCAL);
                if (rbx::is_ptr(lp)) chr = rbx::r64(lp + OFF_PLAYER_CHAR);
            }
        }
        if (rbx::is_ptr(chr)) {
            uint64_t ca = rbx::r64(chr + OFF_INST_CHILDREN);
            uint64_t cs = rbx::is_ptr(ca) ? rbx::r64(ca) : 0, ce = rbx::is_ptr(ca) ? rbx::r64(ca + OFF_INST_CHILD_END) : 0;
            int cn = (rbx::is_ptr(cs) && rbx::is_ptr(ce) && ce > cs) ? (int)((ce - cs) / 8) : 0;
            for (int i = 0; i < cn && n < cap; i++) {
                uint64_t p = rbx::r64(cs + i * 8);
                if (!rbx::is_ptr(p)) continue;
                uint64_t prim = rbx::r64(p + OFF_PART_PRIM);
                if (!rbx::is_ptr(prim)) continue;
                char nm[64] = {0};
                uint64_t np = rbx::r64(p + OFF_INST_NAME);
                if (!(rbx::is_ptr(np) ? rbx::read_str(np, nm, sizeof(nm)) : rbx::read_str(p + OFF_INST_NAME, nm, sizeof(nm)))) continue;
                float pos[3] = {0}, rot[9] = {0};
                if (!rbx::mem_read(prim + OFF_PRIM_POS, pos, 12)) continue;
                rbx::mem_read(prim + OFF_PRIM_ROT, rot, 12);
                std::string o; jesc(o, nm, strlen(nm));
                fprintf(f, "%s{\"name\":\"%s\",\"inst\":\"0x%llX\",\"prim\":\"0x%llX\",\"pos\":[%.6f,%.6f,%.6f],\"rot\":[%.6f,%.6f,%.6f]\"}",
                        n ? "," : "", o.c_str(), (unsigned long long)p, (unsigned long long)prim,
                        pos[0], pos[1], pos[2], rot[0], rot[1], rot[2]);
                n++;
            }
        }
        fprintf(f, "],\"parts_count\":%d", n);
        fclose(f);
        Sink k;
        k.put("{\"ok\":true,\"cmd\":\"snap\",\"kind\":\"parts\",\"file\":\"%s\",\"parts\":%d", jstr(file).c_str(), n);
        emit_session(&k);
        k.put(",\"verdict\":\"%s\"", n ? "ok" : "sem_premissa");
        return emit(&k, n ? V_OK : V_NOPREMISE, "ok");
    }
    // mapa de regioes
    fprintf(f, ",\"regions\":[");
    uint64_t addr = 0; Reg r; int n = 0;
    while (next_region(g_t.h, addr, &r)) {
        fprintf(f, "%s{\"b\":\"0x%llX\",\"s\":%llu,\"st\":%u,\"t\":%u,\"p\":%u}",
                n ? "," : "", (unsigned long long)r.base, (unsigned long long)r.size, r.state, r.type, r.prot);
        n++;
        addr = r.base + r.size;
        if (addr > 0x00007FFFFFFFFFFFULL) break;
    }
    fprintf(f, "]}");
    fclose(f);
    Sink k;
    k.put("{\"ok\":true,\"cmd\":\"snap\",\"kind\":\"regions\",\"file\":\"%s\",\"regions\":%d", jstr(file).c_str(), n);
    emit_session(&k);
    k.put(",\"verdict\":\"ok\"");
    return emit(&k, V_OK, "ok");
}

// le o arquivo de snapshot e devolve sid + regioes minimas (b,s,p)
static bool load_snap(const char* file, unsigned long long* sid, std::string* body) {
    FILE* f = NULL; fopen_s(&f, file, "rb");
    if (!f) return false;
    char buf[1 << 16];
    size_t n;
    body->clear();
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) body->append(buf, n);
    fclose(f);
    size_t p = body->find("\"sid\":\"");
    if (p != std::string::npos) *sid = strtoull(body->c_str() + p + 7, NULL, 16);
    return true;
}

static int cmd_diff(int argc, char** argv) {
    const char* file = flag(argc, argv, "--file");
    if (!file) {
        char def[MAX_PATH];
        _snprintf_s(def, sizeof(def), _TRUNCATE, "C:\\hv\\hv2out\\snap-%llX.json", g_t.start);
        file = def;
    }
    std::string body; unsigned long long sid = 0;
    if (!load_snap(file, &sid, &body)) { printf("{\"ok\":false,\"verdict\":\"sem_premissa\",\"error\":\"snapshot nao lido: %s\"}\n", file); return V_NOPREMISE; }
    // parse regioes do snapshot
    struct R2 { uint64_t b, s; uint32_t p; };
    std::vector<R2> old;
    size_t pos = 0;
    while ((pos = body.find("{\"b\":\"0x", pos)) != std::string::npos) {
        R2 e;
        e.b = strtoull(body.c_str() + pos + 6, NULL, 16);
        size_t ps = body.find("\"s\":", pos);
        size_t pp = body.find("\"p\":", pos);
        if (ps == std::string::npos || pp == std::string::npos) break;
        e.s = strtoull(body.c_str() + ps + 4, NULL, 10);
        e.p = (uint32_t)strtoul(body.c_str() + pp + 4, NULL, 10);
        old.push_back(e);
        pos = pp;
    }
    std::sort(old.begin(), old.end(), [](const R2& a, const R2& b) { return a.b < b.b; });
    auto find_old = [&](uint64_t b, const R2** out) -> bool {
        size_t lo = 0, hi = old.size();
        while (lo < hi) {
            size_t m = (lo + hi) / 2;
            if (old[m].b == b) { *out = &old[m]; return true; }
            if (old[m].b < b) lo = m + 1; else hi = m;
        }
        return false;
    };
    uint64_t addr = 0; Reg r;
    int new_rx = 0, gone_pages_total = 0, prot_changes = 0, regions_now = 0;
    unsigned long long new_rx_bytes = 0;
    std::vector<std::string> detail;   // cap 20
    std::vector<uint64_t> seen;
    while (next_region(g_t.h, addr, &r)) {
        regions_now++;
        const R2* o = NULL;
        bool isnew = !find_old(r.base, &o);
        if (isnew && r.state == MEM_COMMIT && prot_exec(r.prot)) {
            new_rx++; new_rx_bytes += r.size;
            if (detail.size() < 20) {
                char b[192]; char pn[24];
                _snprintf_s(b, sizeof(b), _TRUNCATE, "{\"kind\":\"new_rx\",\"base\":\"0x%llX\",\"size\":%llu,\"protect\":\"%s\",\"type\":\"%s\"}",
                            (unsigned long long)r.base, (unsigned long long)r.size, prot_name(r.prot, pn, sizeof(pn)), type_name(r.type));
                detail.push_back(b);
            }
        } else if (!isnew && o->s == r.size && o->p != r.prot) {
            prot_changes++;
            if (detail.size() < 20) {
                char b[192]; char pn[24], po[24];
                _snprintf_s(b, sizeof(b), _TRUNCATE, "{\"kind\":\"protect_changed\",\"base\":\"0x%llX\",\"from\":\"%s\",\"to\":\"%s\"}",
                            (unsigned long long)r.base, prot_name(o->p, po, sizeof(po)), prot_name(r.prot, pn, sizeof(pn)));
                detail.push_back(b);
            }
        }
        seen.push_back(r.base);
        addr = r.base + r.size;
        if (addr > 0x00007FFFFFFFFFFFULL) break;
    }
    // regioes que sumiram: contagem de paginas
    for (auto& o : old) {
        if (!std::binary_search(seen.begin(), seen.end(), o.b)) gone_pages_total += (int)(o.s >> 12);
    }
    Sink k;
    k.put("{\"ok\":true,\"cmd\":\"diff\",\"file\":\"%s\",\"snap_sid\":\"%llX\",\"now_sid\":\"%llX\",\"same_session\":%s",
          jstr(file).c_str(), sid, g_t.start, (sid && sid == g_t.start) ? "true" : "false");
    k.put(",\"regions_now\":%d,\"regions_snap\":%zu,\"new_rx_regions\":%d,\"new_rx_bytes\":%llu,\"gone_pages\":%d,\"protect_changes\":%d",
          regions_now, old.size(), new_rx, new_rx_bytes, gone_pages_total, prot_changes);
    k.put(",\"detail\":[");
    for (size_t i = 0; i < detail.size(); i++) k.put("%s%s", i ? "," : "", detail[i].c_str());
    k.put("]");
    emit_session(&k);
    const char* verdict = "ok";
    int v = V_OK;
    if (sid && sid != g_t.start) { verdict = "sem_premissa"; v = V_NOPREMISE; }    // snapshot de outra sessao
    k.put(",\"verdict\":\"%s\"", verdict);
    if (v != V_OK) k.put(",\"why\":\"snapshot pertence a outra sessao (sid diferente): compare so' dentro da mesma sessao\"");
    return emit(&k, v, verdict);
}

static int cmd_restore(int argc, char** argv) {
    const char* file = flag(argc, argv, "--file");
    if (!file) { printf("{\"ok\":false,\"verdict\":\"instrumento_invalido\",\"error\":\"--file obrigatorio\"}\n"); return V_BADINSTR; }
    bool dry = has(argc, argv, "--dry");
    std::string body; unsigned long long sid = 0;
    if (!load_snap(file, &sid, &body)) { printf("{\"ok\":false,\"verdict\":\"sem_premissa\",\"error\":\"snapshot nao lido\"}\n"); return V_NOPREMISE; }
    size_t sp = body.find("\"parts\":[");
    if (sp == std::string::npos) { printf("{\"ok\":false,\"verdict\":\"sem_premissa\",\"error\":\"snapshot sem parts (use snap --parts)\"}\n"); return V_NOPREMISE; }
    size_t pos = sp;
    int restored = 0, skipped = 0, mismatch = 0;
    Sink k;
    k.put("{\"ok\":true,\"cmd\":\"restore\",\"file\":\"%s\",\"dry\":%s,\"snap_sid\":\"%llX\",\"actions\":[",
          jstr(file).c_str(), dry ? "true" : "false", sid);
    int first = 1;
    while ((pos = body.find("{\"name\":\"", pos)) != std::string::npos) {
        size_t ni = pos + 9;
        size_t ne = body.find('"', ni);
        if (ne == std::string::npos) break;
        std::string nm = body.substr(ni, ne - ni);
        size_t ip = body.find("\"inst\":\"0x", ne);
        size_t pp = body.find("\"prim\":\"0x", ne);
        size_t ps = body.find("\"pos\":[", ne);
        size_t rs = body.find("\"rot\":[", ne);
        if (ip == std::string::npos || pp == std::string::npos || ps == std::string::npos) break;
        uint64_t inst = strtoull(body.c_str() + ip + 9, NULL, 16);
        uint64_t prim = strtoull(body.c_str() + pp + 9, NULL, 16);
        double px = 0, py = 0, pz = 0, r0 = 0, r1 = 0, r2 = 0;
        sscanf_s(body.c_str() + ps + 7, "%lf,%lf,%lf", &px, &py, &pz);
        if (rs != std::string::npos) sscanf_s(body.c_str() + rs + 7, "%lf,%lf,%lf", &r0, &r1, &r2);
        // confere identidade antes de escrever: inst ainda e' o mesmo objeto com o mesmo nome?
        char cur[64] = {0};
        uint64_t np = rbx::r64(inst + OFF_INST_NAME);
        bool named = rbx::is_ptr(np) ? rbx::read_str(np, cur, sizeof(cur)) : rbx::read_str(inst + OFF_INST_NAME, cur, sizeof(cur));
        char cls[48] = {0};
        rbx::read_classname(inst, cls, sizeof(cls));
        bool same = named && nm == cur && cls[0];
        uint64_t prim_now = rbx::r64(inst + OFF_PART_PRIM);
        if (!same || prim_now != prim) {
            mismatch++;
            if (!first) k.put(",");
            k.put("{\"name\":\"%s\",\"action\":\"skip\",\"why\":\"%s\"}", nm.c_str(),
                  !same ? "objeto nao confere (nome/classe)" : "primitive mudou de VA");
            first = 0;
            pos = ne;
            continue;
        }
        float p3[3] = { (float)px, (float)py, (float)pz };
        float r3[3] = { (float)r0, (float)r1, (float)r2 };
        bool okp = true, okr = true;
        if (!dry) {
            okp = rbx::mem_write(prim + OFF_PRIM_POS, p3, 12);
            if (rs != std::string::npos) okr = rbx::mem_write(prim + OFF_PRIM_ROT, r3, 12);
        }
        float chk[3] = {0};
        rbx::mem_read(prim + OFF_PRIM_POS, chk, 12);
        bool match = fabsf(chk[0] - p3[0]) < 1e-3f && fabsf(chk[1] - p3[1]) < 1e-3f && fabsf(chk[2] - p3[2]) < 1e-3f;
        if (!dry && okp && okr && match) restored++; else if (!dry) skipped++;
        if (!first) k.put(",");
        k.put("{\"name\":\"%s\",\"action\":\"%s\",\"pos_after\":[%.3f,%.3f,%.3f],\"readback_ok\":%s}",
              nm.c_str(), dry ? "dry" : (okp && okr ? "restored" : "fail"), chk[0], chk[1], chk[2], match ? "true" : "false");
        first = 0;
        pos = ne;
    }
    k.put("],\"restored\":%d,\"skipped\":%d,\"mismatch\":%d", restored, skipped, mismatch);
    emit_session(&k);
    const char* verdict = mismatch && !restored ? "sem_premissa" : "ok";
    k.put(",\"verdict\":\"%s\"", verdict);
    return emit(&k, (mismatch && !restored) ? V_NOPREMISE : V_OK, verdict);
}


// ================================================================ canon
// Roda scripts/run_tests.sh DETACHED (o agregado leva ~399693 s de teto medido; o foreground
// deste shell corta em 420 s) e devolve pid + caminho do log. --status le a ultima linha de
// progresso e o EXIT= quando o processo terminou. Sem isso o numero do canonico so' sai quando
// alguem esta olhando — e ja foi publicado numero de agregado velho.
static int cmd_canon(int argc, char** argv) {
    const char* repo = flag(argc, argv, "--repo");
    if (!repo) repo = "C:\\Users\\Administrator\\work\\hv-1";
    const char* script = flag(argc, argv, "--script");
    if (!script) script = "scripts/run_tests.sh";
    const char* logdir = flag(argc, argv, "--logdir");
    if (!logdir) logdir = "C:\\hv\\hv2out";
    CreateDirectoryA(logdir, NULL);
    char logf[MAX_PATH];
    _snprintf_s(logf, sizeof(logf), _TRUNCATE, "%s\\canon.log", logdir);
    char pidf[MAX_PATH];
    _snprintf_s(pidf, sizeof(pidf), _TRUNCATE, "%s\\canon.pid", logdir);

    if (has(argc, argv, "--status")) {
        Sink k;
        k.put("{\"ok\":true,\"cmd\":\"canon\",\"sub\":\"status\",\"log\":\"%s\"", jstr(logf).c_str());
        FILE* fp = NULL; fopen_s(&fp, pidf, "rb");
        unsigned pid = 0;
        if (fp) { if (fscanf_s(fp, "%u", &pid) != 1) pid = 0; fclose(fp); }
        bool alive = false;
        if (pid) { HANDLE hp = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
                   if (hp) { alive = WaitForSingleObject(hp, 0) == WAIT_TIMEOUT; CloseHandle(hp); } }
        // ultima linha de progresso + presenca de EXIT=
        // LEITURA DURANTE A ESCRITA: fopen/fgets devolvia vazio com o log sendo escrito pelo bash
        // (progress:[] com o arquivo cheio). Aqui o open e' por CreateFileA com FILE_SHARE_* completo
        // e a leitura e' um ReadFile unico — funciona com o escritor ativo. Medido 2026-11-20.
        std::vector<std::string> tail;
        bool has_exit = false; int exit_code = -1;
        HANDLE hf = CreateFileA(logf, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
        DWORD tail_err = (hf == INVALID_HANDLE_VALUE) ? GetLastError() : 0;
        unsigned long long tail_bytes = 0;
        if (hf != INVALID_HANDLE_VALUE) {
            LARGE_INTEGER sz; sz.QuadPart = 0;
            GetFileSizeEx(hf, &sz);
            tail_bytes = (unsigned long long)sz.QuadPart;
            size_t want = (size_t)(sz.QuadPart > (1 << 20) ? (1 << 20) : sz.QuadPart);
            std::string all(want, '\0');
            DWORD rd = 0;
            if (want && ReadFile(hf, &all[0], (DWORD)want, &rd, NULL)) all.resize(rd);
            CloseHandle(hf);
            size_t st = 0;
            while (st < all.size()) {
                size_t nl = all.find('\n', st);
                if (nl == std::string::npos) nl = all.size();
                std::string line = all.substr(st, nl - st);
                st = nl + 1;
                while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.pop_back();
                if (line.empty()) continue;
                if (line.find("EXIT=") != std::string::npos) {
                    has_exit = true;
                    exit_code = atoi(line.c_str() + line.find("EXIT=") + 5);
                }
                tail.push_back(line);
                if (tail.size() > 4) tail.erase(tail.begin());
            }
        }
        k.put(",\"pid\":%u,\"running\":%s,\"finished\":%s,\"suite_exit\":%d,\"tail_err\":%lu,\"tail_bytes\":%llu,\"progress\":[", pid,
              alive ? "true" : "false", has_exit ? "true" : "false", exit_code, tail_err, tail_bytes);
        for (size_t i = 0; i < tail.size(); i++) {
            std::string o; jesc(o, tail[i].c_str(), tail[i].size());
            k.put("%s\"%s\"", i ? "," : "", o.c_str());
        }
        k.put("]");
        const char* verdict = has_exit ? (exit_code == 0 ? "ok" : "sem_premissa") : (alive ? "em_andamento" : "sem_premissa");
        k.put(",\"verdict\":\"%s\"}", verdict);
        int v = has_exit ? (exit_code == 0 ? V_OK : V_NOPREMISE) : (alive ? V_OK : V_NOPREMISE);
        printf("%s\n", k.s.c_str());
        fflush(stdout);
        return v;
    }

    // start: bash scripts/run_tests.sh > log 2>&1, detached
    const char* bashp = flag(argc, argv, "--bash");
    if (!bashp) bashp = "C:\\Program Files\\Git\\bin\\bash.exe";
    SECURITY_ATTRIBUTES sa; sa.nLength = sizeof(sa); sa.lpSecurityDescriptor = NULL; sa.bInheritHandle = TRUE;
    // O filho NAO recebe o arquivo de log como stdout: o msys precisa poder trocar text/binary mode no
    // descritor, e isso falha com "Bad file descriptor" num handle aberto pelo Win32 — o que zerava
    // todo `sha256sum` da suite (verify-all/wave/composer/secure com want=[]). Medido 2026-11-20.
    // Desenho: stdout/stderr do filho vao para NUL e o PROPRIO bash abre o log via `exec >>`.
    HANDLE hlog = CreateFileA("NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, NULL);
    if (hlog == INVALID_HANDLE_VALUE) { printf("{\"ok\":false,\"verdict\":\"instrumento_invalido\",\"error\":\"NUL indisponivel\"}\n"); return V_BADINSTR; }
    DeleteFileA(logf);
    // WRAPPER: o log e' escrito por ele mesmo (abre/fecha por linha -> visivel NA HORA) e ele publica um
    // batimento a cada 20 s. Sem isso `--status` durante a rodada devolvia progress:[] porque o stdout de
    // um bash redirecionado para arquivo e' block-buffered (medido: 40 linhas de echo com 0 bytes no arquivo).
    char wrapper[MAX_PATH];
    _snprintf_s(wrapper, sizeof(wrapper), _TRUNCATE, "%s\\canon-wrapper.sh", logdir);
    {
        FILE* w = NULL; fopen_s(&w, wrapper, "wb");
        if (!w) { printf("{\"ok\":false,\"verdict\":\"instrumento_invalido\",\"error\":\"wrapper nao escrito\"}\n"); return V_BADINSTR; }
        fputs("#!/usr/bin/env bash\n"
              "# canon-wrapper.sh (gerado por hv2ctl canon). $1=log $2=script\n"
              "LOG=\"$1\"; SCRIPT=\"$2\"; mkdir -p \"$(dirname \"$LOG\")\"\n"
              ": > \"$LOG\"\n"
              "logline() { printf '%s\\n' \"$*\" >> \"$LOG\"; }\n"
              "logline \"[canon] inicio $(date +%H:%M:%S) script=$SCRIPT\"\n"
              "( while :; do printf '[canon] vivo %s\\n' \"$(date +%H:%M:%S)\" >> \"$LOG\"; sleep 20; done ) &\n"
              "HB=$!\n"
              "bash \"$SCRIPT\" 2>&1 | while IFS= read -r L; do printf '%s\\n' \"$L\" >> \"$LOG\"; done\n"
              "RC=${PIPESTATUS[0]}\n"
              "kill $HB 2>/dev/null\n"
              "logline \"EXIT=$RC\"\n", w);
        fclose(w);
    }
    char cmdline[2048];
    _snprintf_s(cmdline, sizeof(cmdline), _TRUNCATE,
        "\"%s\" -c \"exec bash '%s' '%s' '%s'\"", bashp, wrapper, logf, script);
    // AMBIENTE: o filho herdava o PATH do chamador, que vindo de um processo nativo NAO tem
    // /usr/bin — e a suite usa sha256sum (verify-all "hash impresso == sha256sum") e chama
    // `["$PY"] gen_canary.py`, que falhava com exit 1. Medido 2026-11-20: canon com PATH herdado
    // dava 4 FAIL artefatuais (3 por sha256sum vazio + canario), todos verdes com o PATH certo.
    // Aqui o PATH do Git para MSYS e' prefixado explicitamente.
    std::string envblk;
    {
        char* env = GetEnvironmentStringsA();
        const char* prefix = "C:\\Program Files\\Git\\usr\\bin;C:\\Program Files\\Git\\mingw64\\bin;";
        if (env) {
            for (char* p = env; *p; p += strlen(p) + 1) {
                if (_strnicmp(p, "PATH=", 5) == 0) {
                    envblk += "PATH=";
                    envblk += prefix;
                    envblk += (p + 5);
                    envblk += '\0';
                } else {
                    envblk += p;
                    envblk += '\0';
                }
            }
            FreeEnvironmentStringsA(env);
        }
        if (envblk.empty()) envblk = std::string("PATH=") + prefix + "C:\\Windows\\System32";
        envblk += '\0';
    }
    HANDLE hnul = CreateFileA("NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, NULL);
    // DETACHED + lista de handles EXPLICITA: sem PROC_THREAD_ATTRIBUTE_HANDLE_LIST o filho herda
    // tambem o pipe de stdout do chamador, e o `hv2ctl canon | tail` (e o MCP) ficam presos ate' a
    // suite terminar. Medido 2026-11-20: o comando travou 120 s com o log ja escrito.
    STARTUPINFOEXA six; memset(&six, 0, sizeof(six));
    six.StartupInfo.cb = sizeof(six);
    six.StartupInfo.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    six.StartupInfo.hStdOutput = hlog; six.StartupInfo.hStdError = hlog;
    six.StartupInfo.hStdInput = (hnul != INVALID_HANDLE_VALUE) ? hnul : NULL;
    six.StartupInfo.wShowWindow = SW_HIDE;
    HANDLE inh[2] = { hlog, hnul };
    SIZE_T attrsz = 0;
    InitializeProcThreadAttributeList(NULL, 2, 0, &attrsz);
    LPPROC_THREAD_ATTRIBUTE_LIST al = (LPPROC_THREAD_ATTRIBUTE_LIST)malloc(attrsz);
    BOOL ok = FALSE;
    if (al && InitializeProcThreadAttributeList(al, 2, 0, &attrsz) &&
        UpdateProcThreadAttribute(al, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inh, sizeof(inh), NULL, NULL)) {
        six.lpAttributeList = al;
        PROCESS_INFORMATION pi; memset(&pi, 0, sizeof(pi));
        ok = CreateProcessA(NULL, cmdline, NULL, NULL, TRUE,
                            EXTENDED_STARTUPINFO_PRESENT | CREATE_NO_WINDOW | CREATE_NEW_PROCESS_GROUP | DETACHED_PROCESS,
                            (LPVOID)envblk.data(), repo, &six.StartupInfo, &pi);
        if (ok) {
            FILE* fp2 = NULL; fopen_s(&fp2, pidf, "wb");
            if (fp2) { fprintf(fp2, "%u", pi.dwProcessId); fclose(fp2); }
            CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
        }
    }
    DWORD lastErr = ok ? 0 : GetLastError();
    if (al) { DeleteProcThreadAttributeList(al); free(al); }
    if (hnul != INVALID_HANDLE_VALUE) CloseHandle(hnul);
    CloseHandle(hlog);
    Sink k;
    if (!ok) {
        k.put("{\"ok\":false,\"verdict\":\"instrumento_invalido\",\"error\":\"CreateProcess err=%lu\",\"cmd\":\"%s\"}", lastErr, jstr(cmdline).c_str());
        printf("%s\n", k.s.c_str());
        return V_BADINSTR;
    }
    unsigned newpid = 0;
    { FILE* fp = NULL; fopen_s(&fp, pidf, "rb"); if (fp) { if (fscanf_s(fp, "%u", &newpid) != 1) newpid = 0; fclose(fp); } }
    k.put("{\"ok\":true,\"cmd\":\"canon\",\"sub\":\"start\",\"pid\":%u,\"log\":\"%s\",\"cwd\":\"", newpid, jstr(logf).c_str());
    std::string o; jesc(o, repo, strlen(repo)); k.put("%s\",\"script\":\"", o.c_str());
    std::string o2; jesc(o2, script, strlen(script)); k.put("%s\"", o2.c_str());
    k.put(",\"verdict\":\"ok\"}");
    printf("%s\n", k.s.c_str());
    fflush(stdout);
    return V_OK;
}

// ================================================================ ts / dm
static int cmd_dm(int argc, char** argv) {
    Sink k;
    const char* why = NULL;
    bool hit = false, reval = false;
    unsigned long long captured = 0;
    unsigned long long max_age = dm_default_max_age_ms();
    const char* ma = flag(argc, argv, "--max-age-ms");
    if (ma && *ma) { unsigned long long v = _strtoui64(ma, NULL, 10); if (v) max_age = v; }
    bool verbose = has_flag(argc, argv, "--verbose");
    bool validate_only = has_flag(argc, argv, "--validate-only");
    uint64_t dm = dm_cheap_ex(&why, &hit, &captured, max_age, &reval, validate_only);
    if (!why) why = "anchor_missing";
    bool anchor_seen = strcmp(why, "anchor") && strcmp(why, "anchor_missing");
    unsigned long long now_ms = (unsigned long long)time(NULL) * 1000ULL;
    unsigned long long age_ms = (hit && captured && now_ms > captured) ? (now_ms - captured) : 0;
    std::string ap = anchor_path();
    k.put("{\"ok\":%s,\"cmd\":\"dm\",\"datamodel\":\"0x%llX\",\"dm_source\":\"%s\"",
          rbx::is_ptr(dm) ? "true" : "false", (unsigned long long)dm, hit ? "anchor" : "refresh");
    // v1.66 (R2): cache COMPACTA por default (hit + age). stale_reason so' quando nao houve hit;
    // source/captured_at/anchor/max_age so' com --verbose (o caminho do arquivo e' diagnostico, nao estado).
    k.put(",\"cache\":{\"hit\":%s,\"age_ms\":%llu", hit ? "true" : "false", age_ms);
    if (reval) k.put(",\"revalidated\":true");
    if (!hit) k.put(",\"stale_reason\":\"%s\"", why);
    if (verbose) {
        k.put(",\"source\":\"%s\",\"captured_at\":%llu,\"anchor\":\"%s\",\"max_age_ms\":%llu",
              hit ? "anchor" : "refresh", captured, jstr(ap.c_str()).c_str(), max_age);
    }
    k.put("}");
    if (rbx::is_ptr(dm)) {
        uint64_t ws = rbx::r64(dm + OFF_DM_WORKSPACE);
        char job[96] = {0}, ip[64] = {0};
        rbx::read_str(dm + OFF_DM_JOBID, job, sizeof(job));
        rbx::read_str(dm + OFF_DM_SERVERIP, ip, sizeof(ip));
        k.put(",\"place_id\":%llu,\"game_id\":%llu,\"workspace\":\"0x%llX\",\"job_id\":\"%s\",\"server\":\"%s\"",
              (unsigned long long)rbx::r64(dm + OFF_DM_PLACEID), (unsigned long long)rbx::r64(dm + OFF_DM_GAMEID),
              (unsigned long long)ws, job, ip);
    } else {
        // v1.65 (#6): a causa e' NOMEADA. v1.66 (R3) acrescenta as causas de ancora vencida/hash.
        const char* code = anchor_seen ? "ERROR_DM_CACHE" : "ERROR_CHAIN_DEAD";
        k.put(",\"error\":\"%s\",\"why\":\"%s\"", code,
              anchor_seen ? "ancora rejeitada e a cadeia fixa/varredura nao resolveu o DataModel" : "sem ancora valida nesta sessao e a cadeia fixa esta morta");
        k.put(",\"destrava\":\"%s\"",
              anchor_seen ? "hv_dm refresh=true (reancora) ou hv_probe (varredura ancorada) uma vez" : "hv_probe (varredura ancorada) uma vez; a ancora passa a ser reusada por todas as tools");
    }
    emit_session(&k);
    k.put(",\"verdict\":\"%s\"", rbx::is_ptr(dm) ? "ok" : "sem_premissa");
    return emit(&k, rbx::is_ptr(dm) ? V_OK : V_NOPREMISE, "dm");
}

// ================================================================ dispatch
int hvops_dispatch(const char* cmd, int argc, char** argv) {
    static const char* names[] = { "smap", "protmap", "needle", "chain", "valid", "offsets", "threads",
                                   "tick", "snap", "diff", "restore", "ts", "dm", "canon", NULL };
    bool known = false;
    for (int i = 0; names[i]; i++) if (!_stricmp(cmd, names[i])) { known = true; break; }
    if (!known) return OPS_UNHANDLED;

    // canon nao depende do cliente vivo (roda a suite e devolve pid+log)
    if (!_stricmp(cmd, "canon")) return cmd_canon(argc, argv);

    std::string err;
    if (!target_open(&g_t, &err)) {
        printf("{\"ok\":false,\"verdict\":\"sem_premissa\",\"error\":\"alvo nao aberto: %s\"}\n", err.c_str());
        return V_NOPREMISE;
    }
    int rc;
    if (!_stricmp(cmd, "smap")) rc = cmd_smap(argc, argv);
    else if (!_stricmp(cmd, "protmap")) rc = cmd_protmap(argc, argv);
    else if (!_stricmp(cmd, "needle")) rc = cmd_needle(argc, argv);
    else if (!_stricmp(cmd, "chain")) rc = cmd_chain(argc, argv);
    else if (!_stricmp(cmd, "valid")) rc = cmd_valid(argc, argv);
    else if (!_stricmp(cmd, "ts")) {
        // atalho: valid tstring <va>
        char* a2[8]; int n = 0;
        a2[n++] = (char*)"ts"; a2[n++] = (char*)"valid"; a2[n++] = (char*)"tstring";
        for (int i = 2; i < argc && n < 8; i++) a2[n++] = argv[i];
        rc = cmd_valid(n, a2);
    }
    else if (!_stricmp(cmd, "offsets")) rc = cmd_offsets(argc, argv);
    else if (!_stricmp(cmd, "threads")) rc = cmd_threads(argc, argv);
    else if (!_stricmp(cmd, "tick")) rc = cmd_tick(argc, argv);
    else if (!_stricmp(cmd, "snap")) rc = cmd_snap(argc, argv);
    else if (!_stricmp(cmd, "diff")) rc = cmd_diff(argc, argv);
    else if (!_stricmp(cmd, "restore")) rc = cmd_restore(argc, argv);
    else if (!_stricmp(cmd, "canon")) rc = cmd_canon(argc, argv);
    else rc = cmd_dm(argc, argv);
    return rc;
}