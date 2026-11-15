// abi_fault_isolator.cpp — ver abi_fault_isolator.h.
#include "abi_fault_isolator.h"
#include "hde64.h"
#include <stdio.h>
#include <string.h>

#define AFI_POISON 0x0000DEADBEEF0000ULL
#define AFI_UNKNOWN 0xFFFFFFFFFFFFFFFFULL

static const char* const REG64[16] = {
    "rax", "rcx", "rdx", "rbx", "rsp", "rbp", "rsi", "rdi",
    "r8",  "r9",  "r10", "r11", "r12", "r13", "r14", "r15"
};

// 1 = escrita, 0 = leitura, -1 = nao sei. Só o que hde64 já entrega: o opcode.
// Sem isto, um `mov [rdx+0x18],rax` (escrita) e um `mov rax,[rdx+0x18]` (leitura) ficam
// indistinguiveis — e a conclusão "o campo precisa APONTAR para memoria" só vale na leitura.
static int afi_mem_is_write(const hde64s* hs) {
    unsigned int op2 = hs->opcode2 ? hs->opcode2 : hs->opcode;   // sem 0x0F, o opcode vem em .opcode
    if (op2 == 0x88 || op2 == 0x89 || op2 == 0xC6 || op2 == 0xC7) return 1;
    if (op2 == 0x8A || op2 == 0x8B || op2 == 0x8D) return 0;           // mov r,r/m / lea
    if (op2 == 0xB6 || op2 == 0xB7 || op2 == 0xBE || op2 == 0xBF) return 0;   // movzx/movsx
    if (op2 >= 0x80 && op2 <= 0x83) return (hs->modrm_reg != 7);      // grupo1: /7 = cmp (leitura)
    if (op2 == 0xFE) return 1;                                       // inc/dec byte
    if (op2 == 0xFF) return (hs->modrm_reg != 2 && hs->modrm_reg != 4 && hs->modrm_reg != 6);
    if (op2 == 0x84 || op2 == 0x85 || op2 == 0x38 || op2 == 0x3A) return 0;
    return -1;
}

