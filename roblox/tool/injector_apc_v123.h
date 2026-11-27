// injector_apc_v123.h — v1.23: PEB_LDR walk + resolucao de EXPORTS no alvo (B), dispatch Win32k
// (NtUserMessageCall por syscall direto) com Event de sincronizacao (A), deteccao de crash e
// telemetria de CONTEXT. Tudo read-only exceto onde o modo pedir escrita.
//
// Incluir DEPOIS de injector_apc_poke_v119.h (usa resolve_ssn(), make_sys_stub(), SysStubs, module_base_in).
#ifndef HV_INJECTOR_APC_V123_H
#define HV_INJECTOR_APC_V123_H

#include <windows.h>
#include <stdio.h>
#include <string.h>

#define V123_MSG_D3D_BRIDGE 0x04D3u   // "D3D Bridge", como pedido pela spec

static int all_tids(DWORD, DWORD*, int);   // definido em injector_apc.cpp (mesma TU)

// ------------------------------------------------------------------------------------------
// 1) LEITURA no alvo em chunks (o protegido derruba RPM de 4 KB quando ha guard page no meio)
// ------------------------------------------------------------------------------------------
static int v123_read(HANDLE hp, unsigned long long addr, void* buf, size_t n) {
    unsigned char* p = (unsigned char*)buf;
    size_t done = 0;
    while (done < n) {
        size_t chunk = n - done;
        if (chunk > 512) chunk = 512;
        SIZE_T got = 0;
        if (!ReadProcessMemory(hp, (LPCVOID)(uintptr_t)(addr + done), p + done, chunk, &got)) return 0;
        if (got == 0) return 0;
        done += got;
        if (got < chunk) return 0;
    }
    return 1;
}

// ------------------------------------------------------------------------------------------
// 2) PEB -> PEB_LDR_DATA -> LIST_ENTRY (read-only; nada de Toolhelp para o resolver)
// ------------------------------------------------------------------------------------------
typedef LONG(WINAPI* pV123NtQIP)(HANDLE, ULONG, PVOID, ULONG, PULONG);

struct V123Mod {
    char     name[72];
    unsigned long long base;
    unsigned long long size;
};

static int v123_peb_modules(HANDLE hp, V123Mod* out, int max) {
    static pV123NtQIP qip = NULL;
    if (!qip) {
        HMODULE nt = GetModuleHandleA("ntdll.dll");
        qip = nt ? (pV123NtQIP)GetProcAddress(nt, "NtQueryInformationProcess") : NULL;
    }
    if (!qip) { printf("V123 PEB: NtQueryInformationProcess ausente\n"); return 0; }
    struct { ULONG_PTR ExitStatus; ULONG_PTR PebBase; ULONG_PTR AffinityMask; ULONG_PTR BasePriority;
             ULONG_PTR UniqueProcessId; ULONG_PTR InheritedFrom; } pbi;
    memset(&pbi, 0, sizeof(pbi));
    ULONG got = 0;
    LONG st = qip(hp, 0 /*ProcessBasicInformation*/, &pbi, (ULONG)sizeof(pbi), &got);
    printf("V123 PEB: NtQueryInformationProcess NTSTATUS=0x%08lX peb=0x%llX len=%lu\n",
           (unsigned long)st, (unsigned long long)pbi.PebBase, (unsigned long)got);
    if (st < 0 || !pbi.PebBase) return 0;
    unsigned long long ldr = 0;
    if (!v123_read(hp, pbi.PebBase + 0x18, &ldr, 8) || !ldr) { printf("V123 PEB: Ldr ilegivel\n"); return 0; }
    unsigned long long head = ldr + 0x10;   // PEB_LDR_DATA.InLoadOrderModuleList
    unsigned long long cur = 0;
    if (!v123_read(hp, head, &cur, 8) || !cur) { printf("V123 PEB: lista vazia/ilegivel\n"); return 0; }
    int n = 0, guard = 0;
    while (cur && cur != head && n < max && guard++ < 512) {
        unsigned char ent[0x80];
        if (!v123_read(hp, cur, ent, sizeof(ent))) break;
        unsigned long long base = 0, size = 0;
        unsigned short nlen = 0;
        unsigned long long nbuf = 0;
        memcpy(&base, ent + 0x30, 8);
        memcpy(&size, ent + 0x40, 8);
        memcpy(&nlen, ent + 0x58, 2);
        memcpy(&nbuf, ent + 0x60, 8);
        if (base && nlen && nlen < 64 && nbuf) {
            wchar_t wname[64];
            memset(wname, 0, sizeof(wname));
            if (v123_read(hp, nbuf, wname, nlen)) {
                wname[nlen / 2 < 63 ? nlen / 2 : 63] = 0;
                out[n].base = base; out[n].size = size;
                WideCharToMultiByte(CP_ACP, 0, wname, -1, out[n].name, sizeof(out[n].name) - 1, NULL, NULL);
                n++;
            }
        }
        unsigned long long next = 0;
        if (!v123_read(hp, cur, &next, 8)) break;
        cur = next;
    }
    return n;
}

