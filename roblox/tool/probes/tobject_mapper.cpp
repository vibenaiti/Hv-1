// tobject_mapper.cpp — ver tobject_mapper.h.
#include "tobject_mapper.h"
#include <tlhelp32.h>
#include <stdio.h>
#include <string.h>

// offsets medidos de lua_State / LuaTable / TValue (rbx_offsets_luau.h)
#define LS_OFF_gt        0x78
#define TBL_OFF_tt       0x00
#define TBL_OFF_lsizenode 0x05
#define TBL_OFF_node     0x28
#define TV_OFF_tt        0x0C
#define TV_SIZE          0x10
#define NODE_SIZE        0x20
#define TSTR_OFF_len     0x14
#define TSTR_OFF_data    0x18

static int tm_modrange(DWORD pid, const char* name, unsigned long long* lo, unsigned long long* hi) {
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

static int tm_rpm(HANDLE hp, unsigned long long va, void* buf, size_t n) {
    SIZE_T got = 0;
    return ReadProcessMemory(hp, (void*)(ULONG_PTR)va, buf, n, &got) && got == n;
}

// string ASCII imprimivel no maximo n bytes a partir de va (sem tocar pagina ilegivel)
static int tm_ascii(HANDLE hp, unsigned long long va, char* out, size_t n) {
    unsigned char b[64];
    size_t want = n < sizeof(b) ? n : sizeof(b);
    if (!tm_rpm(hp, va, b, want)) { out[0] = 0; return 0; }
    size_t i = 0;
    for (; i + 1 < want; i++) {
        unsigned char c = b[i];
        if (c == 0) break;
        if (c < 0x20 || c > 0x7E) { out[0] = 0; return 0; }
        out[i] = (char)c;
    }
    out[i] = 0;
    return i >= 2;
}

// valida "vtable": ptr cai na imagem E as entradas tambem (>=4 de 8)
static int tm_vtable(HANDLE hp, unsigned long long base, unsigned long long bend,
                     unsigned long long ptr, unsigned long long* entries, int* in_image) {
    if (ptr < base || ptr >= bend) return 0;
    unsigned long long ent[8];
    if (!tm_rpm(hp, ptr, ent, sizeof(ent))) return 0;
    int c = 0;
    for (int i = 0; i < 8; i++) if (ent[i] >= base && ent[i] < bend) c++;
    if (entries) memcpy(entries, ent, sizeof(ent));
    if (in_image) *in_image = c;
    return c >= 4;
}

int tobject_map(DWORD pid, const char* module, unsigned long long game_obj, TmReport* out) {
    memset(out, 0, sizeof(*out));
    out->obj = game_obj;
    out->vtable_offset = TM_NO_OFFSET;
    out->name_offset = TM_NO_OFFSET;
    out->sub_vtable_offset = TM_NO_OFFSET;
    unsigned long long base = 0, bend = 0;
    if (!tm_modrange(pid, module, &base, &bend)) return 0;
    out->base = base; out->image_size = bend - base;
    HANDLE hp = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, pid);
    if (!hp) return 0;
    if (!tm_rpm(hp, game_obj, out->head, sizeof(out->head))) {
        snprintf(out->name_str, sizeof(out->name_str), "FAIL leitura do objeto 0x%llX", game_obj);
        CloseHandle(hp);
        return 0;
    }

    // ---- 1. varre 0x100 bytes (o que a diretiva pede) em passos de 8, campo a campo
    unsigned char buf[0x100];
    if (!tm_rpm(hp, game_obj, buf, sizeof(buf))) { CloseHandle(hp); return 0; }
    for (unsigned off = 0; off < 0x100; off += 8) {
        unsigned long long v; memcpy(&v, buf + off, 8);
        TmField* f = &out->f[out->fields < TM_MAX_FIELDS ? out->fields : TM_MAX_FIELDS - 1];
        f->off = off; f->val = v; f->ascii[0] = 0;
        if (v == 0 || v < 0x10000ULL) f->kind = 0;
        else if (v >= base && v < bend) f->kind = 1;
        else if (v <= 0x00007FFFFFFFFFFFULL) {
            f->kind = 2;
            char s[40];
            if (tm_ascii(hp, v, s, sizeof(s))) strcpy(f->ascii, s);
        } else f->kind = 3;
        if (out->fields < TM_MAX_FIELDS) out->fields++;

        unsigned long long ent[8]; int in_img = 0;
        if (f->kind == 2 && tm_vtable(hp, base, bend, v, ent, &in_img)) {
            // o campo de heap aponta DIRECTAMENTE para a vtable -> objeto com vptr em +0x00
            out->sub_obj = v; out->sub_vtable_offset = 0;
            out->sub_vtable = v; out->sub_vt_in_image = in_img;
        }
        if (f->kind == 2 && out->sub_vtable == 0) {
            // um nivel abaixo: o objeto apontado guarda um qword na imagem = vtable dele
            unsigned long long sub[8];
            if (tm_rpm(hp, v, sub, sizeof(sub))) {
                for (int k = 0; k < 8; k++) {
                    unsigned long long se[8]; int si = 0;
                    if (tm_vtable(hp, base, bend, sub[k], se, &si)) {
                        out->sub_obj = v; out->sub_vtable_offset = k * 8;
                        out->sub_vtable = sub[k]; out->sub_vt_in_image = si;
                        break;
                    }
                }
            }
        }
        // nome: ponteiro para ASCII "Game"/"DataModel"
        if (f->ascii[0] && out->name_offset == TM_NO_OFFSET) {
            if (!_strcmpi(f->ascii, "Game") || !_strcmpi(f->ascii, "DataModel") ||
                !_strnicmp(f->ascii, "Game", 4) || !_strnicmp(f->ascii, "DataModel", 9)) {
                out->name_offset = off;
                strncpy(out->name_str, f->ascii, sizeof(out->name_str) - 1);
            }
        }
        // vtable no proprio objeto (a diretiva presume +0x00; medimos, nao presumimos)
        if (f->kind == 1 && out->vtable_offset == TM_NO_OFFSET && tm_vtable(hp, base, bend, v, ent, &in_img)) {
            out->vtable_offset = off; out->vtable = v; out->vt_count = 8; out->vt_in_image = in_img;
            memcpy(out->vt_entries, ent, sizeof(ent));
        }
    }
    CloseHandle(hp);
    return 1;
}

