// injector_apc.cpp — v1.23: Bridge de Memoria e Orquestracao de Contexto.
//
// Modos (--mode):
//   apc    (default) APC broadcast + ghost poke (fluxo v1.21 preservado) + Event de sincronizacao
//   msg    Win32k synchronous dispatch: NtUserMessageCall (syscall direto) com Msg=0x04D3,
//          WParam=stub remoto, LParam=buffer remoto, Event de sincronizacao + readback de RIP
//   scan   READ-ONLY: PEB_LDR walk + resolucao de exports (Present/vkQueueSubmit) + score de threads
//   selftest-exports  READ-ONLY local: prova o resolver contra GetProcAddress (mesma DLL, mesmo PC)
//
// Toda syscall do caminho de injecao sai de STUB LOCAL (mov r10,rcx; mov eax,ssn; syscall; ret),
// sem passar pela ntdll do usuario. Ver injector_apc_v123.h.
//
// Logs grep-aveis por prefixo: APC_ / POKE / SMEM / V123.

#include <windows.h>
#include <tlhelp32.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "injector_apc_poke_v119.h"
#include "injector_apc_smem_v120.h"
#include "injector_apc_v123.h"

// ------------------------------------------------------------------ processo / threads
static DWORD find_pid(const char* exe) {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return 0;
    PROCESSENTRY32 pe; pe.dwSize = sizeof(pe);
    DWORD pid = 0;
    if (Process32First(snap, &pe)) {
        do { if (!_stricmp(pe.szExeFile, exe)) { pid = pe.th32ProcessID; break; } } while (Process32Next(snap, &pe));
    }
    CloseHandle(snap);
    return pid;
}

static int module_present(DWORD pid, const char* dll) {
    HANDLE ms = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
    if (ms == INVALID_HANDLE_VALUE) return 0;
    MODULEENTRY32 me; me.dwSize = sizeof(me);
    int found = 0;
    if (Module32First(ms, &me)) {
        do { if (!_stricmp(me.szModule, dll)) { found = 1; break; } } while (Module32Next(ms, &me));
    }
    CloseHandle(ms);
    return found;
}

static DWORD main_tid(DWORD pid, unsigned long long* start_out) {
    HANDLE ts = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (ts == INVALID_HANDLE_VALUE) return 0;
    THREADENTRY32 te; te.dwSize = sizeof(te);
    DWORD best = 0; int nthreads = 0;
    if (Thread32First(ts, &te)) {
        do {
            if (te.th32OwnerProcessID != pid) continue;
            nthreads++;
            if (best == 0 || te.th32ThreadID < best) best = te.th32ThreadID;
        } while (Thread32Next(ts, &te));
    }
    CloseHandle(ts);
    printf("APC threads do alvo visiveis=%d (se 0, a lista esta oculta pelo protetor)\n", nthreads);
    if (start_out) *start_out = 0;
    return best;
}

static int all_tids(DWORD pid, DWORD* out, int max) {
    HANDLE ts = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (ts == INVALID_HANDLE_VALUE) return 0;
    THREADENTRY32 te; te.dwSize = sizeof(te);
    int n = 0;
    if (Thread32First(ts, &te)) {
        do {
            if (te.th32OwnerProcessID != pid) continue;
            if (n < max) out[n++] = te.th32ThreadID;
        } while (Thread32Next(ts, &te));
    }
    CloseHandle(ts);
    return n;
}

// ------------------------------------------------------------------ SSN de uma export de syscall
// MEDIDO (v1.23): NtUserMessageCall NAO e' export da ntdll — mora na win32u.dll (ssn 0x1007).
// O resolver procura ntdll, depois win32u, e devolve de qual modulo veio.
static unsigned long ssn_of(const char* name, int* ok, const char** from) {
    const char* mods[] = { "ntdll.dll", "win32u.dll" };
    unsigned long ssn = 0;
    for (int i = 0; i < 2; i++) {
        HMODULE hm = GetModuleHandleA(mods[i]);
        if (!hm) hm = LoadLibraryA(mods[i]);
        PVOID fn = hm ? (PVOID)GetProcAddress(hm, name) : NULL;
        if (fn && resolve_ssn(fn, &ssn)) {
            if (ok) *ok = 1;
            if (from) *from = mods[i];
            return ssn;
        }
    }
    if (ok) *ok = 0;
    if (from) *from = "?";
    return 0;
}

