// bootstrap_waiter.cpp — ver bootstrap_waiter.h.
#include "bootstrap_waiter.h"
#include <tlhelp32.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int bw_rd(HANDLE hp, unsigned long long va, void* b, size_t n) {
    SIZE_T g = 0;
    return ReadProcessMemory(hp, (void*)(ULONG_PTR)va, b, n, &g) && g == n;
}
static unsigned long long bw_rq(HANDLE hp, unsigned long long va) {
    unsigned long long v = 0; if (!bw_rd(hp, va, &v, 8)) return 0; return v;
}
static int bw_rb(HANDLE hp, unsigned long long va) {
    unsigned char b = 0; if (!bw_rd(hp, va, &b, 1)) return -1; return b;
}

// string ASCII imprimível terminada em NUL, começando em va
static int bw_ascii(HANDLE hp, unsigned long long va, char* out, size_t cap) {
    unsigned char b[32];
    if (!bw_rd(hp, va, b, sizeof(b))) return 0;
    size_t i = 0;
    for (; i + 1 < sizeof(b) && i + 1 < cap; i++) {
        if (b[i] == 0) break;
        if (b[i] < 0x20 || b[i] > 0x7E) { out[0] = 0; return 0; }
        out[i] = (char)b[i];
    }
    out[i] = 0;
    return i >= 4;
}

// vtable na IMAGEM do módulo com >=4 entradas também na imagem: é a regra do tobject_mapper.
// É o que separa "instância viva" de "dado de reflexão" (o cliente tem a string "DataModel" no
// banco de nomes de classe, e um byte 8 com ponteiro para ela é facilimo de casar — medido:
// 93.010 candidatos no cliente vivo).
static int bw_vtable_in_image(DWORD pid, const char* module, unsigned long long obj,
                              unsigned long long* vt_out) {
    HANDLE hp = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, pid);
    if (!hp) return 0;
    unsigned long long base = 0, bend = 0;
    HANDLE ms = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
    if (ms != INVALID_HANDLE_VALUE) {
        MODULEENTRY32 me; memset(&me, 0, sizeof(me)); me.dwSize = sizeof(me);
        if (Module32First(ms, &me)) do {
            if (!_stricmp(me.szModule, module)) {
                base = (unsigned long long)(ULONG_PTR)me.modBaseAddr;
                bend = base + me.modBaseSize; break;
            }
        } while (Module32Next(ms, &me));
        CloseHandle(ms);
    }
    if (!base) { CloseHandle(hp); return 0; }
    for (unsigned int off = 0; off <= 0x40; off += 8) {
        unsigned long long vt = 0;
        if (!bw_rd(hp, obj + off, &vt, 8)) continue;
        if (vt < base || vt >= bend) continue;
        unsigned long long ent[8] = {0};
        if (!bw_rd(hp, vt, ent, sizeof(ent))) continue;
        int inimg = 0;
        for (int i = 0; i < 8; i++) if (ent[i] >= base && ent[i] < bend) inimg++;
        if (inimg >= 4) { if (vt_out) *vt_out = vt; CloseHandle(hp); return 1; }
    }
    CloseHandle(hp);
    return 0;
}

// via 2: objeto com tag tt=8 cujo campo (0x08..0x60) aponta para "Game" ou "DataModel" E cuja
// vtable está na imagem do módulo. Teto de tempo: para quando budget_ms estoura e reporta o que viu.
static int bw_scan_tobject(DWORD pid, const char* module, unsigned long long budget_ms,
                           unsigned long long* out_va, char* name, size_t cap,
                           long long* cand_out, long long* name_hits_out) {
    (void)module;
    HANDLE hp = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, pid);
    if (!hp) return 0;
    unsigned long long t0 = GetTickCount64();
    const size_t CH = 2u << 20;
    unsigned char* buf = (unsigned char*)malloc(CH + 64);
    if (!buf) { CloseHandle(hp); return 0; }
    unsigned long long addr = 0x10000;
    int found = 0;
    long long cand = 0, name_hits = 0;
    while (addr < 0x7FFFFFFE0000ULL && !found) {
        if (GetTickCount64() - t0 > budget_ms) break;
        MEMORY_BASIC_INFORMATION mbi; memset(&mbi, 0, sizeof(mbi));
        if (!VirtualQueryEx(hp, (void*)(ULONG_PTR)addr, &mbi, sizeof(mbi))) break;
        unsigned long long rlo = (unsigned long long)(ULONG_PTR)mbi.BaseAddress;
        unsigned long long rhi = rlo + mbi.RegionSize;
        DWORD pr = mbi.Protect & 0xFF;
        int ok = mbi.State == MEM_COMMIT && !(mbi.Protect & PAGE_GUARD) && mbi.Type != MEM_IMAGE &&
                 (pr == PAGE_READWRITE || pr == PAGE_EXECUTE_READWRITE);
        if (ok && mbi.RegionSize >= 0x1000) {
            for (unsigned long long off = 0; off < mbi.RegionSize && !found; ) {
                size_t want = (size_t)((mbi.RegionSize - off) < CH ? (mbi.RegionSize - off) : CH);
                SIZE_T got = 0;
                if (!ReadProcessMemory(hp, (void*)(ULONG_PTR)(rlo + off), buf, want, &got) || !got) break;
                for (size_t i = 0; i + 0x68 <= got && !found; i += 8) {
                    if (buf[i] != 8) continue;                 // tt=8 = userdata/TObject
                    cand++;
                    unsigned long long o = rlo + off + i;
                    for (size_t f = 0x08; f <= 0x60; f += 8) {
                        unsigned long long p = 0; memcpy(&p, buf + i + f, 8);
                        if (p < 0x10000) continue;
                        char nm[32];
                        if (!bw_ascii(hp, p, nm, sizeof(nm))) continue;
                        if (strcmp(nm, "Game") && strcmp(nm, "DataModel")) continue;
                        name_hits++;
                        if (!bw_vtable_in_image(pid, module, o, NULL)) continue;   // reflexão != instância
                        snprintf(name, cap, "%s", nm);
                        *out_va = o;
                        found = 1;
                        break;
                    }
                }
                off += got;
                if (got < want) break;
            }
        }
        addr = rhi;
    }
    if (cand_out) *cand_out = cand;
    if (name_hits_out) *name_hits_out = name_hits;
    printf("MEASURE bw: varredura TObject candidatos=%lld nome_casa=%lld validados=%d %llu ms\n",
           cand, name_hits, found, GetTickCount64() - t0);
    free(buf);
    CloseHandle(hp);
    return found;
}

