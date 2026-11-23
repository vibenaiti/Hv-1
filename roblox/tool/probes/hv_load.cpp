// hv_load.cpp — host in-process do HV-2 (sem LoadLibrary, sem thread, sem contexto).
//
// Arquitetura medida em 2026-11-14:
//   * thread criada de fora morre (0xC000071C)  -> nao pode CreateThread remoto
//   * SetContextThread cross-process trunca RIP -> nao pode hijack
//   * hot-patch de funcao quente roda nas threads existentes -> ESSE e o vetor
// Este programa: mapeia mo-client.dll a mao dentro do alvo (relocs + IAT resolvida na base do
// ALVO), instala um detour em user32!PeekMessageW que (1) na primeira chamada invoca o
// DllMain(ATTACH) da imagem mapeada e (2) a cada chamada invoca o export HvTick().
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

// ---------- v1.70: registro da imagem mapeada (reuso/liberacao no proximo load) ----------
// Antes (v1.69): cada load alocava imagem+pagina+estado NOVOS e a imagem anterior ficava no alvo
// (vazamento medido: +3,2 MB por injecao, 14 injecoes = +44,9 MB). Agora: mesmo pid -> valida a
// imagem anterior e REUSA a regiao (reescreve a imagem); se nao validar, LIBERA e aloca nova.
struct Reg { DWORD pid; unsigned long long base, page, state; unsigned int imgsz; unsigned int run;
             unsigned long long hook; unsigned char orig[24]; unsigned int nbytes; };
static void reg_read(Reg* r) {
    memset(r, 0, sizeof(*r));
    HANDLE f = CreateFileA("C:\\hv\\hv_load-reg.txt", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) return;
    char b[1024] = {0}; DWORD got = 0;
    if (!ReadFile(f, b, sizeof(b) - 1, &got, NULL)) got = 0;
    CloseHandle(f);
    b[got] = 0;
    char orighex[64] = {0};
    sscanf(b, "pid=%lu base=0x%llX page=0x%llX state=0x%llX imgsz=%u run=%u hook=0x%llX nbytes=%u orig=%48s",
           &r->pid, &r->base, &r->page, &r->state, &r->imgsz, &r->run, &r->hook, &r->nbytes, orighex);
    if (r->nbytes > 24) r->nbytes = 24;
    for (unsigned i = 0; i < r->nbytes; i++) {
        unsigned v = 0;
        if (sscanf(orighex + i * 2, "%2X", &v) != 1) break;
        r->orig[i] = (unsigned char)v;
    }
}
static void reg_write(const Reg* r) {
    char oh[64] = {0};
    for (unsigned i = 0; i < r->nbytes && i < 24; i++) sprintf(oh + i * 2, "%02X", r->orig[i]);
    char b[1024];
    int n = sprintf(b, "pid=%lu base=0x%llX page=0x%llX state=0x%llX imgsz=%u run=%u hook=0x%llX nbytes=%u orig=%s\n",
                    (unsigned long)r->pid, r->base, r->page, r->state, r->imgsz, r->run, r->hook, r->nbytes, oh);
    HANDLE f = CreateFileA("C:\\hv\\hv_load-reg.txt", GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) return;
    DWORD w = 0; WriteFile(f, b, (DWORD)n, &w, NULL); CloseHandle(f);
}
// a regiao em `base` ainda contem a NOSSA imagem? MZ + PE + SizeOfImage + fingerprint de 64 bytes da .text.
static int img_valid(HANDLE hp, unsigned long long base, unsigned int imgsz, const unsigned char* img, unsigned int fp_va) {
    MEMORY_BASIC_INFORMATION mbi; memset(&mbi, 0, sizeof(mbi));
    if (!VirtualQueryEx(hp, (void*)(ULONG_PTR)base, &mbi, sizeof(mbi))) return 0;
    if (mbi.State != MEM_COMMIT || mbi.Type != MEM_PRIVATE) return 0;
    if ((unsigned long long)(ULONG_PTR)mbi.AllocationBase != base || (unsigned long long)mbi.RegionSize < imgsz) return 0;
    unsigned char hd[0x200] = {0}; SIZE_T r = 0;
    if (!ReadProcessMemory(hp, (void*)(ULONG_PTR)base, hd, 0x200, &r) || r != 0x200) return 0;
    if (hd[0] != 'M' || hd[1] != 'Z') return 0;
    int e_lfanew = *(int*)(hd + 0x3C);
    if (e_lfanew <= 0 || e_lfanew > 0x100) return 0;
    unsigned char sig[4] = {0}, soimg[4] = {0};
    if (!ReadProcessMemory(hp, (void*)(ULONG_PTR)(base + e_lfanew), sig, 4, &r) || r != 4) return 0;
    if (sig[0] != 'P' || sig[1] != 'E' || sig[2] || sig[3]) return 0;
    if (!ReadProcessMemory(hp, (void*)(ULONG_PTR)(base + e_lfanew + 0x50), soimg, 4, &r) || r != 4) return 0;
    if (*(unsigned int*)soimg != imgsz) return 0;
    unsigned char fp[64] = {0}, tgt[64] = {0};
    memcpy(fp, img + fp_va, 64);
    if (!ReadProcessMemory(hp, (void*)(ULONG_PTR)(base + fp_va), tgt, 64, &r) || r != 64) return 0;
    return memcmp(fp, tgt, 64) == 0;
}
// liberacao explicita: so' solta regiao PRIVATE/COMMIT cujo BaseAddress e' exatamente `addr` (nunca as cegas).
static int free_region(HANDLE hp, unsigned long long addr, int require_pe) {
    if (!addr) return 0;
    MEMORY_BASIC_INFORMATION mbi; memset(&mbi, 0, sizeof(mbi));
    if (!VirtualQueryEx(hp, (void*)(ULONG_PTR)addr, &mbi, sizeof(mbi))) return 0;
    if (mbi.State != MEM_COMMIT || mbi.Type != MEM_PRIVATE) return 0;
    if ((unsigned long long)(ULONG_PTR)mbi.BaseAddress != addr) return 0;
    if (require_pe) {
        unsigned char mz[2] = {0}; SIZE_T r = 0;
        if (!ReadProcessMemory(hp, (void*)(ULONG_PTR)addr, mz, 2, &r) || r != 2) return 0;
        if (mz[0] != 'M' || mz[1] != 'Z') return 0;
    }
    return VirtualFreeEx(hp, (void*)(ULONG_PTR)addr, 0, MEM_RELEASE) ? 1 : 0;
}