static unsigned long long v123_module(const V123Mod* mods, int n, const char* name) {
    for (int i = 0; i < n; i++) if (!_stricmp(mods[i].name, name)) return mods[i].base;
    return 0;
}
static unsigned long long v123_module_size(const V123Mod* mods, int n, const char* name) {
    for (int i = 0; i < n; i++) if (!_stricmp(mods[i].name, name)) return mods[i].size;
    return 0;
}

// ------------------------------------------------------------------------------------------
// 3) IMAGE_EXPORT_DIRECTORY -> VA de um export (com suporte a forwarder)
// ------------------------------------------------------------------------------------------
static unsigned long long v123_export(HANDLE hp, unsigned long long base, const char* name,
                                      char* fwd, size_t fwdsz) {
    if (fwd && fwdsz) fwd[0] = 0;
    if (!base) return 0;
    unsigned char dos[0x40];
    if (!v123_read(hp, base, dos, sizeof(dos))) return 0;
    if (dos[0] != 'M' || dos[1] != 'Z') return 0;
    unsigned int lfanew = 0; memcpy(&lfanew, dos + 0x3C, 4);
    unsigned char nt[0x18 + 0x70 + 8];
    if (!v123_read(hp, base + lfanew, nt, sizeof(nt))) return 0;
    if (nt[0] != 'P' || nt[1] != 'E') return 0;
    unsigned int exp_rva = 0, exp_size = 0;
    memcpy(&exp_rva,  nt + 0x18 + 0x70 + 0, 4);
    memcpy(&exp_size, nt + 0x18 + 0x70 + 4, 4);
    if (!exp_rva) return 0;
    unsigned long long ed = base + exp_rva;
    unsigned char dir[40];
    if (!v123_read(hp, ed, dir, sizeof(dir))) return 0;
    unsigned int nfunc = 0, nnames = 0, aof = 0, aon = 0, aoo = 0;
    memcpy(&nfunc,  dir + 0x14, 4);
    memcpy(&nnames, dir + 0x18, 4);
    memcpy(&aof,    dir + 0x1C, 4);
    memcpy(&aon,    dir + 0x20, 4);
    memcpy(&aoo,    dir + 0x24, 4);
    if (!nnames || nnames > 8192 || !aon || !aoo || !aof) return 0;
    for (unsigned int i = 0; i < nnames; i++) {
        unsigned int name_rva = 0;
        if (!v123_read(hp, base + aon + (unsigned long long)i * 4, &name_rva, 4) || !name_rva) continue;
        char nm[128];
        memset(nm, 0, sizeof(nm));
        if (!v123_read(hp, base + name_rva, nm, sizeof(nm) - 1)) continue;
        if (strcmp(nm, name)) continue;
        unsigned short ord = 0;
        if (!v123_read(hp, base + aoo + (unsigned long long)i * 2, &ord, 2)) return 0;
        if (ord >= nfunc) return 0;
        unsigned int fn_rva = 0;
        if (!v123_read(hp, base + aof + (unsigned long long)ord * 4, &fn_rva, 4)) return 0;
        if (!fn_rva) return 0;
        if (fn_rva >= exp_rva && fn_rva < exp_rva + exp_size) {   // forwarder
            if (fwd && fwdsz) {
                memset(fwd, 0, fwdsz);
                v123_read(hp, base + fn_rva, fwd, fwdsz - 1);
            }
            return 0;
        }
        return base + fn_rva;
    }
    return 0;
}

// ------------------------------------------------------------------------------------------
// 4) Assinaturas exatas de render (B): d3d11!Present, vulkan-1!vkQueueSubmit/vkQueuePresentKHR
//    NOTA MEDIDA: ID3D12CommandQueue::Present NAO e' export de d3d12.dll (e' metodo de interface,
//    so' alcancavel por vtable). Aqui se resolve d3d12!D3D12CreateDevice (export real) e se
//    documenta a ausencia de Present na tabela (log explicito, sem inventar simbolo).
// ------------------------------------------------------------------------------------------
struct V123Sigs {
    unsigned long long d3d11_present;
    unsigned long long d3d12_createdevice;
    unsigned long long vk_queue_submit;
    unsigned long long vk_queue_present;
    int d3d12_present_exported;   // 0 medido
    unsigned long long d3d11_createdevice;   // CONTROLE POSITIVO: prova que o resolver le o .edata da d3d11
    unsigned long long dxgi_factory;         // CONTROLE POSITIVO: dxgi!CreateDXGIFactory*
    unsigned long long dxgi_present;         // CONTROLE NEGATIVO: Present tambem NAO e' export da dxgi
    unsigned long long dxgi_base, dxgi_end;  // faixa real do render (Present roda DENTRO da dxgi)
};

