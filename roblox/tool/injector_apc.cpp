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
#include "injector_apc_v124.h"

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

// ------------------------------------------------------------------ v1.27) base da ntdll SEM Toolhelp
// MEDIDO: depois de inserir a entrada LDR sintetica, o snapshot de modulos do Toolhelp deixa de
// enumerar (module_base_in -> 0x0) enquanto o walk do PEB continua correto (33 modulos, ntdll em
// 0x7FFDB9BF0000). Todo seletor de thread usava o Toolhelp para achar a base -> nt_base=0 ->
// rip_in_wait rejeitava tudo -> cands=0 e o DllMain nunca era executado. Aqui a base vem do PEB.
static unsigned long long v127_nt_base(HANDLE hp) {
    static V123Mod m[256];
    int n = v123_peb_modules(hp, m, 256);
    unsigned long long b = v123_module(m, n, "ntdll.dll");
    if (!b) b = module_base_in(GetProcessId(hp), "ntdll.dll");   // fallback (PBE sem Toolhelp)
    return b;
}

// ------------------------------------------------------------------ selftest do heuristico por VTABLE
// Carrega d3d11/dxgi NO NOSSO processo, le as secoes pelo PEB e valida as faixas. Nao depende do
// cliente: prova que a leitura de .text/.rdata por secao (base da heuristica B) esta' correta.
static int selftest_vt(void) {
    HANDLE hp = GetCurrentProcess();
    LoadLibraryA("d3d11.dll");
    LoadLibraryA("dxgi.dll");
    static V123Mod mods[192];
    int n = v123_peb_modules(hp, mods, 192);
    V124Vt vt;
    int ok = v124_vt_init(hp, mods, n, &vt);
    int sane = 0;
    if (vt.d3d11_base && vt.d3d11_text_lo > vt.d3d11_base && vt.d3d11_text_hi > vt.d3d11_text_lo &&
        vt.d3d11_rdata_hi > vt.d3d11_rdata_lo) sane = 1;
    printf("V124 SELFTEST_VT modules=%d ok=%d d3d11_base=0x%llX text=[0x%llX,0x%llX) rdata=[0x%llX,0x%llX) dxgi_base=0x%llX\n",
           n, ok, vt.d3d11_base, vt.d3d11_text_lo, vt.d3d11_text_hi, vt.d3d11_rdata_lo, vt.d3d11_rdata_hi,
           vt.dxgi_base);
    printf("V124 SELFTEST_VT RESULT ok=%d sane=%d\n", ok, sane);
    return sane ? 0 : 1;
}


// ------------------------------------------------------------------ v1.25: censo hook-aware (reutilizavel)
static void v125_hook_census(HANDLE hp, DWORD pid) {
    unsigned long long ntb = v127_nt_base(hp);
    const char* names[] = { "NtAllocateVirtualMemory", "NtWriteVirtualMemory", "NtProtectVirtualMemory",
                            "NtSetContextThread", "NtQueueApcThread" };
    int hooked_n = 0, clean_n = 0;
    for (int i = 0; i < 5; i++) {
        int okh = 0; const char* from = "?";
        unsigned long ssn = ssn_of(names[i], &okh, &from);
        V125Hook hk;
        if (!v125_hook_one(hp, ntb, names[i], ssn, &hk)) continue;
        if (hk.hooked) {
            hooked_n++;
            printf("V125 HOOK_DETECT: %s HOOKED (%s) -> Using Local Stub (SSN 0x%lX) dst=0x%llX" "\n",
                   names[i], hk.hooked == 1 ? "E9" : (hk.hooked == 2 ? "FF25" : "?"), ssn, hk.dst);
        } else {
            clean_n++;
            printf("V125 HOOK_DETECT: %s limpo (4C 8B D1 B8) SSN 0x%lX (fonte %s) -> stub local" "\n",
                   names[i], ssn, from);
        }
    }
    printf("V125 HOOK_DETECT RESUMO hooks=%d limpos=%d (de 5 criticos) ntdll=0x%llX" "\n",
           hooked_n, clean_n, ntb);
    v125_ssn_validate(hp);
}

