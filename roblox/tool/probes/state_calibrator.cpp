// state_calibrator.cpp — calibração do estado do Luau vivo, só por leitura.
//
// Regra: "ponteiro válido" aqui NÃO é faixa numérica chutada. É: (a) VA canônico de usuário,
// (b) 8 bytes legíveis por ReadProcessMemory naquele endereço. As duas coisas são medidas.
// Isso é o que separa "offset errado" de "o campo simplesmente contém outra coisa" — e é o que
// faltava para explicar por que o cliente real dá AV/rax estranho com o mesmo código que passa na
// VM sintética.
#include "state_calibrator.h"
#include "tobject_mapper.h"
#include <stdio.h>
#include <string.h>

#define L_OFF_TT     0x00
#define L_OFF_TOP    0x68
#define L_OFF_GT     0x78
#define GT_OFF_TT    0x00
#define GT_OFF_LSIZE 0x05
#define GT_OFF_NODE  0x28
#define TS_OFF_TT    0x00
#define TS_OFF_LEN   0x14
#define TS_OFF_DATA  0x18

static int sc_rpm(HANDLE hp, unsigned long long va, void* b, size_t n) {
    SIZE_T g = 0;
    return ReadProcessMemory(hp, (void*)(ULONG_PTR)va, b, n, &g) && g == n;
}

// ponteiro: canônico de usuário E legível (8 bytes)
static int sc_ptr_ok(HANDLE hp, unsigned long long p) {
    if (p < 0x10000ULL) return 0;
    if (p > 0x00007FFFFFFFFFFFULL) return 0;
    unsigned long long probe = 0;
    return sc_rpm(hp, p, &probe, 8);
}

static void sc_fail(ScReport* out, const char* why) {
    if (!out->reason[0]) snprintf(out->reason, sizeof(out->reason), "%s", why);
}

int sc_validate_tstring(HANDLE hp, unsigned long long ts, ScReport* out, unsigned long long* data_out) {
    unsigned char hdr[0x20];
    unsigned int tt = 0, len = 0;
    if (!sc_rpm(hp, ts, hdr, sizeof(hdr))) { sc_fail(out, "INVALID_TSTRING_READ"); out->tstring_ok = 0; return 0; }
    memcpy(&tt, hdr + TS_OFF_TT, 1);
    if (tt != 5) { sc_fail(out, "INVALID_TSTRING_TAG"); out->tstring_ok = 0; return 0; }
    memcpy(&len, hdr + TS_OFF_LEN, 4);
    if (len == 0) { sc_fail(out, "INVALID_TSTRING_LEN"); out->tstring_ok = 0; return 0; }
    unsigned long long data = ts + TS_OFF_DATA;   // data é inline (char[]), não ponteiro
    if (!sc_rpm(hp, data, hdr, (len < 0x20 ? len : 0x20))) {
        sc_fail(out, "INVALID_TSTRING_DATA"); out->tstring_ok = 0; return 0;
    }
    // O último byte do TString tem de ser legível: é isso que pega `len` corrompido/inconsistente
    // (um len absurdo passa no header e falha aqui). Antes eu só lia os primeiros 0x20 bytes e um
    // len de 0x20000000 passava como válido.
    {
        unsigned long long last = data + (unsigned long long)len - 1;
        unsigned char probe = 0;
        if (!sc_rpm(hp, last, &probe, 1)) {
            sc_fail(out, "INVALID_TSTRING_DATA"); out->tstring_ok = 0; return 0;
        }
    }
    out->tstring_ok = 1;
    snprintf(out->tstring_info, sizeof(out->tstring_info), "ts=0x%llX tt=5 len=%u data=0x%llX",
             ts, len, data);
    if (data_out) *data_out = data;
    return 1;
}

// Amostra de TString: resolve a chave "typeof" no gt (a mesma que a sonda empilha) e valida o
// TString da CHAVE. É a validação de TString que a diretiva pede, feita sobre um objeto real.
int sc_validate_sample_tstring(DWORD pid, const char* module, unsigned long long gt, ScReport* out) {
    unsigned long long tv = 0, val = 0; int tt = 0;
    if (!tobject_find_global(pid, module, gt, "typeof", &tv, &val, &tt)) {
        sc_fail(out, "INVALID_TSTRING_KEY_NOT_FOUND");
        out->tstring_ok = 0;
        return 0;
    }
    HANDLE hp = OpenProcess(PROCESS_VM_READ, FALSE, pid);
    if (!hp) { sc_fail(out, "INVALID_TSTRING_NOPROC"); out->tstring_ok = 0; return 0; }
    unsigned long long key_ts = 0;
    unsigned char b[16];
    {   // o TValue da chave fica em tv+0x10 (nó = valor@0x00 + chave@0x10)
        if (!sc_rpm(hp, tv + 0x10, b, 16)) {
            CloseHandle(hp); sc_fail(out, "INVALID_TSTRING_KEY_READ"); out->tstring_ok = 0; return 0;
        }
        memcpy(&key_ts, b, 8);
        int ktt = 0; memcpy(&ktt, b + 0x0C, 4);
        if (ktt != 5 || !key_ts) {
            CloseHandle(hp); sc_fail(out, "INVALID_TSTRING_KEY_TAG"); out->tstring_ok = 0; return 0;
        }
    }
    int ok = sc_validate_tstring(hp, key_ts, out, NULL);
    CloseHandle(hp);
    return ok;
}