static void v123_resolve_sigs(HANDLE hp, const V123Mod* mods, int n, V123Sigs* s) {
    memset(s, 0, sizeof(*s));
    unsigned long long d3d12_present_va = 0;   // medido: NAO existe como export (metodo de interface)
    struct { const char* mod; const char* fn; unsigned long long* out; } tab[] = {
        { "d3d11.dll",    "Present",            &s->d3d11_present },
        { "d3d11.dll",    "D3D11CreateDevice",  &s->d3d11_createdevice },
        { "dxgi.dll",     "CreateDXGIFactory1", &s->dxgi_factory },
        { "dxgi.dll",     "Present",            &s->dxgi_present },
        { "d3d12.dll",    "D3D12CreateDevice",  &s->d3d12_createdevice },
        { "vulkan-1.dll", "vkQueueSubmit",      &s->vk_queue_submit },
        { "vulkan-1.dll", "vkQueuePresentKHR",  &s->vk_queue_present },
        // pedido da spec: "ID3D12CommandQueue::Present" como export. Resolve pelo NOME MANGLED/plano
        // e loga MISSING se nao existir (e' o esperado: metodo de interface nao vai para .edata).
        { "d3d12.dll",    "Present",            &d3d12_present_va },
    };
    for (int i = 0; i < 8; i++) {
        char fwd[128];
        unsigned long long base = v123_module(mods, n, tab[i].mod);
        unsigned long long va = base ? v123_export(hp, base, tab[i].fn, fwd, sizeof(fwd)) : 0;
        printf("V123 EXPORT %s!%s base=0x%llX va=0x%llX%s%s%s\n",
               tab[i].mod, tab[i].fn, base, va,
               va ? "" : " (MISSING",
               va ? "" : (base ? (fwd[0] ? ", forwarder=" : ", nao esta em .edata") : ", modulo ausente"),
               va ? ")" : ")");
        *tab[i].out = va;
    }
    s->d3d12_present_exported = (d3d12_present_va != 0);
    s->dxgi_base = v123_module(mods, n, "dxgi.dll");
    s->dxgi_end  = s->dxgi_base ? s->dxgi_base + v123_module_size(mods, n, "dxgi.dll") : 0;
    printf("V123 SIGS d3d11!Present=0x%llX d3d12!D3D12CreateDevice=0x%llX vulkan!vkQueueSubmit=0x%llX "
           "vulkan!vkQueuePresentKHR=0x%llX d3d12_queue_present_export=%d\n",
           s->d3d11_present, s->d3d12_createdevice, s->vk_queue_submit, s->vk_queue_present,
           s->d3d12_present_exported);
    printf("V123 SIGS2 d3d11!D3D11CreateDevice=0x%llX dxgi!CreateDXGIFactory1=0x%llX dxgi!Present=0x%llX "
           "dxgi_range=[0x%llX,0x%llX)\n",
           s->d3d11_createdevice, s->dxgi_factory, s->dxgi_present, s->dxgi_base, s->dxgi_end);
}

