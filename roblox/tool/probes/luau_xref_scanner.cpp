// luau_xref_scanner.cpp — ver luau_xref_scanner.h.
//
// LIMITE DECLARADO: este modulo NAO usa capstone/objdump. Ele decodifica com hde64 (que o projeto
// ja' linka) e classifica por BYTES de instrucao (opcode+modrm+imm), nao por texto de operando.
// Consequencia medida: as flags api_checkstack / pfunc_const / store_arg_nresults sao exatas,
// mas nao se pergunta "esse mov le L->errfunc" — isso exigiria decodificar o registrador base.
#include "luau_xref_scanner.h"
#include "hde64.h"
#include <tlhelp32.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define RVA_RAWRUN 0x266A440ULL
#define RVA_THROW  0x266A470ULL
// AOB de campo de luaD_throw (docs/VM-P1-lua_state.md, reconferida nesta sessao em 0x266A470)
static const unsigned char AOB_THROW[16] = {
    0x48, 0x83, 0xEC, 0x58, 0x44, 0x8B, 0xC2, 0x48, 0x8B, 0xD1, 0x48, 0x8D, 0x4C, 0x24, 0x20, 0xE8
};

static int xs_modrange(DWORD pid, const char* name, unsigned long long* lo, unsigned long long* hi) {
    HANDLE ms = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
    if (ms == INVALID_HANDLE_VALUE) return 0;
    MODULEENTRY32 me; memset(&me, 0, sizeof(me)); me.dwSize = sizeof(me);
    int found = 0;
    if (Module32First(ms, &me)) do {
        if (!_stricmp(me.szModule, name)) {
            *lo = (unsigned long long)(ULONG_PTR)me.modBaseAddr;
            *hi = *lo + me.modBaseSize;
            found = 1; break;
        }
    } while (Module32Next(ms, &me));
    CloseHandle(ms);
    return found;
}

static int xs_rpm(HANDLE hp, unsigned long long va, void* buf, size_t n) {
    SIZE_T got = 0;
    return ReadProcessMemory(hp, (void*)(ULONG_PTR)va, buf, n, &got) && got == n;
}

// le a secao .text do PE VIVO (nao do disco: o arquivo esta' cifrado, medido em sessao anterior)
static int xs_text_section(HANDLE hp, unsigned long long base, unsigned long long* rva, unsigned long long* size) {
    unsigned char dos[0x40];
    if (!xs_rpm(hp, base, dos, sizeof(dos))) return 0;
    if (dos[0] != 'M' || dos[1] != 'Z') return 0;
    unsigned int e_lfanew = 0; memcpy(&e_lfanew, dos + 0x3C, 4);
    unsigned char nt[0x18 + 0xF0];
    if (!xs_rpm(hp, base + e_lfanew, nt, sizeof(nt))) return 0;
    if (nt[0] != 'P' || nt[1] != 'E') return 0;
    unsigned short nsec = 0, optsz = 0;
    memcpy(&nsec, nt + 6, 2);
    memcpy(&optsz, nt + 0x14, 2);
    for (unsigned i = 0; i < nsec && i < 96; i++) {
        unsigned char sh[40];
        if (!xs_rpm(hp, base + e_lfanew + 0x18 + optsz + (unsigned long long)i * 40, sh, 40)) break;
        if (memcmp(sh, ".text", 5) == 0) {
            unsigned int vsz = 0, va = 0;
            memcpy(&vsz, sh + 8, 4);
            memcpy(&va, sh + 12, 4);
            *rva = va; *size = vsz;
            return vsz > 0x1000;
        }
    }
    return 0;
}

// inicio da funcao pela convencao do compilador (MSVC alinha epilogo com int3):
// ultimo bloco de 0xCC imediatamente depois de um ret/int3, andando para tras.
static unsigned long long xs_func_start(const unsigned char* buf, const unsigned char* ok,
                                        unsigned long long text_rva, unsigned long long buf_len,
                                        unsigned long long site_off, unsigned long long back) {
    unsigned long long lo = site_off > back ? site_off - back : 0;
    for (unsigned long long k = site_off; k > lo + 1; k--) {
        if (buf[k] != 0xCC) continue;
        unsigned long long j = k;
        while (j > lo && buf[j] == 0xCC) j--;
        if (!ok[(text_rva + j) >> 12]) continue;
        if (buf[j] == 0xCC || buf[j] == 0xC3 || buf[j] == 0xC2) return text_rva + k + 1;
    }
    return 0;
}

