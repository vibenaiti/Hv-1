// gt_reconstructor.cpp — ver gt_reconstructor.h.
#include "gt_reconstructor.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// chaves que o ambiente global do Roblox tem de conter (uma delas já prova a tabela)
static const char* GT_KEYS[] = { "typeof", "game", "print", "warn", "Instance", "Workspace", "tick", "task" };
#define GT_NKEYS ((int)(sizeof(GT_KEYS) / sizeof(GT_KEYS[0])))

static int gt_rd(HANDLE hp, unsigned long long va, void* b, size_t n) {
    SIZE_T g = 0;
    return ReadProcessMemory(hp, (void*)(ULONG_PTR)va, b, n, &g) && g == n;
}
static unsigned long long gt_rq(HANDLE hp, unsigned long long va) {
    unsigned long long v = 0; if (!gt_rd(hp, va, &v, 8)) return 0; return v;
}
static int gt_rb(HANDLE hp, unsigned long long va) {
    unsigned char b = 0; if (!gt_rd(hp, va, &b, 1)) return -1; return b;
}

int gt_find_ptrs(DWORD pid, unsigned long long value, unsigned long long lo, unsigned long long hi,
                 unsigned long long* out, int max, unsigned long long* scanned) {
    if (!value) return 0;
    HANDLE hp = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, pid);
    if (!hp) return 0;
    const size_t CH = 4u << 20;
    unsigned char* buf = (unsigned char*)malloc(CH + 16);
    if (!buf) { CloseHandle(hp); return 0; }
    unsigned char pat[8]; memcpy(pat, &value, 8);
    int n = 0;
    unsigned long long addr = lo ? lo : 0x10000;
    unsigned long long end = hi ? hi : 0x7FFFFFFE0000ULL;
    while (addr < end) {
        MEMORY_BASIC_INFORMATION mbi; memset(&mbi, 0, sizeof(mbi));
        if (!VirtualQueryEx(hp, (void*)(ULONG_PTR)addr, &mbi, sizeof(mbi))) break;
        unsigned long long rlo = (unsigned long long)(ULONG_PTR)mbi.BaseAddress;
        unsigned long long rhi = rlo + mbi.RegionSize;
        if (rhi <= addr) break;
        if (rlo < end && rhi > (lo ? lo : 0)) {
            DWORD pr = mbi.Protect & 0xFF;
            int ok = mbi.State == MEM_COMMIT && !(mbi.Protect & PAGE_GUARD) &&
                     (pr == PAGE_READWRITE || pr == PAGE_EXECUTE_READWRITE || pr == PAGE_READONLY ||
                      pr == PAGE_WRITECOPY || pr == PAGE_EXECUTE_READ);
            if (ok && mbi.RegionSize >= 0x1000) {
                unsigned long long from = rlo > addr ? rlo : addr;
                for (unsigned long long off = from - rlo; off < mbi.RegionSize; ) {
                    size_t want = (size_t)((mbi.RegionSize - off) < CH ? (mbi.RegionSize - off) : CH);
                    SIZE_T got = 0;
                    if (!ReadProcessMemory(hp, (void*)(ULONG_PTR)(rlo + off), buf, want, &got) || !got) break;
                    if (scanned) *scanned += got;
                    for (size_t i = 0; i + 8 <= got; i++) {
                        if (buf[i] != pat[0]) continue;
                        if (memcmp(buf + i, pat, 8)) continue;
                        unsigned long long a = rlo + off + i;
                        if (a & 7) continue;
                        if (n < max) out[n] = a;
                        n++;
                    }
                    off += got;
                    if (got < want) break;
                }
            }
        }
        addr = rhi;
    }
    free(buf);
    CloseHandle(hp);
    return n;
}

