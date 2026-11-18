// injector_apc_poke_v119.h — v1.19: heuristica de stack 4 KB + assinaturas extras (Vulkan/D3D12/entry do
// exe) + GHOST POKE via SYSCALL DIRETO (NtSetContextThread/NtGetContextThread/NtSuspend/NtResume),
// contornando o user-mode hooking que sanitizava o contexto (medido no v1.18: o readback do RIP voltava
// truncado, ex. 0xFFF10000 em vez de 0x1A7FFF10000). Substitui injector_apc_poke.h.
#ifndef HV_INJECTOR_APC_POKE_H
#define HV_INJECTOR_APC_POKE_H

// base de um modulo no alvo (Toolhelp) — usada pela heuristica de stack e pelo POKE
static unsigned long long module_base_in(DWORD pid, const char* dll) {
    HANDLE ms = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
    if (ms == INVALID_HANDLE_VALUE) return 0;
    MODULEENTRY32 me; me.dwSize = sizeof(me);
    unsigned long long base = 0;
    if (Module32First(ms, &me)) {
        do {
            if (!_stricmp(me.szModule, dll)) { base = (unsigned long long)(uintptr_t)me.modBaseAddr; break; }
        } while (Module32Next(ms, &me));
    }
    CloseHandle(ms);
    return base;
}

// ---------------------------------------------------------------------------------------------------
// 1) SYSCALL RESOLVER + STUBS  (mov r10, rcx ; mov eax, ssn ; syscall ; ret)
// ---------------------------------------------------------------------------------------------------
typedef LONG NTSTATUS;

static int resolve_ssn(PVOID fn, unsigned long* ssn) {
    unsigned char* p = (unsigned char*)fn;
    if (!p) return 0;
    for (int hop = 0; hop < 4; hop++) {
        if (p[0] == 0x4C && p[1] == 0x8B && p[2] == 0xD1 && p[3] == 0xB8) {   // mov r10,rcx; mov eax,ssn
            memcpy(ssn, p + 4, 4);
            return 1;
        }
        if (p[0] == 0xE9) {                                                   // jmp rel32 (desvio)
            int rel = 0; memcpy(&rel, p + 1, 4);
            p = p + 5 + rel;
            continue;
        }
        break;
    }
    return 0;
}

static void* make_sys_stub(unsigned long ssn) {
    unsigned char* m = (unsigned char*)VirtualAlloc(NULL, 64, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!m) return NULL;
    int i = 0;
    m[i++] = 0x4C; m[i++] = 0x8B; m[i++] = 0xD1;              // mov r10, rcx
    m[i++] = 0xB8; memcpy(m + i, &ssn, 4); i += 4;            // mov eax, <ssn>
    m[i++] = 0x0F; m[i++] = 0x05;                             // syscall
    m[i++] = 0xC3;                                            // ret
    return m;
}

typedef NTSTATUS(NTAPI* pNtSuspendThread)(HANDLE, unsigned long*);
typedef NTSTATUS(NTAPI* pNtResumeThread)(HANDLE, unsigned long*);
typedef NTSTATUS(NTAPI* pNtGetContextThread)(HANDLE, CONTEXT*);
typedef NTSTATUS(NTAPI* pNtSetContextThread)(HANDLE, CONTEXT*);
typedef NTSTATUS(NTAPI* pNtQueueApcThread)(HANDLE, PVOID, PVOID, PVOID, PVOID);

struct SysStubs {
    pNtSuspendThread    suspend;
    pNtResumeThread     resume;
    pNtGetContextThread getctx;
    pNtSetContextThread setctx;
    pNtQueueApcThread   queueapc;
    unsigned long ssn_suspend, ssn_resume, ssn_getctx, ssn_setctx, ssn_queueapc;
    int ok;
};