// ------------------------------------------------------------------ selftest do resolver (read-only)
static int selftest_exports(void) {
    HANDLE hp = GetCurrentProcess();
    LoadLibraryA("d3d11.dll");
    LoadLibraryA("vulkan-1.dll");
    static V123Mod mods[192];
    int n = v123_peb_modules(hp, mods, 192);
    printf("V123 SELFTEST modules=%d\n", n);
    if (n <= 0) { printf("V123 SELFTEST RESULT ok=0 (PEB walk vazio)\n"); return 1; }

    struct { const char* mod; const char* fn; } tab[] = {
        { "kernel32.dll", "LoadLibraryA" }, { "ntdll.dll", "NtSetEvent" },
        { "d3d11.dll", "Present" }, { "d3d12.dll", "D3D12CreateDevice" },
        { "vulkan-1.dll", "vkQueueSubmit" }, { "vulkan-1.dll", "vkQueuePresentKHR" },
    };
    int cited = 0, resolved = 0, cross = 0, eq = 0;
    for (int i = 0; i < 6; i++) {
        unsigned long long base = v123_module(mods, n, tab[i].mod);
        char fwd[128];
        unsigned long long va = base ? v123_export(hp, base, tab[i].fn, fwd, sizeof(fwd)) : 0;
        HMODULE hm = GetModuleHandleA(tab[i].mod);
        FARPROC gp = hm ? GetProcAddress(hm, tab[i].fn) : NULL;
        cited++;
        if (va) resolved++;
        if (va && gp) {
            cross++;
            unsigned long long rva_a = va - base;
            unsigned long long rva_b = (unsigned long long)(uintptr_t)gp - (unsigned long long)(uintptr_t)hm;
            if (rva_a == rva_b) eq++;
            printf("V123 SELFTEST %s!%s peb=0x%llX getproc=0x%llX rva_peb=0x%llX rva_gp=0x%llX eq=%d\n",
                   tab[i].mod, tab[i].fn, va, (unsigned long long)(uintptr_t)gp, rva_a, rva_b,
                   (rva_a == rva_b) ? 1 : 0);
        } else {
            printf("V123 SELFTEST %s!%s peb=0x%llX getproc=0x%llX (sem par para cruzar)\n",
                   tab[i].mod, tab[i].fn, va, (unsigned long long)(uintptr_t)gp);
        }
    }
    printf("V123 SELFTEST cited=%d resolved=%d cross=%d eq=%d\n", cited, resolved, cross, eq);
    int ok = (cross == eq) && cross >= 3 && resolved >= 3;
    printf("V123 SELFTEST RESULT ok=%d\n", ok);
    return ok ? 0 : 1;
}

// ------------------------------------------------------------------ scan (read-only no alvo)
static int scan_target(DWORD pid) {
    HANDLE hp = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, pid);
    if (!hp) { printf("V123 SCAN_FAIL: OpenProcess err=%lu\n", GetLastError()); return 3; }
    printf("V123 SCAN pid=%lu\n", pid);
    static V123Mod mods[256];
    int n = v123_peb_modules(hp, mods, 256);
    printf("V123 PEB modules=%d\n", n);
    for (int i = 0; i < n && i < 200; i++)
        printf("V123 MODULE %s base=0x%llX size=0x%llX\n", mods[i].name, mods[i].base, mods[i].size);
    V123Sigs sigs;
    v123_resolve_sigs(hp, mods, n, &sigs);

    // cross-check do resolver contra GetProcAddress no NOSSO processo (mesma imagem em disco)
    {
        const char* nm[] = { "kernel32.dll", "ntdll.dll" };
        const char* fx[] = { "LoadLibraryA", "NtSetEvent" };
        for (int i = 0; i < 2; i++) {
            unsigned long long tb = v123_module(mods, n, nm[i]);
            char fwd[128];
            unsigned long long tv = tb ? v123_export(hp, tb, fx[i], fwd, sizeof(fwd)) : 0;
            HMODULE hm = GetModuleHandleA(nm[i]);
            FARPROC gp = hm ? GetProcAddress(hm, fx[i]) : NULL;
            if (tv && gp) {
                unsigned long long ra = tv - tb;
                unsigned long long rb = (unsigned long long)(uintptr_t)gp - (unsigned long long)(uintptr_t)hm;
                printf("V123 EXPORT-CROSSCHECK %s!%s target_rva=0x%llX own_rva=0x%llX eq=%d\n",
                       nm[i], fx[i], ra, rb, (ra == rb) ? 1 : 0);
            }
        }
    }

    static DWORD tids[256];
    int nt = all_tids(pid, tids, 256);
    int best_score = -1, sem_leitura = 0; DWORD best_tid = 0; unsigned long long best_rip = 0;
    char best_sigs[160] = "";
    for (int i = 0; i < nt; i++) {
        unsigned long long rip = 0; char sg[160] = "";
        int sc = v123_score_exact(hp, tids[i], &sigs, &rip, sg, sizeof(sg));
        if (sc < 0) continue;
        if (strstr(sg, "sem-leitura-de-pilha")) sem_leitura++;
        if (sc > best_score) { best_score = sc; best_tid = tids[i]; best_rip = rip; strncpy_s(best_sigs, sg, _TRUNCATE); }
    }
    printf("V123 SCAN threads=%d sem_leitura_de_pilha=%d\n", nt, sem_leitura);
    printf("V123 SCAN BEST tid=%lu rip=0x%llX score=%d sigs=[%s]\n", best_tid, best_rip, best_score, best_sigs);
    printf("V123 SCAN alive_after=%d\n", v123_alive(pid, NULL));
    CloseHandle(hp);
    return (n > 0) ? 0 : 1;
}

