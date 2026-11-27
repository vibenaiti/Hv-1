// state_scanner.cpp — acha o lua_State de um cliente vivo SEM nenhuma RVA desta build, e classifica
// candidatos a Pfunc por ASSINATURA DE BYTES. Existe porque o findstate.py depende de RVAs
// calibradas por build: com uma build diferente instalada (medido: hash version-f0ea5da9412f4e35
// contra version-4ea8e85481e34f46 que o script espera), todos os deslocamentos ficam inválidos e
// luaT_typenames não decodifica.
//
// Filtros usados (todos estruturais, sem RVA):
//   F1  tt de thread no byte 0 do lua_State (9)                    -- medido, estável
//   F2  back-pointer: *(*(L+0x60)+0x1E0) == L  (global_State.mainthread)
//   F3  *(L+0x78) é LuaTable: tt==6, 1<=lsizenode<=20, node legível
//   F4  *(L+0x68) (top) é ponteiro legível e não nulo
//
// Uso:
//   state_scanner.exe <pid> --scan            -> candidatos com o placar de F1..F4
//   state_scanner.exe <pid> --aob-fcall       -> ocorrências da assinatura CallS no .text
//   state_scanner.exe <pid> --probe-rva 0x... -> classifica os bytes em módulo+RVA
#include <windows.h>
#include <tlhelp32.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "hde64.h"
#include "pfunc_resolver.h"
#include "tobject_mapper.h"
#include "build_detector.h"
#include "rva_calibrator.h"
#include "gt_reconstructor.h"
#include "bootstrap_waiter.h"
#include "state_fingerprinter.h"
#include "content_anchor_scanner.h"

typedef unsigned long long u64;

static int rd(HANDLE hp, u64 va, void* b, size_t n) {
    SIZE_T g = 0;
    return ReadProcessMemory(hp, (void*)(ULONG_PTR)va, b, n, &g) && g == n;
}
static u64 rq(HANDLE hp, u64 va) { u64 v = 0; if (!rd(hp, va, &v, 8)) return 0; return v; }
static int rb(HANDLE hp, u64 va) { unsigned char b = 0; if (!rd(hp, va, &b, 1)) return -1; return b; }

static int mod_range(DWORD pid, const char* name, u64* lo, u64* hi) {
    HANDLE s = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
    if (s == INVALID_HANDLE_VALUE) return 0;
    MODULEENTRY32 me; me.dwSize = sizeof(me);
    int ok = 0;
    if (Module32First(s, &me)) do {
        if (!_stricmp(me.szModule, name)) {
            *lo = (u64)(ULONG_PTR)me.modBaseAddr; *hi = *lo + me.modBaseSize; ok = 1; break;
        }
    } while (Module32Next(s, &me));
    CloseHandle(s);
    return ok;
}

// placar 0..4 + evidência textual
static int validate_state(HANDLE hp, u64 L, char* why, size_t cap) {
    int score = 0;
    why[0] = 0;
    int tt = rb(hp, L);
    if (tt == 9) score++; else { snprintf(why, cap, "F1 fail tt=%d", tt); return 0; }
    u64 gs = rq(hp, L + 0x60);
    if (gs) {
        u64 back = rq(hp, gs + 0x1E0);
        if (back == L) score++; else snprintf(why, cap, "F2 fail back=0x%llX", back);
    } else snprintf(why, cap, "F2 fail gs=0");
    u64 gt = rq(hp, L + 0x78);
    if (gt) {
        int gtt = rb(hp, gt), lsz = rb(hp, gt + 0x05);
        u64 node = rq(hp, gt + 0x28);
        if (gtt == 6 && lsz >= 1 && lsz <= 20 && node) score++;
        else snprintf(why, cap, "F3 fail tt=%d lsize=%d node=0x%llX", gtt, lsz, node);
    } else snprintf(why, cap, "F3 fail gt=0");
    u64 top = rq(hp, L + 0x68);
    if (top && rb(hp, top) >= 0) score++; else snprintf(why, cap, "F4 fail top=0x%llX", top);
    return score;
}


// procura a chave string na parte hash de uma LuaTable: node = {TValue key; TValue val} de 0x20
static int tbl_has_key(HANDLE hp, u64 gt, const char* want) {
    int lsz = rb(hp, gt + 0x05);
    if (lsz < 1 || lsz > 20) return 0;
    u64 node = rq(hp, gt + 0x28);
    if (!node) return 0;
    size_t n = (size_t)1 << lsz;
    if (n > 65536) return 0;
    size_t wl = strlen(want);
    unsigned char buf[0x20 * 64];
    for (size_t base = 0; base < n; base += 64) {
        size_t cnt = (n - base) < 64 ? (n - base) : 64;
        if (!rd(hp, node + base * 0x20, buf, cnt * 0x20)) return 0;
        for (size_t i = 0; i < cnt; i++) {
            unsigned char* nd = buf + i * 0x20;
            int ktt = 0; memcpy(&ktt, nd + 0x10 + 0x0C, 4);
            if (ktt != 5) continue;
            u64 ts = 0; memcpy(&ts, nd + 0x10, 8);
            if (!ts) continue;
            unsigned int len = 0;
            if (!rd(hp, ts + 0x14, &len, 4)) continue;
            if (len != wl) continue;
            char data[32];
            if (!rd(hp, ts + 0x18, data, len)) continue;
            if (!memcmp(data, want, len)) return 1;
        }
    }
    return 0;
}

