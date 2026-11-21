// hvscan.c — payload de varredura IN-PROCESS do lua_State (E2.2).
// Sem CRT, sem globais, sem imports: VirtualQuery e' chamada indiretamente pelo ponteiro que o
// contexto traz. Respeita PAGE_GUARD (0x100) e NOACCESS (0x01). Le ate' `budget` bytes por chamada e
// guarda o cursor no proprio contexto, para o hook chamar varias vezes sem travar o pump.
typedef unsigned long long u64;
typedef unsigned long u32;

typedef struct {
    void *BaseAddress; void *AllocationBase; u32 AllocationProtect;
    unsigned short PartitionId, Alignment; u64 RegionSize; u32 State, Protect, Type;
} MBI;

typedef struct {
    void *pVirtualQuery;   // kernel32!VirtualQuery do alvo
    u64 cursor;            // onde a varredura esta'
    u64 budget;            // bytes por chamada
    u64 done;              // 1 quando chegou ao fim do espaco
    u64 scans;             // numero de chamadas
    u64 ncand;             // candidatos T1 com back-pointer
    u64 hist[8];           // histograma do offset do back-pointer (k/8)
    u64 cand[64];          // os primeiros candidatos (L)
    u64 last_base, last_size, last_state, last_protect;
} CTX;

__declspec(dllexport) u64 HvScan(CTX *c) {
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
        if (size == 0) { c->cursor = base + 0x1000; if (c->cursor < base) c->done = 1; continue; }
        if (m.State != 0x1000 || (m.Protect & 0x101) || !(m.Protect & 0x66)) {
            c->cursor = base + size;
            if (c->cursor >= 0x7FFFFFFFFFFFULL) { c->done = 1; break; }
            continue;
        }
        u64 end = base + size;
        u64 p = c->cursor < base ? base : c->cursor;
        u64 lim = end;
        while (p + 8 <= lim && used < c->budget) {
            u64 q = *(volatile u64 *)p;
            if (q == p + 0x90) {
                u64 k;
                for (k = 0; k < 0x400; k += 8) {
                    if (*(volatile u64 *)(q + k) == p) {
                        if ((k >> 3) < 8) c->hist[k >> 3]++;
                        if (c->ncand < 64) c->cand[c->ncand] = p;
                        c->ncand++;
                        break;
                    }
                }
            }
            p += 8; used += 8;
        }
        c->cursor = p;
        if (p + 8 > lim) {
            c->cursor = end;
            if (c->cursor >= 0x7FFFFFFFFFFFULL) { c->done = 1; break; }
        }
    }
    c->scans++;
    return c->ncand;
}