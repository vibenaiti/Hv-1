// pfunc_resolver.cpp — resolve e classifica o Pfunc de cada nó que chama luaD_rawrunprotected.
//
// O que muda em relação à sonda anterior: aqui eu não chamo nada. Cada nó passa um Pfunc
// CONSTANTE ao rawrun (`lea rdx,[rip+d]`), e a ESTRUTURA desse Pfunc diz o que ele é:
//   - lê [rdx] como QWORD  -> é ponteiro de função guardado numa struct: CallS { StkId func; int nresults; }
//                              => candidato a f_call (dispatch de chamada Lua)
//   - lê [rdx] como DWORD  -> é um nível/status inteiro: struct de close/parser => closepaux
//   - lê [rdx+8] como DWORD -> nresults no CallS (2º campo), reforça f_call
// Medido em P1.4/P1.5: 7 nós passam o MESMO 0x26643b0 (lê [rdx] dword = closepaux) e o nó
// 0x268EC90 passa 0x268D6F0, que lê [rdx] qword e [rdx+8] dword — a assinatura de CallS.
#include "pfunc_resolver.h"
#include "hde64.h"
#include <tlhelp32.h>
#include <stdio.h>
#include <string.h>

static int pr_modrange(DWORD pid, const char* name, unsigned long long* lo, unsigned long long* hi) {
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

static int pr_rpm(HANDLE hp, unsigned long long va, void* b, size_t n) {
    SIZE_T g = 0;
    return ReadProcessMemory(hp, (void*)(ULONG_PTR)va, b, n, &g) && g == n;
}

// anda instruções com hde64 de start até end e devolve o alvo do ÚLTIMO `lea rdx,[rip+d]`
static unsigned long long pr_last_lea_rdx(HANDLE hp, unsigned long long base,
                                          unsigned long long start_rva, unsigned long long end_rva) {
    unsigned long long off = start_rva, last = 0;
    int budget = 4000;
    while (off < end_rva && budget-- > 0) {
        unsigned char buf[16];
        if (!pr_rpm(hp, base + off, buf, sizeof(buf))) return last;
        hde64s hs; memset(&hs, 0, sizeof(hs));
        unsigned int len = hde64_disasm(buf, &hs);
        if (!len || (hs.flags & F_ERROR)) return last;
        // 48 8D 15 dd dd dd dd  = lea rdx,[rip+disp32]
        if (len == 7 && buf[0] == 0x48 && buf[1] == 0x8D && buf[2] == 0x15) {
            int disp = 0; memcpy(&disp, buf + 3, 4);
            last = off + 7 + (long long)disp;
        }
        off += len;
    }
    return last;
}

// classifica os primeiros bytes: quais acessos a [rdx]/[rdx+8] aparecem, e com que largura
void pr_classify_bytes(const unsigned char* b, size_t n, PrEntry* e) {
    e->reads_qword_at_0 = e->reads_dword_at_0 = 0;
    e->reads_qword_at_8 = e->reads_dword_at_8 = 0;
    e->tail_jmp = 0;
    for (int i = 0; i < 8 && (size_t)i < n; i++) e->first8[i] = b[i];
    // Varre opcodes de MOV (8B/89) e olha o REX *anterior* (prefixo, não o opcode). A versão
    // anterior tratava b[i] como REX e por isso não casava `8B 0A` (mov ecx,[rdx]) sem prefixo —
    // o auto-teste pegou isso.
    for (int i = 0; i + 1 < (int)n; i++) {
        if (b[i] != 0x8B && b[i] != 0x89) continue;
        unsigned char rex = (i > 0) ? b[i - 1] : 0;
        int wide = (rex == 0x48 || rex == 0x4C || rex == 0x49 || rex == 0x4D);
        unsigned char modrm = b[i + 1];
        int mod = modrm >> 6, rm = modrm & 7;
        if (rm != 2) continue;                       // base = rdx (sem SIB)
        int disp = 0;
        if (mod == 1) { if (i + 2 >= (int)n) continue; disp = (signed char)b[i + 2]; }
        else if (mod == 2) { if (i + 5 >= (int)n) continue; memcpy(&disp, b + i + 2, 4); }
        else if (mod != 0) continue;
        if (disp == 0) {
            if (wide) e->reads_qword_at_0 = 1; else e->reads_dword_at_0 = 1;
        } else if (disp == 8) {
            if (wide) e->reads_qword_at_8 = 1; else e->reads_dword_at_8 = 1;
        }
    }
    // tail-call: procura E9/FF 25 na janela dada (o chamador passa até 96 bytes)
    for (int i = 0; i + 1 < (int)n; i++) {
        if (b[i] == 0xE9 || (b[i] == 0xFF && b[i + 1] == 0x25)) { e->tail_jmp = 1; break; }
    }
    // veredito: CallS = [rdx] ponteiro + [rdx+8] inteiro
    if (e->reads_qword_at_0 && e->reads_dword_at_8) e->verdict = "f_call? (CallS: [rdx]=func, [rdx+8]=nresults)";
    else if (e->reads_dword_at_0) e->verdict = "closepaux? ([rdx]=nivel inteiro)";
    else if (e->reads_qword_at_0) e->verdict = "struct com ponteiro em [rdx]";
    else e->verdict = "desconhecido";
    e->score = e->reads_qword_at_0 * 4 + e->reads_dword_at_8 * 3 + e->tail_jmp * 2
             - e->reads_dword_at_0 * 6;
}

// wrapper de memória: lê 96 bytes e delega para a classificação pura
static void pr_classify(HANDLE hp, unsigned long long base, unsigned long long rva, PrEntry* e) {
    unsigned char b[96] = {0};
    if (!pr_rpm(hp, base + rva, b, sizeof(b))) { e->verdict = "ilegivel"; return; }
    pr_classify_bytes(b, sizeof(b), e);
}

int pr_resolve(DWORD pid, const char* module, const XsReport* xs, PrReport* out) {
    memset(out, 0, sizeof(*out));
    unsigned long long base = 0, bend = 0;
    if (!pr_modrange(pid, module, &base, &bend)) return 0;
    HANDLE hp = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, pid);
    if (!hp) return 0;

    unsigned long long t0 = GetTickCount64();
    for (int i = 0; i < xs->nodes && out->n < PR_MAX; i++) {
        const XsNode* n = &xs->list[i];
        unsigned long long p = pr_last_lea_rdx(hp, base, n->func_rva, n->call_rva);
        PrEntry* e = &out->e[out->n];
        memset(e, 0, sizeof(*e));
        e->node_rva = n->func_rva;
        e->call_rva = n->call_rva;
        e->pfunc_rva = p;
        if (p) pr_classify(hp, base, p, e);
        else e->verdict = "sem Pfunc constante (2o arg vem do chamador)";
        out->n++;
    }
    // melhor candidato: maior score e score > 0
    int best = -1;
    for (int i = 0; i < out->n; i++)
        if (out->e[i].pfunc_rva && (best < 0 || out->e[i].score > out->e[best].score)) best = i;
    if (best >= 0 && out->e[best].score > 0) {
        out->f_call_rva = out->e[best].pfunc_rva;
        out->best_why = out->e[best].verdict;
    }
    out->ms = GetTickCount64() - t0;
    CloseHandle(hp);
    return 1;
}