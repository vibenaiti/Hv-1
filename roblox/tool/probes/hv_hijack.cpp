// hv_hijack.cpp — executa codigo no alvo SEM criar thread e SEM carregar modulo:
// suspende uma thread que ja existe (de preferencia parada em espera na ntdll), troca RIP/RSP para
// um stub nosso, e o stub RESTAURA o contexto completo (14 GPRs + flags + RIP/RSP) antes de voltar.
// Isto corrige a armadilha do handoff 9.4 (hijack sem stub de retomada matava o processo).
//
// Etapa 1 (esta): payload = escrita de magic numa pagina nossa (prova de execucao, risco zero).
// Uso: hv_hijack.exe <pid|nome.exe> [magic]
#include <windows.h>
#include <winternl.h>
#include <tlhelp32.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef NTSTATUS(NTAPI* pNtOpenProcess)(PHANDLE, ACCESS_MASK, POBJECT_ATTRIBUTES, PVOID);
typedef NTSTATUS(NTAPI* pNtAllocateVirtualMemory)(HANDLE, PVOID*, ULONG_PTR, PSIZE_T, ULONG, ULONG);
typedef NTSTATUS(NTAPI* pNtWriteVirtualMemory)(HANDLE, PVOID, PVOID, SIZE_T, PSIZE_T);
typedef NTSTATUS(NTAPI* pNtReadVirtualMemory)(HANDLE, PVOID, PVOID, SIZE_T, PSIZE_T);
typedef NTSTATUS(NTAPI* pNtFreeVirtualMemory)(HANDLE, PVOID*, PSIZE_T, ULONG);
typedef NTSTATUS(NTAPI* pNtSuspendThread)(HANDLE, PULONG);
typedef NTSTATUS(NTAPI* pNtResumeThread)(HANDLE, PULONG);
typedef NTSTATUS(NTAPI* pNtGetContextThread)(HANDLE, PCONTEXT);
typedef NTSTATUS(NTAPI* pNtSetContextThread)(HANDLE, PCONTEXT);
typedef NTSTATUS(NTAPI* pNtQueryInformationThread)(HANDLE, ULONG, PVOID, ULONG, PULONG);

static pNtOpenProcess oOpen;
static pNtAllocateVirtualMemory oAlloc;
static pNtWriteVirtualMemory oWrite;
static pNtReadVirtualMemory oRead;
static pNtFreeVirtualMemory oFree;
static pNtSuspendThread oSusp;
static pNtResumeThread oResu;
static pNtGetContextThread oGetCtx;
static pNtSetContextThread oSetCtx;
static pNtQueryInformationThread oQIT;

static DWORD find_pid(const char* name) {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return 0;
    PROCESSENTRY32 pe; pe.dwSize = sizeof(pe);
    DWORD pid = 0;
    if (Process32First(snap, &pe)) do {
        if (!_stricmp(pe.szExeFile, name)) { pid = pe.th32ProcessID; break; }
    } while (Process32Next(snap, &pe));
    CloseHandle(snap);
    return pid;
}

// ---- emissor de codigo x64 (sem assembler) ----
struct Emit {
    unsigned char b[1024];
    int n;
    void u8(unsigned v)  { b[n++] = (unsigned char)v; }
    void u32(unsigned v) { memcpy(b + n, &v, 4); n += 4; }
    void u64(unsigned long long v) { memcpy(b + n, &v, 8); n += 8; }
    // mov r64, imm64
    void movabs(int r, unsigned long long v) {
        if (r >= 8) { u8(0x49); } else { u8(0x48); }
        u8(0xB8 + (r & 7));
        u64(v);
    }
    void sub_rsp(unsigned v) { u8(0x48); u8(0x83); u8(0xEC); u8(v); }
    void add_rsp(unsigned v) { u8(0x48); u8(0x83); u8(0xC4); u8(v); }
    void call_rax()          { u8(0xFF); u8(0xD0); }
    void push_r11()          { u8(0x41); u8(0x53); }
    void push_imm32(unsigned v) { u8(0x68); u32(v); }
    void popfq()             { u8(0x9D); }
    void ret()               { u8(0xC3); }
    // mov [rax], rbx
    void store_rax_rbx()     { u8(0x48); u8(0x89); u8(0x18); }
};