// varredura tolerante a offset: para cada byte 9 alinhado, testa 8 deslocamentos de `gt` possiveis
// e confirma pela chave "typeof". Serve para build sem calibracao de estado (0.746 medido).
static int scan_states_offsets(DWORD pid, const char* module) {
    HANDLE hp = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, pid);
    if (!hp) { printf("SCAN2=FAIL OpenProcess\n"); return 1; }
    const size_t CH = 4u << 20;
    unsigned char* buf = (unsigned char*)malloc(CH);
    if (!buf) { CloseHandle(hp); return 1; }
    u64 addr = 0x10000, scanned = 0;
    int f1 = 0, strong = 0;
    u64 sL = 0, sGt = 0; int sGtOff = 0, sTt = 0;
    long long tt_hist[16]; memset(tt_hist, 0, sizeof(tt_hist));
    static const int GTOFF[] = {0x58, 0x60, 0x68, 0x70, 0x78, 0x80, 0x88, 0x90};
    while (addr < 0x7FFFFFFE0000ULL) {
        MEMORY_BASIC_INFORMATION mbi; memset(&mbi, 0, sizeof(mbi));
        if (!VirtualQueryEx(hp, (void*)(ULONG_PTR)addr, &mbi, sizeof(mbi))) break;
        u64 rlo = (u64)(ULONG_PTR)mbi.BaseAddress, rhi = rlo + mbi.RegionSize;
        DWORD pr = mbi.Protect & 0xFF;
        int ok = mbi.State == MEM_COMMIT && mbi.Type != MEM_IMAGE && !(mbi.Protect & PAGE_GUARD) &&
                 (pr == PAGE_READWRITE || pr == PAGE_EXECUTE_READWRITE || pr == PAGE_READONLY ||
                  pr == PAGE_WRITECOPY || pr == PAGE_EXECUTE_READ);
        if (ok && mbi.RegionSize >= 0x1000) {
            for (u64 off = 0; off < mbi.RegionSize; ) {
                size_t want = (size_t)((mbi.RegionSize - off) < CH ? (mbi.RegionSize - off) : CH);
                SIZE_T got = 0;
                if (!ReadProcessMemory(hp, (void*)(ULONG_PTR)(rlo + off), buf, want, &got) || !got) break;
                scanned += got;
                for (size_t i = 0; i + 0x100 <= got; i += 8) {
                    int tt = buf[i];
                    if (tt < 9 || tt > 12) continue;    // o enum de tipos da build pode ter entradas a mais
                    f1++;
                    tt_hist[tt]++;
                    u64 L = rlo + off + i;
                    for (int g = 0; g < 8; g++) {
                        u64 gt = 0; memcpy(&gt, buf + i + GTOFF[g], 8);
                        if (gt < 0x10000 || gt > 0x7FFFFFFFFFFFULL) continue;
                        if (rb(hp, gt) != 6) continue;
                        int lsz = rb(hp, gt + 0x05);
                        if (lsz < 1 || lsz > 20) continue;
                        if (!tbl_has_key(hp, gt, "typeof") && !tbl_has_key(hp, gt, "game")) continue;
                        printf("SCAN2 STRONG L=0x%llX tt=%d gt=0x%llX gt_off=0x%X\n", L, tt, gt, GTOFF[g]);
                        strong++;
                        if (!sL) { sL = L; sGt = gt; sGtOff = GTOFF[g]; sTt = tt; }
                    }
                }
                off += got;
                if (got < want) break;
            }
        }
        addr = rhi;
        if (rhi <= 0x10000) break;
    }
    free(buf);
    printf("SCAN2 bytes=%llu f1=%d strong=%d melhor=0x%llX gt=0x%llX gt_off=0x%X\n",
           scanned, f1, strong, sL, sGt, sGtOff);
    printf("SCAN2 hist_tt: 9=%lld 10=%lld 11=%lld 12=%lld\n", tt_hist[9], tt_hist[10], tt_hist[11], tt_hist[12]);
    if (strong) printf("STATE=0x%llX tt=%d gt=0x%llX gt_off=0x%X\n", sL, sTt, sGt, sGtOff);
    else printf("STATE=0\n");
    CloseHandle(hp);
    return strong ? 0 : 1;
}

