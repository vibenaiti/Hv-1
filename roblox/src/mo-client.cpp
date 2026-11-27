// mo-client.cpp — payload in-process do HV-2 (v4): bootstrap proprio + regime via MinHook.
//
// ARQUITETURA (medida, 2026-11-14):
//  1. hv_load mapeia esta DLL a mao e instala um detour de 14 bytes em user32!PeekMessageW
//     (unico vetor que passou: thread remota morre com 0xC000071C, SetContextThread trunca RIP,
//     import de DLL nao assinada da 0xC0000005).
//  2. No PRIMEIRO disparo, este payload:
//       - devolve os bytes ORIGINAIS ao prologo (copia recebida do injetor na pagina de estado),
//       - instala um hook permanente via MinHook (MIT) no mesmo endereco,
//     e o disparo corrente termina normalmente pelo trampolim do injetor (salta para entry+stolen).
//  3. Do segundo disparo em diante quem chama o payload e o MinHook, com trampolim alocado DENTRO do
//     alvo — nada mais depende de emissao de codigo a mao (fonte dos bugs de alinhamento, REX e rbx).
//
// Sem CRT: nenhuma funcao de libc; formatacao a mao. MinHook so usa memcpy/memset (folha, sem init).
#include <windows.h>
#include "MinHook.h"

#define OFF_FDM_PTR        0x8f8e968
#define OFF_FDM_REALDM     0x1f8
#define OFF_DM_PLACEID     0x1a0
#define OFF_DM_WORKSPACE   0x168
#define OFF_DM_JOBID       0x108
#define OFF_INST_PARENT    0x60
#define OFF_INST_CLASSDESC 0x18
#define OFF_CLASSDESC_NAME 0x8
#define OFF_INST_CHILDREN  0x70

#define TICK_BUDGET_MS 1.5
#define QCAP 262144
#define HIST_N 256

static HMODULE g_self;
static LONG g_ticks;

// ---------------- leitura segura ----------------
static int s8(unsigned long long a, unsigned long long* o) {
    if (a < 0x10000) return 0;
    __try { *o = *(volatile unsigned long long*)a; return 1; } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}
static unsigned long long r8(unsigned long long a) { unsigned long long v = 0; s8(a, &v); return v; }
static int is_ptr(unsigned long long p) { return p > 0x10000 && p < 0x7FFFFFFFFFFFULL; }
static void cpy(void* d, const void* s, unsigned long long n) {
    unsigned char* dd = (unsigned char*)d; const unsigned char* ss = (const unsigned char*)s;
    for (unsigned long long i = 0; i < n; i++) dd[i] = ss[i];
}

static int read_chars(unsigned long long src, char* out, int cap, int n) {
    if (!is_ptr(src) || n <= 0 || n >= cap) return 0;
    __try {
        volatile char* p = (volatile char*)src;
        for (int i = 0; i < n; i++) {
            char c = p[i];
            if ((unsigned char)c < 0x20 || (unsigned char)c > 0x7E) return 0;
            out[i] = c;
        }
        out[n] = 0; return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) { out[0] = 0; return 0; }
}
static int msstr(unsigned long long base, char* out, int cap) {
    if (!is_ptr(base) || cap < 4) return 0;
    unsigned long long sz = 0;
    if (!s8(base + 0x10, &sz)) return 0;
    if (sz == 0) { out[0] = 0; return 1; }
    if (sz >= (unsigned long long)cap) sz = cap - 1;
    if (sz < 16 && read_chars(base, out, cap, (int)sz)) return 1;
    { unsigned long long b = r8(base); if (is_ptr(b) && read_chars(b, out, cap, (int)sz)) return 1; }
    if (read_chars(base, out, cap, (int)sz)) return 1;
    out[0] = 0; return 0;
}
// String com buffer inline cujo tamanho nao esta em +0x10 (JobId do DataModel, medido 2026-11-14:
// 36 chars ASCII + NUL direto no endereco apontado por dm+0x108, sem campo de tamanho MSVC).
// Le o prefixo imprimivel e exige tamanho minimo, para nao devolver lixo como se fosse id.
static int read_inline_ascii(unsigned long long src, char* out, int cap, int minlen) {
    if (!is_ptr(src) || cap < 8) return 0;
    __try {
        volatile char* p = (volatile char*)src;
        int i = 0;
        for (; i < cap - 1 && i < 63; i++) {
            char c = p[i];
            unsigned char u = (unsigned char)c;
            if (u < 0x20 || u > 0x7E) break;
            out[i] = c;
        }
        out[i] = 0;
        return i >= minlen;
    } __except (EXCEPTION_EXECUTE_HANDLER) { out[0] = 0; return 0; }
}
static int class_of(unsigned long long inst, char* out, int cap) {
    out[0] = 0;
    unsigned long long cd = r8(inst + OFF_INST_CLASSDESC);
    if (!is_ptr(cd)) return 0;
    unsigned long long cn = r8(cd + OFF_CLASSDESC_NAME);
    if (!is_ptr(cn)) return 0;
    return msstr(cn, out, cap);
}