// ------------------------------------------------------------------------------------------
// 5) SCORE com assinatura EXATA (retorno para o export resolved) — 10/10 = match exato
// ------------------------------------------------------------------------------------------
static int v123_score_exact(HANDLE hp, DWORD tid, const V123Sigs* s, unsigned long long* rip_out,
                            char* sigs, size_t sigsz) {
    HANDLE ht = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, tid);
    if (!ht) return -1;
    if (SuspendThread(ht) == (DWORD)-1) { CloseHandle(ht); return -1; }
    CONTEXT ctx; memset(&ctx, 0, sizeof(ctx)); ctx.ContextFlags = CONTEXT_CONTROL;
    int score = 0; sigs[0] = 0;
    if (GetThreadContext(ht, &ctx)) {
        unsigned long long rip = (unsigned long long)ctx.Rip;
        unsigned long long rsp = (unsigned long long)ctx.Rsp;
        if (rip_out) *rip_out = rip;
        unsigned char st[4096]; SIZE_T got = 0;
        for (int ck = 0; rsp && ck < 8; ck++) {
            SIZE_T g2 = 0;
            if (ReadProcessMemory(hp, (LPCVOID)(uintptr_t)(rsp + (unsigned long long)ck * 512),
                                  st + ck * 512, 512, &g2)) {
                got += g2;
                if (g2 < 512) break;
            } else break;
        }
        if (got >= 16) {
            int dxgi = 0;
            for (SIZE_T i = 0; i + 8 <= got; i += 8) {
                unsigned long long v = 0; memcpy(&v, st + i, 8);
                if (!v) continue;
                if (s->d3d11_present && v == s->d3d11_present)  { score = 10; strncat_s(sigs, sigsz, "Present!10,", _TRUNCATE); }
                if (s->vk_queue_submit && v == s->vk_queue_submit) { score = 10; strncat_s(sigs, sigsz, "vkQueueSubmit!10,", _TRUNCATE); }
                if (s->vk_queue_present && v == s->vk_queue_present) { score = 10; strncat_s(sigs, sigsz, "vkQueuePresent!10,", _TRUNCATE); }
                if (s->dxgi_base && v >= s->dxgi_base && v < s->dxgi_end && !dxgi) {
                    dxgi = 1;
                    if (score < 8) score = 8;
                    strncat_s(sigs, sigsz, "DXGI-range!8,", _TRUNCATE);
                }
            }
        } else strncat_s(sigs, sigsz, "sem-leitura-de-pilha,", _TRUNCATE);
    }
    ResumeThread(ht);
    CloseHandle(ht);
    return score;
}

// ------------------------------------------------------------------------------------------
// 6) HWND do alvo (o dispatch Win32k SO' faz sentido com uma janela real: ntdll o exige)
// ------------------------------------------------------------------------------------------
static DWORD g_v123_pid = 0;
static HWND  g_v123_hwnd = NULL;
static int   g_v123_hits = 0;
static BOOL CALLBACK v123_enum_proc(HWND h, LPARAM lp) {
    (void)lp;
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    if (pid != g_v123_pid) return TRUE;
    g_v123_hits++;
    if (!IsWindowVisible(h)) return TRUE;
    if (!GetWindow(h, GW_OWNER)) { if (!g_v123_hwnd) g_v123_hwnd = h; }
    return TRUE;
}
static HWND v123_find_window(DWORD pid) {
    g_v123_pid = pid; g_v123_hwnd = NULL; g_v123_hits = 0;
    EnumWindows(v123_enum_proc, 0);
    char cls[128] = "";
    if (g_v123_hwnd) GetClassNameA(g_v123_hwnd, cls, sizeof(cls) - 1);
    printf("V123 WINDOW hwnd=0x%p class=[%s] janelas_do_pid=%d\n", (void*)g_v123_hwnd, cls, g_v123_hits);
    return g_v123_hwnd;
}

// ------------------------------------------------------------------------------------------
// 7) STUB remoto: LoadLibraryA(path) -> NtSetEvent(event) -> ret   (syscall direto, < 64 B)
// ------------------------------------------------------------------------------------------
struct V123Stub {
    unsigned long long code_va;   // stub principal
    unsigned long long sc_va;     // thunk de syscall (mov r10,rcx ; mov eax,ssn ; syscall ; ret)
    unsigned long long buf_va;    // bloco remoto inteiro (uma VirtualAllocEx)
    int size;
};