int main(int argc, char** argv) {
    const char* exe = "RobloxPlayerBeta.exe";
    const char* dll = "C:\\hv\\hv1_native.dll";
    const char* mode = "apc";
    DWORD pid = 0;
    unsigned long fnid = 1;
    int stage = 1;
    int arm_b = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--pid") && i + 1 < argc) pid = (DWORD)atoi(argv[++i]);
        else if (!strcmp(argv[i], "--dll") && i + 1 < argc) dll = argv[++i];
        else if (!strcmp(argv[i], "--exe") && i + 1 < argc) exe = argv[++i];
        else if (!strcmp(argv[i], "--mode") && i + 1 < argc) mode = argv[++i];
        else if (!strcmp(argv[i], "--fnid") && i + 1 < argc) fnid = (unsigned long)atoi(argv[++i]);
        else if (!strcmp(argv[i], "--stage") && i + 1 < argc) stage = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--arm-b")) arm_b = 1;
        else if (!strcmp(argv[i], "--selftest-exports")) mode = "selftest-exports";
    }
    if (!strcmp(mode, "selftest-exports")) return selftest_exports();

    if (!pid) pid = find_pid(exe);
    if (!pid) { printf("APC_FAIL: processo %s nao encontrado\n", exe); return 2; }
    printf("V123 ENV pid=%lu dll=%s mode=%s\n", pid, dll, mode);

    if (!strcmp(mode, "scan")) return scan_target(pid);

    if (module_present(pid, "hv1_native.dll")) {
        printf("APC_OK: hv1_native.dll JA esta no alvo (nada a fazer)\n");
        return 0;
    }

    HANDLE hp = OpenProcess(PROCESS_ALL_ACCESS, FALSE, pid);
    if (!hp) { printf("APC_FAIL: OpenProcess(PROCESS_ALL_ACCESS) err=%lu\n", GetLastError()); return 3; }

    // ---------------------------------------------------------------- B: PEB_LDR + exports no alvo
    static V123Mod mods[256];
    int nmods = v123_peb_modules(hp, mods, 256);
    printf("V123 PEB modules=%d\n", nmods);
    V123Sigs sigs;
    v123_resolve_sigs(hp, mods, nmods, &sigs);

    unsigned long long k32 = v123_module(mods, nmods, "kernel32.dll");
    char fwd[128];
    unsigned long long loadlib = k32 ? v123_export(hp, k32, "LoadLibraryA", fwd, sizeof(fwd)) : 0;
    printf("V123 LOADLIB kernel32!LoadLibraryA = 0x%llX\n", loadlib);
    if (!loadlib) { printf("APC_FAIL: LoadLibraryA do alvo nao resolvido\n"); CloseHandle(hp); return 4; }

    // ---------------------------------------------------------------- A: path remoto + Event + stub
    size_t need = strlen(dll) + 1;
    void* remote = VirtualAllocEx(hp, NULL, need, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!remote) { printf("APC_FAIL: VirtualAllocEx err=%lu\n", GetLastError()); CloseHandle(hp); return 4; }
    if (!WriteProcessMemory(hp, remote, dll, need, NULL)) {
        printf("APC_FAIL: WriteProcessMemory err=%lu\n", GetLastError()); CloseHandle(hp); return 5;
    }
    printf("APC preparado: remote_path=0x%llX (%llu B)\n", (unsigned long long)(uintptr_t)remote, (unsigned long long)need);

    HANDLE ev = CreateEventA(NULL, TRUE /*manual reset*/, FALSE, NULL);
    HANDLE ev_remote = NULL;
    if (!ev || !DuplicateHandle(GetCurrentProcess(), ev, hp, &ev_remote, 0, FALSE, DUPLICATE_SAME_ACCESS)) {
        printf("APC_FAIL: CreateEvent/DuplicateHandle err=%lu\n", GetLastError());
        CloseHandle(hp); return 6;
    }
    printf("V123 EVENT local=0x%p remoto=0x%p\n", (void*)ev, (void*)ev_remote);

    int ok_ssn = 0;
    const char* wfrom = "?";
    unsigned long ssn_setev = ssn_of("NtSetEvent", &ok_ssn, &wfrom);
    printf("V123 SYSCALL NtSetEvent ssn=0x%lX ok=%d (de %s)\n", ssn_setev, ok_ssn, wfrom);
    V123Stub stub;
    int have_stub = ok_ssn && v123_stub_build(hp, loadlib, ssn_setev,
                                             (unsigned long long)(uintptr_t)remote,
                                             (unsigned long long)(uintptr_t)ev_remote, &stub);

    SysStubs sy;
    int sy_ok = sys_stubs_init(&sy);
    printf("GHOST: stubs ok=%d (ssn setctx=0x%lX getctx=0x%lX)\n", sy_ok, sy.ssn_setctx, sy.ssn_getctx);

    unsigned long long start = 0;
    DWORD tid = main_tid(pid, &start);
    if (!tid) { printf("APC_FAIL: nenhuma thread do alvo listada\n"); CloseHandle(hp); return 6; }

