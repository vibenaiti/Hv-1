// hv_snoop.cpp — hook ESPIAO (pass-through) em N funcoes do alvo, com captura de argumentos.
//
// Por que existe: a tentativa anterior de CHAMAR o candidato a loader com uma ABI suposta derrubou o
// alvo (AV em 0x2691C19). A forma segura de descobrir a assinatura de uma funcao e' NAO chamar: deixa
// o proprio alvo chama-la e copia o que chegou nos registradores.
//
// O detour nao executa nada do alvo: salva os volateis, grava numa secao compartilhada (para a leitura
// sobreviver ao processo), restaura os volateis e cai no trampolim com os bytes roubados. Nenhuma
// dereferencia de ponteiro acontece DENTRO do alvo — quem le o que rcx/rdx/r8/r9 apontam e' o
// controlador, depois, com ReadProcessMemory (um ponteiro ruim vira erro de leitura, nao AV no alvo).
//
// Uso:
//   hv_snoop.exe <pid> --sites 0x2664200,0x2665690,... [--module NOME] [--shm Global\hv1_snoop]
//                      [--seconds 10] [--out snoop.json] [--pump] [--peek]
//   --peek   em vez de RVAs do modulo, espiona user32!PeekMessageW (site QUENTE) para validar o
//            mecanismo: se o self-test nao capturar, o problema e' o instrumento, nao o alvo frio.
//   --pump   bombeia WM_NULL/WM_PAINT nas janelas do alvo (para exercitar o site quente).
//
// Saida: linhas "MEASURE ..." + JSON com, por site: hits, rcx, rdx, r8, r9, rax, ret_addr e os 16
// primeiros bytes apontados por rdx e r8 (lidos DEPOIS, fora do alvo).
#include <windows.h>
#include <tlhelp32.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "hde64.h"

#define SNOOP_MAGIC 0x504F4F4E53563148ULL   /* "HV1SNOOP" */
#define MAX_SITES   8
#define SLOT_SIZE   0x50
#define HDR_SIZE    0x40
#define SHM_SIZE    0x1000

// slot: 0x00 hits | 0x08 rcx | 0x10 rdx | 0x18 r8 | 0x20 r9 | 0x28 rax | 0x30 ret_addr | 0x38 rva
#define S_HITS 0x00
#define S_RCX  0x08
#define S_RDX  0x10
#define S_R8   0x18
#define S_R9   0x20
#define S_RAX  0x28
#define S_RET  0x30
#define S_RVA  0x38
#define S_RSP  0x40   // RSP na ENTRADA da funcao (para stack scraping fora do alvo)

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

typedef LONG (WINAPI* pNtMapViewOfSection)(HANDLE, HANDLE, void**, ULONG_PTR, SIZE_T,
                                          PLARGE_INTEGER, SIZE_T*, ULONG, ULONG, ULONG);
#define VIEW_UNMAP 2

struct Site {
    unsigned long long rva, va, slot_va, tramp_va, detour_va, code_va;
    unsigned char orig[32];
    int stolen, ok;
    unsigned long long hits, rcx, rdx, r8, r9, rax, ret, rsp;
    unsigned char head_rdx[16], head_r8[16];
    int head_rdx_ok, head_r8_ok;
};

// emissor minimo
struct E {
    unsigned char b[512]; int n;
    E() : n(0) {}
    void u8(unsigned v) { b[n++] = (unsigned char)v; }
    void u32(unsigned v) { memcpy(b + n, &v, 4); n += 4; }
    void u64(unsigned long long v) { memcpy(b + n, &v, 8); n += 8; }
    void mov_rax(unsigned long long v) { u8(0x48); u8(0xB8); u64(v); }
    void ld_rdx_rsp(int off) { u8(0x48); u8(0x8B); u8(0x54); u8(0x24); u8((unsigned)off); }
    void st_rax_rdx(int off) { u8(0x48); u8(0x89); u8(0x50); u8((unsigned)off); }
};

