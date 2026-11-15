// abi_fault_isolator.cpp — ver abi_fault_isolator.h.
#include "abi_fault_isolator.h"
#include "hde64.h"
#include <stdio.h>
#include <string.h>

static const char* const REG64[16] = {
    "rax", "rcx", "rdx", "rbx", "rsp", "rbp", "rsi", "rdi",
    "r8",  "r9",  "r10", "r11", "r12", "r13", "r14", "r15"
};

void afi_decode(const unsigned char* insn, int len, unsigned long long rip, AfiFault* f) {
    memset(f, 0, sizeof(*f));
    f->valid = 1;
    f->rip = rip;
    f->base_reg = -1;
    f->insn_len = len > 16 ? 16 : len;
    if (f->insn_len > 0) memcpy(f->insn, insn, f->insn_len);

    hde64s hs; memset(&hs, 0, sizeof(hs));
    unsigned int n = hde64_disasm(insn, &hs);
    if (!n || (hs.flags & F_ERROR)) { snprintf(f->text, sizeof(f->text), "<instrucao ilegivel>"); return; }

    int mod = hs.modrm_mod, rm = hs.modrm_rm;
    long long disp = 0;
    int rip_rel = 0;
    int base = -1;
    if (hs.flags & F_MODRM) {
        if (mod == 3) {                       // registro, sem memória
            snprintf(f->text, sizeof(f->text), "sem acesso a memoria (modrm=reg)");
        } else {
            if (rm == 4 && (hs.flags & F_SIB)) {   // SIB: base vem do sib
                int sb = hs.sib_base + (hs.rex_b ? 8 : 0);
                base = (hs.sib_base == 5 && mod == 0) ? -1 : sb;
            } else if (rm == 5 && mod == 0) {
                rip_rel = 1;
            } else {
                base = rm + (hs.rex_b ? 8 : 0);
            }
            if (mod == 1) disp = (signed char)hs.disp.disp8;
            else if (mod == 2) disp = (int)hs.disp.disp32;
            f->base_reg = base;
            f->disp = disp;
            f->is_rip_rel = rip_rel;
            if (rip_rel) {
                snprintf(f->text, sizeof(f->text), "[rip+0x%llX]", (unsigned long long)disp);
            } else if (base >= 0) {
                snprintf(f->base_name, sizeof(f->base_name), "%s", REG64[base]);
                if (disp) snprintf(f->text, sizeof(f->text), "[%s%+lld]", REG64[base], disp);
                else snprintf(f->text, sizeof(f->text), "[%s]", REG64[base]);
            } else {
                snprintf(f->text, sizeof(f->text), "[sem base]");
            }
        }
    } else {
        snprintf(f->text, sizeof(f->text), "sem modrm");
    }
}

// o ExceptionRecord nem sempre vem com ExceptionInformation preenchida (medido: nparams=0 e
// info[1]=0xFFFFFFFFFFFFFFFF). Nesse caso o endereço efetivo sai da própria instrução:
// reg[base] + disp, com os GPRs capturados no instante da falha.
static unsigned long long afi_effective_addr(const AfiFault* f) {
    if (f->nparams >= 2 && f->addr != 0xFFFFFFFFFFFFFFFFULL) return f->addr;
    if (f->base_reg >= 0 && f->base_reg < 16 && f->regs[f->base_reg] != 0xFFFFFFFFFFFFFFFFULL)
        return f->regs[f->base_reg] + (unsigned long long)f->disp;
    return 0xFFFFFFFFFFFFFFFFULL;
}

int afi_probe(RcEngine* e, unsigned long long fn, unsigned long long L, unsigned long long ci,
              unsigned long long timeout_ms, AfiFault* out) {
    memset(out, 0, sizeof(*out));
    RcResult r; memset(&r, 0, sizeof(r));
    rcm_call(e, fn, L, ci, 0, 0, &r, (int)timeout_ms);
    if (!r.faulted) {
        out->valid = 1;
        out->rip = 0;
        snprintf(out->text, sizeof(out->text), "sem falha (rax=0x%llX)", r.rax);
        return r.hits ? 1 : 0;
    }
    out->valid = 1;
    out->code = r.ex_code;
    out->rip = r.ex_rip;
    out->rcx = r.ex_rcx;
    out->rdx = r.ex_rdx;
    out->r8 = r.ex_r8;
    out->r9 = r.ex_r9;
    out->addr = r.ex_addr;
    out->nparams = r.ex_nparams;
    memset(out->regs, 0xFF, sizeof(out->regs));
    out->regs[0] = r.ex_rax;  out->regs[1] = r.ex_rcx;  out->regs[2] = r.ex_rdx;
    out->regs[3] = r.ex_rbx;  out->regs[5] = r.ex_rbp;  out->regs[6] = r.ex_rsi;
    out->regs[7] = r.ex_rdi;  out->regs[8] = r.ex_r8;   out->regs[9] = r.ex_r9;
    unsigned char insn[16] = {0};
    SIZE_T g = 0;
    if (ReadProcessMemory(e->hp, (void*)(ULONG_PTR)r.ex_rip, insn, 16, &g) && g >= 1) {
        afi_decode(insn, (int)g, r.ex_rip, out);
        out->code = r.ex_code;
        out->rip = r.ex_rip;
        out->rcx = r.ex_rcx; out->rdx = r.ex_rdx; out->r8 = r.ex_r8; out->r9 = r.ex_r9;
        out->addr = r.ex_addr;
        out->nparams = r.ex_nparams;
        memset(out->regs, 0xFF, sizeof(out->regs));
        out->regs[0] = r.ex_rax; out->regs[1] = r.ex_rcx; out->regs[2] = r.ex_rdx;
        out->regs[3] = r.ex_rbx; out->regs[5] = r.ex_rbp; out->regs[6] = r.ex_rsi;
        out->regs[7] = r.ex_rdi; out->regs[8] = r.ex_r8;  out->regs[9] = r.ex_r9;
    } else {
        snprintf(out->text, sizeof(out->text), "RIP ilegivel (0x%llX)", r.ex_rip);
        out->base_reg = -1;
    }
    return 1;
}

