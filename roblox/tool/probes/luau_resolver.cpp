// luau_resolver.cpp — ver luau_resolver.h.
#include "luau_resolver.h"
#include <psapi.h>
#include <stdio.h>
#include <string.h>

// AOB de verdade de campo: `luaD_throw` nesta build (rbx_offsets_luau.h / VM-P1-lua_state.md).
static const unsigned char AOB_LUAD_THROW[] = {
    0x48, 0x83, 0xEC, 0x58, 0x44, 0x8B, 0xC2, 0x48, 0x8B, 0xD1, 0x48, 0x8D, 0x4C, 0x24, 0x20, 0xE8
};
#define AOB_LUAD_THROW_RVA 0x266A470ULL

// Assinaturas candidatas da diretiva ('?' = curinga). Sao HIPOTESES: o censo diz se servem.
static const struct {
    const char* name;
    const char* sig;
} CANDIDATES[] = {
    { "lua_getglobal",     "48 8B D1 48 8B 49 08" },
    { "lua_pcall",         "48 89 5C 24 ?? 48 89 74 24 ?? 57" },
    { "luaL_loadstring",   "48 8B C4 48 89 58 08" },
};

struct Pat { unsigned char b[32]; unsigned char w[32]; int n; };

static int parse_pat(const char* sig, Pat* p) {
    p->n = 0;
    const char* s = sig;
    while (*s && p->n < 32) {
        while (*s == ' ') s++;
        if (!*s) break;
        if (s[0] == '?' && s[1] == '?') { p->b[p->n] = 0; p->w[p->n] = 0; p->n++; s += 2; }
        else {
            unsigned v = 0;
            for (int i = 0; i < 2 && *s; i++, s++) {
                char c = *s;
                unsigned d = (c >= '0' && c <= '9') ? (unsigned)(c - '0')
                           : (c >= 'A' && c <= 'F') ? (unsigned)(c - 'A' + 10)
                           : (c >= 'a' && c <= 'f') ? (unsigned)(c - 'a' + 10) : 0;
                v = (v << 4) | d;
            }
            p->b[p->n] = (unsigned char)v; p->w[p->n] = 1; p->n++;
        }
    }
    return p->n > 0;
}

static int match_at(const unsigned char* buf, size_t len, size_t i, const Pat* p) {
    if (i + (size_t)p->n > len) return 0;
    for (int k = 0; k < p->n; k++) if (p->w[k] && buf[i + k] != p->b[k]) return 0;
    return 1;
}

// varre [base, base+limit) em blocos de 4 KB com sobreposicao de (pat-1) bytes
static void scan_for(HANDLE hp, unsigned long long base, unsigned long long limit,
                     const Pat* p, LrPatternResult* out, unsigned long long* scanned) {
    out->total = 0; out->kept = 0;
    unsigned char* buf = (unsigned char*)malloc(0x1000);
    unsigned long long off = 0;
    int overlap = p->n - 1;
    while (off < limit) {
        SIZE_T got = 0;
        if (!ReadProcessMemory(hp, (void*)(ULONG_PTR)(base + off), buf, 0x1000, &got) || !got) { off += 0x1000; continue; }
        *scanned += got;
        size_t end = got > (size_t)overlap ? got - (size_t)overlap : 0;
        for (size_t i = 0; i < end; i++) {
            if (!match_at(buf, got, i, p)) continue;
            out->total++;
            if (out->kept < LR_MAX_HITS) {
                LrHit* h = &out->hits[out->kept++];
                h->rva = off + i;
                memcpy(h->pro, buf + i, 16);
            }
            if (out->total > 5000) { free(buf); return; }
        }
        off += got;
    }
    free(buf);
}

static int vtable_dump(HANDLE hp, unsigned long long obj, unsigned long long* vt, unsigned long long* entries, int max) {
    SIZE_T g = 0;
    if (!ReadProcessMemory(hp, (void*)(ULONG_PTR)obj, vt, 8, &g) || g != 8) return 0;
    if (!*vt) return 0;
    // le as N primeiras entradas da vtable
    unsigned char buf[16 * 8];
    if (!ReadProcessMemory(hp, (void*)(ULONG_PTR)*vt, buf, sizeof(buf), &g)) return 0;
    int n = (int)(g / 8);
    if (n > max) n = max;
    for (int i = 0; i < n; i++) memcpy(&entries[i], buf + i * 8, 8);
    return n;
}

int luau_resolve(DWORD pid, const char* module, unsigned long long game_obj,
                 unsigned long long limit_bytes, LrReport* out) {
    memset(out, 0, sizeof(*out));
    HANDLE hp = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, pid);
    if (!hp) return 0;

    HMODULE mods[256]; DWORD need = 0;
    if (!EnumProcessModulesEx(hp, mods, sizeof(mods), &need, LIST_MODULES_ALL)) { CloseHandle(hp); return 0; }
    MODULEINFO mi; memset(&mi, 0, sizeof(mi));
    int found = 0;
    for (DWORD i = 0; i < need / sizeof(HMODULE); i++) {
        char path[MAX_PATH] = {0};
        if (!GetModuleBaseNameA(hp, mods[i], path, MAX_PATH)) continue;
        if (_stricmp(path, module) == 0) {
            if (GetModuleInformation(hp, mods[i], &mi, sizeof(mi))) found = 1;
            break;
        }
    }
    if (!found) { CloseHandle(hp); return 0; }
    out->base = (unsigned long long)(ULONG_PTR)mi.lpBaseOfDll;
    out->size = mi.SizeOfImage;
    if (limit_bytes && limit_bytes < out->size) out->size = limit_bytes;

    // ---- 1. AUTO-TESTE: a AOB conhecida tem de aparecer na RVA conhecida
    {
        Pat p; parse_pat("48 83 EC 58 44 8B C2 48 8B D1 48 8D 4C 24 20 E8", &p);
        unsigned char b[32];
        SIZE_T g = 0;
        if (ReadProcessMemory(hp, (void*)(ULONG_PTR)(out->base + AOB_LUAD_THROW_RVA), b, 16, &g) && g == 16) {
            out->selftest_ok = (memcmp(b, AOB_LUAD_THROW, 16) == 0);
            out->selftest_rva = AOB_LUAD_THROW_RVA;
        }
        if (!out->selftest_ok) {
            // procura em qualquer lugar (para dizer onde ela esta', se estiver)
            LrPatternResult r; unsigned long long sc = 0;
            scan_for(hp, out->base, out->size, &p, &r, &sc);
            out->selftest_rva = r.total ? r.hits[0].rva : 0;
            out->selftest_ok = (r.total == 1 && r.hits[0].rva == AOB_LUAD_THROW_RVA);
        }
    }

    // ---- 2. CENSO das assinaturas candidatas
    out->n_patterns = (int)(sizeof(CANDIDATES) / sizeof(CANDIDATES[0]));
    for (int i = 0; i < out->n_patterns; i++) {
        Pat p;
        out->pats[i].name = CANDIDATES[i].name;
        if (!parse_pat(CANDIDATES[i].sig, &p)) { out->pats[i].total = 0; out->pats[i].kept = 0; continue; }
        scan_for(hp, out->base, out->size, &p, &out->pats[i], &out->scanned);
    }

    // ---- 3. vtable do TObject `game`
    if (game_obj) out->vt_count = vtable_dump(hp, game_obj, &out->vtable, out->vt_entries, 16);

    CloseHandle(hp);
    return 1;
}