// ================================================================ MODO ctx (tabela causal)
    // PERGUNTA: o "Rip truncado" e' um monitor de integridade ou um CONTEXT malformado?
    // Tres bracos, mesmo alvo, mesma thread, valor de Rip IDENTICO nos tres:
    //   A: CONTEXT COMPLETO (copia integral do get)          -> esperado: readback exato
    //   B: zero + CONTEXT_CONTROL + Rip (o que v1.18..v1.21 fazia) -> suspeito de truncar
    //   C: zero + CONTEXT_CONTROL + Rip/Rsp/SegCs/SegSs/EFlags -> isola quais campos importam
    if (!strcmp(mode, "ctx")) {
        HANDLE ht = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_SET_CONTEXT |
                               THREAD_QUERY_INFORMATION, FALSE, tid);
        if (!ht) { printf("V123 CTX_FAIL: OpenThread err=%lu\n", GetLastError()); CloseHandle(hp); return 7; }
        if (!sy_ok) { printf("V123 CTX_FAIL: stubs de syscall indisponiveis\n"); CloseHandle(ht); CloseHandle(hp); return 8; }
        unsigned long prev = 0;
        LONG st_susp = sy.suspend(ht, &prev);
        if (st_susp < 0) { printf("V123 CTX_FAIL: NtSuspendThread 0x%08lX\n", (unsigned long)st_susp); CloseHandle(ht); CloseHandle(hp); return 9; }

        CONTEXT base; memset(&base, 0, sizeof(base));
        base.ContextFlags = CONTEXT_ALL;
        BOOL gb = GetThreadContext(ht, &base);
        printf("V123 CTX0 get_full=%d rip=0x%llX rsp=0x%llX segcs=0x%lX segss=0x%lX eflags=0x%lX size=%d\n",
               gb ? 1 : 0, (unsigned long long)base.Rip, (unsigned long long)base.Rsp,
               (unsigned long)base.SegCs, (unsigned long)base.SegSs, (unsigned long)base.EFlags,
               (int)sizeof(CONTEXT));

        // A: copia integral, Rip inalterado
        CONTEXT a = base;
        LONG sa = sy.setctx(ht, &a);
        CONTEXT ra; memset(&ra, 0, sizeof(ra)); ra.ContextFlags = CONTEXT_ALL;
        GetThreadContext(ht, &ra);
        printf("V123 CTXA set=0x%08lX readback=0x%llX match=%d\n", (unsigned long)sa,
               (unsigned long long)ra.Rip, (ra.Rip == base.Rip) ? 1 : 0);

        // B: zero + CONTROL + Rip (padrao v1.18..v1.21). SO' roda com --arm-b: e' o braco que
        // CORROMPE a thread de proposito (Rsp/SegCs zerados), e um alvo sao nao deve passar por ele.
        int mal_trunc = 0;
        if (arm_b) {
            CONTEXT b; memset(&b, 0, sizeof(b));
            b.ContextFlags = CONTEXT_CONTROL;
            b.Rip = base.Rip;
            LONG sb = sy.setctx(ht, &b);
            CONTEXT rb; memset(&rb, 0, sizeof(rb)); rb.ContextFlags = CONTEXT_CONTROL;
            sy.getctx(ht, &rb);
            mal_trunc = ((unsigned long long)rb.Rip != (unsigned long long)base.Rip) ? 1 : 0;
            printf("V123 CTXB set=0x%08lX (Rip=0x%llX) readback=0x%llX match=%d truncado=%d\n",
                   (unsigned long)sb, (unsigned long long)b.Rip, (unsigned long long)rb.Rip,
                   (rb.Rip == base.Rip) ? 1 : 0, ((unsigned long long)rb.Rip == (base.Rip & 0xFFFFFFFFULL)) ? 1 : 0);
        } else {
            printf("V123 CTXB SKIP (--arm-b ausente: braco malformado corrompe a thread de proposito)\n");
        }

        // C: zero + CONTROL + os campos de controle REAIS (Rsp/SegCs/SegSs/EFlags)
        CONTEXT c; memset(&c, 0, sizeof(c));
        c.ContextFlags = CONTEXT_CONTROL;
        c.Rip = base.Rip; c.Rsp = base.Rsp; c.SegCs = base.SegCs; c.SegSs = base.SegSs; c.EFlags = base.EFlags;
        LONG sc = sy.setctx(ht, &c);
        CONTEXT rc; memset(&rc, 0, sizeof(rc)); rc.ContextFlags = CONTEXT_CONTROL;
        sy.getctx(ht, &rc);
        printf("V123 CTXC set=0x%08lX (Rip=0x%llX) readback=0x%llX match=%d\n",
               (unsigned long)sc, (unsigned long long)c.Rip, (unsigned long long)rc.Rip,
               (rc.Rip == base.Rip) ? 1 : 0);

        // restaura o contexto integral e retoma
        CONTEXT fin = base; fin.ContextFlags = CONTEXT_ALL;
        LONG sf = sy.setctx(ht, &fin);
        CONTEXT rf; memset(&rf, 0, sizeof(rf)); rf.ContextFlags = CONTEXT_ALL;
        GetThreadContext(ht, &rf);
        printf("V123 CTXF restore=0x%08lX readback=0x%llX match=%d\n", (unsigned long)sf,
               (unsigned long long)rf.Rip, (rf.Rip == base.Rip) ? 1 : 0);
        unsigned long p2 = 0;
        sy.resume(ht, &p2);
        DWORD ec = 0; int alive = v123_alive(pid, &ec);
        printf("V123 CTX alive_after=%d exit=0x%lX\n", alive, ec);
        CloseHandle(ht);
        CloseHandle(hp);
        int full_ok = (ra.Rip == base.Rip) && (rf.Rip == base.Rip);
        printf("V123 CTX VERDICT full_ok=%d malformed_truncates=%d campos_controle_suficientes=%d\n",
               full_ok, mal_trunc, (rc.Rip == base.Rip) ? 1 : 0);
        return full_ok ? 0 : 13;
    }

