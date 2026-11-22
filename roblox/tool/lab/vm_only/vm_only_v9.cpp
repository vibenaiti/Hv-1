// vm_only_v6.cpp — F3: VM embarcada (Luau) + contrato HvBoot, SEM CRT, com marcos incrementais.
// stages: 1=boot | 2=+rfile/restore | 3=+luau_compile | 4=+newstate | 5=+openlibs | 6=+load/pcall
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "lua.h"
#include "lualib.h"
#include "luacode.h"
#pragma section(".CRT$XCA", read)
#pragma section(".CRT$XCZ", read)

static long g_ran = 0;
static void wfile(const char* path, const char* data, unsigned long n) {
    HANDLE f = CreateFileA(path, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) return;
    DWORD w = 0; WriteFile(f, data, n, &w, NULL); CloseHandle(f);
}
extern "C" void* malloc(unsigned long long s);
extern "C" void  free(void* p);
extern "C" void* realloc(void* p, unsigned long long s);
static void* l_alloc(void* ud, void* ptr, size_t osize, size_t nsize) {
    (void)ud; (void)osize;
    if (nsize == 0) { if (ptr) free(ptr); return NULL; }
    if (!ptr) return malloc(nsize);
    return realloc(ptr, nsize);
}
static char* put(char* d, const char* s) { while (*s) *d++ = *s++; return d; }
static char* puti(char* d, long long v) {
    if (v < 0) { *d++ = '-'; v = -v; }
    char t[24]; int n = 0;
    if (!v) t[n++] = '0';
    while (v) { t[n++] = (char)('0' + (int)(v % 10)); v /= 10; }
    while (n) *d++ = t[--n];
    return d;
}
static char* puthex(char* d, unsigned long long v) {
    const char* H = "0123456789ABCDEF";
    if (!v) { *d++ = '0'; return d; }
    char t[20]; int n = 0;
    while (v) { t[n++] = H[v & 0xF]; v >>= 4; }
    while (n) *d++ = t[--n];
    return d;
}
static void put_bytes(void* d, const void* s, unsigned long long n) {
    unsigned char* dd = (unsigned char*)d; const unsigned char* ss = (const unsigned char*)s;
    for (unsigned long long i = 0; i < n; i++) dd[i] = ss[i];
}
static char* rfile(const char* path, unsigned long* outn) {
    HANDLE f = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) { *outn = 0; return NULL; }
    DWORD n = GetFileSize(f, NULL);
    char* b = (char*)malloc(n + 1);
    DWORD got = 0;
    if (b) { ReadFile(f, b, n, &got, NULL); b[got] = 0; }
    CloseHandle(f);
    *outn = got;
    return b;
}


