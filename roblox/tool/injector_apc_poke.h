// injector_apc_poke.h — v1.17: POKE por SetThreadContext (incluido por injector_apc.cpp).
//
// Por que: o APC e' aceito (NTSTATUS=0x0) mas nunca entregue, porque as threads do cliente ficam em
// busy-wait no render loop e nao entram em espera alertable. Aqui suspendemos a thread, trocamos o RIP
// para um STUB nosso que chama ntdll!NtTestAlert (a primitiva que faz a thread processar a propria fila
// de APCs) e VOLTA para o RIP original — a thread nao morre e o LoadLibraryA do APC roda nela.
//
// stub (x64, 24 B):
//   48 B8 <NtTestAlert>    mov rax, imm64
//   FF D0                  call rax
//   48 B8 <rip_original>   mov rax, imm64
//   FF E0                  jmp rax
#ifndef HV_INJECTOR_APC_POKE_H
#define HV_INJECTOR_APC_POKE_H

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

// v1.18: identificacao de thread por HEURISTICA DE STACK. No v1.17 o poke cego (menor TID) matou o cliente;
// agora a escolha e' por evidencia: le' a pilha da thread (a partir do RSP) e pontua assinaturas.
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

// Pontuacao: RIP em espera da ntdll +5 | pilha com retorno p/ d3d11/d3d12 +4 | retorno p/ o exe +2 |
// retorno p/ kernel32 +1. Saida: score, rip atual e a lista de assinaturas (para o log do pedido).
static int thread_score(HANDLE hp, DWORD tid, unsigned long long nt_base, unsigned long long exe_base,
                        unsigned long long exe_end, unsigned long long k32_base, unsigned long long k32_end,
                        unsigned long long dx_base, unsigned long long dx_end,
                        unsigned long long* rip_out, char* sigs, size_t sigsz) {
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
        if (rip_in_wait(rip, nt_base, &wf)) { score += 5; strncat_s(sigs, sigsz, "Wait,", _TRUNCATE); }
        unsigned char st[512]; SIZE_T got = 0;
        if (rsp && ReadProcessMemory(hp, (LPCVOID)(uintptr_t)rsp, st, sizeof(st), &got) && got >= 16) {
            int dx = 0, ex = 0, k32 = 0;
            for (SIZE_T i = 0; i + 8 <= got; i += 8) {
                unsigned long long v = 0; memcpy(&v, st + i, 8);
                if (!v || v < 0x10000) continue;
                if (dx_base && v >= dx_base && v < dx_end) dx = 1;
                if (exe_base && v >= exe_base && v < exe_end) ex = 1;
                if (k32_base && v >= k32_base && v < k32_end) k32 = 1;
            }
            if (dx)  { score += 4; strncat_s(sigs, sigsz, "D3D,", _TRUNCATE); }
            if (ex)  { score += 2; strncat_s(sigs, sigsz, "Exe,", _TRUNCATE); }
            if (k32) { score += 1; strncat_s(sigs, sigsz, "K32,", _TRUNCATE); }
        } else {
            strncat_s(sigs, sigsz, "sem-leitura-de-pilha,", _TRUNCATE);
        }
    }
    ResumeThread(ht);
    CloseHandle(ht);
    return score;
}

static int poke_thread(HANDLE hp, DWORD tid, unsigned long long nt_test_alert) {
    HANDLE ht = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_SET_CONTEXT | THREAD_QUERY_INFORMATION,
                           FALSE, tid);
    if (!ht) { printf("POKE_FAIL: OpenThread err=%lu\n", GetLastError()); return 0; }
    if (SuspendThread(ht) == (DWORD)-1) { printf("POKE_FAIL: SuspendThread err=%lu\n", GetLastError()); CloseHandle(ht); return 0; }

    CONTEXT ctx; memset(&ctx, 0, sizeof(ctx)); ctx.ContextFlags = CONTEXT_CONTROL;
    if (!GetThreadContext(ht, &ctx)) {
        printf("POKE_FAIL: GetThreadContext err=%lu\n", GetLastError());
        ResumeThread(ht); CloseHandle(ht); return 0;
    }
    unsigned long long rip0 = (unsigned long long)ctx.Rip;
    unsigned long long rsp0 = (unsigned long long)ctx.Rsp;

    void* stub = VirtualAllocEx(hp, NULL, 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!stub) { printf("POKE_FAIL: VirtualAllocEx(stub) err=%lu\n", GetLastError()); ResumeThread(ht); CloseHandle(ht); return 0; }

    unsigned char code[24];
    code[0] = 0x48; code[1] = 0xB8; memcpy(code + 2, &nt_test_alert, 8);
    code[10] = 0xFF; code[11] = 0xD0;
    code[12] = 0x48; code[13] = 0xB8; memcpy(code + 14, &rip0, 8);
    code[22] = 0xFF; code[23] = 0xE0;
    if (!WriteProcessMemory(hp, stub, code, 24, NULL)) {
        printf("POKE_FAIL: WriteProcessMemory(stub) err=%lu\n", GetLastError());
        ResumeThread(ht); CloseHandle(ht); return 0;
    }
    printf("POKE: tid=%lu rip_original=0x%llX rsp=0x%llX stub=0x%llX NtTestAlert=0x%llX\n",
           tid, rip0, rsp0, (unsigned long long)(uintptr_t)stub, nt_test_alert);

    CONTEXT nc; memset(&nc, 0, sizeof(nc)); nc.ContextFlags = CONTEXT_CONTROL;
    nc.Rip = (DWORD64)(uintptr_t)stub;
    if (!SetThreadContext(ht, &nc)) {
        printf("POKE_FAIL: SetThreadContext err=%lu (o protetor recusa escrever o contexto)\n", GetLastError());
        ResumeThread(ht); CloseHandle(ht); return 0;
    }
    ResumeThread(ht);
    Sleep(300);

    CONTEXT chk; memset(&chk, 0, sizeof(chk)); chk.ContextFlags = CONTEXT_CONTROL;
    if (SuspendThread(ht) != (DWORD)-1) {
        if (GetThreadContext(ht, &chk)) {
            int no_stub = ((unsigned long long)chk.Rip >= (unsigned long long)(uintptr_t)stub &&
                           (unsigned long long)chk.Rip < (unsigned long long)(uintptr_t)stub + 0x1000);
            printf("POKE readback: rip=0x%llX %s\n", (unsigned long long)chk.Rip,
                   no_stub ? "(ainda no stub)" : "(fora do stub: executou ou foi revertido)");
        } else {
            printf("POKE readback: GetThreadContext falhou (err=%lu)\n", GetLastError());
        }
        ResumeThread(ht);
    }
    CloseHandle(ht);
    return 1;
}

#endif