// Monta o detour de UM site. Layout no bloco de codigo do site (0x2000):
//   +0x000 trampolim (bytes roubados + jmp [rip+0])
//   +0x100 detour
static int build_site(E* d, unsigned long long slot_va, unsigned long long tramp_va) {
    // salva volateis + flags. Ordem de push define os deslocamentos usados abaixo:
    //   [rsp+0x00]=r11 [0x08]=r10 [0x10]=r9 [0x18]=r8 [0x20]=rdx [0x28]=rcx [0x30]=rax [0x38]=flags
    //   [rsp+0x40]=endereco de retorno do chamador
    d->u8(0x9C);                                            // pushfq
    d->u8(0x50);                                            // push rax
    d->u8(0x51);                                            // push rcx
    d->u8(0x52);                                            // push rdx
    d->u8(0x41); d->u8(0x50);                               // push r8
    d->u8(0x41); d->u8(0x51);                               // push r9
    d->u8(0x41); d->u8(0x52);                               // push r10
    d->u8(0x41); d->u8(0x53);                               // push r11
    d->mov_rax(slot_va);
    d->u8(0x48); d->u8(0xFF); d->u8(0x00);                  // inc qword [rax]        (hits)
    d->ld_rdx_rsp(0x28); d->st_rax_rdx(S_RCX);              // rcx
    d->ld_rdx_rsp(0x20); d->st_rax_rdx(S_RDX);              // rdx
    d->ld_rdx_rsp(0x18); d->st_rax_rdx(S_R8);               // r8
    d->ld_rdx_rsp(0x10); d->st_rax_rdx(S_R9);               // r9
    d->ld_rdx_rsp(0x30); d->st_rax_rdx(S_RAX);              // rax de entrada
    d->ld_rdx_rsp(0x40); d->st_rax_rdx(S_RET);              // endereco de retorno (quem chamou)
    d->u8(0x48); d->u8(0x89); d->u8(0xE2);                   // mov rdx,rsp
    d->u8(0x48); d->u8(0x83); d->u8(0xC2); d->u8(0x40);      // add rdx,0x40  -> RSP na entrada
    d->st_rax_rdx(S_RSP);
    d->u8(0x41); d->u8(0x5B);                               // pop r11
    d->u8(0x41); d->u8(0x5A);                               // pop r10
    d->u8(0x41); d->u8(0x59);                               // pop r9
    d->u8(0x41); d->u8(0x58);                               // pop r8
    d->u8(0x5A);                                            // pop rdx
    d->u8(0x59);                                            // pop rcx
    d->u8(0x58);                                            // pop rax
    d->u8(0x9D);                                            // popfq
    d->mov_rax(tramp_va);
    d->u8(0xFF); d->u8(0xE0);                               // jmp rax
    return d->n;
}

struct Pump { volatile long* stop; DWORD pid; unsigned long long posts; };
static DWORD WINAPI pump_thread(LPVOID lp) {
    Pump* a = (Pump*)lp;
    while (!*a->stop) {
        EnumWindows([](HWND hw, LPARAM l) -> BOOL {
            Pump* a = (Pump*)l; DWORD op = 0;
            GetWindowThreadProcessId(hw, &op);
            if (op == a->pid) {
                for (int i = 0; i < 8 && !*a->stop; i++) {
                    PostMessageA(hw, WM_NULL, 0, 0);
                    PostMessageA(hw, WM_PAINT, 0, 0);
                    a->posts++;
                    Sleep(10);
                }
            }
            return TRUE;
        }, (LPARAM)a);
        Sleep(5);
    }
    return 0;
}

// JSON precisa de '\' escapado (o nome da secao e' "Global\hv1_snoop"); sem isso o proprio tool
// escreve JSON invalido e o consumidor morre em "Invalid \escape" -- pego na verificacao ad-hoc.
static void json_esc(FILE* f, const char* v) {
    for (const char* p = v; *p; p++) {
        if (*p == '\\' || *p == '"') { fputc('\\', f); fputc(*p, f); }
        else if ((unsigned char)*p < 0x20) fprintf(f, "\\u%04x", (unsigned)(unsigned char)*p);
        else fputc(*p, f);
    }
}