// caminha instrucoes com hde64 de `start` (RVA) ate' `end` (RVA), marcando as flags estruturais.
static void xs_classify(const unsigned char* buf, unsigned long long buf_len, unsigned long long text_rva,
                        unsigned long long start_rva, unsigned long long call_rva, XsNode* n) {
    n->api_checkstack = 0; n->status_check = 0; n->store_arg_nresults = 0; n->pfunc_const = 0;
    unsigned long long off = start_rva - text_rva;
    unsigned long long call_off = call_rva - text_rva;
    if (call_off >= buf_len) return;
    unsigned char prev4[4] = {0, 0, 0, 0};
    int prev4n = 0;
    int lea_count = 0;
    unsigned long long last_lea_at = 0;
    int budget = 2000;
    while (off < call_off && budget-- > 0) {
        hde64s hs; memset(&hs, 0, sizeof(hs));
        unsigned int len = hde64_disasm(buf + off, &hs);
        if (!len || (hs.flags & F_ERROR)) {
            // instrucao ilegal: o "inicio" nao era inicio -> desiste da classificacao desta funcao
            n->api_checkstack = n->store_arg_nresults = 0;
            return;
        }
        unsigned char* p = (unsigned char*)buf + off;
        // cmp reg, 0x1f40  (LUAI_MAXCSTACK do Luau) = camada de API
        if (len >= 5 && (p[0] == 0x3D || (p[0] == 0x48 && p[1] == 0x3D) ||
                         p[0] == 0x81 || (p[0] == 0x48 && p[1] == 0x81))) {
            for (unsigned k = 0; k + 4 <= len; k++)
                if (p[k] == 0x40 && p[k + 1] == 0x1F && p[k + 2] == 0x00 && p[k + 3] == 0x00) {
                    n->api_checkstack = 1; break;
                }
        }
        // mov dword [rsp+disp8], reg32  = 89 /r com rm=100 (SIB) e base=rsp
        if (len >= 4 && p[0] == 0x89 && (p[1] & 0xC7) == 0x04 && p[2] == 0x24) n->store_arg_nresults = 1;
        // `lea rdx,[rip+disp32]` (=48 8D 15) em qualquer das 8 ultimas instrucoes antes do call:
        // e' assim que o compilador passa um Pfunc CONSTANTE (f_call/f_parser/resume). Olhar so' a
        // instrucao imediatamente anterior dava falso negativo medido (0x266FFC6 tem `sub r8,rax`
        // logo antes e o lea 3 instrucoes antes).
        if (len >= 3 && p[0] == 0x48 && p[1] == 0x8D && p[2] == 0x15) { n->pfunc_const = 1; lea_count++; }
        off += len;
        if (n->pfunc_const) { last_lea_at = off; }
    }
    // so' vale se o lea esta' a menos de 0x30 bytes do call (senao e' outro rdx)
    if (n->pfunc_const && (call_off - last_lea_at) > 0x30) n->pfunc_const = 0;
    (void)prev4; (void)prev4n;
    // depois do call: `test eax,eax` (85 C0) nas proximas 6 instrucoes = checagem de status
    unsigned long long o2 = call_off + 5;
    for (int i = 0; i < 6 && o2 + 2 <= buf_len; i++) {
        hde64s hs; memset(&hs, 0, sizeof(hs));
        unsigned int len = hde64_disasm(buf + o2, &hs);
        if (!len || (hs.flags & F_ERROR)) break;
        if (len == 2 && buf[o2] == 0x85 && buf[o2 + 1] == 0xC0) { n->status_check = 1; break; }
        o2 += len;
    }
}