static int scan_states(DWORD pid, const char* module) {
    HANDLE hp = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, pid);
    if (!hp) { printf("SCAN=FAIL OpenProcess err=%lu\n", GetLastError()); return 1; }
    u64 lo = 0, hi = 0;
    int have_img = module ? mod_range(pid, module, &lo, &hi) : 0;
    printf("SCAN pid=%lu imagem=%s [0x%llX..0x%llX]\n", pid, have_img ? module : "-", lo, hi);
    const size_t CH = 4u << 20;
    unsigned char* buf = (unsigned char*)malloc(CH);
    if (!buf) { printf("SCAN=FAIL malloc\n"); CloseHandle(hp); return 1; }
    u64 addr = 0x10000, scanned = 0;
    int found = 0, best = 0; long long hist1 = 0, strong = 0; u64 strong_va = 0, strong_gt = 0;
    u64 best_va = 0, best_gs = 0, best_gt = 0, best_top = 0;
    char why[160] = {0};
    while (addr < 0x7FFFFFFE0000ULL) {
        MEMORY_BASIC_INFORMATION mbi; memset(&mbi, 0, sizeof(mbi));
        if (!VirtualQueryEx(hp, (void*)(ULONG_PTR)addr, &mbi, sizeof(mbi))) break;
        u64 rlo = (u64)(ULONG_PTR)mbi.BaseAddress, rhi = rlo + mbi.RegionSize;
        DWORD pr = mbi.Protect & 0xFF;
        int readable = (pr == PAGE_READWRITE || pr == PAGE_EXECUTE_READWRITE || pr == PAGE_READONLY ||
                        pr == PAGE_WRITECOPY || pr == PAGE_EXECUTE_READ || pr == PAGE_EXECUTE_WRITECOPY);
        int priv = (mbi.Type != MEM_IMAGE) && (mbi.State == MEM_COMMIT) && readable && !(mbi.Protect & PAGE_GUARD);
        if (priv && mbi.RegionSize >= 0x1000) {
            for (u64 off = 0; off < mbi.RegionSize; ) {
                size_t want = (size_t)((mbi.RegionSize - off) < CH ? (mbi.RegionSize - off) : CH);
                SIZE_T got = 0;
                if (!ReadProcessMemory(hp, (void*)(ULONG_PTR)(rlo + off), buf, want, &got) || !got) break;
                scanned += got;
                for (size_t i = 0; i + 8 <= got; i += 8) {
                    if (buf[i] != 9) continue;
                    u64 L = rlo + off + i;
                    int sc = validate_state(hp, L, why, sizeof(why));
                    if (sc == 1) hist1++;
                    if (sc >= 2) {
                        u64 gs = rq(hp, L + 0x60), gt2 = rq(hp, L + 0x78), top = rq(hp, L + 0x68);
                        printf("SCAN cand L=0x%llX score=%d/4 gs=0x%llX gt=0x%llX top=0x%llX %s\n",
                               L, sc, gs, gt2, top, sc < 4 ? why : "");
                        found++;
                        if (gt2) {
                            u64 tv = 0, val = 0; int tt2 = -1;
                            if (tobject_find_global(pid, module, gt2, "typeof", &tv, &val, &tt2)) {
                                printf("SCAN STRONG L=0x%llX gt=0x%llX typeof_tvalue=0x%llX val=0x%llX tt=%d\n",
                                       L, gt2, tv, val, tt2);
                                strong++;
                                if (!strong_va) { strong_va = L; strong_gt = gt2; }
                                if (sc > best) { best = sc; best_va = L; best_gs = gs; best_gt = gt2; best_top = top; }
                            }
                        }
                        if (sc > best) { best = sc; best_va = L; best_gs = gs; best_gt = gt2; best_top = top; }
                    }
                }
                off += got;
                if (got < want) break;
            }
        }
        addr = rhi;
        if (rhi <= addr && rhi < 0x10000) break;
    }
    free(buf);
    printf("SCAN hist1=%lld (F1 so') strong=%lld\n", hist1, strong);
    printf("SCAN bytes=%llu candidatos=%d melhor=0x%llX score=%d/4 gs=0x%llX gt=0x%llX top=0x%llX\n",
           scanned, found, best_va, best, best_gs, best_gt, best_top);
    if (strong_va)
        printf("STATE=0x%llX gt=0x%llX (confirmado pela chave \"typeof\" no gt)\n", strong_va, strong_gt);
    else if (best_va && best == 4)
        printf("STATE=0x%llX gt=0x%llX top=0x%llX (4/4 filtros)\n", best_va, best_gt, best_top);
    else
        printf("STATE=0\n");
    CloseHandle(hp);
    return (strong_va || best == 4) ? 0 : 1;
}

// assinatura estrutural do Pfunc de f_call (CallS): mov rsi,[rdx] ; mov ebx,[rdx+8] ; jmp
static const unsigned char AOB_CALLS[6] = {0x48, 0x8B, 0x32, 0x8B, 0x5A, 0x08};

