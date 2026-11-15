// hv_b1.cpp — TS-003 §B1: provar escrita E execucao no processo alvo, com numero e codigo de erro.
//
// O que este probe mede (nada e' assumido):
//   1. legibilidade POR PAGINA do alvo (ReadProcessMemory e' tudo-ou-nada entre paginas: com uma
//      leitura grande o erro nao diz QUAL pagina falhou; aqui cada pagina tem seu codigo);
//   2. VirtualAllocEx + WriteProcessMemory de 16 bytes conhecidos + ReadProcessMemory de volta,
//      comparados byte a byte (direito de escrita != prova de escrita);
//   3. execucao com RESULTADO CALCULADO: o stub le dois operandos da pagina de dados, soma, grava em
//      data+16 e devolve 0x600D em EAX. O esperado e' aritmetica (0x1111+0x2222=0x3333), nao um
//      magic constante — constante passa ate com `mov [x], k` copiado errado.
//   4. vetor: inline hook de 14 bytes em funcao quente (user32!PeekMessageW), o unico que a bancada
//      mediu funcionar (thread remota morre 0xC000071C; SetContextThread trunca RIP).
//
// Uso: hv_b1.exe <pid|nome.exe> [--rva 0x2691BD0] [--keep]
// Saida: linhas "MEASURE chave=valor" para consumo por script + veredito B1=PASS/FAIL.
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

// 1. sonda pagina a pagina: devolve quantas paginas de 4 KB foram integralmente legiveis
static int probe_pages(HANDLE hp, unsigned long long va, int pages, const char* tag) {
    int ok = 0;
    for (int i = 0; i < pages; i++) {
        unsigned char buf[0x1000];
        SIZE_T got = 0;
        BOOL r = ReadProcessMemory(hp, (void*)(ULONG_PTR)(va + (unsigned long long)i * 0x1000), buf, 0x1000, &got);
        DWORD err = r ? 0 : GetLastError();
        printf("MEASURE page.%s.%d va=0x%llX got=%llu err=%lu\n", tag, i, va + (unsigned long long)i * 0x1000,
               (unsigned long long)got, err);
        if (r && got == 0x1000) ok++;
    }
    return ok;
}

// --unhook <pid> --target 0xVA : restaura o prologo original de user32!PeekMessageW no alvo,
// lendo os bytes da NOSSA copia do modulo (mesma build conferida no inicio do probe). Existe porque
// --keep deixa o hook instalado e nao ha' como "desinstalar" rodando o probe de novo: uma segunda
// instalacao leria o prologo JA' patchado e montaria trampolim em cima do jmp.
static int unhook(int argc, char** argv) {
    if (argc < 4) { printf("uso: hv_b1.exe --unhook <pid> --target 0xVA\n"); return 2; }
    DWORD pid = (DWORD)strtoul(argv[2], NULL, 10);
    unsigned long long target = strtoull(argv[4], NULL, 0);
    HMODULE hloc = LoadLibraryA("user32.dll");
    FARPROC pe = GetProcAddress(hloc, "PeekMessageW");
    unsigned char orig[15];
    memcpy(orig, (void*)(ULONG_PTR)pe, 15);
    printf("MEASURE orig="); for (int i = 0; i < 15; i++) printf("%02X", orig[i]); printf("\n");
    HANDLE hp = OpenProcess(PROCESS_ALL_ACCESS, FALSE, pid);
    printf("MEASURE openprocess err=%lu\n", hp ? 0 : GetLastError());
    if (!hp) return 1;
    DWORD oldp = 0;
    if (!VirtualProtectEx(hp, (void*)(ULONG_PTR)target, 16, PAGE_EXECUTE_READWRITE, &oldp)) { printf("FAIL vprotect err=%lu\n", GetLastError()); return 1; }
    SIZE_T bw = 0;
    BOOL ok = WriteProcessMemory(hp, (void*)(ULONG_PTR)target, orig, 15, &bw);
    printf("MEASURE unhook.write err=%lu wrote=%llu\n", ok ? 0 : GetLastError(), (unsigned long long)bw);
    VirtualProtectEx(hp, (void*)(ULONG_PTR)target, 16, oldp, &oldp);
    unsigned char chk[16] = {0}; SIZE_T rd = 0;
    ReadProcessMemory(hp, (void*)(ULONG_PTR)target, chk, 15, &rd);
    printf("MEASURE unhook.readback_equal=%s read=%llu\n", (rd == 15 && !memcmp(chk, orig, 15)) ? "sim" : "nao", (unsigned long long)rd);
    Sleep(500);
    DWORD code = 0;
    int alive = (WaitForSingleObject(hp, 0) != WAIT_OBJECT_0);
    if (!alive) GetExitCodeProcess(hp, &code);
    printf("MEASURE alvo_vivo=%s exit_code=0x%lX\n", alive ? "sim" : "nao", alive ? 0 : code);
    CloseHandle(hp);
    return (rd == 15 && !memcmp(chk, orig, 15) && alive) ? 0 : 3;
}