static int v123_stub_build(HANDLE hp, unsigned long long loadlib, unsigned long ssn_setevent,
                           unsigned long long remote_path, unsigned long long event_handle,
                           V123Stub* out) {
    memset(out, 0, sizeof(*out));
    SIZE_T total = 0x1000;
    void* block = VirtualAllocEx(hp, NULL, total, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!block) { printf("V123 STUB_FAIL: VirtualAllocEx err=%lu\n", GetLastError()); return 0; }
    unsigned long long base = (unsigned long long)(uintptr_t)block;
    unsigned long long sc   = base + 0x100;
    unsigned long long code = base + 0x200;

    unsigned char thunk[16]; int t = 0;
    thunk[t++] = 0x4C; thunk[t++] = 0x8B; thunk[t++] = 0xD1;            // mov r10, rcx
    thunk[t++] = 0xB8; memcpy(thunk + t, &ssn_setevent, 4); t += 4;     // mov eax, ssn
    thunk[t++] = 0x0F; thunk[t++] = 0x05;                              // syscall
    thunk[t++] = 0xC3;                                                 // ret

    unsigned char c[64]; int k = 0;
    c[k++] = 0x48; c[k++] = 0x83; c[k++] = 0xEC; c[k++] = 0x28;        // sub rsp,0x28
    c[k++] = 0x48; c[k++] = 0xB9; memcpy(c + k, &remote_path, 8); k += 8;   // mov rcx, path
    c[k++] = 0x48; c[k++] = 0xB8; memcpy(c + k, &loadlib, 8); k += 8;       // mov rax, LoadLibraryA
    c[k++] = 0xFF; c[k++] = 0xD0;                                      // call rax
    c[k++] = 0x48; c[k++] = 0xB8; memcpy(c + k, &sc, 8); k += 8;       // mov rax, thunk
    c[k++] = 0x48; c[k++] = 0xB9; memcpy(c + k, &event_handle, 8); k += 8;  // mov rcx, event
    c[k++] = 0xFF; c[k++] = 0xD0;                                      // call rax (NtSetEvent)
    c[k++] = 0x48; c[k++] = 0x83; c[k++] = 0xC4; c[k++] = 0x28;        // add rsp,0x28
    c[k++] = 0xC3;                                                     // ret

    if (!WriteProcessMemory(hp, (void*)(uintptr_t)sc, thunk, t, NULL) ||
        !WriteProcessMemory(hp, (void*)(uintptr_t)code, c, k, NULL)) {
        printf("V123 STUB_FAIL: WriteProcessMemory err=%lu\n", GetLastError());
        VirtualFreeEx(hp, block, 0, MEM_RELEASE);
        return 0;
    }
    out->buf_va = base; out->sc_va = sc; out->code_va = code; out->size = k;
    printf("V123 STUB code=0x%llX (%d B) thunk=0x%llX path=0x%llX event=0x%llX ssn_setevent=0x%lX\n",
           code, k, sc, remote_path, event_handle, ssn_setevent);
    return 1;
}

// ------------------------------------------------------------------------------------------
// 8) Crash / liveness do alvo
// ------------------------------------------------------------------------------------------
static int v123_alive(DWORD pid, DWORD* exit_code) {
    HANDLE hp = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!hp) { if (exit_code) *exit_code = 0xFFFFFFFF; return 0; }
    DWORD code = 0;
    int alive = GetExitCodeProcess(hp, &code) && code == STILL_ACTIVE;
    CloseHandle(hp);
    if (exit_code) *exit_code = alive ? 0 : code;
    return alive;
}

// ------------------------------------------------------------------------------------------
// 9) CONTEXT round-trip: antes -> set -> readback (telemetria exata do pedido)
// ------------------------------------------------------------------------------------------
static void v123_context_roundtrip(HANDLE hp, DWORD tid, unsigned long long target_va, SysStubs* sy) {
    (void)hp;
    HANDLE ht = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_SET_CONTEXT |
                           THREAD_QUERY_INFORMATION, FALSE, tid);
    if (!ht) { printf("V123 CONTEXT: OpenThread err=%lu\n", GetLastError()); return; }
    unsigned long prev = 0;
    LONG st = sy->suspend(ht, &prev);
    if (st < 0) { printf("V123 CONTEXT: NtSuspendThread 0x%08lX\n", (unsigned long)st); CloseHandle(ht); return; }
    // v1.23b: CONTEXT INTEGRAL (era CONTROL + Rip, o padrao malformado que corrompia a thread:
    // Rsp/SegCs/SegSs zerados -> cs=0x23, rsp=0, Rip truncado no readback seguinte)
    CONTEXT base; memset(&base, 0, sizeof(base));
    base.ContextFlags = CONTEXT_ALL;
    int g0 = GetThreadContext(ht, &base) ? 1 : 0;
    CONTEXT nc; memcpy(&nc, &base, sizeof(nc));
    nc.ContextFlags = CONTEXT_ALL;
    nc.Rip = (DWORD64)target_va;
    LONG s1 = sy->setctx(ht, &nc);
    CONTEXT c1; memset(&c1, 0, sizeof(c1)); c1.ContextFlags = CONTEXT_ALL;
    LONG g1 = sy->getctx(ht, &c1);
    printf("V123 CONTEXT tid=%lu before=0x%llX (get=%d) set=0x%llX (setctx=0x%08lX) "
           "readback=0x%llX (getctx=0x%08lX) match=%d cs=0x%lX rsp=0x%llX\n",
           tid, (unsigned long long)base.Rip, g0, target_va, (unsigned long)s1,
           (unsigned long long)c1.Rip, (unsigned long)g1,
           ((unsigned long long)c1.Rip == target_va) ? 1 : 0,
           (unsigned long)c1.SegCs, (unsigned long long)c1.Rsp);
    // restaura o contexto INTEGRAL: nenhum campo de controle fica zerado
    CONTEXT rc; memcpy(&rc, &base, sizeof(rc));
    rc.ContextFlags = CONTEXT_ALL;
    LONG s2 = sy->setctx(ht, &rc);
    printf("V123 CONTEXT restore setctx=0x%08lX\n", (unsigned long)s2);
    unsigned long p2 = 0;
    sy->resume(ht, &p2);
    CloseHandle(ht);
}

