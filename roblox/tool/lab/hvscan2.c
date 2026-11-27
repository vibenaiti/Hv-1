// hvscan2.c — varredura IN-PROCESS do lua_State, a prova de excecao (E2.2b).
// Nao le memoria por deref: usa ReadProcessMemory(self) — pagina ruim devolve erro, nao derruba o alvo.
// VirtualQuery e ReadProcessMemory vem por ponteiro no contexto (sem imports, sem CRT, sem globais).
typedef unsigned long long u64;
typedef unsigned long u32;

typedef struct {
    void *BaseAddress; void *AllocationBase; u32 AllocationProtect;
    unsigned short PartitionId, Alignment; u64 RegionSize; u32 State, Protect, Type;
} MBI;

typedef struct {
    void *pVirtualQuery;       // 0x00 kernel32!VirtualQuery
    void *pReadProcessMemory;  // 0x08 kernel32!ReadProcessMemory
    u64 hSelf;                 // 0x10 pseudo-handle do proprio processo
    u64 cursor;                // 0x18
    u64 budget;                // 0x20 bytes por chamada
    u64 done;                  // 0x28
    u64 scans;                 // 0x30
    u64 ncand;                 // 0x38
    u64 hist[8];               // 0x40
    u64 cand[64];              // 0x80
    u64 last_base, last_size, last_state, last_protect;  // 0x280
    u64 bytes_read;            // 0x2A0
} CTX;

static int readable(u32 state, u32 protect) {
    if (state != 0x1000) return 0;
    if (protect & 0x101) return 0;      // NOACCESS ou PAGE_GUARD
    if (!(protect & 0x66)) return 0;    // precisa READ
    return 1;
}

__declspec(dllexport) u64 HvScan(CTX *c) {
    unsigned char buf[4096];
    u64 used = 0;
    if (c->done) return c->ncand;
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
            u64 want = end - p; if (want > 4096) want = 4096;
            u64 nread = 0;
            int ok = (int)((int(*)(u64, void *, void *, u64, u64 *))c->pReadProcessMemory)(
                c->hSelf, (void *)p, buf, want, &nread);
            if (!ok || !nread) { p += 0x1000; used += 0x1000; continue; }
            c->bytes_read += nread;
            u64 i;
            for (i = 0; i + 8 <= nread; i += 8) {
                u64 q = *(volatile u64 *)(buf + i);
                u64 va = p + i;
                if (q == va + 0x90) {
                    u64 k;
                    for (k = 0; k < 0x400; k += 8) {
                        u64 probe = 0, g = 0;
                        if (!((int(*)(u64, void *, void *, u64, u64 *))c->pReadProcessMemory)(
                                c->hSelf, (void *)(q + k), &probe, 8, &g)) break;
                        if (probe == va) {
                            if ((k >> 3) < 8) c->hist[k >> 3]++;
                            if (c->ncand < 64) c->cand[c->ncand] = va;
                            c->ncand++;
                            break;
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