int main(int argc, char** argv) {
    if (argc < 2) { printf("uso: hv_b1.exe <pid|nome.exe> [--rva 0x...] [--keep]\n       hv_b1.exe --unhook <pid> --target 0xVA\n"); return 2; }
    setvbuf(stdout, NULL, _IONBF, 0);
    if (!strcmp(argv[1], "--unhook")) return unhook(argc, argv);
    DWORD pid = (argv[1][0] >= '0' && argv[1][0] <= '9') ? (DWORD)strtoul(argv[1], NULL, 10) : find_pid(argv[1]);
    if (!pid) { printf("FAIL alvo nao encontrado\n"); return 1; }
    unsigned long long rva = 0x2691BD0ULL;   // loadsafe (Luau interno), medido na build 4ea8e854
    int keep = 0;
    const char* modname = "RobloxPlayerBeta.exe";   // --module permite exercitar a bancada offline
    for (int i = 2; i < argc; i++) {
        if (!strcmp(argv[i], "--rva") && i + 1 < argc) rva = strtoull(argv[++i], NULL, 0);
        if (!strcmp(argv[i], "--keep")) keep = 1;
        if (!strcmp(argv[i], "--module") && i + 1 < argc) modname = argv[++i];
    }

    HANDLE hp = OpenProcess(PROCESS_ALL_ACCESS, FALSE, pid);
    printf("MEASURE openprocess err=%lu pid=%lu\n", hp ? 0 : GetLastError(), pid);
    if (!hp) { printf("B1=FAIL (OpenProcess)\n"); return 1; }

    unsigned long long lo = 0, hi = 0;
    if (!module_range(pid, modname, &lo, &hi)) { printf("FAIL modulo %s nao enumerado\n", modname); return 1; }
    printf("MEASURE module=%s base=0x%llX size=%llu\n", modname, lo, hi - lo);

    // ---- 1. legibilidade por pagina na regiao do loader
    int pages_ok = probe_pages(hp, lo + rva, 4, "loader");
    printf("MEASURE pages_ok=%d/4\n", pages_ok);

    // ---- 2. escrita com readback
    void* code = VirtualAllocEx(hp, NULL, 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    void* data = VirtualAllocEx(hp, NULL, 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    printf("MEASURE valloc code=%p data=%p err=%lu\n", code, data, (code && data) ? 0 : GetLastError());
    if (!code || !data) { printf("B1=FAIL (VirtualAllocEx)\n"); return 1; }

    unsigned long long dq[4];
    dq[0] = 0x1111ULL; dq[1] = 0x2222ULL; dq[2] = 0; dq[3] = 0;
    SIZE_T wr = 0;
    BOOL w1 = WriteProcessMemory(hp, data, dq, 16, &wr);
    printf("MEASURE wpm err=%lu wrote=%llu/16\n", w1 ? 0 : GetLastError(), (unsigned long long)wr);
    unsigned long long back[2] = {0, 0};
    SIZE_T rd = 0;
    BOOL r1 = ReadProcessMemory(hp, data, back, 16, &rd);
    printf("MEASURE rpm err=%lu read=%llu/16 equal=%s\n", r1 ? 0 : GetLastError(), (unsigned long long)rd,
           (r1 && rd == 16 && !memcmp(back, dq, 16)) ? "sim" : "nao");
    int write_proven = r1 && rd == 16 && !memcmp(back, dq, 16);

    // ---- 3. stub: rax=[data+0]; rax+=[data+8]; [data+16]=rax; eax=0x600D; ret
    unsigned long long code_addr = (unsigned long long)(ULONG_PTR)code;
    unsigned long long data_addr = (unsigned long long)(ULONG_PTR)data;
    unsigned char stub[64]; int n = 0;
    stub[n++] = 0x48; stub[n++] = 0xB8; memcpy(stub + n, &data_addr, 8); n += 8;      // mov rax,data
    stub[n++] = 0x48; stub[n++] = 0x8B; stub[n++] = 0x08;                              // mov rcx,[rax]
    stub[n++] = 0x48; stub[n++] = 0x03; stub[n++] = 0x48; stub[n++] = 0x08;            // add rcx,[rax+8]
    stub[n++] = 0x48; stub[n++] = 0x89; stub[n++] = 0x48; stub[n++] = 0x10;            // mov [rax+0x10],rcx
    stub[n++] = 0xB8; { unsigned imm = 0x600D; memcpy(stub + n, &imm, 4); n += 4; }    // mov eax,0x600D
    stub[n++] = 0xC3;                                                                 // ret
    printf("MEASURE stub bytes=%d data=0x%llX\n", n, data_addr);

    // LAYOUT da pagina de codigo: stub em +0x100, trampolim+detour em +0x300. O stub NAO pode
    // ficar em +0 (o blob do trampolim e' escrito a partir do inicio da regiao e sobrescreveria o
    // stub -- defeito pego na primeira montagem deste probe).
    unsigned long long stub_addr = code_addr + 0x100;
    unsigned long long tramp_addr = code_addr + 0x300;
    unsigned char blob[512];
    SIZE_T bw = 0;
    if (!WriteProcessMemory(hp, (void*)(ULONG_PTR)stub_addr, stub, n, &bw) || bw != (SIZE_T)n) { printf("FAIL wpm stub\n"); return 1; }

    // ---- 4. hook quente em user32!PeekMessageW -> [stub][magic][trampolim]
    HMODULE hloc = LoadLibraryA("user32.dll");
    FARPROC pe = GetProcAddress(hloc, "PeekMessageW");
    unsigned long long u_rva = (unsigned long long)((ULONG_PTR)pe - (ULONG_PTR)hloc);
    unsigned long long ulo = 0, uhi = 0;
    if (!module_range(pid, "user32.dll", &ulo, &uhi)) { printf("FAIL user32 nao carregado no alvo\n"); return 1; }
    unsigned long long target = ulo + u_rva;
    unsigned char theirs[32] = {0};
    if (!ReadProcessMemory(hp, (void*)(ULONG_PTR)target, theirs, 32, &rd)) { printf("FAIL rpm prologo err=%lu\n", GetLastError()); return 1; }
    int stolen = 0;
    for (int i = 0; i < 12 && stolen < 14; i++) {
        hde64s hs; memset(&hs, 0, sizeof(hs));
        unsigned int len = hde64_disasm(theirs + stolen, &hs);
        if (!len || (hs.flags & F_ERROR)) { printf("FAIL hde64\n"); return 1; }
        if ((hs.flags & F_DISP32) && (hs.modrm & 0xC7) == 0x05) { printf("FAIL prologo RIP-relativo\n"); return 1; }
        stolen += (int)len;
    }
    printf("MEASURE hook target=0x%llX stolen=%d\n", target, stolen);

    int d = 0;
    memcpy(blob + d, theirs, stolen); d += stolen;                       // trampolim: prologo original
    blob[d++] = 0xFF; blob[d++] = 0x25; blob[d++] = 0; blob[d++] = 0; blob[d++] = 0; blob[d++] = 0;
    { unsigned long long backp = target + stolen; memcpy(blob + d, &backp, 8); d += 8; }
    int detour_off = d;
    // detour: chama o stub, grava o EAX devolvido e o magic, e volta
    blob[d++] = 0x9C;                                                     // pushfq
    blob[d++] = 0x50; blob[d++] = 0x51; blob[d++] = 0x52;                 // push rax rcx rdx
    // CARIMBO DE ENTRADA (data+0x30) ANTES de qualquer logica: se o processo morrer com este
    // valor zerado, o detour nao chegou a rodar; se estiver 0xDEADBEEF, rodou.
    blob[d++] = 0x48; blob[d++] = 0xB8; memcpy(blob + d, &data_addr, 8); d += 8;
    blob[d++] = 0x48; blob[d++] = 0xBA; { unsigned long long st = 0xDEADBEEFULL;
        memcpy(blob + d, &st, 8); d += 8; }                               // mov rdx,0xDEADBEEF
    blob[d++] = 0x48; blob[d++] = 0x89; blob[d++] = 0x50; blob[d++] = 0x30;   // mov [rax+0x30],rdx
    blob[d++] = 0x48; blob[d++] = 0xFF; blob[d++] = 0x40; blob[d++] = 0x38;   // inc qword [rax+0x38]
    blob[d++] = 0x48; blob[d++] = 0xFF; blob[d++] = 0x40; blob[d++] = 0x28;   // inc qword [rax+0x28]
    blob[d++] = 0x48; blob[d++] = 0x83; blob[d++] = 0xEC; blob[d++] = 0x20; // sub rsp,0x20 (sombra)
    blob[d++] = 0x48; blob[d++] = 0xB8; memcpy(blob + d, &stub_addr, 8); d += 8;  // mov rax,stub
    blob[d++] = 0xFF; blob[d++] = 0xD0;                                   // call rax
    blob[d++] = 0x48; blob[d++] = 0xB9; memcpy(blob + d, &data_addr, 8); d += 8;  // mov rcx,data
    blob[d++] = 0x89; blob[d++] = 0x41; blob[d++] = 0x20;                 // mov [rcx+0x20],eax (retorno)
    blob[d++] = 0x48; blob[d++] = 0xB8; { unsigned long long mv = 0xB1B1B1B1B1ULL;
        memcpy(blob + d, &mv, 8); d += 8; }                               // mov rax,magic
    blob[d++] = 0x48; blob[d++] = 0x89; blob[d++] = 0x41; blob[d++] = 0x18; // mov [rcx+0x18],rax
    blob[d++] = 0x48; blob[d++] = 0x83; blob[d++] = 0xC4; blob[d++] = 0x20; // add rsp,0x20
    // CARIMBO DE SAIDA (data+0x40): distingue "entrou e voltou" de "entrou e morreu dentro".
    blob[d++] = 0x48; blob[d++] = 0xB8; memcpy(blob + d, &data_addr, 8); d += 8;
    blob[d++] = 0x48; blob[d++] = 0xBA; { unsigned long long st = 0xFEEDFACEULL;
        memcpy(blob + d, &st, 8); d += 8; }                               // mov rdx,0xFEEDFACE
    blob[d++] = 0x48; blob[d++] = 0x89; blob[d++] = 0x50; blob[d++] = 0x40;   // mov [rax+0x40],rdx
    blob[d++] = 0x48; blob[d++] = 0xFF; blob[d++] = 0x48; blob[d++] = 0x28;   // dec qword [rax+0x28]
    blob[d++] = 0x5A; blob[d++] = 0x59; blob[d++] = 0x58;                 // pop rdx rcx rax
    blob[d++] = 0x9D;                                                     // popfq
    blob[d++] = 0x48; blob[d++] = 0xB8; memcpy(blob + d, &tramp_addr, 8); d += 8;  // mov rax,tramp
    blob[d++] = 0xFF; blob[d++] = 0xE0;                                   // jmp rax
    if (!WriteProcessMemory(hp, (void*)(ULONG_PTR)tramp_addr, blob, d, &bw) || bw != (SIZE_T)d) { printf("FAIL wpm blob\n"); return 1; }
    printf("MEASURE stub_addr=0x%llX tramp_addr=0x%llX\n", stub_addr, tramp_addr);
    printf("MEASURE detour_bytes=%d detour_off=%d\n", d, detour_off);

    unsigned char patch[14] = {0xFF, 0x25, 0, 0, 0, 0};
    unsigned long long dest = tramp_addr + detour_off;
    memcpy(patch + 6, &dest, 8);
    DWORD oldp = 0;
    if (!VirtualProtectEx(hp, (void*)(ULONG_PTR)target, 16, PAGE_EXECUTE_READWRITE, &oldp)) { printf("FAIL vprotect err=%lu\n", GetLastError()); return 1; }
    BOOL wp = WriteProcessMemory(hp, (void*)(ULONG_PTR)target, patch, 14, &bw);
    printf("MEASURE patch.write err=%lu wrote=%llu\n", wp ? 0 : GetLastError(), (unsigned long long)bw);
    VirtualProtectEx(hp, (void*)(ULONG_PTR)target, 16, oldp, &oldp);
    unsigned char chk[16] = {0};
    ReadProcessMemory(hp, (void*)(ULONG_PTR)target, chk, 16, &rd);
    printf("MEASURE patch.readback_equal=%s\n", !memcmp(chk, patch, 14) ? "sim" : "nao");

    // ---- 5. bombeia mensagens para o alvo chamar a API hookada
    struct P { DWORD pid; int n; } pp = { pid, 0 };
    EnumWindows([](HWND hw, LPARAM lp) -> BOOL {
        P* c = (P*)lp; DWORD op = 0;
        GetWindowThreadProcessId(hw, &op);
        if (op == c->pid) {
            for (int i = 0; i < 60; i++) {
                PostMessageA(hw, WM_NULL, 0, 0);
                PostMessageA(hw, WM_PAINT, 0, 0);
                SendMessageTimeoutA(hw, WM_NULL, 0, 0, SMTO_ABORTIFHUNG, 100, NULL);
                Sleep(20);
            }
            c->n++;
        }
        return TRUE;
    }, (LPARAM)&pp);
    printf("MEASURE windows=%d\n", pp.n);
    Sleep(1000);

    // ---- 5b. monitor: 3 s observando vida do alvo + carimbos (post-mortem sem dump)
    unsigned long long stamps[10] = {0};
    DWORD exit_code = 0xFFFFFFFF;
    int died_at_ms = -1;
    for (int t = 0; t < 30; t++) {
        DWORD w = WaitForSingleObject(hp, 0);
        ReadProcessMemory(hp, data, stamps, sizeof(stamps), &rd);
        if (t % 5 == 0) {
            printf("MEASURE t=%dms entry=0x%llX exit=0x%llX dispatch=%llu busy=%llu\n",
                   t * 100, stamps[6], stamps[8], stamps[7], stamps[5]);
        }
        if (w == WAIT_OBJECT_0) {
            GetExitCodeProcess(hp, &exit_code);
            died_at_ms = t * 100;
            printf("MEASURE alvo_morreu_ms=%d exit_code=0x%lX\n", died_at_ms, exit_code);
            break;
        }
        Sleep(100);
    }
    if (died_at_ms < 0) { GetExitCodeProcess(hp, &exit_code); printf("MEASURE alvo_vivo_apos_3000ms=sim exit_code=STILL_ACTIVE(0x%lX)\n", exit_code); }

    unsigned long long out[4] = {0, 0, 0, 0};
    ReadProcessMemory(hp, data, out, 32, &rd);
    unsigned long long magic = out[3] ? out[3] : 0;   // +0x18 = indice 3
    unsigned long long sum = 0, retv = 0;
    ReadProcessMemory(hp, (char*)data + 0x10, &sum, 8, &rd);
    ReadProcessMemory(hp, (char*)data + 0x20, &retv, 8, &rd);
    printf("MEASURE sum=0x%llX esperado=0x3333\n", sum);
    printf("MEASURE ret_eax=0x%llX esperado=0x600D\n", retv & 0xFFFFFFFFULL);
    printf("MEASURE magic=0x%llX esperado=0xB1B1B1B1B1\n", magic);

    int executed = (magic == 0xB1B1B1B1B1ULL);
    int computed = (sum == 0x3333ULL);
    int returned = ((retv & 0xFFFFFFFFULL) == 0x600DULL);

    if (died_at_ms >= 0) {
        printf("MEASURE post_mortem entry_stamp=0x%llX exit_stamp=0x%llX dispatch=%llu\n",
               stamps[6], stamps[8], stamps[7]);
        printf("B1=FAIL (alvo morreu em %d ms, exit_code=0x%lX, entry_stamp=0x%llX)\n",
               died_at_ms, exit_code, stamps[6]);
        CloseHandle(hp);
        return 4;
    }
    if (!keep) {
        // A retirada enquanto uma thread esta' DENTRO do detour executa bytes sobrescritos: e' a
        // race que o hv_patch documenta. Aqui ela e' MEDIDA: espera [data+0x28] ficar zerado.
        unsigned long long busy = 1;
        int idle_reads = 0;
        for (int i = 0; i < 200; i++) {
            ReadProcessMemory(hp, (char*)data + 0x28, &busy, 8, &rd);
            idle_reads = (busy == 0) ? idle_reads + 1 : 0;
            if (idle_reads >= 5) break;
            Sleep(10);
        }
        printf("MEASURE detour_busy_last=%llu idle_ok=%s\n", busy, idle_reads >= 5 ? "sim" : "nao");
        DWORD o2 = 0;
        VirtualProtectEx(hp, (void*)(ULONG_PTR)target, 16, PAGE_EXECUTE_READWRITE, &o2);
        WriteProcessMemory(hp, (void*)(ULONG_PTR)target, theirs, stolen, &bw);
        VirtualProtectEx(hp, (void*)(ULONG_PTR)target, 16, o2, &o2);
        printf("MEASURE patch.removed=1\n");
    }
    CloseHandle(hp);
    printf("B1=%s (escrita=%s execucao=%s soma=%s retorno=%s)\n",
           (write_proven && executed && computed && returned) ? "PASS" : "FAIL",
           write_proven ? "ok" : "nao", executed ? "ok" : "nao", computed ? "ok" : "nao", returned ? "ok" : "nao");
    return (write_proven && executed && computed && returned) ? 0 : 3;
}