// varre os nós da tabela e devolve até GT_MAX_KEYS chaves (nome, tt, valor)
static int gt_read_keys(HANDLE hp, unsigned long long gt, int lsize, unsigned int node_off,
                        GtKey* keys, int maxk) {
    if (lsize < 1 || lsize > 20) return 0;
    unsigned long long node = gt_rq(hp, gt + node_off);
    if (!node) return 0;
    size_t n = (size_t)1 << lsize;
    if (n > 65536) return 0;
    int found = 0;
    for (size_t i = 0; i < n && found < maxk; i++) {
        unsigned char nd[0x20];
        if (!gt_rd(hp, node + i * 0x20, nd, sizeof(nd))) continue;
        int ktt = 0; memcpy(&ktt, nd + 0x10 + 0x0C, 4);
        unsigned long long kp = 0; memcpy(&kp, nd + 0x10, 8);
        if (ktt != 5 || !kp) continue;
        // TString: comprimento e dados (layouts medidos pelo content_anchor_scanner)
        unsigned int len = 0;
        if (!gt_rd(hp, kp + 0x14, &len, 4)) continue;
        if (len == 0 || len > 23) continue;
        char name[24];
        if (!gt_rd(hp, kp + 0x18, name, len)) continue;
        name[len] = 0;
        int is_print = 1;
        for (unsigned k = 0; k < len; k++)
            if ((unsigned char)name[k] < 0x20 || (unsigned char)name[k] > 0x7E) is_print = 0;
        if (!is_print) continue;
        int vtt = 0; unsigned long long vp = 0;
        memcpy(&vp, nd, 8); memcpy(&vtt, nd + 0x0C, 4);
        snprintf(keys[found].name, sizeof(keys[found].name), "%s", name);
        keys[found].tt = vtt; keys[found].value = vp;
        found++;
    }
    return found;
}