// NtUserMessageCall: HWND, msg, wParam, lParam, ULONG_PTR* result, DWORD fnid, DWORD ansi
typedef LONG(NTAPI* pV123NtUserMessageCall)(HWND, UINT, WPARAM, LPARAM, ULONG_PTR*, DWORD, DWORD);

// ------------------------------------------------------------------------------------------
// 10) STUB DE EXECUCAO (v1.23): preserva registradores volateis, chama NtSetEvent pelo thunk de
// syscall e DEVOLVE o controle para o Rip original. stage1 (sem LoadLibrary) = 62 B, stage2 = 74 B.
// ------------------------------------------------------------------------------------------
struct V123ExecStub {
    unsigned long long buf_va;    // bloco remoto
    unsigned long long code_va;   // stub
    unsigned long long thunk_va;  // thunk syscall NtSetEvent
    unsigned long long ret_va;    // slot com o HMODULE devolvido por LoadLibraryA (stage2)
    unsigned long long err_va;    // slot com o LastError do alvo (stage2)
    int size;
};

static int v123_exec_stub(HANDLE hp, unsigned long ssn_setevent, unsigned long long loadlib,
                          unsigned long long path_va, unsigned long long event_handle,
                          unsigned long long orig_rip, int stage2, V123ExecStub* out) {
    memset(out, 0, sizeof(*out));
    void* block = VirtualAllocEx(hp, NULL, 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!block) { printf("V123 EXEC_FAIL: VirtualAllocEx err=%lu\n", GetLastError()); return 0; }
    unsigned long long base = (unsigned long long)(uintptr_t)block;
    unsigned long long thunk = base + 0x100;
    unsigned long long code = base + 0x200;
    unsigned long long ret_slot = base + 0x300;
    unsigned long long err_slot = base + 0x308;

    unsigned char t[16]; int ti = 0;
    t[ti++] = 0x4C; t[ti++] = 0x8B; t[ti++] = 0xD1;
    t[ti++] = 0xB8; memcpy(t + ti, &ssn_setevent, 4); ti += 4;
    t[ti++] = 0x0F; t[ti++] = 0x05;
    t[ti++] = 0xC3;

    unsigned char c[128]; int k = 0;
    c[k++] = 0x50; c[k++] = 0x51; c[k++] = 0x52;                       // push rax,rcx,rdx
    c[k++] = 0x41; c[k++] = 0x50; c[k++] = 0x41; c[k++] = 0x51;        // push r8,r9
    c[k++] = 0x48; c[k++] = 0x83; c[k++] = 0xEC; c[k++] = 0x20;        // sub rsp,0x20
    if (stage2) {
        c[k++] = 0x48; c[k++] = 0xB9; memcpy(c + k, &path_va, 8); k += 8;   // mov rcx,path
        c[k++] = 0x48; c[k++] = 0xB8; memcpy(c + k, &loadlib, 8); k += 8;   // mov rax,LoadLibraryA
        c[k++] = 0xFF; c[k++] = 0xD0;                                       // call rax
        // captura DIAGNOSTICA: HMODULE (rax) e LastError do alvo (TEB+0x68)
        c[k++] = 0x49; c[k++] = 0x89; c[k++] = 0xC2;                        // mov r10, rax
        c[k++] = 0x65; c[k++] = 0x48; c[k++] = 0x8B; c[k++] = 0x14; c[k++] = 0x25;
        c[k++] = 0x30; c[k++] = 0x00; c[k++] = 0x00; c[k++] = 0x00;         // mov rdx, gs:[0x30]
        c[k++] = 0x8B; c[k++] = 0x82; c[k++] = 0x68; c[k++] = 0x00; c[k++] = 0x00; c[k++] = 0x00; // mov eax,[rdx+0x68]
        c[k++] = 0x48; c[k++] = 0xA3; memcpy(c + k, &err_slot, 8); k += 8;  // mov [err], rax
        c[k++] = 0x4C; c[k++] = 0x89; c[k++] = 0xD0;                        // mov rax, r10
        c[k++] = 0x48; c[k++] = 0xA3; memcpy(c + k, &ret_slot, 8); k += 8;  // mov [ret], rax
    }
    c[k++] = 0x48; c[k++] = 0xB9; memcpy(c + k, &event_handle, 8); k += 8;  // mov rcx,event
    c[k++] = 0x48; c[k++] = 0xB8; memcpy(c + k, &thunk, 8); k += 8;         // mov rax,thunk
    c[k++] = 0xFF; c[k++] = 0xD0;                                           // call rax
    c[k++] = 0x48; c[k++] = 0x83; c[k++] = 0xC4; c[k++] = 0x20;             // add rsp,0x20
    c[k++] = 0x41; c[k++] = 0x59; c[k++] = 0x41; c[k++] = 0x58;             // pop r9,r8
    c[k++] = 0x5A; c[k++] = 0x59; c[k++] = 0x58;                            // pop rdx,rcx,rax
    c[k++] = 0x48; c[k++] = 0xB8; memcpy(c + k, &orig_rip, 8); k += 8;      // mov rax,orig_rip
    c[k++] = 0xFF; c[k++] = 0xE0;                                           // jmp rax

    if (!WriteProcessMemory(hp, (void*)(uintptr_t)thunk, t, ti, NULL) ||
        !WriteProcessMemory(hp, (void*)(uintptr_t)code, c, k, NULL)) {
        printf("V123 EXEC_FAIL: WriteProcessMemory err=%lu\n", GetLastError());
        VirtualFreeEx(hp, block, 0, MEM_RELEASE);
        return 0;
    }
    out->buf_va = base; out->code_va = code; out->thunk_va = thunk; out->size = k;
    out->ret_va = ret_slot; out->err_va = err_slot;
    printf("V123 EXEC_STUB stage=%d code=0x%llX (%d B) thunk=0x%llX event=0x%llX orig_rip=0x%llX\n",
           stage2 ? 2 : 1, code, k, thunk, event_handle, orig_rip);
    return 1;
}