static int sys_stubs_init(SysStubs* s) {
    memset(s, 0, sizeof(*s));
    HMODULE nt = GetModuleHandleA("ntdll.dll");
    if (!nt) return 0;
    struct { const char* name; unsigned long* ssn; void** fn; } tab[] = {
        { "NtSuspendThread",    &s->ssn_suspend,  (void**)&s->suspend  },
        { "NtResumeThread",     &s->ssn_resume,   (void**)&s->resume   },
        { "NtGetContextThread", &s->ssn_getctx,   (void**)&s->getctx   },
        { "NtSetContextThread", &s->ssn_setctx,   (void**)&s->setctx   },
        { "NtQueueApcThread",   &s->ssn_queueapc, (void**)&s->queueapc },
    };
    int ok = 0;
    for (int i = 0; i < 5; i++) {
        PVOID fn = (PVOID)GetProcAddress(nt, tab[i].name);
        unsigned long ssn = 0;
        if (!fn || !resolve_ssn(fn, &ssn)) { printf("SYSCALL: %s NAO resolvido\n", tab[i].name); continue; }
        *tab[i].ssn = ssn;
        *tab[i].fn = make_sys_stub(ssn);
        if (*tab[i].fn) ok++;
        printf("SYSCALL: %s ssn=0x%lX stub=%p\n", tab[i].name, ssn, *tab[i].fn);
    }
    s->ok = (ok == 5);
    return s->ok;
}

// ---------------------------------------------------------------------------------------------------
// 2) HEURISTICA DE STACK: janela de 4 KB + assinaturas (Wait / d3d11+d3d12 / Vulkan / entry do exe)
// ---------------------------------------------------------------------------------------------------
static const char* kWaitFns[] = {
    "NtWaitForAlertByThread", "NtWaitForSingleObject", "NtWaitForMultipleObjects",
    "NtDelayExecution", "NtUserGetMessage", "NtUserPeekMessage", "NtWaitForWorkViaWorkerFactory", NULL
};

static int rip_in_wait(unsigned long long rip, unsigned long long nt_target_base, const char** which) {
    HMODULE ours = GetModuleHandleA("ntdll.dll");
    if (!ours || !nt_target_base) return 0;
    for (int i = 0; kWaitFns[i]; i++) {
        FARPROC f = GetProcAddress(ours, kWaitFns[i]);
        if (!f) continue;
        unsigned long long rva = (unsigned long long)(uintptr_t)f - (unsigned long long)(uintptr_t)ours;
        unsigned long long lo = nt_target_base + rva;
        if (rip >= lo && rip < lo + 0x400) { if (which) *which = kWaitFns[i]; return 1; }
    }
    return 0;
}

// entry point do executavel a partir do PE header (arquivo local; a imagem e' a mesma do alvo)
static unsigned long long pe_entry_va(const char* exe_path, unsigned long long base) {
    HANDLE f = CreateFileA(exe_path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) return 0;
    unsigned char hdr[0x400]; DWORD rd = 0;
    BOOL ok = ReadFile(f, hdr, sizeof(hdr), &rd, NULL);
    CloseHandle(f);
    if (!ok || rd < 0x200) return 0;
    if (hdr[0] != 'M' || hdr[1] != 'Z') return 0;
    unsigned int lfanew = 0; memcpy(&lfanew, hdr + 0x3C, 4);
    if (lfanew + 0x40 >= rd) return 0;
    if (hdr[lfanew] != 'P' || hdr[lfanew + 1] != 'E') return 0;
    unsigned int entry_rva = 0;
    memcpy(&entry_rva, hdr + lfanew + 0x18 + 0x10, 4);        // OptionalHeader.AddressOfEntryPoint
    return base ? (base + entry_rva) : 0;
}

struct ScoreCtx {
    unsigned long long nt_base;
    unsigned long long exe_base, exe_end, exe_entry;
    unsigned long long k32_base, k32_end;
    unsigned long long d3d11_base, d3d11_end;
    unsigned long long d3d12_base, d3d12_end;
    unsigned long long vk_base, vk_end;
};

