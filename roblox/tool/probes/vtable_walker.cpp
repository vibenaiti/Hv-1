// vtable_walker.cpp — procura a vtable do objeto `game` a partir do TValue, sem presumir layout.
//
// Medido nesta build (probe_game_layout.py, cliente 18144): o TValue do global `game`
// (0x177073DA1D0, tt=8) NAO tem vtable em +0x00 — os campos sao ponteiros de heap e o ASCII "none"
// em +0x38. Portanto este modulo NAO assume `*(game+0)`: ele varre os campos, trata cada ponteiro
// de heap como candidato a OBJETO e, dentro do candidato, procura um qword que caia na imagem (a
// vtable). So' reporta vtable se esse qword existir e as entradas tambem cairem na imagem.
#include "vtable_walker.h"
#include <tlhelp32.h>
#include <stdio.h>
#include <string.h>

static int vw_module(DWORD pid, const char* name, unsigned long long* lo, unsigned long long* hi) {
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

static int vw_read(HANDLE hp, unsigned long long va, void* buf, size_t n) {
    SIZE_T g = 0;
    return ReadProcessMemory(hp, (void*)(ULONG_PTR)va, buf, n, &g) && g == n;
}

int vtable_walk(DWORD pid, const char* module, unsigned long long tvalue, VwReport* out) {
    memset(out, 0, sizeof(*out));
    out->tvalue = tvalue;
    unsigned long long base = 0, bend = 0;
    if (!vw_module(pid, module, &base, &bend)) return 0;
    HANDLE hp = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, pid);
    if (!hp) return 0;

    unsigned char tv[0x40];
    if (!vw_read(hp, tvalue, tv, sizeof(tv))) { CloseHandle(hp); return 0; }
    unsigned long long tt = 0;
    if (!vw_read(hp, tvalue + 0x08, &tt, 4)) tt = 0;    // tt do TValue, quando presente
    out->tt = tv[0];                                     // 1o byte (tag) — medido, nao presumido

    for (int off = 0; off < 0x40; off += 8) {
        unsigned long long v;
        memcpy(&v, tv + off, 8);
        if (v < 0x10000ULL) continue;                    // pequeno: tag/contador
        if (v >= base && v < bend) continue;             // ponteiro para a imagem: codigo/dado
        if (v > 0x00007FFFFFFFFFFFULL) continue;         // nao e' VA canonico de usuario
        if (out->candidates < 8) out->cand[out->candidates++] = v;
    }

    // para cada candidato a OBJETO, procura dentro dele um qword na imagem (= vtable)
    for (int i = 0; i < out->candidates; i++) {
        unsigned long long obj[16];
        if (!vw_read(hp, out->cand[i], obj, sizeof(obj))) continue;
        for (int k = 0; k < 16; k++) {
            if (obj[k] < base || obj[k] >= bend) continue;
            // achou um ponteiro para a imagem dentro do objeto: confirma se as ENTRADAS daquela
            // "vtable" tambem apontam para a imagem (vtable de verdade) antes de aceitar
            unsigned long long ent[16];
            if (!vw_read(hp, obj[k], ent, sizeof(ent))) continue;
            int in_mod = 0;
            for (int e = 0; e < 16; e++) if (ent[e] >= base && ent[e] < bend) in_mod++;
            out->vt_found++;
            if (in_mod >= 4) {
                out->vtable = obj[k];
                out->vt_count = 16;
                out->vt_in_module = in_mod;
                memcpy(out->vt_entries, ent, sizeof(ent));
                CloseHandle(hp);
                return 1;
            }
        }
    }
    CloseHandle(hp);
    return 0;
}