// POKE CORRETO: CONTEXT COMPLETO (o get integral) com Rip trocado. Devolve o Rip anterior.
// MEDIDO (v1.23): CONTEXT completo aceita Rip de 64 bits exato no cliente (readback == set).
static int v123_poke_full(HANDLE hp, DWORD tid, SysStubs* sy, unsigned long long target_rip,
                          unsigned long long* orig_out) {
    HANDLE ht = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_SET_CONTEXT |
                           THREAD_QUERY_INFORMATION, FALSE, tid);
    if (!ht) { printf("V123 POKE_FAIL: OpenThread err=%lu\n", GetLastError()); return 0; }
    unsigned long prev = 0;
    if (sy->suspend(ht, &prev) < 0) { printf("V123 POKE_FAIL: suspend\n"); CloseHandle(ht); return 0; }
    CONTEXT base; memset(&base, 0, sizeof(base));
    base.ContextFlags = CONTEXT_ALL;
    if (!GetThreadContext(ht, &base)) {
        printf("V123 POKE_FAIL: GetThreadContext err=%lu\n", GetLastError());
        unsigned long p = 0; sy->resume(ht, &p); CloseHandle(ht); return 0;
    }
    if (orig_out) *orig_out = (unsigned long long)base.Rip;
    CONTEXT nc; memcpy(&nc, &base, sizeof(nc));
    nc.ContextFlags = CONTEXT_ALL;
    nc.Rip = (DWORD64)target_rip;
    LONG st = sy->setctx(ht, &nc);
    CONTEXT chk; memset(&chk, 0, sizeof(chk)); chk.ContextFlags = CONTEXT_ALL;
    GetThreadContext(ht, &chk);
    unsigned long p = 0;
    sy->resume(ht, &p);
    printf("V123 POKE tid=%lu rip_antes=0x%llX rip_pedido=0x%llX set=0x%08lX readback=0x%llX match=%d cs=0x%lX\n",
           tid, (unsigned long long)base.Rip, target_rip, (unsigned long)st,
           (unsigned long long)chk.Rip, (chk.Rip == (DWORD64)target_rip) ? 1 : 0,
           (unsigned long)chk.SegCs);
    CloseHandle(ht);
    return (chk.Rip == (DWORD64)target_rip) ? 1 : 0;
}

