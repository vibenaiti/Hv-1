// rbx_core.cpp — canal fisico (HV) / canal nulo (selftest), primitivas de leitura,
// log, scheduler task.* e serializacao de acesso a VM.
#include "rbx_core.h"
#include "rbx_offsets.h"

#include <windows.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <stdlib.h>

#include "mo_vanguard.h"

#include "lua.h"
#include "lualib.h"

namespace rbx {

// ---------------- estado ----------------
static ChanKind      g_kind = CHAN_NULL;
static HANDLE        g_h = INVALID_HANDLE_VALUE;
static uint32_t      g_pid = 0;
static uint64_t      g_base = 0;
static char          g_err[256] = {0};
static LogFn         g_log = NULL;
static CRITICAL_SECTION g_vm_lock;
static bool          g_lock_init = false;
static uint64_t      g_local_base = 0;   // v1.12: image base do modo NATIVO (in-process)

const char* last_error() { return g_err; }

static void set_error(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    _vsnprintf_s(g_err, sizeof(g_err), _TRUNCATE, fmt, ap);
    va_end(ap);
}

void lock() {
    if (!g_lock_init) { InitializeCriticalSection(&g_vm_lock); g_lock_init = true; }
    EnterCriticalSection(&g_vm_lock);
}
void unlock() {
    if (g_lock_init) LeaveCriticalSection(&g_vm_lock);
}

void set_log(LogFn fn) { g_log = fn; }

void log(const char* fmt, ...) {
    char line[1024];
    va_list ap;
    va_start(ap, fmt);
    _vsnprintf_s(line, sizeof(line), _TRUNCATE, fmt, ap);
    va_end(ap);
    if (g_log) g_log(line);
    else       fprintf(stderr, "%s\n", line);
}

static uint64_t g_dm_cache = 0;   // v1.46: DataModel resolvido nesta sessao (cache explicito)

bool     attached() { return ((g_kind == CHAN_HV || g_kind == CHAN_UM) && g_h != INVALID_HANDLE_VALUE && g_base != 0) || g_local_base != 0; }
uint32_t pid()      { return g_pid ? g_pid : GetCurrentProcessId(); }
uint64_t base()     { return g_base ? g_base : g_local_base; }

// ---- v1.12: modo NATIVO (in-process): sem canal, ponteiro direto ----
static bool local_readable(uint64_t va, uint32_t n) {
    MEMORY_BASIC_INFORMATION mbi;
    if (!VirtualQuery((LPCVOID)(uintptr_t)va, &mbi, sizeof(mbi))) return false;
    if (mbi.State != MEM_COMMIT) return false;
    if (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) return false;
    uint64_t end = (uint64_t)(uintptr_t)mbi.BaseAddress + mbi.RegionSize;
    return (va + n) <= end;
}
void     set_local_base(uint64_t image_base) { g_local_base = image_base; }
uint64_t local_base() { return g_local_base; }

// ---------------- canal ----------------
bool chan_open(ChanKind kind, uint32_t pid) {
    g_kind = kind;
    g_pid  = pid;
    g_base = 0;
    g_err[0] = 0;
    if (kind == CHAN_NULL) return true;   // modo offline: toda leitura falha por desenho

    if (kind == CHAN_UM) {
        // canal user-mode: OpenProcess + ReadProcessMemory/WriteProcessMemory. SEM driver, SEM BYOVD.
        // Requer que o cliente NAO esteja protegido (Hyperion/Byfron ausente). Medido em 2026-11-14.
        g_h = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ | PROCESS_VM_WRITE | PROCESS_VM_OPERATION,
                          FALSE, pid);
        if (!g_h) { set_error("OpenProcess falhou (err=%lu)", GetLastError()); return false; }

        struct PBI_ { void* Reserved1; void* PebBaseAddress; void* Reserved2[2]; unsigned __int64 UniqueProcessId; void* Reserved3; } pbi;
        memset(&pbi, 0, sizeof(pbi));
        ULONG retlen = 0;
        typedef LONG (NTAPI *NtQIP_t)(HANDLE, ULONG, void*, ULONG, PULONG);
        NtQIP_t ntQIP = (NtQIP_t)GetProcAddress(GetModuleHandleA("ntdll.dll"), "NtQueryInformationProcess");
        if (!ntQIP || ntQIP(g_h, 0 /* ProcessBasicInformation */, &pbi, sizeof(pbi), &retlen) < 0 || !pbi.PebBaseAddress) {
            set_error("NtQueryInformationProcess falhou"); CloseHandle(g_h); g_h = INVALID_HANDLE_VALUE; return false;
        }
        uint64_t imgbase = 0;
        SIZE_T got = 0;
        if (!ReadProcessMemory(g_h, (LPCVOID)((uint64_t)pbi.PebBaseAddress + 0x10), &imgbase, 8, &got) || got != 8 || !imgbase) {
            set_error("PEB.ImageBaseAddress ilegivel"); CloseHandle(g_h); g_h = INVALID_HANDLE_VALUE; return false;
        }
        g_base = imgbase;
        log("attach-UM pid=%u peb=0x%llX base=0x%llX", g_pid,
            (unsigned long long)(uint64_t)pbi.PebBaseAddress, (unsigned long long)g_base);
        return true;
    }