int sc_validate(HANDLE hp, unsigned long long L, ScReport* out) {
    memset(out, 0, sizeof(*out));
    out->L = L;
    out->lua_state_ok = out->gt_ok = 0;
    out->tstring_ok = -1;
    unsigned long long t0 = GetTickCount64();

    // ---- lua_State
    unsigned char b[0x80];
    if (!sc_rpm(hp, L, b, 8)) { sc_fail(out, "INVALID_LUA_STATE_READ"); out->ms = GetTickCount64() - t0; return 0; }
    memcpy(&out->tt_byte, b + L_OFF_TT, 1);
    if (out->tt_byte != 9) { sc_fail(out, "INVALID_LUA_STATE_TAG"); out->ms = GetTickCount64() - t0; return 0; }
    if (!sc_rpm(hp, L + L_OFF_TOP, &out->top, 8) || !sc_ptr_ok(hp, out->top)) {
        sc_fail(out, "INVALID_TOP"); out->ms = GetTickCount64() - t0; return 0;
    }
    if (!sc_rpm(hp, L + L_OFF_GT, &out->gt, 8) || !sc_ptr_ok(hp, out->gt)) {
        sc_fail(out, "INVALID_GT"); out->ms = GetTickCount64() - t0; return 0;
    }
    out->lua_state_ok = 1;

    // ---- gt (LuaTable das globais)
    unsigned char t[0x40];
    if (!sc_rpm(hp, out->gt, t, sizeof(t))) { sc_fail(out, "INVALID_GT_READ"); out->ms = GetTickCount64() - t0; return 0; }
    memcpy(&out->gt_tt, t + GT_OFF_TT, 1);
    if (out->gt_tt != 6) { sc_fail(out, "INVALID_GT_TAG"); out->ms = GetTickCount64() - t0; return 0; }
    out->lsizenode = t[GT_OFF_LSIZE];
    if (out->lsizenode == 0) { sc_fail(out, "INVALID_LSIZENODE"); out->ms = GetTickCount64() - t0; return 0; }
    out->node_count = 1ULL << (out->lsizenode > 24 ? 24 : out->lsizenode);
    memcpy(&out->node, t + GT_OFF_NODE, 8);
    if (!sc_ptr_ok(hp, out->node)) { sc_fail(out, "INVALID_NODE"); out->ms = GetTickCount64() - t0; return 0; }
    out->gt_ok = 1;

    out->ms = GetTickCount64() - t0;
    return 1;
}

void sc_fmt_tvalue(HANDLE hp, unsigned long long tv_va, char* out, size_t cap) {
    unsigned char b[16];
    if (!sc_rpm(hp, tv_va, b, 16)) { snprintf(out, cap, "0x%llX <ilegivel>", tv_va); return; }
    unsigned long long p = 0; int tt = 0;
    memcpy(&p, b, 8); memcpy(&tt, b + 0x0C, 4);
    if (tt == 0) { snprintf(out, cap, "nil"); return; }
    if (tt == 5 && p) {
        unsigned int len = 0;
        if (sc_rpm(hp, p + TS_OFF_LEN, &len, 4) && len < 40) {
            char s[48] = {0};
            if (sc_rpm(hp, p + TS_OFF_DATA, s, len)) { s[len] = 0; snprintf(out, cap, "tt=5 str=\"%s\"", s); return; }
        }
        snprintf(out, cap, "tt=5 str?0x%llX", p);
        return;
    }
    if (tt == 3) {
        double d = 0; memcpy(&d, &p, 8);
        snprintf(out, cap, "tt=3 num %g", d);
        return;
    }
    if (tt == 7) { snprintf(out, cap, "tt=7 fn 0x%llX", p); return; }
    snprintf(out, cap, "tt=%d 0x%llX", tt, p);
}

void sc_dump_stack(HANDLE hp, unsigned long long L, int n, char* out, size_t cap) {
    out[0] = 0;
    unsigned long long top = 0;
    if (!sc_rpm(hp, L + L_OFF_TOP, &top, 8) || !top) { snprintf(out, cap, "top ilegivel"); return; }
    size_t used = 0;
    for (int i = n; i >= 1; i--) {
        unsigned long long va = top - (unsigned long long)i * 16;
        char one[96];
        sc_fmt_tvalue(hp, va, one, sizeof(one));
        used += (size_t)snprintf(out + used, cap > used ? cap - used : 0, "[top-%d]=%s%s", i * 16, one, i > 1 ? " " : "");
        if (used >= cap) break;
    }
}