int main(int argc, char** argv) {
    if (argc < 2) { printf("uso: hv_hijack.exe <pid|nome.exe> [magic_hex]\n"); return 2; }
    DWORD pid = (argv[1][0] >= '0' && argv[1][0] <= '9') ? (DWORD)strtoul(argv[1], NULL, 10) : find_pid(argv[1]);
    if (!pid) { printf("FAIL alvo nao encontrado\n"); return 1; }
    unsigned long long magic = (argc > 2) ? _strtoui64(argv[2], NULL, 16) : 0xDEADBEEFCAFEULL;

    HMODULE nt = GetModuleHandleA("ntdll.dll");
    oOpen  = (pNtOpenProcess)GetProcAddress(nt, "NtOpenProcess");
    oAlloc = (pNtAllocateVirtualMemory)GetProcAddress(nt, "NtAllocateVirtualMemory");
    oWrite = (pNtWriteVirtualMemory)GetProcAddress(nt, "NtWriteVirtualMemory");
    oRead  = (pNtReadVirtualMemory)GetProcAddress(nt, "NtReadVirtualMemory");
    oFree  = (pNtFreeVirtualMemory)GetProcAddress(nt, "NtFreeVirtualMemory");
    oSusp  = (pNtSuspendThread)GetProcAddress(nt, "NtSuspendThread");
    oResu  = (pNtResumeThread)GetProcAddress(nt, "NtResumeThread");
    oGetCtx= (pNtGetContextThread)GetProcAddress(nt, "NtGetContextThread");
    oSetCtx= (pNtSetContextThread)GetProcAddress(nt, "NtSetContextThread");
    oQIT   = (pNtQueryInformationThread)GetProcAddress(nt, "NtQueryInformationThread");

    HANDLE hp = OpenProcess(PROCESS_ALL_ACCESS, FALSE, pid);
    if (!hp) { printf("FAIL OpenProcess err=%lu\n", GetLastError()); return 1; }
    printf("ALVO pid=%lu\n", pid);

    // ---- 1. enumera threads e escolhe uma PARADA na ntdll (em syscall de espera) ----
    struct Cand { DWORD tid; DWORD start; };
    Cand cand[256]; int nc = 0;
    {   HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
        THREADENTRY32 te; memset(&te, 0, sizeof(te)); te.dwSize = sizeof(te);
        if (Thread32First(snap, &te)) do {
            if (te.th32OwnerProcessID == pid && nc < 256) {
                cand[nc].tid = te.th32ThreadID; cand[nc].start = 0; nc++;
            }
        } while (Thread32Next(snap, &te));
        CloseHandle(snap); }
    printf("threads=%d\n", nc);

    DWORD pick = 0; alignas(16) CONTEXT orig; memset(&orig, 0, sizeof(orig));
    // faixa da ntdll DO ALVO (ASLR e por processo: medir, nao assumir)
    unsigned long long nt_lo = 0, nt_hi = 0; char nt_name[64] = "?";
    {   HANDLE ms = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
        if (ms != INVALID_HANDLE_VALUE) {
            MODULEENTRY32 me; memset(&me, 0, sizeof(me)); me.dwSize = sizeof(me);
            if (Module32First(ms, &me)) do {
                if (!_stricmp(me.szModule, "ntdll.dll")) {
                    nt_lo = (unsigned long long)(ULONG_PTR)me.modBaseAddr;
                    nt_hi = nt_lo + me.modBaseSize;
                    _snprintf_s(nt_name, sizeof(nt_name), _TRUNCATE, "%s", me.szExePath);
                    break;
                }
            } while (Module32Next(ms, &me));
            CloseHandle(ms);
        } }
    printf("ntdll do alvo: [0x%llX,0x%llX)\n", nt_lo, nt_hi);

    int best_score = -1;
    for (int i = 0; i < nc; i++) {
        HANDLE ht = OpenThread(THREAD_ALL_ACCESS, FALSE, cand[i].tid);
        if (!ht) continue;
        ULONG prev = 0;
        if (oSusp(ht, &prev) < 0) { CloseHandle(ht); continue; }
        alignas(16) CONTEXT cx; memset(&cx, 0, sizeof(cx)); cx.ContextFlags = CONTEXT_FULL;
        NTSTATUS s = oGetCtx(ht, &cx);
        oResu(ht, &prev);
        if (s >= 0) {
            int in_nt = (nt_lo && cx.Rip >= nt_lo && cx.Rip < nt_hi);
            int score = in_nt ? 100 : 0;
            printf("  tid=%6lu rip=%p rsp=%p %s\n", cand[i].tid, (void*)cx.Rip, (void*)cx.Rsp,
                   in_nt ? "(ntdll: em syscall/espera)" : "");
            if (score > best_score) { best_score = score; pick = cand[i].tid; }
        }
        CloseHandle(ht);
    }
    // preferencia: primeiro thread listada (Hyperion mantem muitas em espera)
    if (!pick && nc) pick = cand[0].tid;
    if (!pick) { printf("FAIL sem thread\n"); return 1; }

    HANDLE ht = OpenThread(THREAD_ALL_ACCESS, FALSE, pick);
    if (!ht) { printf("FAIL OpenThread tid=%lu\n", pick); return 1; }
    ULONG prevs = 0;
    NTSTATUS s = oSusp(ht, &prevs);
    if (s < 0) { printf("FAIL suspend=0x%lX\n", (unsigned long)s); return 1; }
    orig.ContextFlags = CONTEXT_FULL;
    s = oGetCtx(ht, &orig);
    if (s < 0) { printf("FAIL getctx=0x%lX\n", (unsigned long)s); oResu(ht, &prevs); return 1; }
    printf("SELECIONADA tid=%lu rip=%p rsp=%p rflags=0x%lX\n", pick, (void*)orig.Rip, (void*)orig.Rsp, (unsigned long)orig.EFlags);

    // ---- 2. aloca no alvo: pagina X (stub+payload) e pagina de pilha propria ----
    void* code = NULL; SIZE_T csz = 0x4000;
    s = oAlloc(hp, &code, 0, &csz, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (s < 0 || !code) { printf("FAIL alloc code=0x%lX\n", (unsigned long)s); oResu(ht, &prevs); return 1; }
    void* stk = NULL; SIZE_T ssz = 0x20000;
    s = oAlloc(hp, &stk, 0, &ssz, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (s < 0 || !stk) { printf("FAIL alloc stack=0x%lX\n", (unsigned long)s); oResu(ht, &prevs); return 1; }
    void* mag = NULL; SIZE_T msz = 0x1000;
    s = oAlloc(hp, &mag, 0, &msz, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (s < 0 || !mag) { printf("FAIL alloc magic=0x%lX\n", (unsigned long)s); oResu(ht, &prevs); return 1; }
    unsigned long long zero = 0;
    SIZE_T w = 0; oWrite(hp, mag, &zero, 8, &w);

    // ---- 3. monta o blob: [entry(32B)][payload][restore] ----
    ULONG_PTR base = (ULONG_PTR)code;

    // restore: restaura 14 GPRs + flags + rip/rsp. Entrada: rsp = nossa pilha (com shadow space).
    // Nao usa memoria do alvo; so imediatos do contexto salvo.
    Emit R; memset(&R, 0, sizeof(R));
    R.push_imm32(orig.EFlags);
    R.popfq();
    R.movabs(0,  (unsigned long long)orig.Rax);
    R.movabs(3,  (unsigned long long)orig.Rbx);
    R.movabs(1,  (unsigned long long)orig.Rcx);
    R.movabs(2,  (unsigned long long)orig.Rdx);
    R.movabs(5,  (unsigned long long)orig.Rbp);
    R.movabs(6,  (unsigned long long)orig.Rsi);
    R.movabs(7,  (unsigned long long)orig.Rdi);
    R.movabs(8,  (unsigned long long)orig.R8);
    R.movabs(9,  (unsigned long long)orig.R9);
    R.movabs(10, (unsigned long long)orig.R10);
    R.movabs(12, (unsigned long long)orig.R12);
    R.movabs(13, (unsigned long long)orig.R13);
    R.movabs(14, (unsigned long long)orig.R14);
    R.movabs(15, (unsigned long long)orig.R15);
    R.movabs(11, (unsigned long long)orig.Rip);   // r11 = rip original
    R.movabs(4,  (unsigned long long)orig.Rsp);   // mov rsp, imm64
    R.push_r11();                                 // empilha o rip original na pilha ORIGINAL
    R.movabs(11, (unsigned long long)orig.R11);   // restaura r11
    R.ret();                                      // ret volta exatamente ao rip original

    // payload etapa 1: escreve o magic numa pagina nossa e retorna
    Emit P; memset(&P, 0, sizeof(P));
    P.movabs(0, (unsigned long long)(ULONG_PTR)mag);
    P.movabs(3, magic);
    P.store_rax_rbx();
    P.ret();

    const int ENTRY_SZ = 32;
    const int p_off = ENTRY_SZ;
    const int r_off = ENTRY_SZ + P.n;

    // entry: chama o payload e depois cai no restore
    Emit E; memset(&E, 0, sizeof(E));
    E.sub_rsp(0x20);
    E.movabs(0, (unsigned long long)(base + p_off));
    E.call_rax();
    E.add_rsp(0x20);
    E.movabs(0, (unsigned long long)(base + r_off));
    E.u8(0xFF); E.u8(0xE0);   // jmp rax
    if (E.n != ENTRY_SZ) { printf("FAIL entry=%d esperado=%d\n", E.n, ENTRY_SZ); oResu(ht, &prevs); return 1; }

    unsigned char blob[2048];
    int bsz = 0;
    memcpy(blob, E.b, E.n);  bsz += E.n;
    memcpy(blob + bsz, P.b, P.n); bsz += P.n;
    memcpy(blob + bsz, R.b, R.n); bsz += R.n;
    printf("blob=%d bytes (entry=0 payload=+%d restore=+%d)\n", bsz, p_off, r_off);

    SIZE_T bw = 0;
    s = oWrite(hp, code, blob, bsz, &bw);
    if (s < 0 || bw != (SIZE_T)bsz) { printf("FAIL write blob=0x%lX wrote=%llu\n", (unsigned long)s, (unsigned long long)bw); oResu(ht, &prevs); return 1; }

    // ---- 4. aponta a thread para o stub e retoma ----
    alignas(16) CONTEXT cx; memset(&cx, 0, sizeof(cx));
    cx.ContextFlags = CONTEXT_CONTROL;
    cx.Rip = (DWORD64)(ULONG_PTR)code;
    cx.Rsp = (DWORD64)((ULONG_PTR)stk + ssz - 0x100);
    cx.EFlags = (DWORD)orig.EFlags;
    s = oSetCtx(ht, &cx);
    printf("SetContext rip=%p rsp=%p status=0x%08lX\n", (void*)cx.Rip, (void*)cx.Rsp, (unsigned long)s);
    printf("sizeof(CONTEXT)=0x%llX off(Rip)=0x%llX off(Rsp)=0x%llX off(R11)=0x%llX off(EFlags)=0x%llX\n",
           (unsigned long long)sizeof(CONTEXT),
           (unsigned long long)offsetof(CONTEXT, Rip), (unsigned long long)offsetof(CONTEXT, Rsp),
           (unsigned long long)offsetof(CONTEXT, R11), (unsigned long long)offsetof(CONTEXT, EFlags));
    {   // le de volta AINDA SUSPENSA: separa "write nao pegou" de "thread nao rodou"
        alignas(16) CONTEXT chk; memset(&chk, 0, sizeof(chk)); chk.ContextFlags = CONTEXT_FULL;
        NTSTATUS s2 = oGetCtx(ht, &chk);
        unsigned long long susp_cnt = 0; ULONG rl = 0;
        oQIT(ht, 0x23 /*ThreadSuspendCount*/, &susp_cnt, sizeof(susp_cnt), &rl);
        printf("READBACK susp=%llu rip=%p rsp=%p r11=%p status=0x%08lX\n",
               susp_cnt, (void*)chk.Rip, (void*)chk.Rsp, (void*)chk.R11, (unsigned long)s2);
    }
    if (s < 0) { oResu(ht, &prevs); return 1; }
    s = oResu(ht, &prevs);
    printf("Resume status=0x%08lX\n", (unsigned long)s);
    Sleep(300);

    // ---- 5. verifica: magic escrito + thread voltou ao rip original ----
    unsigned long long got = 0; SIZE_T rd = 0;
    oRead(hp, mag, &got, 8, &rd);
    printf("MAGIC lido=0x%016llX esperado=0x%016llX -> %s\n", got, magic,
           got == magic ? "EXECUTOU" : "NAO EXECUTOU");

    ULONG prev2 = 0; oSusp(ht, &prev2);
    alignas(16) CONTEXT after; memset(&after, 0, sizeof(after)); after.ContextFlags = CONTEXT_FULL;
    if (oGetCtx(ht, &after) >= 0) {
        printf("DEPOIS: rip=%p (orig=%p) rsp=%p (orig=%p) r11=%p\n",
               (void*)after.Rip, (void*)orig.Rip, (void*)after.Rsp, (void*)orig.Rsp, (void*)after.R11);
    }
    oResu(ht, &prev2);
    CloseHandle(ht);
    CloseHandle(hp);
    { size_t z = 0; void* p = mag; oFree(hp, &p, &z, 0); }
    return 0;
}