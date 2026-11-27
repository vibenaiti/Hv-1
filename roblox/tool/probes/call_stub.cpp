// call_stub.cpp — CallStubGenerator: chama UM alvo com 2 argumentos e captura RAX.
//
// Por que este desenho: o cliente (a) recusa imagem nao assinada no loader (577), (b) mata o processo
// se DRs forem armados, e (c) cria e mata thread remota com 0xC000071C. O que sobra -- e o que ja
// esta' provado -- e' executar codigo NOSSO em pagina RWX alocada e ser chamado pelo hook em
// user32!PeekMessageW (a unica pagina gravavel do cliente).
#include "call_stub.h"
#include "hde64.h"
#include <tlhelp32.h>
#include <stdio.h>
#include <string.h>

static int cs_module_range(DWORD pid, const char* dll, unsigned long long* lo, unsigned long long* hi) {
    HANDLE ms = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
    if (ms == INVALID_HANDLE_VALUE) return 0;
    MODULEENTRY32 me; memset(&me, 0, sizeof(me)); me.dwSize = sizeof(me);
    int found = 0;
    if (Module32First(ms, &me)) do {
        if (!_stricmp(me.szModule, dll)) {
            *lo = (unsigned long long)(ULONG_PTR)me.modBaseAddr;
            *hi = *lo + me.modBaseSize;
            found = 1; break;
        }
    } while (Module32Next(ms, &me));
    CloseHandle(ms);
    return found;
}

struct CsEmit {
    unsigned char b[512]; int n;
    CsEmit() : n(0) {}
    void u8(unsigned v) { b[n++] = (unsigned char)v; }
    void u32(unsigned v) { memcpy(b + n, &v, 4); n += 4; }
    void u64(unsigned long long v) { memcpy(b + n, &v, 8); n += 8; }
    void rax(unsigned long long v) { u8(0x48); u8(0xB8); u64(v); }
    void rcx(unsigned long long v) { u8(0x48); u8(0xB9); u64(v); }
    void rdx(unsigned long long v) { u8(0x48); u8(0xBA); u64(v); }
};

struct CsPump { volatile long* stop; DWORD pid; unsigned long long posts; };

static DWORD WINAPI cs_pump(LPVOID lp) {
    CsPump* a = (CsPump*)lp;
    while (!*a->stop) {
        EnumWindows([](HWND hw, LPARAM l) -> BOOL {
            CsPump* a = (CsPump*)l; DWORD op = 0;
            GetWindowThreadProcessId(hw, &op);
            if (op == a->pid) {
                for (int i = 0; i < 8 && !*a->stop; i++) { PostMessageA(hw, WM_NULL, 0, 0); a->posts++; Sleep(10); }
            }
            return TRUE;
        }, (LPARAM)a);
        Sleep(5);
    }
    return 0;
}