// ---------------- estado do walk ----------------
static unsigned long long g_q[QCAP];
static LONG g_qh, g_qt;
static LONG g_visited, g_players, g_scripts, g_ws_children, g_classfail, g_skipped;
static LONG g_cycles, g_queue_max;
static unsigned long long g_hist_cd[HIST_N];
static LONG g_hist_cnt[HIST_N];
static LONG g_hist_used;
static unsigned long long g_dm;
static LONGLONG g_tick_us_total, g_tick_us_last;
static LARGE_INTEGER g_freq;
static char g_job[96];
static LONG g_hook_state;          // 0 = bootstrap pendente, 1 = MinHook ativo

// Desarme automatico. Medido 2026-11-14: com o jmp de 14 bytes instalado em user32!PeekMessageW,
// o cliente morreu com 0xC0000409 (fail-fast) ~113 s depois da injecao, 3 de 3 vezes
// (112672 / 116000 / 112828 ms), sem registro nosso e sem linha de excecao no log do jogo.
// A 2.9.0 removia o patch no fim e sobrevivia. Aqui o payload devolve o prologo original sozinho
// assim que a prova esta completa (fila vazia) e ja passaram DISARM_MS do boot.
#define DISARM_MS 4000
static unsigned char g_orig[24];
static unsigned char* g_entry_pm = 0;
static LONG g_orig_n = 0;
static int g_disarmed = 0;
static unsigned long long g_boot_ms = 0;
static void install_crash_capture(void);   // definida mais abaixo
static int put_bytes(void* dst, const void* src, unsigned long long n);  // idem

// ---------------- formatacao sem libc ----------------
static int fmt_u64(char* b, unsigned long long v) {
    char t[24]; int n = 0;
    if (!v) { b[0] = '0'; b[1] = 0; return 1; }
    while (v) { t[n++] = (char)('0' + (int)(v % 10)); v /= 10; }
    for (int i = 0; i < n; i++) b[i] = t[n - 1 - i];
    b[n] = 0; return n;
}
static int fmt_i64(char* b, long long v) {
    if (v < 0) { b[0] = '-'; return 1 + fmt_u64(b + 1, (unsigned long long)(-v)); }
    return fmt_u64(b, (unsigned long long)v);
}
static int fmt_hex(char* b, unsigned long long v) {
    const char* H = "0123456789ABCDEF";
    char t[20]; int n = 0;
    if (!v) { b[0] = '0'; b[1] = 0; return 1; }
    while (v) { t[n++] = H[v & 0xF]; v >>= 4; }
    for (int i = 0; i < n; i++) b[i] = t[n - 1 - i];
    b[n] = 0; return n;
}
static int fmt_ms(char* b, long long us) {
    int n = fmt_u64(b, (unsigned long long)(us / 1000));
    b[n++] = '.';
    b[n++] = (char)('0' + (int)((us % 1000) / 100));
    b[n] = 0; return n;
}
struct SB { char* p; int n; int cap; };
static void sb_s(SB* s, const char* t) { while (*t && s->n < s->cap - 1) s->p[s->n++] = *t++; s->p[s->n] = 0; }
static void sb_u(SB* s, unsigned long long v) { char t[24]; fmt_u64(t, v); sb_s(s, t); }
static void sb_i(SB* s, long long v) { char t[24]; fmt_i64(t, v); sb_s(s, t); }
static void sb_h(SB* s, unsigned long long v) { char t[24]; sb_s(s, "0x"); fmt_hex(t, v); sb_s(s, t); }
static void sb_kv(SB* s, const char* k, long long v) { sb_s(s, k); sb_s(s, "="); sb_i(s, v); sb_s(s, "\r\n"); }
static void sb_kvu(SB* s, const char* k, unsigned long long v) { sb_s(s, k); sb_s(s, "="); sb_u(s, v); sb_s(s, "\r\n"); }

