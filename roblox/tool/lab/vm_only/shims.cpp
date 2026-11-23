// shims.cpp — v1.68: substitutos SEM CRT para o runtime nocrt (vm-only), reconstruidos a partir
// da lista de UNRESOLVED do linker. Tudo aqui existe por um simbolo que o link exige:
// alocador (malloc/free/realloc), errno, TLS minimo, operator new/delete e stubs no-return para
// caminhos de excecao (desligados com /EHs-c-). Import libs (ucrt_extra.lib) cobrem libc/luau;
// este arquivo cobre o que nao vem de DLL nenhuma.
#include <windows.h>
#include <stddef.h>

extern "C" int _fltused = 0;
extern "C" unsigned long _tls_index = 0;

static void hmemcpy2(void* d, const void* s, size_t n) {
    unsigned char* dd = (unsigned char*)d; const unsigned char* ss = (const unsigned char*)s;
    for (size_t i = 0; i < n; i++) dd[i] = ss[i];
}

extern "C" void* hv_heap_alloc(size_t n) { return HeapAlloc(GetProcessHeap(), 0, n ? n : 1); }
static void hv_heap_free(void* p) { if (p) HeapFree(GetProcessHeap(), 0, p); }

extern "C" void* malloc(size_t n) { return hv_heap_alloc(n); }
extern "C" void  free(void* p) { hv_heap_free(p); }
extern "C" void* realloc(void* p, size_t n) {
    if (!p) return hv_heap_alloc(n);
    if (!n) { hv_heap_free(p); return NULL; }
    SIZE_T old = HeapSize(GetProcessHeap(), 0, p);
    if (old == (SIZE_T)-1) old = 0;
    void* q = hv_heap_alloc(n);
    if (!q) return NULL;
    hmemcpy2(q, p, old < n ? old : n);
    hv_heap_free(p);
    return q;
}

extern "C" void shim_tls_init(void) {
    if (!_tls_index) {
        DWORD t = TlsAlloc();
        _tls_index = (t == TLS_OUT_OF_INDEXES) ? 0 : t;
    }
}

static int g_errno = 0;
extern "C" int* __cdecl _errno(void) { return &g_errno; }

void* operator new(size_t n) { void* p = hv_heap_alloc(n); return p; }
void* operator new[](size_t n) { return hv_heap_alloc(n); }
void  operator delete(void* p) noexcept { hv_heap_free(p); }
void  operator delete[](void* p) noexcept { hv_heap_free(p); }
void  operator delete(void* p, size_t) noexcept { hv_heap_free(p); }
void  operator delete[](void* p, size_t) noexcept { hv_heap_free(p); }

extern "C" __declspec(noreturn) void hv_noreturn(void) { for (;;) Sleep(100000); }
extern "C" __declspec(noreturn) void hv_throw_stub(void* a, void* b) { (void)a; (void)b; for (;;) Sleep(100000); }
extern "C" __declspec(noreturn) void hv_throw4(void* a, void* b, void* c, void* d) { (void)a; (void)b; (void)c; (void)d; for (;;) Sleep(100000); }
extern "C" __declspec(noreturn) void hv_noreturn0(void) { for (;;) Sleep(100000); }
extern "C" int hv_int0(void) { return 0; }
extern "C" int hv_int1(int) { return 0; }
extern "C" void hv_noop1(void*) {}
extern "C" void hv_noop0(void) {}
extern "C" void hv_noop2(void*, void*) {}
extern "C" void* hv_ptr0(void) { return NULL; }
extern "C" void* hv_ptr4(void*, void*, void*, void*) { return NULL; }
extern "C" int g_cur_exc = 0;
extern "C" int g_cur_exc_ctx = 0;
extern "C" int g_term_complete = 0;