struct Emit {
    unsigned char b[2048]; int n;
    void u8(unsigned v) { b[n++] = (unsigned char)v; }
    void u32(unsigned v) { memcpy(b + n, &v, 4); n += 4; }
    void u64(unsigned long long v) { memcpy(b + n, &v, 8); n += 8; }
    void movabs(int r, unsigned long long v) {
        u8(r >= 8 ? 0x49 : 0x48); u8(0xB8 + (r & 7)); u64(v);
    }
    void sub_rsp(unsigned v) { u8(0x48); u8(0x83); u8(0xEC); u8(v); }
    void add_rsp(unsigned v) { u8(0x48); u8(0x83); u8(0xC4); u8(v); }
    void call_rax() { u8(0xFF); u8(0xD0); }
    void push_reg(int r) {
        if (r >= 8) { u8(0x41); u8(0x50 + (r & 7)); } else { u8(0x50 + r); }
    }
    void pop_reg(int r) {
        if (r >= 8) { u8(0x41); u8(0x58 + (r & 7)); } else { u8(0x58 + r); }
    }
};

int main(int argc, char** argv) {
    if (argc < 3) { printf("uso: hv_load.exe <pid|nome.exe> <dll local> [modulo!export] [--keep]\n"); return 2; }
    setvbuf(stdout, NULL, _IONBF, 0);
    DWORD pid = (argv[1][0] >= '0' && argv[1][0] <= '9') ? (DWORD)strtoul(argv[1], NULL, 10) : find_pid(argv[1]);
    if (!pid) { printf("FAIL alvo nao encontrado\n"); return 1; }
    const char* dllpath = argv[2];
    const char* spec = (argc > 3 && argv[3][0] != '-') ? argv[3] : "user32.dll!PeekMessageW";
    int keep = (argc > 3 && !strcmp(argv[argc - 1], "--keep"));
    // arquitetura de 2 estagios: o payload devolve o prologo e instala MinHook -> NAO podemos
    // restaurar os 14 bytes no fim (apagaria o hook do MinHook). Restaurar so com --restore.
    int restore = (argc > 3 && !strcmp(argv[argc - 1], "--restore"));
    // estagio do blob: 0=counter puro, 1=+pdata, 2=+HvBoot/MinHook, 3=+HvBoot/regime absoluto
    int stage = 2;
    for (int i = 1; i < argc - 1; i++) if (!strcmp(argv[i], "--stage")) stage = atoi(argv[i + 1]);
    char hdll[64] = {0}, hfunc[64] = {0};
    sscanf(spec, "%63[^!]!%63s", hdll, hfunc);
    const char* tickexport = "HvBoot";
    printf("ALVO pid=%lu dll=%s hook=%s!%s tick=%s\n", pid, dllpath, hdll, hfunc, tickexport);

    // ---------- 1. carrega o PE local e prepara a imagem ----------
    HANDLE f = CreateFileA(dllpath, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) { printf("FAIL abrir dll err=%lu\n", GetLastError()); return 1; }
    DWORD fsz = GetFileSize(f, NULL);
    unsigned char* raw = (unsigned char*)malloc(fsz);
    SIZE_T rd = 0;
    ReadFile(f, raw, fsz, (LPDWORD)&rd, NULL);
    SIZE_T rds = 0; (void)rds;
    CloseHandle(f);
    IMAGE_DOS_HEADER* dos = (IMAGE_DOS_HEADER*)raw;
    IMAGE_NT_HEADERS64* nt = (IMAGE_NT_HEADERS64*)(raw + dos->e_lfanew);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE || nt->Signature != IMAGE_NT_SIGNATURE) { printf("FAIL PE invalido\n"); return 1; }
    unsigned long long prefbase = nt->OptionalHeader.ImageBase;
    unsigned int imgsz = nt->OptionalHeader.SizeOfImage;
    unsigned int entry_rva = nt->OptionalHeader.AddressOfEntryPoint;
    printf("PE: prefbase=0x%llX image=0x%X entry_rva=0x%X secoes=%u imports=%u relocs=%u\n",
           prefbase, imgsz, entry_rva, nt->FileHeader.NumberOfSections,
           nt->OptionalHeader.DataDirectory[1].Size, nt->OptionalHeader.DataDirectory[5].Size);

    HANDLE hp = OpenProcess(PROCESS_ALL_ACCESS, FALSE, pid);
    if (!hp) { printf("FAIL OpenProcess err=%lu\n", GetLastError()); return 1; }

    // v1.70: imagem local montada ANTES da decisao de base (o fingerprint da .text valida o reuso)
    unsigned char* img = (unsigned char*)calloc(1, imgsz);
    memcpy(img, raw, nt->OptionalHeader.SizeOfHeaders);
    IMAGE_SECTION_HEADER* sec = IMAGE_FIRST_SECTION(nt);
    unsigned int fp_va = 0;
    for (unsigned i = 0; i < nt->FileHeader.NumberOfSections; i++) {
        if (sec[i].SizeOfRawData)
            memcpy(img + sec[i].VirtualAddress, raw + sec[i].PointerToRawData, sec[i].SizeOfRawData);
        if (!fp_va && (sec[i].Characteristics & IMAGE_SCN_MEM_EXECUTE) && sec[i].SizeOfRawData >= 64)
            fp_va = sec[i].VirtualAddress;
    }
    if (!fp_va) fp_va = 0x1000;

    // v1.70: REUSO/LIBERACAO da imagem mapeada anterior (mesmo pid) via hv_load-reg.txt
    Reg reg; reg_read(&reg);
    unsigned int run = reg.run + 1;
    // v1.70: AUTO-CURA da entrada — se o registro tem o prologoro original e a entrada atual e' o NOSSO
    // jmp (FF 25) de um load anterior interrompido (SEM-HIT nao passou / payload nao completou), devolve
    // o original AQUI, antes de qualquer leitura/decidiao. Sem isso o proximo load falha com
    // "prologo RIP-relativo" e a entrada fica apontando para pagina morta.
    if (reg.pid == pid && reg.hook && reg.nbytes >= 5) {
        unsigned char cur[32] = {0}; SIZE_T rr = 0;
        if (ReadProcessMemory(hp, (void*)(ULONG_PTR)reg.hook, cur, 32, &rr) && rr == 32
            && memcmp(cur, reg.orig, reg.nbytes) != 0 && cur[0] == 0xFF && cur[1] == 0x25) {
            DWORD oo = 0; SIZE_T bw2 = 0;
            VirtualProtectEx(hp, (void*)(ULONG_PTR)reg.hook, 16, PAGE_EXECUTE_READWRITE, &oo);
            WriteProcessMemory(hp, (void*)(ULONG_PTR)reg.hook, reg.orig, reg.nbytes, &bw2);
            VirtualProtectEx(hp, (void*)(ULONG_PTR)reg.hook, 16, oo, &oo);
            printf("HOOK: entrada ENVENENADA (FF25) -> prologoro original devolvido pelo registro (%u bytes)\n",
                   reg.nbytes);
        }
    }
    int reuse = 0, freed_base = 0, freed_ps = 0;
    if (reg.pid == pid && reg.base) {
        if (img_valid(hp, reg.base, imgsz, img, fp_va)) {
            reuse = 1;
            // v1.70: NAO liberar page/state antigos AQUI (a entrada pode ainda referenciar/apontar para
            // eles numa tentativa que falhou; um thread pode estar preso la dentro). O free e' DEFERIDO
            // para o fim, SO' depois do rc=999 do payload novo.
        } else {
            freed_base = free_region(hp, reg.base, 1);
            freed_ps = free_region(hp, reg.page, 0) + free_region(hp, reg.state, 0);
        }
        printf("REG: pid confere (%lu); validacao %s; liberadas base=%d page/state=%d (page/state deferidos no reuso)\n",
               (unsigned long)pid, reuse ? "OK (reuso)" : "FALHOU (aloca nova)", freed_base, freed_ps);
    } else if (reg.pid && reg.pid != pid) {
        printf("REG: pid %lu != alvo %lu (cliente trocou) — nada liberado\n", (unsigned long)reg.pid, (unsigned long)pid);
    } else {
        printf("REG: sem registro anterior (primeira injecao desta sessao)\n");
    }

    unsigned long long base = 0;
    if (reuse) {
        base = reg.base;
    } else {
        void* tbase = VirtualAllocEx(hp, NULL, imgsz, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
        if (!tbase) { printf("FAIL VirtualAllocEx imagem err=%lu\n", GetLastError()); return 1; }
        base = (unsigned long long)(ULONG_PTR)tbase;
    }
    unsigned long long delta = base - prefbase;
    printf("REUSE=%d imagem no alvo: 0x%llX (delta=0x%llX) RUN_ID=%u\n", reuse, base, delta, run);

    // ---------- 2. relocations ----------
    int nrel = 0;
    {   IMAGE_DATA_DIRECTORY* d = &nt->OptionalHeader.DataDirectory[5];
        if (delta && d->Size) {
            IMAGE_BASE_RELOCATION* r = (IMAGE_BASE_RELOCATION*)(img + d->VirtualAddress);
            unsigned char* end = img + d->VirtualAddress + d->Size;
            while ((unsigned char*)r < end && r->SizeOfBlock) {
                unsigned cnt = (r->SizeOfBlock - 8) / 2;
                unsigned short* e = (unsigned short*)(r + 1);
                for (unsigned i = 0; i < cnt; i++) {
                    unsigned type = e[i] >> 12, off = e[i] & 0xFFF;
                    if (type == IMAGE_REL_BASED_DIR64) {
                        unsigned long long* p = (unsigned long long*)(img + r->VirtualAddress + off);
                        *p += delta; nrel++;
                    } else if (type == IMAGE_REL_BASED_HIGHLOW) {
                        unsigned int* p = (unsigned int*)(img + r->VirtualAddress + off);
                        *p += (unsigned int)delta; nrel++;
                    }
                }
                r = (IMAGE_BASE_RELOCATION*)((unsigned char*)r + r->SizeOfBlock);
            }
        } }
    printf("relocations aplicadas=%d\n", nrel);

    // ---------- 3. IAT resolvida NA BASE DO ALVO (medida, nao suposta) ----------
    int nimp = 0, nmiss = 0;
    {   IMAGE_DATA_DIRECTORY* d = &nt->OptionalHeader.DataDirectory[1];
        if (d->Size) {
            IMAGE_IMPORT_DESCRIPTOR* imp = (IMAGE_IMPORT_DESCRIPTOR*)(img + d->VirtualAddress);
            for (; imp->Name; imp++) {
                const char* dll = (const char*)(img + imp->Name);
                unsigned long long tl = 0, th = 0;
                if (!module_range(pid, dll, &tl, &th)) {
                    printf("  MISSING no alvo: %s\n", dll); nmiss++; continue;
                }
                HMODULE hl = LoadLibraryA(dll);
                if (!hl) { printf("  FAIL LoadLibrary local %s\n", dll); nmiss++; continue; }
                unsigned long long ol = (unsigned long long)(ULONG_PTR)hl;
                IMAGE_THUNK_DATA64* thunk = (IMAGE_THUNK_DATA64*)(img + (imp->OriginalFirstThunk ? imp->OriginalFirstThunk : imp->FirstThunk));
                IMAGE_THUNK_DATA64* iat = (IMAGE_THUNK_DATA64*)(img + imp->FirstThunk);
                for (; thunk->u1.AddressOfData; thunk++, iat++) {
                    if (thunk->u1.Ordinal & IMAGE_ORDINAL_FLAG64) { printf("  ordinal nao suportado\n"); nmiss++; continue; }
                    IMAGE_IMPORT_BY_NAME* ibn = (IMAGE_IMPORT_BY_NAME*)(img + thunk->u1.AddressOfData);
                    FARPROC p = GetProcAddress(hl, (const char*)ibn->Name);
                    if (!p) { printf("  MISSING export %s!%s\n", dll, ibn->Name); nmiss++; continue; }
                    iat->u1.Function = tl + (unsigned long long)((ULONG_PTR)p - ol);
                    nimp++;
                }
            }
        } }
    printf("imports resolvidos=%d faltando=%d\n", nimp, nmiss);
    if (nmiss) { printf("ABORTA: imagem nao ficaria integra (sem fallback silencioso)\n"); return 1; }

    // ---------- 4. escreve a imagem ----------
    SIZE_T bw = 0;
    if (!WriteProcessMemory(hp, (void*)(ULONG_PTR)base, img, imgsz, &bw) || bw != (SIZE_T)imgsz) {
        printf("FAIL WriteProcessMemory imagem (bw=%llu/%u) err=%lu\n", (unsigned long long)bw, imgsz, GetLastError());
        return 1;
    }
    printf("imagem escrita (%u bytes)\n", imgsz);

    // endereco do export de tick no alvo (RVA calculado do export directory da imagem local)
    unsigned long long tick_addr = 0;
    {   IMAGE_DATA_DIRECTORY* d = &nt->OptionalHeader.DataDirectory[0];
        if (d->Size) {
            IMAGE_EXPORT_DIRECTORY* ed = (IMAGE_EXPORT_DIRECTORY*)(img + d->VirtualAddress);
            DWORD* names = (DWORD*)(img + ed->AddressOfNames);
            WORD* ords = (WORD*)(img + ed->AddressOfNameOrdinals);
            DWORD* funcs = (DWORD*)(img + ed->AddressOfFunctions);
            for (DWORD i = 0; i < ed->NumberOfNames; i++) {
                const char* nm = (const char*)(img + names[i]);
                if (!strcmp(nm, tickexport)) { tick_addr = base + funcs[ords[i]]; break; }
            }
        } }
    if (!tick_addr) { printf("FAIL export %s nao encontrado na dll\n", tickexport); return 1; }
    unsigned long long entry_addr = base + entry_rva;
    printf("DllMain=0x%llX %s=0x%llX\n", entry_addr, tickexport, tick_addr);

    // ---------- 5. pagina de estado + detour ----------
    void* page = VirtualAllocEx(hp, NULL, 0x4000, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    void* state = VirtualAllocEx(hp, NULL, 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!page || !state) { printf("FAIL VirtualAllocEx page/state\n"); return 1; }
    unsigned long long zero = 0;
    WriteProcessMemory(hp, state, &zero, 8, NULL);            // [0]  = contador de ticks
    WriteProcessMemory(hp, (char*)state + 8, &zero, 8, NULL); // [8]  = flag init do DllMain
    WriteProcessMemory(hp, (char*)state + 88, &zero, 8, NULL); // [88] = reservado (zero em imagem nova)
    {   unsigned long long rid = (unsigned long long)run;
        WriteProcessMemory(hp, (char*)state + 96, &rid, 8, NULL); } // [96] = RUN_ID do payload (proof)

    // hook: prologo do export do alvo
    unsigned long long tlo = 0, thi = 0;
    if (!module_range(pid, hdll, &tlo, &thi)) { printf("FAIL %s nao carregado no alvo\n", hdll); return 1; }
    HMODULE hloc = LoadLibraryA(hdll);
    FARPROC pexp = GetProcAddress(hloc, hfunc);
    if (!pexp) { printf("FAIL export %s!%s\n", hdll, hfunc); return 1; }
    unsigned long long rva_f = (unsigned long long)((ULONG_PTR)pexp - (ULONG_PTR)hloc);
    unsigned long long target = tlo + rva_f;

    unsigned char theirs[32] = {0};
    if (!ReadProcessMemory(hp, (void*)(ULONG_PTR)target, theirs, 32, &rd)) { printf("FAIL rpm prologo\n"); return 1; }
    int stolen = 0;
    for (int i = 0; i < 12 && stolen < 14; i++) {
        hde64s hs; memset(&hs, 0, sizeof(hs));
        unsigned int len = hde64_disasm(theirs + stolen, &hs);
        if (!len || (hs.flags & F_ERROR)) { printf("FAIL hde64\n"); return 1; }
        if ((hs.flags & F_DISP32) && (hs.modrm & 0xC7) == 0x05) { printf("FAIL prologo RIP-relativo\n"); return 1; }
        stolen += (int)len;
    }
    printf("hook em 0x%llX stolen=%d\n", target, stolen);
    if (stolen < 14) { printf("FAIL prologo curto\n"); return 1; }

    unsigned long long page_base = (unsigned long long)(ULONG_PTR)page;
    unsigned long long st = (unsigned long long)(ULONG_PTR)state;
    unsigned long long tramp = page_base;
    unsigned long long detour = page_base + 64;   // folga

    // trampolim: instrucoes roubadas + jmp de volta
    Emit T; memset(&T, 0, sizeof(T));
    memcpy(T.b, theirs, stolen); T.n = stolen;
    T.u8(0xFF); T.u8(0x25); T.u32(0); T.u64(target + stolen);

    // entrega ao payload o prologo ORIGINAL + a base da imagem: ele devolve os bytes e instala o
    // hook permanente via MinHook (arquitetura de 2 estagios: bootstrap aqui, regime no MinHook)
    {   char* st2 = (char*)state;
        unsigned long long nb = (unsigned long long)stolen;
        WriteProcessMemory(hp, st2 + 16, theirs, stolen, NULL);
        WriteProcessMemory(hp, st2 + 40, &nb, 8, NULL);
        WriteProcessMemory(hp, st2 + 48, &base, 8, NULL);
        // st+72 = trampolim (8 bytes, ocupa 72..79), st+80 = estagio — NAO usar 76: sobrepoe 4 bytes: o payload precisa dos dois para instalar o regime
        // absoluto (jmp de 14 bytes apontando para o proprio export dele)
        WriteProcessMemory(hp, st2 + 72, &tramp, 8, NULL);
        unsigned long long stg = (unsigned long long)stage;
        WriteProcessMemory(hp, st2 + 80, &stg, 8, NULL);
        printf("estado: prologo original em st+16 (%d bytes), base em st+48, tramp=%llX stage=%d\n",
               stolen, tramp, stage);
        {   // readback: separa "escrita errada" de "leitura errada" no payload
            unsigned long long rb72 = 0, rb76 = 0, rb48 = 0;
            ReadProcessMemory(hp, st2 + 72, &rb72, 8, NULL);
            ReadProcessMemory(hp, st2 + 80, &rb76, 8, NULL);
            ReadProcessMemory(hp, st2 + 48, &rb48, 8, NULL);
            printf("readback st+48=%llX st+72=%llX st+76=%llX (esperado %llX / %llX / %d)\n",
                   rb48, rb72, rb76, base, tramp, stage);
            // teste de padrao: separa "valor errado" de "escrita que perde bytes"
            unsigned long long pat = 0xCAFEBABEDEADBEEFULL, rp = 0;
            SIZE_T wb = 0;
            BOOL okw = WriteProcessMemory(hp, st2 + 72, &pat, 8, &wb);
            ReadProcessMemory(hp, st2 + 72, &rp, 8, NULL);
            printf("padrao st+72: ok=%d written=%llu lido=%llX (esperado CAFEBABEDEADBEEF)\n",
                   (int)okw, (unsigned long long)wb, rp);
            // reescreve os valores reais depois do teste
            WriteProcessMemory(hp, st2 + 72, &tramp, 8, NULL);
            WriteProcessMemory(hp, st2 + 80, &stg, 8, NULL);
            unsigned long long rb72b = 0;
            ReadProcessMemory(hp, st2 + 72, &rb72b, 8, NULL);
            printf("releitura st+72=%llX (esperado %llX)\n", rb72b, tramp);
        }
    }

    // detour: preserva TODOS os volateis que usa, incrementa contador, inicializa DllMain uma vez e
    // chama HvTick. REGRA: nunca tocar em rbx/rbp/rsi/rdi/r12-r15 (callee-saved) — clobar um deles
    // faz o prologo de PeekMessageW salvar/devolver lixo ao chamador (foi o que degradou o cliente).
    Emit D; memset(&D, 0, sizeof(D));
    D.u8(0x9C);                                   // pushfq
    int vols[7] = {0, 1, 2, 8, 9, 10, 11};        // rax rcx rdx r8 r9 r10 r11
    for (int i = 0; i < 7; i++) D.push_reg(vols[i]);
    D.movabs(11, st);                             // r11 = state
    D.u8(0x4D); D.u8(0x8B); D.u8(0x03);           // mov r8,[r11]  (REX.W+W: 0x4D, 0x4C leria [rbx])
    D.u8(0x49); D.u8(0xFF); D.u8(0xC0);           // inc r8
    D.u8(0x4D); D.u8(0x89); D.u8(0x03);           // mov [r11],r8

    // tabela de excecao (.pdata) da imagem: sem registrar, __try/__except dentro do codigo mapeado
    // a mao NAO funciona (o unwinder nao acha a funcao) e o primeiro acesso protegido mata o processo.
    unsigned long long pdata_addr = 0; unsigned int pdata_count = 0;
    {   IMAGE_DATA_DIRECTORY* d = &nt->OptionalHeader.DataDirectory[3];
        if (d->Size) { pdata_addr = base + d->VirtualAddress; pdata_count = d->Size / 12; } }
    unsigned long long raf_addr = 0;
    {   unsigned long long nl = 0, nh = 0;
        HMODULE hnt = GetModuleHandleA("ntdll.dll");
        if (module_range(pid, "ntdll.dll", &nl, &nh) && hnt) {
            FARPROC p = GetProcAddress(hnt, "RtlAddFunctionTable");
            if (p) raf_addr = nl + (unsigned long long)((ULONG_PTR)p - (ULONG_PTR)hnt);
        } }
    printf("pdata=0x%llX entradas=%u RtlAddFunctionTable=0x%llX\n", pdata_addr, pdata_count, raf_addr);
    if (!raf_addr) { printf("AVISO: RtlAddFunctionTable nao resolvido (SEH no alvo vai falhar)\n"); }

    // bloco "init uma vez": SEM chamar entry point (CRT de imagem mapeada travou o thread, medido).
    // So registra .pdata (SEH) e marca a flag.
    // --stage N permite bisectar o blob: 0=counter puro, 1=+RtlAddFunctionTable, 2=+HvBoot (completo).
    // Sem isso, "morre" nao diz QUAL instrucao matou.
    int stage_b = 2;   // (declarado no topo; aqui so imprime)
    printf("stage=%d\n", stage);
    Emit K; memset(&K, 0, sizeof(K));
    if (stage >= 1) {
        K.u8(0x49); K.u8(0xC7); K.u8(0x43); K.u8(0x08); K.u32(1); // mov qword [r11+8],1
        if (raf_addr) {
            K.sub_rsp(0x28);
            K.movabs(1, pdata_addr);
            K.movabs(2, pdata_count);
            K.movabs(8, base);
            K.movabs(0, raf_addr);
            K.call_rax();
            K.add_rsp(0x28);
        }
    }
    if (stage >= 2) {
        // HvBoot(st): devolve o prologo original e instala o hook via MinHook (regime)
        K.sub_rsp(0x28);
        K.movabs(1, st);
        K.movabs(0, tick_addr);
        K.call_rax();
        K.add_rsp(0x28);
    }
    if (K.n > 0x7F) { printf("FAIL bloco init (%d)\n", K.n); return 1; }

    D.u8(0x49); D.u8(0x8B); D.u8(0x43); D.u8(0x08); // mov rax,[r11+8]   (flag)
    D.u8(0x48); D.u8(0x85); D.u8(0xC0);           // test rax,rax
    D.u8(0x75); D.u8((unsigned char)K.n);         // jnz <fim do bloco init>
    for (int i = 0; i < K.n; i++) D.u8(K.b[i]);

    // HvTick() — so no estagio completo (no stage 0/1 o objetivo e medir o frame de injecao)
    // rcx = st OBRIGATORIO: sem isso a 2a chamada roda com lixo de registrador volatil e morre
    // escrevendo em st+56 (medido: 0xC0000005 em endereco de ntdll).
    if (stage >= 2) {
        D.sub_rsp(0x28);   // 0x20 shadow + 8 pad: no call o RSP precisa ser 0 mod 16
        D.movabs(1, st);
        D.movabs(0, tick_addr);
        D.call_rax();
        D.add_rsp(0x28);
    }
    for (int i = 6; i >= 0; i--) D.pop_reg(vols[i]);
    D.u8(0x9D);                                   // popfq
    D.movabs(0, tramp);
    D.u8(0xFF); D.u8(0xE0);                       // jmp rax

    if (T.n > 64 || D.n > 0x1000) { printf("FAIL tamanho do blob\n"); return 1; }
    {   // dump do detour emitido (medir o byte real, nao a intencao)
        char dp[64]; sprintf(dp, "C:\\hv\\detour-stage%d.bin", stage);
        HANDLE df = CreateFileA(dp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        if (df != INVALID_HANDLE_VALUE) { DWORD w = 0; WriteFile(df, D.b, D.n, &w, NULL); CloseHandle(df); }
        printf("detour bytes (%d): ", D.n);
        for (int i = 0; i < D.n; i++) printf("%02X", D.b[i]);
        printf("\n");
    }
    if (!WriteProcessMemory(hp, (void*)(ULONG_PTR)tramp, T.b, T.n, &bw)) { printf("FAIL wpm tramp\n"); return 1; }
    if (!WriteProcessMemory(hp, (void*)(ULONG_PTR)detour, D.b, D.n, &bw)) { printf("FAIL wpm detour\n"); return 1; }
    printf("trampolim=0x%llX detour=0x%llX (%d bytes)\n", tramp, detour, D.n);

    unsigned char patch[14] = {0xFF, 0x25, 0, 0, 0, 0};
    memcpy(patch + 6, &detour, 8);
    DWORD oldp = 0;
    if (!VirtualProtectEx(hp, (void*)(ULONG_PTR)target, 16, PAGE_EXECUTE_READWRITE, &oldp)) { printf("FAIL vprotect\n"); return 1; }
    if (!WriteProcessMemory(hp, (void*)(ULONG_PTR)target, patch, 14, &bw)) { printf("FAIL wpm patch\n"); return 1; }
    // A pagina fica GRAVAVEL de proposito: no cliente o anti-tamper nega NtProtectVirtualMemory
    // DENTRO do processo (medido: boot:vprotect=0), e tanto o payload quanto o MinHook precisam
    // escrever ali depois. Deixamos como o injetor achou - o payload e o MinHook leem st+64.
    int restore_prot = 0, prot_after = 0;
    for (int i = 1; i < argc; i++) if (!strcmp(argv[i], "--restore-prot")) restore_prot = 1;
    // v1.68 (1.1): --prot-after devolve a protecao ORIGINAL da pagina do hook DEPOIS que o payload
    // concluiu (rc=999) e os bytes originais voltaram; sem a flag o comportamento historico fica intacto.
    for (int i = 1; i < argc; i++) if (!strcmp(argv[i], "--prot-after")) prot_after = 1;
    if (restore_prot) {
        VirtualProtectEx(hp, (void*)(ULONG_PTR)target, 16, oldp, &oldp);
        unsigned long long zero64 = 0;
        WriteProcessMemory(hp, (char*)state + 64, &zero64, 8, NULL);
        printf("protecao restaurada (--restore-prot) old=0x%lX\n", oldp);
    } else {
        unsigned long long one64 = 1;
        WriteProcessMemory(hp, (char*)state + 64, &one64, 8, NULL);
        printf("pagina do hook deixada GRAVAVEL (old=0x%lX) st+64=1\n", oldp);
    }
    printf("PATCH instalado em 0x%llX -> 0x%llX\n", target, detour);
    {   // confere o patch E o detour (medir, nao supor)
        unsigned char rb[16] = {0};
        SIZE_T rr = 0;
        ReadProcessMemory(hp, (void*)(ULONG_PTR)target, rb, 16, &rr);
        printf("readback patch: "); for (int i = 0; i < 8; i++) printf("%02X ", rb[i]);
        printf("%s\n", memcmp(rb, patch, 14) ? "-> PATCH AUSENTE" : "-> confirmado");
        unsigned char db[16] = {0};
        ReadProcessMemory(hp, (void*)(ULONG_PTR)detour, db, 16, &rr);
        printf("readback detour 0x%llX: ", detour);
        for (int i = 0; i < 16; i++) printf("%02X ", db[i]);
        printf("\n");
        unsigned char tb[8] = {0};
        ReadProcessMemory(hp, (void*)(ULONG_PTR)tramp, tb, 8, &rr);
        printf("readback tramp 0x%llX: ", tramp);
        for (int i = 0; i < 8; i++) printf("%02X ", tb[i]);
        printf("\n");
    }

    // ---------- 6. bombeia mensagens e mede ----------
    // Sem foco, o alvo nao chama PeekMessageW (medido: 2167/s em foco, 0/s fora). Bombear
    // WM_NULL/WM_PAINT faz o laco de mensagens rodar e o hook disparar mesmo em segundo plano.
    struct P { DWORD pid; };
    auto pump = [](DWORD pid_) {
        P pp = { pid_ };
        EnumWindows([](HWND hw, LPARAM lp) -> BOOL {
            P* c = (P*)lp; DWORD op = 0;
            GetWindowThreadProcessId(hw, &op);
            if (op == c->pid) {
                for (int i = 0; i < 6; i++) {
                    PostMessageA(hw, WM_NULL, 0, 0);
                    PostMessageA(hw, WM_PAINT, 0, 0);
                }
            }
            return TRUE;
        }, (LPARAM)&pp);
        // v1.70: alem das janelas, posta WM_NULL na fila de TODAS as threads do alvo — qualquer thread que
        // faca PeekMessageW/GetMessage (main, IME, input, webview) retira a mensagem e dispara o hook,
        // sem depender de existir janela top-level ativa.
        HANDLE ts = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
        if (ts != INVALID_HANDLE_VALUE) {
            THREADENTRY32 te; memset(&te, 0, sizeof(te)); te.dwSize = sizeof(te);
            if (Thread32First(ts, &te)) do {
                if (te.th32OwnerProcessID == pid_) {
                    PostThreadMessageA(te.th32ThreadID, WM_NULL, 0, 0);
                    PostThreadMessageA(te.th32ThreadID, WM_PAINT, 0, 0);
                }
            } while (Thread32Next(ts, &te));
            CloseHandle(ts);
        }
    };
    int pump_tries = 3;
    for (int i = 1; i < argc - 1; i++) if (!strcmp(argv[i], "--pump-tries")) pump_tries = atoi(argv[i + 1]);
    if (pump_tries < 1) pump_tries = 1;
    if (pump_tries > 8) pump_tries = 8;
    unsigned long long c0 = 0, c1 = 0, ini = 0;
    for (int tryi = 1; tryi <= pump_tries; tryi++) {
        if (tryi > 1) {
            // v1.70: SEM-HIT da tentativa anterior ja devolveu o prologoro; re-arma IDENTICO e re-pumpa.
            DWORD oz2 = 0; SIZE_T bw2 = 0;
            VirtualProtectEx(hp, (void*)(ULONG_PTR)target, 16, PAGE_EXECUTE_READWRITE, &oz2);
            WriteProcessMemory(hp, (void*)(ULONG_PTR)target, patch, 14, &bw2);
            printf("PUMP retry %d/%d: patch re-armado\n", tryi, pump_tries);
        }
        pump(pid);
    // MEDICAO INSTRUMENTADA: o delta=0 do handoff era ambiguo (nunca disparou x morreu no 1o disparo).
    // Amostra a cada 100 ms com (a) RPM ok/falhou, (b) contador, (c) flag, (d) rc do MinHook,
    // (e) vivo/morto e exit code. So assim "0 ticks" vira fato, nao inferencia.
    for (int i = 0; i < 30; i++) {
        Sleep(100);
        pump(pid);
        unsigned long long ctr = 0, flg = 0, rc = 0;
        SIZE_T r1 = ReadProcessMemory(hp, state, &ctr, 8, NULL);
        SIZE_T r2 = ReadProcessMemory(hp, (char*)state + 8, &flg, 8, NULL);
        SIZE_T r3 = ReadProcessMemory(hp, (char*)state + 56, &rc, 8, NULL);
        DWORD ws = WaitForSingleObject(hp, 0);
        DWORD ec = 0; GetExitCodeProcess(hp, &ec);
        printf("t=%4dms rpm[ctr=%d flag=%d rc=%d] ctr=%llu flag=%llu rc=%llu %s(exit=0x%lX)\n",
               100 * (i + 1), (int)(r1 ? 1 : 0), (int)(r2 ? 1 : 0), (int)(r3 ? 1 : 0),
               ctr, flg, rc, ws == WAIT_TIMEOUT ? "VIVO" : "MORTO", ec);
        if (ws != WAIT_TIMEOUT) { c0 = ctr; c1 = ctr; ini = flg; break; }
        if (i == 3) { c0 = ctr; ini = flg; }
        c1 = ctr;
        // v1.70: encurta a injecao quando o payload JA' concluiu (rc=999): a janela util do cliente
        // com protecao e' curta e o gate/sweep fazem varias injecoes dentro dela. O proof ja' esta
        // no disco neste ponto (MARK acontece antes do rc).
        if (r3 && rc == 999 && ctr > 0) { c0 = ctr; c1 = ctr; ini = flg; break; }
    }
        printf("TICKS(try %d) c0=%llu c1=%llu (delta=%llu) dllmain_rodou=%llu\n", tryi, c0, c1, c1 - c0, ini);
        if (c0 == 0 && c1 == 0 && tryi < pump_tries) continue;
        break;
    }
    printf("TICKS c0=%llu c1=%llu (delta=%llu) dllmain_rodou=%llu\n", c0, c1, c1 - c0, ini);
    // v1.69: AUTO-CURA — se o detour NUNCA disparou (nenhum hit do pump), o payload nao rodou e o
    // patch ficaria armado (envenenando o proximo load com "prologo RIP-relativo"). Devolve os bytes
    // originais imediatamente; comportamento com hits NAO muda.
    if (c0 == 0 && c1 == 0) {
        DWORD oz = 0;
        VirtualProtectEx(hp, (void*)(ULONG_PTR)target, 16, PAGE_EXECUTE_READWRITE, &oz);
        WriteProcessMemory(hp, (void*)(ULONG_PTR)target, theirs, stolen, &bw);
        VirtualProtectEx(hp, (void*)(ULONG_PTR)target, 16, oz, &oz);
        unsigned char rb0[16] = {0}; SIZE_T rq0 = 0;
        ReadProcessMemory(hp, (void*)(ULONG_PTR)target, rb0, stolen, &rq0);
        printf("SEM-HIT: patch devolvido ao original (auto-cura) ok=%d\n",
               (rq0 == (SIZE_T)stolen && memcmp(rb0, theirs, stolen) == 0) ? 1 : 0);
    }
    {   // codigo de retorno do MinHook gravado pelo payload (999 = ok)
        unsigned long long rc = 0;
        if (ReadProcessMemory(hp, (char*)state + 56, &rc, 8, NULL))
            printf("minhook_rc=%llu %s\n", rc, rc == 999 ? "(instalou)" : "(FALHOU)");
        else printf("minhook_rc=LEITURA-FALHOU (alvo morto antes de gravar)\n");
    }

    // v1.68 (1.1): higiene do hook — restaura a protecao original da pagina quando a entrada ja
    // voltou ao prologo (medido por readback), nunca com a entrada ainda patchada.
    if (prot_after) {
        unsigned char rb2[32] = {0}; SIZE_T rq = 0;
        int same = 0;
        if (ReadProcessMemory(hp, (void*)(ULONG_PTR)target, rb2, stolen, &rq) && rq == (SIZE_T)stolen)
            same = memcmp(rb2, theirs, stolen) == 0;
        unsigned long long rc9 = 0;
        ReadProcessMemory(hp, (char*)state + 56, &rc9, 8, NULL);
        if (same) {
            DWORD np2 = 0;
            // v1.68 (1.1): pino em PAGE_EXECUTE_READ (0x20) — prologo de codigo; valor pristino medido
            // na 1a injecao (old=0x20). Rodadas antigas (sem --prot-after) deixaram 0x40; nao herdar isso.
            VirtualProtectEx(hp, (void*)(ULONG_PTR)target, 16, 0x20, &np2);
            MEMORY_BASIC_INFORMATION mbi; memset(&mbi, 0, sizeof(mbi));
            VirtualQueryEx(hp, (void*)(ULONG_PTR)target, &mbi, sizeof(mbi));
            printf("protect pos-load: entrada RESTAURADA (== original), rc=%llu; protect anterior=0x%lX -> final=0x%lX (pin 0x20)\n",
                   rc9, (unsigned long)np2, (unsigned long)mbi.Protect);
        } else {
            printf("protect pos-load: entrada AINDA PATCHADA (rc=%llu): protecao NAO restaurada\n", rc9);
        }
    }

    // prova material: o log escrito pela DLL mapeada, de dentro do alvo
    {   HANDLE lf = CreateFileA("C:\\hv\\inject-proof.log", GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
        if (lf != INVALID_HANDLE_VALUE) {
            char buf[1024] = {0}; DWORD got = 0;
            ReadFile(lf, buf, sizeof(buf) - 1, &got, NULL);
            CloseHandle(lf);
            printf("--- inject-proof.log (%lu bytes) ---\n%s\n", got, buf);
        } else printf("AVISO: inject-proof.log nao existe (dll mapeada nao rodou HvTick)\n"); }

    {   // v1.70: LOAD INCOMPLETO? (o detour disparou mas o payload nao gravou rc=999) -> NAO deixar a
        // entrada armada: devolve o prologoro original e invalida a imagem no registro (proximo load
        // aloca NOVA). Sinaliza retry via exit code 3.
        unsigned long long rc2 = 0;
        int read_ok = ReadProcessMemory(hp, (char*)state + 56, &rc2, 8, NULL) ? 1 : 0;
        int alive = (WaitForSingleObject(hp, 0) == WAIT_TIMEOUT);
        // "comecou?" = o proof tem a linha pid=<alvo> (HvBoot grava no inicio). Sem proof = payload
        // nunca rodou (o caso a tratar). Script LONGO (proof presente, rc ainda 0) NAO e' incompleto.
        int started = 0;
        {   HANDLE pf = CreateFileA("C:\\hv\\vm-proof.log", GENERIC_READ, FILE_SHARE_READ|FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
            if (pf != INVALID_HANDLE_VALUE) {
                char pb[4096] = {0}; DWORD gp = 0;
                ReadFile(pf, pb, sizeof(pb) - 1, &gp, NULL); CloseHandle(pf);
                char needle[64]; sprintf(needle, "pid=%lu", (unsigned long)pid);
                if (strstr(pb, needle)) started = 1;
            }
        }
        if (read_ok && alive && rc2 == 999 && reg.pid == pid && reg.page) {
            // v1.70 (defer): agora sim — o payload novo completou; os page/state ANTERIORES podem sair.
            if ((unsigned long long)(ULONG_PTR)page != reg.page || (unsigned long long)(ULONG_PTR)state != reg.state) {
                int f1 = free_region(hp, reg.page, 0), f2 = free_region(hp, reg.state, 0);
                if (f1 || f2) printf("DEFER: page/state anteriores liberados (%d/%d)\n", f1, f2);
            }
        }
        if (read_ok && alive && rc2 != 999 && !started) {
            DWORD oo = 0; SIZE_T bw3 = 0;
            VirtualProtectEx(hp, (void*)(ULONG_PTR)target, 16, PAGE_EXECUTE_READWRITE, &oo);
            WriteProcessMemory(hp, (void*)(ULONG_PTR)target, theirs, stolen, &bw3);
            VirtualProtectEx(hp, (void*)(ULONG_PTR)target, 16, oo, &oo);
            printf("INCOMPLETO: payload nao gravou rc=999 (rc=%llu) — entrada devolvida; imagem invalidada para o proximo load\n", rc2);
            Reg wr; memset(&wr, 0, sizeof(wr));
            wr.pid = pid; wr.run = run; wr.imgsz = 0;   // base=0 -> proximo load aloca NOVA
            reg_write(&wr);
            CloseHandle(hp);
            return 3;
        } else if (read_ok && alive && rc2 == 999) {
            printf("COMPLETO: rc=999 (payload rodou ate o fim)\n");
        }
    }
    if (!keep && restore) {
        DWORD o2 = 0;
        VirtualProtectEx(hp, (void*)(ULONG_PTR)target, 16, PAGE_EXECUTE_READWRITE, &o2);
        WriteProcessMemory(hp, (void*)(ULONG_PTR)target, theirs, stolen, &bw);
        VirtualProtectEx(hp, (void*)(ULONG_PTR)target, 16, o2, &o2);
        printf("PATCH removido; imagem mapeada segue no alvo em 0x%llX\n", base);
    }
    {   // v1.70: registra a imagem para o proximo load (reuso) — escrito SO' no fim (mapa valido)
        Reg wr; memset(&wr, 0, sizeof(wr));
        wr.pid = pid; wr.base = base; wr.page = (unsigned long long)(ULONG_PTR)page;
        wr.state = (unsigned long long)(ULONG_PTR)state; wr.imgsz = imgsz; wr.run = run;
        wr.hook = target; wr.nbytes = (unsigned int)stolen;
        for (int i = 0; i < stolen && i < 24; i++) wr.orig[i] = theirs[i];
        reg_write(&wr);
        printf("REG salvo: base=0x%llX page=0x%llX state=0x%llX run=%u hook=0x%llX orig=%u bytes\n",
               wr.base, wr.page, wr.state, run, wr.hook, wr.nbytes);
    }
    CloseHandle(hp);
    return 0;
}