/* ---------------- F4: ambiente de executor minimo ---------------- */
static char g_pbuf[4000]; static int g_pn = 0;
static void pbuf(const char* s, int n) {
    for (int i = 0; i < n && g_pn < (int)sizeof(g_pbuf) - 2; i++) g_pbuf[g_pn++] = s[i];
    if (g_pn < (int)sizeof(g_pbuf) - 1) g_pbuf[g_pn++] = '\n';
}
static char* rfile2(const char* path, unsigned long* outn) {
    HANDLE f = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) { *outn = 0; return NULL; }
    DWORD n = GetFileSize(f, NULL);
    char* b = (char*)malloc(n + 1);
    DWORD got = 0;
    if (b) { ReadFile(f, b, n, &got, NULL); b[got] = 0; }
    CloseHandle(f);
    *outn = got;
    return b;
}
static int l_print(lua_State* L) {
    int n = lua_gettop(L);
    for (int i = 1; i <= n; i++) {
        if (i > 1) pbuf("\t", 1);
        int t = lua_type(L, i);
        if (t == LUA_TSTRING) { size_t len = 0; const char* s = lua_tolstring(L, i, &len); pbuf(s, (int)len); }
        else if (t == LUA_TNUMBER) { char t2[40]; char* q = t2; if (lua_tonumber(L, i) < 0) { *q++ = '-'; } long long v = (long long)lua_tonumber(L, i); if (v < 0) v = -v; char tt[24]; int m = 0; if (!v) tt[m++] = '0'; while (v) { tt[m++] = (char)('0' + (int)(v % 10)); v /= 10; } while (m) *q++ = tt[--m]; *(q) = 0; pbuf(t2, (int)(q - t2)); }
        else if (t == LUA_TBOOLEAN) pbuf(lua_toboolean(L, i) ? "true" : "false", lua_toboolean(L, i) ? 4 : 5);
        else if (t == LUA_TNIL) pbuf("nil", 3);
        else pbuf("<value>", 7);
    }
    return 0;
}
static int l_getgenv(lua_State* L) { lua_getglobal(L, "_G"); return 1; }
static int l_readfile(lua_State* L) {
    const char* p = luaL_checkstring(L, 1);
    unsigned long n = 0;
    char* b = rfile2(p, &n);
    if (!b) { lua_pushnil(L); return 1; }
    lua_pushlstring(L, b, n);
    free(b);
    return 1;
}
static int l_require(lua_State* L) {
    if (lua_type(L, 1) != LUA_TSTRING) { lua_pushnil(L); lua_pushstring(L, "require dual: somente string neste prototipo"); return 2; }
    const char* name = lua_tolstring(L, 1, NULL);
    char path[340]; int n = 0;
    const char* pre = "C:\\hv\\corpus\\";
    while (*pre && n < 300) path[n++] = *pre++;
    const char* s2 = name;
    while (*s2 && n < 320) path[n++] = *s2++;
    if (!(n >= 5 && path[n-4] == '.' && path[n-3] == 'l' && path[n-2] == 'u' && path[n-1] == 'a')) { path[n++]='.'; path[n++]='l'; path[n++]='u'; path[n++]='a'; }
    path[n] = 0;
    unsigned long sz = 0;
    char* src = rfile2(path, &sz);
    if (!src) { lua_pushnil(L); lua_pushstring(L, "require: arquivo nao encontrado"); return 2; }
    size_t bc_n = 0;
    char* bc = luau_compile(src, sz, NULL, &bc_n);
    free(src);
    if (!bc) { lua_pushnil(L); lua_pushstring(L, "require: compile falhou"); return 2; }
    if (luau_load(L, name, bc, bc_n, 0) != 0) { lua_pushnil(L); lua_pushstring(L, "require: load falhou"); return 2; }
    if (lua_pcall(L, 0, 1, 0) != 0) { const char* e = lua_tolstring(L, -1, NULL); lua_pushnil(L); lua_pushstring(L, e ? e : "require: erro de execucao"); return 2; }
    return 1;
}


/* F14: registra a .pdata da nossa imagem no carregador (RtlUnwindEx/RtlLookupFunctionEntry passam a ver os frames) */
extern "C" unsigned char __ImageBase;
static void hv_register_pdata(void) {
    unsigned char* base = &__ImageBase;
    int e_lfanew = *(int*)(base + 0x3C);
    unsigned char* nt = base + e_lfanew;
    unsigned long rva = *(unsigned long*)(nt + 0xA0);
    unsigned long size = *(unsigned long*)(nt + 0xA4);
    if (rva && size > 12) {
        RtlAddFunctionTable((PRUNTIME_FUNCTION)(base + rva), (unsigned long)(size / 12), (unsigned long long)base);
    }
}

