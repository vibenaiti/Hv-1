// production_optimizer.cpp — ver production_optimizer.h.
#include "production_optimizer.h"
#include "hde64.h"
#include "pfunc_resolver.h"
#include "tobject_mapper.h"
#include <tlhelp32.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const unsigned char PO_AOB_THROW[16] = {
    0x48, 0x83, 0xEC, 0x58, 0x44, 0x8B, 0xC2, 0x48, 0x8B, 0xD1, 0x48, 0x8D, 0x4C, 0x24, 0x20, 0xE8
};

static int po_rd(HANDLE hp, unsigned long long va, void* b, size_t n) {
    SIZE_T g = 0;
    return ReadProcessMemory(hp, (void*)(ULONG_PTR)va, b, n, &g) && g == n;
}
static int po_modrange(DWORD pid, const char* name, unsigned long long* lo, unsigned long long* hi) {
    HANDLE ms = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
    if (ms == INVALID_HANDLE_VALUE) return 0;
    MODULEENTRY32 me; memset(&me, 0, sizeof(me)); me.dwSize = sizeof(me);
    int found = 0;
    if (Module32First(ms, &me)) do {
        if (!_stricmp(me.szModule, name)) {
            *lo = (unsigned long long)(ULONG_PTR)me.modBaseAddr;
            *hi = *lo + me.modBaseSize; found = 1; break;
        }
    } while (Module32Next(ms, &me));
    CloseHandle(ms);
    return found;
}
static unsigned long long po_create_time(DWORD pid) {
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!h) return 0;
    FILETIME c, e, k, u; memset(&c, 0, sizeof(c));
    unsigned long long t = 0;
    if (GetProcessTimes(h, &c, &e, &k, &u))
        t = ((unsigned long long)c.dwHighDateTime << 32) | c.dwLowDateTime;
    CloseHandle(h);
    return t;
}

// ---------------- RVAs ----------------
int po_rva_cache_load(const char* path, PoRvaCache* out) {
    memset(out, 0, sizeof(*out));
    snprintf(out->path, sizeof(out->path), "%s", path ? path : PO_PATH_RVA);
    unsigned long long t0 = GetTickCount64();
    FILE* f = fopen(out->path, "rb");
    if (!f) { snprintf(out->reason, sizeof(out->reason), "sem cache (%s ausente)", out->path); return 0; }
    char buf[1024]; memset(buf, 0, sizeof(buf));
    size_t n = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    buf[n] = 0;
    out->loaded = 1;
    // JSON simples com os campos que importam (parser por procura, sem dependencia)
    char* v;
    if ((v = strstr(buf, "\"text_size\""))) out->text_size = strtoull(strchr(v, ':') + 1, NULL, 0);
    if ((v = strstr(buf, "\"throw_rva\""))) out->throw_rva = strtoull(strchr(v, ':') + 1, NULL, 0);
    if ((v = strstr(buf, "\"rawrun_rva\""))) out->rawrun_rva = strtoull(strchr(v, ':') + 1, NULL, 0);
    if ((v = strstr(buf, "\"f_call_rva\""))) out->f_call_rva = strtoull(strchr(v, ':') + 1, NULL, 0);
    if ((v = strstr(buf, "\"hash\""))) {
        char* q = strchr(v, ':'); q = strchr(q, '"');
        char* e = q ? strchr(q + 1, '"') : NULL;
        if (e) { size_t L = (size_t)(e - q - 1); if (L >= sizeof(out->hash)) L = sizeof(out->hash) - 1; memcpy(out->hash, q + 1, L); out->hash[L] = 0; }
    }
    out->ms_load = GetTickCount64() - t0;
    printf("MEASURE po: rva_cache carregado (%s) throw=0x%llX f_call=0x%llX text=0x%llX %llu ms\n",
           out->path, out->throw_rva, out->f_call_rva, out->text_size, out->ms_load);
    return 1;
}