// RIP em espera da ntdll +5 | d3d11/d3d12 na pilha +4 | Vulkan +4 | entry do exe na pilha +3 |
// retorno p/ o exe +2 | kernel32 +1. Janela de 4096 B.
static int thread_score(HANDLE hp, DWORD tid, const ScoreCtx* c, unsigned long long* rip_out, char* sigs, size_t sigsz) {
    HANDLE ht = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, tid);
    if (!ht) return -1;
    if (SuspendThread(ht) == (DWORD)-1) { CloseHandle(ht); return -1; }
    CONTEXT ctx; memset(&ctx, 0, sizeof(ctx)); ctx.ContextFlags = CONTEXT_CONTROL;
    int score = 0; sigs[0] = 0;
    if (GetThreadContext(ht, &ctx)) {
        unsigned long long rip = (unsigned long long)ctx.Rip;
        unsigned long long rsp = (unsigned long long)ctx.Rsp;
        if (rip_out) *rip_out = rip;
        const char* wf = NULL;
        if (rip_in_wait(rip, c->nt_base, &wf)) { score += 5; strncat_s(sigs, sigsz, "Wait,", _TRUNCATE); }
        unsigned char st[4096]; SIZE_T got = 0;
        // v1.19b: leitura em CHUNKS de 512 B. Ler 4 KB numa tacada falhava em 114/117 threads no cliente
        // protegido (pagina de guarda no meio derruba o ReadProcessMemory inteiro); em chunks o que da'
        // para ler e' aproveitado e a janela efetiva chega a 4096 B.
        if (rsp) {
            for (int ck = 0; ck < 8; ck++) {
                SIZE_T g2 = 0;
                if (ReadProcessMemory(hp, (LPCVOID)(uintptr_t)(rsp + (unsigned long long)ck * 512), st + ck * 512, 512, &g2)) {
                    got += g2;
                    if (g2 < 512) break;
                } else {
                    break;
                }
            }
        }
        if (got >= 16) {
            int dx = 0, ex = 0, k32 = 0, vk = 0, entry = 0;
            for (SIZE_T i = 0; i + 8 <= got; i += 8) {
                unsigned long long v = 0; memcpy(&v, st + i, 8);
                if (!v || v < 0x10000) continue;
                if ((c->d3d11_base && v >= c->d3d11_base && v < c->d3d11_end) ||
                    (c->d3d12_base && v >= c->d3d12_base && v < c->d3d12_end)) dx = 1;
                if (c->vk_base && v >= c->vk_base && v < c->vk_end) vk = 1;
                if (c->exe_base && v >= c->exe_base && v < c->exe_end) ex = 1;
                if (c->k32_base && v >= c->k32_base && v < c->k32_end) k32 = 1;
                if (c->exe_entry && v >= c->exe_entry && v < c->exe_entry + 0x200) entry = 1;
            }
            if (dx)    { score += 4; strncat_s(sigs, sigsz, "D3D,", _TRUNCATE); }
            if (vk)    { score += 4; strncat_s(sigs, sigsz, "Vulkan,", _TRUNCATE); }
            if (entry) { score += 3; strncat_s(sigs, sigsz, "ExeEntry,", _TRUNCATE); }
            if (ex)    { score += 2; strncat_s(sigs, sigsz, "Exe,", _TRUNCATE); }
            if (k32)   { score += 1; strncat_s(sigs, sigsz, "K32,", _TRUNCATE); }
        } else {
            strncat_s(sigs, sigsz, "sem-leitura-de-pilha,", _TRUNCATE);
        }
    }
    ResumeThread(ht);
    CloseHandle(ht);
    return score;
}