    g_h = CreateFileA("\\\\.\\NUL", GENERIC_READ | GENERIC_WRITE,
                      FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (g_h == INVALID_HANDLE_VALUE) { set_error("canal Null indisponivel (%lu)", GetLastError()); return false; }

    MO_CHEAT_ATTACH_REQUEST  req;
    MO_CHEAT_ATTACH_RESPONSE res;
    DWORD ret = 0;
    memset(&req, 0, sizeof(req));
    memset(&res, 0, sizeof(res));
    req.Magic = MO_REQUEST_MAGIC;
    req.ProcessId = pid;
    if (!DeviceIoControl(g_h, MO_IOCTL_CHEAT_ATTACH, &req, sizeof(req), &res, sizeof(res), &ret, NULL) || res.Status != 0) {
        set_error("attach falhou (status=%lu, err=%lu)", res.Status, GetLastError());
        CloseHandle(g_h);
        g_h = INVALID_HANDLE_VALUE;
        return false;
    }
    g_base = res.BaseAddress;
    if (!g_base) { set_error("attach devolveu base=0"); return false; }
    log("attach pid=%u cr3=0x%llX peb=0x%llX base=0x%llX size=0x%llX",
        g_pid, (unsigned long long)res.Cr3, (unsigned long long)res.Peb,
        (unsigned long long)res.BaseAddress, (unsigned long long)res.BaseSize);
    return true;
}

void chan_close() {
    if (g_h != INVALID_HANDLE_VALUE) { CloseHandle(g_h); g_h = INVALID_HANDLE_VALUE; }
    g_base = 0;
    g_kind = CHAN_NULL;
}

bool mem_read(uint64_t va, void* out, uint32_t n) {
    if (g_kind == CHAN_NULL || g_h == INVALID_HANDLE_VALUE) {      // modo NATIVO: leitura direta
        if (!g_local_base) return false;
        if (!out || !n || n > 0x1000) return false;
        if (!local_readable(va, n)) return false;
        memcpy(out, (const void*)(uintptr_t)va, n);
        return true;
    }
    if (!out || n == 0 || n > 0x1000) return false;
    if (g_kind == CHAN_UM) {
        SIZE_T got = 0;
        return ReadProcessMemory(g_h, (LPCVOID)(uintptr_t)va, out, n, &got) != 0 && got == n;
    }

    MO_CHEAT_RW_REQUEST*  req = (MO_CHEAT_RW_REQUEST*)calloc(1, sizeof(MO_CHEAT_RW_REQUEST) + n);
    MO_CHEAT_RW_RESPONSE* res = (MO_CHEAT_RW_RESPONSE*)calloc(1, sizeof(MO_CHEAT_RW_RESPONSE) + n);
    if (!req || !res) { free(req); free(res); return false; }

    req->Magic = MO_REQUEST_MAGIC;
    req->ProcessId = g_pid;
    req->Address = va;
    req->Size = n;

    DWORD ret = 0;
    BOOL ok = DeviceIoControl(g_h, MO_IOCTL_CHEAT_READ, req, sizeof(MO_CHEAT_RW_REQUEST) + n,
                              res, (DWORD)(sizeof(MO_CHEAT_RW_RESPONSE) + n), &ret, NULL);
    bool good = ok && res->Status == 0 && res->Transferred == n;
    if (good) memcpy(out, res->Data, n);
    free(req);
    free(res);
    return good;
}

bool mem_write(uint64_t va, const void* in, uint32_t n) {
    if (g_kind == CHAN_NULL || g_h == INVALID_HANDLE_VALUE) {      // modo NATIVO: escrita direta
        if (!g_local_base) return false;
        if (!in || !n || n > 0x1000) return false;
        if (!local_readable(va, n)) return false;
        memcpy((void*)(uintptr_t)va, in, n);
        return true;
    }
    if (!in || n == 0 || n > 0x1000) return false;
    if (g_kind == CHAN_UM) {
        SIZE_T put = 0;
        return WriteProcessMemory(g_h, (LPVOID)(uintptr_t)va, in, n, &put) != 0 && put == n;
    }

    MO_CHEAT_RW_REQUEST*  req = (MO_CHEAT_RW_REQUEST*)calloc(1, sizeof(MO_CHEAT_RW_REQUEST) + n);
    MO_CHEAT_RW_RESPONSE* res = (MO_CHEAT_RW_RESPONSE*)calloc(1, sizeof(MO_CHEAT_RW_RESPONSE));
    if (!req || !res) { free(req); free(res); return false; }

    req->Magic = MO_REQUEST_MAGIC;
    req->ProcessId = g_pid;
    req->Address = va;
    req->Size = n;
    memcpy(req->Data, in, n);

    DWORD ret = 0;
    BOOL ok = DeviceIoControl(g_h, MO_IOCTL_CHEAT_WRITE, req, sizeof(MO_CHEAT_RW_REQUEST) + n,
                              res, sizeof(MO_CHEAT_RW_RESPONSE), &ret, NULL);
    bool good = ok && res->Status == 0;
    free(req);
    free(res);
    return good;
}

uint64_t r64(uint64_t va) { uint64_t v = 0; mem_read(va, &v, 8); return v; }
uint32_t r32(uint64_t va) { uint32_t v = 0; mem_read(va, &v, 4); return v; }
float    rf(uint64_t va)  { float v = 0;    mem_read(va, &v, 4); return v; }

bool is_ptr(uint64_t v) { return v > 0x10000 && v < 0x00007FFFFFFFFFFFULL; }

// std::string do MSVC (SSO): +0x00 ptr | +0x10 len | +0x18 cap
bool read_str(uint64_t addr, char* out, int maxn) {
    if (!out || maxn < 2) return false;
    char buf[32] = {0};
    if (!mem_read(addr, buf, 32)) return false;
    uint64_t ptr = *(uint64_t*)buf;
    uint64_t len = *(uint64_t*)(buf + 16);
    uint64_t cap = *(uint64_t*)(buf + 24);
    if (len == 0 || len > 512) return false;
    int want = (int)((len < (uint64_t)(maxn - 1)) ? len : (uint64_t)(maxn - 1));
    if (cap >= 16) {
        if (!is_ptr(ptr) || !mem_read(ptr, out, (uint32_t)want)) return false;
    } else {
        memcpy(out, buf, (size_t)((len < 31) ? len : 31));
    }
    out[want] = 0;
    return true;
}

bool read_classname(uint64_t inst, char* out, int maxn) {
    uint64_t cd = r64(inst + OFF_INST_CLASSDESC);
    if (!is_ptr(cd)) return false;
    uint64_t cn = r64(cd + OFF_CLASSDESC_NAME);
    if (!is_ptr(cn)) return false;
    return read_str(cn, out, maxn);
}

// ---------------------------------------------------------------------------
// v1.38 D1: resolvedor ANCORADO do DataModel. Duas fontes INDEPENDENTES da memoria do alvo:
//   placeId/universeId <- log do proprio cliente; nome do Workspace <- conteudo lido do alvo.
static bool hv_log_ids(uint64_t* place, uint64_t* game) {
    const char* la = getenv("LOCALAPPDATA");
    if (!la) return false;
    char pat[MAX_PATH], dir[MAX_PATH];
    _snprintf_s(dir, sizeof(dir), _TRUNCATE, "%s\\Roblox\\logs", la);
    _snprintf_s(pat, sizeof(pat), _TRUNCATE, "%s\\*_Player_*_last.log", dir);
    WIN32_FIND_DATAA fd; HANDLE hf = FindFirstFileA(pat, &fd);
    if (hf == INVALID_HANDLE_VALUE) {
        if (getenv("HV_DM_DEBUG")) log("DM_LOG find falhou pat=%s err=%lu", pat, GetLastError());
        return false;
    }
    char best[MAX_PATH] = {0}; FILETIME newest = {0, 0};
    do {
        if (CompareFileTime(&fd.ftLastWriteTime, &newest) > 0) {
            newest = fd.ftLastWriteTime;
            strncpy_s(best, sizeof(best), fd.cFileName, _TRUNCATE);
        }
    } while (FindNextFileA(hf, &fd));
    FindClose(hf);
    if (!best[0]) return false;
    char full[MAX_PATH];
    _snprintf_s(full, sizeof(full), _TRUNCATE, "%s\\%s", dir, best);
    HANDLE hlog = CreateFileA(full, GENERIC_READ,
                              FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                              NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hlog == INVALID_HANDLE_VALUE) {
        if (getenv("HV_DM_DEBUG")) log("DM_LOG CreateFile falhou full=%s err=%lu", full, GetLastError());
        return false;
    }
    static char buf[1 << 22];
    DWORD n = 0;
    BOOL rok = ReadFile(hlog, buf, (DWORD)sizeof(buf) - 1, &n, NULL);
    CloseHandle(hlog);
    if (!rok) {
        if (getenv("HV_DM_DEBUG")) log("DM_LOG ReadFile falhou err=%lu", GetLastError());
        return false;
    }
    buf[n] = 0;
    char* last = NULL;
    for (char* p = buf; (p = strstr(p, "GameJoinLoadTime")) != NULL; p++) last = p;
    if (getenv("HV_DM_DEBUG")) log("DM_LOG best=%s bytes=%lu join=%d", best,
                                   (unsigned long)n, (int)(last != NULL));
    if (!last) return false;
    char* pp = strstr(last, "placeid:");
    char* pg = strstr(last, "universeid:");
    if (!pp || !pg) return false;
    *place = _strtoui64(pp + 8, NULL, 10);
    *game = _strtoui64(pg + 11, NULL, 10);
    return *place != 0 && *game != 0;
}
// v1.66: o validador da ancora compara o place_id do log com o da ancora (teleport = nova ancora).
bool log_ids(uint64_t* place, uint64_t* game) { return hv_log_ids(place, game); }

static bool hv_name_is(uint64_t inst, const char* want) {
    char nm[64] = {0};
    uint64_t p = r64(inst + OFF_INST_NAME);
    if (is_ptr(p) && read_str(p, nm, sizeof(nm)) && _stricmp(nm, want) == 0) return true;
    char nm2[64] = {0};
    return read_str(inst + OFF_INST_NAME, nm2, sizeof(nm2)) && _stricmp(nm2, want) == 0;
}

static uint64_t hv_dm_anchored(uint64_t place, uint64_t game) {
    if (g_kind != CHAN_UM || !g_h) return 0;          // varredura exige RPM
    MEMORY_BASIC_INFORMATION mbi;
    uint64_t addr = 0;
    static unsigned char page[0x1000];
    while (VirtualQueryEx(g_h, (LPCVOID)(uintptr_t)addr, &mbi, sizeof(mbi))) {
        if (mbi.State == MEM_COMMIT && mbi.Type == MEM_PRIVATE && mbi.RegionSize >= 0x1000 &&
            (mbi.Protect & (PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READWRITE))) {
            for (uint64_t off = 0; off + 0x1000 <= mbi.RegionSize; off += 0x1000) {
                if (!mem_read(addr + off, page, 0x1000)) continue;
                for (int i = 0; i + 8 <= 0x1000; i += 8) {
                    if (*(uint64_t*)(page + i) != place) continue;
                    uint64_t dm = addr + off + (uint64_t)i - OFF_DM_PLACEID;
                    if (r64(dm + OFF_DM_PLACEID) != place) continue;
                    if (r64(dm + OFF_DM_GAMEID) != game) continue;
                    uint64_t ws = r64(dm + OFF_DM_WORKSPACE);
                    if (is_ptr(ws) && hv_name_is(ws, "Workspace")) return dm;
                }
            }
        }
        addr = (uint64_t)(uintptr_t)mbi.BaseAddress + mbi.RegionSize;
        if (addr > 0x00007FFFFFFFFFFFULL) break;
    }
    return 0;
}

uint64_t datamodel() {
    uint64_t b = base();               // v1.12: canal OR image base do modo NATIVO
    if (!b) return 0;
    uint64_t fdm = r64(b + OFF_FDM_PTR);
    if (is_ptr(fdm)) {
        uint64_t d = r64(fdm + OFF_FDM_REALDM);
        if (is_ptr(d)) return d;
    }
    // v1.38 D1: a cadeia fixa esta MORTA neste build (medido: r64(base+0x8f8e968) = 0xB15E... implausivel,
    // e a forma modulo->fake nao existe mais: 236 candidatos a fake, 0 apontados pelo modulo).
    // Fallback ANCORADO e nao-circular: placeId+universeId vem do LOG do proprio cliente, e o Workspace e'
    // validado por CONTEUDO (nome "Workspace"). Nada do esperado sai do proprio acerto.
    if (is_ptr(g_dm_cache)) return g_dm_cache;
    uint64_t place = 0, game = 0;
    bool ids = hv_log_ids(&place, &game);
    if (getenv("HV_DM_DEBUG")) log("DM_DEBUG kind=%d h=%p ids=%d place=%llu game=%llu",
                                   (int)g_kind, (void*)g_h, (int)ids,
                                   (unsigned long long)place, (unsigned long long)game);
    if (ids) {
        uint64_t d = hv_dm_anchored(place, game);
        if (getenv("HV_DM_DEBUG")) log("DM_DEBUG scan=%llX", (unsigned long long)d);
        if (is_ptr(d)) { g_dm_cache = d; return d; }
    }
    return 0;
}

// v1.46: leitura do cache sem disparar a varredura ancorada (envelope de sessao das primitivas).
uint64_t datamodel_cached() { return is_ptr(g_dm_cache) ? g_dm_cache : 0; }
// v1.65: ancora do DataModel carregada de arquivo (validada por pid/sid/build/conteudo) alimenta o cache
// da sessao sem refazer a cadeia fixa nem a varredura ancorada.
void set_datamodel_cached(uint64_t dm) { g_dm_cache = is_ptr(dm) ? dm : 0; }

// v1.65: leitura user-mode com page-in. O caminho fisico (canal HV) falha em pagina paged-out e a falha
// era reportada como "leitura fisica falhou" sem tentar o canal que o SO resolve. O chamador sabe qual
// canal respondeu (campo method na resposta do hv_read).
bool rpm_read(uint64_t va, void* out, uint32_t n) {
    if (!out || n == 0 || n > 0x1000) return false;
    if (!g_pid) return false;
    HANDLE h = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, g_pid);
    if (!h) return false;
    SIZE_T got = 0;
    bool ok = ReadProcessMemory(h, (LPCVOID)(uintptr_t)va, out, n, &got) != 0 && got == n;
    CloseHandle(h);
    return ok;
}

