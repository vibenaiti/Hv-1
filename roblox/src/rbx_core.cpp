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

uint64_t datamodel() {
    uint64_t b = base();               // v1.12: canal OR image base do modo NATIVO
    if (!b) return 0;
    uint64_t fdm = r64(b + OFF_FDM_PTR);
    if (!is_ptr(fdm)) return 0;
    return r64(fdm + OFF_FDM_REALDM);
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