static int aob_fcall(DWORD pid, const char* module) {
    u64 lo = 0, hi = 0;
    if (!mod_range(pid, module, &lo, &hi)) { printf("AOB=FAIL modulo\n"); return 1; }
    HANDLE hp = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, pid);
    if (!hp) { printf("AOB=FAIL OpenProcess\n"); return 1; }
    size_t sz = 0;
    unsigned char* img = (unsigned char*)malloc((size_t)(hi - lo));
    if (!img) { printf("AOB=FAIL malloc\n"); CloseHandle(hp); return 1; }
    {   // o mapa do módulo tem páginas não legíveis entre seções: percorre por VirtualQueryEx
        size_t total = (size_t)(hi - lo), lidas = 0;
        unsigned long long a = lo;
        while (a < hi) {
            MEMORY_BASIC_INFORMATION mbi; memset(&mbi, 0, sizeof(mbi));
            if (!VirtualQueryEx(hp, (void*)(ULONG_PTR)a, &mbi, sizeof(mbi))) break;
            unsigned long long rlo = (unsigned long long)(ULONG_PTR)mbi.BaseAddress;
            unsigned long long rhi = rlo + mbi.RegionSize;
            if (rhi <= a) break;
            DWORD pr = mbi.Protect & 0xFF;
            int ok = mbi.State == MEM_COMMIT &&
                     (pr == PAGE_READONLY || pr == PAGE_READWRITE || pr == PAGE_EXECUTE_READ ||
                      pr == PAGE_EXECUTE_READWRITE || pr == PAGE_WRITECOPY || pr == PAGE_EXECUTE_WRITECOPY);
            if (ok && rlo < hi) {
                unsigned long long from = rlo > lo ? rlo : lo;
                unsigned long long to = rhi < hi ? rhi : hi;
                SIZE_T got = 0;
                if (ReadProcessMemory(hp, (void*)(ULONG_PTR)from, img + (from - lo), (SIZE_T)(to - from), &got) && got)
                    lidas += got;
            }
            a = rhi;
        }
        printf("AOB imagem: %llu de %llu B legiveis em %d pagina(s) de tamanho diferente\n",
               (unsigned long long)lidas, (unsigned long long)total, 0);
        if (lidas < 0x100000) { printf("AOB=FAIL leitura insuficiente\n"); free(img); CloseHandle(hp); return 1; }
    }
    // .text pela tabela de seções (nunca "o módulo todo": reloc/rodata têm os mesmos bytes)
    PIMAGE_DOS_HEADER dos = (PIMAGE_DOS_HEADER)img;
    PIMAGE_NT_HEADERS nt = (PIMAGE_NT_HEADERS)(img + dos->e_lfanew);
    PIMAGE_SECTION_HEADER sec = IMAGE_FIRST_SECTION(nt);
    u64 tlo = 0, thi = 0;
    for (int i = 0; i < nt->FileHeader.NumberOfSections; i++)
        if (!memcmp(sec[i].Name, ".text", 5)) { tlo = sec[i].VirtualAddress; thi = tlo + sec[i].Misc.VirtualSize; break; }
    printf("AOB modulo=%s .text=[0x%llX..0x%llX] %llu B\n", module, tlo, thi, thi - tlo);
    int hits = 0;
    for (u64 a = tlo; a + sizeof(AOB_CALLS) < thi; a++) {
        if (memcmp(img + a, AOB_CALLS, sizeof(AOB_CALLS)) != 0) continue;
        PrEntry e; memset(&e, 0, sizeof(e));
        pr_classify_bytes(img + a, 16, &e);
        printf("AOB hit rva=0x%llX bytes=%02X%02X%02X%02X%02X%02X tail=%02X score=%d verdict=\"%s\"\n",
               a, img[a], img[a+1], img[a+2], img[a+3], img[a+4], img[a+5], img[a+6], e.score, e.verdict);
        hits++;
        if (a > thi) break;
    }
    printf("AOB hits=%d assinatura=48 8B 32 8B 5A 08 (CallS: [rdx]=func, [rdx+8]=nresults)\n", hits);
    free(img);
    CloseHandle(hp);
    return hits == 1 ? 0 : 2;
}

static int probe_rva(DWORD pid, const char* module, u64 rva) {
    u64 lo = 0, hi = 0;
    if (!mod_range(pid, module, &lo, &hi)) { printf("PROBE=FAIL modulo\n"); return 1; }
    HANDLE hp = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, pid);
    if (!hp) { printf("PROBE=FAIL OpenProcess\n"); return 1; }
    unsigned char b[32] = {0};
    if (!rd(hp, lo + rva, b, 32)) { printf("PROBE=FAIL rpm rva=0x%llX\n", rva); CloseHandle(hp); return 1; }
    printf("PROBE rva=0x%llX bytes=", rva);
    for (int i = 0; i < 32; i++) printf("%02X", b[i]);
    printf("\n");
    PrEntry e; memset(&e, 0, sizeof(e));
    pr_classify_bytes(b, 32, &e);
    printf("PROBE q0=%d d0=%d q8=%d d8=%d jmp=%d score=%d verdict=\"%s\"\n",
           e.reads_qword_at_0, e.reads_dword_at_0, e.reads_qword_at_8, e.reads_dword_at_8,
           e.tail_jmp, e.score, e.verdict);
    CloseHandle(hp);
    return 0;
}

