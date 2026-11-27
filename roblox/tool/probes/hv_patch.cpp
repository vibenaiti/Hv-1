// hv_patch.cpp - execucao in-process SEM criar thread, SEM carregar modulo e SEM mexer em contexto:
// inline hook (14 bytes, jmp absoluto via FF 25) numa funcao QUENTE exportada que o alvo chama
// a cada frame (default user32!PeekMessageW). O codigo roda nas threads que ja existem.
//
// Mede: incrementa um contador e escreve um magic numa pagina nossa dentro do alvo.
// Fecha com a mesma medicao do resto da bancada: numero, nao adjetivo.
//
// Uso: hv_patch.exe <pid|nome.exe> [modulo!export] [--keep]
#include <windows.h>
#include <tlhelp32.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "hde64.h"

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

static int module_range(DWORD pid, const char* dll, unsigned long long* lo, unsigned long long* hi) {
    HANDLE ms = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
    if (ms == INVALID_HANDLE_VALUE) return 0;
    int found = 0;
    MODULEENTRY32 me; memset(&me, 0, sizeof(me)); me.dwSize = sizeof(me);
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

int main(int argc, char** argv) {
    if (argc < 2) { printf("uso: hv_patch.exe <pid|nome.exe> [modulo!export] [--keep]\n"); return 2; }
    setvbuf(stdout, NULL, _IONBF, 0);
    DWORD pid = (argv[1][0] >= '0' && argv[1][0] <= '9') ? (DWORD)strtoul(argv[1], NULL, 10) : find_pid(argv[1]);
    if (!pid) { printf("FAIL alvo nao encontrado\n"); return 1; }
    const char* spec = (argc > 2 && argv[2][0] != '-') ? argv[2] : "user32.dll!PeekMessageW";
    int keep = (argc > 2 && !strcmp(argv[argc - 1], "--keep")) || (argc > 3 && !strcmp(argv[3], "--keep"));
    char dll[64] = {0}, func[64] = {0};
    sscanf(spec, "%63[^!]!%63s", dll, func);
    printf("ALVO pid=%lu hook=%s!%s\n", pid, dll, func);

    // ---- 1. endereco do export: RVA medido na NOSSA copia do modulo, aplicado na base do alvo ----
    HMODULE hloc = LoadLibraryA(dll);
    if (!hloc) { printf("FAIL LoadLibrary(%s) err=%lu\n", dll, GetLastError()); return 1; }
    FARPROC p = GetProcAddress(hloc, func);
    if (!p) { printf("FAIL export %s nao existe\n", func); return 1; }
    unsigned long long rva = (unsigned long long)((ULONG_PTR)p - (ULONG_PTR)hloc);
    unsigned long long tlo = 0, thi = 0;
    if (!module_range(pid, dll, &tlo, &thi)) { printf("FAIL %s nao esta carregado no alvo\n", dll); return 1; }
    unsigned long long target = tlo + rva;
    printf("modulo no alvo: [0x%llX,0x%llX) rva=0x%llX -> alvo=0x%llX\n", tlo, thi, rva, target);

    HANDLE hp = OpenProcess(PROCESS_ALL_ACCESS, FALSE, pid);
    if (!hp) { printf("FAIL OpenProcess err=%lu\n", GetLastError()); return 1; }

    // ---- 2. le o prologo do alvo e confere contra a nossa copia (mesma build?) ----
    unsigned char theirs[32] = {0}, ours[32] = {0};
    SIZE_T rd = 0;
    if (!ReadProcessMemory(hp, (void*)(ULONG_PTR)target, theirs, 32, &rd)) { printf("FAIL rpm err=%lu\n", GetLastError()); return 1; }
    memcpy(ours, (void*)(ULONG_PTR)(rva + (ULONG_PTR)hloc), 32);
    printf("prologo alvo: "); for (int i = 0; i < 16; i++) printf("%02X ", theirs[i]); printf("\n");
    if (memcmp(theirs, ours, 16)) { printf("AVISO: prologo difere da nossa copia (build/versao diferentes)\n"); }
    else printf("prologo identico a nossa copia (mesma build)\n");

    // ---- 3. decodifica instrucoes ate >=14 bytes (hde64) ----
    int stolen = 0;
    for (int i = 0; i < 12 && stolen < 14; i++) {
        hde64s hs; memset(&hs, 0, sizeof(hs));
        unsigned int len = hde64_disasm(theirs + stolen, &hs);
        if (len == 0 || hs.flags & F_ERROR) { printf("FAIL hde64 (len=%u)\n", len); return 1; }
        if ((hs.flags & F_DISP32) && (hs.modrm & 0xC7) == 0x05) { printf("FAIL instrucao RIP-relativa no prologo\n"); return 1; }
        stolen += (int)len;
    }
    printf("stolen=%d bytes\n", stolen);
    if (stolen < 14) { printf("FAIL prologo curto demais (%d)\n", stolen); return 1; }

    // ---- 4. aloca paginas no alvo: [trampolim+detour] e [contador] ----
    void* page = VirtualAllocEx(hp, NULL, 0x4000, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    void* ctr  = VirtualAllocEx(hp, NULL, 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!page || !ctr) { printf("FAIL VirtualAllocEx err=%lu\n", GetLastError()); return 1; }
    unsigned long long ctr_addr = (unsigned long long)(ULONG_PTR)ctr;
    unsigned long long zero = 0;
    WriteProcessMemory(hp, ctr, &zero, 8, NULL);              // [0] = contador
    WriteProcessMemory(hp, (char*)ctr + 8, &zero, 8, NULL);   // [8] = magic
    printf("pagina=%p contador=%p\n", page, ctr);

    // ---- 5. monta trampolim + detour ----
    unsigned char blob[512]; int n = 0;
    int tramp_off = 0;
    memcpy(blob + n, theirs, stolen); n += stolen;                 // instrucoes roubadas
    blob[n++] = 0xFF; blob[n++] = 0x25; blob[n++] = 0; blob[n++] = 0; blob[n++] = 0; blob[n++] = 0;
    {   unsigned long long back = target + stolen;
        memcpy(blob + n, &back, 8); n += 8; }
    int detour_off = n;
    unsigned long long page_base = (unsigned long long)(ULONG_PTR)page;
    unsigned long long tramp_addr = page_base + tramp_off;
    blob[n++] = 0x9C;                                   // pushfq
    blob[n++] = 0x50;                                   // push rax
    blob[n++] = 0x53;                                   // push rbx
    blob[n++] = 0x48; blob[n++] = 0xB8;                 // mov rax, ctr
    memcpy(blob + n, &ctr_addr, 8); n += 8;
    blob[n++] = 0x48; blob[n++] = 0x8B; blob[n++] = 0x18;   // mov rbx,[rax]
    blob[n++] = 0x48; blob[n++] = 0xFF; blob[n++] = 0xC3;   // inc rbx
    blob[n++] = 0x48; blob[n++] = 0x89; blob[n++] = 0x18;   // mov [rax],rbx
    {   unsigned long long mag_addr = ctr_addr + 8, mag_val = 0x485632485632ULL;
        blob[n++] = 0x48; blob[n++] = 0xB8; memcpy(blob + n, &mag_addr, 8); n += 8;
        blob[n++] = 0x48; blob[n++] = 0xBB; memcpy(blob + n, &mag_val, 8); n += 8;
        blob[n++] = 0x48; blob[n++] = 0x89; blob[n++] = 0x18; }
    blob[n++] = 0x5B;                                   // pop rbx
    blob[n++] = 0x58;                                   // pop rax
    blob[n++] = 0x9D;                                   // popfq
    blob[n++] = 0x48; blob[n++] = 0xB8; memcpy(blob + n, &tramp_addr, 8); n += 8;   // mov rax,tramp
    blob[n++] = 0xFF; blob[n++] = 0xE0;                 // jmp rax
    SIZE_T bw = 0;
    if (!WriteProcessMemory(hp, page, blob, n, &bw) || bw != (SIZE_T)n) { printf("FAIL wpm blob\n"); return 1; }
    printf("blob=%d (tramp@0 detour@%d)\n", n, detour_off);

    // ---- 6. instala o patch: FF 25 00000000 <destino> ----
    unsigned char patch[14] = {0xFF, 0x25, 0, 0, 0, 0};
    unsigned long long dest = page_base + detour_off;
    memcpy(patch + 6, &dest, 8);
    DWORD oldp = 0;
    if (!VirtualProtectEx(hp, (void*)(ULONG_PTR)target, 16, PAGE_EXECUTE_READWRITE, &oldp)) { printf("FAIL vprotect err=%lu\n", GetLastError()); return 1; }
    if (!WriteProcessMemory(hp, (void*)(ULONG_PTR)target, patch, 14, &bw)) { printf("FAIL wpm patch err=%lu\n", GetLastError()); return 1; }
    VirtualProtectEx(hp, (void*)(ULONG_PTR)target, 16, oldp, &oldp);
    printf("PATCH instalado em 0x%llX -> 0x%llX\n", target, dest);
    {   // VERIFICA que o patch realmente esta na memoria do alvo (medir, nao supor)
        unsigned char chk[16] = {0};
        SIZE_T r2 = 0;
        ReadProcessMemory(hp, (void*)(ULONG_PTR)target, chk, 16, &r2);
        printf("readback do alvo: "); for (int i = 0; i < 16; i++) printf("%02X ", chk[i]); printf("\n");
        if (memcmp(chk, patch, 14)) printf("AVISO: patch NAO esta na memoria do alvo\n");
        else printf("patch confirmado na memoria do alvo\n");
    }

    // ---- 7. mede ----
    // MEDE REVERSAO: le os bytes do patch a cada segundo (anti-tamper pode restaurar a pagina)
    for (int i = 0; i < 5; i++) {
        unsigned char rb[16] = {0};
        SIZE_T rr = 0;
        ReadProcessMemory(hp, (void*)(ULONG_PTR)target, rb, 16, &rr);
        printf("recheck t=%ds bytes0-3=%02X%02X%02X%02X %s\n", i, rb[0], rb[1], rb[2], rb[3],
               memcmp(rb, patch, 14) ? "PATCH REVERTIDO" : "patch presente");
        Sleep(1000);
    }
    // O alvo pode estar bloqueado DENTRO da funcao hookada: sem nova chamada, o detour nao roda.
    // Bombeia mensagens para as janelas do alvo (faz o loop chamar a API de novo).
    {   struct P { DWORD pid; int n; } pp = { pid, 0 };
        EnumWindows([](HWND hw, LPARAM lp) -> BOOL {
            P* c = (P*)lp; DWORD op = 0;
            GetWindowThreadProcessId(hw, &op);
            if (op == c->pid) {
                for (int i = 0; i < 5; i++) {
                    PostMessageA(hw, WM_NULL, 0, 0);
                    PostMessageA(hw, WM_PAINT, 0, 0);
                    SendMessageTimeoutA(hw, WM_NULL, 0, 0, SMTO_ABORTIFHUNG, 100, NULL);
                }
                c->n++;
            }
            return TRUE;
        }, (LPARAM)&pp);
        printf("mensagens bombeadas em %d janela(s) do alvo\n", pp.n);
    }
    unsigned long long c0 = 0, m0 = 0;
    Sleep(300);
    ReadProcessMemory(hp, ctr, &c0, 8, &rd);
    ReadProcessMemory(hp, (char*)ctr + 8, &m0, 8, &rd);
    Sleep(1000);
    unsigned long long c1 = 0, m1 = 0;
    ReadProcessMemory(hp, ctr, &c1, 8, &rd);
    ReadProcessMemory(hp, (char*)ctr + 8, &m1, 8, &rd);
    printf("CONTADOR 300ms=%llu 1300ms=%llu (delta=%llu em ~1s)\n", c0, c1, c1 - c0);
    printf("MAGIC=0x%llX esperado=0x485632485632 -> %s\n", m1, (m1 == 0x485632485632ULL) ? "EXECUTOU NO ALVO" : "NAO EXECUTOU");

    // ---- 8. remove o patch (a menos que --keep) ----
    if (!keep) {
        DWORD o2 = 0;
        VirtualProtectEx(hp, (void*)(ULONG_PTR)target, 16, PAGE_EXECUTE_READWRITE, &o2);
        WriteProcessMemory(hp, (void*)(ULONG_PTR)target, theirs, stolen, &bw);
        VirtualProtectEx(hp, (void*)(ULONG_PTR)target, 16, o2, &o2);
        printf("PATCH removido (restaurados %d bytes)\n", stolen);
        // NAO liberar: uma thread pode estar dentro do detour/trampolim (race medida: congelou a UI)

    } else {
        printf("PATCH mantido (--keep): trampolim em %p\n", page);
    }
    CloseHandle(hp);
    return (m1 == 0x485632485632ULL) ? 0 : 3;
}