// Escolhe a melhor thread para hijack: Rip dentro de uma espera da ntdll (mais seguro que qualquer
// outra), ou a de maior score de render.
static DWORD v123_pick_thread(HANDLE hp, DWORD pid, const V123Sigs* sigs, unsigned long long nt_base,
                              unsigned long long* rip_out, char* why, size_t whysz) {
    static DWORD tids[256];
    int n = all_tids(pid, tids, 256);
    DWORD best = 0; int best_score = -1; unsigned long long best_rip = 0;
    for (int i = 0; i < n; i++) {
        HANDLE ht = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, tids[i]);
        if (!ht) continue;
        if (SuspendThread(ht) == (DWORD)-1) { CloseHandle(ht); continue; }
        CONTEXT c; memset(&c, 0, sizeof(c)); c.ContextFlags = CONTEXT_CONTROL;
        int ok = GetThreadContext(ht, &c) ? 1 : 0;
        ResumeThread(ht);
        CloseHandle(ht);
        if (!ok) continue;
        unsigned long long rip = (unsigned long long)c.Rip;
        int sc = 0; const char* w = NULL;
        if (rip_in_wait(rip, nt_base, &w)) { sc = 50; }
        else {
            char sg[160] = "";
            unsigned long long r2 = 0;
            int s2 = v123_score_exact(hp, tids[i], sigs, &r2, sg, sizeof(sg));
            sc = s2 > 0 ? s2 : 0;
        }
        if (sc > best_score) { best_score = sc; best = tids[i]; best_rip = rip; }
    }
    if (why && whysz) snprintf(why, whysz, "threads=%d score=%d", n, best_score);
    if (rip_out) *rip_out = best_rip;
    return best;
}

// ------------------------------------------------------------------------------------------
// 11) DESPERTAR a thread depois do poke (MEDIDO v1.23 no cliente: o write pega, mas a thread
// parada numa espera infinita nao executa ate voltar do kernel). NtAlertThread + PostThreadMessage
// quebram a espera; se em 800 ms o stub nao rodar, o Rip e' RESTAURADO (nada fica apontando para
// memoria que vamos liberar).
// ------------------------------------------------------------------------------------------
static int v123_wait_rank(const char* fn) {
    if (!fn) return 0;
    if (!strcmp(fn, "NtUserGetMessage")) return 1;          // acorda com qualquer mensagem
    if (!strcmp(fn, "NtUserPeekMessage")) return 1;
    if (!strcmp(fn, "NtDelayExecution")) return 2;          // timeout curto
    if (!strcmp(fn, "NtWaitForWorkViaWorkerFactory")) return 3;
    if (!strcmp(fn, "NtWaitForMultipleObjects")) return 4;
    if (!strcmp(fn, "NtWaitForSingleObject")) return 5;
    return 6;
}

struct V123Cand { DWORD tid; unsigned long long rip; const char* fn; int rank; };

static int v123_wait_candidates(DWORD pid, unsigned long long nt_base, V123Cand* out, int max) {
    static DWORD tids[256];
    int n = all_tids(pid, tids, 256);
    int c = 0;
    for (int i = 0; i < n && c < max; i++) {
        HANDLE ht = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, tids[i]);
        if (!ht) continue;
        if (SuspendThread(ht) == (DWORD)-1) { CloseHandle(ht); continue; }
        CONTEXT cx; memset(&cx, 0, sizeof(cx)); cx.ContextFlags = CONTEXT_CONTROL;
        int ok = GetThreadContext(ht, &cx) ? 1 : 0;
        ResumeThread(ht);
        CloseHandle(ht);
        if (!ok) continue;
        unsigned long long rip = (unsigned long long)cx.Rip;
        const char* wf = NULL;
        if (!rip_in_wait(rip, nt_base, &wf)) continue;
        out[c].tid = tids[i]; out[c].rip = rip; out[c].fn = wf; out[c].rank = v123_wait_rank(wf);
        c++;
    }
    // insertion sort por rank (lista pequena)
    for (int i = 1; i < c; i++) {
        V123Cand k = out[i]; int j = i - 1;
        while (j >= 0 && out[j].rank > k.rank) { out[j + 1] = out[j]; j--; }
        out[j + 1] = k;
    }
    return c;
}

static int v123_restore_rip(HANDLE hp, DWORD tid, SysStubs* sy, unsigned long long rip) {
    (void)hp;
    HANDLE ht = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_SET_CONTEXT |
                           THREAD_QUERY_INFORMATION, FALSE, tid);
    if (!ht) return 0;
    unsigned long prev = 0;
    if (sy->suspend(ht, &prev) < 0) { CloseHandle(ht); return 0; }
    CONTEXT c; memset(&c, 0, sizeof(c)); c.ContextFlags = CONTEXT_ALL;
    int ok = GetThreadContext(ht, &c) ? 1 : 0;
    if (ok) {
        c.ContextFlags = CONTEXT_ALL;
        c.Rip = (DWORD64)rip;
        ok = (sy->setctx(ht, &c) >= 0);
    }
    unsigned long p = 0;
    sy->resume(ht, &p);
    CloseHandle(ht);
    return ok;
}

#endif