int main(int argc, char** argv) {
    setvbuf(stdout, NULL, _IONBF, 0);
    if (argc < 3) {
        printf("uso: state_scanner.exe <pid> --scan | --aob-fcall | --probe-rva 0xRVA [--module nome.exe]\n");
        return 2;
    }
    DWORD pid = (DWORD)strtoul(argv[1], NULL, 10);
    const char* module = "RobloxPlayerBeta.exe";
    for (int i = 2; i < argc; i++) if (!strcmp(argv[i], "--module") && i + 1 < argc) module = argv[++i];
    if (!strcmp(argv[2], "--regions")) {
        // mapa de protecao: agrega por (tipo, protecao) e lista as maiores regioes. Sem ler nada —
        // responde "existe heap que eu nao consigo ler?" (o que separa layout de bloqueio real).
        HANDLE hp = OpenProcess(PROCESS_QUERY_INFORMATION, FALSE, pid);
        if (!hp) { printf("REG=FAIL OpenProcess\n"); return 1; }
        struct Agg { int type; DWORD prot; long long n; unsigned long long bytes; };
        static Agg ag[64]; int nag = 0;
        struct Big { unsigned long long lo, size; int type; DWORD prot; };
        static Big big[10]; int nbig = 0;
        unsigned long long addr = 0x10000, total = 0;
        while (addr < 0x7FFFFFFE0000ULL) {
            MEMORY_BASIC_INFORMATION mbi; memset(&mbi, 0, sizeof(mbi));
            if (!VirtualQueryEx(hp, (void*)(ULONG_PTR)addr, &mbi, sizeof(mbi))) break;
            unsigned long long rlo = (unsigned long long)(ULONG_PTR)mbi.BaseAddress;
            unsigned long long rhi = rlo + mbi.RegionSize;
            if (mbi.State == MEM_COMMIT) {
                total += mbi.RegionSize;
                int found = 0;
                for (int i = 0; i < nag; i++)
                    if (ag[i].type == (int)mbi.Type && ag[i].prot == mbi.Protect) {
                        ag[i].n++; ag[i].bytes += mbi.RegionSize; found = 1; break;
                    }
                if (!found && nag < 64) {
                    ag[nag].type = (int)mbi.Type; ag[nag].prot = mbi.Protect;
                    ag[nag].n = 1; ag[nag].bytes = mbi.RegionSize; nag++;
                }
                if (mbi.RegionSize >= 0x1000000) {      // >= 16 MB: candidato a heap grande
                    if (nbig < 10) {
                        big[nbig].lo = rlo; big[nbig].size = mbi.RegionSize;
                        big[nbig].type = (int)mbi.Type; big[nbig].prot = mbi.Protect; nbig++;
                    } else {
                        int m = 0;
                        for (int i = 1; i < 10; i++) if (big[i].size < big[m].size) m = i;
                        if (mbi.RegionSize > big[m].size) {
                            big[m].lo = rlo; big[m].size = mbi.RegionSize;
                            big[m].type = (int)mbi.Type; big[m].prot = mbi.Protect;
                        }
                    }
                }
            }
            if (rhi <= addr) break;
            addr = rhi;
        }
        printf("REG commit_total=%llu B\n", total);
        for (int i = 0; i < nag; i++)
            printf("REG tipo=%s prot=0x%03lX regioes=%lld bytes=%llu (%.1f MB)\n",
                   ag[i].type == MEM_IMAGE ? "IMAGE" : (ag[i].type == MEM_MAPPED ? "MAPPED" : "PRIVATE"),
                   (unsigned long)ag[i].prot, ag[i].n, ag[i].bytes, (double)ag[i].bytes / 1048576.0);
        for (int i = 0; i < nbig; i++)
            printf("REG big 0x%llX +%.1f MB tipo=%s prot=0x%03lX\n", big[i].lo,
                   (double)big[i].size / 1048576.0,
                   big[i].type == MEM_IMAGE ? "IMAGE" : (big[i].type == MEM_MAPPED ? "MAPPED" : "PRIVATE"),
                   (unsigned long)big[i].prot);
        CloseHandle(hp);
        return 0;
    }
    if (!strcmp(argv[2], "--discover-tstring") && argc > 3) {
        // Descobre o layout REAL do TString sem assumir tag/offset: para cada ocorrencia da string,
        // procura um byte de tag (1..12) ate' 0x40 antes dos dados e um comprimento (u32 ou u64) que
        // bata com o tamanho. Conta as combinacoes (tag, data_off, len_off, largura).
        const char* needle = argv[3];
        int cap1 = argc > 4 ? atoi(argv[4]) : 64;
        size_t nl = strlen(needle);
        HANDLE hp = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, pid);
        if (!hp) { printf("DISC=FAIL OpenProcess\n"); return 1; }
        struct Combo { int tag, data_off, len_off, wide; long long n; };
        static Combo cb[128]; int ncb = 0;
        const size_t CH = 4u << 20;
        unsigned char* buf = (unsigned char*)malloc(CH + 64);
        u64 addr = 0x10000; int shown = 0; long long occ = 0;
        static const int LENOFF[5] = {0x08, 0x0C, 0x10, 0x14, 0x18};
        while (addr < 0x7FFFFFFE0000ULL && shown < cap1) {
            MEMORY_BASIC_INFORMATION mbi; memset(&mbi, 0, sizeof(mbi));
            if (!VirtualQueryEx(hp, (void*)(ULONG_PTR)addr, &mbi, sizeof(mbi))) break;
            u64 rlo = (u64)(ULONG_PTR)mbi.BaseAddress, rhi = rlo + mbi.RegionSize;
            DWORD pr = mbi.Protect & 0xFF;
            int ok = mbi.State == MEM_COMMIT && !(mbi.Protect & PAGE_GUARD) &&
                     (pr == PAGE_READWRITE || pr == PAGE_EXECUTE_READWRITE || pr == PAGE_READONLY ||
                      pr == PAGE_WRITECOPY || pr == PAGE_EXECUTE_READ);
            if (ok && mbi.RegionSize >= 0x1000) {
                for (u64 off = 0; off < mbi.RegionSize && shown < cap1; ) {
                    size_t want = (size_t)((mbi.RegionSize - off) < CH ? (mbi.RegionSize - off) : CH);
                    SIZE_T got = 0;
                    if (!ReadProcessMemory(hp, (void*)(ULONG_PTR)(rlo + off), buf, want, &got) || !got) break;
                    for (size_t i = 0; i + nl <= got && shown < cap1; i++) {
                        if (buf[i] != (unsigned char)needle[0]) continue;
                        if (memcmp(buf + i, needle, nl)) continue;
                        occ++;
                        u64 D = rlo + off + i;
                        unsigned char hdr[0x60];
                        if (!rd(hp, D - 0x40, hdr, sizeof(hdr))) continue;
                        for (int r = 0; r <= 0x40; r++) {
                            unsigned char tag = hdr[0x40 - r];
                            if (tag < 1 || tag > 12) continue;
                            for (int k = 0; k < 5; k++) {
                                for (int wide = 0; wide < 2; wide++) {
                                    unsigned long long v = 0;
                                    int lo = r + 0x40 + LENOFF[k];
                                    if (lo + 8 > (int)sizeof(hdr)) {
                                        // campo fora do buffer: le direto no alvo
                                        if (!rd(hp, D - 0x40 + lo, &v, wide ? 4 : 8)) continue;
                                    } else if (wide) {
                                        unsigned int v32 = 0; memcpy(&v32, hdr + lo, 4); v = v32;
                                    } else memcpy(&v, hdr + lo, 8);
                                    if (v != nl) continue;
                                    int di = -r;                      // dados deste TString
                                    int found = 0;
                                    for (int c = 0; c < ncb; c++)
                                        if (cb[c].tag == tag && cb[c].data_off == di &&
                                            cb[c].len_off == LENOFF[k] && cb[c].wide == wide) { cb[c].n++; found = 1; break; }
                                    if (!found && ncb < 128) {
                                        cb[ncb].tag = tag; cb[ncb].data_off = di;
                                        cb[ncb].len_off = LENOFF[k]; cb[ncb].wide = wide; cb[ncb].n = 1;
                                        ncb++;
                                    }
                                }
                            }
                        }
                        shown++;
                    }
                    off += got;
                    if (got < want) break;
                }
            }
            addr = rhi;
        }
        free(buf); CloseHandle(hp);
        printf("DISC needle=\"%s\" ocorrencias=%lld analisadas=%d combos=%d\n", needle, occ, shown, ncb);
        for (int c = 0; c < ncb; c++)
            printf("DISC combo tag=%d (tt_off=0) data_off=0x%X len_off=0x%X len=%s n=%lld\n",
                   cb[c].tag, cb[c].data_off, cb[c].len_off, cb[c].wide ? "u32" : "u64", cb[c].n);
        return ncb ? 0 : 1;
    }
    if (!strcmp(argv[2], "--count-str") && argc > 3) {
        // conta ocorrencias de VARIAS strings numa passada: mede se o heap Lua tem as chaves do
        // ambiente global (e quantas), em vez de assumir que a VM esta' viva
        static char needles[12][40];
        int nn = 0;
        {
            char* t = argv[3];
            while (*t && nn < 12) {
                char* c = strchr(t, ',');
                size_t n = c ? (size_t)(c - t) : strlen(t);
                if (n >= sizeof(needles[0])) n = sizeof(needles[0]) - 1;
                memcpy(needles[nn], t, n); needles[nn][n] = 0;
                nn++;
                if (!c) break;
                t = c + 1;
            }
        }
        long long cnt[12]; memset(cnt, 0, sizeof(cnt));
        HANDLE hp = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, pid);
        if (!hp) { printf("COUNT=FAIL OpenProcess\n"); return 1; }
        const size_t CH = 4u << 20;
        unsigned char* buf = (unsigned char*)malloc(CH + 64);
        u64 addr = 0x10000, total = 0;
        while (addr < 0x7FFFFFFE0000ULL) {
            MEMORY_BASIC_INFORMATION mbi; memset(&mbi, 0, sizeof(mbi));
            if (!VirtualQueryEx(hp, (void*)(ULONG_PTR)addr, &mbi, sizeof(mbi))) break;
            u64 rlo = (u64)(ULONG_PTR)mbi.BaseAddress, rhi = rlo + mbi.RegionSize;
            DWORD pr = mbi.Protect & 0xFF;
            int ok = mbi.State == MEM_COMMIT && !(mbi.Protect & PAGE_GUARD) &&
                     (pr == PAGE_READWRITE || pr == PAGE_EXECUTE_READWRITE || pr == PAGE_READONLY ||
                      pr == PAGE_WRITECOPY || pr == PAGE_EXECUTE_READ);
            if (ok && mbi.RegionSize >= 0x1000) {
                for (u64 off = 0; off < mbi.RegionSize; ) {
                    size_t want = (size_t)((mbi.RegionSize - off) < CH ? (mbi.RegionSize - off) : CH);
                    SIZE_T got = 0;
                    if (!ReadProcessMemory(hp, (void*)(ULONG_PTR)(rlo + off), buf, want, &got) || !got) break;
                    total += got;
                    for (int k = 0; k < nn; k++) {
                        size_t nl = strlen(needles[k]);
                        for (size_t i = 0; i + nl <= got; i++) {
                            if (buf[i] != (unsigned char)needles[k][0]) continue;
                            if (!memcmp(buf + i, needles[k], nl)) cnt[k]++;
                        }
                    }
                    off += got;
                    if (got < want) break;
                }
            }
            addr = rhi;
        }
        free(buf); CloseHandle(hp);
        for (int k = 0; k < nn; k++) printf("COUNT \"%s\" = %lld\n", needles[k], cnt[k]);
        printf("COUNT varridos=%llu B\n", total);
        return 0;
    }
    if (!strcmp(argv[2], "--dump-str") && argc > 3) {
        // despeja o entorno de cada ocorrencia da string: é assim que o layout REAL do TString
        // desta build aparece (a heurística da 0.747 mediu 0 casamentos aqui)
        const char* needle = argv[3];
        int cap1 = argc > 4 ? atoi(argv[4]) : 8;
        HANDLE hp = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, pid);
        if (!hp) { printf("DUMP=FAIL OpenProcess\n"); return 1; }
        size_t nl = strlen(needle);
        const size_t CH = 4u << 20;
        unsigned char* buf = (unsigned char*)malloc(CH + 64);
        u64 addr = 0x10000; int shown = 0;
        static const char* TAGN[13] = {"none","nil","bool","number","string","table","function","thread",
                                       "userdata","vector","buffer","?10","?11"};
        while (addr < 0x7FFFFFFE0000ULL && shown < cap1) {
            MEMORY_BASIC_INFORMATION mbi; memset(&mbi, 0, sizeof(mbi));
            if (!VirtualQueryEx(hp, (void*)(ULONG_PTR)addr, &mbi, sizeof(mbi))) break;
            u64 rlo = (u64)(ULONG_PTR)mbi.BaseAddress, rhi = rlo + mbi.RegionSize;
            DWORD pr = mbi.Protect & 0xFF;
            int ok = mbi.State == MEM_COMMIT && !(mbi.Protect & PAGE_GUARD) &&
                     (pr == PAGE_READWRITE || pr == PAGE_EXECUTE_READWRITE || pr == PAGE_READONLY ||
                      pr == PAGE_WRITECOPY || pr == PAGE_EXECUTE_READ);
            if (ok && mbi.RegionSize >= 0x1000) {
                for (u64 off = 0; off < mbi.RegionSize && shown < cap1; ) {
                    size_t want = (size_t)((mbi.RegionSize - off) < CH ? (mbi.RegionSize - off) : CH);
                    SIZE_T got = 0;
                    if (!ReadProcessMemory(hp, (void*)(ULONG_PTR)(rlo + off), buf, want, &got) || !got) break;
                    for (size_t i = 0; i + nl <= got && shown < cap1; i++) {
                        if (buf[i] != (unsigned char)needle[0]) continue;
                        if (memcmp(buf + i, needle, nl)) continue;
                        u64 D = rlo + off + i;
                        unsigned char w[0x60];
                        u64 base = D - 0x20;
                        if (!rd(hp, base, w, sizeof(w))) continue;
                        printf("DUMP data=0x%llX (regiao 0x%llX+0x%llX)\n", D, rlo, (u64)mbi.RegionSize);
                        for (int r = 0; r < 0x60; r += 16) {
                            printf("   %+03X: ", r - 0x20);
                            for (int c = 0; c < 16; c++) printf("%02X ", w[r + c]);
                            printf(" |");
                            for (int c = 0; c < 16; c++) {
                                unsigned char ch = w[r + c];
                                printf("%c", (ch >= 0x20 && ch < 0x7F) ? ch : '.');
                            }
                            printf("|\n");
                        }
                        for (int r = -0x20; r < 0x40; r++) {
                            unsigned char v = 0;
                            if (!rd(hp, D + r, &v, 1)) continue;
                            if (v <= 12 && v != 0) {
                                int l4 = 0; u64 dd = D + r;
                                if (rd(hp, dd + 4, &l4, 4) && l4 == (int)nl)
                                    printf("   PISTA: byte %d (tt=%s?) em D%+d=0x%llX e dword %d em +4 == len\n",
                                           v, TAGN[v], r, dd, l4);
                            }
                        }
                        shown++;
                    }
                    off += got;
                    if (got < want) break;
                }
            }
            addr = rhi;
        }
        free(buf); CloseHandle(hp);
        printf("DUMP ocorrencias_mostradas=%d\n", shown);
        return 0;
    }
    if (!strcmp(argv[2], "--wait-dm")) {
        unsigned long long to = argc > 3 ? strtoull(argv[3], NULL, 0) : 60000;
        unsigned long long poll = argc > 4 ? strtoull(argv[4], NULL, 0) : 2000;
        BwReport b; memset(&b, 0, sizeof(b));
        unsigned long long gt = 0, st = 0;
        int ok = bw_wait_dm(pid, module, to, poll, &gt, &st, &b);
        printf("WAITDM ok=%d dm=%d polls=%d wait=%llu ms how=%s gt=0x%llX state=0x%llX error=%s\n",
               ok, b.dm_present, b.polls, b.wait_ms, b.how, b.gt, b.state, b.error);
        printf("WAITDM verdict=\"%s\"\n", b.verdict);
        if (!ok) {
            SfReport sf; memset(&sf, 0, sizeof(sf));
            sf_diagnose(pid, module, NULL, NULL, NULL, 0, 0, 0, &sf);
            printf("FINGERPRINT diagnosis=%s note=\"%s\"\n", sf.diagnosis, sf.note);
        }
        return ok ? 0 : 1;
    }
    if (!strcmp(argv[2], "--resolve-state")) {
        // Ordem invertida em relacao a diretiva, com motivo MEDIDO: a ancora de conteudo custa
        // 16 ms (regiao da ancora) contra ~30 s da varredura estrutural de tags/ponteiros. Entao:
        // 1) gt_reconstruct; 2) se falhar, varredura estrutural; 3) senao ERROR_NO_VALID_GT.
        GtReport g; memset(&g, 0, sizeof(g));
        if (gt_reconstruct(pid, module, &g) && g.state) {
            printf("STATE=0x%llX gt=0x%llX fonte=gt_reconstructor ms=%llu\n", g.state, g.gt, g.ms);
            printf("RESOLVE ok=1 source=gt_reconstructor\n");
            return 0;
        }
        printf("RESOLVE gt_falhou=%s (%s)\n", g.error, g.verdict);
        int st = scan_states_offsets(pid, module);
        if (st == 0) { printf("RESOLVE ok=1 source=varredura_estrutural\n"); return 0; }
        printf("RESOLVE ok=0 error=ERROR_NO_VALID_GT fonte=gt+varredura\n");
        return 1;
    }
    if (!strcmp(argv[2], "--gt")) {
        GtReport g; memset(&g, 0, sizeof(g));
        int ok = gt_reconstruct(pid, module, &g);
        printf("GT ok=%d anchor=0x%llX refs=%d node=0x%llX slots=%d gt=0x%llX node_off=0x%X lsize=%d "
               "chaves=%d typeof=%d game=%d state=0x%llX state_gt_off=0x%X pilha=%d cands=%d ms=%llu varridos=%llu\n",
               ok, g.anchor_ts, g.key_refs, g.node_start, g.node_slots, g.gt, g.gt_node_off,
               g.gt_lsizenode, g.keys_found, g.has_typeof, g.has_game, g.state, g.state_gt_off,
               g.state_stack_ok, g.state_candidates, g.ms, g.scanned);
        for (int i = 0; i < g.keys_found; i++)
            printf("GT key[%d] name=\"%s\" tt=%d value=0x%llX\n", i, g.key[i].name, g.key[i].tt, g.key[i].value);
        if (!ok) printf("GT error=%s verdict=\"%s\"\n", g.error, g.verdict);
        return ok ? 0 : 1;
    }
    if (!strcmp(argv[2], "--calibrate")) {
        BdReport bd; memset(&bd, 0, sizeof(bd));
        bd_detect(pid, module, &bd);
        RvaCalReport rc; memset(&rc, 0, sizeof(rc));
        int ok = rva_calibrate(pid, module, &rc);
        printf("CALIBRATE ok=%d build=%s hash=%s tabela=%d rawrun=0x%llX throw=0x%llX f_call=0x%llX "
               "delta=%lld match_ref=%d pfuncs=%d cand=%d amb=%d ms=%llu\n",
               ok, bd.version[0] ? bd.version : "?", bd.hash[0] ? bd.hash : "?", bd.table_entry,
               rc.rawrun_rva, rc.throw_rva, rc.f_call_rva, rc.delta_rawrun_throw,
               rc.delta_matches_reference, rc.n_pfunc, rc.f_call_candidates, rc.ambiguous, rc.ms);
        if (!ok) printf("CALIBRATE error=%s verdict=\"%s\"\n", rc.error, rc.verdict);
        return ok ? 0 : 1;
    }
    if (!strcmp(argv[2], "--scan")) return scan_states(pid, module);
    if (!strcmp(argv[2], "--scan-offsets")) return scan_states_offsets(pid, module);
    if (!strcmp(argv[2], "--aob-fcall")) return aob_fcall(pid, module);
    if (!strcmp(argv[2], "--probe-rva") && argc > 3) return probe_rva(pid, module, strtoull(argv[3], NULL, 0));
    printf("modo desconhecido\n");
    return 2;
}