// ================================================================ MODO poke (CONTEXT completo)
    // stage 1: stub de 56 B que so' chama NtSetEvent e volta -> prova EXECUCAO de codigo no alvo
    // stage 2: o mesmo stub com LoadLibraryA(path) antes -> carrega a DLL de bridge
    // Cada tentativa: poke (CONTEXT integral) -> NtAlertThread + WM_NULL -> espera 800 ms ->
    // se nao executou, RESTAURA o Rip original antes de passar para a proxima thread.
    if (!strcmp(mode, "poke")) {
        typedef LONG(NTAPI* pV123NtAlertThread)(HANDLE);
        unsigned long long ntbase_t = module_base_in(pid, "ntdll.dll");
        static V123Cand cand[16];
        int nc = v123_wait_candidates(pid, ntbase_t, cand, 16);
        printf("V123 POKE_CANDS n=%d stage=%d\n", nc, stage);
        for (int i = 0; i < nc; i++)
            printf("V123 CAND tid=%lu rip=0x%llX fn=%s rank=%d\n",
                   cand[i].tid, cand[i].rip, cand[i].fn ? cand[i].fn : "?", cand[i].rank);
        if (!nc) { printf("V123 POKE_FAIL: nenhuma thread em espera da ntdll\n"); CloseHandle(hp); return 14; }
        int aok = 0; const char* afrom = "?";
        unsigned long ssn_alert = ssn_of("NtAlertThread", &aok, &afrom);
        pV123NtAlertThread alertf = aok ? (pV123NtAlertThread)make_sys_stub(ssn_alert) : NULL;
        printf("V123 ALERT NtAlertThread ssn=0x%lX ok=%d (de %s)\n", ssn_alert, aok, afrom);

        int attempts = nc < 6 ? nc : 6;
        int success = 0; DWORD ok_tid = 0; unsigned long long ok_rip = 0;
        for (int i = 0; i < attempts; i++) {
            V123ExecStub es;
            if (!v123_exec_stub(hp, ssn_setev, loadlib, (unsigned long long)(uintptr_t)remote,
                                (unsigned long long)(uintptr_t)ev_remote, cand[i].rip, stage >= 2, &es)) break;
            unsigned long long orig = 0;
            if (!v123_poke_full(hp, cand[i].tid, &sy, es.code_va, &orig)) {
                printf("V123 POKE try=%d tid=%lu escrita recusada\n", i, cand[i].tid);
                continue;
            }
            if (alertf) {
                HANDLE ha = OpenThread(THREAD_SET_CONTEXT | THREAD_SUSPEND_RESUME | THREAD_QUERY_INFORMATION,
                                       FALSE, cand[i].tid);
                if (ha) {
                    LONG an = alertf(ha);
                    printf("V123 POKE alert tid=%lu nts=0x%08lX\n", cand[i].tid, (unsigned long)an);
                    CloseHandle(ha);
                }
            }
            PostThreadMessageA(cand[i].tid, WM_NULL, 0, 0);
            DWORD wr = WaitForSingleObject(ev, 800);
            printf("V123 POKE try=%d tid=%lu fn=%s wait=%lu executou=%d\n",
                   i, cand[i].tid, cand[i].fn ? cand[i].fn : "?", wr, wr == WAIT_OBJECT_0 ? 1 : 0);
            if (wr == WAIT_OBJECT_0) {
                success = 1; ok_tid = cand[i].tid; ok_rip = orig;
                unsigned long long rv = 0, er = 0;
                ReadProcessMemory(hp, (LPCVOID)(uintptr_t)es.ret_va, &rv, 8, NULL);
                ReadProcessMemory(hp, (LPCVOID)(uintptr_t)es.err_va, &er, 8, NULL);
                printf("V123 LOADLIB_RET hm=%llu (0x%llX) lasterror=%llu (0x%lX)\n",
                       rv, rv, er, (unsigned long)er);
                break;
            }
            int rs = v123_restore_rip(hp, cand[i].tid, &sy, orig);
            printf("V123 POKE restore tid=%lu ok=%d rip=0x%llX\n", cand[i].tid, rs, orig);
        }
        printf("V123 POKE RESULT executou=%d tid=%lu orig_rip=0x%llX modulo_carregado=%d\n",
               success, ok_tid, ok_rip, module_present(pid, "hv1_native.dll"));
        DWORD ec = 0; int alive = v123_alive(pid, &ec);
        printf("V123 POKE alive_after=%d exit=0x%lX\n", alive, ec);
        CloseHandle(hp);
        return success ? 0 : 12;
    }

