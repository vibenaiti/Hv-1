// hvscan4.c — scanner CALIBRADO BIDIRECIONAL (ORDEM v1.65), sem delta suposto.
// Para cada qword q no buffer: para cada delta plausivel (q - va) em D, o candidato p = va; procura
// p em [q-0x800, q+0x800] (ANTES e DEPOIS) e registra (delta, posicao do back-pointer) em histograma.
// Nada de 0x90 como constante: D e' uma lista de deltas alinhados; o resultado e' a distribuicao.
// Le por ReadProcessMemory(self) com buffer na PAGINA (nao na pilha).
typedef unsigned long long u64;
typedef unsigned long u32;

typedef struct {
    void *BaseAddress; void *AllocationBase; u32 AllocationProtect;
    unsigned short PartitionId, Alignment; u64 RegionSize; u32 State, Protect, Type;
} MBI;

#define NDELTA 8
#define NPOS   32

typedef struct {
    void *pVirtualQuery;       // 0x000
    void *pReadProcessMemory;  // 0x008
    u64 hSelf;                 // 0x010
    u64 cursor;                // 0x018
    u64 budget;                // 0x020
    u64 done;                  // 0x028
    u64 scans;                 // 0x030
    u64 ncand;                 // 0x038
    u64 hist_delta[NDELTA];    // 0x040  deltas: 0x60,0x80,0x88,0x90,0x98,0xA0,0xA8,0xB0
    u64 hist_pos[NPOS];        // 0x080  posicao do back-pointer: (bp - q + 0x800) / 0x100
    u64 cand[32];              // 0x180  candidatos (p)
    u64 last_base, last_size, last_state, last_protect;  // 0x280
    u64 bytes_read;            // 0x2A0
    u64 buf;                   // 0x2A8
    u64 buflen;                // 0x2B0
} CTX;

static const u64 DELTAS[NDELTA] = {0x60, 0x80, 0x88, 0x90, 0x98, 0xA0, 0xA8, 0xB0};

static int readable(u32 state, u32 protect) {
    if (state != 0x1000) return 0;
    if (protect & 0x101) return 0;
    if (!(protect & 0x66)) return 0;
    return 1;
}

static int rpm8(CTX *c, u64 va, u64 *out) {
    u64 n = 0;
    return (int)((int(*)(u64, void *, void *, u64, u64 *))c->pReadProcessMemory)(
        c->hSelf, (void *)va, out, 8, &n) && n == 8;
}

__declspec(dllexport) u64 HvScan4(CTX *c) {
    unsigned char *buf = (unsigned char *)c->buf;
    u64 cap = c->buflen;
    u64 used = 0;
    if (c->done || !buf || cap < 512) return c->ncand;
    while (used < c->budget) {
        MBI m;
        u64 got = ((u64(*)(void *, MBI *, u64))c->pVirtualQuery)((void *)c->cursor, &m, sizeof m);
        if (!got) {
            c->cursor += 0x1000; used += 0x1000;
            if (c->cursor >= 0x7FFFFFFFFFFFULL) { c->done = 1; break; }
            continue;
        }
        u64 base = (u64)m.BaseAddress, size = m.RegionSize;
        c->last_base = base; c->last_size = size; c->last_state = m.State; c->last_protect = m.Protect;
        if (!size) { c->cursor = base + 0x1000; continue; }
        if (!readable(m.State, m.Protect)) {
            c->cursor = base + size;
            if (c->cursor >= 0x7FFFFFFFFFFFULL) { c->done = 1; break; }
            continue;
        }
        u64 end = base + size;
        u64 p = c->cursor < base ? base : c->cursor;
        while (p < end && used < c->budget) {
            u64 want = end - p; if (want > cap) want = cap;
            u64 nread = 0;
            int ok = (int)((int(*)(u64, void *, void *, u64, u64 *))c->pReadProcessMemory)(
                c->hSelf, (void *)p, buf, want, &nread);
            if (!ok || !nread) { p += 0x1000; used += 0x1000; continue; }
            c->bytes_read += nread;
            u64 i, d;
            for (i = 0; i + 8 <= nread; i += 8) {
                u64 q = *(volatile u64 *)(buf + i);
                u64 va = p + i;
                for (d = 0; d < NDELTA; d++) {
                    if (q != va + DELTAS[d]) continue;
                    /* candidato: q = p + delta com p = va. Procura p em [q-0x800, q+0x800]. */
                    u64 w;
                    int found = 0;
                    for (w = 0; w < 0x1000 && !found; w += 8) {
                        u64 probe = 0;
                        u64 addr = q - 0x800 + w;
                        if (!rpm8(c, addr, &probe)) continue;
                        if (probe == va) {
                            u64 pos = (addr - q + 0x800) >> 8;   // bucket de 0x100
                            if (pos < NPOS) c->hist_pos[pos]++;
                            c->hist_delta[d]++;
                            if (c->ncand < 32) c->cand[c->ncand] = va;
                            c->ncand++;
                            found = 1;
                        }
                    }
                }
            }
            p += want; used += want;
        }
        c->cursor = p;
        if (p >= end) {
            c->cursor = end;
            if (c->cursor >= 0x7FFFFFFFFFFFULL) { c->done = 1; break; }
        }
    }
    c->scans++;
    return c->ncand;
}