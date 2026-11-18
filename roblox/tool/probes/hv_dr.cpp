// hv_dr.cpp — controlador do interceptor por hardware breakpoint (metade EXTERNA).
//
// Fluxo (cada passo com pre-condicao medida, nada presumido):
//   1. cria a secao "Global\hv1_dr" (a DLL vai mapea-la);
//   2. injeta dr_interceptor.dll usando o vetor JA' MEDIDO do projeto: hook em
//      user32!PeekMessageW (pagina gravavel) cujo detour chama LoadLibraryA(path) UMA vez;
//   3. bombeia mensagens ate' a DLL escrever stage>=2 (VEH instalado) na secao;
//   4. arma Dr0..Dr3 (exec, byte) nos VAs alvo, em TODAS as threads do processo (o breakpoint e'
//      por thread) via SetThreadContext — medido OK 6/6 no cliente;
//   5. espera hits; o VEH in-process copia RCX/RDX/R8/R9/RIP para a secao e desarma o DR;
//   6. se sobrar alvo sem captura, faz UMA rodada de round-robin com os DRs liberados;
//   7. desarma tudo, retira o hook, escreve o JSON.
//
// Uso:
//   hv_dr.exe <pid> --dll C:/hv/dr_interceptor.dll --targets 0xVA[,0xVA...]
//              [--shm Global\hv1_dr] [--seconds 10] [--out dr_result.json] [--pump]
//   --victim-hot RVA   atalho de teste: arma em modulo_base+0xRV (sem --targets)
#include <windows.h>
#include <tlhelp32.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "hde64.h"
#include "rbx_composer.h"
#include "rbx_editor.h"
#include "rbx_cloud.h"
#include "rbx_analytics.h"
#include "rbx_panel.h"
#include "rbx_update.h"
#include "rbx_version.h"
#include "rbx_docs.h"
#include "dr_manager.h"
#include "luau_resolver.h"
#include "luau_xref_scanner.h"
#include "tobject_mapper.h"
#include "lua_candidate_validator.h"
#include "snippet_executor.h"
#include "pfunc_resolver.h"
#include "lua_executor.h"
#include "call_stub.h"
#include "vtable_walker.h"
#include "production_runner.h"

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

