// vm_only_v6.cpp — F3: VM embarcada (Luau) + contrato HvBoot, SEM CRT, com marcos incrementais.
// stages: 1=boot | 2=+rfile/restore | 3=+luau_compile | 4=+newstate | 5=+openlibs | 6=+load/pcall
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "lua.h"
#include "lualib.h"
#include "luacode.h"
#include <wininet.h>   // v1.68: HttpGet real (wininet.dll ja' carregada no processo do cliente)
#include <math.h>      // sqrt (import de ucrtbase via ucrt_extra.def)
#include <time.h>      // clock (import de ucrtbase) -> tick()/time() sinteticos v1.69g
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


/* ---------------- v1.68 (PARTE 2): camada minima de JOGO para o corpus ----------------
   Medido (fix16): 9 dos 21 scripts param por surface ausente (game=nil). Aqui:
   - game:HttpGet/HttpGetAsync = fetch REAL via WinINet (wininet.dll carregada no cliente);
   - game:GetService/FindService + workspace = stub POR SERVICO, com [gap] LOGADO (nunca silencioso);
   - GameId/PlaceId/JobId = SINTETICOS (0/0/""), marcados no log — a VM e' standalone (sem canal p/ o jogo).
   Nada aqui toca o processo do cliente; isto e' convencao de compatibilidade, e o log diz o que e' fake. */