extern "C" void shim_tls_init(void);
__declspec(allocate(".CRT$XCA")) void (__cdecl* __hv_xca)(void) = 0;
__declspec(allocate(".CRT$XCZ")) void (__cdecl* __hv_xcz)(void) = 0;
extern "C" __declspec(dllexport) long __cdecl HvBoot(unsigned long long st) {
    if (g_ran) return 1;
    g_ran = 1;
    shim_tls_init();
    hv_register_pdata();
    // micro-init do CRT: roda os static initializers da .CRT (FastFlags/globais do Luau).
    // Ancoras proprias nas secoes .CRT$XCA/.CRT$XCZ; o linker ordena XCA < XCU < XCZ.
    {   void (__cdecl** f)(void);
        for (f = &__hv_xca; f <= &__hv_xcz; f++) if (*f) (*f)();
    }
    char proof[2200]; char* p0 = proof; char* p = proof; char* e = proof + sizeof(proof) - 160;
    unsigned long long img_base = *(unsigned long long*)(ULONG_PTR)(st + 48);
    unsigned long long nbytes   = *(unsigned long long*)(ULONG_PTR)(st + 40);
    unsigned long long writable = *(unsigned long long*)(ULONG_PTR)(st + 64);
    int stage = 6;
    {   unsigned long n = 0; char* s = rfile("C:\\hv\\vm_stage.txt", &n);
        if (s && n >= 1 && s[0] >= '1' && s[0] <= '9') stage = s[0] - '0';
    }
    #define MARK() wfile("C:\\hv\\vm-proof.log", p0, (unsigned long)(p - p0))
    p = put(p, "VM-ONLY-v2 stage="); p = puti(p, stage);
    p = put(p, "\r\npid=");  p = puti(p, (long long)GetCurrentProcessId());
    p = put(p, "\r\ntid=");  p = puti(p, (long long)GetCurrentThreadId());
    p = put(p, "\r\nimg_base=0x"); p = puthex(p, img_base);
    void* htp = HeapAlloc(GetProcessHeap(), 0, 16);
    p = put(p, "\r\nheap_test=0x"); p = puthex(p, (unsigned long long)(ULONG_PTR)htp);
    p = put(p, " gph=0x"); p = puthex(p, (unsigned long long)(ULONG_PTR)GetProcessHeap());
    if (htp) HeapFree(GetProcessHeap(), 0, htp);
    p = put(p, "\r\n"); MARK();
    if (stage >= 2) {
        HMODULE u32 = GetModuleHandleA("user32.dll");
        unsigned char* entry = u32 ? (unsigned char*)GetProcAddress(u32, "PeekMessageW") : NULL;
        p = put(p, "entry=0x"); p = puthex(p, (unsigned long long)(ULONG_PTR)entry); p = put(p, "\r\n");
        if (entry && writable == 0) { DWORD oldp = 0; VirtualProtect(entry, 32, PAGE_EXECUTE_READWRITE, &oldp); }
        if (entry && nbytes >= 5 && nbytes <= 24) put_bytes(entry, (void*)(ULONG_PTR)(st + 16), nbytes);
        p = put(p, "entry_restored=1\r\n");
        unsigned long srcn = 0;
        char* src = rfile("C:\\hv\\vm_in.lua", &srcn);
        p = put(p, "src_bytes="); p = puti(p, (long long)srcn); p = put(p, "\r\n"); MARK();
        if (stage >= 3 && src) {
            size_t bc_n = 0;
            char* bc = luau_compile(src, srcn, NULL, &bc_n);
            p = put(p, "bytecode_bytes="); p = puti(p, (long long)(bc ? bc_n : 0)); p = put(p, "\r\n"); MARK();
            if (stage >= 4 && bc) {
                lua_State* L = lua_newstate(l_alloc, NULL);
                p = put(p, "L=0x"); p = puthex(p, (unsigned long long)(ULONG_PTR)L); p = put(p, "\r\n"); MARK();
                if (stage >= 5 && L) {
                    luaL_openlibs(L);
                    p = put(p, "openlibs=1\r\n"); MARK();
                    if (stage >= 6) {
                        lua_pushcfunction(L, l_print, "print"); lua_setglobal(L, "print");
                        lua_pushcfunction(L, l_print, "warn"); lua_setglobal(L, "warn");
                        lua_pushcfunction(L, l_getgenv, "getgenv"); lua_setglobal(L, "getgenv");
                        lua_pushcfunction(L, l_readfile, "readfile"); lua_setglobal(L, "readfile");
                        lua_pushcfunction(L, l_require, "require"); lua_setglobal(L, "require");
                        int ld = luau_load(L, "vm_in", bc, bc_n, 0);
                        p = put(p, "load_ret="); p = puti(p, ld); p = put(p, "\r\n"); MARK();
                        if (ld != 0) {
                            p = put(p, "load_err="); const char* m = lua_tolstring(L, -1, NULL); if (m) p = put(p, m);
                            p = put(p, "\r\n");
                        } else {
                            int r = lua_pcall(L, 0, 1, 0);
                            p = put(p, "pcall_ret="); p = puti(p, r); p = put(p, "\r\n"); MARK();
                            if (r != 0) {
                                p = put(p, "pcall_err="); const char* m = lua_tolstring(L, -1, NULL); if (m) p = put(p, m);
                                p = put(p, "\r\n");
                            } else {
                                int t = lua_type(L, -1);
                                p = put(p, "lua_type="); p = puti(p, t); p = put(p, "\r\n");
                                if (t == LUA_TNUMBER) { p = put(p, "lua_num="); p = puti(p, (long long)lua_tonumber(L, -1)); p = put(p, "\r\n"); }
                            }
                        }
                    } else { p = put(p, "stop_no_load\r\n"); }
                } else { p = put(p, "stop_no_L\r\n"); }
            } else { p = put(p, "stop_no_bc\r\n"); }
        } else { p = put(p, "stop_no_src\r\n"); }
    } else { p = put(p, "stop_stage1\r\n"); }
    if (g_pn > 0) { p = put(p, "prints="); p = puti(p, g_pn); p = put(p, "\r\n"); for (int i = 0; i < g_pn && p < e; i++) *p++ = g_pbuf[i]; }
    MARK();
    *(unsigned long long*)(ULONG_PTR)(st + 56) = 999;
    return 1;
}