// ------------------------------------------------------------------ v1.25: --score-only (nao injeta)
static int score_only(DWORD pid) {
    HANDLE hp = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, pid);
    if (!hp) { printf("V125 SCORE_FAIL: OpenProcess err=%lu" "\n", GetLastError()); return 3; }
    v125_hook_census(hp, pid);
    static V123Mod mods[256];
    int n = v123_peb_modules(hp, mods, 256);
    V124Vt vt;
    int vtok = v124_vt_init(hp, mods, n, &vt);
    printf("V125 SCORE modules=%d vt_ok=%d" "\n", n, vtok);
    static DWORD tids[256];
    int nt = all_tids(pid, tids, 256);
    int nz = 0, nv10 = 0;
    for (int i = 0; i < nt; i++) {
        unsigned long long rip = 0; char sg[192] = "";
        int sc = vtok ? v124_vt_score(hp, tids[i], &vt, &rip, sg, sizeof(sg)) : -1;
        if (sc < 0) continue;
        if (sc > 0) {
            printf("SCORE: tid=%lu rip=0x%llX score=%d signatures=[%s]" "\n", tids[i], rip, sc, sg);
            nz++;
            if (sc >= 10) nv10++;
        }
    }
    printf("V125 SCORE RESUMO threads=%d com_score=%d score10=%d" "\n", nt, nz, nv10);
    CloseHandle(hp);
    return 0;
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
    setvbuf(stdout, NULL, _IONBF, 0);   // sem buffer: crash no meio nao engole o log
    const char* exe = "RobloxPlayerBeta.exe";
    const char* dll = "C:\\hv\\hv1_native.dll";
    const char* mode = "apc";
    DWORD pid = 0;
    unsigned long fnid = 1;
    int stage = 1;
    int arm_b = 0;
    unsigned long long force_base = 0;
    int peb_register = 0;
    int veh_on = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--pid") && i + 1 < argc) pid = (DWORD)atoi(argv[++i]);
        else if (!strcmp(argv[i], "--dll") && i + 1 < argc) dll = argv[++i];
        else if (!strcmp(argv[i], "--exe") && i + 1 < argc) exe = argv[++i];
        else if (!strcmp(argv[i], "--mode") && i + 1 < argc) mode = argv[++i];
        else if (!strcmp(argv[i], "--fnid") && i + 1 < argc) fnid = (unsigned long)atoi(argv[++i]);
        else if (!strcmp(argv[i], "--stage") && i + 1 < argc) stage = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--arm-b")) arm_b = 1;
        else if (!strcmp(argv[i], "--base") && i + 1 < argc) force_base = _strtoui64(argv[++i], NULL, 0);
        else if (!strcmp(argv[i], "--selftest-exports")) mode = "selftest-exports";
        else if (!strcmp(argv[i], "--selftest-vt")) mode = "selftest-vt";
        else if (!strcmp(argv[i], "--score-only")) mode = "score-only";
        else if (!strcmp(argv[i], "--dump-deps")) mode = "dump-deps";
        else if (!strcmp(argv[i], "--peb-register")) peb_register = 1;
        else if (!strcmp(argv[i], "--veh")) veh_on = 1;
    }
    if (!strcmp(mode, "selftest-exports")) return selftest_exports();
    if (!strcmp(mode, "selftest-vt")) return selftest_vt();
    if (!strcmp(mode, "dump-deps")) return v126_dump_deps(dll);

    if (!pid) pid = find_pid(exe);
    if (!pid) { printf("APC_FAIL: processo %s nao encontrado\n", exe); return 2; }
    printf("V123 ENV pid=%lu dll=%s mode=%s\n", pid, dll, mode);

    if (!strcmp(mode, "scan")) return scan_target(pid);
    if (!strcmp(mode, "score-only")) return score_only(pid);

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


    // ---------------------------------------------------------------- v1.25: HOOK-AWARE
    {
        unsigned long long ntb = v127_nt_base(hp);
        const char* names[] = { "NtAllocateVirtualMemory", "NtWriteVirtualMemory", "NtProtectVirtualMemory",
                                "NtSetContextThread", "NtQueueApcThread" };
        int hooked_n = 0, clean_n = 0;
        for (int i = 0; i < 5; i++) {
            int okh = 0; const char* from = "?";
            unsigned long ssn = ssn_of(names[i], &okh, &from);
            V125Hook hk;
            if (!v125_hook_one(hp, ntb, names[i], ssn, &hk)) continue;
            if (hk.hooked) {
                hooked_n++;
                printf("V125 HOOK_DETECT: %s HOOKED (%s) -> Using Local Stub (SSN 0x%lX) dst=0x%llX\n",
                       names[i], hk.hooked == 1 ? "E9" : (hk.hooked == 2 ? "FF25" : "?"), ssn, hk.dst);
            } else {
                clean_n++;
                printf("V125 HOOK_DETECT: %s limpo (4C 8B D1 B8) SSN 0x%lX (fonte %s) -> stub local de qualquer forma\n",
                       names[i], ssn, from);
            }
        }
        printf("V125 HOOK_DETECT RESUMO hooks=%d limpos=%d (de 5 criticos) ntdll=0x%llX\n",
               hooked_n, clean_n, ntb);
        v125_ssn_validate(hp);
    }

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
        unsigned long long ntbase_t = v127_nt_base(hp);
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