// ---------------- walk ----------------
// comparacao exata sem libc (o payload e CRT-free)
static int eqz(const char* a, const char* b) {
    for (int i = 0;; i++) {
        if (a[i] != b[i]) return 0;
        if (!a[i]) return 1;
    }
}
static int is_exec_class(const char* cls) {
    return eqz(cls, "Script") || eqz(cls, "LocalScript") || eqz(cls, "ModuleScript");
}
static int budget_over(LONGLONG deadline) {
    LARGE_INTEGER n; QueryPerformanceCounter(&n);
    return n.QuadPart > deadline;
}
static void push(unsigned long long v) {
    if (g_qt >= QCAP) return;
    g_q[g_qt++] = v;
    if (g_qt - g_qh > g_queue_max) g_queue_max = g_qt - g_qh;
}
static void hist_add(unsigned long long cd) {
    for (LONG i = 0; i < g_hist_used; i++) if (g_hist_cd[i] == cd) { g_hist_cnt[i]++; return; }
    if (g_hist_used < HIST_N) { g_hist_cd[g_hist_used] = cd; g_hist_cnt[g_hist_used] = 1; g_hist_used++; }
}
static void read_dm(void) {
    unsigned char* host = (unsigned char*)GetModuleHandleA(NULL);
    if (!host) return;
    unsigned long long fake = r8((unsigned long long)(host + OFF_FDM_PTR));
    if (!fake) return;
    unsigned long long dm = r8(fake + OFF_FDM_REALDM);
    if (is_ptr(dm)) g_dm = dm;
}
static void read_ws_children(void) {
    g_ws_children = 0;
    if (!is_ptr(g_dm)) return;
    unsigned long long ws = r8(g_dm + OFF_DM_WORKSPACE);
    if (!is_ptr(ws)) return;
    unsigned long long arr = r8(ws + OFF_INST_CHILDREN);
    if (!is_ptr(arr)) return;
    unsigned long long s = r8(arr), e = r8(arr + 8);
    if (is_ptr(s) && is_ptr(e) && e > s) g_ws_children = (LONG)((e - s) >> 3);
}
static void start_scan(void) {
    g_qh = g_qt = 0; g_visited = g_players = g_scripts = g_classfail = 0;
    g_queue_max = 0; g_hist_used = 0; g_skipped = 0; g_cycles = 0;
    g_tick_us_total = 0; g_tick_us_last = 0;
    for (int i = 0; i < HIST_N; i++) g_hist_cnt[i] = 0;
    if (is_ptr(g_dm)) push(g_dm);
}
static void walk_step(void) {
    LARGE_INTEGER a, b;
    QueryPerformanceFrequency(&g_freq);
    QueryPerformanceCounter(&a);
    LONGLONG deadline = a.QuadPart + (LONGLONG)(TICK_BUDGET_MS * (double)g_freq.QuadPart / 1000.0);
    while (g_qh < g_qt) {
        if ((g_visited & 0x3F) == 0 && budget_over(deadline)) break;
        unsigned long long inst = g_q[g_qh++];
        if (!is_ptr(inst)) continue;
        g_visited++;
        char cls[48];
        if (!class_of(inst, cls, sizeof(cls))) { g_classfail++; continue; }
        if (cls[0] == 'P' && cls[1] == 'l' && cls[2] == 'a' && cls[3] == 'y' && cls[4] == 'e' && cls[5] == 'r' && !cls[6]) g_players++;
        if (is_exec_class(cls)) g_scripts++;
        hist_add(r8(inst + OFF_INST_CLASSDESC));
        unsigned long long arr = r8(inst + OFF_INST_CHILDREN);
        if (!is_ptr(arr)) continue;
        unsigned long long s = r8(arr), e = r8(arr + 8);
        if (!is_ptr(s) || !is_ptr(e) || e <= s) continue;
        unsigned long long n = (e - s) >> 3;
        if (n > 4000) continue;
        for (unsigned long long i = 0; i < n; i++) {
            unsigned long long c = r8(s + (i << 3));
            if (!is_ptr(c)) { g_skipped++; continue; }
            if (r8(c + OFF_INST_PARENT) != inst) { g_skipped++; continue; }
            if (is_ptr(r8(c + OFF_INST_CLASSDESC))) push(c); else g_skipped++;
        }
    }
    QueryPerformanceCounter(&b);
    g_tick_us_last = (b.QuadPart - a.QuadPart) * 1000000 / g_freq.QuadPart;
    g_tick_us_total += g_tick_us_last;
    g_cycles++;
}