// ---------------- execucao ----------------
// Mensagem de erro de compilacao: quando o Parser consegue localizar, sai com linha (1-based) — e' o
// que o usuario precisa ver ("erro na linha 15"), nao "falha ao compilar".
static void push_compile_error(lua_State* L, const char* src, size_t len, int* out_line) {
    char msg[220] = {0};
    int line = 0, col = 0;
    char out[360];
    if (compile_syntax_error(src, len, &line, &col, msg, sizeof(msg)) == 1) {
        _snprintf_s(out, sizeof(out), _TRUNCATE, "line %d: %s", line, msg);
        log("SCRIPT_ERROR: line %d: %s", line, msg);
        if (out_line) *out_line = line;
    } else {
        strncpy_s(out, sizeof(out), "falha ao compilar (Luau::compile)", _TRUNCATE);
        if (out_line) *out_line = 0;
    }
    lua_pushstring(L, out);
}

int check_source(lua_State* L, const char* src, size_t len, const char* chunkname) {
    char* blob = NULL;
    size_t blen = 0;
    int c = compile_source(src, len, &blob, &blen);
    if (c != 0) {
        push_compile_error(L, src, len, NULL);
        return LUA_ERRSYNTAX;
    }
    int r = luau_load(L, chunkname ? chunkname : "=chunk", blob, blen, 0);
    free(blob);
    if (r == 0) lua_pop(L, 1);   // descarta a funcao compilada
    return r;
}