// ================================================================ MODO map (v1.24: manual PE mapping)
    // Fluxo: PEB do alvo -> NtAllocateVirtualMemory -> escreve headers/secoes -> relocs -> IAT
    // resolvida no alvo -> protecoes por secao -> DllMain executado por stub (Rip redirecionado com
    // CONTEXT integral) -> Event de prova.
    if (!strcmp(mode, "map")) {
        V124Sys vs;
        if (!v124_sys_init(&vs)) { printf("V124 MAP_FAIL: syscalls nao resolvidas\n"); CloseHandle(hp); return 16; }
        V124Map m;
        int map_try = 0;
        while (!v124_map(hp, dll, mods, nmods, &vs, &m, force_base) && map_try++ < 8) {
            // v1.26: import de DLL de SISTEMA ausente no alvo -> carregar pelo caminho normal
            // (LoadLibrary de imagem ASSINADA funciona; medido no cliente: DLL assinada carrega,
            // hv1_native.dll nao). Depois remapeia com o PEB atualizado.
            printf("V126 PRELOAD_LOOP try=%d err=[%s]\n", map_try, m.err);
            if (strncmp(m.err, "modulo ausente: ", 16)) break;
            const char* miss = m.err + 16;
            printf("V126 PRELOAD %s ausente no alvo -> LoadLibrary no alvo\n", miss);
            char syspath[MAX_PATH]; memset(syspath, 0, sizeof(syspath));
            _snprintf_s(syspath, sizeof(syspath), _TRUNCATE, "C:\\Windows\\System32\\%s", miss);
            size_t need2 = strlen(syspath) + 1;
            void* pbuf = VirtualAllocEx(hp, NULL, need2, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
            if (!pbuf) break;
            WriteProcessMemory(hp, pbuf, syspath, need2, NULL);
            HANDLE evP = CreateEventA(NULL, TRUE, FALSE, NULL);
            HANDLE evPr = NULL;
            DuplicateHandle(GetCurrentProcess(), evP, hp, &evPr, 0, FALSE, DUPLICATE_SAME_ACCESS);
            int okp = 0; const char* pf2 = "?";
            unsigned long ssnP = ssn_of("NtSetEvent", &okp, &pf2);
            V123Stub sp;
            if (!v123_stub_build(hp, loadlib, ssnP, (unsigned long long)(uintptr_t)pbuf,
                                 (unsigned long long)(uintptr_t)evPr, &sp)) break;
            unsigned long long ntbp = v127_nt_base(hp);
            static V123Cand cp[4];
            int ncp = v123_wait_candidates(pid, ntbp, cp, 4);
            int loaded = 0;
            for (int ci = 0; ci < ncp && ci < 3; ci++) {
                unsigned long long o2 = 0;
                if (!v123_poke_full(hp, cp[ci].tid, &sy, sp.code_va, &o2)) continue;
                PostThreadMessageA(cp[ci].tid, WM_NULL, 0, 0);
                if (WaitForSingleObject(evP, 1500) == WAIT_OBJECT_0) { loaded = 1; break; }
            }
            CloseHandle(evP);
            nmods = v123_peb_modules(hp, mods, 256);
            int present = 0;
            for (int i = 0; i < nmods; i++) if (!_stricmp(mods[i].name, miss)) present = 1;
            printf("V126 PRELOAD %s stub_rodou=%d modulo_no_PEB=%d (modulos=%d)\n", miss, loaded, present, nmods);
            if (!present) break;
        }
        if (!m.base) {
            printf("V124 MAP_FAIL: %s\n", m.err);
            DWORD ec0 = 0;
            printf("V124 MAP alive_after_fail=%d exit=0x%lX\n", v123_alive(pid, &ec0), ec0);
            CloseHandle(hp);
            return 17;
        }
        // v1.26) TLS: aloca indice DENTRO do alvo e grava em AddressOfIndex (CRT estatico depende dele)
        {
            unsigned int tls_rva = 0;
            FILE* tf = fopen(dll, "rb");
            if (tf) {
                unsigned char hdr[0x400]; size_t rd = fread(hdr, 1, sizeof(hdr), tf); fclose(tf);
                if (rd > 0x200 && hdr[0] == 'M') {
                    unsigned int lf = 0; memcpy(&lf, hdr + 0x3C, 4);
                    if (lf + 0x100 < rd) memcpy(&tls_rva, hdr + lf + 0x18 + 0x70 + 9 * 8, 4);
                }
            }
            unsigned long long idxva = v126_tls_idx_va(hp, m.base, tls_rva);
            printf("V126 TLS dir_rva=0x%X AddressOfIndex=0x%llX\n", tls_rva, idxva);
            if (idxva) {
                HMODULE k32m = GetModuleHandleA("kernel32.dll");
                FARPROC ta = k32m ? GetProcAddress(k32m, "TlsAlloc") : NULL;
                unsigned long long k32t = v123_module(mods, nmods, "kernel32.dll");
                unsigned long long fn = (ta && k32t) ? k32t + ((unsigned long long)(uintptr_t)ta - (unsigned long long)(uintptr_t)k32m) : 0;
                void* slot = VirtualAllocEx(hp, NULL, 8, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
                unsigned long long slotva = (unsigned long long)(uintptr_t)slot;
                unsigned long long ntbx = v127_nt_base(hp);
                static V123Cand ct[4];
                int nct = v123_wait_candidates(pid, ntbx, ct, 4);
                int done = 0;
                for (int ci = 0; ci < nct && ci < 3 && !done; ci++) {
                    if (v126_call_capture(hp, ct[ci].tid, fn, slotva, ct[ci].rip, &sy)) {
                        for (int w = 0; w < 20 && !done; w++) {
                            unsigned long long v = 0;
                            Sleep(50);
                            if (ReadProcessMemory(hp, (LPCVOID)(uintptr_t)slotva, &v, 8, NULL) && v) {
                                unsigned int ix = (unsigned int)v;
                                int okw = WriteProcessMemory(hp, (void*)(uintptr_t)idxva, &ix, 4, NULL) ? 1 : 0;
                                printf("V126 TLS_INDEX TlsAlloc=%u escrito_em=0x%llX ok=%d\n", ix, idxva, okw);
                                done = 1;
                            }
                        }
                    }
                }
                if (!done) printf("V126 TLS_INDEX nao foi possivel alocar indice no alvo\n");
            }
        }
        // v1.27) SEH: registra a tabela de excecoes da imagem mapeada (.pdata) via RtlAddFunctionTable.
        // Sem isso, excecao dentro do DllMain nao tem unwind -> 0xC0000005 (medido no v1.26, modo B).
        {
            unsigned int pdata_rva = 0, pdata_count = 0;
            FILE* pf = fopen(dll, "rb");
            if (pf) {
                unsigned char hdr[0x600]; size_t rd = fread(hdr, 1, sizeof(hdr), pf); fclose(pf);
                if (rd > 0x200 && hdr[0] == 'M') {
                    unsigned int lf = 0; memcpy(&lf, hdr + 0x3C, 4);
                    unsigned short nsec = 0, optsz = 0;
                    memcpy(&nsec, hdr + lf + 6, 2);
                    memcpy(&optsz, hdr + lf + 20, 2);
                    unsigned int sh = lf + 0x18 + optsz;
                    for (int si = 0; si < nsec; si++) {
                        unsigned int off = sh + (unsigned int)si * 40;
                        if (off + 40 > rd) break;
                        if (!_strnicmp((char*)hdr + off, ".pdata", 6)) {
                            memcpy(&pdata_rva, hdr + off + 12, 4);      // VirtualAddress
                            unsigned int raw = 0; memcpy(&raw, hdr + off + 16, 4);
                            pdata_count = raw / 12;                     // RUNTIME_FUNCTION = 12 B
                            break;
                        }
                    }
                }
            }
            printf("V127 SEH pdata_rva=0x%X entradas=%u\n", pdata_rva, pdata_count);
            if (pdata_rva && pdata_count) {
                HMODULE ntm = GetModuleHandleA("ntdll.dll");
                FARPROC af = ntm ? GetProcAddress(ntm, "RtlAddFunctionTable") : NULL;
                unsigned long long ntt = v123_module(mods, nmods, "ntdll.dll");
                unsigned long long fn = (af && ntt) ? ntt + ((unsigned long long)(uintptr_t)af - (unsigned long long)(uintptr_t)ntm) : 0;
                void* slot = VirtualAllocEx(hp, NULL, 8, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
                unsigned long long slotva = (unsigned long long)(uintptr_t)slot;
                unsigned long long ntbs = v127_nt_base(hp);
                static V123Cand cs[4];
                int ncs = v123_wait_candidates(pid, ntbs, cs, 4);
                printf("V127 SEH RtlAddFunctionTable=0x%llX tid_cands=%d\n", fn, ncs);
                int done = 0;
                for (int ci = 0; ci < ncs && ci < 3 && !done; ci++) {
                    if (v127_call_capture3(hp, cs[ci].tid, fn, m.base + pdata_rva, pdata_count, m.base,
                                           slotva, cs[ci].rip, &sy)) {
                        for (int w = 0; w < 20 && !done; w++) {
                            unsigned long long rv = 0;
                            Sleep(50);
                            if (ReadProcessMemory(hp, (LPCVOID)(uintptr_t)slotva, &rv, 8, NULL)) {
                                printf("V127 SEH_REGISTERED table=0x%llX count=%u ret=0x%llX ok=%d\n",
                                       m.base + pdata_rva, pdata_count, rv, (rv != 0) ? 1 : 0);
                                done = 1;
                            }
                        }
                    }
                }
                if (!done) printf("V127 SEH_REGISTERED ok=0 (nao foi possivel chamar no alvo)\n");
            }
        }
        V127Shm vsh; V127VehLog VLOG; int vlog_ok = 0;
        memset(&vsh, 0, sizeof(vsh)); memset(&VLOG, 0, sizeof(VLOG));
        if (veh_on) {
            if (v127_shm_prepare(&vsh, hp)) {
                HMODULE k32m3 = GetModuleHandleA("kernel32.dll");
                FARPROC av3 = k32m3 ? GetProcAddress(k32m3, "AddVectoredExceptionHandler") : NULL;
                FARPROC tk3 = k32m3 ? GetProcAddress(k32m3, "GetTickCount64") : NULL;
                unsigned long long k32t3 = v123_module(mods, nmods, "kernel32.dll");
                unsigned long long fn_av3 = (av3 && k32t3) ? k32t3 + ((unsigned long long)(uintptr_t)av3 - (unsigned long long)(uintptr_t)k32m3) : 0;
                unsigned long long fn_tk3 = (tk3 && k32t3) ? k32t3 + ((unsigned long long)(uintptr_t)tk3 - (unsigned long long)(uintptr_t)k32m3) : 0;
                unsigned long long hc3 = 0; int hs3 = 0;
                if (v127_veh_handler(hp, vsh.remote, fn_tk3, &hc3, &hs3)) {
                    void* sl3 = VirtualAllocEx(hp, NULL, 8, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
                    unsigned long long sl3va = (unsigned long long)(uintptr_t)sl3;
                    unsigned long long ntb3 = v127_nt_base(hp);
                    static V123Cand ch3[4];
                    int nc3 = v123_wait_candidates(pid, ntb3, ch3, 4);
                    int ins3 = 0;
                    for (int ci = 0; ci < nc3 && ci < 3 && !ins3; ci++) {
                        if (v127_call_capture3(hp, ch3[ci].tid, fn_av3, 1, hc3, 0, sl3va, ch3[ci].rip, &sy)) {
                            for (int w = 0; w < 20 && !ins3; w++) {
                                unsigned long long rv = 0; Sleep(50);
                                if (ReadProcessMemory(hp, (LPCVOID)(uintptr_t)sl3va, &rv, 8, NULL) && rv) ins3 = 1;
                            }
                        }
                    }
                    printf("V127 VEH_MAP instalado=%d cands=%d\n", ins3, nc3);
                }
            }
        }
        if (peb_register) {
                    wchar_t wname[64]; memset(wname, 0, sizeof(wname));
                    const char* slash = strrchr(dll, '\\');
                    MultiByteToWideChar(CP_UTF8, 0, slash ? slash + 1 : dll, -1, wname, 63);
                    int pr = v126_peb_register(hp, m.base, m.size, m.entry, wname);
                    printf("V126 PEB_REGISTER_RESULT ok=%d modulo=%ls\n", pr, wname);
                }
        int ok_ev = 0; const char* evfrom = "?";
        unsigned long ssn_setev2 = ssn_of("NtSetEvent", &ok_ev, &evfrom);
        HANDLE ev2 = CreateEventA(NULL, TRUE, FALSE, NULL);
        HANDLE ev2r = NULL;
        if (!ev2 || !DuplicateHandle(GetCurrentProcess(), ev2, hp, &ev2r, 0, FALSE, DUPLICATE_SAME_ACCESS)) {
            printf("V124 MAP_FAIL: event/dup err=%lu\n", GetLastError());
            CloseHandle(hp);
            return 18;
        }
        {
            int nm2 = 0;
            static V123Mod chkmods[256];
            nm2 = v123_peb_modules(hp, chkmods, 256);
            printf("V127 PEB_DIAG depois do registro: ntdll_toolhelp=0x%llX ntdll_peb=0x%llX modulos_peb=%d\n",
                   module_base_in(pid, "ntdll.dll"), v123_module(chkmods, nm2, "ntdll.dll"), nm2);
        }
        unsigned long long ntbase2 = v127_nt_base(hp);
        static V123Cand cand[8];
        int nc = v123_wait_candidates(pid, ntbase2, cand, 8);
        printf("V124 MAP cands=%d\n", nc);
        int ran = 0;
        unsigned long long stub_used = 0;
        int obs = -1, dead_at = -1;   // v1.27: observados durante a execucao (sobrevivem a queda do host)
        for (int i = 0; i < nc && i < 4; i++) {
            unsigned long long stub = 0; int ssz = 0;
            int built;
            if (m.tls_n)
                built = v125_entry_stub(hp, m.entry, m.base, m.tls_cb, m.tls_n,
                                        (unsigned long long)(uintptr_t)ev2r, ssn_setev2, cand[i].rip, &stub, &ssz);
            else
                built = v124_dllmain_stub(hp, m.entry, m.base, (unsigned long long)(uintptr_t)ev2r,
                                          ssn_setev2, cand[i].rip, &stub, &ssz);
            if (!built) break;
            stub_used = stub;
            unsigned long long orig = 0;
            printf("V124 POKE_BRACKET antes tid=%lu stub=0x%llX\n", cand[i].tid, stub);
            int pok = v123_poke_full(hp, cand[i].tid, &sy, stub, &orig);
            printf("V124 POKE_BRACKET depois pok=%d orig=0x%llX\n", pok, orig);
            if (!pok) { continue; }
            PostThreadMessageA(cand[i].tid, WM_NULL, 0, 0);
            // v1.27) A leitura dos slots DEPOIS do wait perde tudo se o host morrer (foi o caso: v1.26
            // lia progresso=0 sem saber se o stub chegou a entrar). Aqui o marcador e' amostrado
            // DURANTE a execucao, junto com a vida do processo -> "entrou no stub e morreu dentro do
            // DllMain" passa a ser distinguivel de "nunca entrou".
            obs = -1; dead_at = -1;
            for (int w = 0; w < 30; w++) {
                if (w) Sleep(20);
                unsigned long long mk = 0;
                if (stub_used && ReadProcessMemory(hp, (LPCVOID)(uintptr_t)(stub_used + 0x110), &mk, 8, NULL)) {
                    if ((int)mk > obs) obs = (int)mk;
                    if (mk == 2) break;
                }
                if (!v123_alive(pid, NULL)) { dead_at = (w + 1) * 50; break; }
                if (WaitForSingleObject(ev2, 0) == WAIT_OBJECT_0) break;
            }
            printf("V127 STUB_OBS progresso=%d host_morreu_em_ms=%d vivo=%d\n",
                   obs, dead_at, v123_alive(pid, NULL));
            DWORD w = WaitForSingleObject(ev2, 100);
            printf("V124 MAP try=%d tid=%lu fn=%s wait=%lu dllmain_retornou=%d\n",
                   i, cand[i].tid, cand[i].fn ? cand[i].fn : "?", w, w == WAIT_OBJECT_0 ? 1 : 0);
            if (w == WAIT_OBJECT_0) { ran = 1; break; }
            v123_restore_rip(hp, cand[i].tid, &sy, orig);
        }
        // prova independente: o DllMain da imagem mapeada cria/sinaliza Global\hv124_map_<pid>
        char nm[96];
        _snprintf_s(nm, sizeof(nm), _TRUNCATE, "Global\\hv124_map_%lu", pid);
        HANDLE named = OpenEventA(SYNCHRONIZE, FALSE, nm);
        int named_ok = 0;
        if (named) { named_ok = (WaitForSingleObject(named, 0) == WAIT_OBJECT_0) ? 1 : 0; CloseHandle(named); }
        DWORD ec = 0; int alive = v123_alive(pid, &ec);
        {
            unsigned long long rv = 0, mk = 0;
            if (stub_used) {
                ReadProcessMemory(hp, (LPCVOID)(uintptr_t)(stub_used + 0x100), &rv, 8, NULL);
                ReadProcessMemory(hp, (LPCVOID)(uintptr_t)(stub_used + 0x110), &mk, 8, NULL);
            }
            printf("V124 DLLMAIN_RET ret=0x%llX progresso=%llu (0=nao entrou, 1=entrou e nao voltou, 2=voltou) observado=%d\n",
                   rv, mk, obs);
        }
        if (veh_on) {
            vlog_ok = v127_veh_read(&vsh, &VLOG);
            printf("V127 VEH_MAP leitura=%s handler_entrou=0x%llX\n",
                   vlog_ok ? "OK" : "LEITURA_INVALIDA", vlog_ok ? VLOG.entered : 0ULL);
            if (vlog_ok) {
                unsigned long long ntlo3 = v127_nt_base(hp), nthi3 = ntlo3 ? ntlo3 + 0x200000ULL : 0;
                v127_classify(&VLOG, m.base, m.base + m.size,
                              stub_used ? stub_used : 0, stub_used ? stub_used + 0x2000 : 0, ntlo3, nthi3);
            } else {
                printf("V127 VEH_MAP CAUSA_NAO_ISOLADA (handler nao completou a gravacao)\n");
            }
        }
        printf("V124 RESULT dllmain_retornou=%d evento_nomeado=%s sinalizado=%d base=0x%llX entry=0x%llX "
               "secoes=%d relocs=%d imports=%d alive_after=%d exit=0x%lX\n",
               ran, nm, named_ok, m.base, m.entry, m.sections, m.relocs,
               m.imports_by_name + m.imports_by_ord, alive, ec);
        CloseHandle(ev2);
        CloseHandle(hp);
        return (ran && named_ok && alive) ? 0 : 19;
    }

// ================================================================ MODO unhook (v1.24)
    // Medido: no cliente, ntdll!NtCreateSection comeca com E9 (jmp rel32) em vez do stub
    // 4C 8B D1 B8 4A 00 00 00... -> existe INLINE HOOK de user-mode no caminho de criacao de secao
    // de imagem. Isso explica o ERROR_INVALID_IMAGE_HASH (577) sem nenhum componente de kernel.
    // Aqui: salva os bytes atuais do alvo, restaura o prologo ORIGINAL (lido da nossa ntdll, mesma
    // versao), e verifica por releitura. `--restore` devolve os bytes do hook (desfaz).
    if (!strcmp(mode, "unhook")) {
        HMODULE nt = GetModuleHandleA("ntdll.dll");
        unsigned char* own = nt ? (unsigned char*)GetProcAddress(nt, "NtCreateSection") : NULL;
        if (!own) { printf("V124 UNHOOK_FAIL: export local ausente\n"); CloseHandle(hp); return 20; }
        unsigned long long rva = (unsigned long long)(uintptr_t)own - (unsigned long long)(uintptr_t)nt;
        unsigned long long tbase = v127_nt_base(hp);
        unsigned long long tva = tbase + rva;
        const int N = 32;
        unsigned char orig[32], cur[32];
        memcpy(orig, own, N);
        SIZE_T got = 0;
        if (!ReadProcessMemory(hp, (LPCVOID)(uintptr_t)tva, cur, N, &got) || got != N) {
            printf("V124 UNHOOK_FAIL: leitura do alvo falhou (got=%llu)\n", (unsigned long long)got);
            CloseHandle(hp); return 21;
        }
        printf("V124 UNHOOK ntdll!NtCreateSection base=0x%llX rva=0x%llX va=0x%llX\n", tbase, rva, tva);
        printf("V124 UNHOOK antes_alvo:");
        for (int i = 0; i < N; i++) printf(" %02X", cur[i]);
        printf("\nV124 UNHOOK original :");
        for (int i = 0; i < N; i++) printf(" %02X", orig[i]);
        printf("\nhook_presente=%d (primeiro_byte=0x%02X)\n", (memcmp(cur, orig, N) != 0) ? 1 : 0, cur[0]);

        const char* dump = "C:\\hv\\ntcreate_hook.bin";
        if (!strcmp(mode, "unhook") && (memcmp(cur, orig, N) != 0)) {
            FILE* f = fopen(dump, "wb");
            if (f) { fwrite(cur, 1, N, f); fclose(f); printf("V124 UNHOOK bytes do hook salvos em %s\n", dump); }
        }

        // desfaz o jmp calculando o destino (para o log de telemetria)
        if (cur[0] == 0xE9) {
            int rel = 0; memcpy(&rel, cur + 1, 4);
            unsigned long long dst = tva + 5 + (long long)rel;
            printf("V124 UNHOOK jmp_destino=0x%llX (dentro de modulo? ver lista abaixo)\n", dst);
            for (int i = 0; i < nmods; i++) {
                if (dst >= mods[i].base && dst < mods[i].base + mods[i].size)
                    printf("V124 UNHOOK jmp_destino_modulo=%s +0x%llX\n", mods[i].name, dst - mods[i].base);
            }
        }

        int restore = 0;
        for (int i = 1; i < argc; i++) if (!strcmp(argv[i], "--restore")) restore = 1;
        unsigned char want[32];
        memcpy(want, orig, N);
        if (restore) {
            FILE* f = fopen(dump, "rb");
            if (!f) { printf("V124 UNHOOK_FAIL: %s ausente para --restore\n", dump); CloseHandle(hp); return 22; }
            fread(want, 1, N, f);
            fclose(f);
            printf("V124 UNHOOK restaurando os bytes do HOOK a partir de %s\n", dump);
        }

        // protege a pagina (syscall direta) e escreve
        int pok = 0; const char* pfrom = "?";
        unsigned long ssn_prot = ssn_of("NtProtectVirtualMemory", &pok, &pfrom);
        typedef LONG(NTAPI* pProt)(HANDLE, PVOID*, PSIZE_T, unsigned long, unsigned long*);
        pProt prot = pok ? (pProt)make_sys_stub(ssn_prot) : NULL;
        printf("V124 UNHOOK NtProtectVirtualMemory ssn=0x%lX ok=%d (de %s)\n", ssn_prot, pok, pfrom);
        if (!prot) { CloseHandle(hp); return 23; }
        void* pv = (void*)(uintptr_t)(tva & ~0xFFFULL);
        SIZE_T psz = 0x1000;
        unsigned long oldp = 0;
        LONG sp = prot(hp, &pv, &psz, PAGE_EXECUTE_READWRITE, &oldp);
        printf("V124 UNHOOK prot NTSTATUS=0x%08lX old=0x%lX\n", (unsigned long)sp, oldp);
        if (sp < 0) { CloseHandle(hp); return 24; }
        SIZE_T wr = 0;
        int wok = WriteProcessMemory(hp, (void*)(uintptr_t)tva, want, N, &wr) ? 1 : 0;
        unsigned long post = 0;
        prot(hp, &pv, &psz, oldp ? oldp : PAGE_EXECUTE_READ, &post);
        unsigned char after[32];
        SIZE_T g2 = 0;
        ReadProcessMemory(hp, (LPCVOID)(uintptr_t)tva, after, N, &g2);
        printf("V124 UNHOOK write_ok=%d escrito=%llu depois:", wok, (unsigned long long)wr);
        for (int i = 0; i < N; i++) printf(" %02X", after[i]);
        printf("\nV124 UNHOOK igual_ao_original=%d igual_ao_hook=%d alive_after=%d\n",
               memcmp(after, orig, N) == 0 ? 1 : 0, memcmp(after, cur, N) == 0 ? 1 : 0,
               v123_alive(pid, NULL));
        CloseHandle(hp);
        return (wok && memcmp(after, want, N) == 0) ? 0 : 25;
    }

// ================================================================ MODO wpatch (v1.24)
    // Escreve bytes num VA arbitrario do alvo (com NtProtectVirtualMemory por syscall), verifica por
    // releitura e mostra antes/depois. Serve para neutralizar o DESTINO de um hook inline quando a
    // pagina de origem e' SEC_NO_CHANGE (medido: ntdll!NtCreateSection = MAPPED/XR, WPM err=998,
    // NtProtectVirtualMemory = 0xC0000045) — o trampoline do protetor e' PRIVATE/RWX e aceita escrita.
    if (!strcmp(mode, "wpatch")) {
        unsigned long long va = 0;
        const char* hexs = NULL;
        for (int i = 1; i < argc; i++) {
            if (!strcmp(argv[i], "--va") && i + 1 < argc) va = _strtoui64(argv[++i], NULL, 0);
            else if (!strcmp(argv[i], "--hex") && i + 1 < argc) hexs = argv[++i];
        }
        if (!va || !hexs) { printf("V124 WPATCH_FAIL: use --va 0x.. --hex 4C8B..\n"); CloseHandle(hp); return 26; }
        unsigned char patch[64]; int plen = 0;
        for (const char* p = hexs; p[0] && p[1] && plen < (int)sizeof(patch); p += 2) {
            auto nib = [](char c) -> int {
                if (c >= '0' && c <= '9') return c - '0';
                if (c >= 'a' && c <= 'f') return c - 'a' + 10;
                if (c >= 'A' && c <= 'F') return c - 'A' + 10;
                return -1;
            };
            int hi = nib(p[0]), lo = nib(p[1]);
            if (hi < 0 || lo < 0) break;
            patch[plen++] = (unsigned char)((hi << 4) | lo);
        }
        unsigned char before[64], after[64];
        SIZE_T g = 0;
        if (!ReadProcessMemory(hp, (LPCVOID)(uintptr_t)va, before, plen, &g) || (int)g != plen) {
            printf("V124 WPATCH_FAIL: leitura inicial falhou (got=%llu)\n", (unsigned long long)g);
            CloseHandle(hp); return 27;
        }
        printf("V124 WPATCH va=0x%llX len=%d antes:", va, plen);
        for (int i = 0; i < plen; i++) printf(" %02X", before[i]);
        printf("\n");
        int pok = 0; const char* pfrom = "?";
        unsigned long ssn_prot = ssn_of("NtProtectVirtualMemory", &pok, &pfrom);
        typedef LONG(NTAPI* pProt2)(HANDLE, PVOID*, PSIZE_T, unsigned long, unsigned long*);
        pProt2 prot = pok ? (pProt2)make_sys_stub(ssn_prot) : NULL;
        void* pv = (void*)(uintptr_t)(va & ~0xFFFULL);
        SIZE_T psz = 0x1000;
        unsigned long oldp = 0;
        LONG sp = prot ? prot(hp, &pv, &psz, PAGE_EXECUTE_READWRITE, &oldp) : -1;
        printf("V124 WPATCH protect NTSTATUS=0x%08lX old=0x%lX\n", (unsigned long)sp, oldp);
        int wok = 0; SIZE_T wr = 0;
        if (sp >= 0) wok = WriteProcessMemory(hp, (void*)(uintptr_t)va, patch, plen, &wr) ? 1 : 0;
        if (sp >= 0) { unsigned long post = 0; prot(hp, &pv, &psz, oldp ? oldp : PAGE_EXECUTE_READ, &post); }
        SIZE_T g2 = 0;
        ReadProcessMemory(hp, (LPCVOID)(uintptr_t)va, after, plen, &g2);
        printf("V124 WPATCH write_ok=%d escrito=%llu depois:", wok, (unsigned long long)wr);
        for (int i = 0; i < plen; i++) printf(" %02X", after[i]);
        int same = (memcmp(after, patch, plen) == 0) ? 1 : 0;
        printf("\nV124 WPATCH aplicado=%d alive_after=%d\n", same, v123_alive(pid, NULL));
        CloseHandle(hp);
        return same ? 0 : 28;
    }

    // ================================================================ MODO veh-control (v1.27)
    // Controle NEGATIVO do VEH: instala o handler e provoca um AV controlado (mov rax,0xDEAD0000;
    // mov rax,[rax]) para PROVAR que a captura grava codigo/RIP/RSP/TID/ts na secao compartilhada.
    if (!strcmp(mode, "veh-control")) {
        V127Shm sh;
        if (!v127_shm_prepare(&sh, hp)) { CloseHandle(hp); return 30; }
        HMODULE k32v = GetModuleHandleA("kernel32.dll");
        FARPROC av = k32v ? GetProcAddress(k32v, "AddVectoredExceptionHandler") : NULL;
        FARPROC tk = k32v ? GetProcAddress(k32v, "GetTickCount64") : NULL;
        unsigned long long k32t = v123_module(mods, nmods, "kernel32.dll");
        unsigned long long fn_av = (av && k32t) ? k32t + ((unsigned long long)(uintptr_t)av - (unsigned long long)(uintptr_t)k32v) : 0;
        unsigned long long fn_tk = (tk && k32t) ? k32t + ((unsigned long long)(uintptr_t)tk - (unsigned long long)(uintptr_t)k32v) : 0;
        unsigned long long hcode = 0; int hsz = 0;
        if (!v127_veh_handler(hp, sh.remote, fn_tk, &hcode, &hsz)) { CloseHandle(hp); return 31; }
        // v1.32: VirtualAllocEx(hp, 8) falhava com err=5 (ACCESS_DENIED) e o stub escrevia no VA 0 ->
        // inst=0 -> return 32. O slot de retorno passa a ser um offset livre da secao JA mapeada
        // (handler em +0x200 por 140 B; marcador em +0x58; +0x400 esta' livre e a secao nasce zerada).
        unsigned long long slotva = (unsigned long long)sh.remote + 0x400;
        { unsigned long long z = 0; WriteProcessMemory(hp, (LPVOID)(uintptr_t)slotva, &z, 8, NULL); }
        unsigned long long ntbs = v127_nt_base(hp);
        static V123Cand cc[4];
        int ncc = v123_wait_candidates(pid, ntbs, cc, 4);
        printf("V127 VEH_INSTALL AddVectoredExceptionHandler=0x%llX cands=%d\n", fn_av, ncc);
        int inst = 0;
        for (int ci = 0; ci < ncc && ci < 3 && !inst; ci++) {
            if (v127_call_capture3(hp, cc[ci].tid, fn_av, 1, hcode, 0, slotva, cc[ci].rip, &sy)) {
                for (int w = 0; w < 20 && !inst; w++) {
                    unsigned long long rv = 0; Sleep(50);
                    if (ReadProcessMemory(hp, (LPCVOID)(uintptr_t)slotva, &rv, 8, NULL) && rv) {
                        printf("V127 VEH_INSTALLED handle=0x%llX ok=1\n", rv);
                        inst = 1;
                    }
                }
            }
        }
        if (!inst) { printf("V127 VEH_INSTALLED ok=0\n"); CloseHandle(hp); return 32; }
        // provoca o crash
        unsigned long long cstub = 0; int csz = 0;
        if (!v127_crash_stub(hp, cc[0].rip, &cstub, &csz)) { CloseHandle(hp); return 33; }
        unsigned long long orig = 0;
        int pok = v123_poke_full(hp, cc[0].tid, &sy, cstub, &orig);
        printf("V127 VEH_CTRL poke=%d tid=%lu stub=0x%llX\n", pok, cc[0].tid, cstub);
        unsigned long long mk_local = 0, mk_remote = 0;
        for (int w = 0; w < 60; w++) {
            Sleep(20);
            unsigned char* lb = (unsigned char*)sh.local;
            if (lb) { unsigned long long v = 0; memcpy(&v, lb + 0x58, 8); if (v) mk_local = v; }
            { unsigned long long v = 0; if (ReadProcessMemory(hp, (LPCVOID)(uintptr_t)(sh.remote + 0x58), &v, 8, NULL) && v) mk_remote = v; }
            if (!v123_alive(pid, NULL)) break;
        }
        printf("V127 VEH_SHARE marcador_local=0x%llX marcador_via_RPM=0x%llX (iguais=%d)\n",
               mk_local, mk_remote, (mk_local == mk_remote) ? 1 : 0);
        if (sh.local) {
            unsigned char* b = (unsigned char*)sh.local;
            printf("V127 VEH_DUMP local_base=%p bytes[0x50..0x68]:", sh.local);
            for (int i = 0x50; i < 0x68; i++) printf(" %02X", b[i]);
            printf("\n");
        }
        V127VehLog L; int got = v127_veh_read(&sh, &L);
        unsigned long long ntlo = v127_nt_base(hp), nthi = ntlo ? ntlo + 0x200000ULL : 0;
        { DWORD ecv = 0; int av = v123_alive(pid, &ecv);
  printf("V127 VEH_CTRL alive_after=%d exit=0x%lX leitura=%s handler_entrou=0x%llX\n",
         av, ecv, got ? "OK" : "LEITURA_INVALIDA", got ? L.entered : 0ULL); }
        if (got) v127_classify(&L, 0, 0, cstub, cstub + 0x1000, ntlo, nthi);
        else printf("V127 VEH_LOG AUSENTE (controle negativo NAO capturou: captura invalida)\n");
        CloseHandle(hp);
        return got ? 0 : 34;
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
        unsigned long long ntbase_t = v127_nt_base(hp);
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