// ---------------------------------------------------------------------------------------------------
// 3) GHOST POKE — contexto escrito pelo SYSCALL direto (NtSetContextThread), nao por SetThreadContext
// ---------------------------------------------------------------------------------------------------
static int ghost_poke(HANDLE hp, DWORD tid, unsigned long long nt_test_alert, SysStubs* sy) {
    if (!sy || !sy->ok) { printf("GHOST_FAIL: stubs de syscall indisponiveis\n"); return 0; }
    HANDLE ht = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_SET_CONTEXT | THREAD_QUERY_INFORMATION,
                           FALSE, tid);
    if (!ht) { printf("GHOST_FAIL: OpenThread err=%lu\n", GetLastError()); return 0; }

    unsigned long prev = 0;
    NTSTATUS st = sy->suspend(ht, &prev);
    if (st < 0) { printf("GHOST_FAIL: NtSuspendThread NTSTATUS=0x%08lX\n", (unsigned long)st); CloseHandle(ht); return 0; }

    CONTEXT ctx; memset(&ctx, 0, sizeof(ctx)); ctx.ContextFlags = CONTEXT_CONTROL;
    st = sy->getctx(ht, &ctx);
    if (st < 0) { printf("GHOST_FAIL: NtGetContextThread NTSTATUS=0x%08lX\n", (unsigned long)st); sy->resume(ht, NULL); CloseHandle(ht); return 0; }
    unsigned long long rip0 = (unsigned long long)ctx.Rip, rsp0 = (unsigned long long)ctx.Rsp;

    void* stub = VirtualAllocEx(hp, NULL, 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!stub) { printf("GHOST_FAIL: VirtualAllocEx(stub) err=%lu\n", GetLastError()); sy->resume(ht, NULL); CloseHandle(ht); return 0; }
    unsigned char code[24];
    code[0] = 0x48; code[1] = 0xB8; memcpy(code + 2, &nt_test_alert, 8);
    code[10] = 0xFF; code[11] = 0xD0;
    code[12] = 0x48; code[13] = 0xB8; memcpy(code + 14, &rip0, 8);
    code[22] = 0xFF; code[23] = 0xE0;
    if (!WriteProcessMemory(hp, stub, code, 24, NULL)) {
        printf("GHOST_FAIL: WriteProcessMemory(stub) err=%lu\n", GetLastError()); sy->resume(ht, NULL); CloseHandle(ht); return 0;
    }
    printf("GHOST: tid=%lu rip_original=0x%llX rsp=0x%llX stub=0x%llX NtTestAlert=0x%llX (via syscall)\n",
           tid, rip0, rsp0, (unsigned long long)(uintptr_t)stub, nt_test_alert);

    CONTEXT nc; memset(&nc, 0, sizeof(nc)); nc.ContextFlags = CONTEXT_CONTROL;
    nc.Rip = (DWORD64)(uintptr_t)stub;
    st = sy->setctx(ht, &nc);
    printf("GHOST: NtSetContextThread NTSTATUS=0x%08lX\n", (unsigned long)st);
    if (st < 0) { sy->resume(ht, NULL); CloseHandle(ht); return 0; }

    CONTEXT chk; memset(&chk, 0, sizeof(chk)); chk.ContextFlags = CONTEXT_CONTROL;
    st = sy->getctx(ht, &chk);
    int good = (st >= 0) && ((unsigned long long)chk.Rip >= (unsigned long long)(uintptr_t)stub &&
                             (unsigned long long)chk.Rip < (unsigned long long)(uintptr_t)stub + 0x1000);
    if (st >= 0)
        printf("GHOST readback: rip=0x%llX %s (stub=0x%llX)\n", (unsigned long long)chk.Rip,
               good ? "== STUB (contexto NAO sanitizado)" : "(fora do stub: sanitizado ou ja executou)",
               (unsigned long long)(uintptr_t)stub);
    else
        printf("GHOST readback: NtGetContextThread NTSTATUS=0x%08lX\n", (unsigned long)st);

    if (!good) { nc.Rip = (DWORD64)rip0; sy->setctx(ht, &nc); }   // seguranca: nao deixar RIP no stub
    unsigned long prev2 = 0;
    sy->resume(ht, &prev2);
    CloseHandle(ht);
    return good;
}

#endif