int tobject_find_global(DWORD pid, const char* module, unsigned long long gt, const char* key,
                        unsigned long long* tvalue_addr, unsigned long long* value, int* tt) {
    unsigned long long base = 0, bend = 0;
    if (!tm_modrange(pid, module, &base, &bend)) return 0;
    HANDLE hp = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, pid);
    if (!hp) return 0;
    unsigned char hdr[0x40];
    if (!tm_rpm(hp, gt, hdr, sizeof(hdr)) || hdr[TBL_OFF_tt] != 6) { CloseHandle(hp); return 0; }
    unsigned int lsizenode = hdr[TBL_OFF_lsizenode];
    unsigned long long nodes = 1ULL << (lsizenode > 24 ? 24 : lsizenode);
    unsigned long long nodeptr = 0;
    memcpy(&nodeptr, hdr + TBL_OFF_node, 8);
    if (!nodeptr) { CloseHandle(hp); return 0; }
    size_t kl = strlen(key);
    const size_t BLK = 64;
    unsigned char blk[NODE_SIZE * BLK];
    for (unsigned long long n = 0; n < nodes; n += BLK) {
        size_t cnt = (size_t)((nodes - n) < BLK ? (nodes - n) : BLK);
        if (!tm_rpm(hp, nodeptr + n * NODE_SIZE, blk, cnt * NODE_SIZE)) continue;
        for (size_t i = 0; i < cnt; i++) {
            unsigned char* nd = blk + i * NODE_SIZE;
            int ktt = 0; unsigned long long kptr = 0;
            memcpy(&kptr, nd + TV_SIZE, 8);
            memcpy(&ktt, nd + TV_SIZE + TV_OFF_tt, 4);
            if (ktt != 5 || !kptr) continue;
            unsigned int len = 0;
            if (!tm_rpm(hp, kptr + TSTR_OFF_len, &len, 4)) continue;
            if (len != kl) continue;
            char s[64];
            if (len >= sizeof(s)) continue;
            if (!tm_rpm(hp, kptr + TSTR_OFF_data, s, len)) continue;
            if (memcmp(s, key, len) != 0) continue;
            unsigned long long v = 0; int vtt = 0;
            memcpy(&v, nd, 8);
            memcpy(&vtt, nd + TV_OFF_tt, 4);
            *tvalue_addr = nodeptr + n * NODE_SIZE + i * NODE_SIZE;
            *value = v; *tt = vtt;
            CloseHandle(hp);
            return 1;
        }
    }
    CloseHandle(hp);
    return 0;
}