int run_call2(DWORD pid, unsigned long long target, unsigned long long a1, unsigned long long a2,
              const char* out_json, int seconds, const char* modname) {
    HANDLE hp = OpenProcess(PROCESS_ALL_ACCESS, FALSE, pid);
    if (!hp) { printf("CALL2=FAIL (OpenProcess %lu)\n", GetLastError()); return 1; }
    unsigned long long base = 0, bend = 0;
    if (!cs_module_range(pid, modname, &base, &bend)) { printf("FAIL modulo\n"); return 1; }
    if (target < base || target >= bend) { printf("FAIL alvo fora do modulo\n"); return 1; }

    HMODULE hloc = LoadLibraryA("user32.dll");
    FARPROC pe = GetProcAddress(hloc, "PeekMessageW");
    unsigned long long u_rva = (unsigned long long)((ULONG_PTR)pe - (ULONG_PTR)hloc);
    unsigned long long ulo = 0, uhi = 0;
    if (!cs_module_range(pid, "user32.dll", &ulo, &uhi)) { printf("FAIL user32\n"); return 1; }
    unsigned long long hook_va = ulo + u_rva;

    unsigned char pro[32]; SIZE_T rd = 0;
    if (!ReadProcessMemory(hp, (void*)(ULONG_PTR)hook_va, pro, 32, &rd)) { printf("FAIL rpm prologo\n"); return 1; }
    int stolen = 0;
    for (int i = 0; i < 12 && stolen < 14; i++) {
        hde64s hs; memset(&hs, 0, sizeof(hs));
        unsigned int len = hde64_disasm(pro + stolen, &hs);
        if (!len || (hs.flags & F_ERROR)) { printf("FAIL hde64\n"); return 1; }
        if ((hs.flags & F_DISP32) && (hs.modrm & 0xC7) == 0x05) { printf("FAIL prologo RIP-relativo\n"); return 1; }
        stolen += (int)len;
    }

    unsigned char* dp = (unsigned char*)VirtualAllocEx(hp, NULL, 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    unsigned char* code = (unsigned char*)VirtualAllocEx(hp, NULL, 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!dp || !code) { printf("FAIL valloc err=%lu\n", GetLastError()); return 1; }
    unsigned long long dp_va = (unsigned long long)(ULONG_PTR)dp;
    unsigned long long code_va = (unsigned long long)(ULONG_PTR)code;
    unsigned long long tramp_va = code_va, stub_va = code_va + 0x100;
    SIZE_T bw = 0;

    CsEmit t; memcpy(t.b, pro, stolen); t.n = stolen;
    t.u8(0xFF); t.u8(0x25); t.u32(0); t.u64(hook_va + stolen);
    if (!WriteProcessMemory(hp, (void*)(ULONG_PTR)tramp_va, t.b, t.n, &bw)) { printf("FAIL wpm tramp\n"); return 1; }

    CsEmit d;
    d.u8(0x9C);                                                   // pushfq
    d.u8(0x50); d.u8(0x51); d.u8(0x52);                           // push rax rcx rdx
    d.u8(0x41); d.u8(0x50); d.u8(0x41); d.u8(0x51);               // push r8 r9
    d.rax(dp_va); d.u8(0x48); d.u8(0xFF); d.u8(0x00);             // inc qword [dp] (hits)
    d.rcx(a1); d.rdx(a2);                                         // arg1, arg2
    d.u8(0x48); d.u8(0x83); d.u8(0xEC); d.u8(0x28);               // sub rsp,0x28
    d.rax(target);
    d.u8(0xFF); d.u8(0xD0);                                       // call rax
    d.u8(0x48); d.u8(0x83); d.u8(0xC4); d.u8(0x28);               // add rsp,0x28
    d.rdx(dp_va); d.u8(0x48); d.u8(0x89); d.u8(0x42); d.u8(0x08); // [dp+8] = rax
    d.u8(0x41); d.u8(0x59); d.u8(0x41); d.u8(0x58);               // pop r9 r8
    d.u8(0x5A); d.u8(0x59); d.u8(0x58);                           // pop rdx rcx rax
    d.u8(0x9D);                                                   // popfq
    d.rax(tramp_va); d.u8(0xFF); d.u8(0xE0);                      // jmp tramp
    if (!WriteProcessMemory(hp, (void*)(ULONG_PTR)stub_va, d.b, d.n, &bw)) { printf("FAIL wpm stub\n"); return 1; }
    printf("MEASURE stub=0x%llX bytes=%d target=0x%llX a1=0x%llX a2=0x%llX\n", stub_va, d.n, target, a1, a2);

    unsigned char patch[14] = { 0xFF, 0x25, 0, 0, 0, 0 };
    memcpy(patch + 6, &stub_va, 8);
    DWORD oldp = 0;
    if (!VirtualProtectEx(hp, (void*)(ULONG_PTR)hook_va, 16, PAGE_EXECUTE_READWRITE, &oldp)) { printf("FAIL vprotect\n"); return 1; }
    WriteProcessMemory(hp, (void*)(ULONG_PTR)hook_va, patch, 14, &bw);
    VirtualProtectEx(hp, (void*)(ULONG_PTR)hook_va, 16, oldp, &oldp);

    volatile long stop = 0;
    CsPump pa = { &stop, pid, 0 };
    HANDLE th = CreateThread(NULL, 0, cs_pump, &pa, 0, NULL);
    unsigned long long t0 = GetTickCount64(), hits = 0, ret = 0;
    unsigned char lb[0x20];
    while (GetTickCount64() - t0 < (unsigned long long)seconds * 1000) {
        SIZE_T g = 0;
        if (ReadProcessMemory(hp, (void*)(ULONG_PTR)dp_va, lb, 0x20, &g) && g == 0x20) {
            memcpy(&hits, lb, 8);
            if (hits) { memcpy(&ret, lb + 8, 8); break; }
        }
        if (WaitForSingleObject(hp, 0) == WAIT_OBJECT_0) break;
        Sleep(20);
    }
    stop = 1; if (th) { WaitForSingleObject(th, 2000); CloseHandle(th); }
    printf("MEASURE hits=%llu rax=0x%llX posts=%llu\n", hits, ret, pa.posts);

    FILE* jf = fopen(out_json, "wb");
    if (jf) {
        SYSTEMTIME st; GetLocalTime(&st);
        fprintf(jf, "{\n  \"pid\": %lu,\n  \"timestamp\": \"%04d-%02d-%02dT%02d:%02d:%02d.%03d-03:00\",\n",
                pid, st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
        fprintf(jf, "  \"mode\": \"call2\",\n  \"target\": %llu,\n  \"arg1\": %llu,\n  \"arg2\": %llu,\n",
                target, a1, a2);
        fprintf(jf, "  \"hits\": %llu,\n  \"rax\": %llu,\n  \"stub_addresses\": [%llu],\n", hits, ret, stub_va);
        fprintf(jf, "  \"alive\": %s\n}\n", (WaitForSingleObject(hp, 0) != WAIT_OBJECT_0) ? "true" : "false");
        fclose(jf);
        printf("MEASURE json=%s\n", out_json);
    }

    VirtualProtectEx(hp, (void*)(ULONG_PTR)hook_va, 16, PAGE_EXECUTE_READWRITE, &oldp);
    WriteProcessMemory(hp, (void*)(ULONG_PTR)hook_va, pro, stolen, &bw);
    VirtualProtectEx(hp, (void*)(ULONG_PTR)hook_va, 16, oldp, &oldp);
    printf("MEASURE unhook=1\n");
    CloseHandle(hp);
    printf("CALL2=%s rax=0x%llX hits=%llu\n", hits ? "PASS" : "SEM_HITS", ret, hits);
    return hits ? 0 : 3;
}