int afi_derive(RcEngine* e, unsigned long long fn, unsigned long long L, unsigned long long ci,
               int fill_base_reg, unsigned long long fill_value, int max_iter, AfiReport* out) {
    memset(out, 0, sizeof(*out));
    unsigned long long t0 = GetTickCount64();
    for (int it = 0; it < max_iter; it++) {
        AfiFault f; memset(&f, 0, sizeof(f));
        if (!afi_probe(e, fn, L, ci, 800, &f)) {
            snprintf(out->status, sizeof(out->status), "sem execucao do detour (cliente nao bombeou)");
            out->ms = GetTickCount64() - t0;
            return 0;
        }
        out->iterations++;
        if (f.rip == 0) {                          // voltou sem falha
            out->derived = 1;
            snprintf(out->status, sizeof(out->status), "ABI derivada em %d iteracao(oes)", out->iterations);
            out->ms = GetTickCount64() - t0;
            return 1;
        }
        if (out->n_fault < AFI_MAX_FAULT) out->fault[out->n_fault++] = f;
        unsigned long long eff = afi_effective_addr(&f);
        printf("MEASURE afi[%d] fault=0x%llX rip=0x%llX acesso=%s base=%s disp=%lld npar=%llu addr=0x%llX rdx=0x%llX\n",
               it, f.code, f.rip, f.text, f.base_reg >= 0 ? f.base_name : "-", f.disp,
               f.nparams, eff, f.rdx);
        int off_i = -1;
        if (f.base_reg == fill_base_reg && f.base_reg >= 0) {
            off_i = (int)f.disp;                    // acesso direto: [rdx+disp]
        } else {
            // acesso de 2o nível (ex.: mov rax,[rax]): procura dentro da NOSSA struct o qword cujo
            // valor é exatamente o endereço inacessível — esse é o campo que precisa ser corrigido.
            printf("MEASURE afi[%d] base=%s nao e' a struct; varrendo ci por 0x%llX\n", it,
                   f.base_reg >= 0 ? f.base_name : "-", eff);
            for (unsigned long long o = 0; o + 8 <= 0x100; o += 8) {
                unsigned long long val = 0;
                SIZE_T g = 0;
                if (!ReadProcessMemory(e->hp, (void*)(ULONG_PTR)(ci + o), &val, 8, &g) || g != 8) break;
                if (val != eff) continue;
                int already = 0;
                for (int k = 0; k < out->n_fill; k++) if (out->fill[k].offset == (unsigned int)o) already = 1;
                if (already) continue;
                off_i = (int)o;
                break;
            }
            if (off_i < 0) {
                snprintf(out->status, sizeof(out->status),
                         "falha fora da struct (base=%s, addr=0x%llX) em %s",
                         f.base_reg >= 0 ? f.base_name : "-", eff, f.text);
                out->ms = GetTickCount64() - t0;
                return 0;
            }
        }
        unsigned int off = (unsigned int)off_i;
        if (out->n_fill < AFI_MAX_FILL) {
            out->fill[out->n_fill].offset = off;
            out->fill[out->n_fill].value = fill_value;
            snprintf(out->fill[out->n_fill].why, sizeof(out->fill[out->n_fill].why), "fault em %s", f.text);
            out->n_fill++;
        }
        SIZE_T bw = 0;
        if (!WriteProcessMemory(e->hp, (void*)(ULONG_PTR)(ci + off), &fill_value, 8, &bw)) {
            snprintf(out->status, sizeof(out->status), "falha ao preencher +0x%X", off);
            out->ms = GetTickCount64() - t0;
            return 0;
        }
        printf("MEASURE afi[%d] preencheu ci+0x%X = 0x%llX\n", it, off, fill_value);
    }
    snprintf(out->status, sizeof(out->status), "nao convergiu em %d iteracoes", max_iter);
    out->ms = GetTickCount64() - t0;
    return 0;
}