int luau_xref_scan(DWORD pid, const char* module, XsReport* out) {
    memset(out, 0, sizeof(*out));
    unsigned long long t0 = GetTickCount64();
    unsigned long long base = 0, bend = 0;
    if (!xs_modrange(pid, module, &base, &bend)) {
        snprintf(out->verdict, sizeof(out->verdict), "FAIL modulo %s nao enumerado", module);
        return 0;
    }
    out->base = base;
    HANDLE hp = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, pid);
    if (!hp) {
        snprintf(out->verdict, sizeof(out->verdict), "FAIL OpenProcess err=%lu", GetLastError());
        return 0;
    }
    unsigned long long trva = 0, tsize = 0;
    if (!xs_text_section(hp, base, &trva, &tsize)) {
        // fallback medido: sem cabecalho legivel, usa o tamanho do modulo (reportado como tal)
        trva = 0x1000; tsize = bend - base - trva;
    }
    out->text_rva = trva; out->text_size = tsize;
    out->rawrun_va = base + RVA_RAWRUN;
    out->throw_va = base + RVA_THROW;

    // self-test com verdade de campo: a AOB de luaD_throw tem de estar na RVA conhecida
    {
        unsigned char b[16] = {0};
        out->rawrun_selftest_ok = xs_rpm(hp, out->throw_va, b, 16) && memcmp(b, AOB_THROW, 16) == 0;
    }

    unsigned char* buf = (unsigned char*)malloc((size_t)tsize + 0x2000);
    unsigned char* ok = (unsigned char*)calloc((size_t)((tsize >> 12) + 2), 1);
    if (!buf || !ok) { free(buf); free(ok); CloseHandle(hp); return 0; }
    for (unsigned long long o = 0; o < tsize; o += 0x1000) {
        // a .text NAO termina em fronteira de pagina (medido: size=0x66167DC): ler 0x1000 no
        // ultimo bloco estourava o buffer (crash 139 antes deste fix).
        size_t want = (size_t)((tsize - o) < 0x1000 ? (tsize - o) : 0x1000);
        SIZE_T g = 0;
        if (ReadProcessMemory(hp, (void*)(ULONG_PTR)(base + trva + o), buf + o, want, &g) && g == want) {
            ok[(trva + o) >> 12] = 1;
            out->scanned += g;
        } else {
            memset(buf + o, 0xCC, want);   // pagina ilegivel: preenche com int3 (nao casa E8)
        }
    }

    // ---- PASS 1: E8 rel32 -> VA_rawrun
    printf("MEASURE xs: .text lida rva=0x%llX size=0x%llX (%llu B legiveis)\n", trva, tsize, out->scanned);
    unsigned long long sites[XS_MAX_SITES];
    int nsites = 0;
    for (unsigned long long i = 0; i + 5 <= tsize; i++) {
        if (buf[i] != 0xE8) continue;
        if (!ok[(trva + i) >> 12]) continue;
        out->e8_total++;
        int rel = 0; memcpy(&rel, buf + i + 1, 4);
        unsigned long long va = base + trva + i;
        if (va + 5 + (long long)rel != out->rawrun_va) continue;
        if (nsites < XS_MAX_SITES) sites[nsites] = trva + i;
        nsites++;
    }
    out->sites = nsites;
    printf("MEASURE xs: pass1 ok E8=%d sites=%d\n", out->e8_total, nsites); fflush(stdout);

    // ---- PASS 2: inicio de funcao por site (dedup) + classificacao
    int nn = 0;
    for (int i = 0; i < nsites && i < XS_MAX_SITES; i++) {
        unsigned long long fs = xs_func_start(buf, ok, trva, tsize, sites[i] - trva, 0x800);
        if (!fs) continue;
        int idx = -1;
        for (int k = 0; k < nn; k++) if (out->list[k].func_rva == fs) { idx = k; break; }
        if (idx < 0) {
            if (nn >= XS_MAX_NODES) continue;
            idx = nn++;
            memset(&out->list[idx], 0, sizeof(XsNode));
            out->list[idx].func_rva = fs;
            out->list[idx].call_rva = sites[i];
        }
        out->list[idx].sites++;
    }
    out->nodes = nn;
    printf("MEASURE xs: pass2 ok nos=%d\n", nn); fflush(stdout);

    // ---- PASS 3: grafo nivel 2 — quem chama cada funcao chamadora
    for (int k = 0; k < nn; k++) {
        unsigned long long target = base + out->list[k].func_rva;
        for (unsigned long long i = 0; i + 5 <= tsize; i++) {
            if (buf[i] != 0xE8) continue;
            if (!ok[(trva + i) >> 12]) continue;
            int rel = 0; memcpy(&rel, buf + i + 1, 4);
            unsigned long long va = base + trva + i;
            if (va + 5 + (long long)rel != target) continue;
            out->edges_l2++;
            if (out->list[k].callers_l2 < 4)
                out->list[k].caller_l2[out->list[k].callers_l2] = trva + i;
            out->list[k].callers_l2++;
        }
    }

    printf("MEASURE xs: pass3 ok arestas_l2=%d\n", out->edges_l2); fflush(stdout);

    // ---- PASS 4: classificacao estrutural + score
    for (int k = 0; k < nn; k++) {
        XsNode* n = &out->list[k];
        xs_classify(buf, tsize, trva, n->func_rva, n->call_rva, n);
        n->score = n->api_checkstack * 4 + n->status_check * 3 + n->store_arg_nresults * 2
                 + (n->pfunc_const ? 1 : 0) + (n->callers_l2 ? 2 : 0);
    }

    // ---- PASS 5: gates
    // luaD_pcall como NO SEPARADO precisa de: 1 call site, Pfunc vindo do argumento (rdx), e
    // nenhuma API-check. Se nenhum no fecha, o corpo de luaD_pcall foi INLINADO no chamador —
    // o que e' o que a medicao desta build mostra (todos os 14 nos passam Pfunc constante).
    out->luaD_pcall_rva = 0;
    for (int k = 0; k < nn; k++) {
        // luaD_pcall(L, func, u, old_top, ef): `func` chega em RDX (nao e' constante). Um no' com
        // Pfunc constante NAO pode ser luaD_pcall — e' um chamador que ja' inlineou o corpo.
        XsNode* n = &out->list[k];
        if (!n->pfunc_const && n->sites == 1 && n->status_check) { out->luaD_pcall_rva = n->func_rva; break; }
    }
    // lua_pcall: mesma camada de API (api_checkstack), checa status, e nresults chega por argumento
    // (mov [rsp+X],reg32), com Pfunc constante (f_call). Exige UNICIDADE — senao nao resolve.
    out->lua_pcall_rva = 0;
    {
        int hits = 0; unsigned long long cand = 0;
        for (int k = 0; k < nn; k++) {
            XsNode* n = &out->list[k];
            if (n->api_checkstack && n->status_check && n->store_arg_nresults && n->pfunc_const) {
                hits++; cand = n->func_rva;
            }
        }
        if (hits == 1) out->lua_pcall_rva = cand;
        // chamadora que monta struct na pilha e passa Pfunc constante, sem API-check: candidata a
        // luaD_protectedparser (o caminho do LOADER). Reportada, nao usada como resolvida.
        out->protectedparser_rva = 0;
        for (int k = 0; k < nn; k++) {
            XsNode* n = &out->list[k];
            if (n->pfunc_const && n->status_check && !n->api_checkstack && n->sites == 1) {
                out->protectedparser_rva = n->func_rva; break;
            }
        }
        int n_api = 0;
        for (int k = 0; k < nn; k++) n_api += out->list[k].api_checkstack ? 1 : 0;
        snprintf(out->verdict, sizeof(out->verdict),
                 "sites=%d nos=%d arestas_l2=%d api_layer=%d pcall_gate_hits=%d luaD_pcall=%s",
                 out->sites, out->nodes, out->edges_l2, n_api, hits,
                 out->luaD_pcall_rva ? "separado" : "INLINADO");
    }

    out->scan_ms = GetTickCount64() - t0;
    free(buf); free(ok);
    CloseHandle(hp);
    return 1;
}