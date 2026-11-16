// content_anchor_scanner.cpp — ver content_anchor_scanner.h.
#include "content_anchor_scanner.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// candidatos de layout: (offset dos dados, offset do len, len é dword?, offset da tag, tag esperada)
// 8 layouts testados: u32 ou u64 para o comprimento, dados em 4 posicoes (o layout da 0.747 e' o
// primeiro; os outros existem para MEDIR em vez de assumir numa build diferente)
#define CA_NLAYOUT ((int)(sizeof(LAYOUTS) / sizeof(LAYOUTS[0])))

static const CaLayout LAYOUTS[] = {
    { 0x18, 0x14, 1, 0x00, 5, 0 },
    { 0x18, 0x10, 0, 0x00, 5, 0 },   // len u64 em +0x10
    { 0x20, 0x18, 0, 0x00, 5, 0 },
    { 0x10, 0x0C, 1, 0x00, 5, 0 },
    { 0x14, 0x10, 1, 0x00, 5, 0 },
    { 0x18, 0x08, 0, 0x00, 5, 0 },
    { 0x20, 0x14, 0, 0x00, 5, 0 },
    { 0x0C, 0x08, 1, 0x00, 5, 0 },
};

static int ca_rd(HANDLE hp, unsigned long long va, void* b, size_t n) {
    SIZE_T g = 0;
    return ReadProcessMemory(hp, (void*)(ULONG_PTR)va, b, n, &g) && g == n;
}

int ca_check_tstring(HANDLE hp, unsigned long long ts, const CaLayout* lay, const char* needle) {
    unsigned char b[0x40];
    if (!ca_rd(hp, ts, b, sizeof(b))) return 0;
    if (b[lay->tt_off] != (unsigned char)lay->tt_value) return 0;
    unsigned long long len = 0;
    memcpy(&len, b + lay->len_off, lay->len_is_dword ? 4 : 8);
    if (len != strlen(needle)) return 0;
    char data[64];
    if (!ca_rd(hp, ts + lay->data_off, data, (size_t)len)) return 0;
    return memcmp(data, needle, (size_t)len) == 0;
}

int ca_scan(DWORD pid, const char* needle, CaReport* out) {
    memset(out, 0, sizeof(*out));
    out->needle = needle;
    unsigned long long t0 = GetTickCount64();
    size_t nl = strlen(needle);
    if (nl == 0 || nl > 32) { snprintf(out->verdict, sizeof(out->verdict), "needle invalida"); return 0; }
    HANDLE hp = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, pid);
    if (!hp) { snprintf(out->verdict, sizeof(out->verdict), "OpenProcess err=%lu", GetLastError()); return 0; }
    for (int i = 0; i < CA_NLAYOUT && i < CA_MAX_LAYOUT; i++) out->lay[i] = LAYOUTS[i];
    out->n_layout = CA_NLAYOUT < CA_MAX_LAYOUT ? CA_NLAYOUT : CA_MAX_LAYOUT;

    const size_t CH = 4u << 20;
    unsigned char* buf = (unsigned char*)malloc(CH + 64);
    if (!buf) { CloseHandle(hp); return 0; }
    unsigned long long addr = 0x10000;
    long long checks = 0;
    while (addr < 0x7FFFFFFE0000ULL) {
        MEMORY_BASIC_INFORMATION mbi; memset(&mbi, 0, sizeof(mbi));
        if (!VirtualQueryEx(hp, (void*)(ULONG_PTR)addr, &mbi, sizeof(mbi))) break;
        unsigned long long rlo = (unsigned long long)(ULONG_PTR)mbi.BaseAddress;
        unsigned long long rhi = rlo + mbi.RegionSize;
        DWORD pr = mbi.Protect & 0xFF;
        int ok = mbi.State == MEM_COMMIT && !(mbi.Protect & PAGE_GUARD) &&
                 (pr == PAGE_READWRITE || pr == PAGE_EXECUTE_READWRITE || pr == PAGE_READONLY ||
                  pr == PAGE_WRITECOPY || pr == PAGE_EXECUTE_READ);
        if (ok && mbi.RegionSize >= 0x1000) {
            for (unsigned long long off = 0; off < mbi.RegionSize; ) {
                size_t want = (size_t)((mbi.RegionSize - off) < CH ? (mbi.RegionSize - off) : CH);
                SIZE_T got = 0;
                if (!ReadProcessMemory(hp, (void*)(ULONG_PTR)(rlo + off), buf, want, &got) || !got) break;
                out->scanned += got;
                for (size_t i = 0; i + nl <= got; i++) {
                    if (buf[i] != (unsigned char)needle[0]) continue;
                    if (memcmp(buf + i, needle, nl)) continue;
                    out->raw_hits++;
                    unsigned long long D = rlo + off + i;
                    // testa cada layout de cabeçalho em volta da ocorrência (teto de checagens)
                    if (checks < 8192) {
                        for (int L = 0; L < out->n_layout; L++) {
                            checks++;
                            const CaLayout* lay = &out->lay[L];
                            if (D < lay->data_off) continue;
                            unsigned long long ts = D - lay->data_off;
                            if (!ca_check_tstring(hp, ts, lay, needle)) continue;
                            out->lay[L].matches++;
                            if (out->n_anchor < CA_MAX_ANCHOR) {
                                CaAnchor* a = &out->a[out->n_anchor++];
                                a->ts = ts; a->data = D; a->layout = L;
                            }
                        }
                    }
                }
                off += got;
                if (got < want) break;
            }
        }
        addr = rhi;
        if (rhi <= 0x10000) break;
    }
    free(buf);
    CloseHandle(hp);
    // escolhe o layout com mais casamentos válidos
    int best = -1;
    for (int L = 0; L < out->n_layout; L++) if (out->lay[L].matches > 0 && (best < 0 || out->lay[L].matches > out->lay[best].matches)) best = L;
    snprintf(out->verdict, sizeof(out->verdict),
             "needle=\"%s\" bytes_ocorrencias=%llu checagens=%lld TStrings_validos=%d layout_vencedor=%d(data+0x%X len+0x%X)",
             needle, out->raw_hits, checks, out->n_anchor, best,
             best >= 0 ? out->lay[best].data_off : 0, best >= 0 ? out->lay[best].len_off : 0);
    out->ms = GetTickCount64() - t0;
    printf("MEASURE ca: %s %llu ms varridos=%llu B\n", out->verdict, out->ms, out->scanned);
    for (int L = 0; L < out->n_layout; L++)
        printf("MEASURE ca: layout[%d] data+0x%X len+0x%X tt+0x%X=%d matches=%d\n", L,
               out->lay[L].data_off, out->lay[L].len_off, out->lay[L].tt_off, out->lay[L].tt_value,
               out->lay[L].matches);
    for (int i = 0; i < out->n_anchor && i < 4; i++)
        printf("MEASURE ca: TString[%d] ts=0x%llX data=0x%llX layout=%d\n", i, out->a[i].ts,
               out->a[i].data, out->a[i].layout);
    return out->n_anchor > 0;
}