// exceptions/C++ helpers: stubs no-return no lugar das implementacoes do vcruntime (NODEFAULTLIB)
#pragma comment(linker, "/alternatename:_CxxThrowException=hv_throw_stub")
#pragma comment(linker, "/alternatename:__CxxFrameHandler4=hv_throw4")
#pragma comment(linker, "/alternatename:__std_terminate=hv_noreturn0")
#pragma comment(linker, "/alternatename:terminate=hv_noreturn0")
#pragma comment(linker, "/alternatename:?terminate@@YAXXZ=hv_noreturn0")
#pragma comment(linker, "/alternatename:__CxxFrameHandler3=hv_throw4")
#pragma comment(linker, "/alternatename:__std_exception_copy=hv_noop2")
#pragma comment(linker, "/alternatename:__std_exception_destroy=hv_noop1")
#pragma comment(linker, "/alternatename:_purecall=hv_int0")
#pragma comment(linker, "/alternatename:_invoke_watson=hv_throw4")
#pragma comment(linker, "/alternatename:_callnewh=hv_int0")
// std:: helpers de erro (inline headers) — nao devem executar (sem exceptions)
#pragma comment(linker, "/alternatename:?_Xlength_error@std@@YAXPEBD@Z=hv_noop1")
#pragma comment(linker, "/alternatename:?_Xout_of_range@std@@YAXPEBD@Z=hv_noop1")
#pragma comment(linker, "/alternatename:?_Xbad_function_call@std@@YAXXZ=hv_noreturn0")
#pragma comment(linker, "/alternatename:?_Xbad_alloc@std@@YAXXZ=hv_noreturn0")
// startup/teardown do CRT que objetos do libcmt referenciam — nunca rodam (entry = HvBoot)
#pragma comment(linker, "/alternatename:__vcrt_initialize=hv_int0")
#pragma comment(linker, "/alternatename:__vcrt_uninitialize=hv_int0")
#pragma comment(linker, "/alternatename:__vcrt_uninitialize_critical=hv_int0")
#pragma comment(linker, "/alternatename:__vcrt_thread_attach=hv_int0")
#pragma comment(linker, "/alternatename:__vcrt_thread_detach=hv_int0")
#pragma comment(linker, "/alternatename:_seh_filter_dll=hv_int0")
#pragma comment(linker, "/alternatename:_is_c_termination_complete=g_term_complete")
#pragma comment(linker, "/alternatename:_configure_narrow_argv=hv_int1")
#pragma comment(linker, "/alternatename:_initialize_narrow_environment=hv_int0")
#pragma comment(linker, "/alternatename:_initialize_onexit_table=hv_int1")
#pragma comment(linker, "/alternatename:_register_onexit_function=hv_int1")
#pragma comment(linker, "/alternatename:_execute_onexit_table=hv_int1")
#pragma comment(linker, "/alternatename:_crt_atexit=hv_int1")
#pragma comment(linker, "/alternatename:_cexit=hv_noop0")
#pragma comment(linker, "/alternatename:_crt_at_quick_exit=hv_int1")
#pragma comment(linker, "/alternatename:__acrt_initialize=hv_int0")
#pragma comment(linker, "/alternatename:__acrt_uninitialize=hv_int0")
#pragma comment(linker, "/alternatename:__acrt_uninitialize_critical=hv_int0")
#pragma comment(linker, "/alternatename:__acrt_thread_attach=hv_int0")
#pragma comment(linker, "/alternatename:__acrt_thread_detach=hv_int0")
#pragma comment(linker, "/alternatename:__acrt_iob_func=hv_ptr0")
#pragma comment(linker, "/alternatename:__current_exception=g_cur_exc")
#pragma comment(linker, "/alternatename:__current_exception_context=g_cur_exc_ctx")
// stdio de debug da Luau (dump paths); o print do produto e' l_print (pbuf)
#pragma comment(linker, "/alternatename:printf=hv_printf_stub")
#pragma comment(linker, "/alternatename:puts=hv_int1")
#pragma comment(linker, "/alternatename:fputs=hv_int1")
#pragma comment(linker, "/alternatename:fputc=hv_int1")
#pragma comment(linker, "/alternatename:fwrite=hv_ptr4")

extern "C" int hv_printf_stub(const char* fmt, ...) { (void)fmt; return 0; }