// ---------------- prova ----------------
static void write_proof(void) {
    char hostpath[MAX_PATH]; hostpath[0] = 0;
    GetModuleFileNameA(NULL, hostpath, MAX_PATH);

    char top[600]; int tn = 0;
    LONG used[HIST_N]; LONG nu = g_hist_used;
    for (LONG i = 0; i < nu; i++) used[i] = i;
    for (LONG a = 0; a < nu; a++)
        for (LONG b = a + 1; b < nu; b++)
            if (g_hist_cnt[used[b]] > g_hist_cnt[used[a]]) { LONG t = used[a]; used[a] = used[b]; used[b] = t; }
    for (LONG i = 0; i < nu && i < 10; i++) {
        char nm[48]; nm[0] = 0;
        unsigned long long cn = r8(g_hist_cd[used[i]] + OFF_CLASSDESC_NAME);
        if (is_ptr(cn)) msstr(cn, nm, sizeof(nm));
        for (const char* p = nm[0] ? nm : "?"; *p && tn < (int)sizeof(top) - 32; p++) top[tn++] = *p;
        top[tn++] = '=';
        char num[24]; int L = fmt_u64(num, (unsigned long long)g_hist_cnt[used[i]]);
        for (int k = 0; k < L && tn < (int)sizeof(top) - 4; k++) top[tn++] = num[k];
        if (tn < (int)sizeof(top) - 2) top[tn++] = ' ';
    }
    top[tn] = 0;

    char pay[2400]; SB s = { pay, 0, (int)sizeof(pay) }; pay[0] = 0;
    sb_s(&s, "INJECT-OK\r\n");
    sb_kvu(&s, "pid", (unsigned long long)GetCurrentProcessId());
    sb_s(&s, "host="); sb_s(&s, hostpath); sb_s(&s, "\r\n");
    sb_s(&s, "host_base="); sb_h(&s, (unsigned long long)(ULONG_PTR)GetModuleHandleA(NULL)); sb_s(&s, "\r\n");
    sb_s(&s, "inproc_dll="); sb_h(&s, (unsigned long long)(ULONG_PTR)g_self); sb_s(&s, "\r\n");
    sb_s(&s, "hook_engine=");
    sb_s(&s, g_hook_state == 3 ? "abs-jmp-desarmado" :
             (g_hook_state == 2 ? "abs-jmp" : (g_hook_state ? "minhook" : "bootstrap-pendente")));
    sb_s(&s, "\r\n");
    sb_kv(&s, "ticks", (long long)g_ticks);
    sb_s(&s, "thread="); sb_u(&s, (unsigned long long)GetCurrentThreadId()); sb_s(&s, "\r\n");
    sb_kv(&s, "place_id", (long long)r8(g_dm + OFF_DM_PLACEID));
    sb_s(&s, "job_id=");
    { unsigned long long jp = r8(g_dm + OFF_DM_JOBID);
      if (is_ptr(jp) && read_inline_ascii(jp, g_job, sizeof(g_job), 8)) sb_s(&s, g_job);
      else if (is_ptr(jp) && msstr(jp, g_job, sizeof(g_job))) sb_s(&s, g_job);
      else sb_s(&s, "?"); }
    sb_s(&s, "\r\n");
    sb_s(&s, "dm="); sb_h(&s, g_dm); sb_s(&s, "\r\n");
    sb_kv(&s, "visited", g_visited);
    sb_kv(&s, "queue_pending", g_qt - g_qh);
    sb_kv(&s, "queue_max", g_queue_max);
    sb_kv(&s, "cycles", g_cycles);
    sb_s(&s, "tick_last_ms="); { char t[24]; fmt_ms(t, g_tick_us_last); sb_s(&s, t); }
    sb_s(&s, "\r\ntick_total_ms="); { char t[24]; fmt_ms(t, g_tick_us_total); sb_s(&s, t); }
    sb_s(&s, "\r\n");
    sb_kv(&s, "players", g_players);
    sb_kv(&s, "scripts", g_scripts);
    sb_kv(&s, "classname_fail", g_classfail);
    sb_kv(&s, "skipped", g_skipped);
    sb_kv(&s, "workspace_children", g_ws_children);
    sb_s(&s, "top="); sb_s(&s, top); sb_s(&s, "\r\n");

    HANDLE f = CreateFileA("C:\\hv\\inject-proof.log", GENERIC_WRITE, FILE_SHARE_READ, NULL,
                           CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f != INVALID_HANDLE_VALUE) { DWORD w = 0; WriteFile(f, pay, (DWORD)s.n, &w, NULL); CloseHandle(f); }
}

// ---------------- trabalho por disparo ----------------
static void tick_work(void) {
    g_ticks++;
    if (g_ticks == 1) { install_crash_capture(); read_dm(); read_ws_children(); start_scan(); }
    if (g_qh < g_qt) {
        walk_step();
        if ((g_cycles & 7) == 0 || g_qh >= g_qt) { read_ws_children(); write_proof(); }
    } else if ((g_ticks % 120) == 0) {
        read_dm(); read_ws_children(); write_proof();
    }
    // prova completa + tempo de carencia -> devolve o prologo original e para de aparecer
    if (!g_disarmed && g_hook_state == 2 && g_orig_n >= 5 && g_entry_pm &&
        g_qh >= g_qt && GetTickCount64() - g_boot_ms >= DISARM_MS) {
        if (put_bytes(g_entry_pm, g_orig, (unsigned long long)g_orig_n)) {
            g_disarmed = 1;
            g_hook_state = 3;              // 3 = abs-jmp desarmado (entry original de volta)
            write_proof();
        }
    }
}