int bw_dm_present(DWORD pid, const char* module, unsigned long long budget_ms,
                  unsigned long long* gt_out, unsigned long long* state_out,
                  int* gt_ok, GtReport* gtrep, char* how, size_t cap) {
    if (gt_out) *gt_out = 0;
    if (state_out) *state_out = 0;
    if (gt_ok) *gt_ok = 0;
    if (how && cap) how[0] = 0;

    // via 1: cadeia do gt + chave "game" do tipo userdata (o DataModel no ambiente global)
    GtReport g; memset(&g, 0, sizeof(g));
    GtReport* gr = gtrep ? gtrep : &g;
    if (gt_reconstruct(pid, module, gr)) {
        if (gt_out) *gt_out = gr->gt;
        if (state_out) *state_out = gr->state;
        if (gt_ok) *gt_ok = 1;
        for (int i = 0; i < gr->keys_found; i++) {
            if (strcmp(gr->key[i].name, "game")) continue;
            if (gr->key[i].tt == 8 && gr->key[i].value) {
                if (how) snprintf(how, cap, "gt_chain_game_tt8");
                return 1;
            }
        }
        // gt existe mas sem "game" tt=8: ambiente em construção — a varredura decide
        if (how) snprintf(how, cap, "gt_sem_game");
    } else if (how) snprintf(how, cap, "gt_falhou");

    // via 2: varredura de TObject (com validação de vtable) e teto de tempo
    unsigned long long objs = 0; char nm[32] = {0};
    long long cands = 0, namehits = 0;
    if (bw_scan_tobject(pid, module, budget_ms, &objs, nm, sizeof(nm), &cands, &namehits)) {
        if (how) snprintf(how, cap, "tobject_%s", nm);
        return 1;
    }
    return 0;
}

int bw_wait_dm(DWORD pid, const char* module, unsigned long long timeout_ms,
               unsigned long long poll_ms, unsigned long long* gt_out,
               unsigned long long* state_out, BwReport* out) {
    memset(out, 0, sizeof(*out));
    if (!timeout_ms) timeout_ms = 60000;
    if (!poll_ms) poll_ms = 2000;
    out->timeout_ms = timeout_ms;
    unsigned long long t0 = GetTickCount64();
    unsigned long long budget = 4000;          // teto da varredura TObject por poll
    for (;;) {
        unsigned long long ps = GetTickCount64();
        unsigned long long gt = 0, st = 0; int gok = 0; char how[24] = {0};
        int dm = bw_dm_present(pid, module, budget, &gt, &st, &gok, &out->gtrep, how, sizeof(how));
        unsigned long long ms = GetTickCount64() - ps;
        out->polls++;
        if (out->n_log < BW_MAX_POLL) {
            BwPoll* p = &out->log[out->n_log++];
            p->t_ms = GetTickCount64() - t0; p->ms = ms; p->dm_present = dm;
            snprintf(p->how, sizeof(p->how), "%s", how);
        }
        out->wait_ms = GetTickCount64() - t0;
        printf("MEASURE bw: poll %d dm=%d via=%s (%.0f ms, t=%.0f ms)\n", out->polls, dm,
               how[0] ? how : "-", (double)ms, (double)out->wait_ms);
        if (dm) {
            out->dm_present = 1;
            out->first_hit_ms = out->wait_ms;
            out->gt = gt; out->state = st; out->gt_ok = gok;
            snprintf(out->how, sizeof(out->how), "%s", how);
            if (gt_out) *gt_out = gt;
            if (state_out) *state_out = st;
            snprintf(out->verdict, sizeof(out->verdict),
                     "DM presente apos %d poll(s) em %llu ms (via %s)", out->polls, out->wait_ms, how);
            return 1;
        }
        if (out->wait_ms >= timeout_ms) {
            snprintf(out->error, sizeof(out->error), "ERROR_BOOTSTRAP_TIMEOUT");
            snprintf(out->verdict, sizeof(out->verdict),
                     "DM ausente apos %d poll(s) em %llu ms (teto %llu ms); ultima via=%s",
                     out->polls, out->wait_ms, timeout_ms, how[0] ? how : "-");
            return 0;
        }
        unsigned long long left = timeout_ms - out->wait_ms;
        Sleep((DWORD)((left < poll_ms) ? left : poll_ms));
    }
}