void afi_decode(const unsigned char* insn, int len, unsigned long long rip, AfiFault* f) {
    memset(f, 0, sizeof(*f));
    f->valid = 1;
    f->rip = rip;
    f->base_reg = -1;
    f->index_reg = -1;
    f->scale = 1;
    f->mem_write = -1;
    f->insn_len = len > 16 ? 16 : len;
    if (f->insn_len > 0) memcpy(f->insn, insn, f->insn_len);

    hde64s hs; memset(&hs, 0, sizeof(hs));
    unsigned int n = hde64_disasm(insn, &hs);
    if (!n || (hs.flags & F_ERROR)) { snprintf(f->text, sizeof(f->text), "<instrucao ilegivel>"); return; }

    f->mem_write = afi_mem_is_write(&hs);
    int mod = hs.modrm_mod, rm = hs.modrm_rm;
    long long disp = 0;
    int rip_rel = 0;
    int base = -1, index = -1, scale = 1;
    if (hs.flags & F_MODRM) {
        if (mod == 3) {                       // registro, sem memória
            snprintf(f->text, sizeof(f->text), "sem acesso a memoria (modrm=reg)");
        } else {
            if (rm == 4 && (hs.flags & F_SIB)) {   // SIB: base e index vem do byte SIB
                int sb = hs.sib_base + (hs.rex_b ? 8 : 0);
                int si = hs.sib_index + (hs.rex_x ? 8 : 0);
                base = (hs.sib_base == 5 && mod == 0) ? -1 : sb;
                index = (hs.sib_index == 4 && !hs.rex_x) ? -1 : si;   // index=4 sem REX.X = ausente
                scale = 1 << hs.sib_scale;
            } else if (rm == 5 && mod == 0) {
                rip_rel = 1;
            } else {
                base = rm + (hs.rex_b ? 8 : 0);
            }
            if (mod == 1) disp = (signed char)hs.disp.disp8;
            else if (mod == 2) disp = (int)hs.disp.disp32;
            else if (mod == 0 && (rm == 5 || (rm == 4 && (hs.flags & F_SIB) && hs.sib_base == 5)))
                disp = (int)hs.disp.disp32;           // disp32 sem base (rip-rel ou sib sem base)
            f->base_reg = base;
            f->index_reg = index;
            f->scale = scale;
            f->disp = disp;
            f->is_rip_rel = rip_rel;
            if (rip_rel) {
                snprintf(f->text, sizeof(f->text), "[rip%+lld]", disp);
            } else if (base >= 0 && index >= 0) {
                snprintf(f->base_name, sizeof(f->base_name), "%s", REG64[base]);
                snprintf(f->text, sizeof(f->text), "[%s+%s*%d%+lld]", REG64[base], REG64[index], scale, disp);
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

// O ExceptionRecord nem sempre vem com ExceptionInformation preenchida (medido: nparams=0 e
// info[1]=0xFFFFFFFFFFFFFFFF). Nesse caso o endereço efetivo sai da própria instrução:
// reg[base] + disp, com os GPRs capturados no instante da falha.
static unsigned long long afi_effective_addr(const AfiFault* f) {
    if (f->nparams >= 2 && f->addr != 0 && f->addr != AFI_UNKNOWN) return f->addr;
    if (f->index_reg >= 0) return AFI_UNKNOWN;         // base+index*scale: nao da' para afirmar
    if (f->base_reg >= 0 && f->base_reg < 16 && f->regs[f->base_reg] != AFI_UNKNOWN)
        return f->regs[f->base_reg] + (unsigned long long)f->disp;
    return AFI_UNKNOWN;
}

// Conferência do decode contra o dado do sistema: o endereço inacessível é que manda. Se
// regs[base]+disp não reproduz info[1], procura qual GPR reproduz — e marca base_from_addr.
// Isso pega erro de decode (SIB, prefixo, largura) sem depender de desassemblador externo.
static void afi_verify_base(AfiFault* f) {
    if (f->nparams < 2 || f->addr == 0 || f->addr == AFI_UNKNOWN) return;
    if (f->index_reg >= 0) return;
    unsigned long long want = f->addr - (unsigned long long)f->disp;
    for (int r = 0; r < 16; r++) {
        if (r == 4) continue;                          // rsp: nunca e' a struct
        unsigned long long v = f->regs[r];
        if (v == AFI_UNKNOWN || v == 0) continue;
        if (v != want) continue;
        if (f->base_reg != r) { f->base_from_addr = 1; f->base_reg = r; }
        snprintf(f->base_name, sizeof(f->base_name), "%s", REG64[r]);
        return;
    }
}

int afi_alive(RcEngine* e) {
    if (!e || !e->hp) return 0;
    return WaitForSingleObject(e->hp, 0) != WAIT_OBJECT_0;
}

static int afi_rpm(HANDLE hp, unsigned long long va, void* b, size_t n) {
    SIZE_T g = 0;
    return ReadProcessMemory(hp, (void*)(ULONG_PTR)va, b, n, &g) && g == n;
}

int afi_probe(RcEngine* e, unsigned long long fn, unsigned long long L, unsigned long long ci,
              unsigned long long timeout_ms, AfiFault* out) {
    memset(out, 0, sizeof(*out));
    RcResult r; memset(&r, 0, sizeof(r));
    rcm_call(e, fn, L, ci, 0, 0, &r, (int)timeout_ms);
    out->valid = 1;
    if (!r.faulted) {
        out->rip = 0;
        out->base_reg = -1;
        out->index_reg = -1;
        out->mem_write = -1;
        snprintf(out->text, sizeof(out->text), "sem falha (rax=0x%llX)", r.rax);
        return r.hits ? 1 : 0;
    }
    out->code = r.ex_code;
    out->rip = r.ex_rip;
    out->rcx = r.ex_rcx;  out->rdx = r.ex_rdx;  out->r8 = r.ex_r8;  out->r9 = r.ex_r9;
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
        // afi_decode zera a struct: repor o que veio do sistema e só depois conferir a base
        out->code = r.ex_code;  out->rip = r.ex_rip;
        out->rcx = r.ex_rcx;  out->rdx = r.ex_rdx;  out->r8 = r.ex_r8;  out->r9 = r.ex_r9;
        out->addr = r.ex_addr;  out->nparams = r.ex_nparams;
        memset(out->regs, 0xFF, sizeof(out->regs));
        out->regs[0] = r.ex_rax; out->regs[1] = r.ex_rcx; out->regs[2] = r.ex_rdx;
        out->regs[3] = r.ex_rbx; out->regs[5] = r.ex_rbp; out->regs[6] = r.ex_rsi;
        out->regs[7] = r.ex_rdi; out->regs[8] = r.ex_r8;  out->regs[9] = r.ex_r9;
        afi_verify_base(out);
    } else {
        snprintf(out->text, sizeof(out->text), "RIP ilegivel (0x%llX)", r.ex_rip);
        out->base_reg = -1;
    }
    return 1;
}

// guarda os valores que a struct JÁ tem antes de qualquer sonda; atribuir falha por "o endereço
// inacessível é um valor que eu mesmo semeei" é o que permite ligar falha de 2º nível ao campo.
static void afi_collect_origins(RcEngine* e, unsigned long long ci, unsigned int size, AfiReport* out) {
    out->n_origin = 0;
    for (unsigned int o = 0; o + 8 <= size && out->n_origin < AFI_MAX_ORIGIN; o += 8) {
        unsigned long long v = 0;
        if (!afi_rpm(e->hp, ci + o, &v, 8)) break;
        if (!v || v == AFI_UNKNOWN) continue;
        out->origin[out->n_origin].value = v;
        out->origin[out->n_origin].offset = o;
        out->origin[out->n_origin].depth = 0;
        out->n_origin++;
    }
}

static int afi_origin_of(const AfiReport* r, unsigned long long v) {
    if (!v || v == AFI_UNKNOWN) return -1;
    for (int i = 0; i < r->n_origin; i++) if (r->origin[i].value == v) return (int)r->origin[i].offset;
    return -1;
}

int afi_derive(RcEngine* e, unsigned long long fn, unsigned long long L, unsigned long long ci,
               int fill_base_reg, unsigned long long fill_value, int max_iter, AfiReport* out) {
    memset(out, 0, sizeof(*out));
    unsigned long long t0 = GetTickCount64();
    afi_collect_origins(e, ci, 0x100, out);
    for (int it = 0; it < max_iter; it++) {
        AfiFault f; memset(&f, 0, sizeof(f));
        if (!afi_probe(e, fn, L, ci, 800, &f)) {
            if (!afi_alive(e)) {
                out->target_dead = 1;
                snprintf(out->status, sizeof(out->status),
                         "alvo morreu na iteracao %d (%d fills preservados)", it, out->n_fill);
            } else {
                snprintf(out->status, sizeof(out->status), "sem execucao do detour (cliente nao bombeou)");
            }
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
        printf("MEASURE afi[%d] fault=0x%llX rip=0x%llX acesso=%s base=%s%s disp=%lld npar=%llu addr=0x%llX rw=%d idx=%d\n",
               it, f.code, f.rip, f.text, f.base_reg >= 0 ? f.base_name : "-",
               f.base_from_addr ? "(por addr)" : "", f.disp, f.nparams, eff, f.mem_write, f.index_reg);
        int off_i = -1;
        if (f.base_reg == fill_base_reg && f.base_reg >= 0 && f.index_reg < 0) {
            off_i = (int)f.disp;                    // acesso direto: [rdx+disp]
        } else {
            // proveniência primeiro: o endereço inacessível é um valor que a própria struct continha.
            // Ignora offset já preenchido: dois campos podem nascer com o MESMO veneno, e repetir o
            // primeiro é justamente o que impedia a convergência (medido: 5 fills em 0x18).
            int po = -1;
            for (int oi = 0; oi < out->n_origin; oi++) {
                if (out->origin[oi].value != eff) continue;
                int already = 0;
                for (int k = 0; k < out->n_fill; k++)
                    if (out->fill[k].offset == out->origin[oi].offset) already = 1;
                if (already) continue;
                po = (int)out->origin[oi].offset;
                break;
            }
            if (po >= 0) {
                printf("MEASURE afi[%d] proveniencia: 0x%llX estava em ci+0x%X\n", it, eff, po);
                off_i = po;
            } else {
                printf("MEASURE afi[%d] base=%s nao e' a struct; varrendo ci por 0x%llX\n", it,
                       f.base_reg >= 0 ? f.base_name : "-", eff);
                for (unsigned long long o = 0; o + 8 <= 0x100; o += 8) {
                    unsigned long long val = 0;
                    if (!afi_rpm(e->hp, ci + o, &val, 8)) break;
                    if (val != eff) continue;
                    int already = 0;
                    for (int k = 0; k < out->n_fill; k++) if (out->fill[k].offset == (unsigned int)o) already = 1;
                    if (already) continue;
                    off_i = (int)o;
                    break;
                }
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
        if (!afi_alive(e)) {
            out->target_dead = 1;
            snprintf(out->status, sizeof(out->status),
                     "alvo morreu apos preencher +0x%X (%d fills preservados)", off, out->n_fill);
            out->ms = GetTickCount64() - t0;
            return 0;
        }
    }
    snprintf(out->status, sizeof(out->status), "nao convergiu em %d iteracoes", max_iter);
    out->ms = GetTickCount64() - t0;
    return 0;
}

int afi_isolate(RcEngine* e, unsigned long long fn, unsigned long long L, unsigned long long ci,
                unsigned int size, unsigned long long window, unsigned int poison_mask,
                AfiReport* out) {
    memset(out, 0, sizeof(*out));
    unsigned long long t0 = GetTickCount64();
    out->stack_intact = -1;
    if (!afi_rpm(e->hp, L + 0x68, &out->top_before, 8)) out->top_before = 0;
    afi_collect_origins(e, ci, size, out);

    // ---- linha de base: struct como veio (semeada). Se já falha, não há o que isolar.
    AfiFault base; memset(&base, 0, sizeof(base));
    if (!afi_probe(e, fn, L, ci, 800, &base)) {
        if (!afi_alive(e)) {
            out->target_dead = 1;
            snprintf(out->status, sizeof(out->status), "alvo morreu na linha de base (nenhuma sonda executou)");
        } else {
            snprintf(out->status, sizeof(out->status), "sem execucao do detour (alvo nao bombeou)");
        }
        out->ms = GetTickCount64() - t0;
        return 0;
    }
    out->iterations++;
    if (base.rip) {
        out->n_fault = 1; out->fault[0] = base;
        snprintf(out->status, sizeof(out->status), "linha de base falhou (0x%llX em %s): struct semeada invalida",
                 base.code, base.text);
        out->ms = GetTickCount64() - t0;
        return 0;
    }
    printf("MEASURE afi: linha de base OK (sem falha) struct=0x%llX origens=%d\n", ci, out->n_origin);
    {   // a linha de base é uma chamada REAL (fez o trabalho de dispatch); a pilha dela é
        // desfeita antes das sondas para que a comparação de L->top seja por sonda, não global.
        unsigned long long tbf = out->top_before; SIZE_T bw = 0;
        WriteProcessMemory(e->hp, (void*)(ULONG_PTR)(L + 0x68), &tbf, 8, &bw);
    }

    // ---- uma sonda por qword permitido pela máscara
    int k = 0;
    for (unsigned int q = 0; q * 8 < size && q < AFI_MAX_PROBE; q++) {
        if (!(poison_mask & (1u << q))) continue;
        unsigned int off = q * 8;
        unsigned long long orig = 0;
        if (!afi_rpm(e->hp, ci + off, &orig, 8)) break;
        SIZE_T bw = 0;
        unsigned long long poison = AFI_POISON;
        if (!WriteProcessMemory(e->hp, (void*)(ULONG_PTR)(ci + off), &poison, 8, &bw)) break;
        AfiFault pf; memset(&pf, 0, sizeof(pf));
        int called = afi_probe(e, fn, L, ci, 800, &pf);
        WriteProcessMemory(e->hp, (void*)(ULONG_PTR)(ci + off), &orig, 8, &bw);   // restaura SEMPRE
        out->iterations++;

        AfiProbe* p = &out->probe[out->n_probe++];
        p->offset = off; p->orig = orig; p->poison = poison;
        p->called = called; p->faulted = pf.rip ? 1 : 0;
        p->rip = pf.rip; p->addr = pf.addr;
        if (!called) {
            p->status = -1;
            if (!afi_alive(e)) {
                out->target_dead = 1;
                snprintf(p->attrib, sizeof(p->attrib), "alvo morreu: detour nao executou");
                snprintf(out->status, sizeof(out->status),
                         "alvo morreu na sonda +0x%X (%d offsets derivados preservados)", off,
                         out->n_derived_offsets);
            } else {
                snprintf(p->attrib, sizeof(p->attrib), "sem execucao do detour");
                snprintf(out->status, sizeof(out->status), "sem execucao do detour na sonda +0x%X", off);
            }
            break;
        }
        if (!p->faulted) {
            p->status = 0;
            snprintf(p->attrib, sizeof(p->attrib), "sem falha: offset nao e' desreferenciado");
        } else {
            int in_window = (pf.rip >= fn && pf.rip < fn + window);
            unsigned long long eff = afi_effective_addr(&pf);
            int prov_addr = (eff == poison);
            int prov_reg = (pf.base_reg >= 0 && pf.base_reg < 16 && pf.regs[pf.base_reg] == poison);
            if (in_window) {
                p->status = 1;
                snprintf(p->attrib, sizeof(p->attrib), "in-window: falhou em %s (rip=fn+0x%llX)",
                         pf.text, pf.rip - fn);
            } else if (prov_addr || prov_reg) {
                p->status = 1;
                snprintf(p->attrib, sizeof(p->attrib), "provenance: %s consumiu o veneno (rip fora da janela, +0x%llX)",
                         prov_addr ? "acesso" : "registrador", pf.rip - fn);
            } else {
                p->status = -1;
                snprintf(p->attrib, sizeof(p->attrib), "downstream: %s addr=0x%llX (nao atribuivel a +0x%X)",
                         pf.text, eff, off);
            }
        }
        if (p->status == 1) out->n_derived_offsets++;
        printf("MEASURE afi probe +0x%X poison=0x%llX faulted=%d rip=0x%llX addr=0x%llX status=%d %s\n",
               off, poison, p->faulted, p->rip, p->addr, p->status, p->attrib);
        k++;
        if (!afi_alive(e)) {
            out->target_dead = 1;
            snprintf(out->status, sizeof(out->status),
                     "alvo morreu na sonda +0x%X (%d offsets derivados preservados)", off, out->n_derived_offsets);
            break;
        }
    }
    if (out->target_dead) {
        out->stack_intact = -1;                   // morto: não há top para comparar, e não é "alterado"
    } else if (afi_rpm(e->hp, L + 0x68, &out->top_after, 8)) {
        out->stack_intact = (out->top_after == out->top_before) ? 1 : 0;
    } else {
        out->stack_intact = -1;
    }
    out->derived = out->n_derived_offsets > 0;
    if (!out->target_dead) {
        snprintf(out->status, sizeof(out->status),
                 "isolamento: %d offset(s) atribuido(s) em %d sonda(s), top %s",
                 out->n_derived_offsets, out->n_probe, out->stack_intact ? "intacto" : "ALTERADO");
    }
    out->ms = GetTickCount64() - t0;
    printf("MEASURE afi isolate: offsets=%d sondas=%d iteracoes=%d top=0x%llX->0x%llX %llu ms status=\"%s\"\n",
           out->n_derived_offsets, out->n_probe, out->iterations, out->top_before, out->top_after,
           out->ms, out->status);
    return out->derived && !out->target_dead;
}