// ---------------- captura de crash DENTRO do processo ----------------
// Filosofia: nao depender de log do cliente. No exception nao-tratada escrevemos NOSSO registro
// (codigo, endereco, modulo+offset, registradores) e tentamos um minidump, antes do processo morrer.
static int g_crash_installed;

typedef BOOL(WINAPI* pMiniDumpWriteDump)(HANDLE, DWORD, HANDLE, int, PVOID, PVOID, PVOID);

static void crash_record(EXCEPTION_POINTERS* ep) {
    if (!ep || !ep->ExceptionRecord || !ep->ContextRecord) return;
    CreateDirectoryA("C:\\hv\\crash", NULL);
    char path[160];
    char num[24]; fmt_u64(num, (unsigned long long)GetCurrentProcessId());
    int pn = 0;
    {   const char* pre = "C:\\hv\\crash\\exc-";
        while (*pre) path[pn++] = *pre++;
        for (const char* q = num; *q; q++) path[pn++] = *q;
        path[pn++] = '-';
        char t[24]; int L = fmt_u64(t, (unsigned long long)GetTickCount());
        for (int i = 0; i < L; i++) path[pn++] = t[i];
        path[pn] = 0;
    }
    EXCEPTION_RECORD* er = ep->ExceptionRecord;
    CONTEXT* c = ep->ContextRecord;

    // modulo do fault: resolve pelo endereco
    char mod[300]; mod[0] = 0;
    unsigned long long base = 0, off = 0;
    HMODULE hm = 0;
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           (LPCSTR)(ULONG_PTR)er->ExceptionAddress, &hm) && hm) {
        base = (unsigned long long)(ULONG_PTR)hm;
        off = (unsigned long long)(ULONG_PTR)er->ExceptionAddress - base;
        GetModuleFileNameA(hm, mod, sizeof(mod));
    }

    // minidump ANTES do JSON: o resultado do MiniDumpWriteDump entra no registro. Sem isso a
    // falha do dump era silenciosa (medido 2026-11-14: arquivo .dmp de 0 byte, retorno ignorado).
    int dump_ok = 0; unsigned long dump_err = 0;
    {
        HMODULE dbg = LoadLibraryA("dbghelp.dll");
        if (!dbg) dump_err = GetLastError();
        else {
            pMiniDumpWriteDump mdp = (pMiniDumpWriteDump)GetProcAddress(dbg, "MiniDumpWriteDump");
            if (!mdp) dump_err = GetLastError();
            else {
                char dpath[160]; int dn = 0;
                const char* pre = "C:\\hv\\crash\\exc-"; while (*pre) dpath[dn++] = *pre++;
                for (const char* q = num; *q; q++) dpath[dn++] = *q;
                const char* ext = ".dmp"; for (int k = 0; ext[k]; k++) dpath[dn++] = ext[k];
                dpath[dn] = 0;
                HANDLE df = CreateFileA(dpath, GENERIC_READ | GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
                if (df == INVALID_HANDLE_VALUE) dump_err = GetLastError();
                else {
                    if (mdp(GetCurrentProcess(), GetCurrentProcessId(), df, 0 /*MiniDumpNormal*/, ep, NULL, NULL)) dump_ok = 1;
                    else dump_err = GetLastError();
                    CloseHandle(df);
                }
            }
        }
    }
    char pay[1600]; SB s = { pay, 0, (int)sizeof(pay) }; pay[0] = 0;
    sb_s(&s, "{\"event\":\"crash\",\"pid\":"); sb_u(&s, (unsigned long long)GetCurrentProcessId());
    sb_s(&s, ",\"tid\":"); sb_u(&s, (unsigned long long)GetCurrentThreadId());
    sb_s(&s, ",\"ticks\":"); sb_i(&s, (long long)g_ticks);
    sb_s(&s, ",\"code\":\""); sb_h(&s, (unsigned long long)er->ExceptionCode); sb_s(&s, "\"");
    sb_s(&s, ",\"code_dec\":"); sb_u(&s, (unsigned long long)er->ExceptionCode);
    sb_s(&s, ",\"address\":\""); sb_h(&s, (unsigned long long)(ULONG_PTR)er->ExceptionAddress); sb_s(&s, "\"");
    // JSON valido: backslash e aspas tem de ser escapados. Sem isso o registro de crash
    // saia com C:\hv\victim.exe cru e nenhum parser aceitava (medido 2026-11-14:
    // "Invalid \escape" no json.loads).
    sb_s(&s, ",\"module\":\"");
    for (const char* q = mod; *q; q++) {
        char one[2]; one[0] = *q; one[1] = 0;
        if (*q == '\\' || *q == '"') sb_s(&s, "\\");
        sb_s(&s, one);
    }
    sb_s(&s, "\"");
    sb_s(&s, ",\"module_base\":\""); sb_h(&s, base); sb_s(&s, "\"");
    sb_s(&s, ",\"module_offset\":\""); sb_h(&s, off); sb_s(&s, "\"");
    sb_s(&s, ",\"rip\":\""); sb_h(&s, (unsigned long long)c->Rip); sb_s(&s, "\"");
    sb_s(&s, ",\"rsp\":\""); sb_h(&s, (unsigned long long)c->Rsp); sb_s(&s, "\"");
    sb_s(&s, ",\"rax\":\""); sb_h(&s, (unsigned long long)c->Rax); sb_s(&s, "\"");
    sb_s(&s, ",\"rcx\":\""); sb_h(&s, (unsigned long long)c->Rcx); sb_s(&s, "\"");
    sb_s(&s, ",\"rdx\":\""); sb_h(&s, (unsigned long long)c->Rdx); sb_s(&s, "\"");
    sb_s(&s, ",\"r8\":\""); sb_h(&s, (unsigned long long)c->R8); sb_s(&s, "\"");
    sb_s(&s, ",\"place_id\":"); sb_i(&s, is_ptr(g_dm) ? (long long)r8(g_dm + OFF_DM_PLACEID) : 0);
    sb_s(&s, ",\"readable\":");
    {   const char* str = (const char*)er->ExceptionAddress; int ok = 0;
        __try { volatile char v = str[0]; (void)v; ok = 1; } __except (EXCEPTION_EXECUTE_HANDLER) { ok = 0; }
        sb_s(&s, ok ? "true" : "false"); }
    sb_s(&s, ",\"dump_ok\":"); sb_i(&s, dump_ok);
    sb_s(&s, ",\"dump_err\":"); sb_u(&s, dump_err);
    sb_s(&s, "}\r\n");

    HANDLE f = CreateFileA(path, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f != INVALID_HANDLE_VALUE) { DWORD w = 0; WriteFile(f, pay, (DWORD)s.n, &w, NULL); CloseHandle(f); }

}