int po_rva_cache_validate(DWORD pid, const char* module, PoRvaCache* c) {
    unsigned long long t0 = GetTickCount64();
    if (!c->loaded) { snprintf(c->reason, sizeof(c->reason), "nada carregado"); return 0; }
    HANDLE hp = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, pid);
    if (!hp) { snprintf(c->reason, sizeof(c->reason), "OpenProcess err=%lu", GetLastError()); return 0; }
    unsigned long long base = 0, bend = 0;
    if (!po_modrange(pid, module, &base, &bend)) {
        snprintf(c->reason, sizeof(c->reason), "modulo %s ausente", module); CloseHandle(hp); return 0;
    }
    // 1. a AOB da âncora tem de casar NA RVA do cache
    unsigned char b16[16] = {0};
    c->anchor_ok = (c->throw_rva && po_rd(hp, base + c->throw_rva, b16, 16) &&
                    !memcmp(b16, PO_AOB_THROW, 16)) ? 1 : 0;
    // 2. o perfil CallS tem de re-classificar em f_call
    unsigned char fb[32] = {0};
    if (c->f_call_rva && po_rd(hp, base + c->f_call_rva, fb, sizeof(fb))) {
        PrEntry e; memset(&e, 0, sizeof(e));
        pr_classify_bytes(fb, sizeof(fb), &e);
        c->profile_ok = (e.reads_qword_at_0 && !e.reads_dword_at_0 &&
                         (e.reads_dword_at_8 || e.reads_qword_at_8)) ? 1 : 0;
    } else c->profile_ok = 0;
    CloseHandle(hp);
    c->ms_validate = GetTickCount64() - t0;
    c->valid = (c->anchor_ok && c->profile_ok) ? 1 : 0;
    if (!c->valid)
        snprintf(c->reason, sizeof(c->reason),
                 "cache rejeitado: ancora AOB casa=%d, perfil CallS=%d (%llu ms)", c->anchor_ok,
                 c->profile_ok, c->ms_validate);
    else
        snprintf(c->reason, sizeof(c->reason), "cache validado no processo vivo (%llu ms)", c->ms_validate);
    printf("MEASURE po: rva_cache validado=%d anchor=%d perfil=%d (%s)\n", c->valid, c->anchor_ok,
           c->profile_ok, c->reason);
    return c->valid;
}

int po_rva_cache_save(const char* path, const RvaCalReport* cal, const BdReport* bd, const char* module) {
    FILE* f = fopen(path ? path : PO_PATH_RVA, "wb");
    if (!f) return 0;
    fprintf(f, "{\n  \"generated_by\": \"hv_dr v3.5.39\",\n  \"module\": \"%s\",\n", module ? module : "?");
    fprintf(f, "  \"version\": \"%s\",\n  \"hash\": \"%s\",\n", bd->version, bd->hash);
    fprintf(f, "  \"text_size\": %llu,\n  \"throw_rva\": %llu,\n  \"rawrun_rva\": %llu,\n  \"f_call_rva\": %llu,\n",
            cal->text_size, cal->throw_rva, cal->rawrun_rva, cal->f_call_rva);
    fprintf(f, "  \"cal_ms\": %llu,\n  \"note\": \"validado por AOB da ancora + perfil CallS antes de usar\"\n}\n", cal->ms);
    fclose(f);
    printf("MEASURE po: rva_cache gravado em %s\n", path ? path : PO_PATH_RVA);
    return 1;
}

// ---------------- estado ----------------
int po_state_cache_load(const char* path, PoStateCache* out) {
    memset(out, 0, sizeof(*out));
    snprintf(out->path, sizeof(out->path), "%s", path ? path : PO_PATH_STATE);
    unsigned long long t0 = GetTickCount64();
    FILE* f = fopen(out->path, "rb");
    if (!f) { snprintf(out->reason, sizeof(out->reason), "sem cache (%s ausente)", out->path); return 0; }
    char buf[1024]; memset(buf, 0, sizeof(buf));
    size_t n = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    buf[n] = 0;
    out->loaded = 1;
    char* v;
    if ((v = strstr(buf, "\"pid\""))) out->pid = strtoull(strchr(v, ':') + 1, NULL, 0);
    if ((v = strstr(buf, "\"create_time\""))) out->create_time = strtoull(strchr(v, ':') + 1, NULL, 0);
    if ((v = strstr(buf, "\"base\""))) out->base = strtoull(strchr(v, ':') + 1, NULL, 0);
    if ((v = strstr(buf, "\"state\""))) out->state = strtoull(strchr(v, ':') + 1, NULL, 0);
    if ((v = strstr(buf, "\"gt\""))) out->gt = strtoull(strchr(v, ':') + 1, NULL, 0);
    out->ms_load = GetTickCount64() - t0;
    printf("MEASURE po: gt_cache carregado pid=%llu state=0x%llX gt=0x%llX %llu ms\n",
           out->pid, out->state, out->gt, out->ms_load);
    return 1;
}