static int read_remote(HANDLE hp, unsigned long long va, unsigned char* buf, int n) {
    if (!va) return 0;
    SIZE_T got = 0;
    return ReadProcessMemory(hp, (void*)(ULONG_PTR)va, buf, n, &got) && got == (SIZE_T)n;
}

int main(int argc, char** argv) {
    if (argc < 3) {
        printf("uso: hv_snoop.exe <pid|nome.exe> --sites 0xRVA[,0xRVA...] [--module NOME]\n"
               "                    [--shm Global\\hv1_snoop] [--seconds 10] [--out arq.json]\n"
               "                    [--pump] [--peek]\n");
        return 2;
    }
    setvbuf(stdout, NULL, _IONBF, 0);

    DWORD pid = (argv[1][0] >= '0' && argv[1][0] <= '9') ? (DWORD)strtoul(argv[1], NULL, 10) : find_pid(argv[1]);
    if (!pid) { printf("FAIL alvo nao encontrado\n"); return 1; }

    const char* shm_name = "Global\\hv1_snoop";
    const char* out_json = "C:\\hv\\snoop.json";
    const char* modname = "RobloxPlayerBeta.exe";
    unsigned long long rvas[MAX_SITES];
    int nrva = 0;
    int seconds = 10, pump = 0, peek = 0, abs_va = 0;   // --abs: --sites ja' sao VA absolutos

    for (int i = 2; i < argc; i++) {
        if (!strcmp(argv[i], "--sites") && i + 1 < argc) {
            char* s = argv[++i];
            while (*s && nrva < MAX_SITES) {
                rvas[nrva++] = strtoull(s, &s, 0);
                if (*s == ',') s++;
                else break;
            }
        }
        if (!strcmp(argv[i], "--shm") && i + 1 < argc) shm_name = argv[++i];
        if (!strcmp(argv[i], "--out") && i + 1 < argc) out_json = argv[++i];
        if (!strcmp(argv[i], "--module") && i + 1 < argc) modname = argv[++i];
        if (!strcmp(argv[i], "--seconds") && i + 1 < argc) seconds = atoi(argv[++i]);
        if (!strcmp(argv[i], "--pump")) pump = 1;
        if (!strcmp(argv[i], "--peek")) peek = 1;
        if (!strcmp(argv[i], "--abs")) abs_va = 1;
    }

    HANDLE hp = OpenProcess(PROCESS_ALL_ACCESS, FALSE, pid);
    printf("MEASURE openprocess err=%lu pid=%lu\n", hp ? 0 : GetLastError(), pid);
    if (!hp) { printf("SNOOP=FAIL (OpenProcess)\n"); return 1; }

    unsigned long long base = 0, end = 0;
    if (peek) {
        HMODULE hloc = LoadLibraryA("user32.dll");
        FARPROC pe = GetProcAddress(hloc, "PeekMessageW");
        unsigned long long u_rva = (unsigned long long)((ULONG_PTR)pe - (ULONG_PTR)hloc);
        unsigned long long ulo = 0, uhi = 0;
        if (!module_range(pid, "user32.dll", &ulo, &uhi)) { printf("FAIL user32 ausente no alvo\n"); return 1; }
        rvas[0] = ulo + u_rva;   // aqui "rva" e' VA absoluto do modulo do sistema
        nrva = 1;
        printf("MEASURE peek=user32!PeekMessageW va=0x%llX (self-test quente)\n", rvas[0]);
    } else {
        if (!module_range(pid, modname, &base, &end)) { printf("FAIL modulo %s nao enumerado\n", modname); return 1; }
        printf("MEASURE module=%s base=0x%llX sites=%d\n", modname, base, nrva);
        if (!abs_va) for (int i = 0; i < nrva; i++) rvas[i] += base;   // --abs dispensa o rebase
    }
    if (!nrva) { printf("FAIL nenhum site\n"); return 1; }

    // ---- secao compartilhada (header + slots)
    HANDLE hMap = CreateFileMappingA(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0, SHM_SIZE, shm_name);
    if (!hMap) { printf("FAIL CreateFileMapping err=%lu\n", GetLastError()); return 1; }
    unsigned char* lv = (unsigned char*)MapViewOfFile(hMap, FILE_MAP_ALL_ACCESS, 0, 0, SHM_SIZE);
    if (!lv) { printf("FAIL MapViewOfFile err=%lu\n", GetLastError()); return 1; }
    memset(lv, 0, SHM_SIZE);
    unsigned long long magic = SNOOP_MAGIC;
    memcpy(lv, &magic, 8);
    unsigned long long ns = (unsigned long long)nrva;
    memcpy(lv + 8, &ns, 8);

    void* rview = NULL; SIZE_T vsize = 0;
    HMODULE ntd = GetModuleHandleA("ntdll.dll");
    pNtMapViewOfSection pMap = (pNtMapViewOfSection)GetProcAddress(ntd, "NtMapViewOfSection");
    LONG st = pMap ? pMap(hMap, hp, &rview, 0, 0, NULL, &vsize, VIEW_UNMAP, 0, PAGE_READWRITE) : -1;
    const char* shm_mode = "shared_section";
    printf("MEASURE shm.remote_map status=0x%lX view=%p size=%llu\n", (unsigned long)st, rview, (unsigned long long)vsize);
    if (st < 0 || !rview) {
        shm_mode = "target_alloc_only";
        rview = VirtualAllocEx(hp, NULL, SHM_SIZE, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        printf("MEASURE shm.fallback mode=target_alloc_only view=%p err=%lu\n", rview, rview ? 0 : GetLastError());
        if (!rview) { printf("SNOOP=FAIL\n"); return 1; }
    }
    unsigned long long rview_va = (unsigned long long)(ULONG_PTR)rview;
    SIZE_T w2 = 0;
    WriteProcessMemory(hp, rview, lv, SHM_SIZE, &w2);

    // ---- instala os hooks
    Site sites[MAX_SITES]; memset(sites, 0, sizeof(sites));
    int installed = 0;
    for (int i = 0; i < nrva; i++) {
        Site* s = &sites[i];
        s->va = rvas[i];
        s->rva = (peek || abs_va) ? rvas[i] : (rvas[i] - base);
        s->slot_va = rview_va + HDR_SIZE + (unsigned long long)i * SLOT_SIZE;
        { unsigned long long tag = s->rva; SIZE_T bw = 0;
          WriteProcessMemory(hp, (void*)(ULONG_PTR)(s->slot_va + S_RVA), &tag, 8, &bw); }

        SIZE_T rd = 0;
        if (!ReadProcessMemory(hp, (void*)(ULONG_PTR)s->va, s->orig, 32, &rd) || rd < 16) {
            printf("MEASURE site[%d] rva=0x%llX prologo ILEGIVEL err=%lu\n", i, s->rva, GetLastError());
            continue;
        }
        // tamanho roubado: >=14 B, sem RIP-relativo no meio
        int stolen = 0, bad = 0;
        for (int k = 0; k < 12 && stolen < 14; k++) {
            hde64s hs; memset(&hs, 0, sizeof(hs));
            unsigned int len = hde64_disasm(s->orig + stolen, &hs);
            if (!len || (hs.flags & F_ERROR)) { bad = 1; break; }
            if ((hs.flags & F_DISP32) && (hs.modrm & 0xC7) == 0x05) { bad = 1; break; }
            stolen += (int)len;
        }
        if (bad) { printf("MEASURE site[%d] rva=0x%llX prologo RIP-relativo/ilegivel: pulado\n", i, s->rva); continue; }
        s->stolen = stolen;

        s->code_va = (unsigned long long)(ULONG_PTR)VirtualAllocEx(hp, NULL, 0x2000,
                                                                  MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
        if (!s->code_va) { printf("FAIL valloc site[%d] err=%lu\n", i, GetLastError()); continue; }
        s->tramp_va = s->code_va;
        s->detour_va = s->code_va + 0x100;

        // trampolim: prologo original + jmp absoluto de volta
        E t;
        memcpy(t.b, s->orig, stolen); t.n = stolen;
        t.u8(0xFF); t.u8(0x25); t.u32(0); t.u64(s->va + stolen);
        SIZE_T bw = 0;
        if (!WriteProcessMemory(hp, (void*)(ULONG_PTR)s->tramp_va, t.b, t.n, &bw)) { printf("FAIL wpm tramp[%d]\n", i); continue; }

        E d;
        build_site(&d, s->slot_va, s->tramp_va);
        if (!WriteProcessMemory(hp, (void*)(ULONG_PTR)s->detour_va, d.b, d.n, &bw)) { printf("FAIL wpm detour[%d]\n", i); continue; }

        unsigned char patch[14] = { 0xFF, 0x25, 0, 0, 0, 0 };
        memcpy(patch + 6, &s->detour_va, 8);
        DWORD oldp = 0;
        if (!VirtualProtectEx(hp, (void*)(ULONG_PTR)s->va, 16, PAGE_EXECUTE_READWRITE, &oldp)) {
            printf("FAIL vprotect site[%d] err=%lu\n", i, GetLastError()); continue;
        }
        BOOL wp = WriteProcessMemory(hp, (void*)(ULONG_PTR)s->va, patch, 14, &bw);
        VirtualProtectEx(hp, (void*)(ULONG_PTR)s->va, 16, oldp, &oldp);
        printf("MEASURE site[%d] rva=0x%llX va=0x%llX stolen=%d detour=%d patch_write=%s\n",
               i, s->rva, s->va, stolen, d.n, wp ? "ok" : "falhou");
        s->ok = wp ? 1 : 0;
        installed += s->ok;
    }
    printf("MEASURE installed=%d/%d shm_mode=%s\n", installed, nrva, shm_mode);
    if (!installed) { printf("SNOOP=FAIL (nenhum hook)\n"); return 1; }

    // ---- janela de observacao
    volatile long stop = 0;
    Pump pa; pa.stop = &stop; pa.pid = pid; pa.posts = 0;
    HANDLE th = NULL;
    if (pump || peek) th = CreateThread(NULL, 0, pump_thread, &pa, 0, NULL);
    unsigned long long t0 = GetTickCount64();
    unsigned long long total = 0;
    while ((int)(GetTickCount64() - t0) < seconds * 1000) {
        total = 0;
        for (int i = 0; i < nrva; i++) {
            unsigned long long h = 0;
            memcpy(&h, lv + HDR_SIZE + i * SLOT_SIZE + S_HITS, 8);
            total += h;
        }
        if (WaitForSingleObject(hp, 0) == WAIT_OBJECT_0) { printf("MEASURE alvo_morreu_ms=%llu\n", GetTickCount64() - t0); break; }
        Sleep(50);
    }
    stop = 1;
    if (th) { WaitForSingleObject(th, 2000); CloseHandle(th); }
    unsigned long long elapsed = GetTickCount64() - t0;
    printf("MEASURE observado_ms=%llu hits_total=%llu posts=%llu alvo_vivo=%s\n",
           elapsed, total, pa.posts, (WaitForSingleObject(hp, 0) != WAIT_OBJECT_0) ? "sim" : "nao");

    // ---- colhe: hits + registradores + hexdump apontado (lido FORA do alvo)
    for (int i = 0; i < nrva; i++) {
        Site* s = &sites[i];
        unsigned char* sl = lv + HDR_SIZE + i * SLOT_SIZE;
        memcpy(&s->hits, sl + S_HITS, 8);
        memcpy(&s->rcx, sl + S_RCX, 8);
        memcpy(&s->rdx, sl + S_RDX, 8);
        memcpy(&s->r8, sl + S_R8, 8);
        memcpy(&s->r9, sl + S_R9, 8);
        memcpy(&s->rax, sl + S_RAX, 8);
        memcpy(&s->ret, sl + S_RET, 8);
        memcpy(&s->rsp, sl + S_RSP, 8);
        s->head_rdx_ok = read_remote(hp, s->rdx, s->head_rdx, 16);
        s->head_r8_ok = read_remote(hp, s->r8, s->head_r8, 16);
        printf("MEASURE site[%d] rva=0x%llX hits=%llu rcx=0x%llX rdx=0x%llX r8=0x%llX r9=0x%llX rax=0x%llX ret=0x%llX rsp=0x%llX\n",
               i, s->rva, s->hits, s->rcx, s->rdx, s->r8, s->r9, s->rax, s->ret, s->rsp);
        if (s->hits) {
            printf("MEASURE site[%d] head@rdx=", i);
            for (int k = 0; k < 16; k++) printf("%02X", s->head_rdx[k]);
            printf(" (ok=%d) head@r8=", s->head_rdx_ok);
            for (int k = 0; k < 16; k++) printf("%02X", s->head_r8[k]);
            printf(" (ok=%d)\n", s->head_r8_ok);
        }
    }

    // ---- JSON
    FILE* jf = fopen(out_json, "wb");
    if (jf) {
        SYSTEMTIME stt; GetLocalTime(&stt);
        fprintf(jf, "{\n  \"pid\": %lu,\n  \"timestamp\": \"%04d-%02d-%02dT%02d:%02d:%02d.%03d-03:00\",\n",
                pid, stt.wYear, stt.wMonth, stt.wDay, stt.wHour, stt.wMinute, stt.wSecond, stt.wMilliseconds);
        fprintf(jf, "  \"module\": \"%s\",\n  \"base\": %llu,\n  \"shm_name\": \"", modname, base);
        json_esc(jf, shm_name);
        fprintf(jf, "\",\n  \"shm_mode\": \"%s\",\n", shm_mode);
        fprintf(jf, "  \"observed_ms\": %llu,\n  \"hits_total\": %llu,\n  \"alive\": %s,\n  \"sites\": [\n",
                elapsed, total, (WaitForSingleObject(hp, 0) != WAIT_OBJECT_0) ? "true" : "false");
        for (int i = 0; i < nrva; i++) {
            Site* s = &sites[i];
            fprintf(jf, "    {\"index\": %d, \"rva\": %llu, \"rva_hex\": \"0x%llX\", \"va\": %llu, \"installed\": %d,"
                        " \"stolen\": %d, \"hits\": %llu, \"rcx\": %llu, \"rdx\": %llu, \"r8\": %llu, \"r9\": %llu,"
                        " \"rax\": %llu, \"ret_addr\": %llu, \"rsp\": %llu, \"head_rdx_ok\": %d, \"head_r8_ok\": %d,"
                        " \"head_rdx\": \"", i, s->rva, s->rva, s->va, s->ok, s->stolen, s->hits,
                    s->rcx, s->rdx, s->r8, s->r9, s->rax, s->ret, s->rsp, s->head_rdx_ok, s->head_r8_ok);
            for (int k = 0; k < 16; k++) fprintf(jf, "%02X", s->head_rdx[k]);
            fprintf(jf, "\", \"head_r8\": \"");
            for (int k = 0; k < 16; k++) fprintf(jf, "%02X", s->head_r8[k]);
            fprintf(jf, "\", \"prologue\": \"");
            for (int k = 0; k < 16; k++) fprintf(jf, "%02X", s->orig[k]);
            fprintf(jf, "\"}%s\n", (i + 1 < nrva) ? "," : "");
        }
        fprintf(jf, "  ]\n}\n");
        fclose(jf);
        printf("MEASURE json=%s\n", out_json);
    }

    // ---- retira os hooks
    int removed = 0;
    for (int i = 0; i < nrva; i++) {
        Site* s = &sites[i];
        if (!s->ok) continue;
        DWORD o2 = 0;
        VirtualProtectEx(hp, (void*)(ULONG_PTR)s->va, 16, PAGE_EXECUTE_READWRITE, &o2);
        SIZE_T bw = 0;
        if (WriteProcessMemory(hp, (void*)(ULONG_PTR)s->va, s->orig, s->stolen, &bw)) removed++;
        VirtualProtectEx(hp, (void*)(ULONG_PTR)s->va, 16, o2, &o2);
    }
    printf("MEASURE unhooked=%d/%d\n", removed, installed);
    UnmapViewOfFile(lv);
    CloseHandle(hMap);
    CloseHandle(hp);
    printf("SNOOP=%s (instalados=%d hits=%llu)\n", total > 0 ? "PASS" : "VAZIO", installed, total);
    return total > 0 ? 0 : 3;
}