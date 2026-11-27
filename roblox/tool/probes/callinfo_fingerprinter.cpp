// callinfo_fingerprinter.cpp — ver .h.
#include "callinfo_fingerprinter.h"
#include <stdio.h>
#include <string.h>

int cif_alloc(RcEngine* e, unsigned long long size, unsigned long long* va, unsigned long long* real_size) {
    if (size < 0x100) size = 0x100;
    unsigned long long want = (size + 0xFFF) & ~0xFFFULL;
    unsigned char* p = (unsigned char*)VirtualAllocEx(e->hp, NULL, (SIZE_T)want,
                                                      MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!p) { printf("MEASURE cif: FAIL valloc err=%lu\n", GetLastError()); return 0; }
    // já vem zerada (MEM_COMMIT em página nova), mas não confio: zero explícito
    unsigned char zeros[0x100] = {0};
    SIZE_T bw = 0;
    for (unsigned long long o = 0; o < want; o += sizeof(zeros))
        WriteProcessMemory(e->hp, (void*)((ULONG_PTR)p + o), zeros, sizeof(zeros), &bw);
    *va = (unsigned long long)(ULONG_PTR)p;
    *real_size = want;
    return 1;
}

int cif_set(RcEngine* e, CifLayout* lay, unsigned int off, unsigned long long val, const char* field) {
    SIZE_T bw = 0;
    if (!WriteProcessMemory(e->hp, (void*)(ULONG_PTR)(lay->ci_va + off), &val, 8, &bw)) {
        snprintf(lay->why, sizeof(lay->why), "FAIL escrever +0x%X", off);
        return 0;
    }
    if (lay->n < CIF_MAX_FIELDS) {
        CifField* f = &lay->f[lay->n++];
        f->offset = off;
        f->value = val;
        snprintf(f->field, sizeof(f->field), "%s", field);
    }
    return 1;
}

void cif_reset_layout(CifLayout* lay) { lay->n = 0; lay->func_offset = -1; lay->why[0] = 0; }

// Procura, entre os qwords da struct, um cujo valor aponte para um TValue com tt==7.
// Um TValue de função é {void* closure; int tt=7} — então testamos 16 bytes em ci+off.
int cif_scan_for_function(RcEngine* e, CifLayout* lay, unsigned long long ci, unsigned long long size) {
    for (unsigned long long off = 0; off + 16 <= size && off < 0x200; off += 8) {
        unsigned char b[16];
        SIZE_T g = 0;
        if (!ReadProcessMemory(e->hp, (void*)(ULONG_PTR)(ci + off), b, 16, &g) || g != 16) continue;
        unsigned long long p = 0; int tt = 0;
        memcpy(&p, b, 8); memcpy(&tt, b + 0x0C, 4);
        if (tt == 7 && p) {
            lay->func_offset = (int)off;
            snprintf(lay->why, sizeof(lay->why), "TValue tt=7 em ci+0x%llX -> 0x%llX", off, p);
            return (int)off;
        }
    }
    snprintf(lay->why, sizeof(lay->why), "nenhum TValue tt=7 entre ci+0x00 e +0x%llX",
             (unsigned long long)(size < 0x200 ? size : 0x200));
    return -1;
}