static int g_gapn2 = 0;
static char g_gaps[40][150];
static int g_gaps_n = 0, g_gaps_i = 0;
static void push_stub(lua_State* L, const char* label);
static int l_stub_op(lua_State* L);
static void gapp2(const char* a, const char* b);   // fwd (l_stub_op usa antes da definicao)
static void push_instance(lua_State* L, const char* cls);  // v1.69b (fwd: usado antes da definicao)
static void push_service(lua_State* L, const char* name);   // v1.69b (fwd: usado antes da definicao)
static int l_game_GetObjects(lua_State* L);                  // v1.69b (fwd)
// v1.69j: operadores do ghost (stub como 0/'' sintetico, logado 1x por op) — mata a classe de
// paredes "arith on table" de propriedades desconhecidas; o log guarda a honestidade.
static int l_stub_op(lua_State* L) {
    int which = (int)lua_tointeger(L, lua_upvalueindex(1));
    gapp2("stub-op", which == 0 ? "+" : which == 1 ? "-" : which == 2 ? "*" : which == 3 ? "lt" : "cmp");
    /* 0=add 1=sub 2=mul 3=lt 4=concat */
    if (which == 4) { lua_pushstring(L, ""); return 1; }
    if (which == 3) { lua_pushboolean(L, 1); return 1; }
    if (lua_type(L, 1) == LUA_TNUMBER) { lua_pushvalue(L, 1); return 1; }
    if (lua_type(L, 2) == LUA_TNUMBER) { lua_pushvalue(L, 2); return 1; }
    lua_pushnumber(L, 0);
    return 1;
}
static int l_stub_tostr(lua_State* L) {
    lua_pushstring(L, "__hv_label"); lua_rawget(L, 1);
    const char* base = lua_tolstring(L, -1, NULL);
    char o2[140]; char* q = o2; q = put(q, "<HV2-stub:");
    if (base) { int n = 0; while (base[n] && n < 100) { *q++ = base[n++]; } }
    *q++ = '>'; *q = 0;
    lua_pushstring(L, o2);
    return 1;
}
static void gapp2(const char* a, const char* b) {
    {   char line[220]; char* q = line; q = put(q, "[gap] ");
        while (*a && q < line + 180) *q++ = *a++;
        if (b) { *q++ = '.'; while (*b && q < line + 200) *q++ = *b++; }
        *q = 0;
        {   int n2 = (int)(q - line); if (n2 > 148) n2 = 148;
            for (int i = 0; i < n2; i++) g_gaps[g_gaps_i][i] = line[i];
            g_gaps[g_gaps_i][n2] = 0;
            g_gaps_i = (g_gaps_i + 1) % 40;
            if (g_gaps_n < 40) g_gaps_n++;
        }
        if (g_gapn2 < 24) pbuf(line, (int)(q - line));   // pbuf limitado; o RING guarda SEMPRE
    }
    g_gapn2++;
}
static int l_stub_index(lua_State* L) {
    lua_pushstring(L, "__hv_label"); lua_rawget(L, 1);
    const char* base = lua_tolstring(L, -1, NULL);
    const char* key = (lua_type(L, 2) == LUA_TSTRING) ? lua_tolstring(L, 2, NULL) : NULL;
    char lbl[170]; int n = 0;
    if (base) { while (*base && n < 70) lbl[n++] = *base++; }
    if (key)  { lbl[n++] = '.'; while (*key && n < 160) lbl[n++] = *key++; }
    lbl[n] = 0;
    gapp2(lbl, NULL);
    lua_pop(L, 1);
    push_stub(L, lbl);
    return 1;
}
static int l_stub_call(lua_State* L) {
    lua_pushstring(L, "__hv_label"); lua_rawget(L, 1);
    const char* base = lua_tolstring(L, -1, NULL);
    char lbl[140]; int n = 0;
    if (base) { while (*base && n < 110) lbl[n++] = *base++; }
    lbl[n] = 0;
    gapp2(lbl, "()");
    lua_pop(L, 1);
    lua_pushvalue(L, 1);   // devolve o proprio stub (encadeavel)
    return 1;
}
static void push_stub(lua_State* L, const char* label) {
    lua_getglobal(L, "_HVSTUBMT");
    if (lua_type(L, -1) != LUA_TTABLE) {
        lua_pop(L, 1);
        lua_newtable(L);
        lua_pushcfunction(L, l_stub_index, "__index");    lua_setfield(L, -2, "__index");
        lua_pushcfunction(L, l_stub_call, "__call");      lua_setfield(L, -2, "__call");
        lua_pushcfunction(L, l_stub_tostr, "__tostring"); lua_setfield(L, -2, "__tostring");
        lua_pushinteger(L, 0); lua_pushcclosurek(L, l_stub_op, "op_add", 1, NULL); lua_setfield(L, -2, "__add");
        lua_pushinteger(L, 1); lua_pushcclosurek(L, l_stub_op, "op_sub", 1, NULL); lua_setfield(L, -2, "__sub");
        lua_pushinteger(L, 2); lua_pushcclosurek(L, l_stub_op, "op_mul", 1, NULL); lua_setfield(L, -2, "__mul");
        lua_pushinteger(L, 3); lua_pushcclosurek(L, l_stub_op, "op_lt", 1, NULL); lua_setfield(L, -2, "__lt");
        lua_pushinteger(L, 4); lua_pushcclosurek(L, l_stub_op, "op_cat", 1, NULL); lua_setfield(L, -2, "__concat");
        lua_pushvalue(L, -1);
        lua_setglobal(L, "_HVSTUBMT");
    }
    lua_newtable(L);
    lua_pushstring(L, label); lua_setfield(L, -2, "__hv_label");
    lua_pushvalue(L, -2);
    lua_setmetatable(L, -2);
    lua_remove(L, -2);
}
typedef HINTERNET (WINAPI* hv_pInternetOpenA)(LPCSTR, DWORD, LPCSTR, LPCSTR, DWORD);
typedef HINTERNET (WINAPI* hv_pInternetOpenUrlA)(HINTERNET, LPCSTR, LPCSTR, DWORD, DWORD, DWORD_PTR);
typedef BOOL (WINAPI* hv_pInternetReadFile)(HINTERNET, LPVOID, DWORD, LPDWORD);
typedef BOOL (WINAPI* hv_pInternetCloseHandle)(HINTERNET);
typedef BOOL (WINAPI* hv_pInternetSetOptionA)(HINTERNET, DWORD, LPVOID, DWORD);
typedef BOOL (WINAPI* hv_pHttpQueryInfoA)(HINTERNET, DWORD, LPVOID, LPDWORD, LPDWORD);
static HMODULE g_wi_mod = NULL;
static hv_pInternetOpenA g_wi_open = NULL;
static hv_pInternetOpenUrlA g_wi_openurl = NULL;
static hv_pInternetReadFile g_wi_read = NULL;
static hv_pInternetCloseHandle g_wi_close = NULL;
static hv_pInternetSetOptionA g_wi_setopt = NULL;
static hv_pHttpQueryInfoA g_wi_query = NULL;
// v1.68: wininet e' resolvido LAZY por GetModuleHandle+GetProcAddress (NAO importado estaticamente;
// sem LoadLibrary — o cliente nao carrega DLL de disco). Alvo sem wininet -> [gap] e "" (fail-closed).
static int wi_load(void) {
    if (g_wi_mod) return 1;
    HMODULE m = GetModuleHandleA("wininet.dll");
    if (!m) return 0;
    g_wi_open = (hv_pInternetOpenA)GetProcAddress(m, "InternetOpenA");
    g_wi_openurl = (hv_pInternetOpenUrlA)GetProcAddress(m, "InternetOpenUrlA");
    g_wi_read = (hv_pInternetReadFile)GetProcAddress(m, "InternetReadFile");
    g_wi_close = (hv_pInternetCloseHandle)GetProcAddress(m, "InternetCloseHandle");
    g_wi_setopt = (hv_pInternetSetOptionA)GetProcAddress(m, "InternetSetOptionA");
    g_wi_query = (hv_pHttpQueryInfoA)GetProcAddress(m, "HttpQueryInfoA");
    if (!g_wi_open || !g_wi_openurl || !g_wi_read || !g_wi_close || !g_wi_setopt || !g_wi_query) return 0;
    g_wi_mod = m;
    return 1;
}
static int l_HttpGet(lua_State* L) {
    int ai = (lua_type(L, 1) == LUA_TTABLE) ? 2 : 1;   // aceita game:HttpGet(url) e game.HttpGet(game,url)
    const char* url = luaL_checkstring(L, ai);
    DWORD cap = 8u << 20; char* buf = NULL; DWORD total = 0; DWORD status = 0;
    if (!wi_load()) { gapp2("HttpGet", "wininet ausente no alvo (sem LoadLibrary por desenho)"); lua_pushstring(L, ""); return 1; }
    HINTERNET hi = g_wi_open("HV2-VM/1.68", INTERNET_OPEN_TYPE_PRECONFIG, NULL, NULL, 0);
    if (!hi) { gapp2("HttpGet", "InternetOpen-falhou"); lua_pushstring(L, ""); return 1; }
    DWORD to = 20000;
    g_wi_setopt(hi, INTERNET_OPTION_CONNECT_TIMEOUT, &to, sizeof(to));
    g_wi_setopt(hi, INTERNET_OPTION_RECEIVE_TIMEOUT, &to, sizeof(to));
    HINTERNET hu = g_wi_openurl(hi, url, NULL, 0,
        INTERNET_FLAG_RELOAD | INTERNET_FLAG_NO_CACHE_WRITE | INTERNET_FLAG_NO_UI, 0);
    if (hu) {
        DWORD sl = sizeof(status);
        g_wi_query(hu, HTTP_QUERY_STATUS_CODE | HTTP_QUERY_FLAG_NUMBER, &status, &sl, NULL);
        buf = (char*)malloc(cap + 1);
        if (buf) {
            DWORD got = 0;
            while (total < cap && g_wi_read(hu, buf + total, cap - total, &got) && got > 0) total += got;
            buf[total] = 0;
        }
        g_wi_close(hu);
    } else { gapp2("HttpGet", "InternetOpenUrl-falhou"); }
    g_wi_close(hi);
    {   char line[280]; char* q = line; q = put(q, "[HttpGet] status="); q = puti(q, (long long)status);
        q = put(q, " bytes="); q = puti(q, (long long)total); q = put(q, " url=");
        int i = 0; while (url[i] && i < 180 && q < line + 260) *q++ = url[i++];
        *q = 0; pbuf(line, (int)(q - line)); }
    // v1.69: dump do corpo p/ MAPEAR a parede do corpus (cap 1 MiB); loga o caminho
    if (buf) {
        unsigned long long cap2 = total > (1u << 20) ? (1ull << 20) : (unsigned long long)total;
        HANDLE df = CreateFileA("C:\\hv\\hv_get_body.txt", GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        if (df != INVALID_HANDLE_VALUE) { DWORD wr2 = 0; WriteFile(df, buf, (DWORD)cap2, &wr2, NULL); CloseHandle(df); }
        char dl[170]; char* dq = dl; dq = put(dq, "[HttpGet] body_dump=C:/hv/hv_get_body.txt bytes=");
        dq = puti(dq, (long long)total); *dq = 0; pbuf(dl, (int)(dq - dl));
    }
    if (!buf) { lua_pushstring(L, ""); return 1; }
    lua_pushlstring(L, buf, total); free(buf);
    return 1;
}
static int l_GetService(lua_State* L) {
    int ai = (lua_type(L, 1) == LUA_TSTRING) ? 1 : 2;   // aceita game:GetService("X") e dot/self
    const char* name = (lua_type(L, ai) == LUA_TSTRING) ? lua_tolstring(L, ai, NULL) : "?";
    char lbl[130]; int n = 0; const char* pre = "GetService:";
    while (*pre && n < 20) lbl[n++] = *pre++;
    { int i = 0; while (name[i] && n < 118) lbl[n++] = name[i++]; }
    lbl[n] = 0;
    gapp2("GetService", lbl);
    if (!strcmp(name, "CoreGui")) { push_instance(L, "CoreGui"); return 1; }
    push_service(L, name);
    return 1;
}
// v1.68 2.x: loadstring/load — o Luau standalone nao registra `loadstring`; hubs externos chamam.
// Port honesto: luau_compile -> luau_load; devolve funcao | (nil, msg) — mesma convencao do Lua 5.1.
static int l_loadstring_impl(lua_State* L) {
    size_t n = 0;
    const char* s = lua_tolstring(L, 1, &n);
    if (!s) { lua_pushnil(L); lua_pushstring(L, "loadstring: argumento nao e' string"); return 2; }
    size_t bc_n = 0;
    char* bc = luau_compile(s, n, NULL, &bc_n);
    if (!bc) { lua_pushnil(L); lua_pushstring(L, "loadstring: compile falhou"); return 2; }
    int r = luau_load(L, "=loadstring", bc, bc_n, 0);
    free(bc);
    if (r != 0) {
        lua_pushnil(L);
        lua_insert(L, -2);   // (nil, msg) na convencao
        return 2;
    }
    return 1;
}
// v1.68 2.x: value types sinteticos (tabelas com campos reais; SINTETICO logado 1x por tipo)
static int l_push_xyz(lua_State* L, double x, double y, double z, const char* what) {
    gapp2(what, "sintetico (tabela de campos)");
    lua_newtable(L);
    lua_pushnumber(L, x); lua_setfield(L, -2, "X");
    lua_pushnumber(L, y); lua_setfield(L, -2, "Y");
    lua_pushnumber(L, z); lua_setfield(L, -2, "Z");
    double m2 = x * x + y * y + z * z;
    lua_pushnumber(L, m2 > 0 ? sqrt(m2) : 0.0); lua_setfield(L, -2, "Magnitude");
    return 1;
}
static void vec_read2(lua_State* L, int idx, double* x, double* y) {
    *x = 0; *y = 0;
    if (lua_type(L, idx) == LUA_TNUMBER) { *x = *y = lua_tonumber(L, idx); return; }
    if (lua_type(L, idx) != LUA_TTABLE) return;
    lua_pushstring(L, "X"); lua_rawget(L, idx < 0 ? idx : idx); *x = lua_tonumber(L, -1); lua_pop(L, 1);
    lua_pushstring(L, "Y"); lua_rawget(L, idx < 0 ? idx : idx); *y = lua_tonumber(L, -1); lua_pop(L, 1);
}
static void vec_read3(lua_State* L, int idx, double* x, double* y, double* z) {
    vec_read2(L, idx, x, y);
    *z = 0;
    if (lua_type(L, idx) == LUA_TNUMBER) { *z = lua_tonumber(L, idx); return; }
    if (lua_type(L, idx) != LUA_TTABLE) return;
    lua_pushstring(L, "Z"); lua_rawget(L, idx); *z = lua_tonumber(L, -1); lua_pop(L, 1);
}
static void vec_settm(lua_State* L, int tbl_idx, const char* mtname) {
    lua_getglobal(L, mtname);
    if (lua_type(L, -1) != LUA_TTABLE) { lua_pop(L, 1); return; }
    lua_pushvalue(L, -1);
    lua_setmetatable(L, tbl_idx - 1);
    lua_pop(L, 1);
}
static int l_v2_add(lua_State* L) {
    double ax, ay, bx, by; vec_read2(L, 1, &ax, &ay); vec_read2(L, 2, &bx, &by);
    double x = ax + bx, y = ay + by;
    gapp2("Vector2.__add", "aritmetica sintetica");
    lua_newtable(L);
    lua_pushnumber(L, x); lua_setfield(L, -2, "X");
    lua_pushnumber(L, y); lua_setfield(L, -2, "Y");
    lua_pushnumber(L, sqrt(x * x + y * y)); lua_setfield(L, -2, "Magnitude");
    vec_settm(L, lua_gettop(L) + 1, "_HVV2MT");
    return 1;
}
static int l_v2_sub(lua_State* L) {
    double ax, ay, bx, by; vec_read2(L, 1, &ax, &ay); vec_read2(L, 2, &bx, &by);
    double x = ax - bx, y = ay - by;
    lua_newtable(L);
    lua_pushnumber(L, x); lua_setfield(L, -2, "X");
    lua_pushnumber(L, y); lua_setfield(L, -2, "Y");
    lua_pushnumber(L, sqrt(x * x + y * y)); lua_setfield(L, -2, "Magnitude");
    vec_settm(L, lua_gettop(L) + 1, "_HVV2MT");
    return 1;
}
static int l_v2_mul(lua_State* L) {
    double ax, ay, bx, by; vec_read2(L, 1, &ax, &ay); vec_read2(L, 2, &bx, &by);
    double x = ax * bx, y = ay * by;
    lua_newtable(L);
    lua_pushnumber(L, x); lua_setfield(L, -2, "X");
    lua_pushnumber(L, y); lua_setfield(L, -2, "Y");
    lua_pushnumber(L, sqrt(x * x + y * y)); lua_setfield(L, -2, "Magnitude");
    vec_settm(L, lua_gettop(L) + 1, "_HVV2MT");
    return 1;
}
static void ensure_vec_mts(lua_State* L) {
    lua_getglobal(L, "_HVV2MT");
    if (lua_type(L, -1) != LUA_TTABLE) {
        lua_pop(L, 1);
        lua_newtable(L);
        lua_pushcfunction(L, l_v2_add, "__add"); lua_setfield(L, -2, "__add");
        lua_pushcfunction(L, l_v2_sub, "__sub"); lua_setfield(L, -2, "__sub");
        lua_pushcfunction(L, l_v2_mul, "__mul"); lua_setfield(L, -2, "__mul");
        lua_pushvalue(L, -1);
        lua_setglobal(L, "_HVV2MT");
    } else lua_pop(L, 1);
}
static int l_v2_new(lua_State* L) {
    double x = luaL_optnumber(L, 1, 0), y = luaL_optnumber(L, 2, 0);
    gapp2("Vector2", "sintetico (tabela de campos)");
    lua_newtable(L);
    lua_pushnumber(L, x); lua_setfield(L, -2, "X");
    lua_pushnumber(L, y); lua_setfield(L, -2, "Y");
    lua_pushnumber(L, sqrt(x * x + y * y)); lua_setfield(L, -2, "Magnitude");
    vec_settm(L, lua_gettop(L) + 1, "_HVV2MT");
    return 1;
}
static int l_v2_new_impl(lua_State* L, double x2, double y2) {
    gapp2("Vector2", "constante sintetica");
    lua_newtable(L);
    lua_pushnumber(L, x2); lua_setfield(L, -2, "X");
    lua_pushnumber(L, y2); lua_setfield(L, -2, "Y");
    lua_pushnumber(L, sqrt(x2 * x2 + y2 * y2)); lua_setfield(L, -2, "Magnitude");
    vec_settm(L, lua_gettop(L) + 1, "_HVV2MT");
    return 1;
}
static int l_v2_const0(lua_State* L) { (void)L; return l_v2_new_impl(L, 0, 0); }
static int l_v2_const1(lua_State* L) { (void)L; return l_v2_new_impl(L, 1, 1); }
static int l_v3_new(lua_State* L) {
    return l_push_xyz(L, luaL_optnumber(L, 1, 0), luaL_optnumber(L, 2, 0), luaL_optnumber(L, 3, 0), "Vector3");
}
static int l_v3_zerovec(lua_State* L) { (void)L; return l_push_xyz(L, 0, 0, 0, "Vector3.zero"); }
static int l_v3_onevec(lua_State* L) { (void)L; return l_push_xyz(L, 1, 1, 1, "Vector3.one"); }static void push_color3(lua_State* L, double r, double g, double b) {
    gapp2("Color3", "sintetico (tabela de campos)");
    lua_newtable(L);
    lua_pushnumber(L, r); lua_setfield(L, -2, "R");
    lua_pushnumber(L, g); lua_setfield(L, -2, "G");
    lua_pushnumber(L, b); lua_setfield(L, -2, "B");
}
static int l_c3_fromRGB(lua_State* L) {
    push_color3(L, luaL_checknumber(L, 1) / 255.0, luaL_checknumber(L, 2) / 255.0, luaL_checknumber(L, 3) / 255.0);
    return 1;
}
static int l_c3_fromhex(lua_State* L) {
    /* P4/C2 (medido): windui L25777 faz z=Color3.fromHex(z) — parse #RRGGBB -> Color3 */
    const char* s = (lua_type(L, 1) == LUA_TSTRING) ? lua_tolstring(L, 1, NULL) : NULL;
    unsigned r = 0, g = 0, b = 0;
    if (s) {
        if (s[0] == '#') s++;
        unsigned v = 0; int n = 0;
        for (int i = 0; i < 6 && s[i]; i++) {
            char c = s[i]; unsigned d = 99;
            if (c >= '0' && c <= '9') d = (unsigned)(c - '0');
            else if (c >= 'a' && c <= 'f') d = (unsigned)(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') d = (unsigned)(c - 'A' + 10);
            if (d > 15) break;
            v = (v << 4) | d; n++;
        }
        if (n == 6) { r = (v >> 16) & 0xFFu; g = (v >> 8) & 0xFFu; b = v & 0xFFu; }
    }
    gapp2("Color3.fromHex", "parse hex sintetico (P4)");
    push_color3(L, r / 255.0, g / 255.0, b / 255.0);
    return 1;
}
static int l_c3_new(lua_State* L) {
    push_color3(L, luaL_optnumber(L, 1, 0), luaL_optnumber(L, 2, 0), luaL_optnumber(L, 3, 0));
    return 1;
}
static int l_c3_fromHSV(lua_State* L) {
    double h = luaL_optnumber(L, 1, 0), s = luaL_optnumber(L, 2, 0), v = luaL_optnumber(L, 3, 0);
    push_color3(L, h, s, v);   // guarda H/S/V nos mesmos campos (rotulado sintetico)
    return 1;
}
static int l_csk_new(lua_State* L) {   /* P4/C2 medido: windui ordena keypoints por .Time */
    gapp2("ColorSequenceKeypoint.new", "campos nomeados (P4)");
    lua_newtable(L);
    lua_pushnumber(L, luaL_optnumber(L, 1, 0)); lua_setfield(L, -2, "Time");
    lua_pushvalue(L, 2); lua_setfield(L, -2, "Value");
    return 1;
}
static int l_nsk_new(lua_State* L) {
    gapp2("NumberSequenceKeypoint.new", "campos nomeados (P4)");
    lua_newtable(L);
    lua_pushnumber(L, luaL_optnumber(L, 1, 0)); lua_setfield(L, -2, "Time");
    lua_pushnumber(L, luaL_optnumber(L, 2, 0)); lua_setfield(L, -2, "Value");
    return 1;
}
static int l_seq_new(lua_State* L) {   /* ColorSequence.new / NumberSequence.new */
    gapp2("Sequence.new", "keypoints sinteticos (P4)");
    lua_newtable(L);
    if (lua_type(L, 1) == LUA_TTABLE) {
        lua_pushvalue(L, 1);
    } else {
        lua_newtable(L);
        {   int t1 = lua_type(L, 1), t2 = lua_type(L, 2);
            if (t1 != LUA_TNIL && t1 != LUA_TNONE) { lua_pushvalue(L, 1); lua_rawseti(L, -2, 1); }
            if (t2 != LUA_TNIL && t2 != LUA_TNONE) { lua_pushvalue(L, 2); lua_rawseti(L, -2, 2); } }
    }
    lua_setfield(L, -2, "Keypoints");
    return 1;
}
static int l_ud_new(lua_State* L) {
    gapp2("UDim", "sintetico");
    lua_newtable(L);
    lua_pushnumber(L, luaL_optnumber(L, 1, 0)); lua_setfield(L, -2, "Scale");
    lua_pushnumber(L, luaL_optnumber(L, 2, 0)); lua_setfield(L, -2, "Offset");
    return 1;
}
static int l_udim2_new(lua_State* L) {
    gapp2("UDim2", "sintetico");
    double sx = luaL_optnumber(L, 1, 0), ox = luaL_optnumber(L, 2, 0), sy = luaL_optnumber(L, 3, 0), oy = luaL_optnumber(L, 4, 0);
    lua_newtable(L);
    lua_newtable(L); lua_pushnumber(L, sx); lua_setfield(L, -2, "Scale"); lua_pushnumber(L, ox); lua_setfield(L, -2, "Offset");
    lua_setfield(L, -2, "X");
    lua_newtable(L); lua_pushnumber(L, sy); lua_setfield(L, -2, "Scale"); lua_pushnumber(L, oy); lua_setfield(L, -2, "Offset");
    lua_setfield(L, -2, "Y");
    return 1;
}
// v1.69h: MICRO-SCHEDULER cooperativo. spawn/delay ENFILEIRAM uma thread; wait() de dentro de task
// YIELDA (volta pra fila), de dentro do chunk principal DRENA uma task. Sem isto o padrao do lib
// RayVoid (spawn de notificador que espera Notify definido depois + while not flag do fetch) trava.
static lua_State* g_q[64];
static int g_qy[64];
static int g_qn = 0, g_draining = 0, g_yield_budget_hit = 0;
static lua_State* g_mainL = NULL;
static lua_State* g_sched_th = NULL;
static int l_task_enqueue(lua_State* L, const char* what) {
    gapp2(what, "fila cooperativa (micro-scheduler v1.69h)");
    lua_State* th = lua_newthread(L);
    if (lua_type(L, 1) == LUA_TFUNCTION) {
        lua_pushvalue(L, 1);
        lua_xmove(L, th, 1);
        if (g_qn < 64) { g_q[g_qn] = th; g_qy[g_qn] = 0; g_qn++; }
        else gapp2(what, "fila cheia (64) — descartado");
    }
    return 1;
}
static int l_task_spawn(lua_State* L) { return l_task_enqueue(L, "task.spawn"); }
static int l_task_delay(lua_State* L) { return l_task_enqueue(L, "task.delay"); }
static void drain_one(void) {
    if (g_qn <= 0) return;
    lua_State* th = g_q[0];
    int yc = g_qy[0];
    for (int i = 1; i < g_qn; i++) { g_q[i - 1] = g_q[i]; g_qy[i - 1] = g_qy[i]; }
    g_qn--;
    int st = lua_status(th);
    if (st != 0 && st != LUA_YIELD) return;
    g_sched_th = th;
    int rr = lua_resume(th, g_mainL, 0);
    g_sched_th = NULL;
    if (rr == LUA_YIELD) {
        yc++;
        if (yc > 20000) { gapp2("task-drop", "task esperou demais (20k yields) — condicao nunca satisfeita"); g_yield_budget_hit++; return; }
        if (g_qn < 64) { g_q[g_qn] = th; g_qy[g_qn] = yc; g_qn++; }
    } else if (rr != 0) {
        const char* em = lua_tolstring(th, -1, NULL);
        gapp2("thread-erro", em ? em : "(sem mensagem)");
    }
}
static int g_hv_waitn = 0;
// v1.69c: sem scheduler, `while ... do wait() end` pendura a thread do pump (cliente se mata ~25 s, sem
// dump — classe medida). O guard conta as esperas por execucao e ABORTA com erro nomeado no 50 000o,
// devolvendo o controle ao pcall (o HvBoot retorna e o pump volta a viver).
static int l_task_wait(lua_State* L) {
    g_hv_waitn++;
    if (g_hv_waitn > 50000) {
        gapp2("wait-guard", "orcamento de esperas esgotado (loop principal sem fim)");
        lua_pushstring(L, "wait-guard: orcamento de esperas esgotado (loop principal sem fim; boot completo se instancias>0)");
        lua_error(L);
        return 0;
    }
    if (L == g_sched_th) return lua_yield(L, 0);            // dentro de task: cede
    if (!g_draining && g_qn > 0) { g_draining = 1; drain_one(); g_draining = 0; }
    return 0;
}
static int l_task_noop(lua_State* L) { (void)L; gapp2("task.noop", "chamada registrada"); return 0; }
static int l_gtrace(lua_State* L) {
    const char* k = (lua_type(L, 2) == LUA_TSTRING) ? lua_tolstring(L, 2, NULL) : NULL;
    if (k) gapp2("global-faltante", k);
    lua_pushnil(L);
    return 1;
}
// v1.68 2.x: com C:/hv/vm_trace.txt presente, _G ganha __index que LOGA os globais faltantes
// (diagnostico do corpus; sem o arquivo, nada muda).
static void maybe_trace_env(lua_State* L) {
    unsigned long n = 0;
    char* s = rfile("C:\\hv\\vm_trace.txt", &n);
    if (!s) return;
    free(s);
    lua_pushvalue(L, LUA_GLOBALSINDEX);
    lua_newtable(L);
    lua_pushcfunction(L, l_gtrace, "__index"); lua_setfield(L, -2, "__index");
    lua_setmetatable(L, -2);
    lua_pop(L, 1);
    gapp2("vm_trace", "ligado (globais faltantes serao logados)");
}
/* ---------------- v1.69: grafo de INSTANCIAS virtual (sintetico, logado) ----------------
   Instance.new cria TABELA real (props gravaveis; filhos reais em __hv_children). Membros
   desconhecidos seguem o padrao ghost-logado. Parent registra o filho no pai (FindFirstChild
   navega). CoreGui/PlayerGui/gethui = entry points virtuais. Tudo sintetico e logado. */
static int l_inst_index(lua_State* L);
static int l_inst_newindex(lua_State* L);
static int l_inst_tostring(lua_State* L);
static int l_inst_IsA(lua_State* L);
static int l_inst_FindFirstChild(lua_State* L);
static int l_inst_FindFirstChildOfClass(lua_State* L);
static int l_inst_WaitForChild(lua_State* L);
static int l_inst_GetChildren(lua_State* L);
static int l_inst_GetDescendants(lua_State* L);
static int l_inst_Destroy(lua_State* L);
static int l_inst_Clone(lua_State* L);
static int l_inst_SetAttribute(lua_State* L);
static int l_inst_GetAttribute(lua_State* L);
static void push_instance(lua_State* L, const char* cls);

static int hv2_cls_copy(lua_State* L, int objidx, char* out, int cap) {
    int n = 0;
    lua_pushstring(L, "ClassName");
    lua_rawget(L, objidx);
    const char* c = lua_tolstring(L, -1, NULL);
    if (c) while (c[n] && n < cap - 1) { out[n] = c[n]; n++; }
    out[n] = 0;
    lua_pop(L, 1);
    return n;
}
static int hv2_children_n(lua_State* L, int children_idx) {
    children_idx = (children_idx > 0) ? children_idx : (lua_gettop(L) + children_idx + 1);
    lua_pushstring(L, "__n");
    lua_rawget(L, children_idx);
    int n = (int)lua_tonumber(L, -1);
    lua_pop(L, 1);
    return n;
}
static void hv2_append_child(lua_State* L, int parent_abs, int child_abs) {
    int top0 = lua_gettop(L);
    {   char pc[48], cc[48];
        hv2_cls_copy(L, parent_abs, pc, sizeof(pc));
        hv2_cls_copy(L, child_abs, cc, sizeof(cc));
        char lbl[120]; int m = 0; const char* pre = "append:"; while (*pre && m < 20) lbl[m++] = *pre++;
        { int i = 0; while (pc[i] && m < 60) lbl[m++] = pc[i++]; }
        lbl[m++] = '>'; { int i = 0; while (cc[i] && m < 110) lbl[m++] = cc[i++]; }
        lbl[m] = 0;
        gapp2(lbl, NULL);
    }
    lua_pushstring(L, "__hv_children");
    lua_rawget(L, parent_abs);
    if (lua_type(L, -1) == LUA_TTABLE) {
        int ch = lua_gettop(L);
        int n = 0;
        lua_pushstring(L, "__n"); lua_rawget(L, ch);
        n = (int)lua_tonumber(L, -1);
        lua_pop(L, 1);
        for (;;) {
            lua_pushinteger(L, n + 1);
            lua_rawget(L, ch);
            if (lua_isnil(L, -1)) { lua_pop(L, 1); break; }
            lua_pop(L, 1);
            n++;
        }
        lua_pushinteger(L, n + 1);
        lua_pushvalue(L, child_abs);
        lua_rawset(L, ch);
        lua_pushstring(L, "__n"); lua_pushinteger(L, n + 1); lua_rawset(L, ch);
    }
    lua_settop(L, top0);
}
static void hv2_set_parent(lua_State* L, int obj_idx, int parent_idx) {
    int top0 = lua_gettop(L);
    obj_idx = (obj_idx > 0) ? obj_idx : (top0 + obj_idx + 1);
    parent_idx = (parent_idx > 0) ? parent_idx : (top0 + parent_idx + 1);
    if (lua_type(L, parent_idx) == LUA_TTABLE) {
        hv2_append_child(L, parent_idx, obj_idx);
    }
    lua_pushstring(L, "Parent");
    lua_pushvalue(L, parent_idx);
    lua_rawset(L, obj_idx);
    lua_settop(L, top0);
}

/* ---------------- v2.0 (rodada UI in-VM): OVERLAY de desenho in-process (v0) ----------------
   Instancias GUI criadas por Instance.new (ScreenGui/Frame/TextLabel/TextButton/ImageLabel/
   ScrollingFrame/TextBox) ganham o campo __hv_ui (indice em g_ui) e as props capturadas em
   l_inst_newindex sao DESENHADAS por uma thread propria (janela layered popup sobre a janela
   do Roblox DO PROPRIO PROCESSO; colorkey preto = transparente; WM_TIMER 150ms -> WM_PAINT).
   v0: sem interacao; sem hierarquia fina (Position de filho e' ABSOLUTA, nao relativa ao pai);
   sem imagens; Scale usa ref fixa 1920x1080 (a MESMA do AbsoluteSize sintetico de l_inst_index).
   Nocrt: Win32 + Luau C API + helpers do arquivo (zero manual, textos truncados, limite 128).
   Log UNICO de ativacao via gapp2("ui-overlay", ...) — nunca por frame. */
struct UiObj {
    int used; int type;        /* 0=Frame 1=TextLabel 2=TextButton 3=outro 4=ScreenGui (raiz; nao desenha) */
    float x, y, w, h;          /* pixels = Offset + Scale*ref (ref 1920x1080 fixo v0) */
    unsigned bg, fg;           /* COLORREF */
    int has_bg, has_fg;
    char text[64];             /* truncado em 63 */
    int visible;
    int parent;                /* v0.1: indice do pai em g_ui (-1 = sem pai) — posicao soma a cadeia */
    float bgtr;                /* BackgroundTransparency (desvio v0: >=0.99 = fundo invisivel) */
};
static UiObj g_ui[128];
static int g_ui_n = 0;
static CRITICAL_SECTION g_ui_cs;
static int g_ui_cs_ok = 0;
static HWND g_ui_hwnd = NULL;
static HANDLE g_ui_ev = NULL;
static volatile int g_ui_thread_tried = 0;
static volatile int g_ui_thread_state = 0;   /* 0=indefinido 1=janela ativa -1=falha */
static void hv2_ui_zero(void* p, unsigned long n) {
    unsigned char* d = (unsigned char*)p;
    for (unsigned long i = 0; i < n; i++) d[i] = 0;
}
static void hv2_ui_init(void) {
    if (!g_ui_cs_ok) { InitializeCriticalSection(&g_ui_cs); g_ui_cs_ok = 1; }
}
static int hv2_ui_type_for(const char* cls) {
    if (!cls) return -1;
    if (!strcmp(cls, "ScreenGui"))      return 4;
    if (!strcmp(cls, "Frame"))          return 0;
    if (!strcmp(cls, "TextLabel"))      return 1;
    if (!strcmp(cls, "TextButton"))     return 2;
    if (!strcmp(cls, "ImageLabel"))     return 3;
    if (!strcmp(cls, "ScrollingFrame")) return 3;
    if (!strcmp(cls, "TextBox"))        return 3;
    return -1;
}
static int hv2_ui_num_opt(lua_State* L, int tbl_abs, const char* k1, const char* k2, double* out) {
    lua_pushstring(L, k1); lua_rawget(L, tbl_abs);
    if (lua_type(L, -1) != LUA_TNUMBER && k2) { lua_pop(L, 1); lua_pushstring(L, k2); lua_rawget(L, tbl_abs); }
    int ok = (lua_type(L, -1) == LUA_TNUMBER);
    if (ok) *out = lua_tonumber(L, -1);
    lua_pop(L, 1);
    return ok;
}
/* UDim2 contratual (ver l_udim2_new, campos {X={Scale,Offset}, Y={Scale,Offset}} MAIUSCULOS) */
static void hv2_ui_udim2_px(lua_State* L, int t_abs, float* px, float* py) {
    *px = 0; *py = 0;
    if (lua_type(L, t_abs) != LUA_TTABLE) return;
    double v = 0;
    lua_pushstring(L, "X"); lua_rawget(L, t_abs);
    if (lua_type(L, -1) == LUA_TTABLE) {
        int t = lua_gettop(L);
        if (hv2_ui_num_opt(L, t, "Offset", NULL, &v)) *px = (float)v;
        if (hv2_ui_num_opt(L, t, "Scale", NULL, &v)) *px += (float)(v * 1920.0);
    }
    lua_pop(L, 1);
    lua_pushstring(L, "Y"); lua_rawget(L, t_abs);
    if (lua_type(L, -1) == LUA_TTABLE) {
        int t = lua_gettop(L);
        if (hv2_ui_num_opt(L, t, "Offset", NULL, &v)) *py = (float)v;
        if (hv2_ui_num_opt(L, t, "Scale", NULL, &v)) *py += (float)(v * 1080.0);
    }
    lua_pop(L, 1);
}
/* Color3 contratual (ver push_color3, campos {R,G,B} em 0..1; fallback minusculo) */
static int hv2_ui_color3(lua_State* L, int t_abs, unsigned* out) {
    if (lua_type(L, t_abs) != LUA_TTABLE) return 0;
    double r = 0, g = 0, b = 0;
    if (!hv2_ui_num_opt(L, t_abs, "R", "r", &r)) return 0;
    if (!hv2_ui_num_opt(L, t_abs, "G", "g", &g)) return 0;
    if (!hv2_ui_num_opt(L, t_abs, "B", "b", &b)) return 0;
    int ri = (int)(r * 255.0 + 0.5), gi = (int)(g * 255.0 + 0.5), bi = (int)(b * 255.0 + 0.5);
    if (ri < 0) ri = 0; if (ri > 255) ri = 255;
    if (gi < 0) gi = 0; if (gi > 255) gi = 255;
    if (bi < 0) bi = 0; if (bi > 255) bi = 255;
    *out = (unsigned)RGB(ri, gi, bi);
    return 1;
}
static int hv2_ui_ensure_overlay(void);
static void hv2_ui_register(lua_State* L, int obj_abs, const char* cls) {
    int t = hv2_ui_type_for(cls);
    int idx = -1;
    if (t < 0) return;
    hv2_ui_init();
    EnterCriticalSection(&g_ui_cs);
    if (g_ui_n < 128) {
        idx = g_ui_n++;
        hv2_ui_zero(&g_ui[idx], (unsigned long)sizeof(UiObj));   /* nocrt: sem memset/ZeroMemory */
        g_ui[idx].used = 1;
        g_ui[idx].type = t;
        g_ui[idx].visible = 1;
        g_ui[idx].parent = -1;   /* v0.1 */
    }
    LeaveCriticalSection(&g_ui_cs);
    if (idx < 0) { gapp2("ui-overlay", "g_ui cheio (128) - registro ignorado"); return; }
    lua_pushstring(L, "__hv_ui");
    lua_pushinteger(L, idx);
    lua_rawset(L, obj_abs);
    if (t == 4) hv2_ui_ensure_overlay();   /* CORRIGIDO: restaura o chamador (o if(0) era o residuo do V1) */
}
static void hv2_ui_setprop(lua_State* L, int obj_abs, const char* key, int val_abs) {
    if (!key) return;
    lua_pushstring(L, "__hv_ui"); lua_rawget(L, obj_abs);
    int idx = (int)lua_tointeger(L, -1);
    int has = (lua_type(L, -1) == LUA_TNUMBER);
    lua_pop(L, 1);
    if (!has || idx < 0 || idx > 127) return;
    {   int is_text = !strcmp(key, "Text");
        int is_size = !strcmp(key, "Size");
        int is_pos  = !strcmp(key, "Position");
        int is_bg   = !strcmp(key, "BackgroundColor3");
        int is_fg   = !strcmp(key, "TextColor3");
        int is_vis  = !strcmp(key, "Visible");
        int is_bgtr = !strcmp(key, "BackgroundTransparency");
        if (!(is_text || is_size || is_pos || is_bg || is_fg || is_vis || is_bgtr)) return;
        hv2_ui_init();
        EnterCriticalSection(&g_ui_cs);
        UiObj* o = &g_ui[idx];
        if (o->used) {
            if (is_text) {
                size_t len = 0;
                const char* s = lua_tolstring(L, val_abs, &len);
                size_t m = 0;
                if (s) while (m < len && m < 63 && s[m]) { o->text[m] = s[m]; m++; }
                o->text[m] = 0;
            } else if (is_size || is_pos) {
                float a = 0, b2 = 0;
                hv2_ui_udim2_px(L, val_abs, &a, &b2);
                if (is_size) { o->w = a; o->h = b2; } else { o->x = a; o->y = b2; }
            } else if (is_bg) {
                unsigned c = 0;
                if (hv2_ui_color3(L, val_abs, &c)) { o->bg = c; o->has_bg = 1; }
            } else if (is_fg) {
                unsigned c = 0;
                if (hv2_ui_color3(L, val_abs, &c)) { o->fg = c; o->has_fg = 1; }
            } else if (is_vis) {
                o->visible = lua_toboolean(L, val_abs) ? 1 : 0;
            } else {
                o->bgtr = (float)lua_tonumber(L, val_abs);
            }
        }
        LeaveCriticalSection(&g_ui_cs);
    }
}
static void hv2_ui_setparent(lua_State* L, int child_abs, int parent_abs) {
    /* v0.1: grava o indice do pai (__hv_ui de ambos) para somar a posicao no paint */
    int ci = -1, pi = -1;
    if (lua_type(L, child_abs) != LUA_TTABLE) return;
    lua_pushstring(L, "__hv_ui"); lua_rawget(L, child_abs);
    if (lua_type(L, -1) == LUA_TNUMBER) ci = (int)lua_tointeger(L, -1);
    lua_pop(L, 1);
    if (ci < 0 || ci > 127) return;
    if (lua_type(L, parent_abs) == LUA_TTABLE) {
        lua_pushstring(L, "__hv_ui"); lua_rawget(L, parent_abs);
        if (lua_type(L, -1) == LUA_TNUMBER) pi = (int)lua_tointeger(L, -1);
        lua_pop(L, 1);
    }
    if (pi < 0 || pi > 127 || pi == ci) pi = -1;
    hv2_ui_init();
    EnterCriticalSection(&g_ui_cs);
    g_ui[ci].parent = pi;
    LeaveCriticalSection(&g_ui_cs);
}
static void hv2_ui_forget(lua_State* L, int obj_abs) {
    lua_pushstring(L, "__hv_ui");
    lua_rawget(L, obj_abs);
    int idx = (int)lua_tointeger(L, -1);
    int has = (lua_type(L, -1) == LUA_TNUMBER);
    lua_pop(L, 1);
    if (!has || idx < 0 || idx > 127) return;
    hv2_ui_init();
    EnterCriticalSection(&g_ui_cs);
    g_ui[idx].used = 0;
    g_ui[idx].visible = 0;
    LeaveCriticalSection(&g_ui_cs);
}
/* --- overlay: janela layered + thread propria (criada LAZY no 1o ScreenGui) --- */
static HWND g_ui_rob = NULL;   /* cache da janela do Roblox (revalidada a cada tick) */
static HWND g_ui_enum_self = NULL;
static HWND g_ui_enum_best = NULL;
static unsigned long long g_ui_enum_area = 0;
static DWORD g_ui_enum_pid = 0;
static BOOL CALLBACK hv2_ui_enum_cb(HWND h, LPARAM lp) {
    (void)lp;
    if (h == g_ui_enum_self) return 1;
    {   DWORD pid = 0;
        GetWindowThreadProcessId(h, &pid);
        if (pid != g_ui_enum_pid) return 1; }
    if (!IsWindowVisible(h)) return 1;
    {   WCHAR cn[40];
        int n = GetClassNameW(h, cn, 40);
        int eq = 0;
        if (n > 0) {
            const WCHAR* a = cn; const WCHAR* b = L"HV2UiOverlayWnd";
            while (*a && *a == *b) { a++; b++; }
            eq = (*a == 0 && *b == 0);
        }
        if (eq) return 1;   /* nunca escolher o proprio overlay */
    }
    {   RECT r;
        if (!GetWindowRect(h, &r)) return 1;
        long w = r.right - r.left, hh = r.bottom - r.top;
        if (w <= 0 || hh <= 0) return 1;
        {   unsigned long long a2 = (unsigned long long)w * (unsigned long long)hh;
            if (a2 > g_ui_enum_area) { g_ui_enum_area = a2; g_ui_enum_best = h; } }
    }
    return 1;
}
static HWND hv2_ui_find_roblox(HWND self) {
    if (g_ui_rob && g_ui_rob != self && IsWindow(g_ui_rob) && IsWindowVisible(g_ui_rob)) {
        DWORD pid = 0;
        GetWindowThreadProcessId(g_ui_rob, &pid);
        if (pid == GetCurrentProcessId()) return g_ui_rob;
    }
    g_ui_enum_self = self;
    g_ui_enum_best = NULL;
    g_ui_enum_area = 0;
    g_ui_enum_pid = GetCurrentProcessId();
    EnumWindows(hv2_ui_enum_cb, 0);
    g_ui_rob = g_ui_enum_best;
    return g_ui_rob;
}
static void hv2_ui_sync(HWND hwnd) {
    HWND rb = hv2_ui_find_roblox(hwnd);
    if (!rb || IsIconic(rb)) { ShowWindow(hwnd, SW_HIDE); return; }
    RECT cr;
    if (!GetClientRect(rb, &cr)) { ShowWindow(hwnd, SW_HIDE); return; }
    POINT org; org.x = 0; org.y = 0;
    ClientToScreen(rb, &org);
    int w = (int)(cr.right - cr.left), h = (int)(cr.bottom - cr.top);
    if (w <= 0 || h <= 0) { ShowWindow(hwnd, SW_HIDE); return; }
    SetWindowPos(hwnd, HWND_TOPMOST, org.x, org.y, w, h, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    InvalidateRect(hwnd, NULL, TRUE);
}
static void hv2_ui_paint(HDC dc, HWND hwnd) {
    RECT cr;
    GetClientRect(hwnd, &cr);
    {   HBRUSH bk = CreateSolidBrush(RGB(0, 0, 0));   /* preto = colorkey = transparente */
        if (bk) { FillRect(dc, &cr, bk); DeleteObject(bk); } }
    if (!g_ui_cs_ok) return;
    EnterCriticalSection(&g_ui_cs);
    {   HFONT fnt = (HFONT)GetStockObject(DEFAULT_GUI_FONT);
        HGDIOBJ oldf = fnt ? SelectObject(dc, fnt) : NULL;
        for (int i = 0; i < g_ui_n; i++) {
            UiObj* o = &g_ui[i];
            if (!o->used || !o->visible || o->type == 4) continue;
            if (o->w <= 0 || o->h <= 0) continue;
            float ax = o->x, ay = o->y;
            {   int p = o->parent, d0 = 0;
                while (p >= 0 && p < g_ui_n && d0 < 8) {
                    if (g_ui[p].used) { ax += g_ui[p].x; ay += g_ui[p].y; }
                    p = g_ui[p].parent; d0++;
                }
            }
            int l = (int)ax, t = (int)ay;
            int r2 = (int)(ax + o->w), b2 = (int)(ay + o->h);
            if (l < 0) l = 0;
            if (t < 0) t = 0;
            if (r2 > cr.right) r2 = cr.right;
            if (b2 > cr.bottom) b2 = cr.bottom;
            if (r2 <= l || b2 <= t) continue;
            RECT rc; rc.left = l; rc.top = t; rc.right = r2; rc.bottom = b2;
            if (o->has_bg && o->bgtr < 0.99f) {
                HBRUSH br = CreateSolidBrush((COLORREF)o->bg);
                if (br) { FillRect(dc, &rc, br); DeleteObject(br); }
            }
            if (o->has_fg || o->has_bg) {
                HBRUSH br = CreateSolidBrush((COLORREF)(o->has_fg ? o->fg : o->bg));   /* borda 1px */
                if (br) { FrameRect(dc, &rc, br); DeleteObject(br); }
            }
            if (o->text[0]) {
                WCHAR wbuf[65]; int m = 0;
                while (o->text[m] && m < 64) { wbuf[m] = (WCHAR)(unsigned char)o->text[m]; m++; }
                wbuf[m] = 0;
                SetBkMode(dc, TRANSPARENT);
                SetTextColor(dc, (COLORREF)(o->has_fg ? o->fg : RGB(255, 255, 255)));
                TextOutW(dc, l + 4, t + 2, wbuf, m);
            }
        }
        if (oldf) SelectObject(dc, oldf);
    }
    LeaveCriticalSection(&g_ui_cs);
}
static LRESULT CALLBACK hv2_ui_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_TIMER) { hv2_ui_sync(hwnd); return 0; }
    if (msg == WM_PAINT) {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        if (dc) hv2_ui_paint(dc, hwnd);
        EndPaint(hwnd, &ps);
        return 0;
    }
    if (msg == WM_ERASEBKGND) return 1;   /* WM_PAINT pinta tudo (evita piscada) */
    return DefWindowProcW(hwnd, msg, wp, lp);
}
static int hv2_ui_make_window(void) {
    hv2_ui_init();
    {   WNDCLASSEXW wc;
        hv2_ui_zero(&wc, (unsigned long)sizeof(wc));
        wc.cbSize = (UINT)sizeof(WNDCLASSEXW);
        wc.style = 0;
        wc.lpfnWndProc = hv2_ui_wndproc;   /* V2d: WndProc proprio de volta, SEM thread (V2c) */
        wc.hInstance = GetModuleHandleW(NULL);
        wc.hbrBackground = NULL;
        wc.lpszClassName = L"HV2UiOverlayWnd";
        if (!RegisterClassExW(&wc)) {
            if (GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {   /* 1410: reuso de imagem - segue */
                g_ui_thread_state = -1;
                if (g_ui_ev) SetEvent(g_ui_ev);
                return 0;
            }
        }
        {   HWND h = CreateWindowExW(
                WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW,
                L"HV2UiOverlayWnd", L"HV2-UI-Overlay", WS_POPUP, 0, 0, 0, 0, NULL, NULL, wc.hInstance, NULL);
            if (!h) { g_ui_thread_state = -1; if (g_ui_ev) SetEvent(g_ui_ev); return 0; }
            SetLayeredWindowAttributes(h, RGB(0, 0, 0), 0, LWA_COLORKEY);   /* preto = transparente */
            g_ui_hwnd = h;
            hv2_ui_sync(h);
            ShowWindow(h, SW_SHOWNOACTIVATE);
            SetTimer(h, 1, 150, NULL);
        }
    }
    g_ui_thread_state = 1;
    if (g_ui_ev) SetEvent(g_ui_ev);
    return 1;
}
static DWORD WINAPI hv2_ui_thread(LPVOID param) {
    (void)param;
    hv2_ui_make_window();
    {   MSG msg;
        while (GetMessageW(&msg, NULL, 0, 0) > 0) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    }
    return 0;
}
static int hv2_ui_ensure_overlay(void) {
    if (g_ui_thread_state == 1) return 1;
    if (g_ui_thread_tried) return 0;   /* ja falhou uma vez: nao retenta (sem spam) */
    g_ui_thread_tried = 1;
    hv2_ui_make_window();   /* V2c: janela SINCRONA no thread atual (sem CreateThread/evento/wait) */
    if (g_ui_thread_state == 1) {
        char lb[110]; char* q = lb;
        q = put(q, "ativo (V2c): janela layered no thread do boot 0x");
        q = puthex(q, (unsigned long long)(ULONG_PTR)g_ui_hwnd);
        q = put(q, " (log 1x)");
        *q = 0;
        gapp2("ui-overlay", lb);
        return 1;
    }
    gapp2("ui-overlay", "V2c: make_window falhou - sem desenho");
    return 0;
}

static void ensure_inst_mt(lua_State* L) {
    lua_getglobal(L, "_HVINSTMT");
    if (lua_type(L, -1) == LUA_TTABLE) return;   // deixa o mt NA PILHA (bug v69a: pop deixava push_instance com -2 errado)
    lua_pop(L, 1);
    lua_newtable(L);
    lua_pushcfunction(L, l_inst_index, "__index");      lua_setfield(L, -2, "__index");
    lua_pushcfunction(L, l_inst_newindex, "__newindex"); lua_setfield(L, -2, "__newindex");
    lua_pushcfunction(L, l_inst_tostring, "__tostring"); lua_setfield(L, -2, "__tostring");
    lua_pushvalue(L, -1);
    lua_setglobal(L, "_HVINSTMT");
}
static int g_instn = 0;   // v1.69g: instancias virtuais criadas (evidencia de boot de UI)
static void push_instance(lua_State* L, const char* cls) {
    g_instn++;
    ensure_inst_mt(L);
    lua_newtable(L);
    lua_pushstring(L, cls); lua_setfield(L, -2, "ClassName");
    lua_pushstring(L, cls); lua_setfield(L, -2, "Name");
    lua_newtable(L); lua_setfield(L, -2, "__hv_children");
    lua_pushvalue(L, -2);
    lua_setmetatable(L, -2);
    lua_remove(L, -2);
}
static int l_instance_new(lua_State* L) {
    int nargs = lua_gettop(L);   // ★ ANTES de qualquer push: com 1 arg, o OBJ ocuparia o slot 2 e se auto-parentearia (bug v69b)
    const char* cls = (lua_type(L, 1) == LUA_TSTRING) ? lua_tolstring(L, 1, NULL) : "Instance";
    char lbl[110]; int n = 0; const char* pre = "Instance.new:";
    while (*pre && n < 40) lbl[n++] = *pre++;
    { int i = 0; while (cls[i] && n < 96) lbl[n++] = cls[i++]; }
    lbl[n] = 0;
    gapp2(lbl, "objeto virtual (sintetico)");
    push_instance(L, cls);
    hv2_ui_register(L, lua_gettop(L), cls);   // v2.0: espelha classes GUI no overlay (grava __hv_ui)
    if (nargs >= 2 && lua_type(L, 2) == LUA_TTABLE) hv2_set_parent(L, -1, 2);
    return 1;
}
static int l_inst_tostring(lua_State* L) {
    char cls[72];
    hv2_cls_copy(L, 1, cls, sizeof(cls));
    char o2[96]; char* q = o2; q = put(q, "<HV2-Instance:");
    { int i = 0; while (cls[i] && q < o2 + 90) *q++ = cls[i++]; }
    *q++ = '>'; *q = 0;
    lua_pushstring(L, o2);
    return 1;
}
static int l_inst_newindex(lua_State* L) {
    const char* key = (lua_type(L, 2) == LUA_TSTRING) ? lua_tolstring(L, 2, NULL) : NULL;
    if (key && !strcmp(key, "Parent")) { hv2_set_parent(L, 1, 3); hv2_ui_setparent(L, 1, 3); return 0; }
    if (key && (!strcmp(key, "Text") || !strcmp(key, "Size") || !strcmp(key, "Position")
             || !strcmp(key, "Visible") || !strcmp(key, "BackgroundColor3") || !strcmp(key, "Image")
             || !strcmp(key, "ImageColor3") || !strcmp(key, "TextColor3") || !strcmp(key, "Transparency")
             || !strcmp(key, "AnchorPoint") || !strcmp(key, "ZIndex"))) {
        gapp2("inst-prop", key);
    }
    hv2_ui_setprop(L, 1, key, 3);   // v2.0: props de UI -> g_ui (se o objeto tem __hv_ui); rawset abaixo preservado
    lua_pushvalue(L, 2);
    lua_pushvalue(L, 3);
    lua_rawset(L, 1);
    return 0;
}
static int l_inst_index(lua_State* L) {
    const char* key = (lua_type(L, 2) == LUA_TSTRING) ? lua_tolstring(L, 2, NULL) : NULL;
    if (key) {
        // v1.69d: props NUMERICAS/VETORIAIS com defaults reais (evita "compare table < number" nos hubs)
        if (!strcmp(key, "AbsoluteSize")) {
            lua_newtable(L);
            lua_pushnumber(L, 1920); lua_setfield(L, -2, "X");
            lua_pushnumber(L, 1080); lua_setfield(L, -2, "Y");
            lua_pushnumber(L, 2203); lua_setfield(L, -2, "Magnitude");
            return 1;
        }
        if (!strcmp(key, "TextBounds") || !strcmp(key, "CursorPosition")) {
            lua_newtable(L);
            lua_pushnumber(L, 0); lua_setfield(L, -2, "X");
            lua_pushnumber(L, 0); lua_setfield(L, -2, "Y");
            lua_pushnumber(L, 0); lua_setfield(L, -2, "Magnitude");
            return 1;
        }
        if (!strcmp(key, "TextFits")) { lua_pushboolean(L, 1); return 1; }
        if (!strcmp(key, "AbsolutePosition") || !strcmp(key, "Position")) {
            lua_newtable(L);
            lua_pushnumber(L, 0); lua_setfield(L, -2, "X");
            lua_pushnumber(L, 0); lua_setfield(L, -2, "Y");
            lua_pushnumber(L, 0); lua_setfield(L, -2, "Magnitude");
            return 1;
        }
        if (!strcmp(key, "Size")) {
            lua_newtable(L);
            lua_pushnumber(L, 100); lua_setfield(L, -2, "X");
            lua_pushnumber(L, 100); lua_setfield(L, -2, "Y");
            lua_pushnumber(L, 141); lua_setfield(L, -2, "Magnitude");
            return 1;
        }
        if (!strcmp(key, "ZIndex") || !strcmp(key, "DisplayOrder") || !strcmp(key, "Rotation")
         || !strcmp(key, "Transparency") || !strcmp(key, "BackgroundTransparency")
         || !strcmp(key, "TextTransparency") || !strcmp(key, "BorderSizePixel")
         || !strcmp(key, "TextSize") || !strcmp(key, "Font") == 0 && 0) {
            lua_pushnumber(L, 0);
            return 1;
        }
        if (!strcmp(key, "Visible")) { lua_pushboolean(L, 1); return 1; }
        if (!strcmp(key, "FindFirstChild")) { lua_pushcfunction(L, l_inst_FindFirstChild, "FindFirstChild"); return 1; }
        if (!strcmp(key, "FindFirstChildOfClass")) { lua_pushcfunction(L, l_inst_FindFirstChildOfClass, "FindFirstChildOfClass"); return 1; }
        if (!strcmp(key, "WaitForChild")) { lua_pushcfunction(L, l_inst_WaitForChild, "WaitForChild"); return 1; }
        if (!strcmp(key, "GetChildren")) { lua_pushcfunction(L, l_inst_GetChildren, "GetChildren"); return 1; }
        if (!strcmp(key, "GetDescendants")) { lua_pushcfunction(L, l_inst_GetDescendants, "GetDescendants"); return 1; }
        if (!strcmp(key, "Destroy")) { lua_pushcfunction(L, l_inst_Destroy, "Destroy"); return 1; }
        if (!strcmp(key, "Clone")) { lua_pushcfunction(L, l_inst_Clone, "Clone"); return 1; }
        if (!strcmp(key, "IsA")) { lua_pushcfunction(L, l_inst_IsA, "IsA"); return 1; }
        if (!strcmp(key, "SetAttribute")) { lua_pushcfunction(L, l_inst_SetAttribute, "SetAttribute"); return 1; }
        if (!strcmp(key, "GetAttribute")) { lua_pushcfunction(L, l_inst_GetAttribute, "GetAttribute"); return 1; }
        char lbl[170]; int n = 0;
        char cls[72]; hv2_cls_copy(L, 1, cls, sizeof(cls));
        const char* pre = "inst:"; while (*pre && n < 10) lbl[n++] = *pre++;
        { int i = 0; while (cls[i] && n < 64) lbl[n++] = cls[i++]; }
        lbl[n++] = '.'; { int i = 0; while (key[i] && n < 150) lbl[n++] = key[i++]; }
        lbl[n] = 0;
        gapp2(lbl, NULL);
        push_stub(L, lbl);
        return 1;
    }
    lua_pushnil(L);
    return 1;
}
static int l_inst_FindFirstChild(lua_State* L) {
    const char* name = (lua_type(L, 2) == LUA_TSTRING) ? lua_tolstring(L, 2, NULL) : NULL;
    int top0 = lua_gettop(L);
    lua_pushstring(L, "__hv_children");
    lua_rawget(L, 1);
    if (lua_type(L, -1) == LUA_TTABLE) {
        int ch = lua_gettop(L);
        int n = 0;
        lua_pushstring(L, "__n"); lua_rawget(L, ch); n = (int)lua_tonumber(L, -1); lua_pop(L, 1);
        for (int i = 1; i <= n; i++) {
            lua_rawgeti(L, ch, i);
            if (lua_type(L, -1) == LUA_TTABLE) {
                lua_pushstring(L, "Name");
                lua_rawget(L, -2);
                const char* cn = lua_tolstring(L, -1, NULL);
                int hit = cn && name && !strcmp(cn, name);
                lua_pop(L, 1);
                if (hit) { lua_replace(L, top0 + 1); lua_settop(L, top0 + 1); return 1; }
            }
            lua_pop(L, 1);
        }
    }
    lua_settop(L, top0);
    {   char lbl[120]; int n = 0; const char* pre = "FindFirstChild:";
        while (*pre && n < 30) lbl[n++] = *pre++;
        { int i = 0; while (name && name[i] && n < 110) lbl[n++] = name[i++]; }
        lbl[n] = 0;
        gapp2(lbl, "nao existe -> ghost (sintetico)"); }
    push_stub(L, "ffc-ghost");
    return 1;
}
static int l_inst_FindFirstChildOfClass(lua_State* L) {
    const char* cls = (lua_type(L, 2) == LUA_TSTRING) ? lua_tolstring(L, 2, NULL) : NULL;
    int top0 = lua_gettop(L);
    lua_pushstring(L, "__hv_children");
    lua_rawget(L, 1);
    if (lua_type(L, -1) == LUA_TTABLE) {
        int ch = lua_gettop(L);
        int n = 0;
        lua_pushstring(L, "__n"); lua_rawget(L, ch); n = (int)lua_tonumber(L, -1); lua_pop(L, 1);
        for (int i = 1; i <= n; i++) {
            lua_rawgeti(L, ch, i);
            if (lua_type(L, -1) == LUA_TTABLE) {
                char c2[64]; hv2_cls_copy(L, -1, c2, sizeof(c2));
                if (cls && !strcmp(c2, cls)) { lua_replace(L, top0 + 1); lua_settop(L, top0 + 1); return 1; }
            }
            lua_pop(L, 1);
        }
    }
    lua_settop(L, top0);
    gapp2("FindFirstChildOfClass", "nao existe -> ghost");
    push_stub(L, "ffcc-ghost");
    return 1;
}
static int l_inst_WaitForChild(lua_State* L) { return l_inst_FindFirstChild(L); }
static void hv2_collect(lua_State* L, int obj_abs, int out_abs, int* on) {
    static int depth = 0;
    if (depth > 6) return;                       // guard: nunca recursao infinita (stack overflow v69a)
    depth++;
    int top0 = lua_gettop(L);
    lua_pushstring(L, "__hv_children");
    lua_rawget(L, obj_abs);
    if (lua_type(L, -1) == LUA_TTABLE) {
        int ch = lua_gettop(L);
        int n = 0;
        lua_pushstring(L, "__n"); lua_rawget(L, ch); n = (int)lua_tonumber(L, -1); lua_pop(L, 1);
        for (int i = 1; i <= n; i++) {
            lua_rawgeti(L, ch, i);
            if (lua_type(L, -1) == LUA_TTABLE) {
                int cur = lua_gettop(L);
                *on += 1;
                lua_pushvalue(L, cur);
                lua_rawseti(L, out_abs, *on);
                hv2_collect(L, cur, out_abs, on);
            }
            lua_pop(L, 1);
        }
    }
    lua_pop(L, 1);
    lua_settop(L, top0);
    depth--;
}
static int l_inst_GetChildren(lua_State* L) {
    int top0 = lua_gettop(L);
    lua_newtable(L);
    int out = top0 + 1;
    lua_pushstring(L, "__hv_children"); lua_rawget(L, 1);
    if (lua_type(L, -1) == LUA_TTABLE) {
        int ch = lua_gettop(L);
        int n = 0;
        lua_pushstring(L, "__n"); lua_rawget(L, ch); n = (int)lua_tonumber(L, -1); lua_pop(L, 1);
        for (int i = 1; i <= n; i++) {
            lua_rawgeti(L, ch, i);
            if (lua_type(L, -1) == LUA_TTABLE) lua_rawseti(L, out, i);
            else lua_pop(L, 1);
        }
    }
    lua_settop(L, out);
    return 1;
}
static int l_inst_GetDescendants(lua_State* L) {
    int top0 = lua_gettop(L);
    lua_newtable(L);
    int out = top0 + 1;
    int on = 0;
    hv2_collect(L, 1, out, &on);
    lua_settop(L, out);
    return 1;
}
static int l_inst_Destroy(lua_State* L) {
    int top0 = lua_gettop(L);
    hv2_ui_forget(L, 1);   // v2.0: objeto destruido para de ser desenhado (filhos ficam - limitacao v0)
    // tira a si mesmo da lista do Parent (best effort) e limpa os proprios filhos
    lua_pushstring(L, "Parent"); lua_rawget(L, 1);
    if (lua_type(L, -1) == LUA_TTABLE) {
        int par = lua_gettop(L);
        lua_pushstring(L, "__hv_children"); lua_rawget(L, par);
        if (lua_type(L, -1) == LUA_TTABLE) {
            int ch = lua_gettop(L);
            int n = 0;
            lua_pushstring(L, "__n"); lua_rawget(L, ch); n = (int)lua_tonumber(L, -1); lua_pop(L, 1);
            lua_newtable(L);
            int nw = lua_gettop(L);
            int nn = 0;
            for (int i = 1; i <= n; i++) {
                lua_rawgeti(L, ch, i);
                if (lua_type(L, -1) == LUA_TTABLE && !lua_rawequal(L, -1, 1)) {
                    nn += 1;
                    lua_pushvalue(L, -1);
                    lua_rawseti(L, nw, nn);
                }
                lua_pop(L, 1);
            }
            lua_pushstring(L, "__n"); lua_pushinteger(L, nn); lua_rawset(L, nw);
            lua_pushstring(L, "__hv_children"); lua_pushvalue(L, nw); lua_rawset(L, par);
        }
    }
    lua_settop(L, top0);
    lua_pushstring(L, "Parent"); lua_pushnil(L); lua_rawset(L, 1);
    lua_pushstring(L, "__hv_children"); lua_newtable(L); lua_rawset(L, 1);
    lua_pushnil(L);
    return 1;
}
static int l_inst_Clone(lua_State* L) {
    char cls[72];
    hv2_cls_copy(L, 1, cls, sizeof(cls));
    gapp2("Instance:Clone", cls);
    push_instance(L, cls);
    return 1;
}
static int l_inst_IsA(lua_State* L) {
    const char* want = (lua_type(L, 2) == LUA_TSTRING) ? lua_tolstring(L, 2, NULL) : NULL;
    char cls[72];
    hv2_cls_copy(L, 1, cls, sizeof(cls));
    lua_pushboolean(L, want && !strcmp(cls, want));
    return 1;
}
static int l_inst_SetAttribute(lua_State* L) { gapp2("inst:SetAttribute", "no-op sintetico"); return 0; }
static int l_inst_GetAttribute(lua_State* L) { gapp2("inst:GetAttribute", "nil sintetico"); lua_pushnil(L); return 1; }
static int l_game_index(lua_State* L) {
    const char* key = (lua_type(L, 2) == LUA_TSTRING) ? lua_tolstring(L, 2, NULL) : NULL;
    if (key && !strcmp(key, "GetObjects")) { lua_pushcfunction(L, l_game_GetObjects, "GetObjects"); return 1; }
    if (key && !strcmp(key, "CoreGui")) { gapp2("game.CoreGui", "instancia virtual"); push_instance(L, "CoreGui"); return 1; }
    if (key && key[0] >= 'A' && key[0] <= 'Z') {
        gapp2("game.servico", key);
        push_service(L, key);
        return 1;
    }
    if (key) gapp2("game.membro", key);
    push_stub(L, "game.membro");
    return 1;
}
static int l_ret_false(lua_State* L) { (void)L; lua_pushboolean(L, 0); return 1; }
static int l_ret_true(lua_State* L) { (void)L; lua_pushboolean(L, 1); return 1; }
static int l_players_empty(lua_State* L) { (void)L; gapp2("Players:GetPlayers", "{} sintetico"); lua_newtable(L); return 1; }
static int l_v2_new_impl(lua_State* L, double x2, double y2);
static int l_svc_index(lua_State* L);
static int l_guiservice_inset(lua_State* L) { return l_v2_new_impl(L, 0, 0); }
// v1.69i: fabricas de classes comuns (campos posicionais reais; SINTETICO logado)
static int l_generic_new(lua_State* L) {
    int n = lua_gettop(L);
    gapp2("class.new", "(fabrica sintetica)");
    lua_newtable(L);
    for (int i = 1; i <= n && i <= 6; i++) {
        lua_pushinteger(L, (long long)i);
        lua_pushvalue(L, i);
        lua_rawset(L, -3);
    }
    return 1;
}
static int l_brickcolor_new(lua_State* L) {
    gapp2("BrickColor", "sintetico (Number=0 + Color)");
    lua_newtable(L);
    lua_pushinteger(L, 0); lua_setfield(L, -2, "Number");
    lua_pushstring(L, "Synthetic"); lua_setfield(L, -2, "Name");
    push_color3(L, 0.5, 0.5, 0.5);
    lua_setfield(L, -2, "Color");
    return 1;
}
static int l_uis_mouseloc(lua_State* L) { return l_v2_new_impl(L, 0, 0); }
static void ensure_svc_mt(lua_State* L) {
    lua_getglobal(L, "_HVSVCMT");
    if (lua_type(L, -1) == LUA_TTABLE) return;
    lua_pop(L, 1);
    lua_newtable(L);
    lua_pushcfunction(L, l_svc_index, "__index");
    lua_setfield(L, -2, "__index");
    lua_pushvalue(L, -1);
    lua_setglobal(L, "_HVSVCMT");
}
static void push_service(lua_State* L, const char* name) {
    ensure_svc_mt(L);
    lua_newtable(L);
    lua_pushstring(L, name); lua_setfield(L, -2, "ClassName");
    lua_pushstring(L, name); lua_setfield(L, -2, "Name");
    lua_pushstring(L, name); lua_setfield(L, -2, "__hv_name");
    lua_pushvalue(L, -2);
    lua_setmetatable(L, -2);
    lua_remove(L, -2);
}
static int l_svc_index(lua_State* L) {
    const char* key = (lua_type(L, 2) == LUA_TSTRING) ? lua_tolstring(L, 2, NULL) : NULL;
    char nm[80]; int n = 0;
    lua_pushstring(L, "__hv_name");
    lua_rawget(L, 1);
    const char* sname = lua_tolstring(L, -1, NULL);
    { int i = 0; while (sname && sname[i] && n < 70) nm[n++] = sname[i++]; }
    nm[n] = 0;
    lua_pop(L, 1);
    if (key) {
        if (!strcmp(nm, "RunService")) {
            if (!strcmp(key, "IsStudio")) { lua_pushcfunction(L, l_ret_false, "IsStudio"); return 1; }
            if (!strcmp(key, "IsServer")) { lua_pushcfunction(L, l_ret_false, "IsServer"); return 1; }
            if (!strcmp(key, "IsClient")) { lua_pushcfunction(L, l_ret_true, "IsClient"); return 1; }
            if (!strcmp(key, "IsRunning")) { lua_pushcfunction(L, l_ret_true, "IsRunning"); return 1; }
            if (!strcmp(key, "IsEdit")) { lua_pushcfunction(L, l_ret_false, "IsEdit"); return 1; }
        }
        if (!strcmp(nm, "Players")) {
            if (!strcmp(key, "GetPlayers")) { lua_pushcfunction(L, l_players_empty, "GetPlayers"); return 1; }
        }
        if (!strcmp(nm, "GuiService")) {
            if (!strcmp(key, "GetGuiInset")) { lua_pushcfunction(L, l_guiservice_inset, "GetGuiInset"); return 1; }
        }
        if (!strcmp(nm, "UserInputService")) {
            if (!strcmp(key, "TouchEnabled")) { lua_pushcfunction(L, l_ret_false, "TouchEnabled"); return 1; }
            if (!strcmp(key, "KeyboardEnabled")) { lua_pushcfunction(L, l_ret_true, "KeyboardEnabled"); return 1; }
            if (!strcmp(key, "MouseEnabled")) { lua_pushcfunction(L, l_ret_true, "MouseEnabled"); return 1; }
            if (!strcmp(key, "GamepadEnabled")) { lua_pushcfunction(L, l_ret_false, "GamepadEnabled"); return 1; }
            if (!strcmp(key, "GetFocusedTextBox")) { lua_pushcfunction(L, l_ret_false, "GetFocusedTextBox"); return 1; }
            if (!strcmp(key, "GetMouseLocation")) { lua_pushcfunction(L, l_uis_mouseloc, "GetMouseLocation"); return 1; }
        }
        if (!strcmp(nm, "LocalizationService")) { if (!strcmp(key, "SystemLocaleId")) { lua_pushstring(L, "en-us"); return 1; } if (!strcmp(key, "LocaleId")) { lua_pushstring(L, "en-us"); return 1; } }   /* P4/C2 medido: windui L24892 string.match(g.SystemLocaleId,"^[a-z]+") */
        {   char lbl[170]; int m = 0; const char* pre = "svc:"; while (*pre && m < 10) lbl[m++] = *pre++;
            { int i = 0; while (nm[i] && m < 60) lbl[m++] = nm[i++]; }
            lbl[m++] = '.'; { int i = 0; while (key[i] && m < 150) lbl[m++] = key[i++]; }
            lbl[m] = 0;
            gapp2(lbl, NULL); }
    }
    push_stub(L, "svc-ghost");
    return 1;
}
static int l_tick(lua_State* L) { (void)L; ((void)0); lua_pushnumber(L, (double)clock() / 1000.0); return 1; }
static int l_game_GetObjects(lua_State* L) {
    const char* url = (lua_type(L, 2) == LUA_TSTRING) ? lua_tolstring(L, 2, NULL) : "?";
    gapp2("game:GetObjects", url);
    lua_newtable(L);
    push_instance(L, "Folder");
    lua_rawseti(L, -2, 1);
    return 1;
}
static int l_gethui(lua_State* L) { (void)L; gapp2("gethui", "CoreGui virtual (sintetico)"); push_instance(L, "CoreGui"); return 1; }
static int l_enum_index(lua_State* L) {
    const char* key = (lua_type(L, 2) == LUA_TSTRING) ? lua_tolstring(L, 2, NULL) : NULL;
    if (key) gapp2("Enum.membro", key);
    push_stub(L, "enum-ghost");
    return 1;
}
static void setup_game(lua_State* L) {
    lua_newtable(L);
    lua_pushstring(L, "DataModel"); lua_setfield(L, -2, "ClassName");
    lua_pushstring(L, "Game");      lua_setfield(L, -2, "Name");
    lua_pushinteger(L, 0);          lua_setfield(L, -2, "GameId");
    lua_pushinteger(L, 0);          lua_setfield(L, -2, "PlaceId");
    lua_pushinteger(L, 0);          lua_setfield(L, -2, "CreatorId");
    lua_pushstring(L, "");          lua_setfield(L, -2, "JobId");
    lua_pushcfunction(L, l_HttpGet, "HttpGet");        lua_setfield(L, -2, "HttpGet");
    lua_pushcfunction(L, l_HttpGet, "HttpGetAsync");   lua_setfield(L, -2, "HttpGetAsync");
    lua_pushcfunction(L, l_GetService, "GetService");  lua_setfield(L, -2, "GetService");
    lua_pushcfunction(L, l_GetService, "FindService"); lua_setfield(L, -2, "FindService");
    lua_setglobal(L, "game");
    gapp2("game.sintetico", "GameId=0 PlaceId=0 JobId='' (VM standalone; sem canal p/ o jogo)");
    lua_getglobal(L, "game");
    lua_newtable(L);
    lua_pushcfunction(L, l_game_index, "__index");
    lua_setfield(L, -2, "__index");
    lua_setmetatable(L, -2);
    lua_pop(L, 1);
    push_stub(L, "workspace"); lua_setglobal(L, "workspace");
    lua_newtable(L);
    lua_pushcfunction(L, l_instance_new, "new"); lua_setfield(L, -2, "new");
    lua_setglobal(L, "Instance");
    lua_pushcfunction(L, l_gethui, "gethui"); lua_setglobal(L, "gethui");
    lua_newtable(L);
    lua_newtable(L);
    lua_pushcfunction(L, l_enum_index, "__index");
    lua_setfield(L, -2, "__index");
    lua_setmetatable(L, -2);
    lua_setglobal(L, "Enum");
    gapp2("Instance/gethui/Enum", "registration v1.69 (sintetico, logado)");
    g_mainL = L;   // v1.69h
    // v1.69b: global `script` virtual (Script com Parent Folder) — libs de UI usam script.Parent
    push_instance(L, "Folder");
    push_instance(L, "Script");
    hv2_set_parent(L, -1, -2);
    lua_pushvalue(L, -1); lua_setglobal(L, "script");
    lua_pop(L, 2);
    gapp2("script", "instancia virtual (Script em Folder) — sintetico");
    lua_newtable(L);
    lua_pushcfunction(L, l_task_spawn, "spawn"); lua_setfield(L, -2, "spawn");
    lua_pushcfunction(L, l_task_spawn, "defer"); lua_setfield(L, -2, "defer");
    lua_pushcfunction(L, l_task_wait, "wait");   lua_setfield(L, -2, "wait");
    lua_pushcfunction(L, l_task_delay, "delay"); lua_setfield(L, -2, "delay");
    lua_pushcfunction(L, l_task_noop, "cancel"); lua_setfield(L, -2, "cancel");
    lua_setglobal(L, "task");
    lua_pushcfunction(L, l_task_wait, "wait"); lua_setglobal(L, "wait");   // v1.69c (mesmo guard)
    lua_pushcfunction(L, l_tick, "tick"); lua_setglobal(L, "tick");        // v1.69g (RayVoid UI-ready real)
    lua_pushcfunction(L, l_tick, "time"); lua_setglobal(L, "time");
    lua_pushcfunction(L, l_tick, "elapsedTime"); lua_setglobal(L, "elapsedTime");
    ensure_vec_mts(L);
    {   const char* CLS[] = { "TweenInfo", "NumberSequence", "ColorSequence", "NumberSequenceKeypoint",
                              "ColorSequenceKeypoint", "NumberRange", "Rect", "Font", "RaycastParams",
                              "OverlapParams", "PhysicalProperties", "Symbol", "CatalogSearchParams" };
        for (int ci = 0; ci < (int)(sizeof(CLS) / sizeof(CLS[0])); ci++) {
            lua_newtable(L);
            lua_pushcfunction(L, l_generic_new, "new");
            lua_setfield(L, -2, "new");
            lua_setglobal(L, CLS[ci]);
        }
        lua_newtable(L);
        lua_pushcfunction(L, l_brickcolor_new, "new"); lua_setfield(L, -2, "new");
        lua_pushcfunction(L, l_brickcolor_new, "fromRGB"); lua_setfield(L, -2, "fromRGB");
        lua_setglobal(L, "BrickColor");
    }
    lua_newtable(L);
    lua_pushcfunction(L, l_v3_new, "new"); lua_setfield(L, -2, "new");
    lua_pushcfunction(L, l_v3_zerovec, "zero"); lua_setfield(L, -2, "zero");
    lua_pushcfunction(L, l_v3_onevec, "one"); lua_setfield(L, -2, "one");
    lua_setglobal(L, "Vector3");
    lua_newtable(L);
    lua_pushcfunction(L, l_v2_new, "new"); lua_setfield(L, -2, "new");
    lua_pushcfunction(L, l_v2_const0, "zero"); lua_setfield(L, -2, "zero");
    lua_pushcfunction(L, l_v2_const1, "one"); lua_setfield(L, -2, "one");
    lua_setglobal(L, "Vector2");
    lua_newtable(L);
    lua_pushcfunction(L, l_c3_fromRGB, "fromRGB"); lua_setfield(L, -2, "fromRGB");
    lua_pushcfunction(L, l_c3_new, "new"); lua_setfield(L, -2, "new");
    lua_pushcfunction(L, l_c3_fromHSV, "fromHSV"); lua_setfield(L, -2, "fromHSV");
    lua_pushcfunction(L, l_c3_fromhex, "fromHex"); lua_setfield(L, -2, "fromHex");
    lua_setglobal(L, "Color3");
    lua_newtable(L);
    lua_pushcfunction(L, l_csk_new, "new"); lua_setfield(L, -2, "new");
    lua_setglobal(L, "ColorSequenceKeypoint");
    lua_newtable(L);
    lua_pushcfunction(L, l_nsk_new, "new"); lua_setfield(L, -2, "new");
    lua_setglobal(L, "NumberSequenceKeypoint");
    lua_newtable(L);
    lua_pushcfunction(L, l_seq_new, "new"); lua_setfield(L, -2, "new");
    lua_setglobal(L, "ColorSequence");
    lua_newtable(L);
    lua_pushcfunction(L, l_seq_new, "new"); lua_setfield(L, -2, "new");
    lua_setglobal(L, "NumberSequence");
    lua_newtable(L);
    lua_pushcfunction(L, l_ud_new, "new"); lua_setfield(L, -2, "new");
    lua_setglobal(L, "UDim");
    lua_newtable(L);
    lua_pushcfunction(L, l_udim2_new, "new"); lua_setfield(L, -2, "new");
    lua_setglobal(L, "UDim2");
    maybe_trace_env(L);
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
    g_hv_waitn = 0;   // v1.69c: orcamento de esperas por execucao
    g_qn = 0; g_draining = 0; g_yield_budget_hit = 0; g_sched_th = NULL;   // v1.69h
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
    {   unsigned long long rid = *(unsigned long long*)(ULONG_PTR)(st + 96);   // v1.70: RUN_ID do load
        p = put(p, "\r\nrun_id="); p = puti(p, (long long)rid); }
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
                        lua_pushcfunction(L, l_loadstring_impl, "loadstring"); lua_setglobal(L, "loadstring");
                        // v1.68 PARTE 2: surface minima de jogo (game/HttpGet/GetService + workspace stub)
                        setup_game(L);
                        p = put(p, "surface=game(HttpGet=real/wininet; GetService/workspace=stub-logado; GameId/PlaceId=sinteticos)\r\n");
                        p = put(p, "instancias="); p = puti(p, (long long)g_instn); p = put(p, "\r\n"); MARK();
                        int ld = luau_load(L, "vm_in", bc, bc_n, 0);
                        p = put(p, "load_ret="); p = puti(p, ld); p = put(p, "\r\n"); MARK();
                        if (ld != 0) {
                            p = put(p, "load_err="); const char* m = lua_tolstring(L, -1, NULL); if (m) p = put(p, m);
                            p = put(p, "\r\n");
                        } else {
                            int r = lua_pcall(L, 0, 1, 0);
                            p = put(p, "pcall_ret="); p = puti(p, r); p = put(p, "\r\n"); MARK();
                            {   // v1.69f: anel das ultimas 40 linhas de [gap] (contexto da parada)
                                p = put(p, "gaps_tail:\r\n");
                                int start = (g_gaps_n < 40) ? 0 : g_gaps_i;
                                for (int gi = 0; gi < g_gaps_n && p < e; gi++) {
                                    int idx = (start + gi) % 40;
                                    p = put(p, "  "); 
                                    for (int ci = 0; g_gaps[idx][ci] && p < e; ci++) *p++ = g_gaps[idx][ci];
                                    p = put(p, "\r\n");
                                }
                                MARK();
                            }
                            if (r != 0) {
                                p = put(p, "pcall_err="); const char* m = lua_tolstring(L, -1, NULL); if (m) p = put(p, m);
                                p = put(p, "\r\n");
                                p = put(p, "instancias_fim="); p = puti(p, (long long)g_instn); p = put(p, "\r\n");
                            } else {
                                int t = lua_type(L, -1);
                                p = put(p, "lua_type="); p = puti(p, t); p = put(p, "\r\n");
                                if (t == LUA_TNUMBER) { p = put(p, "lua_num="); p = puti(p, (long long)lua_tonumber(L, -1)); p = put(p, "\r\n"); }
                            }
                        }
                        // v1.70: libera a VM da injecao (heap do Luau) — sem isso o reuso da imagem
                        // nao devolveria os ~2 MB/injecao medidos no vazamento da sequencia.
                        lua_close(L);
                        p = put(p, "vm_closed=1\r\n");
                    } else { p = put(p, "stop_no_load\r\n"); }
                } else { p = put(p, "stop_no_L\r\n"); }
            } else { p = put(p, "stop_no_bc\r\n"); }
            free(bc);   // v1.70: devolve o bytecode
        } else { p = put(p, "stop_no_src\r\n"); }
        free(src);   // v1.70: devolve a copia do script
    } else { p = put(p, "stop_stage1\r\n"); }
    if (g_pn > 0) { p = put(p, "prints="); p = puti(p, g_pn); p = put(p, "\r\n"); for (int i = 0; i < g_pn && p < e; i++) *p++ = g_pbuf[i]; }
    MARK();
    *(unsigned long long*)(ULONG_PTR)(st + 56) = 999;
    return 1;
}