int po_state_cache_validate(DWORD pid, const char* module, PoStateCache* c) {
    unsigned long long t0 = GetTickCount64();
    if (!c->loaded) { snprintf(c->reason, sizeof(c->reason), "nada carregado"); return 0; }
    unsigned long long ct = po_create_time(pid);
    if (c->pid != pid || !c->create_time || c->create_time != ct) {
        snprintf(c->reason, sizeof(c->reason),
                 "cache de outro processo (pid %llu vs %lu; create_time %llu vs %llu)",
                 c->pid, pid, c->create_time, ct);
        c->ms_validate = GetTickCount64() - t0;
        printf("MEASURE po: gt_cache rejeitado (%s)\n", c->reason);
        return 0;
    }
    HANDLE hp = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, pid);
    if (!hp) { snprintf(c->reason, sizeof(c->reason), "OpenProcess err=%lu", GetLastError()); return 0; }
    unsigned long long base = 0, bend = 0;
    po_modrange(pid, module, &base, &bend);
    if (c->base && base && c->base != base) {
        snprintf(c->reason, sizeof(c->reason), "base do modulo mudou (0x%llX vs 0x%llX)", c->base, base);
        CloseHandle(hp);
        c->ms_validate = GetTickCount64() - t0;
        return 0;
    }
    unsigned char tt = 0;
    c->tt_ok = po_rd(hp, c->state, &tt, 1) && tt >= 9 && tt <= 12;
    unsigned long long gt_field = 0;
    c->gt_field_ok = po_rd(hp, c->state + 0x78, &gt_field, 8) && gt_field == c->gt;
    CloseHandle(hp);
    // a tabela tem de conter "typeof" (mesma checagem que o reconstrutor faz)
    unsigned long long tv = 0, val = 0; int ktt = -1;
    c->key_typeof_ok = tobject_find_global(pid, module, c->gt, "typeof", &tv, &val, &ktt);
    c->valid = (c->tt_ok && c->gt_field_ok && c->key_typeof_ok) ? 1 : 0;
    c->ms_validate = GetTickCount64() - t0;
    if (!c->valid)
        snprintf(c->reason, sizeof(c->reason),
                 "cache rejeitado: tt=%d campo gt=%d chave typeof=%d (%llu ms)", c->tt_ok,
                 c->gt_field_ok, c->key_typeof_ok, c->ms_validate);
    else
        snprintf(c->reason, sizeof(c->reason), "cache validado por leitura (%llu ms)", c->ms_validate);
    printf("MEASURE po: gt_cache validado=%d tt=%d campo_gt=%d chave_typeof=%d (%s)\n", c->valid,
           c->tt_ok, c->gt_field_ok, c->key_typeof_ok, c->reason);
    return c->valid;
}

int po_state_cache_save(const char* path, DWORD pid, const char* module, const char* version,
                        unsigned long long base, unsigned long long state, unsigned long long gt) {
    FILE* f = fopen(path ? path : PO_PATH_STATE, "wb");
    if (!f) return 0;
    fprintf(f, "{\n  \"generated_by\": \"hv_dr v3.5.39\",\n  \"module\": \"%s\",\n  \"version\": \"%s\",\n",
            module ? module : "?", version ? version : "?");
    fprintf(f, "  \"pid\": %lu,\n  \"create_time\": %llu,\n  \"base\": %llu,\n  \"state\": %llu,\n  \"gt\": %llu,\n",
            pid, po_create_time(pid), base, state, gt);
    fprintf(f, "  \"note\": \"chave = pid + create_time + base; validado por leitura antes de usar\"\n}\n");
    fclose(f);
    printf("MEASURE po: gt_cache gravado em %s\n", path ? path : PO_PATH_STATE);
    return 1;
}

// ---------------- snippet ----------------
// sha256 do texto: usado na telemetria para identificar a fonte executada. O caminho de BYTECODE
// nao esta implementado: o compilador do repo (rbx_compiler.cpp) gera o blob codificado que o
// `luau_load` DO CLIENTE consome, mas a RVA de luau_load nao esta na tabela (o candidato 0x2691BD0
// foi refutado por dump) e no estado de bootstrapping nem `loadstring` existe.
int po_snippet_register(const char* name, const char* source, PoSnippet* out) {
    memset(out, 0, sizeof(*out));
    snprintf(out->name, sizeof(out->name), "%s", name ? name : "snippet");
    out->src_len = source ? strlen(source) : 0;
    // FNV-1a + um segundo passe: 64 bits de resumo estável para telemetria (não é sha256; o nome do
    // campo diz isso no JSON). Usar o algoritmo errado e chamá-lo de sha256 seria mentira.
    unsigned long long h1 = 1469598103934665603ULL, h2 = 1099511628211ULL;
    for (const char* p = source; p && *p; p++) {
        h1 = (h1 ^ (unsigned char)*p) * 1099511628211ULL;
        h2 = (h2 * 31ULL) + (unsigned char)*p;
    }
    snprintf(out->digest, sizeof(out->digest), "fnv64-%016llx-%016llx", h1, h2);
    out->bytecode_available = 0;
    snprintf(out->why, sizeof(out->why),
             "bytecode indisponivel: falta a RVA de luau_load do cliente (0x2691BD0 refutado por dump) e "
             "no bootstrapping nao existe loadstring; fonte vai em texto (%llu B)",
             out->src_len);
    printf("MEASURE po: snippet \"%s\" %llu B digest=%s bytecode=%d\n", out->name, out->src_len,
           out->digest, out->bytecode_available);
    return 1;
}