// ================================================================ MODO legacy (padrao v1.18..v1.21)
    // Suspende, le CONTEXT_CONTROL, escreve zero + CONTROL + Rip (MESMO valor) e RETOMA sem restaurar.
    // E' exatamente a sequencia que o injetor usava antes do v1.23. Serve para medir, com o alvo
    // terminando sozinho, se o CONTEXT malformado derruba o processo.
    if (!strcmp(mode, "legacy")) {
        HANDLE ht = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_SET_CONTEXT |
                               THREAD_QUERY_INFORMATION, FALSE, tid);
        if (!ht) { printf("V123 LEGACY_FAIL: OpenThread err=%lu\n", GetLastError()); CloseHandle(hp); return 7; }
        unsigned long prev = 0;
        if (sy.suspend(ht, &prev) < 0) { printf("V123 LEGACY_FAIL: suspend\n"); CloseHandle(ht); CloseHandle(hp); return 8; }
        CONTEXT b; memset(&b, 0, sizeof(b)); b.ContextFlags = CONTEXT_ALL;
        GetThreadContext(ht, &b);
        CONTEXT nc; memset(&nc, 0, sizeof(nc));
        nc.ContextFlags = CONTEXT_CONTROL;
        nc.Rip = b.Rip;                       // mesmo Rip: nada de desviar execucao
        LONG st = sy.setctx(ht, &nc);
        unsigned long p = 0;
        sy.resume(ht, &p);
        printf("V123 LEGACY tid=%lu rip=0x%llX set=0x%08lX cs_antes=0x%lX (CONTROL+zero, SEM restaurar)\n",
               tid, (unsigned long long)b.Rip, (unsigned long)st, (unsigned long)b.SegCs);
        Sleep(1200);
        DWORD ec = 0; int alive = v123_alive(pid, &ec);
        printf("V123 LEGACY alive_after=%d exit=0x%lX\n", alive, ec);
        CloseHandle(ht);
        CloseHandle(hp);
        return alive ? 0 : 20;
    }

    // ================================================================ MODO msg (Win32k)
    if (!strcmp(mode, "msg")) {
        HWND hwnd = v123_find_window(pid);
        if (!hwnd) {
            printf("V123 MSG_FAIL: alvo sem janela de topo (Win32k exige HWND; sem janela nao existe dispatch)\n");
            CloseHandle(hp); return 10;
        }
        int sok = 0;
        const char* mfrom = "?";
        unsigned long ssn_msg = ssn_of("NtUserMessageCall", &sok, &mfrom);
        pV123NtUserMessageCall msgcall = sok ? (pV123NtUserMessageCall)make_sys_stub(ssn_msg) : NULL;
        printf("V123 MSG NtUserMessageCall ssn=0x%lX (de %s) stub=%p fnid=%lu msg=0x%04X wparam_stub=0x%llX lparam_buf=0x%llX\n",
               ssn_msg, mfrom, (void*)msgcall, fnid, V123_MSG_D3D_BRIDGE,
               have_stub ? stub.code_va : 0ULL, (unsigned long long)(uintptr_t)remote);
        if (!msgcall || !have_stub) { printf("V123 MSG_FAIL: primitiva/stub indisponivel\n"); CloseHandle(hp); return 11; }
        ULONG_PTR result = 0;
        LONG st = msgcall(hwnd, V123_MSG_D3D_BRIDGE, (WPARAM)stub.code_va,
                          (LPARAM)(uintptr_t)remote, &result, fnid, 0);
        printf("V123 MSG NTSTATUS=0x%08lX result=0x%llX\n", (unsigned long)st, (unsigned long long)result);
        DWORD wr = WaitForSingleObject(ev, 5000);
        printf("V123 MSG wait=%lu (0=stub executou, 258=timeout 5s) stub_executou=%d\n",
               wr, wr == WAIT_OBJECT_0 ? 1 : 0);
        printf("V123 MSG modulo_carregado=%d\n", module_present(pid, "hv1_native.dll"));
        if (sy_ok) v123_context_roundtrip(hp, tid, stub.code_va, &sy);
        DWORD ec = 0; int alive = v123_alive(pid, &ec);
        printf("V123 MSG alive_after=%d exit=0x%lX\n", alive, ec);
        CloseHandle(ev); CloseHandle(hp);
        return (wr == WAIT_OBJECT_0) ? 0 : 12;
    }

    // ================================================================ MODO apc (v1.21 preservado)
    PAPCFUNC routine = (PAPCFUNC)(uintptr_t)(have_stub ? stub.code_va : loadlib);
    ULONG_PTR apc_arg = have_stub ? 0 : (ULONG_PTR)(uintptr_t)remote;
    HANDLE ht = OpenThread(THREAD_SET_CONTEXT | THREAD_SUSPEND_RESUME | THREAD_QUERY_INFORMATION, FALSE, tid);
    if (!ht) { printf("APC_FAIL: OpenThread err=%lu\n", GetLastError()); CloseHandle(hp); return 7; }
    if (!QueueUserAPC(routine, ht, apc_arg)) {
        printf("APC_FAIL: QueueUserAPC err=%lu\n", GetLastError());
        CloseHandle(ht); CloseHandle(hp); return 8;
    }
    printf("APC QueueUserAPC: enfileirado em tid=%lu (routine=0x%llX)\n", tid, (unsigned long long)(uintptr_t)routine);

    {
        static DWORD tids[256];
        int nt = all_tids(pid, tids, 256);
        int ok = 0, fail = 0;
        for (int i = 0; i < nt; i++) {
            HANDLE h2 = OpenThread(THREAD_SET_CONTEXT, FALSE, tids[i]);
            if (!h2) { fail++; continue; }
            if (QueueUserAPC(routine, h2, apc_arg)) ok++; else fail++;
            CloseHandle(h2);
        }
        printf("APC broadcast: %d threads com APC enfileirado, %d recusadas\n", ok, fail);
    }

    // B no fluxo APC: score EXATO por export resolvido (10/10 quando o retorno e' Present/vkQueueSubmit)
    {
        static DWORD tids3[256];
        int nt3 = all_tids(pid, tids3, 256);
        int best = -1; DWORD btid = 0; unsigned long long brip = 0; char bsig[160] = "";
        for (int i = 0; i < nt3; i++) {
            unsigned long long rip = 0; char sg[160] = "";
            int sc = v123_score_exact(hp, tids3[i], &sigs, &rip, sg, sizeof(sg));
            if (sc < 0) continue;
            if (sc > best) { best = sc; btid = tids3[i]; brip = rip; strncpy_s(bsig, sg, _TRUNCATE); }
        }
        printf("POKE_CANDIDATE: tid=%lu rip=0x%llX stack_signatures=[%s] score=%d (exato por export)\n",
               btid, brip, bsig, best);
    }

    if (have_stub && ev) {
        DWORD wr = WaitForSingleObject(ev, 5000);
        printf("V123 EVENT wait=%lu (0=stub executou e chamou NtSetEvent, 258=timeout)\n", wr);
    }

    // poke (fluxo v1.21) — so' com RIP comprovadamente em espera
    {
        unsigned long long ntbase_t = module_base_in(pid, "ntdll.dll");
        HMODULE nt_our = GetModuleHandleA("ntdll.dll");
        FARPROC ta_our = nt_our ? GetProcAddress(nt_our, "NtTestAlert") : NULL;
        if (ntbase_t && ta_our && sy_ok) {
            unsigned long long rva = (unsigned long long)(uintptr_t)ta_our - (unsigned long long)(uintptr_t)nt_our;
            unsigned long long ta_t = ntbase_t + rva;
            ScoreCtx sc_ctx; memset(&sc_ctx, 0, sizeof(sc_ctx));
            sc_ctx.nt_base = ntbase_t;
            unsigned long long exe_b = v123_module(mods, nmods, "RobloxPlayerBeta.exe");
            sc_ctx.exe_base = exe_b; sc_ctx.exe_end = exe_b ? exe_b + 0x4000000ULL : 0;
            sc_ctx.k32_base = k32; sc_ctx.k32_end = k32 ? k32 + 0x200000ULL : 0;
            unsigned long long d11 = v123_module(mods, nmods, "d3d11.dll");
            sc_ctx.d3d11_base = d11; sc_ctx.d3d11_end = d11 ? d11 + 0x600000ULL : 0;
            unsigned long long d12 = v123_module(mods, nmods, "d3d12.dll");
            sc_ctx.d3d12_base = d12; sc_ctx.d3d12_end = d12 ? d12 + 0x600000ULL : 0;
            unsigned long long vk = v123_module(mods, nmods, "vulkan-1.dll");
            sc_ctx.vk_base = vk; sc_ctx.vk_end = vk ? vk + 0x2000000ULL : 0;
            static DWORD tids2[256];
            int nt2 = all_tids(pid, tids2, 256);
            int best_score = -1, best_wait = 0; DWORD best_tid = 0; unsigned long long best_rip = 0;
            char best_sigs[160] = "";
            for (int i = 0; i < nt2; i++) {
                unsigned long long rip = 0; char sg[160] = "";
                int sc = thread_score(hp, tids2[i], &sc_ctx, &rip, sg, sizeof(sg));
                if (sc < 0) continue;
                int is_wait = rip_in_wait(rip, ntbase_t, NULL);
                if (sc > 0 && (best_score < 0 || sc > best_score)) {
                    best_score = sc; best_tid = tids2[i]; best_rip = rip; best_wait = is_wait;
                    strncpy_s(best_sigs, sg, _TRUNCATE);
                }
            }
            printf("POKE scan: threads=%d janela=4096B\n", nt2);
            if (best_tid) printf("POKE_CANDIDATE: tid=%lu rip=0x%llX stack_signatures=[%s] score=%d wait=%d\n",
                                 best_tid, best_rip, best_sigs, best_score, best_wait);
            if (best_tid && best_wait && have_stub) {
                SmemStub sm; unsigned long long smbase = 0;
                if (smem_prepare(&sm, hp, &sy, 0x13B00000000ULL, stub.code_va, best_rip, &smbase)) {
                    printf("SMEM: stub alternativo em secao preparado base=0x%llX\n", smbase);
                    smem_release(&sm);
                }
            }
        } else {
            printf("POKE: ntdll/NtTestAlert nao resolvidos (base=0x%llX)\n", ntbase_t);
        }
    }

    for (int i = 0; i < 20; i++) {
        if (i % 5 == 0) { SuspendThread(ht); ResumeThread(ht); PostThreadMessageA(tid, WM_NULL, 0, 0); }
        Sleep(250);
        if (module_present(pid, "hv1_native.dll")) break;
    }

    int loaded = module_present(pid, "hv1_native.dll");
    DWORD ec = 0; int alive = v123_alive(pid, &ec);
    printf("V123 ALIVE after=%d exit=0x%lX\n", alive, ec);
    if (loaded) printf("APC_OK: module=hv1_native.dll carregado (pid=%lu tid=%lu)\n", pid, tid);
    else printf("APC_FAIL: module=hv1_native.dll NAO entrou (pid=%lu tid=%lu)\n", pid, tid);
    CloseHandle(ev);
    CloseHandle(ht);
    CloseHandle(hp);
    return loaded ? 0 : 9;
}