static LONG WINAPI g_uef(EXCEPTION_POINTERS* ep) {
    crash_record(ep);
    return EXCEPTION_EXECUTE_HANDLER;   // deixa o processo morrer com o codigo original
}

static void install_crash_capture(void) {
    if (g_crash_installed) return;
    g_crash_installed = 1;
    SetUnhandledExceptionFilter(g_uef);
}

// ---------------- traco de boot (sobrevive a morte do processo) ----------------
// O alvo morre com 0xC0000005 dentro de HvBoot; a memoria dele morre junto, entao o unico
// instrumento honesto e um arquivo com flush por etapa. Custo irrelevante (so no 1o disparo).
static int g_trace_init;
static void trace_open(void) {
    if (g_trace_init) return;         // nao trunca: a 1a chamada e a que interessa
    g_trace_init = 1;
    HANDLE f = CreateFileA("C:\\hv\\boot-trace.txt", GENERIC_WRITE, FILE_SHARE_READ, NULL,
                           CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
}
static void trace(const char* tag, unsigned long long v) {
    HANDLE f = CreateFileA("C:\\hv\\boot-trace.txt", FILE_APPEND_DATA,
                           FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) return;
    char buf[192];
    int n = 0;
    while (*tag && n < 150) buf[n++] = *tag++;
    buf[n++] = '=';
    char t[24]; int L = fmt_hex(t, v);
    for (int i = 0; i < L && n < 180; i++) buf[n++] = t[i];
    buf[n++] = '\r'; buf[n++] = '\n';
    DWORD w = 0; WriteFile(f, buf, (DWORD)n, &w, NULL); CloseHandle(f);
}
typedef BOOL(WINAPI* pPeekMessageW)(LPMSG, HWND, UINT, UINT, UINT);

static pPeekMessageW g_origPm = 0;
static pPeekMessageW g_tramp = 0;      // trampolim do injetor (prologo roubado + jmp de volta)
static int g_regime = 0;               // 1 = MinHook, 2 = jmp absoluto de 14 bytes

static BOOL WINAPI HvPmDetour(LPMSG msg, HWND hwnd, UINT mn, UINT mx, UINT rm) {
    tick_work();
    return g_origPm(msg, hwnd, mn, mx, rm);
}

// Regime absoluto: o injetor aponta o entry para ESTA funcao com `FF 25 <imm64>` (14 bytes, sem
// limite de distancia). A ABI e a mesma da funcao original (rcx,rdx,r8,r9) e o `ret` volta para o
// chamador original. O "original" e o trampolim do injetor: bytes roubados + jmp de volta para
// entry+stolen. Nenhuma instrucao emitida a mao aqui - quem emite o prologo e o compilador.
extern "C" __declspec(dllexport) BOOL WINAPI HvPmHook(LPMSG msg, HWND hwnd, UINT mn, UINT mx, UINT rm) {
    tick_work();
    if (!g_tramp) return FALSE;
    return g_tramp(msg, hwnd, mn, mx, rm);
}

// st = pagina de estado do injetor: [0]=contador, [8]=flag, [16]=bytes originais, [24]=qtd
// pagina de estado do injetor:
//   [0]=contador  [8]=flag  [16..48]=prologo original  [40]=qtd  [48]=base
//   [56]=rc do MinHook  [64]=1 -> injetor deixou a pagina de codigo GRAVAVEL (RWX)
static unsigned long long g_entry_writable;

// escreve no prologo de uma funcao de user32. Com anti-tamper, VirtualProtect DENTRO do processo
// e negado (medido: boot:vprotect=0 no cliente) -> quando o injetor ja deixou a pagina gravavel,
// escreve direto e valida por leitura, sem confiar no status de API nenhuma.
static int put_bytes(void* dst, const void* src, unsigned long long n) {
    __try { cpy(dst, src, n); return 1; } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}

// sonda de alocacao: no cliente o MH_CreateHook devolveu MH_ERROR_MEMORY_ALLOC (9). O MinHook
// aloca o trampolim com VirtualAlloc RWX perto do alvo e varre a vizinhanca com VirtualQuery.
// Se qualquer uma das duas for negada DENTRO do processo, a causa e essa - medida, nao suposta.
static void probe_alloc(unsigned long long near_addr) {
    SetLastError(0);
    void* a = VirtualAlloc(0, 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    trace("alloc:any_rwx", (unsigned long long)(ULONG_PTR)a);
    trace("alloc:any_err", (unsigned long long)GetLastError());

    MEMORY_BASIC_INFORMATION mbi;
    unsigned long long probe = (near_addr & ~0xFFFFFULL) - 0x1000000ULL;
    SIZE_T q = VirtualQuery((void*)(ULONG_PTR)probe, &mbi, sizeof(mbi));
    trace("vq:ret", (unsigned long long)q);
    trace("vq:state", q ? (unsigned long long)mbi.State : 0xFFFFULL);
    trace("vq:protect", q ? (unsigned long long)mbi.Protect : 0xFFFFULL);

    SetLastError(0);
    void* b = VirtualAlloc((void*)(ULONG_PTR)probe, 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    trace("alloc:near_rwx", (unsigned long long)(ULONG_PTR)b);
    trace("alloc:near_err", (unsigned long long)GetLastError());

    SetLastError(0);
    void* c = VirtualAlloc((void*)(ULONG_PTR)probe, 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    trace("alloc:near_rw", (unsigned long long)(ULONG_PTR)c);
    trace("alloc:near_rw_err", (unsigned long long)GetLastError());
}

extern "C" __declspec(dllexport) long __cdecl HvBoot(unsigned long long st) {
    trace_open();
    trace("boot:enter", st);
    g_self = (HMODULE)(ULONG_PTR)r8(st + 48);      // base da imagem, gravada pelo injetor
    trace("boot:g_self", (unsigned long long)(ULONG_PTR)g_self);
    install_crash_capture();
    trace("boot:uef_ok", 0);
    // idempotente: a 2a chamada (tail call do detour) sai SEM tocar em st+56, senao apagava o
    // codigo de retorno do MinHook gravado no fim da 1a (sintoma: minhook_rc=5 lido como falha).
    if (g_hook_state) { trace("boot:ja_armado", (unsigned long long)g_hook_state); return 1; }
    *(unsigned long long*)(ULONG_PTR)(st + 56) = 5;   // trace: entrou

    HMODULE u32 = GetModuleHandleA("user32.dll");
    trace("boot:user32", (unsigned long long)(ULONG_PTR)u32);
    if (!u32) { *(unsigned long long*)(ULONG_PTR)(st + 56) = 11; return -1; }
    *(unsigned long long*)(ULONG_PTR)(st + 56) = 6;
    unsigned char* entry = (unsigned char*)(ULONG_PTR)GetProcAddress(u32, "PeekMessageW");
    trace("boot:entry", (unsigned long long)(ULONG_PTR)entry);
    if (!entry) { *(unsigned long long*)(ULONG_PTR)(st + 56) = 12; return -2; }
    *(unsigned long long*)(ULONG_PTR)(st + 56) = 7;

    // 1) devolve o prologo ORIGINAL (o injetor deixou os bytes na pagina de estado)
    unsigned long long nbytes = r8(st + 40);
    g_entry_writable = r8(st + 64);
    trace("boot:nbytes", nbytes);
    trace("boot:page_writable", g_entry_writable);
    if (nbytes < 5 || nbytes > 24) { *(unsigned long long*)(ULONG_PTR)(st + 56) = 13; return -3; }
    *(unsigned long long*)(ULONG_PTR)(st + 56) = 8;
    if (g_entry_writable) {
        // injetor ja deixou a pagina gravavel: nao chama VirtualProtect (negado no alvo)
        trace("boot:vprotect", 2);
    } else {
        DWORD oldp = 0;
        BOOL vp = VirtualProtect(entry, 32, PAGE_EXECUTE_READWRITE, &oldp);
        trace("boot:vprotect", vp ? 1 : 0);
        if (!vp) { *(unsigned long long*)(ULONG_PTR)(st + 56) = 14; return -4; }
    }
    *(unsigned long long*)(ULONG_PTR)(st + 56) = 9;
    if (!put_bytes(entry, (const void*)(ULONG_PTR)(st + 16), nbytes)) {
        trace("boot:escrita_negada", nbytes);
        *(unsigned long long*)(ULONG_PTR)(st + 56) = 15;
        return -5;
    }
    trace("boot:prologo_restaurado", nbytes);

    // ---- REGIME ABSOLUTO (stage >= 3) ----
    // MinHook nao serve neste alvo: ele aloca o trampolim com VirtualAlloc RWX DENTRO do processo
    // (medido: alloc RWX devolve 0, RW devolve ok) e usa `E9 rel32`, que exige trampolim a +/-2GB
    // do alvo. Nosso injetor ja tem as duas coisas resolvidas: pagina RWX alocada de fora e jmp
    // absoluto de 14 bytes. Aqui so trocamos o destino do jmp para o nosso export.
    unsigned long long stage = r8(st + 80);
    if (stage >= 3) {
        unsigned long long tv = r8(st + 72);
        trace("boot:tramp_raw", tv);
        g_tramp = (pPeekMessageW)(ULONG_PTR)tv;
        trace("boot:tramp", (unsigned long long)(ULONG_PTR)g_tramp);
        if (!is_ptr(tv)) { *(unsigned long long*)(ULONG_PTR)(st + 56) = 16; return -6; }
        unsigned char ap[14] = { 0xFF, 0x25, 0, 0, 0, 0 };
        unsigned long long fn = (unsigned long long)(ULONG_PTR)&HvPmHook;
        for (int i = 0; i < 8; i++) ap[6 + i] = (unsigned char)((fn >> (8 * i)) & 0xFF);
        if (!put_bytes(entry, ap, 14)) {
            trace("boot:abs_patch_negado", fn);
            *(unsigned long long*)(ULONG_PTR)(st + 56) = 17;
            return -7;
        }
        trace("boot:abs_patch", fn);
        g_regime = 2;
        g_hook_state = 2;
        // guarda o que precisa para se desarmar depois
        g_entry_pm = entry;
        g_orig_n = (LONG)nbytes;
        for (long i = 0; i < (long)nbytes && i < (long)sizeof(g_orig); i++)
            g_orig[i] = *(const unsigned char*)(ULONG_PTR)(st + 16 + i);
        g_boot_ms = GetTickCount64();
        *(unsigned long long*)(ULONG_PTR)(st + 56) = 999;
        write_proof();
        return 1;
    }

    // 2) instala o hook permanente
    long rc = 0;
    MH_STATUS st1 = MH_Initialize();
    trace("boot:mh_init", (unsigned long long)st1);
    if (st1 != MH_OK) { rc = -100 - (long)st1; }
    else {
        MH_STATUS st2 = MH_CreateHook(entry, (LPVOID)&HvPmDetour, (LPVOID*)&g_origPm);
        trace("boot:mh_create", (unsigned long long)st2);
        if (st2 != MH_OK) { probe_alloc((unsigned long long)(ULONG_PTR)entry); rc = -200 - (long)st2; }
        else {
            MH_STATUS st3 = MH_EnableHook(entry);
            trace("boot:mh_enable", (unsigned long long)st3);
            if (st3 != MH_OK) { rc = -300 - (long)st3; }
        }
    }
    // grava o codigo real de retorno na pagina de estado (diagnostico medivel, nao adjetivo)
    {   unsigned long long out = (unsigned long long)(rc ? -rc : 999);
        // usa o proprio injetor para ler: st+40 recebe 999 (ok) ou o codigo positivo
        unsigned long long* p = (unsigned long long*)(ULONG_PTR)(st + 56);
        DWORD op = 0;
        if (VirtualProtect(p, 8, PAGE_READWRITE, &op)) { *p = out; VirtualProtect(p, 8, op, &op); }
    }
    if (rc) return rc;
    g_hook_state = 1;
    return 1;
}

extern "C" __declspec(dllexport) long __cdecl HvTicks(void) { return g_ticks; }
extern "C" __declspec(dllexport) long __cdecl HvTickedNow(void) { return g_hook_state; }