int gt_reconstruct(DWORD pid, const char* module, GtReport* out) {
    memset(out, 0, sizeof(*out));
    (void)module;
    unsigned long long t0 = GetTickCount64();
    HANDLE hp = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, pid);
    if (!hp) {
        snprintf(out->error, sizeof(out->error), "ERROR_NO_VALID_GT");
        snprintf(out->verdict, sizeof(out->verdict), "OpenProcess err=%lu", GetLastError());
        out->ms = GetTickCount64() - t0; return 0;
    }

    // ---- 1. âncora de conteúdo: TString "typeof"
    unsigned long long t_anchor = GetTickCount64();
    if (!ca_scan(pid, "typeof", &out->ca)) {
        snprintf(out->error, sizeof(out->error), "ERROR_NO_VALID_GT");
        snprintf(out->verdict, sizeof(out->verdict), "ancora de conteudo \"typeof\" nao encontrada (%s)",
                 out->ca.verdict);
        out->scanned += out->ca.scanned; out->ms = GetTickCount64() - t0;
        CloseHandle(hp); return 0;
    }
    out->scanned += out->ca.scanned;
    // layout vencedor = o de maior casamento
    int best = 0;
    for (int L = 0; L < out->ca.n_layout; L++)
        if (out->ca.lay[L].matches > out->ca.lay[best].matches) best = L;
    out->anchor_layout = best;
    // escolhe um TString cujo layout funcione de fato
    unsigned long long ts = 0, tdata = 0;
    for (int i = 0; i < out->ca.n_anchor; i++) {
        if (out->ca.a[i].layout != best) continue;
        if (!ca_check_tstring(hp, out->ca.a[i].ts, &out->ca.lay[best], "typeof")) continue;
        ts = out->ca.a[i].ts; tdata = out->ca.a[i].data; break;
    }
    if (!ts) {
        snprintf(out->error, sizeof(out->error), "ERROR_NO_VALID_GT");
        snprintf(out->verdict, sizeof(out->verdict), "TString \"typeof\" nao re-validou com o layout vencedor");
        out->ms = GetTickCount64() - t0; CloseHandle(hp); return 0;
    }
    out->anchor_ts = ts; out->anchor_data = tdata;
    out->ms_anchor = GetTickCount64() - t_anchor;
    unsigned long long t_nav = GetTickCount64();

    // ESCOPO RESTRITO: janela de ±4 MB em volta da âncora, recortada pela região dela. A tabela
    // global, o vetor de nós e o estado ficam ao lado dos TStrings no mesmo heap (medido no alvo de
    // controle: tudo dentro de 0x4000). Se algum elo não aparecer aqui, cai para a varredura
    // global e o método passa a GLOBAL — registrado no laudo.
    MEMORY_BASIC_INFORMATION mbi; memset(&mbi, 0, sizeof(mbi));
    unsigned long long rlo = 0x10000, rhi = 0x7FFFFFFE0000ULL;
    if (VirtualQueryEx(hp, (void*)(ULONG_PTR)ts, &mbi, sizeof(mbi))) {
        rlo = (unsigned long long)(ULONG_PTR)mbi.BaseAddress;
        rhi = rlo + mbi.RegionSize;
        snprintf(out->maps_path, sizeof(out->maps_path), "regiao 0x%llX+0x%llX",
                 rlo, (unsigned long long)mbi.RegionSize);
    } else snprintf(out->maps_path, sizeof(out->maps_path), "regiao desconhecida");
    const unsigned long long WIN = 4ULL << 20;
    out->window_lo = (ts > WIN && ts - WIN > rlo) ? ts - WIN : rlo;
    out->window_hi = (ts + WIN < rhi) ? ts + WIN : rhi;
    out->scope_lo = out->window_lo; out->scope_hi = out->window_hi; out->scope_region = 1;
    out->method = 1; snprintf(out->method_name, sizeof(out->method_name), "RESTRICTED");
    printf("MEASURE gt: janela restrita 0x%llX..0x%llX (%.1f MB) na regiao %s\n",
           out->window_lo, out->window_hi, (double)(out->window_hi - out->window_lo) / 1048576.0,
           out->maps_path);

    // ---- 2. quem referencia o TString: TValue de chave (tt==5 em +0x0C) -> nó
    static unsigned long long refs[GT_MAX_REF];
    unsigned long long dummy = 0;
    int nref = gt_find_ptrs(pid, ts, out->window_lo, out->window_hi, refs, GT_MAX_REF, &dummy);
    if (nref == 0) {
        out->window_used = 0;
        snprintf(out->method_name, sizeof(out->method_name), "GLOBAL");
        out->method = 2;
        nref = gt_find_ptrs(pid, ts, 0, 0, refs, GT_MAX_REF, &out->scanned);
    }
    out->key_refs = nref;
    printf("MEASURE gt: referencias ao TString=\"typeof\" -> %d (escopo=%s)\n", nref,
           out->scope_region ? out->maps_path : "global");

    int node_found = 0;
    for (int i = 0; i < nref && i < GT_MAX_REF && !node_found; i++) {
        unsigned long long a = refs[i];
        unsigned char tv[16];
        if (!gt_rd(hp, a, tv, sizeof(tv))) continue;
        int tt = 0; memcpy(&tt, tv + 0x0C, 4);
        if (tt != 5) continue;                       // TValue de string
        // ---- 3. nó: este TValue é a CHAVE -> está em node+0x10; caminha para trás
        unsigned long long node = a - 0x10;
        unsigned long long start = node;
        int slots = 1;
        for (int k = 0; k < 64; k++) {
            unsigned long long prev = start - 0x20;
            if (prev < 0x10000) break;
            unsigned char p[0x20];
            if (!gt_rd(hp, prev, p, sizeof(p))) break;
            int ktt = 0; memcpy(&ktt, p + 0x0C, 4);
            int vtt = 0; memcpy(&vtt, p + 0x10 + 0x0C, 4);
            if ((ktt < 0 || ktt > 12) && (vtt < 0 || vtt > 12)) break;
            if (!ktt || ktt > 12) break;
            start = prev; slots++;
        }
        out->node_start = start;
        out->node_slots = slots;
        node_found = 1;
        printf("MEASURE gt: no da chave em 0x%llX -> vetor começa em 0x%llX (%d slots)\n", node, start, slots);
    }
    if (!node_found) {
        snprintf(out->error, sizeof(out->error), "ERROR_NO_VALID_GT");
        snprintf(out->verdict, sizeof(out->verdict),
                 "TString \"typeof\" achado (0x%llX) mas nenhum TValue de chave o referencia (%d referencias)",
                 ts, nref);
        out->ms = GetTickCount64() - t0; CloseHandle(hp); return 0;
    }

    // ---- 4. tabela: campo `node` aponta para o vetor; o objeto cujo byte é 6 (tt=table) é o gt
    static unsigned long long tref[GT_MAX_REF];
    unsigned long long sc2 = 0;
    int ntref = gt_find_ptrs(pid, out->node_start, out->window_lo, out->window_hi, tref, GT_MAX_REF, &sc2);
    if (ntref == 0) {
        out->window_used = 0;
        snprintf(out->method_name, sizeof(out->method_name), "GLOBAL");
        out->method = 2;
        sc2 = 0;
        ntref = gt_find_ptrs(pid, out->node_start, 0, 0, tref, GT_MAX_REF, &sc2);
    }
    out->scanned += sc2;
    printf("MEASURE gt: referencias ao vetor de nos 0x%llX -> %d\n", out->node_start, ntref);
    int gt_ok = 0;
    for (int i = 0; i < ntref && i < GT_MAX_REF && !gt_ok; i++) {
        unsigned long long fld = tref[i];
        for (unsigned int off = 0; off <= 0x80 && !gt_ok; off += 8) {
            if (fld < off) continue;
            unsigned long long t = fld - off;
            int tt = gt_rb(hp, t);
            if (tt != 6) continue;
            int lsz = gt_rb(hp, t + 0x05);
            if (lsz < 1 || lsz > 20) continue;
            if (((size_t)1 << lsz) < (size_t)out->node_slots) continue;
            GtKey keys[GT_MAX_KEYS]; memset(keys, 0, sizeof(keys));
            int nk = gt_read_keys(hp, t, lsz, off, keys, GT_MAX_KEYS);
            int has_typeof = 0;
            for (int k = 0; k < nk; k++) if (!strcmp(keys[k].name, "typeof")) has_typeof = 1;
            if (!has_typeof) continue;
            out->gt = t; out->gt_tt_off = 0; out->gt_lsize_off = 0x05; out->gt_node_off = off;
            out->gt_lsizenode = lsz; out->keys_found = nk;
            memcpy(out->key, keys, sizeof(GtKey) * (size_t)nk);
            out->has_typeof = 1;
            for (int k = 0; k < nk; k++) if (!strcmp(keys[k].name, "game")) { out->has_game = 1; break; }
            gt_ok = 1;
            printf("MEASURE gt: TABELA GLOBAL 0x%llX (tt+0x%X=6, lsizenode+0x%X=%d, node+0x%X) chaves=%d\n",
                   t, out->gt_tt_off, out->gt_lsize_off, lsz, off, nk);
        }
    }
    if (!gt_ok) {
        snprintf(out->error, sizeof(out->error), "ERROR_NO_VALID_GT");
        snprintf(out->verdict, sizeof(out->verdict),
                 "vetor de nos 0x%llX nao teve tabela valida entre %d referencias (nenhuma com chave \"typeof\")",
                 out->node_start, ntref);
        out->ms = GetTickCount64() - t0; CloseHandle(hp); return 0;
    }

    // ---- 5. lua_State: campo que aponta para o gt, validado por impressão digital da pilha
    static unsigned long long gref[GT_MAX_REF];
    unsigned long long sc3 = 0;
    int ngref = gt_find_ptrs(pid, out->gt, out->window_lo, out->window_hi, gref, GT_MAX_REF, &sc3);
    if (ngref == 0) {
        out->window_used = 0;
        snprintf(out->method_name, sizeof(out->method_name), "GLOBAL");
        out->method = 2;
        sc3 = 0;
        ngref = gt_find_ptrs(pid, out->gt, 0, 0, gref, GT_MAX_REF, &sc3);
    }
    if (out->method == 1) out->window_used = 1;
    out->scanned += sc3;
    printf("MEASURE gt: referencias ao gt 0x%llX -> %d (escopo=%s)\n", out->gt, ngref, out->maps_path);
    int cands = 0;
    for (int i = 0; i < ngref && i < GT_MAX_REF; i++) {
        unsigned long long ga = gref[i];
        for (unsigned int off = 0x40; off <= 0xB0; off += 8) {
            if (ga < off) continue;
            unsigned long long L = ga - off;
            int tt = gt_rb(hp, L);
            if (tt < 9 || tt > 12) continue;         // também 8? fica fora: 8 = userdata
            if ((L & 7)) continue;
            // impressão digital da pilha: dois ponteiros (a,b) com 0 < b-a <= 0x40000, múltiplo de
            // 16, legíveis, e 4 TValues seguidos com tt em 0..12 em +0x0C
            unsigned char head[0x100];
            if (!gt_rd(hp, L, head, sizeof(head))) continue;
            // impressão digital da pilha: qualquer ponteiro em L[0..0x100] que aponte para memória
            // legível contendo >=3 TValues seguidos com tt em 0..12 (top/stack_last reais e o
            // top da VM sintética do alvo de controle passam por aqui — medido nos dois)
            int stack_ok = 0;
            unsigned long long a = 0, b = 0;
            for (int x = 0; x < 0x100 && !stack_ok; x += 8) {
                unsigned long long q = 0; memcpy(&q, head + x, 8);
                if (q < 0x10000) continue;
                unsigned char slots[0x40];
                if (!gt_rd(hp, q, slots, sizeof(slots))) continue;
                int good = 0;
                for (int s = 0; s < 4; s++) {
                    int stt = 0; memcpy(&stt, slots + s * 16 + 0x0C, 4);
                    if (stt >= 0 && stt <= 12) good++;
                }
                if (good >= 3) { stack_ok = 1; a = q; }
            }
            // par (a,b) quando existir (estado real tem top e stack_last na mesma janela)
            for (int x = 0; x < 0x100 && stack_ok && !b; x += 8) {
                unsigned long long q = 0; memcpy(&q, head + x, 8);
                if (q <= a || (q - a) > 0x40000 || ((q - a) & 0xF)) continue;
                b = q;
            }
            cands++;
            if (stack_ok && !out->state) {
                out->state = L; out->state_gt_off = off; out->state_tt_value = tt;
                out->state_stack_ok = 1;
                printf("MEASURE gt: lua_State 0x%llX (tt=%d no offset 0, gt no offset 0x%X, pilha 0x%llX..0x%llX)\n",
                       L, tt, off, a, b);
            }
        }
    }
    out->state_candidates = cands;

    snprintf(out->verdict, sizeof(out->verdict),
             "anchor_ts=0x%llX (layout data+0x%X len+0x%X) refs=%d nodes_0x%llX[%d] gt=0x%llX "
             "(node+0x%X, lsize=%d) chaves=%d typeof=%d game=%d state=0x%llX(gt+0x%X) cands=%d pilha=%d",
             ts, out->ca.lay[best].data_off, out->ca.lay[best].len_off, nref, out->node_start,
             out->node_slots, out->gt, out->gt_node_off, out->gt_lsizenode, out->keys_found,
             out->has_typeof, out->has_game, out->state, out->state_gt_off, cands, out->state_stack_ok);
    out->ms_nav = GetTickCount64() - t_nav;
    out->ms = GetTickCount64() - t0;
    printf("MEASURE gt: metodo=%s ancoragem=%llu ms navegacao=%llu ms (janela %s)\n",
           out->method_name, out->ms_anchor, out->ms_nav, out->window_used ? "usada" : "insuficiente");
    printf("MEASURE gt: REconstructed gt=0x%llX state=0x%llX %llu ms varridos=%llu B\n",
           out->gt, out->state, out->ms, out->scanned);
    printf("MEASURE gt: veredito \"%s\"\n", out->verdict);
    CloseHandle(hp);
    return 1;
}