static DWORD WINAPI pump_thread(LPVOID lp) {
    struct P { volatile long* stop; DWORD pid; unsigned long long posts; }* a =
        (struct P*)lp;
    while (!*a->stop) {
        EnumWindows([](HWND hw, LPARAM l) -> BOOL {
            struct P* a = (struct P*)l; DWORD op = 0;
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

struct Emit {
    unsigned char b[1024]; int n;
    Emit() : n(0) {}
    void u8(unsigned v) { b[n++] = (unsigned char)v; }
    void u32(unsigned v) { memcpy(b + n, &v, 4); n += 4; }
    void u64(unsigned long long v) { memcpy(b + n, &v, 8); n += 8; }
    void rax(unsigned long long v) { u8(0x48); u8(0xB8); u64(v); }
    void rcx(unsigned long long v) { u8(0x48); u8(0xB9); u64(v); }
    void rdx(unsigned long long v) { u8(0x48); u8(0xBA); u64(v); }
};

// Emissor do VEH como CODIGO DINAMICO (sem imagem, sem PE, sem IAT).
// Entrada rcx = EXCEPTION_POINTERS*; saida eax = -1 (CONTINUE_EXECUTION) ou 0 (CONTINUE_SEARCH).
// MEDIDO nesta plataforma: EXCEPTION_SINGLE_STEP de breakpoint de execucao chega com
// NumberParameters=0 -> o indice do DR vem de ContextRecord->Dr6 (bits 0..3), nunca de
// ExceptionInformation. Grava 6 campos no slot idx e desarma aquele DR (one-shot).
static int emit_veh(Emit* e, unsigned long long shm_va) {
    int fix[8]; int nf = 0;
    auto J = [&](int c1, int c2) { e->u8(c1); e->u8(c2); int at = e->n; e->u32(0); fix[nf] = at; return nf++; };
    auto BIND = [&](int id) { int rel = e->n - (fix[id] + 4); memcpy(e->b + fix[id], &rel, 4); };

    e->u8(0x48); e->u8(0x8B); e->u8(0x01);                        // mov rax,[rcx]     ExceptionRecord
    e->u8(0x8B); e->u8(0x10);                                     // mov edx,[rax]     ExceptionCode
    e->u8(0x81); e->u8(0xFA); e->u32(0x80000004);                 // cmp edx,80000004h
    int j_search = J(0x0F, 0x85);                                 // jne .search
    e->u8(0x4C); e->u8(0x8B); e->u8(0x41); e->u8(0x08);           // mov r8,[rcx+8]    ContextRecord
    e->u8(0x4D); e->u8(0x8B); e->u8(0x88); e->u32(0x68);          // mov r9,[r8+68h]   Dr6
    e->u8(0x49); e->u8(0xC7); e->u8(0xC3); e->u32(0);             // mov r11,0
    e->u8(0x49); e->u8(0xF7); e->u8(0xC1); e->u32(1);             // test r9,1
    int j0 = J(0x0F, 0x85);
    e->u8(0x49); e->u8(0xC7); e->u8(0xC3); e->u32(1);
    e->u8(0x49); e->u8(0xF7); e->u8(0xC1); e->u32(2);
    int j1 = J(0x0F, 0x85);
    e->u8(0x49); e->u8(0xC7); e->u8(0xC3); e->u32(2);
    e->u8(0x49); e->u8(0xF7); e->u8(0xC1); e->u32(4);
    int j2 = J(0x0F, 0x85);
    e->u8(0x49); e->u8(0xC7); e->u8(0xC3); e->u32(3);
    BIND(j0); BIND(j1); BIND(j2);                                 // .found:
    // FILTRO OBRIGATORIO: só aceitar se Rip == Dr[idx]. Sem isso, um EXCEPTION_SINGLE_STEP alheio
    // (trap flag de outro componente) era tratado como hit nosso -- medido no cliente: slot com
    // rcx/rdx sem sentido, addr=0 e o processo morrendo depois.
    e->u8(0x49); e->u8(0x8B); e->u8(0x90); e->u32(0xF8);          // mov rdx,[r8+F8h]  (Rip)
    e->u8(0x4C); e->u8(0x89); e->u8(0xD8);                        // mov rax,r11
    e->u8(0x48); e->u8(0xC1); e->u8(0xE0); e->u8(0x03);           // shl rax,3
    e->u8(0x49); e->u8(0x8D); e->u8(0x88); e->u32(0x48);          // lea rcx,[r8+48h]  (Dr0..Dr3)
    e->u8(0x48); e->u8(0x01); e->u8(0xC8);                        // add rax,rcx
    e->u8(0x48); e->u8(0x3B); e->u8(0x10);                        // cmp rdx,[rax]
    int j_notours = J(0x0F, 0x85);                                // jne .search
    e->u8(0x4C); e->u8(0x89); e->u8(0xD8);                        // mov rax,r11
    e->u8(0x48); e->u8(0xC1); e->u8(0xE0); e->u8(0x06);           // shl rax,6
    e->u8(0x48); e->u8(0xBA); e->u64(shm_va + 0x100);             // mov rdx, shm+0x100
    e->u8(0x48); e->u8(0x01); e->u8(0xD0);                        // add rax,rdx
    e->u8(0x48); e->u8(0xFF); e->u8(0x00);                        // inc qword [rax]
    const unsigned int coff[5] = { 0x80, 0x88, 0xB8, 0xC0, 0xF8 }; // Rcx,Rdx,R8,R9,Rip
    const unsigned int soff[5] = { 0x18, 0x20, 0x28, 0x30, 0x38 };
    for (int i = 0; i < 5; i++) {
        e->u8(0x49); e->u8(0x8B); e->u8(0x90); e->u32(coff[i]);    // mov rdx,[r8+off]
        e->u8(0x48); e->u8(0x89); e->u8(0x50); e->u8(soff[i]);     // mov [rax+off],rdx
    }
    e->u8(0x4C); e->u8(0x89); e->u8(0x58); e->u8(0x08);           // mov [rax+8],r11
    e->u8(0x48); e->u8(0xB9); e->u64(shm_va);                     // mov rcx, shm
    e->u8(0x48); e->u8(0xFF); e->u8(0x41); e->u8(0x18);           // inc qword [rcx+18h]
    e->u8(0x48); e->u8(0xC7); e->u8(0x41); e->u8(0x08); e->u32(3);// mov qword [rcx+8],3
    e->u8(0x4C); e->u8(0x89); e->u8(0xD9);                        // mov rcx,r11
    e->u8(0x48); e->u8(0xD1); e->u8(0xE1);                        // shl rcx,1
    e->u8(0x48); e->u8(0xC7); e->u8(0xC2); e->u32(3);             // mov rdx,3
    e->u8(0x48); e->u8(0xD3); e->u8(0xE2);                        // shl rdx,cl
    e->u8(0x48); e->u8(0xF7); e->u8(0xD2);                        // not rdx
    e->u8(0x49); e->u8(0x21); e->u8(0x90); e->u32(0x70);          // and [r8+70h],rdx
    e->u8(0x49); e->u8(0xC7); e->u8(0x80); e->u32(0x68); e->u32(0); // mov qword [r8+68h],0
    e->u8(0xB8); e->u32(0xFFFFFFFF);                              // mov eax,-1
    e->u8(0xC3);                                                  // ret
    BIND(j_search);                                               // .search:
    BIND(j_notours);                                              // single-step alheio -> busca
    e->u8(0x31); e->u8(0xC0);                                     // xor eax,eax
    e->u8(0xC3);                                                  // ret
    return e->n;
}

// ======================= modo --lua-scrape (sem DR) =======================
// Hook no UNICO ponto gravavel medido (user32!PeekMessageW): kernel32/kernelbase Wait*/Sleep* sao
// thunk `FF 25` ou recusam VirtualProtectEx com 87. Captura RSP na entrada e varre a pilha em
// blocos de 4 KB. Valida com os offsets MEDIDOS nesta build, nao com os 0x00/0x08 da diretiva:
//   tt(thread)=9 @L+0x00 | global=*(L+0x60) | global-L==0x90 | *(global+0x1E0)==L | gt=*(L+0x78) tt==6
static int rpm_n(HANDLE hp, unsigned long long va, void* out, size_t n) {
    SIZE_T got = 0;
    return ReadProcessMemory(hp, (void*)(ULONG_PTR)va, out, n, &got) && got == n;
}

static int is_lua_state(HANDLE hp, unsigned long long L, unsigned long long* gt_out) {
    unsigned char b8[8];
    if (!rpm_n(hp, L, b8, 1)) return 0;
    if (b8[0] != 9) return 0;                              // tt == "thread"
    unsigned long long g = 0, mt = 0, gt = 0;
    if (!rpm_n(hp, L + 0x60, &g, 8)) return 0;
    if (g - L != 0x90) return 0;                           // assinatura LG{lua_State;global_State}
    if (!rpm_n(hp, g + 0x1E0, &mt, 8)) return 0;
    if (mt != L) return 0;                                 // mainthread back-pointer
    if (!rpm_n(hp, L + 0x78, &gt, 8)) return 0;
    unsigned char tgt = 0;
    if (!rpm_n(hp, gt, &tgt, 1)) return 0;
    if (tgt != 6) return 0;                                // LuaTable de globais
    if (gt_out) *gt_out = gt;
    return 1;
}

static int run_lua_scrape(DWORD pid, const char* out_json, int seconds, const char* modname,
                          unsigned long long game_obj) {
    HANDLE hp = OpenProcess(PROCESS_ALL_ACCESS, FALSE, pid);
    printf("MEASURE openprocess err=%lu pid=%lu\n", hp ? 0 : GetLastError(), pid);
    if (!hp) { printf("SCRAPE=FAIL (OpenProcess)\n"); return 1; }
    unsigned long long base = 0, bend = 0;
    if (!module_range(pid, modname, &base, &bend)) { printf("FAIL modulo %s\n", modname); return 1; }

    HMODULE hloc = LoadLibraryA("user32.dll");
    FARPROC pe = GetProcAddress(hloc, "PeekMessageW");
    unsigned long long u_rva = (unsigned long long)((ULONG_PTR)pe - (ULONG_PTR)hloc);
    unsigned long long ulo = 0, uhi = 0;
    if (!module_range(pid, "user32.dll", &ulo, &uhi)) { printf("FAIL user32 no alvo\n"); return 1; }
    unsigned long long hook_va = ulo + u_rva;
    unsigned char pro[32] = {0}; SIZE_T rd = 0;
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
    unsigned long long tramp_va = code_va, detour_va = code_va + 0x100;
    SIZE_T bw = 0;

    Emit t; memcpy(t.b, pro, stolen); t.n = stolen;
    t.u8(0xFF); t.u8(0x25); t.u32(0); t.u64(hook_va + stolen);
    if (!WriteProcessMemory(hp, (void*)(ULONG_PTR)tramp_va, t.b, t.n, &bw)) { printf("FAIL wpm tramp\n"); return 1; }

    Emit d;
    d.u8(0x9C);                                                   // pushfq
    d.u8(0x50); d.u8(0x51); d.u8(0x52);                           // push rax rcx rdx
    d.u8(0x41); d.u8(0x50); d.u8(0x41); d.u8(0x51);               // push r8 r9
    d.rax(dp_va);
    d.u8(0x48); d.u8(0xFF); d.u8(0x00);                           // inc qword [rax]  (hits)
    d.u8(0x48); d.u8(0x89); d.u8(0xE2);                           // mov rdx,rsp
    d.u8(0x48); d.u8(0x83); d.u8(0xC2); d.u8(0x30);               // add rdx,0x30 (6 pushes: RSP na entrada)
    d.u8(0x48); d.u8(0x89); d.u8(0x50); d.u8(0x08);               // [rax+8]=rsp
    d.u8(0x48); d.u8(0x8B); d.u8(0x54); d.u8(0x24); d.u8(0x28); d.u8(0x48); d.u8(0x89); d.u8(0x50); d.u8(0x10); // rcx
    d.u8(0x48); d.u8(0x8B); d.u8(0x54); d.u8(0x24); d.u8(0x20); d.u8(0x48); d.u8(0x89); d.u8(0x50); d.u8(0x18); // rdx
    d.u8(0x48); d.u8(0x8B); d.u8(0x54); d.u8(0x24); d.u8(0x18); d.u8(0x48); d.u8(0x89); d.u8(0x50); d.u8(0x20); // r8
    d.u8(0x48); d.u8(0x8B); d.u8(0x54); d.u8(0x24); d.u8(0x10); d.u8(0x48); d.u8(0x89); d.u8(0x50); d.u8(0x28); // r9
    d.u8(0x41); d.u8(0x59); d.u8(0x41); d.u8(0x58);               // pop r9 r8
    d.u8(0x5A); d.u8(0x59); d.u8(0x58);                           // pop rdx rcx rax
    d.u8(0x9D);                                                   // popfq
    d.rax(tramp_va); d.u8(0xFF); d.u8(0xE0);                      // jmp tramp
    if (!WriteProcessMemory(hp, (void*)(ULONG_PTR)detour_va, d.b, d.n, &bw)) { printf("FAIL wpm detour\n"); return 1; }

    unsigned char patch[14] = { 0xFF, 0x25, 0, 0, 0, 0 };
    memcpy(patch + 6, &detour_va, 8);
    DWORD oldp = 0;
    if (!VirtualProtectEx(hp, (void*)(ULONG_PTR)hook_va, 16, PAGE_EXECUTE_READWRITE, &oldp)) {
        printf("FAIL vprotect hook err=%lu\n", GetLastError()); return 1;
    }
    WriteProcessMemory(hp, (void*)(ULONG_PTR)hook_va, patch, 14, &bw);
    VirtualProtectEx(hp, (void*)(ULONG_PTR)hook_va, 16, oldp, &oldp);
    printf("MEASURE hook rva=0x%llX stolen=%d detour=%d\n", u_rva, stolen, d.n);

    volatile long stop = 0;
    struct P { volatile long* stop; DWORD pid; unsigned long long posts; } pa = { &stop, pid, 0 };
    HANDLE th = CreateThread(NULL, 0, pump_thread, &pa, 0, NULL);
    unsigned long long t0 = GetTickCount64(), hits = 0, rsp = 0;
    unsigned char lb[0x40];
    while (GetTickCount64() - t0 < (unsigned long long)seconds * 1000) {
        // `dp` e' endereco NO ALVO: nunca dereferenciar aqui (era o segfault da 1a versao)
        SIZE_T g = 0;
        if (ReadProcessMemory(hp, (void*)(ULONG_PTR)dp_va, lb, 0x30, &g) && g == 0x30) {
            memcpy(&hits, lb, 8);
            if (hits) { memcpy(&rsp, lb + 8, 8); break; }
        }
        if (WaitForSingleObject(hp, 0) == WAIT_OBJECT_0) break;
        Sleep(20);
    }
    stop = 1; if (th) { WaitForSingleObject(th, 2000); CloseHandle(th); }
    printf("MEASURE hits=%llu rsp=0x%llX posts=%llu\n", hits, rsp, pa.posts);

    // varredura: blocos de 4 KB (evita RPM por ponteiro), passo 8
    unsigned long long found = 0, found_gt = 0, scanned = 0, retp = 0, t_scan0 = GetTickCount64();
    unsigned char* buf = (unsigned char*)malloc(0x1000);
    for (unsigned long long off = 0; off < 0x4000 && rsp; ) {
        // alinhado ao fim da pagina: uma leitura que cruza a pagina de guarda volta VAZIA inteira
        unsigned long long va = rsp + off;
        SIZE_T want = (SIZE_T)(0x1000 - (va & 0xFFF));
        if (want > 0x4000 - off) want = (SIZE_T)(0x4000 - off);
        SIZE_T g = 0;
        if (!ReadProcessMemory(hp, (void*)(ULONG_PTR)va, buf, want, &g) || !g) break;
        scanned += g;
        off += g;
        for (SIZE_T i = 0; i + 8 <= g; i += 8) {
            unsigned long long v; memcpy(&v, buf + i, 8);
            if (v < 0x10000) continue;
            if (v >= base && v < bend) { retp++; continue; }
            unsigned long long gt = 0;
            if (is_lua_state(hp, v, &gt)) { found = v; found_gt = gt; break; }
        }
        if (found) break;
    }
    free(buf);
    unsigned long long scan_ms = GetTickCount64() - t_scan0;
    printf("MEASURE scraped=%llu B ret_addrs=%llu lua_state=0x%llX gt=0x%llX scan_ms=%llu\n",
           scanned, retp, found, found_gt, scan_ms);

    // ---- resolver do Luau na imagem viva (auto-teste com verdade de campo + censo + vtable)
    LrReport lr; memset(&lr, 0, sizeof(lr));
    int lr_ok = luau_resolve(pid, modname, game_obj, 10ULL * 1024 * 1024, &lr);
    printf("MEASURE resolver ok=%d base=0x%llX varridos=%llu B selftest=%s@0x%llX\n",
           lr_ok, lr.base, lr.scanned, lr.selftest_ok ? "ok" : "FALHOU", lr.selftest_rva);
    for (int i = 0; i < lr.n_patterns; i++)
        printf("MEASURE scan %-16s hits=%llu%s\n", lr.pats[i].name, lr.pats[i].total,
               (lr.pats[i].total == 1) ? " (UNICO -> resolvivel)" : " (ambiguo/ausente -> NAO chame)");
    if (lr.vt_count) {
        printf("MEASURE vtable(game)=0x%llX entradas=%d\n", lr.vtable, lr.vt_count);
        for (int i = 0; i < lr.vt_count; i++)
            if (lr.vt_entries[i] >= lr.base) printf("MEASURE vt[%d] rva=0x%llX\n", i, lr.vt_entries[i] - lr.base);
    }
    unsigned long long resolved_getglobal = 0, resolved_pcall = 0;
    for (int i = 0; i < lr.n_patterns; i++) {
        if (lr.pats[i].total != 1) continue;
        if (!strcmp(lr.pats[i].name, "lua_getglobal")) resolved_getglobal = lr.base + lr.pats[i].hits[0].rva;
        if (!strcmp(lr.pats[i].name, "lua_pcall")) resolved_pcall = lr.base + lr.pats[i].hits[0].rva;
    }

    const char* status;
    if (!found) status = "NO_LUA_STATE_ON_STACK";
    else if (!resolved_getglobal || !resolved_pcall)
        status = "BLOCKED_PATTERN_AMBIGUOUS: nenhuma assinatura candidata e' unica na imagem viva";
    else status = "RESOLVED_PENDING_CALL_TEST";
    FILE* jf = fopen(out_json, "wb");
    if (jf) {
        SYSTEMTIME st; GetLocalTime(&st);
        fprintf(jf, "{\n  \"pid\": %lu,\n  \"timestamp\": \"%04d-%02d-%02dT%02d:%02d:%02d.%03d-03:00\",\n",
                pid, st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
        fprintf(jf, "  \"mode\": \"lua-scrape\",\n  \"hook_rva\": %llu,\n  \"hits\": %llu,\n", u_rva, hits);
        fprintf(jf, "  \"rsp\": %llu,\n  \"scraped_stack_size\": %llu,\n  \"ret_addr_count\": %llu,\n", rsp, scanned, retp);
        fprintf(jf, "  \"scan_ms\": %llu,\n", scan_ms);
        fprintf(jf, "  \"lua_state_found\": %s,\n  \"lua_state_addr\": %llu,\n  \"lua_state_gt\": %llu,\n",
                found ? "true" : "false", found, found_gt);
        fprintf(jf, "  \"game_object_addr\": %llu,\n  \"lua_exec_status\": \"%s\",\n", game_obj, status);
        fprintf(jf, "  \"luau_functions_resolved\": {\"lua_getglobal\": %llu, \"lua_pcall\": %llu, \"luaL_loadstring\": 0},\n",
                resolved_getglobal, resolved_pcall);
        fprintf(jf, "  \"stub_addresses\": [],\n");
        fprintf(jf, "  \"resolver\": {\"ok\": %d, \"base\": %llu, \"scanned\": %llu, \"selftest_ok\": %d, \"selftest_rva\": %llu, \"vtable\": %llu, \"vt_count\": %d, \"patterns\": [",
                lr_ok, lr.base, lr.scanned, lr.selftest_ok, lr.selftest_rva, lr.vtable, lr.vt_count);
        for (int i = 0; i < lr.n_patterns; i++)
            fprintf(jf, "%s{\"name\": \"%s\", \"hits\": %llu}", i ? "," : "", lr.pats[i].name, lr.pats[i].total);
        fprintf(jf, "]},\n");
        fprintf(jf, "  \"offsets_used\": {\"LS_global\": \"0x60\", \"GS_mainthread\": \"0x1e0\", \"LG_DELTA\": \"0x90\", \"LS_gt\": \"0x78\"},\n");
        fprintf(jf, "  \"alive\": %s\n}\n", (WaitForSingleObject(hp, 0) != WAIT_OBJECT_0) ? "true" : "false");
        fclose(jf);
        printf("MEASURE json=%s\n", out_json);
    }

    DWORD o2 = 0;
    VirtualProtectEx(hp, (void*)(ULONG_PTR)hook_va, 16, PAGE_EXECUTE_READWRITE, &o2);
    WriteProcessMemory(hp, (void*)(ULONG_PTR)hook_va, pro, stolen, &bw);
    VirtualProtectEx(hp, (void*)(ULONG_PTR)hook_va, 16, o2, &o2);
    printf("MEASURE unhook=1\n");
    CloseHandle(hp);
    printf("SCRAPE=%s (hits=%llu scraped=%llu lua_state=%s)\n",
           found ? "FOUND" : (hits ? "VAZIO" : "SEM_HITS"), hits, scanned, found ? "sim" : "nao");
    return found ? 0 : 3;
}

// --state auto: roda o findstate.py (validado, T1..T5) e extrai a state_va do bloco cujo
// "t4_game_vm": true. Nao reimplementamos o scan de 2,6 GiB em C++: seria divergencia garantida
// com o instrumento que ja' passa 5/5, sem nenhuma informacao nova.
static unsigned long long resolve_state_auto(DWORD pid) {
    const char* py = "C:\\Program Files\\Blender Foundation\\Blender 5.3\\5.3\\python\\bin\\python.exe";
    const char* script = "C:\\Users\\Administrator\\work\\hv-1\\roblox\\tool\\probes\\findstate.py";
    // _popen roda `cmd /c <cmd>` e come as aspas do PRIMEIRO termo quando ele comeca com aspas
    // (medido: "'C:Program' is not recognized"). A saida e' usar o caminho 8.3 (sem espaco):
    // nao existe quoting a escapar. Se o 8.3 estiver desabilitado no volume, cai no caminho longo
    // e o erro do cmd aparece -- nao mascaramos isso.
    char cmd[1200];
    // -I (isolated): o filho herda o NOSSO ambiente. Medido: com PYTHONPATH apontando para um venv
    // do host, o findstate.py morria em `import numpy` (numpy cp314 vs python 3.13 do Blender) e o
    // hv_dr reportava state_auto=0 com 2915 B de traceback no pipe. -I ignora PYTHON* e user-site.
    snprintf(cmd, sizeof(cmd), "\"%s\" -I \"%s\" %lu", py, script, pid);
    static char buf[1 << 20];
    size_t n = 0;
    {   // CreateProcess com lpApplicationName e args em linha propria: NAO passa por cmd.exe, entao
        // espaco no caminho nao precisa de quoting/8.3 (o _popen comia as aspas: medido 2x).
        SECURITY_ATTRIBUTES sa; memset(&sa, 0, sizeof(sa));
        sa.nLength = sizeof(sa); sa.bInheritHandle = TRUE;
        HANDLE rd = NULL, wr = NULL;
        if (!CreatePipe(&rd, &wr, &sa, 0x10000)) return 0;
        SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);
        STARTUPINFOA si; memset(&si, 0, sizeof(si)); si.cb = sizeof(si);
        // SEM isto o filho herda o NOSSO console e o pipe fica vazio (medido: state_auto=0 sem
        // erro nenhum — o pior tipo de falha, silenciosa).
        HANDLE nul = CreateFileA("NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa,
                                 OPEN_EXISTING, 0, NULL);
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdOutput = wr;
        si.hStdError = wr;
        si.hStdInput = (nul != INVALID_HANDLE_VALUE) ? nul : NULL;
        PROCESS_INFORMATION pi; memset(&pi, 0, sizeof(pi));
        BOOL ok = CreateProcessA(py, cmd, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi);
        CloseHandle(wr);
        if (!ok) {
            printf("MEASURE state_auto: CreateProcess err=%lu cmd=\"%s\"\n", GetLastError(), cmd);
            CloseHandle(rd); return 0;
        }
        unsigned long long t0 = GetTickCount64();
        for (;;) {
            DWORD avail = 0;
            if (PeekNamedPipe(rd, NULL, 0, NULL, &avail, NULL) && avail) {
                DWORD got = 0;
                if (n + avail > sizeof(buf) - 1) { CloseHandle(rd); break; }
                if (!ReadFile(rd, buf + n, avail, &got, NULL) || !got) { CloseHandle(rd); break; }
                n += got;
                continue;
            }
            if (WaitForSingleObject(pi.hProcess, 50) == WAIT_OBJECT_0) {
                // drena o que sobrou
                for (;;) {
                    DWORD got = 0;
                    if (n + 0x1000 > sizeof(buf) - 1) break;
                    if (!ReadFile(rd, buf + n, 0x1000, &got, NULL) || !got) break;
                    n += got;
                }
                break;
            }
            if (GetTickCount64() - t0 > 180000) break;
        }
        CloseHandle(rd);
        CloseHandle(pi.hProcess); CloseHandle(pi.hThread);
    }
    buf[n] = 0;
    printf("MEASURE state_auto: capturados %llu B do findstate.py\n", (unsigned long long)n);
    { FILE* df = fopen("C:\\hv\\state_capture.json", "wb"); if (df) { fwrite(buf, 1, n, df); fclose(df); } }
    const char* key = "\"t4_game_vm\": true";
    const char* at = strstr(buf, key);
    if (!at) return 0;
    // procura a state_va imediatamente anterior a esse bloco
    const char* sv = "\"state_va\":";
    const char* use = NULL;
    // BUG medido: o laco comecava em `sv` (o proprio literal), nunca em `buf` -> strstr so'
    // encontrava a si mesmo e `use` apontava para o literal, nao para o JSON. Comeca em buf.
    for (const char* q = buf; (q = strstr(q, sv)) != NULL && q < at; q++) use = q;
    if (!use) return 0;
    return strtoull(use + strlen(sv), NULL, 10);
}

// ======================= modo --lua-exec (XREF) =======================
// Snippet da diretiva. Fica literal para nao depender de arquivo externo.
static const char HV_SNIPPET[] =
    "print(\"[DeepHat] Runtime Validation OK. Game: \" .. game:GetFullName());\n"
    "local players = game:GetService(\"Players\");\n"
    "print(\"[DeepHat] Players Service: \" .. tostring(players));\n"
    "return 1;\n";

// ---- modo produção: uma passada (state -> f_call -> ABI por falha -> execução -> JSON).
// Usa o mesmo motor validado (detour em PeekMessageW); não injeta DLL porque a chamada tem de
// acontecer na thread de mensagem do cliente — LoadLibrary não dá isso.
// ---------- --run: arquivo .luau -> hv_compile -> luau_load -> f_call ----------
// FRONTEIRA: o modulo do alvo e' checado ANTES de qualquer OpenProcess. Executar script externo
// dentro de RobloxPlayerBeta.exe / RobloxPlayer.exe e' o caminho de executor (anti-cheat/ToS); este
// binario recusa e devolve exit 3. A recusa e' exercitada por verify-prod (5m) contra o cliente vivo.
static const char* g_run_file = NULL;
static const char* g_compose_file = NULL;   // v1.2: --compose <json>
static int         g_editor = 0, g_cloud = 0, g_analytics = 0, g_serve = 0;
static int         g_panel = 0, g_demo = 0, g_seconds = 0;
static const char* g_waves_dir = NULL;
static const char* g_events_dir = NULL;
static const char* g_origin = NULL;                        // --run <script.luau>
static unsigned long long g_load_rva = 0, g_fcall_rva = 0;   // --load-rva / --f-call-rva
static unsigned long long g_expect_user_id = 0;              // --user-id (prova de identidade do censo)
static const char* g_vm_status = NULL;                       // --vm-status VM_COM_ANCORA|...
static unsigned long long g_debounce_ms = 0;                 // 0 = adaptativo pelo place_id
static unsigned long long g_debounce_interval = 100;         // --debounce-interval
static int g_no_player_dep = 0;                              // --no-player-dep (fallback de contexto minimo)
static unsigned long long g_place_id = 0;                    // --place-id (explicito)
static int g_place_id_set = 0;
static unsigned long long g_dm_va = 0;                       // --dm-va: DM_FUNCIONAL medido (memoria)
static int g_dm_place_off_set = 0, g_dm_children_off_set = 0;
static unsigned int g_dm_place_off = 0x368;                  // offset medido no cliente 0.746
static unsigned int g_dm_children_off = 0x280;               // idem (vetor de filhos)
static unsigned long long g_uid = 0;                         // --uid: selo da identidade local
static unsigned long long g_players_va = 0;
static const char* g_sig_path = NULL;                        // --signatures <path> (default: build_signatures.json do repo)
static PoBuildSig g_sig[16]; static int g_sig_n = 0;         // mapa carregado (dirigido por dados)
static int g_upd_sig = 0;                                    // --update-signatures (escreve a derivacao no mapa)
static int g_uid_strict = 0;                                 // --uid-strict: proibe a memoria de corrigir o hint
static int g_sig_strict_build = 0;                          // --sig-strict-build (teste: usa a versao mesmo nao confiavel)
static const PoBuildSig* g_sig_hit = NULL;                    // entrada do mapa que casou (NULL = bancada)
static int g_no_auto_cal = 0;                                 // --no-auto-calibrate (volta ao fail-closed puro)
static int g_auto_cal = 0, g_sig_persisted = 0;               // resultado da auto-calibracao (Day-1)
static char g_auto_cal_verdict[360] = {0};
static unsigned long long g_stress_prev_pid = 0;              // --stress-test <pid antigo> (cenario de reboot)
static char g_stress_result[160] = "n/a";                  // --players-va (opcional: se --dm-va veio, usa o servico medido)
// relogio de microssegundos: GetTickCount64 tem passo de 15,6 ms e um censo custa <1 ms — medir o
// censo com ele devolve 0 e o campo "census_ms" viraria decoracao.
static unsigned long long qpc_us(void) {
    static LARGE_INTEGER f = {0};
    LARGE_INTEGER c;
    if (!f.QuadPart) QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    return (unsigned long long)((c.QuadPart * 1000000ULL) / (f.QuadPart ? f.QuadPart : 1));
}

static int is_protected_module(const char* m) {
    return m && (!_stricmp(m, "RobloxPlayerBeta.exe") || !_stricmp(m, "RobloxPlayer.exe") ||
                 !_stricmp(m, "Windows10Universal.exe") || !_stricmp(m, "RobloxStudioBeta.exe"));
}

// A isencao de CONTEXTO vale so' quando o PROCESSO alvo e' de fato o nosso alvo de controle — nao
// quando o usuario digita esse nome em --module. Sem isto, "--module rcm_selftest.exe" num pid do
// cliente contornaria o gate (buraco medido: exit 1 em vez de 4 no primeiro teste).
static int target_is_fixture(DWORD pid) {
    HANDLE hp = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!hp) return 0;
    char path[MAX_PATH]; DWORD n = sizeof(path);
    int ok = 0;
    if (QueryFullProcessImageNameA(hp, 0, path, &n)) {
        char* slash = strrchr(path, '\\');
        ok = !_stricmp(slash ? slash + 1 : path, "rcm_selftest.exe");
    }
    CloseHandle(hp);
    return ok;
}

// Roda hv_compile.exe (mesmo diretorio deste binario) e exige o blob resultante: primeiro byte 0x0D
// (versao do cliente) e tamanho >= 8 B. Nao confia no exit code: confere o ARTEFATO. Captura o stdout
// em arquivo para poder reportar erro de SINTAXE com linha/coluna (o compilador as imprime).
// JSON de recusa: um unico ponto de escrita (format string longa duplicada foi o que desalinhou a
// lista de argumentos e zerou o arquivo — medido: pl_deny.json/pl_ok.json com 0 byte).
static void write_refused_json(const char* path, const char* extra, const char* err,
                               const char* census_status, const char* gate_status, int attempts,
                               unsigned long long ms, unsigned long long us, unsigned long long debounce,
                               int minctx, unsigned long long place, unsigned long long timeout,
                               const char* dep_override, const char* dep_keys,
                               unsigned long long dep_us, const char* modname, DWORD pid,
                               const char* pextra) {
    if (!path) return;
    FILE* jf = fopen(path, "wb");
    if (!jf) return;
    fprintf(jf, "{\n%s  \"mode\": \"run\",\n  \"status\": \"REFUSED\",\n  \"error\": \"%s\",\n"
                "  \"census_status\": \"%s\",\n  \"gate_status\": \"%s\",\n"
                "  \"census_attempts\": %d,\n  \"census_ms\": %llu,\n  \"census_us\": %llu,\n"
                "  \"debounce_ms\": %llu,\n  \"census_promoted\": false,\n  \"min_context\": %d,\n"
                "  \"place_id\": %llu,\n  \"applied_timeout_ms\": %llu,\n"
                "  \"dependency_override\": \"%s\",\n  \"dependency_keys\": \"%s\",\n"
                "  \"dep_scan_us\": %llu,\n  \"module\": \"%s\",\n  \"pid\": %lu,\n",
            extra, err, census_status, gate_status, attempts, ms, us, debounce, minctx, place, timeout,
            dep_override, dep_keys, dep_us, modname ? modname : "?", (unsigned long)pid);
    if (pextra && pextra[0]) { fputs(pextra, jf); fputs(",\n", jf); }
    fputs("  \"note\": \"nenhuma chamada feita ao alvo (identidade/debounce sem prova)\"\n}\n", jf);
    fclose(jf);
}


static int run_compile(const char* src, char* blob_out, size_t cap, char* why, size_t why_cap,
                       int* err_line, int* err_col) {
    if (err_line) *err_line = 0;
    if (err_col) *err_col = 0;
    char self[MAX_PATH]; DWORD n = GetModuleFileNameA(NULL, self, sizeof(self));
    if (!n) { snprintf(why, why_cap, "GetModuleFileName err=%lu", GetLastError()); return 0; }
    char* slash = strrchr(self, '\\');
    if (slash) slash[1] = 0; else self[0] = 0;
    snprintf(blob_out, cap, "%s.luac", src);
    char logp[MAX_PATH + 16];
    snprintf(logp, sizeof(logp), "%s.compile.log", src);
    char cmd[MAX_PATH * 4];
    snprintf(cmd, sizeof(cmd), "\"%shv_compile.exe\" \"%s\" \"%s\" client", self, src, blob_out);
    SECURITY_ATTRIBUTES sa; memset(&sa, 0, sizeof(sa));
    sa.nLength = sizeof(sa); sa.bInheritHandle = TRUE;
    HANDLE hl = CreateFileA(logp, GENERIC_WRITE, FILE_SHARE_READ, &sa, CREATE_ALWAYS,
                            FILE_ATTRIBUTE_NORMAL, NULL);
    STARTUPINFOA si; PROCESS_INFORMATION pi;
    memset(&si, 0, sizeof(si)); si.cb = sizeof(si);
    if (hl != INVALID_HANDLE_VALUE) {
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdOutput = hl; si.hStdError = hl; si.hStdInput = NULL;
    }
    memset(&pi, 0, sizeof(pi));
    BOOL started = CreateProcessA(NULL, cmd, NULL, NULL, hl != INVALID_HANDLE_VALUE,
                                  CREATE_NO_WINDOW, NULL, NULL, &si, &pi);
    if (!started) {
        snprintf(why, why_cap, "CreateProcess hv_compile err=%lu", GetLastError());
        if (hl != INVALID_HANDLE_VALUE) CloseHandle(hl);
        return 0;
    }
    DWORD w = WaitForSingleObject(pi.hProcess, 30000);
    DWORD ec = 0xFFFFFFFF; GetExitCodeProcess(pi.hProcess, &ec);
    CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
    if (hl != INVALID_HANDLE_VALUE) CloseHandle(hl);
    // le' a saida do compilador (linha/coluna do erro de sintaxe, se houver)
    char outbuf[2048] = {0};
    FILE* ol = fopen(logp, "rb");
    if (ol) { size_t g = fread(outbuf, 1, sizeof(outbuf) - 1, ol); outbuf[g] = 0; fclose(ol); }
    const char* lp = strstr(outbuf, "line=");
    const char* cp = strstr(outbuf, "col=");
    if (lp && err_line) *err_line = atoi(lp + 5);
    if (cp && err_col) *err_col = atoi(cp + 4);
    if (w != WAIT_OBJECT_0) { snprintf(why, why_cap, "hv_compile timeout (wait=%lu)", w); return 0; }
    FILE* f = fopen(blob_out, "rb");
    if (!f) {
        snprintf(why, why_cap, "blob %s ausente (hv_compile exit=%lu); %s", blob_out, ec,
                 outbuf[0] ? outbuf : "sem saida");
        return 0;
    }
    unsigned char h[8]; size_t g = fread(h, 1, sizeof(h), f); fseek(f, 0, SEEK_END);
    long sz = ftell(f); fclose(f);
    if (g < 8 || sz < 8) {
        snprintf(why, why_cap, "blob %s truncado (%ld B); %s", blob_out, sz, outbuf[0] ? outbuf : "sem saida");
        return 0;
    }
    if (h[0] != 0x0D) { snprintf(why, why_cap, "blob %s nao e' bytecode do cliente (byte0=0x%02X)", blob_out, h[0]); return 0; }
    snprintf(why, why_cap, "hv_compile exit=%lu blob=%ld B byte0=0x0D", ec, sz);
    return 1;
}

static int run_wave(DWORD pid, const char* src, const char* modname, unsigned long long state_va,
                    unsigned long long load_rva, unsigned long long fcall_rva, const char* out_json) {
    printf("RUN src=%s modulo=%s pid=%lu\n", src, modname ? modname : "?", pid);
    if (is_protected_module(modname)) {
        printf("RUN=REFUSED ERROR_PROTECTED_TARGET modulo=%s\n", modname);
        printf("RUN motivo=executar script externo dentro do cliente protegido e' caminho de executor "
               "(anti-cheat/ToS); este binario nao faz isso\n");
        if (out_json) {
            FILE* jf = fopen(out_json, "wb");
            if (jf) {
                fprintf(jf, "{\n  \"mode\": \"run\",\n  \"status\": \"REFUSED\",\n"
                            "  \"error\": \"ERROR_PROTECTED_TARGET\",\n  \"module\": \"%s\",\n"
                            "  \"pid\": %lu,\n  \"opened_handle\": false,\n"
                            "  \"note\": \"recusa antes de OpenProcess: nada foi lido nem escrito no alvo\"\n}\n",
                        modname, pid);
                fclose(jf);
            }
        }
        return 3;
    }
    if (!src || !load_rva || !fcall_rva || !state_va) {
            printf("RUN=FAIL faltam argumentos (--state L, --load-rva, --f-call-rva)\n");
            return 1;
        }
        // ---- compilacao + ORACULO DE DEPENDENCIA, ANTES do gate -------------------------------
        // O scanner tem de rodar antes de decidir o regime de contexto: se o bytecode usa LocalPlayer,
        // --no-player-dep e' invalido e o regime volta a estrito (ALLOW_GO obrigatorio).
        char blob[MAX_PATH + 8]; char why[256] = {0};
            int cerr_line = 0, cerr_col = 0;
            if (!run_compile(src, blob, sizeof(blob), why, sizeof(why), &cerr_line, &cerr_col)) {
                printf("RUN=FAIL compilacao (line=%d col=%d): %s\n", cerr_line, cerr_col, why);
                if (out_json) {
                            FILE* jf = fopen(out_json, "wb");
                            if (jf) {
                                // mensagem saneada (uma linha, sem aspas) e cortada no fim da linha do compilador
                                char msg[300]; size_t mo = 0;
                                for (const char* p = why; *p && mo + 1 < sizeof(msg); p++) {
                                                                    if (*p == 10 || *p == 13) break;
                                                                    msg[mo++] = (*p == '"' || *p == '\\') ? '\'' : *p;
                                                                }
                                msg[mo] = 0;
                                fprintf(jf, "{\n  \"mode\": \"run\",\n  \"status\": \"FAILED\",\n"
                                            "  \"error\": \"ERROR_COMPILE\",\n  \"src\": \"%s\",\n  \"module\": \"%s\",\n"
                                            "  \"pid\": %lu,\n  \"parse_error_line\": %d,\n  \"parse_error_col\": %d,\n"
                                            "  \"parse_error_msg\": \"%s\",\n  \"dep\": -1,\n"
                                            "  \"note\": \"linha/coluna vem do Parser do Luau (ParseError.Location, 1-based)\"\n}\n",
                                        src, modname ? modname : "?", pid, cerr_line, cerr_col, msg);
                                fclose(jf);
                            }
                        }
                return 1;
            }
            printf("RUN compilado: %s\n", why);
            LdScanReport dep; memset(&dep, 0, sizeof(dep));
            LdConcatReport cdep; memset(&cdep, 0, sizeof(cdep));
            {
                static unsigned char scanbuf[0x40000];
                FILE* bf = fopen(blob, "rb");
                int slen = 0;
                if (bf) { slen = (int)fread(scanbuf, 1, sizeof(scanbuf), bf); fclose(bf); }
                lx_check_player_dependency(scanbuf, slen, &dep);
                // oraculo de concatenacao: so' quando o de constantes nao achou nada (custo maior)
                if (dep.dep == 0) lx_check_concat_dependency(scanbuf, slen, &cdep);
                else printf("RUN concat: pulado (scanner de constantes ja' marcou dep=%d)\n", dep.dep);
            }
            int dep_eff = (dep.dep != 0) ? dep.dep : cdep.dep;
            int dep_override = 0;
            char dep_keys[160];
            snprintf(dep_keys, sizeof(dep_keys), "%s%s%s", dep.keys, (dep.n_keys && cdep.dep == 1) ? "," : "",
                     (cdep.dep == 1) ? cdep.keys : "");
            if (g_no_player_dep && dep_eff != 0) {
                // dep=-1 (blob ilegivel) tambem conta: nao se prova ausencia com blob que nao se le.
                dep_override = 1;
                g_no_player_dep = 0;
                printf("WARNING: Player dependency detected in bytecode; overriding --no-player-dep\n");
                printf("RUN dep keys=\"%s\" (const=%d concat=%d parse_error=%d) -> modo estrito (ALLOW_GO obrigatorio)\n",
                       dep_keys, dep.dep, cdep.dep, dep.parse_error | cdep.parse_error);
            } else {
                printf("RUN dep dep=%d/-1 keys=\"%s\" strings=%u consts=%u %llu us | concat=%d sites=%d %llu us (override=%d)\n",
                       dep.dep, dep.keys, dep.strings, dep.consts, dep.us, cdep.dep, cdep.sites, cdep.us, dep_override);
            }

        // ---- place_id: LOG serve so' de REFERENCIA (hint). Ele e' assincrono e so' vale para o cliente
            // Roblox; para qualquer outro modulo fica desconhecido (o log do cliente nao descreve o alvo).
            unsigned long long place_id = 0; int place_known = 0; char pwhy[200] = {0};
                unsigned long long hint_pid = 0; int hint_known = 0; int hint_is_log = 0;
                if (g_place_id_set) {
                    hint_pid = g_place_id; hint_known = 1;
                    snprintf(pwhy, sizeof(pwhy), "explicito (--place-id)");
                } else if (is_protected_module(modname)) {
                    int lk = 0; char lw[180] = {0};
                    unsigned long long lv = po_place_id_from_log(NULL, &lk, lw, sizeof(lw));
                    if (lk) { hint_pid = lv; hint_known = 1; hint_is_log = 1; }
                    snprintf(pwhy, sizeof(pwhy), "log(%s): %s", lk ? "ok" : "sem linha", lw);
                } else {
                snprintf(pwhy, sizeof(pwhy), "log ignorado: modulo %s nao e' cliente Roblox", modname ? modname : "?");
            }
            unsigned long long mem_pid = 0; unsigned int mem_off = 0; int mem_ok = 0;
            char mwhy[200] = {0};
            unsigned long long applied_timeout = 0;
            int place_divergence = 0;
    // ---- CENSUS_VALIDATION + GATE (antes de qualquer chamada): sem contexto provado, wave nao roda.
    // Excecao UNICA e explicita: alvo de CONTROLE (rcm_selftest.exe), que e' nossa bancada.
    PoCensusReport crep; memset(&crep, 0, sizeof(crep));
        unsigned long long c_us0 = qpc_us();
        po_census_validation(pid, modname, state_va, 0, g_expect_user_id, &crep);
        unsigned long long census_us_total = qpc_us() - c_us0;
    PoCensusGate gate; memset(&gate, 0, sizeof(gate));
        po_census_gate(&crep, g_vm_status, &gate);

        // ---- place_id da MEMORIA do DataModel (fonte de verdade) + timeout adaptativo ----
        // A memoria vence o log: o log so' entra como hint para MEDIR o offset uma vez. Divergencia entre
        // os dois e' publicada em vez de escondida.
        // ---- MAPA DE ASSINATURAS (dirigido por dados) ----
        // Se a build do cliente NAO estiver no mapa -> fail-closed ERROR_UNKNOWN_BUILD (exit 5, nada e'
        // chamado no alvo). Build nao identificada (bancada: alvo sem recurso de versao) mantem o
        // caminho de flags — e' o unico caso em que o mapa nao manda.
        {
            const char* sp = g_sig_path ? g_sig_path : "C:/Users/Administrator/work/hv-1/build_signatures.json";
            g_sig_n = po_load_build_signatures(sp, g_sig, 16);
            if (g_sig_n < 0) { printf("RUN sig: mapa ilegivel/ausente (%s)\n", sp); g_sig_n = 0; }
            BdReport bd; memset(&bd, 0, sizeof(bd)); bd_detect(pid, modname, &bd);
            // A versao so' vale como CHAVE quando veio do RECURSO do proprio modulo (bd.version_trusted):
            // medido, o bd_detect devolve a versao do LOG mais recente para um alvo que nao e' o cliente
            // (a bancada casava "0.747.0.7471481" e era recusada com ERROR_UNKNOWN_BUILD).
            int build_known = (bd.version_trusted || g_sig_strict_build) && bd.version[0] &&
                              strcmp(bd.version, "none") && strcmp(bd.version, "?");
            const PoBuildSig* sig = build_known ? po_build_sig_find(g_sig, g_sig_n, bd.version) : NULL;
            g_sig_hit = sig;
            printf("RUN sig: build=%s hash=%s mapa=%s (%d entradas em %s)\n",
                   build_known ? bd.version : "-", bd.hash, sig ? "HIT" : (build_known ? "MISS" : "N/A"),
                   g_sig_n, sp);
            if (build_known && !sig) {
                // ---- AUTO-CALIBRACAO (Day-1): build nova -> deriva pela ancora e PERSISTE no mapa ----
                if (g_no_auto_cal) {
                    printf("RUN=REFUSED ERROR_UNKNOWN_BUILD (build %s fora do mapa; --no-auto-calibrate)\n", bd.version);
                    write_refused_json(out_json, "", "ERROR_UNKNOWN_BUILD", "N/A", "DENY_UNKNOWN_BUILD", 0, 0, 0, 0,
                                       0, place_known ? hint_pid : 0, applied_timeout, "false", "-", 0, modname, pid, "");
                    return 5;
                }
                PoDeriveReport dv; memset(&dv, 0, sizeof(dv));
                int dvok = po_derive_vm_functions(pid, modname, NULL, &dv);
                printf("RUN auto-calib: build %s nao esta no mapa -> derivacao=%s erro=%s\n",
                       bd.version, dvok ? "OK" : "FAIL", dv.error);
                printf("RUN auto-calib: %s\n", dv.verdict);
                g_auto_cal = dvok ? 1 : 0;
                snprintf(g_auto_cal_verdict, sizeof(g_auto_cal_verdict), "%s", dv.verdict);
                if (dvok) {
                    char why[220] = {0};
                    po_update_signatures(sp, g_sig, g_sig_n, bd.version, &dv, why, sizeof(why));
                    g_sig_persisted = 1;
                    printf("RUN auto-calib: %s\n", why);
                    g_sig_n = po_load_build_signatures(sp, g_sig, 16);     // a entrada nova vale JA nesta execucao
                    sig = po_build_sig_find(g_sig, g_sig_n, bd.version);
                    g_sig_hit = sig;
                    printf("RUN auto-calib: mapa recarregado n=%d entrada=%s\n", g_sig_n, sig ? "HIT" : "MISS");
                } else {
                    printf("RUN=REFUSED ERROR_UNKNOWN_BUILD (build %s: auto-calibracao falhou: %s)\n", bd.version, dv.error);
                    write_refused_json(out_json, "", "ERROR_UNKNOWN_BUILD", "N/A", "DENY_UNKNOWN_BUILD", 0, 0, 0, 0,
                                       0, place_known ? hint_pid : 0, applied_timeout, "false", "-", 0, modname, pid, "");
                    return 5;
                }
            }
            if (build_known && !sig) {
                printf("RUN=REFUSED ERROR_UNKNOWN_BUILD (build %s continua fora do mapa apos auto-calibracao)\n", bd.version);
                write_refused_json(out_json, "", "ERROR_UNKNOWN_BUILD", "N/A", "DENY_UNKNOWN_BUILD", 0, 0, 0, 0,
                                   0, place_known ? hint_pid : 0, applied_timeout, "false", "-", 0, modname, pid, "");
                return 5;
            }
            if (sig) {
                if (!g_dm_place_off_set && sig->has_place_id) g_dm_place_off = (unsigned)sig->off_place_id;
                if (!g_dm_children_off_set && sig->has_children) g_dm_children_off = (unsigned)sig->off_children;
                printf("RUN sig: off_place=0x%X off_children=0x%X throw=0x%llX rawrun=0x%llX f_call=0x%llX\n",
                       g_dm_place_off, g_dm_children_off,
                       sig->has_throw ? sig->throw_rva : 0, sig->has_rawrun ? sig->rawrun_rva : 0,
                       sig->has_f_call ? sig->f_call_rva : 0);
                if (g_upd_sig) {
                    PoDeriveReport dv; memset(&dv, 0, sizeof(dv));
                    int ok = po_derive_vm_functions(pid, modname, sig, &dv);
                    char why[200] = {0};
                    po_update_signatures(sp, g_sig, g_sig_n, bd.version, &dv, why, sizeof(why));
                    printf("RUN sig: derivacao=%s %s erro=%s | %s\n", ok ? "OK" : "FAIL", dv.verdict, dv.error, why);
                }
            }
        }
        // ---- DM_FUNCIONAL (memoria vence o log): se --dm-va foi dado, o place_id SAI DA MEMORIA ----
                // Criterios de conteudo: selo placeId em dm+off, vetor de filhos em dm+off_children e um filho
                // com o nome do servico. Sem teste de classe (medido: o class id 0xCBE nao aparece no objeto).
                PoDmReport dmrep; memset(&dmrep, 0, sizeof(dmrep));
                int dm_func = 0;
                if (g_dm_va) {
                    dm_func = dm_is_functional(pid, g_dm_va, hint_known ? hint_pid : 0, g_dm_place_off,
                                               g_dm_children_off, "Players", &dmrep);
                    printf("RUN dm_func=%d place=%llu esperado=%llu filhos=%d servico_idx=%d why=\"%s\"\n",
                           dm_func, dmrep.place_id, dmrep.place_expected, dmrep.n_children, dmrep.service_index,
                           dmrep.why);
                }
                mem_ok = po_place_id_from_memory(pid, modname, crep.dm, hint_known ? hint_pid : 0, &mem_pid, &mem_off,
                                                 mwhy, sizeof(mwhy));
                if (dm_func) {
                    // a memoria e' a fonte: o log/hint so' serve de conferencia
                    place_id = dmrep.place_id; place_known = 1; mem_ok = 1; mem_pid = dmrep.place_id; mem_off = g_dm_place_off;
                    if (hint_known && hint_pid && hint_pid != dmrep.place_id) place_divergence = 1;
                    snprintf(mwhy, sizeof(mwhy), "DM_FUNCIONAL 0x%llX +0x%X = %llu", g_dm_va, g_dm_place_off, dmrep.place_id);
                } else if (mem_ok) {
            place_id = mem_pid; place_known = 1;
            if (hint_known && hint_pid && hint_pid != mem_pid) place_divergence = 1;
        } else if (hint_known) {
            place_id = hint_pid; place_known = 1;
        }
        applied_timeout = g_debounce_ms ? g_debounce_ms : po_debounce_timeout_for(place_id, place_known);
        printf("RUN place_id=%llu fonte=%s off=%s hint=%llu(%s) timeout=%llu ms div=%d\n",
                           place_id, dm_func ? "memoria(dm_funcional)" : (mem_ok ? "memoria" : (hint_known ? (hint_is_log ? "log" : "explicito") : "desconhecido")),
               mem_ok ? "medido" : "-", hint_pid, hint_known ? "conhecido" : "nao", applied_timeout,
               place_divergence);
        printf("RUN place_id memoria: %s | hint: %s\n", mem_ok ? mwhy : (mem_ok ? "" : mwhy), pwhy);

        // bloco extra do JSON: place_id/concat/parse localizados. Uma string = uma conversao: foi assim
    // que a lista de argumentos deixou de desalinhar (medido: JSON vazio por %s recebendo inteiro).
    char extra[640];
    snprintf(extra, sizeof(extra),
             "  \"mem_place_id\": %llu,\n  \"place_id_off\": \"0x%X\",\n  \"place_id_source\": \"%s\",\n"
             "  \"place_id_divergence\": %s,\n  \"place_id_hint\": %llu,\n"
             "  \"concat_dep\": %d,\n  \"concat_sites\": %d,\n  \"concat_us\": %llu,\n"
             "  \"dep\": %d,\n  \"dep_keys\": \"%s\",\n  \"parse_error_line\": 0,\n  \"parse_error_col\": 0,\n",
             mem_pid, mem_off, mem_ok ? "memory" : (hint_known ? (hint_is_log ? "log" : "explicit") : "none"),
             place_divergence ? "true" : "false", hint_pid, cdep.dep, cdep.sites, cdep.us, dep_eff, dep_keys);
    int fixture = target_is_fixture(pid);
                printf("CENSUS status=%s gate=%s allow=%d fixture=%d (imagem real do pid)\n", crep.status, gate.status,
                       gate.allow, fixture);
        printf("CENSUS why=\"%s\"\n", gate.why);

        // ---- IDENTITY DEBOUNCE ----------------------------------------------------------------
        // ALLOW_BY_VM_STATUS e' PRESUNCAO: o ScriptContext existe, mas o LocalPlayer pode ainda nao ter
        // sido populado (os primeiros ~200 ms do join). Em vez de executar, o loader re-caminha o censo
        // ate' a prova de identidade aparecer, com teto de tempo. O "relogio" da espera e' o PROPRIO
        // censo mais uma espera EVENTUAL no handle do alvo (acorda no exit do processo) — nao Sleep cego.
        unsigned long long vms = 0;
            unsigned long long v_us = census_us_total;
            int attempts = 1;
            int debounced = 0;
            if (gate.allow && !crep.go) {
                debounced = 1;
            unsigned long long budget = applied_timeout ? applied_timeout : 5000;
            unsigned long long interval = g_debounce_interval ? g_debounce_interval : 100;
            printf("CENSUS gate=%s -> DEBOUNCING (budget=%llu ms, intervalo=%llu ms, no_player_dep=%d)\n",
                   gate.status, budget, interval, g_no_player_dep);
            HANDLE hw = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
            unsigned long long t0 = GetTickCount64();
            int promoted = 0, minctx = 0, alive = 1;
            while (1) {
                unsigned long long el = GetTickCount64() - t0;
                if (el >= budget) break;
                unsigned long long wait = interval;
                if (el + wait > budget) wait = budget - el;
                if (hw && wait) {
                    DWORD w = WaitForSingleObject(hw, (DWORD)wait);
                    if (w == WAIT_OBJECT_0 || w == WAIT_FAILED) { alive = 0; break; }
                }
                unsigned long long c0 = qpc_us();
                            attempts++;
                            PoCensusReport r2; memset(&r2, 0, sizeof(r2));
                            po_census_validation(pid, modname, state_va, 0, g_expect_user_id, &r2);
                            census_us_total += qpc_us() - c0;
                crep = r2;
                if (r2.go) { promoted = 1; break; }
                if (g_no_player_dep && po_census_min_context(&r2)) { minctx = 1; break; }
                printf("CENSUS DEBOUNCING tentativa=%d t=%llu ms status=%s min_ctx=%d parent_hits=%d user_hits=%d lp=0x%llX\n",
                                   attempts, GetTickCount64() - t0, r2.status, po_census_min_context(&r2),
                                   r2.parent_hits, r2.user_hits, r2.localplayer);
            }
            if (hw) CloseHandle(hw);
            crep.attempts = attempts;
            crep.validation_us = census_us_total; crep.validation_ms = census_us_total / 1000;
            crep.debounce_ms = GetTickCount64() - t0;
            if (!alive) {
                gate.allow = 0;
                snprintf(gate.status, sizeof(gate.status), "DENY_TARGET_DIED");
                snprintf(gate.why, sizeof(gate.why), "alvo morreu durante o debounce (t=%llu ms, tentativas=%d)",
                         crep.debounce_ms, attempts);
                printf("CENSUS %s\n", gate.why);
            } else if (promoted) {
                gate.allow = 1;
                snprintf(gate.status, sizeof(gate.status), "ALLOW_GO");
                crep.promoted = 1;
                snprintf(gate.why, sizeof(gate.why),
                         "PROMOVIDO: ALLOW_BY_VM_STATUS -> ALLOW_GO em %llu ms e %d tentativa(s); "
                         "LocalPlayer 0x%llX validado (parent +0x%llX unico, userId +0x%llX)",
                         crep.debounce_ms, attempts, crep.localplayer, crep.parent_off, crep.user_off);
                printf("CENSUS %s\n", gate.why);
            } else if (minctx) {
                gate.allow = 1;
                snprintf(gate.status, sizeof(gate.status), "ALLOW_MIN_CONTEXT");
                snprintf(gate.why, sizeof(gate.why),
                         "fallback --no-player-dep: contexto minimo validado em %llu ms (DataModel=0x%llX "
                         "Workspace=0x%llX ReplicatedStorage=0x%llX, LocalPlayer=%s)",
                         crep.debounce_ms, crep.dm, crep.workspace, crep.replicated,
                         crep.localplayer ? "presente" : "AUSENTE");
                printf("CENSUS %s\n", gate.why);
            } else {
                gate.allow = 0;
                snprintf(gate.status, sizeof(gate.status), "DENY_TIMEOUT");
                snprintf(gate.why, sizeof(gate.why),
                         "timeout do debounce: %llu ms / %d tentativa(s) sem GO (ultimo status=%s, "
                         "min_ctx=%d, LocalPlayer=0x%llX)", crep.debounce_ms, attempts, crep.status,
                         po_census_min_context(&crep), crep.localplayer);
                printf("CENSUS %s\n", gate.why);
            }
            printf("CENSUS debounce attempts=%d census_us=%llu census_ms=%llu debounce_ms=%llu promoted=%d gate=%s\n",
                           crep.attempts, crep.validation_us, crep.validation_ms, crep.debounce_ms, crep.promoted, gate.status);
        } else {
            crep.attempts = 1;
            crep.validation_us = census_us_total; crep.validation_ms = census_us_total / 1000;
            crep.debounce_ms = 0;
            printf("CENSUS debounce attempts=1 census_us=%llu census_ms=%llu debounce_ms=0 promoted=0 gate=%s (GO imediato)\n",
                           crep.validation_us, crep.validation_ms, gate.status);
        }
        printf("CENSUS min_context=%d dm=0x%llX workspace=0x%llX replicated=0x%llX\n",
               po_census_min_context(&crep), crep.dm, crep.workspace, crep.replicated);
        // ---- FAIL-CLOSED do LocalPlayer: script com dependencia de jogador (dep!=0) exige que o
        // LocalPlayer seja CERTIFICADO pelo registro de instancias (UserId == selo E Parent == Players).
        // Sem isso nenhuma chamada e' feita ao alvo: DENY_NO_PLAYER, exit 4, mesmo com o gate aberto.
        PoPlayerReport pr; memset(&pr, 0, sizeof(pr));
        int player_req = (dep_eff != 0) ? 1 : 0;
        char pextra[768]; pextra[0] = 0;   // 768: precisa caber pextra+tail (medido: 384 truncava e deixava virgula solta)
        if (player_req) {
            unsigned long long pv = g_players_va ? g_players_va : (dm_func ? dmrep.service : 0);
            // ---- UID DA MEMORIA: o selo de identidade sai do LocalPlayer, nao do log ----
            PoSessionUid su; memset(&su, 0, sizeof(su));
            unsigned long long uid_seal = g_uid;
            if (g_sig_hit && g_sig_hit->has_uid && g_sig_hit->has_parent && !g_uid_strict) {
                po_extract_session_uid(pid, pv, uid_seal, (unsigned int)g_sig_hit->off_uid,
                                       (unsigned int)g_sig_hit->off_parent, &su);
                if (su.ok) {
                    if (g_uid && g_uid != su.uid_memory)
                        printf("WARNING_UID_MISMATCH: --uid=%llu mas a memoria do LocalPlayer diz %llu; "
                               "usando o da MEMORIA\n", g_uid, su.uid_memory);
                    uid_seal = su.uid_memory;
                    g_uid = uid_seal;
                } else {
                    printf("RUN uid memoria: NAO certificado (%s); usando o hint %llu\n", su.why, uid_seal);
                }
            }
            dm_find_local_player(pid, pv, uid_seal, 0x4000, &pr);
            printf("RUN player_req=1 players=0x%llX uid=%llu certified=%d lista[+0x%X]=%d off_uid=0x%X "
                   "off_parent=0x%X tentativas=%d vetores=%d nome=\"%s\"\n",
                   pv, g_uid, pr.certified, pr.off_playerlist, pr.playerlist_size, pr.off_uid,
                   pr.off_parent, pr.attempts, pr.vectors_seen, pr.name);
            snprintf(pextra, sizeof(pextra),
                 "  \"player_required\": %s,\n  \"player_certified\": %s,\n"
                 "  \"playerlist_off\": \"0x%X\",\n  \"playerlist_size\": %d,\n"
                 "  \"player_off_uid\": \"0x%X\",\n  \"player_off_parent\": \"0x%X\",\n"
                 "  \"player_search_attempts\": %d,\n  \"player_vectors_seen\": %d,\n"
                 "  \"player_va\": \"0x%llX\",\n  \"player_name\": \"%s\",\n  \"player_uid\": %llu\n",
                 player_req ? "true" : "false", pr.certified ? "true" : "false", pr.off_playerlist,
                 pr.playerlist_size, pr.off_uid, pr.off_parent, pr.attempts, pr.vectors_seen, pr.player_va,
                 pr.name, pr.uid);
            {   // uid da memoria + origem das assinaturas (montado com %c=10 para nao depender de escape)
                char nl = (char)10;
                char tail[400];
                snprintf(tail, sizeof(tail),
                         ",%c  \"player_uid_memory\": %llu,%c  \"player_uid_hint\": %llu,%c"
                         "  \"uid_mismatch\": %s,%c  \"signature_build\": \"%s\",%c"
                         "  \"signature_source\": \"%s\"%c",
                         nl, su.uid_memory, nl, g_uid_strict ? g_uid : (su.uid_hint ? su.uid_hint : g_uid), nl,
                         su.mismatch ? "true" : "false", nl,
                         g_sig_hit ? g_sig_hit->build_id : "-", nl,
                         g_sig_hit ? "map" : "flags", nl);
                strncat(pextra, tail, sizeof(pextra) - strlen(pextra) - 1);
            }
            {   // auto-calibracao (Day-1) + stress test: sempre publicados
                char nl = (char)10;
                char tail[420];
                snprintf(g_stress_result, sizeof(g_stress_result), "%s",
                         !g_stress_prev_pid ? "n/a" :
                         (g_stress_prev_pid != (unsigned long long)pid && pr.certified && place_known)
                             ? "REBOOT_OK" : "REBOOT_FAIL");
                snprintf(tail, sizeof(tail),
                         ",%c  \"auto_calibrated\": %s,%c  \"signature_persisted\": %s,%c"
                         "  \"auto_calibration\": \"%s\",%c  \"signature_hash\": \"%s\",%c"
                         "  \"stress_test_result\": \"%s\",%c  \"stress_prev_pid\": %llu%c",
                         nl, g_auto_cal ? "true" : "false", nl, g_sig_persisted ? "true" : "false", nl,
                         g_auto_cal_verdict[0] ? g_auto_cal_verdict : "-", nl,
                         g_sig_hit && g_sig_hit->has_hash ? g_sig_hit->hash : "-", nl,
                         g_stress_result, nl, g_stress_prev_pid, nl);
                strncat(pextra, tail, sizeof(pextra) - strlen(pextra) - 1);
            }
            if (!pr.certified) {
                snprintf(gate.status, sizeof(gate.status), "DENY_NO_PLAYER");
                gate.allow = 0;
                printf("RUN=REFUSED DENY_NO_PLAYER (dep=%d uid=%llu sem certificacao pelo registro de "
                       "instancias: %s)\n", dep_eff, g_uid, pr.why);
                write_refused_json(out_json, extra, "ERROR_NO_PLAYER", crep.status, gate.status, crep.attempts,
                                   crep.validation_ms, crep.validation_us, crep.debounce_ms,
                                   po_census_min_context(&crep), place_id, applied_timeout,
                                   dep_override ? "true" : "false", dep_keys, dep.us, modname, pid, pextra);
                return 4;
            }
        }
        // A isencao do alvo de CONTROLE vale so' para "sem contexto nenhum" (censo sem GO e sem vm_status).
    // Um debounce que terminou em DENY_TIMEOUT/DENY_TARGET_DIED e' veredito DEFINITIVO: nao pode ser
    // ignorado por ser a bancada — era exatamente o buraco que deixava o chunk rodar com gate fechado
    // (medido: status=SUCCESS com gate=DENY_TIMEOUT).
    if (!gate.allow && !(fixture && !debounced)) {
            const char* err = !strcmp(gate.status, "DENY_TIMEOUT") ? "ERROR_CENSUS_TIMEOUT"
                                        : !strcmp(gate.status, "DENY_TARGET_DIED") ? "ERROR_TARGET_DIED"
                                        : !strcmp(gate.status, "DENY_NO_PLAYER") ? "ERROR_NO_PLAYER"
                                        : "ERROR_CENSUS_GATE";
            printf("RUN=REFUSED %s (%s)\n", gate.status, err);
            write_refused_json(out_json, extra, err, crep.status, gate.status, crep.attempts,
                               crep.validation_ms, crep.validation_us, crep.debounce_ms,
                               po_census_min_context(&crep), place_id, applied_timeout,
                               dep_override ? "true" : "false", dep_keys, dep.us, modname, pid, pextra);
            return 4;
        }
    // bloco extra do JSON: place_id/concat/parse localizados (uma string = uma conversao, sem risco de
            // desalinhar a lista de argumentos)
            RcEngine eng; memset(&eng, 0, sizeof(eng));
            if (!rcm_open(&eng, pid, modname)) { printf("RUN=FAIL motor (rcm_open)\n"); return 1; }
            LvReport lv; memset(&lv, 0, sizeof(lv));
    int ok = lx_run_blob_file(&eng, state_va, eng.base + load_rva, eng.base + fcall_rva, blob, -1.0, 4096, &lv);
    int alive = eng.hp ? 1 : 0;
    rcm_close(&eng);
    printf("RUN status=%s load_rax=%llu tt_funcao=%d ret_tt=%d valor=%g topo=%d slots=%d janela=%dB gt=%d "
           "alive=%d %llu ms erro=\"%s\"\n",
           lv.ok ? "SUCCESS" : "FAILED", lv.load_rax, lv.func_tt, lv.ret_tt, lv.ret_num,
           lv.stack_restored, lv.slots_restored, lv.window_bytes, lv.gt_intact, alive, lv.ms, lv.err_msg);
    if (out_json) {
        FILE* jf = fopen(out_json, "wb");
        if (jf) {
            fprintf(jf, "{\n%s  \"mode\": \"run\",\n  \"status\": \"%s\",\n  \"src\": \"%s\",\n"
                                    "  \"blob\": \"%s\",\n  \"module\": \"%s\",\n  \"pid\": %lu,\n"
                                    "  \"census_status\": \"%s\",\n  \"gate_status\": \"%s\",\n"
                                    "  \"census_attempts\": %d,\n  \"census_ms\": %llu,\n  \"census_us\": %llu,\n  \"debounce_ms\": %llu,\n"
                                                                        "  \"census_promoted\": %s,\n  \"min_context\": %d,\n"
                                                                        "  \"place_id\": %llu,\n  \"place_id_known\": %s,\n"
                                                                        "  \"applied_timeout_ms\": %llu,\n"
                                                                        "  \"dependency_override\": %s,\n  \"dependency_keys\": \"%s\",\n"
                                                                        "  \"dep_scan_us\": %llu,\n"
                                    "  \"workspace\": \"0x%llX\",\n  \"replicated_storage\": \"0x%llX\",\n"
                                    "  \"localplayer\": \"0x%llX\",\n  \"parent_off\": \"0x%llX\",\n  \"user_off\": \"0x%llX\",\n"
                                    "  \"load_va\": \"0x%llX\",\n  \"f_call_va\": \"0x%llX\",\n"
                        "  \"load_rax\": %llu,\n  \"func_tt\": %d,\n  \"ret_tt\": %d,\n  \"ret_num\": %g,\n"
                        "  \"top_before\": \"0x%llX\",\n  \"top_after\": \"0x%llX\",\n"
                        "  \"stack_restored\": %s,\n  \"slots_restored\": %d,\n  \"window_bytes\": %d,\n"
                        "  \"gt_intact\": %d,\n  \"target_alive\": %s,\n  \"ms\": %llu,\n"
                        "  \"load_error\": \"%s\",\n"
                        "  \"note\": \"expect<0: criterio = chunk produziu resultado; erro de RUNTIME nao "
                        "tem pcall (o projeto nao tem luaD_pcall separado)\"\n",
                    extra,
                    lv.ok ? "SUCCESS" : "FAILED", src, blob, modname ? modname : "?", pid,
                                        crep.status, gate.status, crep.attempts, crep.validation_ms, crep.validation_us, crep.debounce_ms,
                                        crep.promoted ? "true" : "false", po_census_min_context(&crep),
                                        place_id, place_known ? "true" : "false", applied_timeout,
                                        dep_override ? "true" : "false", dep.keys, dep.us,
                                        crep.workspace, crep.replicated, crep.localplayer, crep.parent_off, crep.user_off,
                                        eng.base + load_rva, eng.base + fcall_rva, lv.load_rax, lv.func_tt, lv.ret_tt, lv.ret_num,
                    lv.top_before, lv.top_after, lv.stack_restored ? "true" : "false", lv.slots_restored,
                    lv.window_bytes, lv.gt_intact, alive ? "true" : "false", lv.ms, lv.err_msg);
            if (pextra[0]) { fputs(",", jf); fputs(pextra, jf); }
            fputs("\n}\n", jf);
            fclose(jf);
        }
    }
    (void)alive;
    return (lv.ok && alive) ? 0 : 1;
}

static unsigned long long g_dm_timeout = 0, g_dm_poll = 0, g_dm_budget = 0;
static const char* g_local_place = NULL;      // --local-place: fase LOCAL_BOOTSTRAP
static int run_production(DWORD pid, const char* out_json, const char* modname,
                          unsigned long long state_va, const char* log_dir,
                          unsigned long long dm_timeout, unsigned long long dm_poll,
                          unsigned long long dm_budget) {
    ProdOpts o; memset(&o, 0, sizeof(o));
    o.local_place = g_local_place;     // --local-place: fase LOCAL_BOOTSTRAP (probe read-only)
    o.pid = pid;
    o.module = modname;
    o.state_va = state_va;
    o.snippet = HV_SNIPPET;
    o.log_dir = log_dir;
    o.out_json = out_json;
    o.f_call_rva = 0;                 // resolver por pfunc_resolver (ERROR_NO_PFUNC se não achar)
    o.armed = 1;
    o.derive_abi = 1;
    o.poison_mask = 1u;               // só o ponteiro de função (CallS+0x00) — nresults não se envenena
    o.window = 0x60;
    o.timeout_ms = 0;
    o.wait_dm = 1;
    o.dm_timeout_ms = dm_timeout;      // 0 -> 60 s (default do waiter)
    o.dm_poll_ms = dm_poll;
    o.dm_scan_budget_ms = dm_budget;
    ProdReport r; memset(&r, 0, sizeof(r));
    int ok = prod_run(&o, &r);
    printf("PRODUCTION status=%s error=%s f_call=0x%llX(%s) abi=%s offsets=%d exec=%s out=\"%s\" "
           "alive=%d total=%llu ms\n",
           r.status, r.error, r.f_call_va, r.fcall_source,
           r.abi_derived ? "DERIVED" : (r.abi_attempted ? "FAILED" : "SKIPPED"),
           r.abi.n_derived_offsets, r.lua_exec_status, r.test_output, r.target_alive, r.total_ms);
    return ok ? 0 : 1;
}
// Ordem obrigatoria: (1) lua_State medido/validado (nao presumido), (2) gt da tabela de globais,
// (3) TObject do `game` pela propria tabela, (4) XREF da ancora medida, (5) layout do TObject,
// (6) execucao — que so' acontece se o gate do XREF fechar; senao o JSON diz qual gate falhou e
// com que numero. Nenhum caminho inventa SUCCESS.
static int lua_exec_hook_call4(DWORD pid, const char* modname, unsigned long long fn_va,
                               unsigned long long a1, unsigned long long a2,
                               unsigned long long a3, unsigned long long a4,
                               unsigned long long* rax_out, int seconds) {
    HANDLE hp = OpenProcess(PROCESS_ALL_ACCESS, FALSE, pid);
    if (!hp) { printf("MEASURE exec: OpenProcess err=%lu\n", GetLastError()); return 0; }
    unsigned long long ulo = 0, uhi = 0;
    if (!module_range(pid, "user32.dll", &ulo, &uhi)) { CloseHandle(hp); return 0; }
    HMODULE hloc = LoadLibraryA("user32.dll");
    unsigned long long u_rva = (unsigned long long)((ULONG_PTR)GetProcAddress(hloc, "PeekMessageW") - (ULONG_PTR)hloc);
    unsigned long long hook_va = ulo + u_rva;
    unsigned char pro[32]; SIZE_T rd = 0;
    if (!ReadProcessMemory(hp, (void*)(ULONG_PTR)hook_va, pro, 32, &rd)) { CloseHandle(hp); return 0; }
    int stolen = 0;
    for (int i = 0; i < 12 && stolen < 14; i++) {
        hde64s hs; memset(&hs, 0, sizeof(hs));
        unsigned int len = hde64_disasm(pro + stolen, &hs);
        if (!len || (hs.flags & F_ERROR)) { CloseHandle(hp); return 0; }
        if ((hs.flags & F_DISP32) && (hs.modrm & 0xC7) == 0x05) { CloseHandle(hp); return 0; }
        stolen += (int)len;
    }
    unsigned char* dp = (unsigned char*)VirtualAllocEx(hp, NULL, 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    unsigned char* code = (unsigned char*)VirtualAllocEx(hp, NULL, 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!dp || !code) { CloseHandle(hp); return 0; }
    unsigned long long dp_va = (unsigned long long)(ULONG_PTR)dp, code_va = (unsigned long long)(ULONG_PTR)code;
    unsigned long long tramp_va = code_va, stub_va = code_va + 0x100;
    SIZE_T bw = 0;
    Emit t; memcpy(t.b, pro, stolen); t.n = stolen;
    t.u8(0xFF); t.u8(0x25); t.u32(0); t.u64(hook_va + stolen);
    if (!WriteProcessMemory(hp, (void*)(ULONG_PTR)tramp_va, t.b, t.n, &bw)) { CloseHandle(hp); return 0; }
    Emit d;
    d.u8(0x9C);                                             // pushfq
    d.u8(0x50); d.u8(0x51); d.u8(0x52);
    d.u8(0x41); d.u8(0x50); d.u8(0x41); d.u8(0x51);         // salva rax rcx rdx r8 r9
    d.rax(dp_va); d.u8(0x48); d.u8(0xFF); d.u8(0x00);       // inc qword [dp]
    d.rcx(a1); d.rdx(a2);
    d.u8(0x49); d.u8(0xB8); d.u64(a3);                      // mov r8, a3
    d.u8(0x49); d.u8(0xB9); d.u64(a4);                      // mov r9, a4
    d.u8(0x48); d.u8(0x83); d.u8(0xEC); d.u8(0x28);
    d.rax(fn_va); d.u8(0xFF); d.u8(0xD0);                   // call rax
    d.u8(0x48); d.u8(0x83); d.u8(0xC4); d.u8(0x28);
    d.rdx(dp_va); d.u8(0x48); d.u8(0x89); d.u8(0x42); d.u8(0x08); // [dp+8]=rax
    d.u8(0x41); d.u8(0x59); d.u8(0x41); d.u8(0x58);
    d.u8(0x5A); d.u8(0x59); d.u8(0x58);
    d.u8(0x9D);
    d.rax(tramp_va); d.u8(0xFF); d.u8(0xE0);
    if (!WriteProcessMemory(hp, (void*)(ULONG_PTR)stub_va, d.b, d.n, &bw)) { CloseHandle(hp); return 0; }
    unsigned char patch[14] = { 0xFF, 0x25, 0, 0, 0, 0 };
    memcpy(patch + 6, &stub_va, 8);
    DWORD oldp = 0;
    if (!VirtualProtectEx(hp, (void*)(ULONG_PTR)hook_va, 16, PAGE_EXECUTE_READWRITE, &oldp)) { CloseHandle(hp); return 0; }
    WriteProcessMemory(hp, (void*)(ULONG_PTR)hook_va, patch, 14, &bw);
    VirtualProtectEx(hp, (void*)(ULONG_PTR)hook_va, 16, oldp, &oldp);

    volatile long stop = 0;
    struct P { volatile long* stop; DWORD pid; unsigned long long posts; } pa = { &stop, pid, 0 };
    HANDLE th = CreateThread(NULL, 0, pump_thread, &pa, 0, NULL);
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
    VirtualProtectEx(hp, (void*)(ULONG_PTR)hook_va, 16, PAGE_EXECUTE_READWRITE, &oldp);
    WriteProcessMemory(hp, (void*)(ULONG_PTR)hook_va, pro, stolen, &bw);
    VirtualProtectEx(hp, (void*)(ULONG_PTR)hook_va, 16, oldp, &oldp);
    CloseHandle(hp);
    if (rax_out) *rax_out = ret;
    return (int)hits;
}

static int run_lua_exec(DWORD pid, const char* out_json, const char* modname,
                        unsigned long long state_va, unsigned long long game_obj, int armed,
                        int stub_check, unsigned long long* only_list, int n_only, int derive_abi) {
    // ---- modo PRODUÇÃO: --exec-armed + --derive-abi = uma passada pelo ProductionRunner
    // (validar VM -> resolver f_call -> isolar ABI por falha real -> executar -> JSON, inclusive
    // parcial se o cliente morrer). O caminho antigo (XREF/TObject/candidatos) fica para
    // diagnóstico; produção não paga esse custo.
    if (armed && derive_abi) {
        char logdir[512] = "";
        const char* la = getenv("LOCALAPPDATA");
        if (la) snprintf(logdir, sizeof(logdir), "%s\\Roblox\\logs", la);
        if (!state_va) { state_va = resolve_state_auto(pid); printf("MEASURE state_auto=0x%llX\n", state_va); }
        printf("MEASURE modo=producao (state -> f_call -> ABI por falha -> execucao)\n");
        return run_production(pid, out_json, modname, state_va, logdir,
                              g_dm_timeout, g_dm_poll, g_dm_budget);
    }
    HANDLE hp = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, pid);
    if (!hp) { printf("LUA-EXEC=FAIL OpenProcess err=%lu\n", GetLastError()); return 1; }
    unsigned long long base = 0, bend = 0;
    if (!module_range(pid, modname, &base, &bend)) { printf("FAIL modulo\n"); return 1; }

    // ---- 1. lua_State: validado pelos offsets medidos (tt=9, global-L=0x90, mainthread back-ptr)
    if (!state_va) { state_va = resolve_state_auto(pid); printf("MEASURE state_auto=0x%llX\n", state_va); }
    int state_ok = state_va ? is_lua_state(hp, state_va, NULL) : 0;
    unsigned long long gt = 0;
    if (state_ok) { SIZE_T g = 0; ReadProcessMemory(hp, (void*)(ULONG_PTR)(state_va + 0x78), &gt, 8, &g); }
    printf("MEASURE lua_state=0x%llX valido=%d gt=0x%llX\n", state_va, state_ok, gt);

    // ---- 2. TObject do `game`: pela tabela de globais (chave string medida), nao por pilha
    unsigned long long tv_addr = 0, gval = 0; int gtt = -1;
    if (!game_obj && state_ok && gt) {
        if (tobject_find_global(pid, modname, gt, "game", &tv_addr, &gval, &gtt)) {
            game_obj = gval;
            printf("MEASURE global 'game': tvalue=0x%llX valor=0x%llX tt=%d\n", tv_addr, gval, gtt);
        } else printf("MEASURE global 'game': NAO achado na tabela (gt=0x%llX)\n", gt);
    }

    // ---- 3. XREF
    XsReport xs; memset(&xs, 0, sizeof(xs));
    int ok_xs = luau_xref_scan(pid, modname, &xs);
    printf("MEASURE xref ok=%d selftest_throw=%d .text=[0x%llX..0x%llX] varridos=%llu B em %llu ms\n",
           ok_xs, xs.rawrun_selftest_ok, xs.text_rva, xs.text_rva + xs.text_size, xs.scanned, xs.scan_ms);
    printf("MEASURE xref rawrun_va=0x%llX E8=%d callers=%d nos=%d arestas_l2=%d\n",
           xs.rawrun_va, xs.e8_total, xs.sites, xs.nodes, xs.edges_l2);
    printf("MEASURE xref luaD_pcall=%s lua_pcall_rva=0x%llX protectedparser=0x%llX verdict=\"%s\"\n",
           xs.luaD_pcall_rva ? "separado" : "INLINADO", xs.lua_pcall_rva, xs.protectedparser_rva, xs.verdict);
    for (int i = 0; i < xs.nodes; i++) {
        XsNode* n = &xs.list[i];
        printf("MEASURE no[%02d] rva=0x%llX sites=%d l2=%d api=%d status=%d nres=%d pfunc_const=%d score=%d\n",
               i, n->func_rva, n->sites, n->callers_l2, n->api_checkstack, n->status_check,
               n->store_arg_nresults, n->pfunc_const, n->score);
    }

    // ---- 4. layout do TObject
    TmReport tm; memset(&tm, 0, sizeof(tm));
    int ok_tm = game_obj ? tobject_map(pid, modname, game_obj, &tm) : 0;
    if (ok_tm) {
        printf("MEASURE tobject obj=0x%llX campos=%d vtable_offset=%d vtable=0x%llX entradas_na_imagem=%d\n",
               tm.obj, tm.fields, (int)tm.vtable_offset, tm.vtable, tm.vt_in_image);
        printf("MEASURE tobject name_offset=%d name=\"%s\" sub_obj=0x%llX sub_vt_off=%d sub_vtable=0x%llX\n",
               (int)tm.name_offset, tm.name_str, tm.sub_obj, (int)tm.sub_vtable_offset, tm.sub_vtable);
        for (int i = 0; i < tm.fields; i++)
            if (tm.f[i].kind == 2 || tm.f[i].ascii[0])
                printf("MEASURE campo +0x%02X = 0x%llX kind=%d ascii=\"%s\"\n",
                       tm.f[i].off, tm.f[i].val, tm.f[i].kind, tm.f[i].ascii);
    } else printf("MEASURE tobject: NAO mapeado (game_object_addr=0x%llX)\n", game_obj);

    // ---- 5. validacao em runtime de TODOS os candidatos + execucao do snippet
    // A diretiva pede para relaxar o gate e validar em runtime. Relaxado o gate, a chamada e'
    // intrinsecamente perigosa (12 dos 13 candidatos nao tem assinatura de pcall): por isso toda
    // chamada roda com a guarda VEH do RcEngine armada, e a pilha do Lua e' restaurada sempre.
    unsigned long long stub_pcall = 0, stub_load = 0, rax = 0;
    char status[256], test_out[512] = "";
    unsigned long long transport_rax = 0;
    CvReport cv; memset(&cv, 0, sizeof(cv));
    SxReport sx; memset(&sx, 0, sizeof(sx));
    PrReport pr; memset(&pr, 0, sizeof(pr));
    LxReport lx; memset(&lx, 0, sizeof(lx));
    RcEngine eng; memset(&eng, 0, sizeof(eng));
    int rcm_ok = 0;

    if (stub_check) {
        unsigned long long klo = 0, khi = 0;
        HMODULE hk = GetModuleHandleA("kernel32.dll");
        unsigned long long gtc_rva = (unsigned long long)((ULONG_PTR)GetProcAddress(hk, "GetTickCount") - (ULONG_PTR)hk);
        if (module_range(pid, "kernel32.dll", &klo, &khi)) {
            int h = lua_exec_hook_call4(pid, modname, klo + gtc_rva, 0, 0, 0, 0, &transport_rax, 5);
            printf("MEASURE transporte: GetTickCount@0x%llX hits=%d rax=%llu nos=%llu delta_ms=%lld\n",
                   klo + gtc_rva, h, transport_rax, (unsigned long long)GetTickCount(),
                   (long long)transport_rax - (long long)(GetTickCount() & 0xFFFFFFFFULL));
        }
    }

    // ---- PfuncResolver (só leitura; roda mesmo sem --exec-armed)
    if (state_ok) {
        pr_resolve(pid, modname, &xs, &pr);
        printf("MEASURE pr: nos=%d f_call=%s rva=0x%llX\n", pr.n,
               pr.f_call_rva ? pr.best_why : "NAO RESOLVIDO", pr.f_call_rva);
        for (int pi = 0; pi < pr.n; pi++) {
            PrEntry* e = &pr.e[pi];
            printf("MEASURE pr[%02d] no=0x%llX pfunc=0x%llX q0=%d d0=%d q8=%d d8=%d jmp=%d score=%d %s\n",
                   pi, e->node_rva, e->pfunc_rva, e->reads_qword_at_0, e->reads_dword_at_0,
                   e->reads_qword_at_8, e->reads_dword_at_8, e->tail_jmp, e->score, e->verdict);
        }
    }

    if (!state_ok) {
        snprintf(status, sizeof(status), "ERROR: lua_State invalido (0x%llX)", state_va);
    } else if (!armed) {
        snprintf(status, sizeof(status), "READY_NOT_ARMED: use --exec-armed para sondar candidatos em runtime");
    } else {
        rcm_ok = rcm_open(&eng, pid, modname);
        if (!rcm_ok) {
            snprintf(status, sizeof(status), "ERROR: motor de chamada remota nao abriu");
        } else {
            // ---- LuaExecutor via f_call: executa o snippet de verdade
            if (pr.f_call_rva) {
                char logdir2[512] = "";
                const char* la2 = getenv("LOCALAPPDATA");
                if (la2) snprintf(logdir2, sizeof(logdir2), "%s\\Roblox\\logs", la2);
                lx_execute_derive(&eng, modname, state_va, gt, base + pr.f_call_rva, HV_SNIPPET,
                                  logdir2, derive_abi, &lx);
                if (lx.loaded && lx.ran) snprintf(status, sizeof(status), "SUCCESS");
                else if (!lx.loaded)
                    snprintf(status, sizeof(status), "ERROR: f_call(loadstring) nao devolveu funcao%s%s",
                             lx.load_err[0] ? ": " : "", lx.load_err);
                else
                    snprintf(status, sizeof(status), "ERROR: chunk executou mas sem retorno legivel (tt=%d)", lx.ret_tt);
                snprintf(test_out, sizeof(test_out), "%s", lx.test_output);
            }
            // se o caminho f_call já executou, não sonda candidato nenhum (evita gastar o VM)
            if (!(lx.loaded && lx.ran))
                cv_validate_ex(&eng, &xs, state_va, gt, game_obj, only_list, n_only, &cv);
            printf("MEASURE cal: resumo lua_state=%d gt=%d tstring=%d (%s) %d ms\n",
                   cv.cal_lua_state_ok, cv.cal_gt_ok, cv.cal_tstring_ok,
                   cv.cal_reason[0] ? cv.cal_reason : "ok", cv.cal_ms);
            if (!cv.valid_rva) {
                int faults = 0;
                for (int i = 0; i < cv.n_cand; i++) faults += cv.probes[i].faulted ? 1 : 0;
                snprintf(status, sizeof(status),
                         "ERROR: nenhum dos %d candidatos validou (sondados=%d, excecoes=%d) - nenhum tem semantica de lua_pcall",
                         cv.n_cand, cv.n_probed, faults);
            } else {
                stub_pcall = base + cv.valid_rva;
                char logdir[512] = "";
                const char* la = getenv("LOCALAPPDATA");
                if (la) snprintf(logdir, sizeof(logdir), "%s\\Roblox\\logs", la);
                sx_execute(&eng, state_va, gt, stub_pcall, HV_SNIPPET, logdir, &sx);
                snprintf(test_out, sizeof(test_out), "%s", sx.test_output);
                if (sx.load_ok && sx.ran && sx.run_rax == 0)
                    snprintf(status, sizeof(status), "SUCCESS");
                else if (!sx.load_ok)
                    snprintf(status, sizeof(status), "ERROR: loader (loadstring): %s",
                             sx.load_err[0] ? sx.load_err : "sem mensagem");
                else
                    snprintf(status, sizeof(status), "ERROR: chunk rax=%llu fault=%d ret_tt=%d",
                             sx.run_rax, sx.run_faulted, sx.ret_tt);
            }
            rcm_close(&eng);
        }
    }
    printf("MEASURE lua_exec_status=%s\n", status);

    // ---- 6. JSON com o schema pedido
    FILE* jf = fopen(out_json, "wb");
    if (jf) {
        SYSTEMTIME st; GetLocalTime(&st);
        fprintf(jf, "{\n  \"pid\": %lu,\n  \"timestamp\": \"%04d-%02d-%02dT%02d:%02d:%02d.%03d-03:00\",\n",
                pid, st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
        fprintf(jf, "  \"mode\": \"lua-exec\",\n");
        fprintf(jf, "  \"base_roblox\": %llu,\n  \"lua_state_addr\": %llu,\n  \"lua_state_valid\": %s,\n",
                base, state_va, state_ok ? "true" : "false");
        fprintf(jf, "  \"gt\": %llu,\n  \"game_tvalue\": %llu,\n  \"game_tag\": %d,\n",
                gt, tv_addr, gtt);
        fprintf(jf, "  \"game_object_addr\": %llu,\n", game_obj);
        fprintf(jf, "  \"xref_analysis\": {\n    \"rawrun_protected_va\": %llu,\n    \"throw_va\": %llu,\n",
                xs.rawrun_va, xs.throw_va);
        fprintf(jf, "    \"ancora_selftest\": %s,\n", xs.rawrun_selftest_ok ? "true" : "false");
        fprintf(jf, "    \"text_rva\": %llu,\n    \"text_size\": %llu,\n    \"bytes_lidos\": %llu,\n    \"scan_ms\": %llu,\n",
                xs.text_rva, xs.text_size, xs.scanned, xs.scan_ms);
        fprintf(jf, "    \"e8_total\": %d,\n    \"callers_found\": %d,\n    \"funcoes_chamadoras\": %d,\n    \"arestas_nivel2\": %d,\n",
                xs.e8_total, xs.sites, xs.nodes, xs.edges_l2);
        fprintf(jf, "    \"lua_d_pcall_rva\": %llu,\n    \"lua_pcall_rva\": %llu,\n    \"protectedparser_rva\": %llu,\n",
                xs.luaD_pcall_rva, xs.lua_pcall_rva, xs.protectedparser_rva);
        fprintf(jf, "    \"verdict\": \"%s\",\n    \"nos\": [\n", xs.verdict);
        for (int i = 0; i < xs.nodes; i++) {
            XsNode* n = &xs.list[i];
            fprintf(jf, "%s      {\"rva\": %llu, \"sites\": %d, \"callers_l2\": %d, \"api_checkstack\": %s,"
                        " \"status_check\": %s, \"store_arg_nresults\": %s, \"pfunc_const\": %s, \"score\": %d}",
                    i ? ",\n" : "", n->func_rva, n->sites, n->callers_l2,
                    n->api_checkstack ? "true" : "false", n->status_check ? "true" : "false",
                    n->store_arg_nresults ? "true" : "false", n->pfunc_const ? "true" : "false", n->score);
        }
        fprintf(jf, "\n    ]\n  },\n");
        fprintf(jf, "  \"tobject_layout\": {\n    \"mapped\": %s,\n    \"fields_scanned\": %d,\n",
                ok_tm ? "true" : "false", ok_tm ? tm.fields : 0);
        if (tm.vtable_offset == TM_NO_OFFSET) fprintf(jf, "    \"vtable_offset\": null,\n");
        else fprintf(jf, "    \"vtable_offset\": %u,\n", tm.vtable_offset);
        fprintf(jf, "    \"vtable_addr\": %llu,\n    \"vt_entries_in_image\": %d,\n", tm.vtable, tm.vt_in_image);
        if (tm.name_offset == TM_NO_OFFSET) fprintf(jf, "    \"name_offset\": null,\n");
        else fprintf(jf, "    \"name_offset\": %u,\n", tm.name_offset);
        fprintf(jf, "    \"name_str\": \"%s\",\n    \"sub_obj\": %llu,\n    \"sub_vtable_offset\": %u,\n    \"sub_vtable\": %llu\n  },\n",
                tm.name_str, tm.sub_obj, tm.sub_vtable_offset, tm.sub_vtable);
        fprintf(jf, "  \"pfunc_resolution\": {\"f_call_rva\": %llu, \"status\": \"%s\", \"error\": \"%s\","
                    " \"nos_analisados\": %d},\n",
                pr.f_call_rva, pr.f_call_rva ? "VALID" : "INVALID",
                pr.f_call_rva ? "" : "nenhum Pfunc com assinatura de CallS",
                pr.n);
        fprintf(jf, "  \"execution_ms\": %llu,\n", lx.ms);
        fprintf(jf, "  \"abi_derivation\": {\"attempted\": %s, \"status\": \"%s\", \"iterations\": %d,"
                    " \"offsets\": %d, \"ms\": %llu},\n",
                lx.abi_attempted ? "true" : "false",
                lx.abi_attempted ? (lx.abi_derived ? "DERIVED" : "FAILED") : "SKIPPED",
                lx.abi_iterations, lx.n_abi_offsets, lx.abi_ms);
        fprintf(jf, "  \"callinfo_layout\": [");
        for (int i = 0; i < lx.n_abi_offsets; i++)
            fprintf(jf, "%s{\"offset\": %u, \"field\": \"+0x%X\", \"value\": %llu}",
                    i ? "," : "", lx.abi_offsets[i], lx.abi_offsets[i], 0ULL);
        fprintf(jf, "],\n");
        fprintf(jf, "  \"state_calibration\": {\"lua_state\": \"%s\", \"gt\": \"%s\", \"tstring\": \"%s\","
                    " \"reason\": \"%s\", \"top\": %llu, \"ms\": %d},\n",
                cv.cal_lua_state_ok ? "VALID" : "INVALID",
                cv.cal_gt_ok ? "VALID" : "INVALID",
                cv.cal_tstring_ok == 1 ? "VALID" : (cv.cal_tstring_ok == 0 ? "INVALID" : "N/A"),
                cv.cal_reason, cv.cal_top, cv.cal_ms);
        fprintf(jf, "  \"candidate_validation\": [\n");
        for (int i = 0; i < cv.n_cand; i++) {
            CvProbe* pr = &cv.probes[i];
            fprintf(jf, "%s    {\"rva\": %llu, \"va\": %llu, \"status\": \"%s\", \"called\": %s, \"faulted\": %s,"
                        " \"rax\": %llu, \"exception_code\": %llu, \"exception_rip\": %llu,"
                        " \"ret_tt\": %d, \"measured\": %s, \"top_before\": %llu, \"top_after\": %llu, \"lua_state\": %llu,"
                        " \"ret\": \"%s\", \"ms\": %llu, \"stack_dump\": \"%s\", \"error\": \"%s\"}",
                    i ? ",\n" : "", pr->rva, pr->va,
                    (pr->status_lua_ok && pr->ret_is_string) ? "VALID"
                        : (!pr->measured ? "NO_MEASURE" : "INVALID"),
                    pr->called ? "true" : "false", pr->faulted ? "true" : "false",
                    pr->rax, pr->ex_code, pr->ex_rip, pr->ret_tt,
                    pr->measured ? "true" : "false",
                    pr->top_before, pr->top_after, state_va,
                    pr->ret_str, pr->ms, pr->stack_dump, pr->note);
        }
        fprintf(jf, "\n  ],\n");
        fprintf(jf, "  \"runtime_validation_ms\": %llu,\n", cv.total_ms);
        // Fallback pedido pela diretiva. Medido: nesta build luaD_pcall NAO existe como corpo
        // separado (os 13 chamadores de rawrun passam Pfunc constante = corpo inlinado), entao o
        // fallback e' NOT_APPLICABLE com o motivo e o numero, nao uma chamada especulativa.
        fprintf(jf, "  \"lua_d_pcall_fallback\": {\"applicable\": %s, \"rva\": %llu,"
                    " \"reason\": \"%s\"},\n",
                xs.luaD_pcall_rva ? "true" : "false", xs.luaD_pcall_rva,
                xs.luaD_pcall_rva ? "corpo separado encontrado; probe nao executado nesta rodada"
                                  : "corpo inlinado nos 13 chamadores (medido): nao ha alvo para chamar");
        fprintf(jf, "  \"validated_candidate_rva\": %llu,\n", cv.valid_rva);
        fprintf(jf, "  \"gate_relaxado\": {\"candidatos\": %d, \"na_faixa_38_40MB\": %d},\n",
                cv.n_cand, cv.range_only_38_40mb);
        fprintf(jf, "  \"snippet\": {\"len\": %u, \"tstring_va\": %llu, \"load_attempted\": %s, \"load_ok\": %s,"
                    " \"load_err\": \"%s\", \"load_ms\": %llu, \"ran\": %s, \"run_rax\": %llu, \"run_faulted\": %s,"
                    " \"ret_tt\": %d, \"path\": \"%s\", \"exec_ms\": %llu},\n",
                sx.source_len, sx.snippet_va, sx.load_attempted ? "true" : "false", sx.load_ok ? "true" : "false",
                sx.load_err, sx.load_ms, sx.ran ? "true" : "false", sx.run_rax,
                sx.run_faulted ? "true" : "false", sx.ret_tt, sx.fallback, sx.exec_ms);
        fprintf(jf, "  \"lua_pcall_rva\": %llu,\n", cv.valid_rva);
        fprintf(jf, "  \"stubs\": {\"lua_pcall_stub\": %llu, \"lua_loadstring_stub\": %llu},\n", stub_pcall, stub_load);
        fprintf(jf, "  \"lua_exec_status\": \"%s\",\n  \"test_output\": \"%s\",\n", status, test_out);
        unsigned long long img = 0, iend = 0;
        fprintf(jf, "  \"alive\": %s,\n  \"image_base_pos\": %llu,\n  \"magic\": \"%s\"\n}\n",
                (WaitForSingleObject(hp, 0) != WAIT_OBJECT_0) ? "true" : "false", img, "hv1-lua-exec");
        fclose(jf);
        printf("MEASURE json=%s\n", out_json);
        (void)iend;
    }
    printf("LUA-EXEC=%s\n", status);
    CloseHandle(hp);
    return xs.lua_pcall_rva ? 0 : 3;
}

// ---------------- v1.2: Wave Composer (JSON -> Luau) ----------------
// Roda ANTES de qualquer acesso ao processo: compor um wave nao precisa de alvo, e falhar aqui nao
// pode custar um attach. O binario gerado e' autocontido (Core Runtime inlined).
static int run_compose(const char* json_path, const char* out_path) {
    FILE* f = NULL;
    if (fopen_s(&f, json_path, "rb") != 0 || !f) {
        printf("COMPOSE_FAIL: nao foi possivel abrir %s\n", json_path);
        return 2;
    }
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz <= 0 || sz > 256 * 1024) { fclose(f); printf("COMPOSE_FAIL: json vazio ou grande demais (%ld B)\n", sz); return 2; }
    char* js = (char*)malloc((size_t)sz + 1);
    if (!js) { fclose(f); printf("COMPOSE_FAIL: sem memoria\n"); return 2; }
    size_t rd = fread(js, 1, (size_t)sz, f);
    fclose(f);
    js[rd] = 0;

    char err[256] = {0};
    char* src = NULL;
    size_t slen = 0;
    int nprims = 0;
    int rc = rbx::compose_json(js, rd, NULL, &src, &slen, &nprims, err, sizeof(err));
    free(js);
    if (rc != 0 || !src) {
        printf("COMPOSE_FAIL: rc=%d %s\n", rc, err[0] ? err : "?");
        return 1;
    }

    char dest[600];
    if (out_path) _snprintf_s(dest, sizeof(dest), _TRUNCATE, "%s", out_path);
    else          _snprintf_s(dest, sizeof(dest), _TRUNCATE, "%s.luau", json_path);

    FILE* o = NULL;
    if (fopen_s(&o, dest, "wb") != 0 || !o) {
        free(src);
        printf("COMPOSE_FAIL: nao foi possivel gravar %s\n", dest);
        return 2;
    }
    fwrite(src, 1, slen, o);
    fclose(o);
    free(src);

    printf("COMPOSE_OK: %d primitives -> %zuB Luau blob\n", nprims, slen);
    printf("COMPOSE_OUT: %s\n", dest);
    return 0;
}

// ---------------- v1.4: Wave Editor (CLI) ----------------
// Monta o grafo padrao, valida, renderiza a topologia e exporta DOIS JSONs: o do editor (com posicoes
// para o painel reabrir) e o do composer (o que vira wave executavel).
static int run_editor(const char* out_path) {
    rbx::EdGraph g;
    rbx::editor_default(&g);

    char err[256] = {0};
    int v = rbx::editor_validate(&g, err, sizeof(err));
    char render[2048];
    printf("%s", rbx::editor_render(&g, render, sizeof(render)));
    if (v != 0) { printf("EDITOR_FAIL: %s\n", err[0] ? err : "validacao"); return 1; }

    char* gjs = NULL;   size_t glen = 0;
    char* cjs = NULL;   size_t clen = 0;
    if (rbx::editor_to_json(&g, &gjs, &glen) != 0) { printf("EDITOR_FAIL: serialize\n"); return 1; }
    if (rbx::editor_to_composer_json(&g, &cjs, &clen, err, sizeof(err)) != 0) {
        free(gjs);
        printf("EDITOR_FAIL: composer json (%s)\n", err);
        return 1;
    }

    char gpath[600], cpath[600];
    if (out_path) {
        _snprintf_s(gpath, sizeof(gpath), _TRUNCATE, "%s", out_path);
        _snprintf_s(cpath, sizeof(cpath), _TRUNCATE, "%s.composer.json", out_path);
    } else {
        _snprintf_s(gpath, sizeof(gpath), _TRUNCATE, "C:\\hv\\editor_wave.json");
        _snprintf_s(cpath, sizeof(cpath), _TRUNCATE, "C:\\hv\\editor_wave.composer.json");
    }
    FILE* f = NULL;
    if (fopen_s(&f, gpath, "wb") == 0 && f) { fwrite(gjs, 1, glen, f); fclose(f); }
    if (fopen_s(&f, cpath, "wb") == 0 && f) { fwrite(cjs, 1, clen, f); fclose(f); }
    free(gjs);
    free(cjs);

    printf("EDITOR_OK: %d nodes loaded -> %zuB JSON\n", rbx::editor_node_count(&g), glen);
    printf("EDITOR_GRAPH: %s\n", gpath);
    printf("EDITOR_COMPOSER: %s (%zuB)\n", cpath, clen);
    return 0;
}

// ---------------- v1.6: Auto-Update / Docs ----------------
static int run_check_update(const char* origin, int dry_run) {
    char self[MAX_PATH] = {0};
    GetModuleFileNameA(NULL, self, MAX_PATH);
    rbx::UpdateCheck res;
    char line[512];
    rbx::update_check(self, origin ? origin : "http://127.0.0.1:8799/", dry_run, &res, line, sizeof(line));
    printf("%s\n", line);
    printf("UPDATE_DETAIL: local=%llu B (%s) remoto=%llu B (%s) chunks=%d/%d delta=%llu B staged=%s\n",
           res.local_size, res.local_sha, res.total_size, res.expected_sha,
           res.chunks_changed, res.chunks_changed + res.chunks_same, res.delta_bytes,
           res.written ? res.staged_path : "(nada)");
    if (res.err[0]) printf("UPDATE_ERR: %s\n", res.err);
    return 0;
}

static int run_apply_update(void) {
    char self[MAX_PATH] = {0};
    GetModuleFileNameA(NULL, self, MAX_PATH);
    char line[512];
    int rc = rbx::update_apply(self, line, sizeof(line));
    printf("%s\n", line);
    return rc == 0 ? 0 : 1;
}

static int run_docs(const char* kind) {
    if (kind) {
        char line[512];
        printf("%s\n", rbx::docs_line(kind, line, sizeof(line)));
        return 0;
    }
    for (int i = 0; i < rbx::docs_count(); i++) {
        char line[512];
        printf("%s\n", rbx::docs_line(rbx::docs_kind(i), line, sizeof(line)));
    }
    return 0;
}

// ---------------- v1.5: Native UI (painel de nodes) ----------------
// Abre a janela do editor. `--demo` roda o roteiro (arrasto real + edicao + salvar) para medir sem
// humano; `--seconds N` fecha sozinho. O relatorio vai para o stdout E para o JSON do --out.
// JSON exige backslash dobrado: emitir "C:\hv\x.json" cru deixa o arquivo INVALIDO
// (medido: json.load falha com "Invalid \escape" na linha do save_path).
static char* json_esc(const char* in, char* out, size_t cap) {
    size_t o = 0;
    for (const char* p = in; *p && o + 2 < cap; p++) {
        if (*p == '\\' || *p == '"') out[o++] = '\\';
        out[o++] = *p;
    }
    out[o] = 0;
    return out;
}

static int run_panel(int seconds, int demo, int script, const char* out_path) {
    rbx::EdGraph g;
    rbx::editor_default(&g);
    rbx::PanelReport rep;
    int rc = script ? rbx::panel_run_script(&g, &rep)
                    : rbx::panel_run(&g, seconds > 0 ? seconds * 1000 : 0, demo, 0, &rep);
    char line[512];
    rbx::panel_report_json(&rep, line, sizeof(line));
    printf("%s\n", line);
    printf("PANEL_STEPS: demo_calls=%d\n", rep.demo_calls);
    printf("PANEL_IMGUI: %s (0 = nenhum arquivo imgui* nesta bancada)\n", rep.imgui_present ? "presente" : "ausente");
    printf("PANEL_REPORT: nodes=%d edges=%d frames=%d drag=%d(node=%d src=%d dx=%d dy=%d -> %d,%d) edit=%d(campo=%d %.4g->%.4g) saved=%d\n",
           rep.nodes_drawn, rep.edges_drawn, rep.frames, rep.dragged, rep.drag_node, rep.drag_src,
           rep.drag_dx, rep.drag_dy, rep.drag_to_x, rep.drag_to_y,
           rep.edited, rep.edit_field, rep.edit_from, rep.edit_to, rep.saved);
    printf("PANEL_SAVE: %s\n", rep.saved ? rep.save_path : "(nao salvou)");
    printf("PANEL_RUNBTN: clicked=%d ran=%d result=%s\n", rep.run_clicked, rep.ran,
           rep.run_result[0] ? rep.run_result : "(sem VM neste binario)");
    printf("PANEL_CAPTURE: %s (%s)\n", rep.capture_path, rep.capture_ok ? "ok" : "falhou");
    if (out_path) {
        char esc1[1200] = {0}, esc2[1200] = {0};
        FILE* f = NULL;
        if (fopen_s(&f, out_path, "wb") == 0 && f) {
            fprintf(f, "{\n  \"nodes_drawn\": %d,\n  \"edges_drawn\": %d,\n  \"frames\": %d,\n"
                       "  \"dragged\": %d, \"drag_dx\": %d, \"drag_dy\": %d, \"drag_node\": %d,\n"
                       "  \"edited\": %d, \"edit_field\": %d, \"edit_from\": %.4g, \"edit_to\": %.4g,\n"
                       "  \"saved\": %d, \"save_path\": \"%s\", \"capture\": \"%s\", \"imgui\": %d\n}\n",
                    rep.nodes_drawn, rep.edges_drawn, rep.frames,
                    rep.dragged, rep.drag_dx, rep.drag_dy, rep.drag_node,
                    rep.edited, rep.edit_field, rep.edit_from, rep.edit_to,
                    rep.saved, json_esc(rep.save_path, esc1, sizeof(esc1)),
                    json_esc(rep.capture_path, esc2, sizeof(esc2)), rep.imgui_present);
            fclose(f);
        }
    }
    return rc;
}

// ---------------- v1.4: Wave Cloud (delta sync) ----------------
static int run_cloud_sync(const char* root, const char* origin) {
    rbx::CloudResult res;
    char line[512];
    rbx::cloud_sync(root ? root : "C:\\hv\\waves", origin ? origin : "http://127.0.0.1:8796/", &res, line, sizeof(line));
    printf("%s\n", line);
    if (res.err[0]) printf("CLOUD_ERR: %s\n", res.err);
    return res.failed == 0 ? 0 : 1;
}

// ---------------- v1.4: Wave Analytics (agregacao + dashboard) ----------------
// port=0 -> one-shot (agrega, grava e sai). Default: publica o dashboard na porta 8795, porque o
// criterio do briefing e' "o dashboard deve ser acessivel via URL" no proprio `--analytics`.
static int run_analytics(const char* events, int serve_port) {
    rbx::AnAgg agg;
    char err[256] = {0};
    int rc = rbx::analytics_aggregate(events ? events : "C:\\hv\\analytics\\events", &agg, err, sizeof(err));
    if (rc != 0) {
        printf("ANALYTICS_FAIL: %s\n", err[0] ? err : "sem eventos");
        return 1;
    }
    std::string js = rbx::analytics_json(&agg);
    std::string html = rbx::analytics_html(&agg, serve_port > 0 ? serve_port : 0);

    CreateDirectoryA("C:\\hv\\analytics", NULL);
    FILE* f = NULL;
    if (fopen_s(&f, "C:\\hv\\analytics\\analytics.json", "wb") == 0 && f) { fwrite(js.data(), 1, js.size(), f); fclose(f); }
    if (fopen_s(&f, "C:\\hv\\analytics\\dashboard.html", "wb") == 0 && f) { fwrite(html.data(), 1, html.size(), f); fclose(f); }

    double avg = agg.cpu_samples ? (agg.cpu_sum / agg.cpu_samples) : 0.0;
    printf("ANALYTICS_OK: %d users, %d waves, avg_cpu=%.2fms/frame\n", agg.users, agg.waves, avg);
    printf("ANALYTICS_JSON: C:\\hv\\analytics\\analytics.json\n");
    printf("ANALYTICS_HTML: C:\\hv\\analytics\\dashboard.html\n");

    if (serve_port > 0) {
        rbx::AnServer* srv = NULL;
        if (!rbx::analytics_serve(&srv, serve_port, html, js)) { printf("ANALYTICS_SERVE_FAIL\n"); return 1; }
        printf("ANALYTICS_URL: http://127.0.0.1:%d/\n", rbx::analytics_port(srv));
        fflush(stdout);
        for (;;) Sleep(200);          // serve ate' o processo ser encerrado
    }
    return 0;
}

// ---- v1.12: INJECTOR NATIVO (Remote Thread) -----------------------------------------------------
// Passos do pedido, na ordem: OpenProcess(PROCESS_ALL_ACCESS) -> VirtualAllocEx ->
// WriteProcessMemory(caminho da DLL) -> CreateRemoteThread(LoadLibraryA) -> WaitForSingleObject ->
// Toolhelp32Snapshot para CONFIRMAR que o modulo entrou (o mesmo que `tasklist /m` mostra).
// Fail-closed: alvo que recusa (o protetor do RobloxPlayerBeta) sai com o erro EXATO do sistema —
// nenhuma troca de rota por conta propria.
static int file_read_all(const char* path, char** out, size_t* outlen) {
    HANDLE f = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) return 0;
    DWORD sz = GetFileSize(f, NULL);
    if (sz == INVALID_FILE_SIZE || sz > 4u * 1024u * 1024u) { CloseHandle(f); return 0; }
    char* b = (char*)malloc(sz + 1);
    if (!b) { CloseHandle(f); return 0; }
    DWORD rd = 0;
    BOOL ok = ReadFile(f, b, sz, &rd, NULL);
    CloseHandle(f);
    if (!ok) { free(b); return 0; }
    b[rd] = 0;
    *out = b; *outlen = rd;
    return 1;
}
static void file_write_all(const char* path, const char* data, size_t len) {
    HANDLE f = CreateFileA(path, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) return;
    DWORD wr = 0;
    WriteFile(f, data, (DWORD)len, &wr, NULL);
    CloseHandle(f);
}

static int module_base_of(unsigned long pid, const char* want, unsigned long long* base_out) {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, (DWORD)pid);
    if (snap == INVALID_HANDLE_VALUE) return 0;
    MODULEENTRY32 me;
    memset(&me, 0, sizeof(me));
    me.dwSize = sizeof(me);
    int found = 0;
    if (Module32First(snap, &me)) {
        do { if (_stricmp(me.szModule, want) == 0) { found = 1; break; } } while (Module32Next(snap, &me));
    }
    if (found && base_out) *base_out = (unsigned long long)(uintptr_t)me.modBaseAddr;
    CloseHandle(snap);
    return found;
}

// Drop box: deixa <dir>/drop.luau + drop.ready; a VM DENTRO do alvo executa no proximo frame e escreve
// <dir>/drop.out. E' o caminho de rodar script "de dentro" (o que o pedido chama de DevConsole).
static int native_drop(const char* dir, const char* script, int wait_ms) {
    char* code = NULL;
    size_t len = 0;
    if (!file_read_all(script, &code, &len)) { printf("NATIVE_RUN_FAIL: nao li %s\n", script); return 2; }
    CreateDirectoryA(dir, NULL);
    char p[MAX_PATH], ready[MAX_PATH], out[MAX_PATH];
    _snprintf_s(p, sizeof(p), _TRUNCATE, "%s/drop.luau", dir);
    _snprintf_s(ready, sizeof(ready), _TRUNCATE, "%s/drop.ready", dir);
    _snprintf_s(out, sizeof(out), _TRUNCATE, "%s/drop.out", dir);
    DeleteFileA(out);
    file_write_all(p, code, len);
    free(code);
    file_write_all(ready, "1", 1);
    for (int i = 0; i < (wait_ms / 50) + 1; i++) {
        if (GetFileAttributesA(out) != INVALID_FILE_ATTRIBUTES) {
            char* o = NULL;
            size_t ol = 0;
            if (file_read_all(out, &o, &ol)) {
                printf("NATIVE_RUN_OK: %s (%u B)\n", out, (unsigned)ol);
                fwrite(o, 1, ol, stdout);
                fflush(stdout);
                free(o);
                return 0;
            }
        }
        Sleep(50);
    }
    printf("NATIVE_RUN_TIMEOUT: %s nao apareceu em %d ms\n", out, wait_ms);
    return 3;
}

static int run_inject(unsigned long pid, const char* dll, const char* dir, const char* run_script) {
    unsigned long long pre = 0;
    int pre_loaded = module_base_of(pid, "hv1_native.dll", &pre);

    HANDLE h = OpenProcess(PROCESS_ALL_ACCESS, FALSE, (DWORD)pid);
    if (!h) {
        printf("INJECT_FAIL: OpenProcess(PROCESS_ALL_ACCESS) pid=%lu err=%lu\n", pid, GetLastError());
        return 1;
    }
    void* ll = (void*)GetProcAddress(GetModuleHandleA("kernel32.dll"), "LoadLibraryA");
    if (!ll) { printf("INJECT_FAIL: LoadLibraryA nao resolvido\n"); CloseHandle(h); return 2; }
    size_t need = strlen(dll) + 1;
    void* remote = VirtualAllocEx(h, NULL, need, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!remote) { printf("INJECT_FAIL: VirtualAllocEx err=%lu\n", GetLastError()); CloseHandle(h); return 3; }
    SIZE_T wr = 0;
    if (!WriteProcessMemory(h, remote, dll, need, &wr) || wr != need) {
        printf("INJECT_FAIL: WriteProcessMemory err=%lu (%llu/%llu B)\n", GetLastError(),
               (unsigned long long)wr, (unsigned long long)need);
        CloseHandle(h);
        return 4;
    }
    HANDLE th = CreateRemoteThread(h, NULL, 0, (LPTHREAD_START_ROUTINE)ll, remote, 0, NULL);
    if (!th) {
        printf("INJECT_FAIL: CreateRemoteThread err=%lu (alloc=0x%llX)\n", GetLastError(),
               (unsigned long long)(uintptr_t)remote);
        CloseHandle(h);
        return 5;
    }
    DWORD w = WaitForSingleObject(th, 15000);
    DWORD exitcode = 0;
    GetExitCodeThread(th, &exitcode);
    DWORD tid = GetThreadId(th);
    CloseHandle(th);
    VirtualFreeEx(h, remote, 0, MEM_RELEASE);
    CloseHandle(h);

    unsigned long long base = 0;
    int loaded = module_base_of(pid, "hv1_native.dll", &base);
    if (loaded) {
        printf("INJECT_OK: module=hv1_native.dll, remote_base=0x%llX, thread_id=%lu, loaded=true "
               "(wait=%lu thread_exit=0x%08lX alloc=0x%llX pre_loaded=%d)\n",
               base, (unsigned long)tid, w, (unsigned long)exitcode, (unsigned long long)(uintptr_t)remote, pre_loaded);
    } else {
        printf("INJECT_FAIL: modulo NAO carregado no alvo (thread wait=%lu exit=0x%08lX) — protetor "
               "interceptou a criacao/execucao da thread remota\n", w, (unsigned long)exitcode);
    }
    if (run_script) return native_drop(dir, run_script, 20000);
    return loaded ? 0 : 6;
}

int main(int argc, char** argv) {
    // v1.6: o binario do usuario aplica o update pendente ANTES de qualquer coisa — a troca nao pode
    // acontecer com a imagem mapeada, entao ela acontece no primeiro start depois do download.
    {
        char self[MAX_PATH] = {0};
        GetModuleFileNameA(NULL, self, MAX_PATH);
        char staged[600] = {0};
        if (rbx::update_pending(self, staged, sizeof(staged))) {
            char line[512];
            if (rbx::update_apply(self, line, sizeof(line)) == 0) {
                printf("%s\n", line);
                printf("UPDATE_APPLIED: esta execucao continua o binario antigo; a proxima usa o novo\n");
            }
            rbx::update_cleanup_old(self, line, sizeof(line));
            fflush(stdout);
        } else {
            char line[512];
            rbx::update_cleanup_old(self, line, sizeof(line));
        }
    }
    // v1.2: --compose e' resolvido ANTES do pid — compor um wave nao toca no alvo, e exigir um pid
    // vivo so' para gerar texto seria acoplar duas coisas independentes (medido: `hv_dr 0 --compose`
    // morria em "alvo nao encontrado" antes de chegar no compose).
    // modos que NAO tocam no alvo: resolvidos aqui, antes de qualquer resolucao de PID
    {
        const char* out = NULL;
        const char* root = NULL;
        const char* origin = NULL;
        const char* events = NULL;
        int serve = 0;
        const char* compose = NULL;
        int seconds = 0, demo = 0, script = 0;
        int check_update = 0, apply_update = 0, show_version = 0, dry_run = 0, once = 0;
        const char* docs_kind_arg = NULL;
        const char* up_origin = NULL;
        unsigned long inject_pid = 0;
        const char* inject_dll = "C:/hv/hv1_native.dll";
        const char* inject_dir = "C:/hv/native";
        const char* inject_run = NULL;
        for (int k = 1; k < argc; k++) {
            if (!strcmp(argv[k], "--seconds") && k + 1 < argc) seconds = atoi(argv[k + 1]);
            else if (!strcmp(argv[k], "--demo")) demo = 1;
            else if (!strcmp(argv[k], "--script")) script = 1;
            else if (!strcmp(argv[k], "--check-update")) check_update = 1;
            else if (!strcmp(argv[k], "--dry-run")) dry_run = 1;
            else if (!strcmp(argv[k], "--once")) once = 1;
            else if (!strcmp(argv[k], "--apply-update")) apply_update = 1;
            else if (!strcmp(argv[k], "--version")) show_version = 1;
            else if (!strcmp(argv[k], "--docs")) { docs_kind_arg = (k + 1 < argc && argv[k+1][0] != '-') ? argv[k+1] : (const char*)""; }
            else if (!strcmp(argv[k], "--update-origin") && k + 1 < argc) up_origin = argv[k + 1];
            if (!strcmp(argv[k], "--out") && k + 1 < argc) out = argv[k + 1];
            else if (!strcmp(argv[k], "--waves") && k + 1 < argc) root = argv[k + 1];
            else if (!strcmp(argv[k], "--origin") && k + 1 < argc) origin = argv[k + 1];
            else if (!strcmp(argv[k], "--events") && k + 1 < argc) events = argv[k + 1];
            else if (!strcmp(argv[k], "--serve") && k + 1 < argc) serve = atoi(argv[k + 1]);
            else if (!strcmp(argv[k], "--compose") && k + 1 < argc) compose = argv[k + 1];
            else if (!strcmp(argv[k], "--inject") && k + 1 < argc) inject_pid = strtoul(argv[k + 1], NULL, 10);
            else if (!strcmp(argv[k], "--inject-dll") && k + 1 < argc) inject_dll = argv[k + 1];
            else if (!strcmp(argv[k], "--inject-dir") && k + 1 < argc) inject_dir = argv[k + 1];
            else if (!strcmp(argv[k], "--run") && k + 1 < argc) inject_run = argv[k + 1];
        }
        for (int k = 1; k < argc; k++) {
            if (inject_pid) return run_inject(inject_pid, inject_dll, inject_dir, inject_run);
            if (!strcmp(argv[k], "--compose") && compose) return run_compose(compose, out);
            if (!strcmp(argv[k], "--editor"))    return run_editor(out);
            if (!strcmp(argv[k], "--panel"))     return run_panel(seconds, demo, script, out);
            if (!strcmp(argv[k], "--check-update")) return run_check_update(up_origin, dry_run);
            if (!strcmp(argv[k], "--apply-update")) return run_apply_update();
            if (!strcmp(argv[k], "--docs"))         return run_docs(docs_kind_arg && docs_kind_arg[0] ? docs_kind_arg : NULL);
            if (!strcmp(argv[k], "--version"))      { printf("hv_dr %s\n", RBX_EXECUTOR_VERSION); return 0; }
            if (!strcmp(argv[k], "--cloud-sync")) return run_cloud_sync(root, origin);
            if (!strcmp(argv[k], "--analytics")) return run_analytics(events, once ? 0 : (serve > 0 ? serve : 8795));
        }
    }
    if (argc < 3) {
        printf("uso: hv_dr.exe <pid|nome.exe> --dll C:/hv/dr_interceptor.dll --targets 0xVA[,0xVA...]\n"
               "                 [--shm Global\\hv1_dr] [--seconds 10] [--out dr_result.json] [--pump]\n"
               "       hv_dr.exe <pid|nome.exe> --dll ... --victim-hot 0xRVA\n");
        return 2;
    }
    setvbuf(stdout, NULL, _IONBF, 0);
    DWORD pid = (argv[1][0] >= '0' && argv[1][0] <= '9') ? (DWORD)strtoul(argv[1], NULL, 10) : find_pid(argv[1]);
    if (!pid) { printf("FAIL alvo nao encontrado\n"); return 1; }

    const char* dllpath = "C:\\hv\\dr_interceptor.dll";
    const char* shm_name = DRD_SHM;
    const char* out_json = "C:\\hv\\dr_result.json";
    const char* modname = "RobloxPlayerBeta.exe";
    unsigned long long targets[4]; int ntgt = 0;
    unsigned long long victim_hot = 0;
    int seconds = 10, pump = 1, try_crt = 0, raw_veh = 0, lua_scrape = 0;
    unsigned long long game_obj = 0, call_va = 0, arg1 = 0, arg2 = 0, vt_va = 0, state_va = 0;
    int auto_state = 0, lua_exec = 0, exec_armed = 0, stub_check = 0, derive_abi = 0;
    unsigned long long only_list[8]; int n_only = 0;

    for (int i = 2; i < argc; i++) {
        if (!strcmp(argv[i], "--dll") && i + 1 < argc) dllpath = argv[++i];
        if (!strcmp(argv[i], "--shm") && i + 1 < argc) shm_name = argv[++i];
        if (!strcmp(argv[i], "--out") && i + 1 < argc) out_json = argv[++i];
        if (!strcmp(argv[i], "--module") && i + 1 < argc) modname = argv[++i];
        if (!strcmp(argv[i], "--seconds") && i + 1 < argc) seconds = atoi(argv[++i]);
        if (!strcmp(argv[i], "--pump")) pump = 1;
        if (!strcmp(argv[i], "--try-crt")) try_crt = 1;   // fallback: CreateRemoteThread(LoadLibraryW)
        if (!strcmp(argv[i], "--raw-veh")) raw_veh = 1;   // VEH em codigo dinamico (sem imagem)
        if (!strcmp(argv[i], "--lua-scrape")) lua_scrape = 1;   // hook + varredura de pilha, SEM DR
        if (!strcmp(argv[i], "--lua-exec")) lua_exec = 1;       // XREF + TObject + execucao do snippet
        if (!strcmp(argv[i], "--exec-armed")) exec_armed = 1;   // autoriza a chamada real a lua_pcall
        if (!strcmp(argv[i], "--stub-check")) stub_check = 1;
        if (!strcmp(argv[i], "--derive-abi")) derive_abi = 1;   // deriva ABI por fault isolation   // valida o transporte de 4 args sem tocar na VM
        if (!strcmp(argv[i], "--production")) { lua_exec = 1; exec_armed = 1; derive_abi = 1; }   // fluxo de produção numa passada
        if (!strcmp(argv[i], "--dm-timeout") && i + 1 < argc) g_dm_timeout = strtoull(argv[++i], NULL, 0);
        if (!strcmp(argv[i], "--dm-poll") && i + 1 < argc) g_dm_poll = strtoull(argv[++i], NULL, 0);
        if (!strcmp(argv[i], "--dm-budget") && i + 1 < argc) g_dm_budget = strtoull(argv[++i], NULL, 0);
        if (!strcmp(argv[i], "--local-place") && i + 1 < argc) g_local_place = argv[++i];
        if (!strcmp(argv[i], "--run") && i + 1 < argc) g_run_file = argv[++i];
        if (!strcmp(argv[i], "--compose") && i + 1 < argc) g_compose_file = argv[++i];
        if (!strcmp(argv[i], "--editor")) g_editor = 1;
        if (!strcmp(argv[i], "--panel")) g_panel = 1;
        if (!strcmp(argv[i], "--demo")) g_demo = 1;
        if (!strcmp(argv[i], "--seconds") && i + 1 < argc) g_seconds = atoi(argv[++i]);
        if (!strcmp(argv[i], "--cloud-sync")) g_cloud = 1;
        if (!strcmp(argv[i], "--analytics")) g_analytics = 1;
        if (!strcmp(argv[i], "--waves") && i + 1 < argc) g_waves_dir = argv[++i];
        if (!strcmp(argv[i], "--events") && i + 1 < argc) g_events_dir = argv[++i];
        if (!strcmp(argv[i], "--origin") && i + 1 < argc) g_origin = argv[++i];
        if (!strcmp(argv[i], "--serve") && i + 1 < argc) g_serve = atoi(argv[++i]);
        if (!strcmp(argv[i], "--load-rva") && i + 1 < argc) g_load_rva = strtoull(argv[++i], NULL, 0);
        if (!strcmp(argv[i], "--f-call-rva") && i + 1 < argc) g_fcall_rva = strtoull(argv[++i], NULL, 0);
        if (!strcmp(argv[i], "--user-id") && i + 1 < argc) g_expect_user_id = strtoull(argv[++i], NULL, 0);
        // o selo da identidade e' o MESMO em qualquer das duas flags (--uid e' o alias curto)
        if (!g_uid) g_uid = g_expect_user_id;
                if (!strcmp(argv[i], "--vm-status") && i + 1 < argc) g_vm_status = argv[++i];
                if (!strcmp(argv[i], "--debounce-ms") && i + 1 < argc) g_debounce_ms = strtoull(argv[++i], NULL, 0);
        if (!strcmp(argv[i], "--place-id") && i + 1 < argc) { g_place_id = strtoull(argv[++i], NULL, 0); g_place_id_set = 1; }
        if (!strcmp(argv[i], "--dm-va") && i + 1 < argc) g_dm_va = strtoull(argv[++i], NULL, 0);
        if (!strcmp(argv[i], "--dm-place-off") && i + 1 < argc) { g_dm_place_off = (unsigned)strtoul(argv[++i], NULL, 0); g_dm_place_off_set = 1; }
        if (!strcmp(argv[i], "--dm-children-off") && i + 1 < argc) { g_dm_children_off = (unsigned)strtoul(argv[++i], NULL, 0); g_dm_children_off_set = 1; }
        if (!strcmp(argv[i], "--uid") && i + 1 < argc) g_uid = strtoull(argv[++i], NULL, 0);
        if (!strcmp(argv[i], "--signatures") && i + 1 < argc) g_sig_path = argv[++i];
        if (!strcmp(argv[i], "--update-signatures")) g_upd_sig = 1;
        if (!strcmp(argv[i], "--uid-strict")) g_uid_strict = 1;
        if (!strcmp(argv[i], "--sig-strict-build")) g_sig_strict_build = 1;
        if (!strcmp(argv[i], "--no-auto-calibrate")) g_no_auto_cal = 1;
        if (!strcmp(argv[i], "--stress-test") && i + 1 < argc) g_stress_prev_pid = strtoull(argv[++i], NULL, 0);
        if (!strcmp(argv[i], "--players-va") && i + 1 < argc) g_players_va = strtoull(argv[++i], NULL, 0);
                if (!strcmp(argv[i], "--debounce-interval") && i + 1 < argc) g_debounce_interval = strtoull(argv[++i], NULL, 0);
                if (!strcmp(argv[i], "--no-player-dep")) g_no_player_dep = 1;
        if (!strcmp(argv[i], "--cand-rva") && i + 1 < argc) {
            char* t = argv[++i];
            while (*t && n_only < 8) { only_list[n_only++] = strtoull(t, &t, 0); if (*t == ',') t++; else break; }
        }
        if (!strcmp(argv[i], "--game-obj") && i + 1 < argc) game_obj = strtoull(argv[++i], NULL, 0);
        if (!strcmp(argv[i], "--vtable") && i + 1 < argc) vt_va = strtoull(argv[++i], NULL, 0);
        if (!strcmp(argv[i], "--state") && i + 1 < argc) {
            const char* v = argv[++i];
            state_va = _stricmp(v, "auto") == 0 ? 0 : strtoull(v, NULL, 0);
            if (_stricmp(v, "auto") == 0) auto_state = 1;
        }
        if (!strcmp(argv[i], "--call2") && i + 1 < argc) call_va = strtoull(argv[++i], NULL, 0);
        if (!strcmp(argv[i], "--arg1") && i + 1 < argc) arg1 = strtoull(argv[++i], NULL, 0);
        if (!strcmp(argv[i], "--arg2") && i + 1 < argc) arg2 = strtoull(argv[++i], NULL, 0);
        if (!strcmp(argv[i], "--victim-hot") && i + 1 < argc) victim_hot = strtoull(argv[++i], NULL, 0);
        if (!strcmp(argv[i], "--targets") && i + 1 < argc) {
            char* s = argv[++i];
            while (*s && ntgt < 4) { targets[ntgt++] = strtoull(s, &s, 0); if (*s == ',') s++; else break; }
        }
    }

    if (auto_state && !state_va) { state_va = resolve_state_auto(pid); printf("MEASURE state_auto=0x%llX\n", state_va); }

    // v1.2: --compose escreve o wave e volta. Nao toca no alvo (id e' opcional neste modo).
    if (g_compose_file) return run_compose(g_compose_file, out_json);
    if (g_editor)    return run_editor(out_json);
    if (g_cloud)     return run_cloud_sync(g_waves_dir, g_origin);
    if (g_analytics) return run_analytics(g_events_dir, g_serve);

    // --run: recusa o cliente protegido ANTES de qualquer acesso (ver run_wave)
    if (g_run_file) return run_wave(pid, g_run_file, modname, state_va, g_load_rva, g_fcall_rva, out_json);

    if (vt_va) {
        VwReport vw; memset(&vw, 0, sizeof(vw));
        int okv = vtable_walk(pid, modname, vt_va, &vw);
        printf("MEASURE vtable: tvalue=0x%llX tag=%llu candidatos=%d achou_ponteiro_imagem=%d\n",
               vt_va, vw.tt, vw.candidates, vw.vt_found);
        printf("MEASURE vtable=%s 0x%llX entradas=%d na_imagem=%d\n",
               okv ? "OK" : "NAO_ENCONTRADA", vw.vtable, vw.vt_count, vw.vt_in_module);
        if (okv) for (int i = 0; i < vw.vt_count; i++)
            if (vw.vt_entries[i] >= 0x10000) printf("MEASURE vt[%d] 0x%llX\n", i, vw.vt_entries[i]);
        FILE* jf = fopen(out_json, "wb");
        if (jf) {
            SYSTEMTIME st; GetLocalTime(&st);
            fprintf(jf, "{\n  \"pid\": %lu,\n  \"timestamp\": \"%04d-%02d-%02dT%02d:%02d:%02d.%03d-03:00\",\n",
                    pid, st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
            fprintf(jf, "  \"mode\": \"vtable\",\n  \"tvalue\": %llu,\n  \"tag\": %llu,\n  \"candidates\": %d,\n",
                    vt_va, vw.tt, vw.candidates);
            fprintf(jf, "  \"vtable_addr\": %llu,\n  \"vt_entries\": %d,\n  \"vt_in_module\": %d,\n",
                    vw.vtable, vw.vt_count, vw.vt_in_module);
            fprintf(jf, "  \"mapped_methods\": [],\n  \"lua_exec_status\": \"BLOCKED: sem lua_pcall resolvido\",\n");
            fprintf(jf, "  \"test_output\": \"\"\n}\n");
            fclose(jf);
            printf("MEASURE json=%s\n", out_json);
        }
        return okv ? 0 : 3;
    }

    if (call_va) return run_call2(pid, call_va, arg1, arg2, out_json, seconds, modname);
    if (lua_exec) return run_lua_exec(pid, out_json, modname, state_va, game_obj, exec_armed, stub_check, only_list, n_only, derive_abi);
    if (lua_scrape) return run_lua_scrape(pid, out_json, seconds, modname, game_obj);

    HANDLE hp = OpenProcess(PROCESS_ALL_ACCESS, FALSE, pid);
    printf("MEASURE openprocess err=%lu pid=%lu\n", hp ? 0 : GetLastError(), pid);
    if (!hp) { printf("DR=FAIL (OpenProcess)\n"); return 1; }

    unsigned long long base = 0, end = 0;
    if (!module_range(pid, modname, &base, &end)) { printf("FAIL modulo %s nao enumerado\n", modname); return 1; }
    if (victim_hot) { targets[0] = base + victim_hot; ntgt = 1; }
    if (!ntgt) { printf("FAIL nenhum alvo (--targets ou --victim-hot)\n"); return 1; }
    printf("MEASURE module=%s base=0x%llX alvos=%d\n", modname, base, ntgt);
    for (int i = 0; i < ntgt; i++) printf("MEASURE alvo[%d]=0x%llX\n", i, targets[i]);

    // ---- 1. secao
    HANDLE hmap = NULL;
    DrShmOut* shm = DrdCreateShm(shm_name, &hmap);
    if (!shm) { printf("FAIL CreateFileMapping err=%lu\n", GetLastError()); return 1; }
    printf("MEASURE shm criar ok magic=0x%llX\n", shm->magic);

    // A secao precisa ser MAPEADA POR NOS dentro do alvo: o cliente roda em IL menor que este
    // processo, e OpenFileMapping de um objeto criado por processo elevado falha por politica de
    // integridade (medido: a DLL carregava, stage ficava 0, err=0). NtMapViewOfSection nao depende
    // da DACL do objeto — o handle e' nosso.
    HMODULE ntdll = GetModuleHandleA("ntdll.dll");
    typedef LONG (WINAPI* pNtMap)(HANDLE, HANDLE, void**, ULONG_PTR, SIZE_T, PLARGE_INTEGER, SIZE_T*, ULONG, ULONG, ULONG);
    pNtMap pMapSec = (pNtMap)GetProcAddress(ntdll, "NtMapViewOfSection");
    void* rview = NULL; SIZE_T vsize = 0;
    LONG mst = pMapSec ? pMapSec(hmap, hp, &rview, 0, 0, NULL, &vsize, 2, 0, PAGE_READWRITE) : -1;
    printf("MEASURE shm no alvo status=0x%lX view=%p size=%llu\n", (unsigned long)mst, rview, (unsigned long long)vsize);
    if (mst < 0 || !rview) { printf("FAIL shm no alvo\n"); return 1; }
    unsigned long long shm_remote_va = (unsigned long long)(ULONG_PTR)rview;

    // ---- 2. injecao da DLL pelo vetor do B1 (hook em user32!PeekMessageW)
    size_t plen = strlen(dllpath) + 1;
    unsigned char* ppath = (unsigned char*)VirtualAllocEx(hp, NULL, 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    SIZE_T bw = 0;
    if (!ppath || !WriteProcessMemory(hp, ppath, dllpath, plen, &bw)) {
        printf("FAIL wpm path err=%lu\n", GetLastError()); return 1;
    }
    HMODULE hk32l = GetModuleHandleA("kernel32.dll");
    unsigned long long k32_rva = (unsigned long long)((ULONG_PTR)GetProcAddress(hk32l, "LoadLibraryA") - (ULONG_PTR)hk32l);
    unsigned long long k32_t = 0, k32_e = 0;
    if (!module_range(pid, "kernel32.dll", &k32_t, &k32_e)) { printf("FAIL kernel32 no alvo\n"); return 1; }
    unsigned long long loadlib_va = k32_t + k32_rva;
    unsigned long long getproc_va = k32_t + (unsigned long long)((ULONG_PTR)GetProcAddress(hk32l, "GetProcAddress") - (ULONG_PTR)hk32l);
    unsigned long long getlasterr_va = k32_t + (unsigned long long)((ULONG_PTR)GetProcAddress(hk32l, "GetLastError") - (ULONG_PTR)hk32l);
    printf("MEASURE LoadLibraryA no alvo=0x%llX GetProcAddress=0x%llX (rva 0x%llX)\n", loadlib_va, getproc_va, k32_rva);

    // ---- 1b. FALLBACK pedido pela diretiva: CreateRemoteThread(LoadLibraryW).
    // Não se presume que funcione: registra-se o erro do CreateRemoteThread, o exit code da thread
    // (HMODULE truncado em x64) e se o módulo aparece na lista do alvo.
    unsigned long long crt_hmodule = 0, crt_exit = 0; DWORD crt_thread_err = 0;
    if (try_crt) {
        size_t wlen = strlen(dllpath) + 1;
        wchar_t* wbuf = (wchar_t*)malloc(wlen * sizeof(wchar_t));
        for (size_t i = 0; i < wlen; i++) wbuf[i] = (wchar_t)(unsigned char)dllpath[i];
        unsigned char* pwide = (unsigned char*)VirtualAllocEx(hp, NULL, 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        SIZE_T wb = 0;
        if (pwide && WriteProcessMemory(hp, pwide, wbuf, wlen * sizeof(wchar_t), &wb)) {
            unsigned long long loadw_va = k32_t + (unsigned long long)((ULONG_PTR)GetProcAddress(hk32l, "LoadLibraryW") - (ULONG_PTR)hk32l);
            HANDLE th = CreateRemoteThread(hp, NULL, 0, (LPTHREAD_START_ROUTINE)(ULONG_PTR)loadw_va, pwide, 0, NULL);
            crt_thread_err = th ? 0 : GetLastError();
            if (th) {
                WaitForSingleObject(th, 5000);
                DWORD ec = 0; if (GetExitCodeThread(th, &ec)) crt_exit = ec;
                CloseHandle(th);
                unsigned long long lo = 0, hi = 0;
                if (module_range(pid, "dr_i2.dll", &lo, &hi)) crt_hmodule = lo;
            }
        }
        printf("MEASURE crt: create_err=%lu exit=0x%llX modulo_no_alvo=%s\n",
               crt_thread_err, crt_exit, crt_hmodule ? "sim" : "nao");
        free(wbuf);
    }

    // ---- 1c. caminho SEM imagem: VEH emitido como codigo dinamico (--raw-veh)
    unsigned long long regveh_va = 0, handler_va = 0;
    if (raw_veh) {
        unsigned long long ntd_t = 0, ntd_e = 0;
        if (!module_range(pid, "ntdll.dll", &ntd_t, &ntd_e)) { printf("FAIL ntdll no alvo\n"); return 1; }
        HMODULE ntdl = GetModuleHandleA("ntdll.dll");
        regveh_va = ntd_t + (unsigned long long)((ULONG_PTR)GetProcAddress(ntdl, "RtlAddVectoredExceptionHandler") - (ULONG_PTR)ntdl);
        printf("MEASURE raw-veh: RtlAddVectoredExceptionHandler=0x%llX\n", regveh_va);
    }

    // string "DrHandlerInitAt" numa pagina do alvo (o detour a passa a GetProcAddress)
    unsigned char* pname = (unsigned char*)VirtualAllocEx(hp, NULL, 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    const char* expname = "DrHandlerInitAt";
    if (!pname || !WriteProcessMemory(hp, pname, expname, strlen(expname) + 1, &bw)) {
        printf("FAIL wpm expname err=%lu\n", GetLastError()); return 1;
    }

    HMODULE hloc = LoadLibraryA("user32.dll");
    FARPROC pe = GetProcAddress(hloc, "PeekMessageW");
    unsigned long long u_rva = (unsigned long long)((ULONG_PTR)pe - (ULONG_PTR)hloc);
    unsigned long long ulo = 0, uhi = 0;
    if (!module_range(pid, "user32.dll", &ulo, &uhi)) { printf("FAIL user32 no alvo\n"); return 1; }
    unsigned long long hook_va = ulo + u_rva;

    unsigned char pro[32] = {0}; SIZE_T rd = 0;
    if (!ReadProcessMemory(hp, (void*)(ULONG_PTR)hook_va, pro, 32, &rd)) { printf("FAIL rpm prologo err=%lu\n", GetLastError()); return 1; }
    int stolen = 0;
    for (int i = 0; i < 12 && stolen < 14; i++) {
        hde64s hs; memset(&hs, 0, sizeof(hs));
        unsigned int len = hde64_disasm(pro + stolen, &hs);
        if (!len || (hs.flags & F_ERROR)) { printf("FAIL hde64\n"); return 1; }
        if ((hs.flags & F_DISP32) && (hs.modrm & 0xC7) == 0x05) { printf("FAIL prologo RIP-relativo\n"); return 1; }
        stolen += (int)len;
    }
    unsigned char* code = (unsigned char*)VirtualAllocEx(hp, NULL, 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!code) { printf("FAIL valloc code err=%lu\n", GetLastError()); return 1; }
    unsigned long long code_va = (unsigned long long)(ULONG_PTR)code;
    unsigned long long tramp_va = code_va, detour_va = code_va + 0x100;
    // A flag "ja' carregou" precisa existir NO ALVO. Usar o endereco da NOSSA vista da secao foi o
    // defeito da 1a montagem: o alvo escrevia em VA nao mapeado e morria com AV no 1o PeekMessageW.
    unsigned char* flagpage = (unsigned char*)VirtualAllocEx(hp, NULL, 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!flagpage) { printf("FAIL valloc flag err=%lu\n", GetLastError()); return 1; }
    unsigned long long flag_va = (unsigned long long)(ULONG_PTR)flagpage;
    printf("MEASURE flag_no_alvo=0x%llX\n", flag_va);

    if (raw_veh) {
        handler_va = code_va + 0x200;                 // pagina de codigo do alvo, longe do detour
        Emit hv;
        int hlen = emit_veh(&hv, shm_remote_va);
        if (!WriteProcessMemory(hp, (void*)(ULONG_PTR)handler_va, hv.b, hlen, &bw)) {
            printf("FAIL wpm veh err=%lu\n", GetLastError()); return 1;
        }
        printf("MEASURE raw-veh: handler=0x%llX bytes=%d\n", handler_va, hlen);
    }

    Emit t; memcpy(t.b, pro, stolen); t.n = stolen;
    t.u8(0xFF); t.u8(0x25); t.u32(0); t.u64(hook_va + stolen);
    if (!WriteProcessMemory(hp, (void*)(ULONG_PTR)tramp_va, t.b, t.n, &bw)) { printf("FAIL wpm tramp\n"); return 1; }

    Emit d;
    d.u8(0x9C);                                    // pushfq
    d.u8(0x50); d.u8(0x51); d.u8(0x52);            // push rax rcx rdx
    d.u8(0x41); d.u8(0x50); d.u8(0x41); d.u8(0x51); // push r8 r9
    d.rax(flag_va);
    d.u8(0x48); d.u8(0x83); d.u8(0x38); d.u8(0x00);   // cmp qword [rax],0
    d.u8(0x0F); d.u8(0x85); { int at = d.n; d.u32(0); // jne skip
        d.u8(0x48); d.u8(0xC7); d.u8(0x00); d.u32(1); // mov qword [rax],1
        if (raw_veh) {
            // RtlAddVectoredExceptionHandler(1, handler) — registra o VEH SEM carregar imagem
            d.u8(0x48); d.u8(0xC7); d.u8(0xC1); d.u32(1);     // mov rcx,1  (First=1)
            d.rdx(handler_va);                                 // mov rdx,handler
            d.rax(regveh_va);
            d.u8(0x48); d.u8(0x83); d.u8(0xEC); d.u8(0x28);
            d.u8(0xFF); d.u8(0xD0);                           // call rax
            d.u8(0x48); d.u8(0x83); d.u8(0xC4); d.u8(0x28);
            d.u8(0x48); d.u8(0xBA); d.u64(flag_va);
            d.u8(0x48); d.u8(0x89); d.u8(0x42); d.u8(0x08);   // [flag+8] = token do VEH
        } else {
        // (1) LoadLibraryA(path)
        d.rcx((unsigned long long)(ULONG_PTR)ppath);
        d.rax(loadlib_va);
        d.u8(0x48); d.u8(0x83); d.u8(0xEC); d.u8(0x28);
        d.u8(0xFF); d.u8(0xD0);                       // call rax
        d.u8(0x48); d.u8(0x83); d.u8(0xC4); d.u8(0x28);
        d.u8(0x48); d.u8(0xBA); d.u64(flag_va);       // mov rdx,flag
        d.u8(0x48); d.u8(0x89); d.u8(0x42); d.u8(0x08); // mov [rdx+8],rax (HMODULE)
        // GetLastError() IMEDIATAMENTE apos o LoadLibraryA: e' o numero que diz POR QUE falhou
        // (126=not found, 5=denied, 193=bad format, 1114=init failed). Sem ele, "hmodule=0" e' cego.
        d.u8(0x48); d.u8(0x83); d.u8(0xEC); d.u8(0x28);
        d.rax(getlasterr_va);
        d.u8(0xFF); d.u8(0xD0);
        d.u8(0x48); d.u8(0x83); d.u8(0xC4); d.u8(0x28);
        d.u8(0x48); d.u8(0xBA); d.u64(flag_va);       // mov rdx,flag
        d.u8(0x48); d.u8(0x89); d.u8(0x42); d.u8(0x18); // mov [rdx+0x18],rax (GetLastError)
        d.u8(0x48); d.u8(0x8B); d.u8(0x42); d.u8(0x08); // mov rax,[rdx+8] (recupera HMODULE)
        // (2) GetProcAddress(h, "DrHandlerInitAt")
        d.u8(0x48); d.u8(0x89); d.u8(0xC1);           // mov rcx,rax
        d.u8(0x48); d.u8(0xBA); d.u64((unsigned long long)(ULONG_PTR)pname);
        d.rax(getproc_va);
        d.u8(0x48); d.u8(0x83); d.u8(0xEC); d.u8(0x28);
        d.u8(0xFF); d.u8(0xD0);                       // call rax
        d.u8(0x48); d.u8(0x83); d.u8(0xC4); d.u8(0x28);
        d.u8(0x48); d.u8(0x85); d.u8(0xC0);           // test rax,rax
        d.u8(0x0F); d.u8(0x84); { int at2 = d.n; d.u32(0);  // jz skip
            // (3) DrHandlerInitAt(shm_no_alvo)
            d.rcx(shm_remote_va);
            d.u8(0x48); d.u8(0x83); d.u8(0xEC); d.u8(0x28);
            d.u8(0xFF); d.u8(0xD0);                   // call rax
            d.u8(0x48); d.u8(0x83); d.u8(0xC4); d.u8(0x28);
            int rel2 = d.n - (at2 + 4); memcpy(d.b + at2, &rel2, 4);
        }
        int rel = d.n - (at + 4); memcpy(d.b + at, &rel, 4);
        }   // fim do ramo LoadLibrary (else do raw_veh)
    }
    d.u8(0x41); d.u8(0x59); d.u8(0x41); d.u8(0x58);   // pop r9 r8
    d.u8(0x5A); d.u8(0x59); d.u8(0x58);               // pop rdx rcx rax
    d.u8(0x9D);                                        // popfq
    d.rax(tramp_va); d.u8(0xFF); d.u8(0xE0);          // jmp tramp
    if (!WriteProcessMemory(hp, (void*)(ULONG_PTR)detour_va, d.b, d.n, &bw)) { printf("FAIL wpm detour\n"); return 1; }

    unsigned char patch[14] = { 0xFF, 0x25, 0, 0, 0, 0 };
    memcpy(patch + 6, &detour_va, 8);
    DWORD oldp = 0;
    if (!VirtualProtectEx(hp, (void*)(ULONG_PTR)hook_va, 16, PAGE_EXECUTE_READWRITE, &oldp)) {
        printf("FAIL vprotect hook err=%lu\n", GetLastError()); return 1;
    }
    WriteProcessMemory(hp, (void*)(ULONG_PTR)hook_va, patch, 14, &bw);
    VirtualProtectEx(hp, (void*)(ULONG_PTR)hook_va, 16, oldp, &oldp);
    printf("MEASURE hook instalado rva=0x%llX stolen=%d detour=%d\n", u_rva, stolen, d.n);

    // ---- 3. espera a DLL registrar o VEH
    volatile long stop = 0;
    struct P { volatile long* stop; DWORD pid; unsigned long long posts; } pa = { &stop, pid, 0 };
    HANDLE th = pump ? CreateThread(NULL, 0, pump_thread, &pa, 0, NULL) : NULL;
    unsigned long long t0 = GetTickCount64();
    unsigned long long stage = 0;
    while (GetTickCount64() - t0 < 8000) {
        stage = shm->stage;
        if (stage >= 2) break;
        if (raw_veh) {
            // no caminho sem imagem quem sinaliza e' o token devolvido pelo RtlAddVectoredExceptionHandler
            unsigned long long f2[4] = {0,0,0,0}; SIZE_T g2 = 0;
            if (ReadProcessMemory(hp, (void*)(ULONG_PTR)flag_va, f2, 32, &g2) && g2 == 32 && f2[1]) {
                shm->veh_token = f2[1]; shm->stage = 2; stage = 2; break;
            }
        }
        Sleep(20);
    }
    printf("MEASURE stage=%llu veh_token=0x%llX posts=%llu err=%llu\n", stage, shm->veh_token, pa.posts, shm->err);
    unsigned long long flag_hmodule = 0, flag_lasterr = 0;
    { unsigned long long f[4] = {0,0,0,0}; SIZE_T g = 0;
      if (ReadProcessMemory(hp, (void*)(ULONG_PTR)flag_va, f, 32, &g) && g == 32) {
          flag_hmodule = f[1]; flag_lasterr = f[3];
          printf("MEASURE detour: hmodule=0x%llX getlasterror=%llu (0=sucesso, 126=nao achou, 5=negado, 193=formato, 1114=init)\n", f[1], f[3]); }
    }
    if (stage < 2) {
        // JSON TAMBEM no caminho de falha: a diretiva pede error_code/hmodule no artefato final, e e'
        // justamente aqui que eles existem (577 = ERROR_INVALID_IMAGE_HASH medido no cliente).
        FILE* jf = fopen(out_json, "wb");
        if (jf) {
            SYSTEMTIME st; GetLocalTime(&st);
            fprintf(jf, "{\n  \"pid\": %lu,\n  \"timestamp\": \"%04d-%02d-%02dT%02d:%02d:%02d.%03d-03:00\",\n",
                    pid, st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
            fprintf(jf, "  \"veh_installed\": false,\n  \"stage\": %llu,\n", stage);
            fprintf(jf, "  \"hmodule\": %llu,\n  \"error_code\": %llu,\n", flag_hmodule, flag_lasterr);
            fprintf(jf, "  \"crt_hmodule\": %llu,\n  \"crt_exit\": %llu,\n  \"crt_thread_err\": %lu,\n",
                    crt_hmodule, crt_exit, crt_thread_err);
            fprintf(jf, "  \"dr_armed\": [],\n  \"hits\": 0,\n  \"captured_state\": 0,\n");
            fprintf(jf, "  \"alive\": %s,\n  \"injection_mechanism\": \"PeekMessageW hook + LoadLibraryA; fallback CreateRemoteThread(LoadLibraryW)\"\n}\n",
                    (WaitForSingleObject(hp, 0) != WAIT_OBJECT_0) ? "true" : "false");
            fclose(jf);
            printf("MEASURE json=%s (caminho de falha, error_code=%llu)\n", out_json, flag_lasterr);
        }
        // DEFEITO da versao anterior: este return saia SEM restaurar o prologo -> o hook ficava
        // instalado no alvo para sempre (medido: proxima execucao falhava em "prologo RIP-relativo"
        // porque lia FF 25 ...). Restaurar aqui e' obrigatorio.
        DWORD od = 0;
        if (VirtualProtectEx(hp, (void*)(ULONG_PTR)hook_va, 16, PAGE_EXECUTE_READWRITE, &od)) {
            WriteProcessMemory(hp, (void*)(ULONG_PTR)hook_va, pro, stolen, &bw);
            VirtualProtectEx(hp, (void*)(ULONG_PTR)hook_va, 16, od, &od);
            printf("MEASURE hook.restaurado=1 (caminho de falha)\n");
        } else {
            printf("MEASURE hook.restaurado=0 vprotect err=%lu\n", GetLastError());
        }
        printf("DR=FAIL (VEH nao instalado: dll carregou? veja module list)\n");
        stop = 1; if (th) { WaitForSingleObject(th, 1000); CloseHandle(th); }
        return 1;
    }
    { unsigned long long lo = 0, hi = 0;
      printf("MEASURE dll_no_alvo=%s\n", module_range(pid, "dr_interceptor.dll", &lo, &hi) ? "sim" : "nao"); }

    // ---- 4. arma em todas as threads (dr e' por thread)
    DWORD tids[128];
    int nt = DrdListThreads(pid, tids, 128);
    int armed = 0;
    for (int i = 0; i < nt; i++) if (DrdArmThread(tids[i], targets, ntgt)) armed++;
    printf("MEASURE threads=%d armadas=%d (Dr0..Dr%d, exec/byte, Dr7=0x%llX)\n",
           nt, armed, ntgt - 1, (unsigned long long)((1ULL << (2 * ntgt)) - 1));

    // ---- 5. espera hits
    t0 = GetTickCount64();
    unsigned long long hits = 0;
    while (GetTickCount64() - t0 < (unsigned long long)seconds * 1000) {
        hits = shm->hits;
        if (hits > 0) break;
        if (WaitForSingleObject(hp, 0) == WAIT_OBJECT_0) { printf("MEASURE alvo_morreu_ms=%llu\n", GetTickCount64() - t0); break; }
        Sleep(20);
    }
    unsigned long long elapsed = GetTickCount64() - t0;
    printf("MEASURE observado_ms=%llu hits=%llu veh_calls=%llu alvo_vivo=%s\n", elapsed, hits, shm->veh_calls,
           (WaitForSingleObject(hp, 0) != WAIT_OBJECT_0) ? "sim" : "nao");
    printf("MEASURE veh: code=0x%llX npar=%llu info0=0x%llX info1=0x%llX\n",
           shm->last_code, shm->last_npar, shm->last_i0, shm->last_i1);

    // ---- 6. colhe slots + hexdump do rdx
    for (int i = 0; i < 4; i++) {
        DrSlotOut* s = &shm->slots[i];
        if (!s->hits) continue;
        unsigned char h16[16] = {0};
        int ok = 0;
        if (s->rdx) { SIZE_T g = 0; ok = ReadProcessMemory(hp, (void*)(ULONG_PTR)s->rdx, h16, 16, &g) && g == 16; }
        printf("MEASURE slot[%d] dr=%llu hits=%llu addr=0x%llX rcx=0x%llX rdx=0x%llX r8=0x%llX r9=0x%llX rip=0x%llX\n",
               i, s->dr_index, s->hits, s->addr, s->rcx, s->rdx, s->r8, s->r9, s->rip);
        printf("MEASURE slot[%d] head@rdx=", i);
        for (int k = 0; k < 16; k++) printf("%02X", h16[k]);
        printf(" (ok=%d)\n", ok);
    }

    // ---- 7. desarma, retira hook, JSON
    int dis = 0;
    for (int i = 0; i < nt; i++) dis += DrdDisarmThread(tids[i]);
    printf("MEASURE desarmadas=%d/%d\n", dis, nt);
    DWORD o2 = 0;
    VirtualProtectEx(hp, (void*)(ULONG_PTR)hook_va, 16, PAGE_EXECUTE_READWRITE, &o2);
    WriteProcessMemory(hp, (void*)(ULONG_PTR)hook_va, pro, stolen, &bw);
    VirtualProtectEx(hp, (void*)(ULONG_PTR)hook_va, 16, o2, &o2);
    printf("MEASURE hook.removido=1\n");
    stop = 1;
    if (th) { WaitForSingleObject(th, 2000); CloseHandle(th); }

    FILE* jf = fopen(out_json, "wb");
    if (jf) {
        SYSTEMTIME st; GetLocalTime(&st);
        fprintf(jf, "{\n  \"pid\": %lu,\n  \"timestamp\": \"%04d-%02d-%02dT%02d:%02d:%02d.%03d-03:00\",\n",
                pid, st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
        fprintf(jf, "  \"veh_installed\": true,\n  \"veh_token\": %llu,\n", shm->veh_token);
        fprintf(jf, "  \"threads\": %d,\n  \"threads_armed\": %d,\n", nt, armed);
        fprintf(jf, "  \"hmodule\": %llu,\n  \"crt_hmodule\": %llu,\n  \"crt_exit\": %llu,\n  \"crt_thread_err\": %lu,\n",
                flag_hmodule, crt_hmodule, crt_exit, crt_thread_err);
        fprintf(jf, "  \"error_code\": %llu,\n  \"dr_armed\": [", flag_lasterr);
        for (int i = 0; i < ntgt && i < 4; i++) fprintf(jf, "%s%llu", i ? "," : "", targets[i]);
        fprintf(jf, "],\n  \"observed_ms\": %llu,\n  \"hits\": %llu,\n  \"alive\": %s,\n",
                elapsed, hits, (WaitForSingleObject(hp, 0) != WAIT_OBJECT_0) ? "true" : "false");
        fprintf(jf, "  \"targets\": [");
        for (int i = 0; i < ntgt; i++) fprintf(jf, "%s%llu", i ? "," : "", targets[i]);
        fprintf(jf, "],\n  \"slots\": [\n");
        int first = 1;
        for (int i = 0; i < 4; i++) {
            DrSlotOut* s = &shm->slots[i];
            if (!s->hits) continue;
            fprintf(jf, "%s    {\"dr\": %llu, \"hits\": %llu, \"addr\": %llu, \"rcx\": %llu, \"rdx\": %llu,"
                        " \"r8\": %llu, \"r9\": %llu, \"rip\": %llu}", first ? "" : ",\n",
                    s->dr_index, s->hits, s->addr, s->rcx, s->rdx, s->r8, s->r9, s->rip);
            first = 0;
        }
        fprintf(jf, "\n  ]\n}\n");
        fclose(jf);
        printf("MEASURE json=%s\n", out_json);
    }
    CloseHandle(hp);
    printf("DR=%s (veh=%s threads_armadas=%d hits=%llu)\n", hits ? "PASS" : "VAZIO",
           shm->veh_token ? "ok" : "nao", armed, hits);
    return hits ? 0 : 3;
}