int exec_source(lua_State* L, const char* src, size_t len, const char* chunkname) {
    // o fonte fica registrado ANTES de compilar: se o chunk estourar, o mapeamento linha->fonte
    // (e o texto da linha no laudo) ja' existe.
    debugger_register_chunk(chunkname ? chunkname : "=chunk", src, len);

    char* blob = NULL;
    size_t blen = 0;
    int c = compile_source(src, len, &blob, &blen);
    if (c != 0) {
        push_compile_error(L, src, len, NULL);
        return LUA_ERRSYNTAX;
    }
    int r = luau_load(L, chunkname ? chunkname : "=chunk", blob, blen, 0);
    free(blob);
    if (r != 0) return r;
    // message handler: registra o erro com linha + traceback e devolve o objeto ORIGINAL, entao a
    // mensagem que chega ao chamador continua identica a de antes do v1.1.
    // Indices RELATIVOS ao topo: exec_source roda tambem no meio de outra pilha (require).
    int base = lua_gettop(L);              // fn do chunk
    lua_pushcclosurek(L, debugger_msgh, "dbg_msgh", 0, NULL);
    lua_insert(L, -2);                     // [msgh(base), fn(base+1)]
    r = lua_pcall(L, 0, 0, base);
    lua_remove(L, base);
    return r;
}

// ---- W2S (movido de mo-rbx-ui.cpp em 2026-11-15: UI e CLI usam o mesmo dono) ----
bool world_to_screen(float wx, float wy, float wz, float* sx, float* sy, float* depth) {
    uint64_t ve = r64(base() + OFF_VE_PTR);
    if (!is_ptr(ve)) return false;
    float m[16];
    if (!mem_read(ve + OFF_VE_VIEWMATRIX, m, sizeof(m))) return false;
    // NDC e' resolucao-independente: projeta no tamanho real da tela
    float sw = (float)GetSystemMetrics(SM_CXSCREEN);
    float sh = (float)GetSystemMetrics(SM_CYSCREEN);
    float qx = wx * m[0] + wy * m[1] + wz * m[2] + m[3];
    float qy = wx * m[4] + wy * m[5] + wz * m[6] + m[7];
    float qw = wx * m[12] + wy * m[13] + wz * m[14] + m[15];
    if (depth) *depth = qw;
    if (qw < 0.1f) return false;
    float ndx = qx / qw, ndy = qy / qw;
    *sx = (ndx + 1.0f) * 0.5f * sw;
    *sy = (1.0f - ndy) * 0.5f * sh;
    return true;
}

} // namespace rbx

