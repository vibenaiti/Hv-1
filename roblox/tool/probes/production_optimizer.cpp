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
    if ((v = strstr(buf, "\"luau_load_rva\""))) out->luau_load_rva = strtoull(strchr(v, ':') + 1, NULL, 0);
    if ((v = strstr(buf, "\"base_address\""))) out->base_address = strtoull(strchr(v, ':') + 1, NULL, 0);
    if ((v = strstr(buf, "\"version\""))) {          // build_version cai para "version" em cache antigo
        char* q = strchr(v, ':'); q = strchr(q, '"');
        char* e = q ? strchr(q + 1, '"') : NULL;
        if (e) { size_t L = (size_t)(e - q - 1); if (L >= sizeof(out->build_version)) L = sizeof(out->build_version) - 1;
                 memcpy(out->build_version, q + 1, L); out->build_version[L] = 0; }
    }
    if ((v = strstr(buf, "\"build_version\""))) {
        char* q = strchr(v, ':'); q = strchr(q, '"');
        char* e = q ? strchr(q + 1, '"') : NULL;
        if (e) { size_t L = (size_t)(e - q - 1); if (L >= sizeof(out->build_version)) L = sizeof(out->build_version) - 1;
                 memcpy(out->build_version, q + 1, L); out->build_version[L] = 0; }
    }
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
    // 1b. prólogo: os 4 primeiros bytes da RVA de f_call têm de ser legíveis e não ser 0xCC/nops
    {
        unsigned char p4[4] = {0};
        c->prologue_ok = 0;
        if (c->f_call_rva && po_rd(hp, base + c->f_call_rva, p4, 4))
            c->prologue_ok = (p4[0] != 0xCC && p4[0] != 0x00 && !(p4[0] == 0x90 && p4[1] == 0x90)) ? 1 : 0;
    }
    // 1c. base do módulo: se o cache guardou base e ela mudou, o ASLR mudou (sem PIE fixo)
    c->base_ok = (c->base_address == 0 || c->base_address == base) ? 1 : 0;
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
    c->valid = (c->anchor_ok && c->profile_ok && c->prologue_ok && c->base_ok) ? 1 : 0;
    if (!c->valid)
        snprintf(c->reason, sizeof(c->reason),
                 "cache rejeitado: ancora=%d perfil=%d prologo=%d base=%d (%llu ms)", c->anchor_ok,
                 c->profile_ok, c->prologue_ok, c->base_ok, c->ms_validate);
    else
        snprintf(c->reason, sizeof(c->reason), "cache validado no processo vivo (%llu ms)", c->ms_validate);
    printf("MEASURE po: rva_cache validado=%d anchor=%d perfil=%d prologo=%d base=%d (%s)\n", c->valid,
           c->anchor_ok, c->profile_ok, c->prologue_ok, c->base_ok, c->reason);
    return c->valid;
}

int po_rva_cache_save(const char* path, const RvaCalReport* cal, const BdReport* bd, const char* module,
                      unsigned long long base, unsigned long long luau_load_rva) {
    FILE* f = fopen(path ? path : PO_PATH_RVA, "wb");
    if (!f) return 0;
    fprintf(f, "{\n  \"generated_by\": \"hv_dr v3.5.39\",\n  \"module\": \"%s\",\n", module ? module : "?");
    fprintf(f, "  \"version\": \"%s\",\n  \"build_version\": \"%s\",\n  \"hash\": \"%s\",\n",
            bd->version, bd->version, bd->hash);
    fprintf(f, "  \"text_size\": %llu,\n  \"throw_rva\": %llu,\n  \"rawrun_rva\": %llu,\n  \"f_call_rva\": %llu,\n",
            cal->text_size, cal->throw_rva, cal->rawrun_rva, cal->f_call_rva);
    fprintf(f, "  \"luau_load_rva\": %llu,\n", luau_load_rva);
    fprintf(f, "  \"base_address\": %llu,\n", base);
    fprintf(f, "  \"cal_ms\": %llu,\n  \"note\": \"validado por AOB da ancora + perfil CallS + prologo + base antes de usar\"\n}\n", cal->ms);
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


// Resolve a RVA do carregador de bytecode pela cadeia ESTRUTURAL:
//   global "loadstring" (TValue tt=7/CClosure) -> campo de ponteiro para a função C do cliente
//   -> varredura E8 dentro dessa função -> candidato a luau_load.
// Devolve 0 se não fechar; cada passo é validado por leitura (ponteiro na imagem, bytes legíveis).
unsigned long long po_resolve_luau_load(DWORD pid, const char* module, unsigned long long gt,
                                        char* why, size_t cap) {
    if (!gt) { snprintf(why, cap, "sem gt (DataModel ausente): a cadeia comeca no global loadstring"); return 0; }
    unsigned long long tv = 0, val = 0; int tt = -1;
    if (!tobject_find_global(pid, module, gt, "loadstring", &tv, &val, &tt)) {
        snprintf(why, cap, "global loadstring ausente no gt (ambiente global incompleto)");
        return 0;
    }
    HANDLE hp = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, pid);
    unsigned long long base = 0, bend = 0;
    if (!hp || !po_modrange(pid, module, &base, &bend)) {
        snprintf(why, cap, "sem acesso ao modulo"); if (hp) CloseHandle(hp); return 0;
    }
    // CClosure (Roblox/Luau): o campo de funcao C fica num qword da closure; procura em +0x00..+0x40
    unsigned long long f = 0; unsigned int foff = 0;
    for (unsigned int off = 0; off <= 0x40; off += 8) {
        unsigned long long q = 0;
        if (!po_rd(hp, val + off, &q, 8)) continue;
        if (q >= base && q < bend) { f = q; foff = off; break; }
    }
    if (!f) { snprintf(why, cap, "nenhum ponteiro para a imagem em CClosure(0x%llX) tt=%d", val, tt); CloseHandle(hp); return 0; }
    unsigned long long frva = f - base;
    // XREF: dentro dos primeiros 0x600 bytes da funcao, os alvos de `call rel32` que caem na imagem
    unsigned char buf[0x600];
    if (!po_rd(hp, f, buf, sizeof(buf))) { snprintf(why, cap, "corpo do C function ilegivel"); CloseHandle(hp); return 0; }
    int nc = 0; unsigned long long best = 0;
    for (size_t i = 0; i + 5 <= sizeof(buf); i++) {
        if (buf[i] != 0xE8) continue;
        int d = 0; memcpy(&d, buf + i + 1, 4);
        long long tgt = (long long)frva + (long long)i + 5 + d;
        if (tgt < 0 || tgt >= (long long)(bend - base)) continue;
        nc++;
        if (!best) best = (unsigned long long)tgt;
    }
    CloseHandle(hp);
    snprintf(why, cap,
             "CClosure+f=0x%llX campo+0x%X -> %d call(s) na imagem; candidato luau_load=0x%llX "
             "(validacao por execucao pendente: exige DM para ter loadstring vivo)", frva, foff, nc, best);
    return best;
}

static unsigned long long g_luau_load_rva = 0;
void po_set_luau_load(unsigned long long rva) { g_luau_load_rva = rva; }
unsigned long long po_get_luau_load(void) { return g_luau_load_rva; }

// ---------------- layout da ABI (CallInfo/CallS) ----------------
int po_abi_cache_load(const char* path, PoAbiCache* out) {
    memset(out, 0, sizeof(*out));
    snprintf(out->path, sizeof(out->path), "%s", path ? path : PO_PATH_ABI);
    unsigned long long t0 = GetTickCount64();
    FILE* f = fopen(out->path, "rb");
    if (!f) { snprintf(out->reason, sizeof(out->reason), "sem cache (%s ausente)", out->path); return 0; }
    char buf[2048]; memset(buf, 0, sizeof(buf));
    size_t n = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    buf[n] = 0;
    out->loaded = 1;
    char* v;
    if ((v = strstr(buf, "\"struct_size\""))) out->struct_size = strtoull(strchr(v, ':') + 1, NULL, 0);
    if ((v = strstr(buf, "\"probes\""))) out->n_probe = (int)strtol(strchr(v, ':') + 1, NULL, 0);
    // campos: procura pares {"offset": N, "expect": M}
    char* q = buf;
    while ((q = strstr(q, "\"offset\"")) != NULL && out->n_field < 8) {
        unsigned long long off = strtoull(strchr(q, ':') + 1, NULL, 0);
        char* kp = strstr(q, "\"kind\"");
        int kind = kp ? (int)strtol(strchr(kp, ':') + 1, NULL, 0) : 3;
        char* e = strstr(q, "\"expect\"");
        if (!e) break;
        unsigned long long ex = strtoull(strchr(e, ':') + 1, NULL, 0);
        out->field[out->n_field].offset = (unsigned int)off;
        out->field[out->n_field].kind = kind;
        out->field[out->n_field].expect = ex;
        out->n_field++;
        q = e + 8;
    }
    out->ms_load = GetTickCount64() - t0;
    printf("MEASURE po: abi_cache carregado (%s) campos=%d struct_size=0x%llX probes=%d %llu ms\n",
           out->path, out->n_field, out->struct_size, out->n_probe, out->ms_load);
    return 1;
}

int po_abi_cache_save(const char* path, const AfiReport* rep, unsigned long long ci_va,
                      unsigned long long size, HANDLE hp) {
    FILE* f = fopen(path ? path : PO_PATH_ABI, "wb");
    if (!f) return 0;
    fprintf(f, "{\n  \"generated_by\": \"hv_dr v3.5.40\",\n  \"struct_size\": %llu,\n  \"probes\": %d,\n  \"struct_va\": %llu,\n",
            size, rep->n_probe, ci_va);
    fprintf(f, "  \"fields\": [");
    // as sondas que derivaram offset: o valor esperado do campo é o que a struct tem ao convergir
    int n = 0;
    for (int i = 0; i < rep->n_probe && n < 8; i++) {
        if (rep->probe[i].status != 1) continue;
        // classe do campo medida pela FORMA do valor na struct viva (não pelo endereço da falha,
        // que em muitas sondas vem 0xFFFF... porque o sistema não preenche ExceptionInformation):
        //   valor 0 ou < 0x10000 -> inteiro pequeno; valor legível -> ponteiro; senão igualdade.
        unsigned long long v = 0;
        int readable = (rep->probe[i].orig >= 0x10000ULL) && po_rd(hp, rep->probe[i].orig, &v, 8);
        int kind = readable ? 1 : (rep->probe[i].orig < 0x10000ULL ? 2 : 3);
        fprintf(f, "%s{\"offset\": %u, \"kind\": %d, \"expect\": %llu, \"attrib\": \"%s\"}",
                n ? ", " : "", rep->probe[i].offset, kind, rep->probe[i].orig, rep->probe[i].attrib);
        n++;
    }
    fprintf(f, "],\n  \"note\": \"validado relendo a struct semeada antes de usar\"\n}\n");
    fclose(f);
    printf("MEASURE po: abi_cache gravado em %s (%d campo(s))\n", path ? path : PO_PATH_ABI, n);
    return n > 0;
}

int po_abi_cache_validate(const PoAbiCache* c, HANDLE hp, unsigned long long ci_va) {
    PoAbiCache* m = (PoAbiCache*)c;                 // só para gravar o veredito
    unsigned long long t0 = GetTickCount64();
    if (!c->loaded) { snprintf(m->reason, sizeof(m->reason), "nada carregado"); return 0; }
    if (c->n_field == 0) {
        snprintf(m->reason, sizeof(m->reason), "cache sem campos derivados (nada a reaproveitar)");
        m->ms_validate = GetTickCount64() - t0;
        return 0;
    }
    // Re-leitura da struct semeada: cada campo do cache tem de casar com o valor esperado.
    // É a única checagem honesta: offsets sozinhos não dizem nada, o CONTEÚDO diz.
    for (int i = 0; i < c->n_field; i++) {
        unsigned long long v = 0;
        if (!po_rd(hp, ci_va + c->field[i].offset, &v, 8)) {
            snprintf(m->reason, sizeof(m->reason), "campo +0x%X ilegivel", c->field[i].offset);
            m->ms_validate = GetTickCount64() - t0;
            return 0;
        }
        int ok = 0;
        if (c->field[i].kind == 1) {                 // ponteiro: tem de estar mapeado
            unsigned long long probe = 0;
            ok = (v >= 0x10000ULL) && po_rd(hp, v, &probe, 8);
        } else if (c->field[i].kind == 2) {          // inteiro pequeno
            ok = (v < 0x10000ULL);
        } else {                                     // igualdade exata
            ok = (v == c->field[i].expect);
        }
        if (!ok) {
            snprintf(m->reason, sizeof(m->reason),
                     "campo +0x%X nao satisfaz a classe %d (valor lido 0x%llX)", c->field[i].offset,
                     c->field[i].kind, v);
            m->ms_validate = GetTickCount64() - t0;
            return 0;
        }
    }
    m->valid = 1;
    m->ms_validate = GetTickCount64() - t0;
    snprintf(m->reason, sizeof(m->reason),
             "layout re-validado por classe: %d campo(s) na struct 0x%llX (%llu ms)",
             c->n_field, ci_va, m->ms_validate);
    printf("MEASURE po: abi_cache validado=%d (%s)\n", m->valid, m->reason);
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

    // ---------------- LOCAL_BOOTSTRAP: sondagem do loader de place ----------------
    // Duas regras que valem mais que a varredura:
    //   (a) ler SEMPRE em blocos que nao cruzem pagina NOACCESS (RPM e' tudo-ou-nada entre paginas e
    //       devolve 0 bytes SEM erro: uma varredura assim volta vazia e o "nao existe" e' falso);
    //   (b) hit de string NAO e' endereco chamavel. A fase publica STRINGS_ONLY e NAO chama nada.
    static unsigned long long po_scan_pattern(HANDLE hp, unsigned long long lo, unsigned long long hi,
                                              unsigned long long base, const unsigned char* pat, size_t plen,
                                              unsigned hits_cap, unsigned long long* first, int* n_first,
                                              unsigned long long* bytes_out) {
        unsigned long long hits = 0, bytes = 0;
        unsigned char buf[0x1000];
        int nf = 0;
        for (unsigned long long va = lo; va + plen <= hi; ) {
            MEMORY_BASIC_INFORMATION mbi;
            if (!VirtualQueryEx(hp, (void*)(ULONG_PTR)va, &mbi, sizeof(mbi))) break;
            unsigned long long rstart = (unsigned long long)(ULONG_PTR)mbi.BaseAddress;
            unsigned long long rend = rstart + mbi.RegionSize;
            if (rend <= va) break;
            int readable = (mbi.State == MEM_COMMIT) &&
                           !(mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) &&
                           (mbi.Protect & (PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY |
                                           PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY));
            if (!readable) { va = rend; continue; }
            // bloco de 0x1000 com passo 0xFF0 (sobreposicao de 16 B cobre padrao na fronteira);
            // nunca pedimos mais do que a regiao tem.
            unsigned long long step = 0xFF0;
            unsigned long long blockend = va + 0x1000;
            if (blockend > rend) blockend = rend;
            size_t want = (size_t)(blockend - va);
            if (want > sizeof(buf)) want = sizeof(buf);
            SIZE_T got = 0;
            if (ReadProcessMemory(hp, (void*)(ULONG_PTR)va, buf, want, &got) && got == want) {
                bytes += got;
                for (size_t i = 0; i + plen <= got; i++) {
                    if (buf[i] != pat[0]) continue;
                    if (memcmp(buf + i, pat, plen)) continue;
                                    hits++;
                                    if (first && nf < 4 && (unsigned)nf < hits_cap) first[nf++] = (va + i) - base;
                }
            }
            unsigned long long next = va + step;
            if (next <= va) break;
            va = next;
        }
        *n_first = nf;
        *bytes_out = bytes;
        return hits;
    }

    // Referencias a um VA dentro da imagem: (a) qword absoluto igual ao VA (tabela de ponteiros) e
// (b) `lea/mov reg,[rip+disp32]` — REX.W (48/4C) + opcode + modrm com mod=00 rm=101. Uma passada so',
// porque duas passadas sobre 84 MB custam ~1,4 s cada e a varredura ja' e' o gargalo.
static void po_scan_refs(HANDLE hp, unsigned long long lo, unsigned long long hi, unsigned long long base,
                         unsigned long long target, unsigned long long* rva_out, int cap,
                         unsigned* n_lea, unsigned* n_qword, unsigned long long* bytes_out) {
    unsigned char buf[0x1000];
    unsigned long long bytes = 0;
    int nf = 0; unsigned lea = 0, qw = 0;
    for (unsigned long long va = lo; va + 8 <= hi; ) {
        MEMORY_BASIC_INFORMATION mbi;
        if (!VirtualQueryEx(hp, (void*)(ULONG_PTR)va, &mbi, sizeof(mbi))) break;
        unsigned long long rend = (unsigned long long)(ULONG_PTR)mbi.BaseAddress + mbi.RegionSize;
        if (rend <= va) break;
        int readable = (mbi.State == MEM_COMMIT) && !(mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) &&
                       (mbi.Protect & (PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY |
                                       PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY));
        if (!readable) { va = rend; continue; }
        unsigned long long blockend = va + 0x1000;
        if (blockend > rend) blockend = rend;
        size_t want = (size_t)(blockend - va);
        if (want > sizeof(buf)) want = sizeof(buf);
        SIZE_T got = 0;
        if (ReadProcessMemory(hp, (void*)(ULONG_PTR)va, buf, want, &got) && got == want) {
            bytes += got;
            for (size_t i = 0; i + 8 <= got; i++) {
                unsigned long long q = 0; memcpy(&q, buf + i, 8);
                if (q == target) { qw++; if (nf < cap) rva_out[nf++] = va + i - base; }
                if (i + 7 <= got) {
                    unsigned char b0 = buf[i], b1 = buf[i + 1], b2 = buf[i + 2];
                    int rex_w = (b0 == 0x48 || b0 == 0x4C);
                    int op_ok = (b1 == 0x8D || b1 == 0x8B || b1 == 0x89 || b1 == 0x3B);
                    if (rex_w && op_ok && (b2 & 0xC7) == 0x05) {
                        int d = 0; memcpy(&d, buf + i + 3, 4);
                        unsigned long long tgt = (unsigned long long)(va + i + 7) + (long long)d;
                        if (tgt == target) { lea++; if (nf < cap) rva_out[nf++] = va + i - base; }
                    }
                }
            }
        }
        unsigned long long next = va + 0xFF0;
        if (next <= va) break;
        va = next;
    }
    *n_lea = lea; *n_qword = qw; *bytes_out = bytes;
}

int po_local_bootstrap_probe(DWORD pid, const char* module, const char* place_path, PoLocalBootstrap* out) {
        memset(out, 0, sizeof(*out));
        out->attempted = 1;
        unsigned long long t0 = GetTickCount64();
        if (place_path && place_path[0]) {
            snprintf(out->place_path, sizeof(out->place_path), "%s", place_path);
            FILE* f = fopen(place_path, "rb");
            if (f) {
                unsigned char m[4] = {0};
                size_t n = fread(m, 1, sizeof(m), f);
                fclose(f);
                // assinatura de .rbxl/.rbxlx: "<roblox" (7 B) — aqui so' o prefixo
                out->place_file_ok = (n >= 4 && m[0] == '<' && (m[1] == 'r' || m[2] == 'r')) ? 1 : 0;
            }
        }
        unsigned long long base = 0, bend = 0;
        if (!po_modrange(pid, module, &base, &bend)) {
            snprintf(out->status, sizeof(out->status), "%s", PO_LB_NO_SYMBOL);
            snprintf(out->why, sizeof(out->why), "modulo %s ausente", module);
            out->ms = GetTickCount64() - t0;
            printf("MEASURE po: local_bootstrap %s (%s)\n", out->status, out->why);
            return 0;
        }
        HANDLE hp = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, pid);
        if (!hp) {
            snprintf(out->status, sizeof(out->status), "%s", PO_LB_NO_SYMBOL);
            snprintf(out->why, sizeof(out->why), "OpenProcess err=%lu", GetLastError());
            out->ms = GetTickCount64() - t0;
            printf("MEASURE po: local_bootstrap %s (%s)\n", out->status, out->why);
            return 0;
        }
        // needle montado em RUNTIME (byte a byte, XOR): um literal do texto procurado dentro do nosso
            // proprio .text casaria com a varredura e apareceria como "simbolo do alvo". Medido antes desta
            // correcao: 3 hits ascii + 1 utf16 no alvo de CONTROLE (que nao e' o cliente) — eram os nossos.
            unsigned char pat_a[9], pat_w[18];
            for (int i = 0; i < 9; i++) {
                static const char enc[10] = { 'L'^0x5A,'o'^0x5A,'a'^0x5A,'d'^0x5A,'P'^0x5A,'l'^0x5A,'a'^0x5A,'c'^0x5A,'e'^0x5A, 0 };
                pat_a[i] = (unsigned char)(enc[i] ^ 0x5A);
                pat_w[i * 2] = pat_a[i]; pat_w[i * 2 + 1] = 0;
            }
            unsigned long long bytes_a = 0, bytes_w = 0;
            int nf = 0;
            out->hits_ascii = (unsigned)po_scan_pattern(hp, base, bend, base, pat_a, sizeof(pat_a), 4,
                                                       out->string_rva, &nf, &bytes_a);
            out->n_string_hits = nf;
            int nf2 = 0;
            out->hits_utf16 = (unsigned)po_scan_pattern(hp, base, bend, base, pat_w, sizeof(pat_w), 0,
                                                                    NULL, &nf2, &bytes_w);
            out->bytes_scanned = bytes_a;
            // prova de que o hit E' o texto: 24 bytes no primeiro endereco (nao imprimiveis viram '.')
            if (nf > 0) {
                unsigned char d[24];
                if (po_rd(hp, base + out->string_rva[0], d, sizeof(d))) {
                    for (int i = 0; i < 24; i++) out->needle_dump[i] = (d[i] >= 0x20 && d[i] < 0x7F) ? (char)d[i] : '.';
                    out->needle_dump[24] = 0;
                }
            }
            // alvo especifico nomeado pelo PROPRIO dump (ex.: "LoadPlaceStreamSize") e o censo de
                        // referencias a esse texto. Sem referencia em memoria legivel, tratar o texto como funcao
                        // seria inventar simbolo; com referencia, ainda falta ABI/prologo -> nao chama igual.
                        if (nf > 0) {
                            unsigned long long tva = base + out->string_rva[0];
                            unsigned long long refbytes = 0;
                            po_scan_refs(hp, base, bend, base, tva, out->xref_rva, 4,
                                         &out->xref_lea, &out->xref_qword, &refbytes);
                            for (int i = 0; i < 4; i++) if (out->xref_rva[i]) out->n_xref = i + 1;
                            snprintf(out->target, sizeof(out->target), "%s", out->needle_dump);
                            for (char* p = out->target; *p; p++) if (*p == '.') { *p = 0; break; }
                            snprintf(out->role, sizeof(out->role), "%s",
                                     (out->xref_lea + out->xref_qword) ? "TEM_REF" : "DATA_FIELD_SEM_REF");
                        } else {
                            snprintf(out->role, sizeof(out->role), "SEM_TEXTO");
                        }
                        CloseHandle(hp);
                    if (out->hits_ascii == 0 && out->hits_utf16 == 0) {
                        snprintf(out->status, sizeof(out->status), "%s", PO_LB_NO_SYMBOL);
                        snprintf(out->why, sizeof(out->why),
                                 "0 hit do needle do loader de place (ascii+utf16) em 0x%llX B varridos do .text vivo: "
                                 "nao ha simbolo nem string para chamar; LOCAL_BOOTSTRAP nao executa nada", out->bytes_scanned);
                    } else if (out->xref_lea + out->xref_qword == 0) {
                        // texto presente e NENHUMA referencia legivel -> dado de serializacao, nao entrypoint.
                        snprintf(out->status, sizeof(out->status), "%s", PO_LB_REF_ORPHAN);
                        snprintf(out->why, sizeof(out->why),
                                 "\"%s\" (rva 0x%llX) sem nenhuma referencia (lea rip-rel=0, qword=0) em 0x%llX B de "
                                 "memoria legivel: e' campo de dado, nao funcao; chamar seria inventar simbolo",
                                 out->target, out->string_rva[0], out->bytes_scanned);
                    } else {
                        // ha referencia: ainda assim falta prologo/ABI provados -> fail-closed com o numero.
                        snprintf(out->status, sizeof(out->status), "%s", PO_LB_REF_UNVALID);
                        snprintf(out->why, sizeof(out->why),
                                 "\"%s\" tem %u ref(s) rip-rel + %u qword (primeira rva 0x%llX); referencia nao e' "
                                 "assinatura -> nao chamo sem ABI/prologo validados",
                                 out->target, out->xref_lea, out->xref_qword, out->n_xref ? out->xref_rva[0] : 0ULL);
                    }
        out->ready = 0;
        out->ms = GetTickCount64() - t0;
        printf("MEASURE po: local_bootstrap %s target=\"%s\" role=%s hits=%u/%u rva0=0x%llX dump=\"%s\" "
                       "xref_lea=%u xref_qword=%u xref_rva0=0x%llX bytes=0x%llX place=%s (%llu ms) %s\n",
                       out->status, out->target, out->role, out->hits_ascii, out->hits_utf16,
                       out->n_string_hits ? out->string_rva[0] : 0ULL, out->needle_dump,
                       out->xref_lea, out->xref_qword, out->n_xref ? out->xref_rva[0] : 0ULL,
                       out->bytes_scanned,
                       out->place_file_ok ? "ok" : (place_path && place_path[0] ? "ilegivel" : "-"),
                       out->ms, out->why);
        return 0;   // nunca "sucesso": nao existe caminho de bootstrap provado
        }

        // ---------------- censo de strings de servico (READ-ONLY) ----------------
        // Needles decodificados em runtime (XOR 0x5A) pelo mesmo motivo do LOCAL_BOOTSTRAP: um literal do
        // nome dentro do NOSSO .text casaria com a varredura e apareceria como "string do alvo" (medido).
        static const unsigned char PO_SVC_XOR[] = {
            0x0A, 0x36, 0x3B, 0x23, 0x3F, 0x28, 0x29, 0x5A, 0x0D, 0x35, 0x28, 0x31,
            0x29, 0x2A, 0x3B, 0x39, 0x3F, 0x5A, 0x08, 0x3F, 0x2A, 0x36, 0x33, 0x39,
            0x3B, 0x2E, 0x3F, 0x3E, 0x09, 0x2E, 0x35, 0x28, 0x3B, 0x3D, 0x3F, 0x5A,
            0x08, 0x2F, 0x34, 0x09, 0x3F, 0x28, 0x2C, 0x33, 0x39, 0x3F, 0x5A, 0x16,
            0x35, 0x39, 0x3B, 0x36, 0x0A, 0x36, 0x3B, 0x23, 0x3F, 0x28, 0x5A, 0x13,
            0x34, 0x29, 0x2E, 0x3B, 0x34, 0x39, 0x3F, 0x5A
        };

        int po_service_census(DWORD pid, const char* module, PoSvcCensus* out) {
            memset(out, 0, sizeof(*out));
            unsigned long long t0 = GetTickCount64();
            char plain[sizeof(PO_SVC_XOR)];
            for (size_t i = 0; i < sizeof(PO_SVC_XOR); i++) plain[i] = (char)(PO_SVC_XOR[i] ^ 0x5A);
            char* names[PO_SVC_MAX] = {0};
                int nn = 0;
                // o blob comeca com o PRIMEIRO nome (sem separador antes): names[0] = plain. Errar isso pulava
                // "Players" em silencio (medido: 5 nomes em vez de 6).
                if (sizeof(PO_SVC_XOR) > 0) names[nn++] = plain;
                for (size_t i = 0; i < sizeof(PO_SVC_XOR) && nn < PO_SVC_MAX; i++)
                    if (plain[i] == 0 && i + 1 < sizeof(PO_SVC_XOR) && plain[i + 1] != 0)
                        names[nn++] = &plain[i + 1];

            unsigned long long base = 0, bend = 0;
            if (!po_modrange(pid, module, &base, &bend)) {
                snprintf(out->note, sizeof(out->note), "modulo %s ausente", module);
                out->ms = GetTickCount64() - t0; return 0;
            }
            HANDLE hp = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, pid);
            if (!hp) {
                snprintf(out->note, sizeof(out->note), "OpenProcess err=%lu", GetLastError());
                out->ms = GetTickCount64() - t0; return 0;
            }
            out->n = nn;
            unsigned long long bytes_total = 0;
            for (int k = 0; k < nn; k++) {
                PoSvcHit* h = &out->h[k];
                size_t l = strlen(names[k]);
                if (l >= sizeof(h->name)) l = sizeof(h->name) - 1;
                memcpy(h->name, names[k], l); h->name[l] = 0;
                unsigned long long rva_first[4] = {0, 0, 0, 0};
                int nfirst = 0; unsigned long long bytes = 0;
                h->hits = (unsigned)po_scan_pattern(hp, base, bend, base, (const unsigned char*)names[k], l,
                                                    1, rva_first, &nfirst, &bytes);
                h->rva0 = nfirst ? rva_first[0] : 0;
                bytes_total += bytes;
                if (nfirst) {
                    unsigned char d[32];
                    if (po_rd(hp, base + h->rva0, d, sizeof(d))) {
                        for (int i = 0; i < 32; i++) h->ctx[i] = (d[i] >= 0x20 && d[i] < 0x7F) ? (char)d[i] : '.';
                        h->ctx[32] = 0;
                    }
                    unsigned long long xr[4] = {0, 0, 0, 0};
                    po_scan_refs(hp, base, bend, base, base + h->rva0, xr, 1, &h->xref_lea, &h->xref_qword, &bytes);
                    for (int i = 0; i < 4; i++) if (xr[i]) { h->xref_rva0 = xr[i]; break; }
                }
            }
            CloseHandle(hp);
            out->bytes_scanned = bytes_total / (nn ? (unsigned long long)nn : 1);
            out->ms = GetTickCount64() - t0;
            snprintf(out->note, sizeof(out->note),
                         "%d nomes; bytes por nome ~0x%llX; texto presente NAO implica servico instanciado",
                         nn, out->bytes_scanned);
                return 1;
            }

            // ================= CENSUS_VALIDATION (READ-ONLY) =================
            // Leitura de std::string da MSVC: tamanho (nao capacidade) em +0x10; se len < 16 os bytes estao
            // inline em +0x00, senao os primeiros 8 bytes sao PONTEIRO para o heap. Ler inline sempre "funciona"
            // para nomes curtos e devolve bytes de ponteiro em nomes longos — os dois casos sao tratados.
            static int po_msvc_str(HANDLE hp, unsigned long long va, char* out, size_t cap) {
                unsigned long long sz = 0;
                if (!po_rd(hp, va + 0x10, &sz, 8)) return 0;
                unsigned int len = (unsigned int)(sz & 0xFFFFFFFFu);
                if (len == 0 || (size_t)len + 1 > cap) return 0;
                if (len < 16) { if (!po_rd(hp, va, out, len)) return 0; }
                else {
                    unsigned long long p = 0;
                    if (!po_rd(hp, va, &p, 8) || p < 0x10000) return 0;
                    if (!po_rd(hp, p, out, len)) return 0;
                }
                out[len] = 0;
                for (unsigned int i = 0; i < len; i++) if ((unsigned char)out[i] < 0x20) return 0;
                return 1;
            }

            // filhos = *(inst+0x70) -> {start,end} (ponteiros de vetor)
            static int po_children_of(HANDLE hp, unsigned long long inst, unsigned long long* s, unsigned long long* e) {
                unsigned long long v = 0;
                if (!po_rd(hp, inst + 0x70, &v, 8) || v < 0x10000) return 0;
                if (!po_rd(hp, v, s, 8) || !po_rd(hp, v + 8, e, 8)) return 0;
                if (*e <= *s) return 0;
                unsigned long long n = *e - *s;
                if (n % 8 || n > 8ULL * 200000) return 0;      // lista corrompida: aborta (teto medido)
                return 1;
            }

            // classe = *(inst+0x18) -> ClassDescriptor; nome da classe = *(cd+0x8) -> std::string
            static int po_class_of(HANDLE hp, unsigned long long inst, char* out, size_t cap) {
                unsigned long long cd = 0, sp = 0;
                if (!po_rd(hp, inst + 0x18, &cd, 8) || cd < 0x10000) return 0;
                if (!po_rd(hp, cd + 0x8, &sp, 8) || sp < 0x10000) return 0;
                return po_msvc_str(hp, sp, out, cap);
            }
            static int po_name_of(HANDLE hp, unsigned long long inst, char* out, size_t cap) {
                unsigned long long sp = 0;
                if (!po_rd(hp, inst + 0x68, &sp, 8) || sp < 0x10000) return 0;
                return po_msvc_str(hp, sp, out, cap);
            }

            int po_census_validation(DWORD pid, const char* module, unsigned long long state_va,
                                     unsigned long long gt_in, unsigned long long expect_user_id, PoCensusReport* out) {
                memset(out, 0, sizeof(*out));
                out->attempted = 1;
                out->state = state_va;
                out->gt = gt_in;
                out->expect_user_id = expect_user_id;
                unsigned long long t0 = GetTickCount64();
                if (!state_va) {
                    snprintf(out->status, sizeof(out->status), "%s", PO_CENSUS_NO_STATE);
                    snprintf(out->why, sizeof(out->why),
                             "sem lua_State validado nesta sessao: o censo comeca no state (nao ha de onde ler o gt)");
                    out->ms = GetTickCount64() - t0;
                    printf("MEASURE census: %s %s\n", out->status, out->why);
                    return 0;
                }
                HANDLE hp = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, pid);
                if (!hp) {
                    snprintf(out->status, sizeof(out->status), "%s", PO_CENSUS_NO_STATE);
                    snprintf(out->why, sizeof(out->why), "OpenProcess err=%lu", GetLastError());
                    out->ms = GetTickCount64() - t0;
                    printf("MEASURE census: %s %s\n", out->status, out->why);
                    return 0;
                }
                if (!out->gt) po_rd(hp, state_va + 0x78, &out->gt, 8);
                if (!out->gt) {
                    snprintf(out->status, sizeof(out->status), "%s", PO_CENSUS_NO_GT);
                    snprintf(out->why, sizeof(out->why), "state 0x%llX sem gt legivel em +0x78", state_va);
                    CloseHandle(hp); out->ms = GetTickCount64() - t0;
                    printf("MEASURE census: %s %s\n", out->status, out->why);
                    return 0;
                }
                unsigned long long tv = 0, val = 0; int tt = -1;
                if (!tobject_find_global(pid, module, out->gt, "game", &tv, &val, &tt)) {
                    snprintf(out->status, sizeof(out->status), "%s", PO_CENSUS_NO_GAME);
                    snprintf(out->why, sizeof(out->why),
                             "gt 0x%llX nao resolve a chave \"game\": sem TValue do DataModel nao ha raiz para a caminhada",
                             out->gt);
                    CloseHandle(hp); out->ms = GetTickCount64() - t0;
                    printf("MEASURE census: %s %s\n", out->status, out->why);
                    return 0;
                }
                out->game_tt = tt;
                if (tt != 8 || val < 0x10000) {
                    snprintf(out->status, sizeof(out->status), "%s", PO_CENSUS_NO_DM);
                    snprintf(out->why, sizeof(out->why),
                             "game tt=%d valor=0x%llX: nao e' um TObject (tt=8) com ponteiro valido", tt, val);
                    CloseHandle(hp); out->ms = GetTickCount64() - t0;
                    printf("MEASURE census: %s %s\n", out->status, out->why);
                    return 0;
                }
                out->dm = val;
                if (!po_class_of(hp, out->dm, out->dm_class, sizeof(out->dm_class)))
                    snprintf(out->dm_class, sizeof(out->dm_class), "?");
                unsigned long long s = 0, e = 0;
                if (!po_children_of(hp, out->dm, &s, &e)) {
                    snprintf(out->status, sizeof(out->status), "%s", PO_CENSUS_NO_DM);
                    snprintf(out->why, sizeof(out->why),
                             "objeto game 0x%llX (classe=%s) sem vetor de filhos legivel em +0x70", out->dm, out->dm_class);
                    CloseHandle(hp); out->ms = GetTickCount64() - t0;
                    printf("MEASURE census: %s %s\n", out->status, out->why);
                    return 0;
                }
                out->n_children_dm = (int)((e - s) / 8);
                    for (int i = 0; i < out->n_children_dm; i++) {
                        unsigned long long kid = 0;
                        if (!po_rd(hp, s + (unsigned long long)i * 8, &kid, 8) || kid < 0x10000) continue;
                        char nm[32] = {0}, cl[32] = {0};
                        int have_name = po_name_of(hp, kid, nm, sizeof(nm));
                        int have_class = po_class_of(hp, kid, cl, sizeof(cl));
                        if (!out->players && have_name && !strcmp(nm, "Players")) {
                            out->players = kid;
                            snprintf(out->players_name, sizeof(out->players_name), "%s", nm);
                        }
                        // contexto minimo na MESMA passada (nao ha' segunda varredura do DM)
                        if (!out->workspace && have_class && !strcmp(cl, "Workspace")) {
                            out->workspace = kid;
                            snprintf(out->ws_class, sizeof(out->ws_class), "%s", cl);
                        }
                        if (!out->replicated && have_class && !strcmp(cl, "ReplicatedStorage")) {
                            out->replicated = kid;
                            snprintf(out->rs_class, sizeof(out->rs_class), "%s", cl);
                        }
                    }
                    out->min_context = (out->dm && out->workspace && out->replicated) ? 1 : 0;
                if (!out->players) {
                    snprintf(out->status, sizeof(out->status), "%s", PO_CENSUS_NO_PLAYERS);
                    snprintf(out->why, sizeof(out->why),
                             "DataModel 0x%llX (classe=%s) tem %d filho(s) e nenhum com nome Players",
                             out->dm, out->dm_class, out->n_children_dm);
                    CloseHandle(hp); out->ms = GetTickCount64() - t0;
                    printf("MEASURE census: %s %s\n", out->status, out->why);
                    return 0;
                }
                unsigned long long s2 = 0, e2 = 0;
                if (!po_children_of(hp, out->players, &s2, &e2)) {
                    snprintf(out->status, sizeof(out->status), "%s", PO_CENSUS_NO_LP);
                    snprintf(out->why, sizeof(out->why), "Players 0x%llX sem vetor de filhos legivel", out->players);
                    CloseHandle(hp); out->ms = GetTickCount64() - t0;
                    printf("MEASURE census: %s %s\n", out->status, out->why);
                    return 0;
                }
                out->n_children_players = (int)((e2 - s2) / 8);
                for (int i = 0; i < out->n_children_players; i++) {
                    unsigned long long kid = 0;
                    if (!po_rd(hp, s2 + (unsigned long long)i * 8, &kid, 8) || kid < 0x10000) continue;
                    char cl[40] = {0};
                    if (!po_class_of(hp, kid, cl, sizeof(cl))) continue;
                    if (!strcmp(cl, "Player")) {
                        out->localplayer = kid;
                        snprintf(out->lp_class, sizeof(out->lp_class), "%s", cl);
                        po_name_of(hp, kid, out->lp_name, sizeof(out->lp_name));
                        break;
                    }
                }
                if (!out->localplayer) {
                    snprintf(out->status, sizeof(out->status), "%s", PO_CENSUS_NO_LP);
                    snprintf(out->why, sizeof(out->why),
                             "Players 0x%llX tem %d filho(s) e nenhum de classe Player", out->players,
                             out->n_children_players);
                    CloseHandle(hp); out->ms = GetTickCount64() - t0;
                    printf("MEASURE census: %s %s\n", out->status, out->why);
                    return 0;
                }
                // ---- 64 B do LocalPlayer (prova material) + prova de identidade na janela de 0x400
                memset(out->dump, 0, sizeof(out->dump));
                po_rd(hp, out->localplayer, out->dump, sizeof(out->dump));
                for (int i = 0; i < 64; i++) sprintf(out->dump_hex + i * 3, "%02X ", out->dump[i]);
                // A janela de busca do pai/userId e' o CABECALHO do objeto (0x100 B), nao 0x400: os primeiros
                    // 0x400 B de heap frequentemente invadem o objeto vizinho, e um ponteiro igual achado la' nao e'
                    // prova de paternidade (medido na fixture: com 0x400 apareciam 3 ocorrencias do endereco de
                    // Players — o campo do LP e os dois arrays de filhos que vivem logo depois dele).
                    const int CENSUS_WIN = 0x100;
                    out->scan_window = CENSUS_WIN;
                    unsigned char win[0x100]; int wr = po_rd(hp, out->localplayer, win, sizeof(win));
                    if (wr) {
                        int np = 0, nu = 0;
                        for (int off = 0; off + 8 <= CENSUS_WIN; off += 8) {
                            unsigned long long q = 0; memcpy(&q, win + off, 8);
                            if (q == out->players) { np++; if (!out->parent_off) out->parent_off = (unsigned)off; }
                            if (expect_user_id && q == expect_user_id) { nu++; if (!out->user_off) out->user_off = (unsigned)off; }
                        }
                        out->parent_hits = np;
                        out->user_hits = nu;
                        out->parent_ok = (np >= 1);
                        out->parent_unique = (np == 1);
                        out->user_ok = expect_user_id ? (nu >= 1) : 0;
                    }
                if (out->parent_ok && out->parent_unique && out->user_ok) {
                    snprintf(out->status, sizeof(out->status), "%s", PO_CENSUS_GO);
                    out->go = 1;
                    snprintf(out->why, sizeof(out->why),
                             "DataModel 0x%llX -> Players 0x%llX -> LocalPlayer 0x%llX (classe=%s nome=%s); "
                             "parent em +0x%llX (unico) e userId em +0x%llX", out->dm, out->players,
                             out->localplayer, out->lp_class, out->lp_name, out->parent_off, out->user_off);
                } else {
                    snprintf(out->status, sizeof(out->status), "%s", PO_CENSUS_LP_UNVERIF);
                    snprintf(out->why, sizeof(out->why),
                                     "LocalPlayer 0x%llX (classe=%s) achado, mas identidade incompleta: parent_off=+0x%llX "
                                     "hits=%d unico=%d user_off=+0x%llX hits=%d userId=0x%llX (janela 0x%X)",
                                     out->localplayer, out->lp_class, out->parent_off, out->parent_hits, out->parent_unique,
                                     out->user_off, out->user_hits, expect_user_id, out->scan_window);
                }
                CloseHandle(hp);
                out->ms = GetTickCount64() - t0;
                printf("MEASURE census: %s dm=0x%llX players=0x%llX lp=0x%llX kids=%d/%d parent=+0x%llX(hits=%d unico=%d) "
                           "user=+0x%llX(hits=%d) janela=0x%X %llu ms\n",
                           out->status, out->dm, out->players, out->localplayer, out->n_children_dm,
                           out->n_children_players, out->parent_off, out->parent_hits, out->parent_unique,
                           out->user_off, out->user_hits, out->scan_window, out->ms);
                printf("MEASURE census: dump64=%s\n", out->dump_hex);
                return out->go;
            }

            int po_census_min_context(const PoCensusReport* rep) {
                if (!rep) return 0;
                return (rep->dm && rep->workspace && rep->replicated) ? 1 : 0;
            }

            // ---------------- place_id pelo log + politica de timeout ----------------
            unsigned long long po_place_id_from_log(const char* log_dir, int* found, char* why, size_t cap) {
                if (found) *found = 0;
                if (why && cap) why[0] = 0;
                char dir[MAX_PATH];
                if (log_dir && log_dir[0]) snprintf(dir, sizeof(dir), "%s", log_dir);
                else {
                    const char* la = getenv("LOCALAPPDATA");
                    if (!la) { if (why) snprintf(why, cap, "sem LOCALAPPDATA"); return 0; }
                    snprintf(dir, sizeof(dir), "%s\\Roblox\\logs", la);
                }
                char pat[MAX_PATH + 8];
                snprintf(pat, sizeof(pat), "%s\\*.log", dir);
                WIN32_FIND_DATAA fd; memset(&fd, 0, sizeof(fd));
                HANDLE hf = FindFirstFileA(pat, &fd);
                if (hf == INVALID_HANDLE_VALUE) { if (why) snprintf(why, cap, "sem log em %s", dir); return 0; }
                char newest[MAX_PATH + 300] = {0}; FILETIME best = {0, 0};
                do {
                    if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
                    if (CompareFileTime(&fd.ftLastWriteTime, &best) > 0) {
                        best = fd.ftLastWriteTime;
                        snprintf(newest, sizeof(newest), "%s\\%s", dir, fd.cFileName);
                    }
                } while (FindNextFileA(hf, &fd));
                FindClose(hf);
                FILE* f = fopen(newest, "rb");
                if (!f) { if (why) snprintf(why, cap, "log ilegivel %s", newest); return 0; }
                fseek(f, 0, SEEK_END); long sz = ftell(f);
                long from = sz > 262144 ? sz - 262144 : 0;
                fseek(f, from, SEEK_SET);
                char* buf = (char*)malloc((size_t)(sz - from) + 1);
                if (!buf) { fclose(f); if (why) snprintf(why, cap, "sem memoria"); return 0; }
                size_t got = fread(buf, 1, (size_t)(sz - from), f);
                buf[got] = 0; fclose(f);
                const char* mark = "placeid:";
                char* hit = NULL, *q = buf;
                while ((q = strstr(q, mark)) != NULL) { hit = q; q++; }
                unsigned long long pid = 0;
                if (hit) {
                    const char* d = hit + strlen(mark);
                    while (*d == ' ') d++;
                    pid = strtoull(d, NULL, 10);
                    // teardown DEPOIS da ultima linha de join = sessao encerrada -> lobby
                    const char* tail = hit;
                    if (strstr(tail, "Tearing down")) {
                        if (why) snprintf(why, cap, "log %s: teardown apos o join -> lobby (place_id=0)",
                                          strrchr(newest, '\\') ? strrchr(newest, '\\') + 1 : newest);
                        free(buf);
                        if (found) *found = 1;
                        return 0;
                    }
                    if (why) snprintf(why, cap, "log %s: ultima linha game_join_loadtime placeid=%llu",
                                      strrchr(newest, '\\') ? strrchr(newest, '\\') + 1 : newest, pid);
                } else if (why) snprintf(why, cap, "log %s sem linha game_join_loadtime nos ultimos %ld B",
                                         strrchr(newest, '\\') ? strrchr(newest, '\\') + 1 : newest, (long)(sz - from));
                free(buf);
                if (found) *found = (hit != NULL);
                return pid;
            }

            unsigned long long po_debounce_timeout_for(unsigned long long place_id, int place_known) {
                if (!place_known) return 5000;        // desconhecido: conservador
                return place_id ? 2000 : 5000;        // join iniciado x lobby/boot
            }

// ---------------- place_id da MEMORIA do DataModel ----------------
// O OFFSET e' derivado (nunca constante por build): medido por igualdade com uma referencia (log ou
// --place-id), validado (valor plausivel) e cacheado por modulo. O que fica no cache e' o OFFSET,
// nunca o valor: valor de sessao anterior nao vale para a proxima.
static unsigned int g_place_off = 0;
void po_set_place_off(unsigned int off) { g_place_off = off; }
unsigned int po_get_place_off(void) { return g_place_off; }

static void po_place_off_path(char* out, size_t cap) {
    const char* p = getenv("HV_PLACE_OFF");
    snprintf(out, cap, "%s", (p && p[0]) ? p : "C:/hv/place_off.json");
}

int po_place_off_save(const char* module, unsigned int off) {
    char path[MAX_PATH]; po_place_off_path(path, sizeof(path));
    FILE* f = fopen(path, "wb");
    if (!f) return 0;
    fprintf(f, "{\n  \"module\": \"%s\",\n  \"place_off\": %u,\n"
               "  \"note\": \"offset MEDIDO por igualdade com referencia; valor do placeId NAO e' cacheado\"\n}\n",
            module ? module : "?", off);
    fclose(f);
    return 1;
}

int po_place_off_load(const char* module, unsigned int* off) {
    char path[MAX_PATH]; po_place_off_path(path, sizeof(path));
    FILE* f = fopen(path, "rb");
    if (!f) return 0;
    char buf[512]; size_t n = fread(buf, 1, sizeof(buf) - 1, f); fclose(f); buf[n] = 0;
    char* m = strstr(buf, "\"module\"");
    char* o = strstr(buf, "\"place_off\"");
    if (!m || !o) return 0;
    char* q = strchr(m, ':'); q = q ? strchr(q, '"') : NULL;
    char* e = q ? strchr(q + 1, '"') : NULL;
    if (!q || !e) return 0;
    char modv[128] = {0};
    size_t L = (size_t)(e - q - 1); if (L >= sizeof(modv)) L = sizeof(modv) - 1;
    memcpy(modv, q + 1, L); modv[L] = 0;
    if (module && _stricmp(modv, module)) return 0;
    char* colon = strchr(o, ':');
    if (!colon) return 0;
    unsigned int v = (unsigned)strtoul(colon + 1, NULL, 0);
    // um offset de campo no DataModel e' pequeno; fora disso o cache esta' corrompido -> refuta
    if (!v || v > 0x3FF) return 0;
    if (off) *off = v;
    return 1;
}

int po_place_id_from_memory(DWORD pid, const char* module, unsigned long long dm, unsigned long long hint,
                            unsigned long long* out_value, unsigned int* out_off, char* why, size_t cap) {
    if (out_value) *out_value = 0;
    if (out_off) *out_off = 0;
    if (why && cap) why[0] = 0;
    if (!dm) { if (why) snprintf(why, cap, "sem DataModel: nao ha' de onde ler place_id"); return 0; }
    if (!g_place_off && module) {
        unsigned int cached = 0;
        if (po_place_off_load(module, &cached)) g_place_off = cached;
    }
    HANDLE hp = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, pid);
    if (!hp) { if (why) snprintf(why, cap, "OpenProcess err=%lu", GetLastError()); return 0; }
    if (!g_place_off && hint) {                       // descoberta: mede o offset por igualdade
        unsigned char win[0x400];
        if (po_rd(hp, dm, win, sizeof(win))) {
            for (int off = 0; off + 8 <= 0x400; off += 8) {
                unsigned long long q = 0; memcpy(&q, win + off, 8);
                if (q == hint) { g_place_off = (unsigned)off; break; }
            }
        }
        if (g_place_off && module) po_place_off_save(module, g_place_off);
        if (!g_place_off) {
            CloseHandle(hp);
            if (why) snprintf(why, cap, "referencia 0x%llX nao aparece nos primeiros 0x400 B do DM 0x%llX",
                              hint, dm);
            return 0;
        }
    }
    if (!g_place_off) {
        CloseHandle(hp);
        if (why) snprintf(why, cap, "offset do placeId ainda nao medido (precisa de 1 referencia)");
        return 0;
    }
    unsigned long long v = 0;
    int ok = po_rd(hp, dm + g_place_off, &v, 8);
    CloseHandle(hp);
    if (!ok) { if (why) snprintf(why, cap, "campo +0x%X ilegivel no DM 0x%llX", g_place_off, dm); return 0; }
    if (!v || v > (1ULL << 53)) {                     // valor implausivel = offset errado: refuta
        if (why) snprintf(why, cap, "campo +0x%X = %llu nao parece placeId (offset errado?)", g_place_off, v);
        return 0;
    }
    if (out_value) *out_value = v;
    if (out_off) *out_off = g_place_off;
    if (why) snprintf(why, cap, "DM 0x%llX campo +0x%X = %llu%s", dm, g_place_off, v,
                      hint ? (v == hint ? " (igual a referencia)" : " (DIVERGE da referencia)") : "");
    return 1;
}

// ---- DM_FUNCIONAL: aceitacao por CONTEUDO (o "selo" + o filho servico), sem teste de classe ----
int dm_is_functional(DWORD pid, unsigned long long dm, unsigned long long place_expected,
                     unsigned int off_place, unsigned int off_children,
                     const char* service_name, PoDmReport* out) {
    memset(out, 0, sizeof(*out));
    out->dm = dm;
    out->place_expected = place_expected;
    out->off_place = off_place;
    out->off_children = off_children;
    snprintf(out->service_name, sizeof(out->service_name), "%s", service_name ? service_name : "Players");
    if (!dm) { snprintf(out->why, sizeof(out->why), "sem endereco de DM"); return 0; }
    HANDLE hp = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, pid);
    if (!hp) { snprintf(out->why, sizeof(out->why), "OpenProcess err=%lu", GetLastError()); return 0; }
    out->place_id = 0;
    out->place_ok = po_rd(hp, dm + off_place, &out->place_id, 8) ? 1 : 0;
    if (!out->place_ok) { snprintf(out->why, sizeof(out->why), "campo place em +0x%X ilegivel", off_place); CloseHandle(hp); return 0; }
    // (a) selo: quando um valor esperado e' dado, ele TEM de bater
    int seal = (!place_expected || out->place_id == place_expected) ? 1 : 0;
    // (b) vetor de filhos: DOIS modelos medidos, tentados em ordem —
        //   modelo 1 (cliente 0.746): vetor INLINE no objeto ({start,end,cap} em dm+off)
        //   modelo 2: dm+off e' PONTEIRO para a struct do vetor (fixture/outras builds)
        unsigned long long start = 0, end = 0, v2 = 0;
        out->vec_ok = 0; out->vec_model = 0;
        if (po_rd(hp, dm + off_children, &start, 8) && po_rd(hp, dm + off_children + 8, &end, 8) &&
            start >= 0x10000 && end > start && (end - start) % 8 == 0 && (end - start) <= 8ULL * 8192) {
            out->vec_ok = 1; out->vec_model = 1;
        } else if (po_rd(hp, dm + off_children, &v2, 8) && v2 >= 0x10000 &&
                   po_rd(hp, v2, &start, 8) && po_rd(hp, v2 + 8, &end, 8) &&
                   start >= 0x10000 && end > start && (end - start) % 8 == 0 && (end - start) <= 8ULL * 8192) {
            out->vec_ok = 1; out->vec_model = 2;
        }
        if (out->vec_ok) out->n_children = (int)((end - start) / 8);
    // (c) filho cujo NOME e' o do servico
    out->service_index = -1; out->name_ok = 0;
    if (out->vec_ok) {
        int cap = out->n_children < 4096 ? out->n_children : 4096;
        for (int i = 0; i < cap; i++) {
            unsigned long long kid = 0;
            if (!po_rd(hp, start + (unsigned long long)i * 8, &kid, 8) || kid < 0x10000) continue;
            unsigned long long sp = 0;
            if (!po_rd(hp, kid + 0x68, &sp, 8) || sp < 0x10000) continue;
            unsigned long long len = 0;
            if (!po_rd(hp, sp + 0x10, &len, 8) || !len || len > 64) continue;
            char nm[80] = {0};
            int ok = (len < 16) ? po_rd(hp, sp, nm, (size_t)len)
                                : (po_rd(hp, sp, &sp, 8) && sp >= 0x10000 && po_rd(hp, sp, nm, (size_t)len));
            if (!ok) continue;
            nm[len] = 0;
            if (!strcmp(nm, out->service_name)) {
                out->service = kid; out->service_index = i; out->name_ok = 1;
                break;
            }
        }
    }
    out->functional = (seal && out->vec_ok && out->name_ok) ? 1 : 0;
    snprintf(out->why, sizeof(out->why),
                 "DM 0x%llX selo=%d (place=%llu esperado=%llu) vetor[+0x%X,modelo %d]=%d filhos nome[+0x68]=\"%s\"%s",
                 dm, seal, out->place_id, place_expected, off_children, out->vec_model, out->n_children,
                 out->name_ok ? out->service_name : "-", out->name_ok ? "" : " (nao achei o filho)");
    CloseHandle(hp);
    printf("MEASURE dmfunc: %s functional=%d\n", out->why, out->functional);
    return out->functional;
}

// Leitura com recuo: o tamanho pedido pode atravessar o fim de uma região (na fixture a pagina e'
// de 0x4000) — pedir 0x4000 a partir do objeto falhava SEMPRE. Tenta o tamanho cheio e recua.
static unsigned long long po_rd_best(HANDLE hp, unsigned long long va, unsigned char* buf,
                                     unsigned long long want, unsigned long long floor_min) {
    for (unsigned long long n = want; n >= floor_min; n /= 2)
        if (po_rd(hp, va, buf, (size_t)n)) return n;
    return 0;
}

// ---- LocalPlayer pelo Registro de Instancias: varredura do PlayerList dentro do servico ----
// Sem "chute" de offset: o alvo e' o OBJETO que casa o selo do UserId e o back-pointer do Parent.
int dm_find_local_player(DWORD pid, unsigned long long players_va, unsigned long long uid,
                         unsigned long long window, PoPlayerReport* out) {
    memset(out, 0, sizeof(*out));
    out->players_va = players_va; out->uid = uid;
    if (!players_va || !window) { snprintf(out->why, sizeof(out->why), "sem Players/window"); return 0; }
    HANDLE hp = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, pid);
    if (!hp) { snprintf(out->why, sizeof(out->why), "OpenProcess err=%lu", GetLastError()); return 0; }
    unsigned char* buf = (unsigned char*)malloc((size_t)window);
    if (!buf) { snprintf(out->why, sizeof(out->why), "sem memoria local"); CloseHandle(hp); return 0; }
    unsigned long long got = po_rd_best(hp, players_va, buf, window, 0x200);
    if (!got) { snprintf(out->why, sizeof(out->why), "janela do Players ilegivel (0x%llX)", players_va);
                free(buf); CloseHandle(hp); return 0; }
    window = got;
    // ---- candidatos: TODO campo da janela do servico que aponte para um objeto (nao so' vetores).
    // Medido no cliente 0.747: o LocalPlayer esta em CAMPO DIRETO (+0x118) e NAO em vetor — a varredura
    // so' por elementos de vetor dava 9856 tentativas e 0 candidatos.
    unsigned int* coff = (unsigned int*)malloc(sizeof(unsigned int) * 4096);
    unsigned long long* cval = (unsigned long long*)malloc(sizeof(unsigned long long) * 4096);
    if (!coff || !cval) { free(coff); free(cval); free(buf); CloseHandle(hp); return 0; }
    int nc = 0;
    for (unsigned long long o = 0; o + 8 <= window; o += 8) {
        unsigned long long v = 0; memcpy(&v, buf + o, 8);
        if (v < 0x10000 || v > 0x7FFFFFFFFFFFULL || v == players_va) continue;
        int dup = 0;
        for (int k = 0; k < nc; k++) if (cval[k] == v) { dup = 1; break; }
        if (dup) continue;
        cval[nc] = v; coff[nc] = (unsigned int)o; nc++;
        if (nc >= 4096) break;
    }
    out->vectors_seen = nc;
    unsigned long long want = window < 0x2000 ? window : 0x2000;
    unsigned char* kb = (unsigned char*)malloc((size_t)want);
    if (!kb) { free(coff); free(cval); free(buf); CloseHandle(hp); return 0; }
    unsigned int campo_do_jogador = 0;
    for (int k = 0; k < nc; k++) {
        unsigned long long kid = cval[k];
        out->attempts++;
        unsigned long long win = po_rd_best(hp, kid, kb, want, 0x100);
        if (!win) continue;
        unsigned int off_uid = 0, off_par = 0;
        for (unsigned long long q = 0; q + 8 <= win; q += 8) {
            unsigned long long v = 0; memcpy(&v, kb + q, 8);
            if (!off_uid && uid && v == uid) off_uid = (unsigned int)q;
            if (!off_par && v == players_va) off_par = (unsigned int)q;
            if (off_uid && off_par) break;
        }
        if (off_uid && !out->uid_only) { out->uid_only = 1; out->uid_va_probe = kid; out->uid_off_probe = off_uid; }
        if (off_par) out->parent_only++;
        if (off_uid && off_par && !out->certified) {
            char nm[48] = {0};
            if (win >= 0x70) {
                unsigned long long sp = 0;
                memcpy(&sp, kb + 0x68, 8);
                if (sp >= 0x10000) {
                    unsigned long long len = 0;
                    if (po_rd(hp, sp + 0x10, &len, 8) && len && len < 40) {
                        if (len < 16) (void)po_rd(hp, sp, nm, (size_t)len);
                        else if (po_rd(hp, sp, &sp, 8) && sp >= 0x10000) (void)po_rd(hp, sp, nm, (size_t)len);
                    }
                }
            }
            out->certified = 1; out->player_va = kid; out->off_uid = off_uid; out->off_parent = off_par;
            campo_do_jogador = coff[k];
            snprintf(out->name, sizeof(out->name), "%s", nm);
        }
    }
    // ---- atribuicao do campo: se o campo cai dentro do array de um vetor da janela, publica o vetor;
    // senao o proprio campo e' o endereco do LocalPlayer no servico (medido: +0x118 no cliente 0.750).
    out->off_playerlist = campo_do_jogador;
    out->playerlist_size = 0;
    if (out->certified) {
        unsigned long long alvo = players_va + campo_do_jogador;
        for (unsigned long long o = 0; o + 16 <= window; o += 8) {
            unsigned long long st = 0, en = 0;
            memcpy(&st, buf + o, 8); memcpy(&en, buf + o + 8, 8);
            if (st < 0x10000 || en <= st || (en - st) % 8 || (en - st) > 8ULL * 4096) continue;
            if (alvo >= st && alvo < en) {
                out->off_playerlist = (unsigned int)o;
                out->playerlist_size = (int)((en - st) / 8);
                out->off_player_field = campo_do_jogador;   // o slot dentro do vetor
                break;
            }
        }
    }
    out->candidates = out->certified ? 1 : 0;
    snprintf(out->why, sizeof(out->why),
             "Players 0x%llX campos=%d tentativas=%d com_uid=%d com_parent=%d 1o_uid=0x%llX@+0x%X "
             "campo_do_jogador=+0x%X vetor=+0x%X/%d%s%s", players_va, nc, out->attempts, out->uid_only,
             out->parent_only, out->uid_va_probe, out->uid_off_probe, campo_do_jogador,
             out->off_playerlist, out->playerlist_size,
             out->certified ? " -> CERTIFICADO" : " -> NAO CERTIFICADO",
             out->certified ? "" : " (nenhum objeto com UserId E Parent)");
    printf("MEASURE player: %s certified=%d player=0x%llX campo=+0x%X off_uid=0x%X off_parent=0x%X "
           "vetor=+0x%X/%d nome=\"%s\"\n", out->why, out->certified, out->player_va, campo_do_jogador,
           out->off_uid, out->off_parent, out->off_playerlist, out->playerlist_size, out->name);
    free(kb); free(coff); free(cval); free(buf); CloseHandle(hp);
    return out->certified;
}

// ================== Sistema de Gestao de Assinaturas (dirigido por dados) ==================
// O mapa build_signatures.json e' a FONTE: nada aqui carrega offset fixo de codigo. Se a build do
// cliente nao estiver no mapa -> fail-closed ERROR_UNKNOWN_BUILD; se estiver mas faltar o campo
// necessario -> ERROR_INCOMPLETE_SIGNATURE. A derivacao (po_derive_vm_functions) usa o throw como
// ancora e desambigua o f_call por XREF — AOB sozinha NAO certifica (medido: a AOB de 11 B de f_call
// tem 3 ocorrencias na .text de 0.747.0.377).

static const char* po_json_str(const char* blk, const char* key, char* out, size_t cap) {
    char pat[64]; snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char* v = strstr(blk, pat);
    if (!v) { if (cap) out[0] = 0; return NULL; }
    v = strchr(v + strlen(pat), ':');
    if (!v) { if (cap) out[0] = 0; return NULL; }
    v++;
    while (*v == ' ' || *v == '\t' || *v == '\n' || *v == '\r') v++;
    if (*v == 'n') { if (cap) out[0] = 0; return NULL; }          // null
    if (*v == '"') {
        v++;
        size_t i = 0;
        while (*v && *v != '"' && i + 1 < cap) out[i++] = *v++;
        out[i] = 0;
        return out;
    }
    size_t i = 0;
    while ((*v >= '0' && *v <= '9') || *v == '-') { if (i + 1 < cap) out[i++] = *v; v++; }
    out[i] = 0;
    return out;
}
static int po_json_ull(const char* blk, const char* key, unsigned long long* out) {
    char b[48]; if (!po_json_str(blk, key, b, sizeof(b)) || !b[0]) return 0;
    *out = strtoull(b, NULL, 10); return 1;
}
static int po_json_hex_aob(const char* blk, const char* key, unsigned char* out, int* outlen) {
    char b[80]; if (!po_json_str(blk, key, b, sizeof(b)) || !b[0]) return 0;
    int n = 0, hi = -1;
    for (const char* p = b; *p; p++) {
        int d;
        if (*p >= '0' && *p <= '9') d = *p - '0';
        else if (*p >= 'a' && *p <= 'f') d = *p - 'a' + 10;
        else if (*p >= 'A' && *p <= 'F') d = *p - 'A' + 10;
        else continue;
        if (hi < 0) hi = d; else { if (n < 32) out[n++] = (unsigned char)((hi << 4) | d); hi = -1; }
    }
    *outlen = n; return n > 0;
}

int po_load_build_signatures(const char* path, PoBuildSig* out, int max) {
    FILE* f = fopen(path, "rb");
    if (!f) return -1;
    fseek(f, 0, SEEK_END); long sz = ftell(f); fseek(f, 0, SEEK_SET);
    if (sz <= 0 || sz > 4 * 1024 * 1024) { fclose(f); return -1; }
    char* buf = (char*)malloc((size_t)sz + 1);
    if (!buf) { fclose(f); return -1; }
    size_t got = fread(buf, 1, (size_t)sz, f); buf[got] = 0; fclose(f);
    int n = 0;
    const char* p = buf;
    while (n < max && (p = strstr(p, "\"build_id\"")) != NULL) {
        PoBuildSig* s = &out[n];
        memset(s, 0, sizeof(*s));
        po_json_str(p, "build_id", s->build_id, sizeof(s->build_id));
        s->has_hash = po_json_str(p, "hash", s->hash, sizeof(s->hash)) && s->hash[0];
        s->has_place_id = po_json_ull(p, "off_place_id", &s->off_place_id);
        s->has_children = po_json_ull(p, "off_children", &s->off_children);
        s->has_uid      = po_json_ull(p, "off_uid", &s->off_uid);
        s->has_parent   = po_json_ull(p, "off_parent", &s->off_parent);
        s->has_throw    = po_json_ull(p, "throw_rva", &s->throw_rva);
        s->has_rawrun   = po_json_ull(p, "rawrun_rva", &s->rawrun_rva);
        s->has_f_call   = po_json_ull(p, "f_call_rva", &s->f_call_rva);
        unsigned long long dv = 0;
        s->has_delta = po_json_ull(p, "delta_rawrun_throw", &dv); s->delta_rawrun_throw = (long long)dv;
        po_json_hex_aob(p, "aob_throw", s->aob_throw, &s->aob_throw_len);
        po_json_hex_aob(p, "aob_rawrun", s->aob_rawrun, &s->aob_rawrun_len);
        po_json_hex_aob(p, "aob_f_call", s->aob_f_call, &s->aob_f_call_len);
        po_json_str(p, "measured", s->measured, sizeof(s->measured));
        n++;
        p++;
    }
    free(buf);
    return n;
}

const PoBuildSig* po_build_sig_find(const PoBuildSig* list, int n, const char* build_id) {
    if (!list || !build_id || !build_id[0]) return NULL;
    for (int i = 0; i < n; i++) if (!strcmp(list[i].build_id, build_id)) return &list[i];
    return NULL;
}

// --- varredura por regioes (uma leitura unica grande falha: medido, 1 MB falha onde 16 B passa) ---
static unsigned long long po_scan_patterns(HANDLE hp, unsigned long long base, unsigned long long size,
                                           const unsigned char** pats, const int* plens, int npats,
                                           unsigned long long* hits, int maxhits, int* hit_counts,
                                           unsigned long long* e8_sites, unsigned long long* e8_tgt,
                                           int max_e8, int* n_e8,
                                           unsigned long long* lea_sites, unsigned long long* lea_tgt,
                                           int max_lea, int* n_lea) {
    unsigned long long scanned = 0, a = base, end = base + size;
    unsigned char* chunk = (unsigned char*)malloc(0x10000 + 16);
    if (!chunk) return 0;
    while (a < end) {
        MEMORY_BASIC_INFORMATION mbi; memset(&mbi, 0, sizeof(mbi));
        if (!VirtualQueryEx(hp, (LPCVOID)(ULONG_PTR)a, &mbi, sizeof(mbi))) break;
        unsigned long long b0 = (unsigned long long)(ULONG_PTR)mbi.BaseAddress;
        unsigned long long rs = (unsigned long long)mbi.RegionSize;
        if (!rs) break;
        if (b0 + rs > end) rs = end - b0;
        if (mbi.State == MEM_COMMIT && !(mbi.Protect & PAGE_GUARD) && !(mbi.Protect & PAGE_NOACCESS)) {
            unsigned long long off = 0;
            while (off < rs) {
                size_t n = (size_t)((rs - off) < 0x10000 ? (rs - off) : 0x10000);
                SIZE_T g = 0;
                if (ReadProcessMemory(hp, (LPCVOID)(ULONG_PTR)(b0 + off), chunk, n, &g) && g == n) {
                    scanned += n;
                    for (int k = 0; k < npats; k++) {
                        if (plens[k] <= 0) continue;
                        for (size_t i = 0; i + (size_t)plens[k] <= n; i++) {
                            if (chunk[i] != pats[k][0]) continue;
                            if (memcmp(chunk + i, pats[k], (size_t)plens[k])) continue;
                            if (hit_counts[k] < maxhits) hits[(size_t)k * (size_t)maxhits + hit_counts[k]] = (b0 + off + i) - base;
                            hit_counts[k]++;
                        }
                    }
                    for (size_t i = 0; i + 8 < n; i++) {
                        unsigned long long rva = (b0 + off + i) - base;
                        if (chunk[i] == 0xE8 && *n_e8 < max_e8) {
                            int d = 0; memcpy(&d, chunk + i + 1, 4);
                            e8_sites[*n_e8] = rva;
                            e8_tgt[*n_e8] = (unsigned long long)((long long)rva + 5 + d);
                            (*n_e8)++;
                        } else if (chunk[i] == 0x48 && chunk[i+1] == 0x8D && chunk[i+2] == 0x15 && *n_lea < max_lea) {
                            int d = 0; memcpy(&d, chunk + i + 3, 4);
                            lea_sites[*n_lea] = rva;
                            lea_tgt[*n_lea] = (unsigned long long)((long long)rva + 7 + d);
                            (*n_lea)++;
                        }
                    }
                }
                off += n;
            }
        }
        a = b0 + rs;
    }
    free(chunk);
    return scanned;
}

int po_derive_vm_functions(DWORD pid, const char* module, const PoBuildSig* ref, PoDeriveReport* out) {
    memset(out, 0, sizeof(*out));
    unsigned long long lo = 0, hi = 0;
    if (!po_modrange(pid, module, &lo, &hi)) { snprintf(out->error, sizeof(out->error), "ERROR_MODULE"); return 0; }
    HANDLE hp = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, pid);
    if (!hp) { snprintf(out->error, sizeof(out->error), "ERROR_OPEN"); return 0; }
    out->base = lo;
    unsigned char a_th[32], a_rr[32], a_fc[32]; int l_th = 0, l_rr = 0, l_fc = 0;
    unsigned char b_th[32] = {0x48,0x83,0xEC,0x58,0x44,0x8B,0xC2,0x48,0x8B,0xD1,0x48,0x8D,0x4C,0x24,0x20};
    unsigned char b_rr[32] = {0x48,0x89,0x4C,0x24,0x08,0x48,0x83,0xEC,0x38,0x48,0x8B,0xC2};
    unsigned char b_fc[32] = {0x40,0x53,0x55,0x56,0x48,0x81,0xEC,0x80,0x00,0x00,0x00};
    if (ref && ref->aob_throw_len) { memcpy(a_th, ref->aob_throw, ref->aob_throw_len); l_th = ref->aob_throw_len; }
    else { memcpy(a_th, b_th, 15); l_th = 15; }
    if (ref && ref->aob_rawrun_len) { memcpy(a_rr, ref->aob_rawrun, ref->aob_rawrun_len); l_rr = ref->aob_rawrun_len; }
    else { memcpy(a_rr, b_rr, 12); l_rr = 12; }
    if (ref && ref->aob_f_call_len) { memcpy(a_fc, ref->aob_f_call, ref->aob_f_call_len); l_fc = ref->aob_f_call_len; }
    else { memcpy(a_fc, b_fc, 11); l_fc = 11; }

    size_t maxh = 64;
    unsigned long long* hits = (unsigned long long*)calloc((size_t)3 * maxh, sizeof(unsigned long long));
    int hc[3] = {0, 0, 0};
    size_t max_e8 = 400000, max_lea = 400000;
    unsigned long long* e8s = (unsigned long long*)malloc(max_e8 * sizeof(unsigned long long));
    unsigned long long* e8t = (unsigned long long*)malloc(max_e8 * sizeof(unsigned long long));
    unsigned long long* lds = (unsigned long long*)malloc(max_lea * sizeof(unsigned long long));
    unsigned long long* ldt = (unsigned long long*)malloc(max_lea * sizeof(unsigned long long));
    int n_e8 = 0, n_lea = 0;
    if (hits && e8s && e8t && lds && ldt) {
        const unsigned char* pats[3] = { a_th, a_rr, a_fc };
        int plens[3] = { l_th, l_rr, l_fc };
        out->scanned = po_scan_patterns(hp, lo, hi - lo, pats, plens, 3, hits, (int)maxh, hc,
                                        e8s, e8t, (int)max_e8, &n_e8, lds, ldt, (int)max_lea, &n_lea);
    }
    out->throw_hits = hc[0];
    out->rawrun_hits = hc[1];
    out->fcall_aob_hits = hc[2];
    // throw: aceito SO' se UNICO (a AOB de 16 B e' exata; >1 = build diferente do mapa)
    if (hc[0] == 1) out->throw_rva = hits[0];
    // rawrun: AOB unica E delta coerente com o mapa (fail-closed se discordar).
    // MEDIDO na 0.748 (063): a AOB de 12 B do rawrun passou a dar 2 hits depois do update — nesse caso
    // desambigua pelo DELTA do mapa (throw + delta), exigindo que UM hit case o delta. Se nenhum casar
    // ou mais de um casar -> fail-closed (nada de escolher "o primeiro").
    if (hc[1] == 1) {
        out->rawrun_rva = hits[maxh];
        out->delta_rawrun_throw = (out->throw_rva && out->rawrun_rva)
                                ? (long long)out->rawrun_rva - (long long)out->throw_rva : 0;
        if (ref && ref->has_delta && out->rawrun_rva && out->delta_rawrun_throw != ref->delta_rawrun_throw) {
            snprintf(out->error, sizeof(out->error), "ERROR_DELTA_MISMATCH");
            out->rawrun_rva = 0;
        }
    } else if (hc[1] > 1 && out->throw_rva && ref && ref->has_delta) {
        int match = 0; unsigned long long chosen = 0;
        for (int k = 0; k < hc[1]; k++) {
            unsigned long long cand = hits[maxh + k];
            if ((long long)cand - (long long)out->throw_rva == ref->delta_rawrun_throw) { match++; chosen = cand; }
        }
        if (match == 1) {
            out->rawrun_rva = chosen;
            out->delta_rawrun_throw = (long long)chosen - (long long)out->throw_rva;
            out->rawrun_disambiguated_by_delta = 1;
            printf("MEASURE derive: rawrun AOB com %d hits -> escolhido 0x%llX pelo delta %lld\n",
                   hc[1], chosen, (long long)ref->delta_rawrun_throw);
        } else {
            snprintf(out->error, sizeof(out->error), "ERROR_RAWRUN_AMBIGUOUS");
            printf("MEASURE derive: rawrun AOB com %d hits e %d casam o delta -> fail-closed\n", hc[1], match);
        }
    }
    // f_call: AOB pode dar varios; desambigua por XREF a luaD_rawrunprotected (o Pfunc no `lea rdx`)
    out->fcall_xref_sites = 0;
    if (out->rawrun_rva && hc[2] >= 1) {
        unsigned long long best = 0; int best_sites = 0, empates = 0;
        for (int k = 0; k < hc[2] && k < (int)maxh; k++) {
            unsigned long long cand = hits[(size_t)2 * maxh + k];
            int sites = 0;
            for (int i = 0; i < n_lea; i++) {
                if (ldt[i] != cand) continue;
                for (int j = 0; j < n_e8; j++)
                    if (e8t[j] == out->rawrun_rva && e8s[j] >= lds[i] && e8s[j] <= lds[i] + 24) { sites++; break; }
            }
            if (sites > best_sites) { best_sites = sites; best = cand; empates = 1; }
            else if (sites == best_sites && sites > 0) empates++;
        }
        out->fcall_xref_sites = best_sites;
        if (best_sites == 1 && empates == 1) out->f_call_rva = best;
        else if (best_sites > 1) snprintf(out->error, sizeof(out->error), "ERROR_FCALL_AMBIGUOUS");
    }
    out->ok = (out->throw_rva && out->rawrun_rva && out->f_call_rva) ? 1 : 0;
    if (!out->ok && !out->error[0]) snprintf(out->error, sizeof(out->error), "ERROR_DERIVE_INCOMPLETE");
    int ref_match = 0;
    if (ref && ref->has_throw && ref->has_rawrun && ref->has_f_call)
        ref_match = (ref->throw_rva == out->throw_rva && ref->rawrun_rva == out->rawrun_rva &&
                     ref->f_call_rva == out->f_call_rva) ? 1 : 0;
    snprintf(out->verdict, sizeof(out->verdict),
             "throw=0x%llX(hits=%d) rawrun=0x%llX(hits=%d delta=%lld) f_call=0x%llX(aob_hits=%d xref=%d) "
             "scanned=%.1fMB mapa=%s",
             out->throw_rva, hc[0], out->rawrun_rva, hc[1], out->delta_rawrun_throw, out->f_call_rva,
             hc[2], out->fcall_xref_sites, out->scanned / 1048576.0, ref_match ? "IGUAL" : "DIVERGE");
    free(hits); free(e8s); free(e8t); free(lds); free(ldt);
    CloseHandle(hp);
    return out->ok;
}

// Escreve os RVAs derivados no mapa local (--update-signatures). Reescreve o arquivo inteiro a partir da
// lista carregada + a entrada atualizada, preservando as demais entradas.
int po_update_signatures(const char* path, const PoBuildSig* list, int n, const char* build_id,
                         const PoDeriveReport* d, char* why, size_t cap) {
    FILE* f = fopen(path, "wb");
    if (!f) { snprintf(why, cap, "nao abriu %s", path); return 0; }
    int upd = 0;
    int append_new = (d && d->ok) ? 1 : 0;                 // build fora do mapa: a derivacao ENTRA no arquivo
    for (int i = 0; i < n; i++) if (!strcmp(list[i].build_id, build_id)) append_new = 0;
    fprintf(f, "{\n  \"_comment\": \"Mapa de builds do hv-1 (auto-calibrado/atualizado). null = nao medido.\",\n"
               "  \"_schema\": 1,\n  \"builds\": [\n");
    for (int i = 0; i < n; i++) {
        const PoBuildSig* s = &list[i];
        int is_t = !strcmp(s->build_id, build_id);
        if (is_t) upd = 1;
        fprintf(f, "    {\n      \"build_id\": \"%s\",\n", s->build_id);
        if (s->has_hash) fprintf(f, "      \"hash\": \"%s\",\n", s->hash);
        else             fprintf(f, "      \"hash\": null,\n");
        if (s->has_place_id) fprintf(f, "      \"off_place_id\": %llu,\n", s->off_place_id);
        else                 fprintf(f, "      \"off_place_id\": null,\n");
        if (s->has_children) fprintf(f, "      \"off_children\": %llu,\n", s->off_children);
        else                 fprintf(f, "      \"off_children\": null,\n");
        if (s->has_uid) fprintf(f, "      \"off_uid\": %llu,\n", s->off_uid);
        else            fprintf(f, "      \"off_uid\": null,\n");
        if (s->has_parent) fprintf(f, "      \"off_parent\": %llu,\n", s->off_parent);
        else               fprintf(f, "      \"off_parent\": null,\n");
        if (is_t && d && d->ok) {
            fprintf(f, "      \"throw_rva\": %llu,\n      \"rawrun_rva\": %llu,\n      \"f_call_rva\": %llu,\n"
                       "      \"delta_rawrun_throw\": %lld,\n"
                       "      \"measured\": \"derivado por po_derive_vm_functions em %s (throw hits=%d, rawrun hits=%d, f_call aob=%d xref=%d)\"\n",
                    d->throw_rva, d->rawrun_rva, d->f_call_rva, d->delta_rawrun_throw, build_id,
                    d->throw_hits, d->rawrun_hits, d->fcall_aob_hits, d->fcall_xref_sites);
        } else {
            if (s->has_throw) fprintf(f, "      \"throw_rva\": %llu,\n", s->throw_rva);
            else              fprintf(f, "      \"throw_rva\": null,\n");
            if (s->has_rawrun) fprintf(f, "      \"rawrun_rva\": %llu,\n", s->rawrun_rva);
            else               fprintf(f, "      \"rawrun_rva\": null,\n");
            if (s->has_f_call) fprintf(f, "      \"f_call_rva\": %llu,\n", s->f_call_rva);
            else               fprintf(f, "      \"f_call_rva\": null,\n");
            if (s->has_delta) fprintf(f, "      \"delta_rawrun_throw\": %lld,\n", s->delta_rawrun_throw);
            else              fprintf(f, "      \"delta_rawrun_throw\": null,\n");
            fprintf(f, "      \"measured\": \"%s\"\n", s->measured);
        }
        fprintf(f, "    }%s\n", (i + 1 < n || append_new) ? "," : "");
    }
    if (append_new) {
        fprintf(f, "    {\n      \"build_id\": \"%s\",\n      \"hash\": null,\n"
                   "      \"off_place_id\": null,\n      \"off_children\": null,\n"
                   "      \"off_uid\": null,\n      \"off_parent\": null,\n"
                   "      \"throw_rva\": %llu,\n      \"rawrun_rva\": %llu,\n      \"f_call_rva\": %llu,\n"
                   "      \"delta_rawrun_throw\": %lld,\n"
                   "      \"measured\": \"AUTO-CALIBRADO pela ancora do throw em %s (throw hits=%d, rawrun hits=%d, f_call aob=%d xref=%d). off_* NAO medidos: meca os campos do DM/do jogador nesta build\"\n    }\n",
                build_id, d->throw_rva, d->rawrun_rva, d->f_call_rva, d->delta_rawrun_throw, build_id,
                d->throw_hits, d->rawrun_hits, d->fcall_aob_hits, d->fcall_xref_sites);
        upd = 1;
    }
    fprintf(f, "  ]\n}\n");
    fclose(f);
    if (why && cap) snprintf(why, cap, "%s (%s)", upd ? "entrada atualizada/nova" : "nada a atualizar", path);
    return upd;
}

// ---- UID da sessao: MEMORIA vence o log ----
// Certifica o LocalPlayer pelo back-pointer do Parent e le o UserId do proprio objeto (off_uid do mapa).
// Se o uid do hint divergir do que esta na memoria -> WARNING_UID_MISMATCH e a MEMORIA e' a verdade.
int po_extract_session_uid(DWORD pid, unsigned long long players_va, unsigned long long uid_hint,
                           unsigned int off_uid, unsigned int off_parent, PoSessionUid* out) {
    memset(out, 0, sizeof(*out));
    out->uid_hint = uid_hint; out->players_va = players_va; out->off_uid = off_uid; out->off_parent = off_parent;
    if (!players_va || !off_parent) { snprintf(out->why, sizeof(out->why), "sem Players/off_parent (mapa incompleto)"); return 0; }
    HANDLE hp = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, pid);
    if (!hp) { snprintf(out->why, sizeof(out->why), "OpenProcess err=%lu", GetLastError()); return 0; }
    unsigned char* buf = (unsigned char*)malloc(0x8000);
    if (!buf) { CloseHandle(hp); return 0; }
    unsigned long long got = po_rd_best(hp, players_va, buf, 0x8000, 0x200);
    if (!got) { snprintf(out->why, sizeof(out->why), "janela do Players ilegivel"); free(buf); CloseHandle(hp); return 0; }
    unsigned long long cands[64]; int nc = 0;
    for (unsigned long long o = 0; o + 8 <= got; o += 8) {
        unsigned long long v = 0; memcpy(&v, buf + o, 8);
        if (v < 0x10000 || v > 0x7FFFFFFFFFFFULL || v == players_va) continue;
        int dup = 0; for (int i = 0; i < nc; i++) if (cands[i] == v) { dup = 1; break; }
        if (!dup && nc < 64) cands[nc++] = v;
    }
    unsigned char* ob = (unsigned char*)malloc(0x1000);
    unsigned long long found = 0; unsigned long long uid_mem = 0; int n_uid = 0, n_par = 0;
    if (ob) {
        for (int i = 0; i < nc; i++) {
            unsigned long long win = po_rd_best(hp, cands[i], ob, 0x1000, 0x100);
            if (!win) continue;
            unsigned long long par = 0, u = 0;
            if (off_parent + 8 <= win && off_uid + 8 <= win) {
                memcpy(&par, ob + off_parent, 8); memcpy(&u, ob + off_uid, 8);
                if (par == players_va) { n_par++; if (u && u < 0xFFFFFFFFFULL) { n_uid++; found = cands[i]; uid_mem = u; } }
            }
        }
    }
    free(ob); free(buf); CloseHandle(hp);
    out->candidates = n_par;
    if (n_uid == 1) {
        out->ok = 1; out->player_va = found; out->uid_memory = uid_mem;
        out->mismatch = (uid_hint && uid_hint != uid_mem) ? 1 : 0;
        snprintf(out->why, sizeof(out->why), "LocalPlayer 0x%llX uid_memoria=%llu uid_hint=%llu%s",
                 found, uid_mem, uid_hint, out->mismatch ? " WARNING_UID_MISMATCH (memoria vence)" : "");
    } else {
        snprintf(out->why, sizeof(out->why),
                 "LocalPlayer nao certificado: %d objetos com Parent, %d com uid (exige exatamente 1)", n_par, n_uid);
    }
    printf("MEASURE uid: ok=%d player=0x%llX uid_mem=%llu uid_hint=%llu mismatch=%d (%d com parent, %d com uid)\n",
           out->ok, out->player_va, out->uid_memory, out->uid_hint, out->mismatch, n_par, n_uid);
    return out->ok;
}

// ================== DRIFT TOLERANCE: certificacao por CONTEUDO com janela ==================
// O certificador por posicao exata (po_extract_session_uid) exige off_uid/off_parent do mapa. Se a
// build desloca um campo em +8 bytes, ele falha fechado — e' o que este caminho resolve: procura o par
// (parent == Players, UserId plausivel) numa JANELA de +-span ao redor dos offsets conhecidos, dentro do
// MESMO objeto, e exige unicidade. O criterio continua sendo CONTEUDO (o parent aponta para o servico e
// o uid e' um id de 40 bits), nao a posicao: e' o "fingerprint estrutural" da hierarquia
// Players -> LocalPlayer -> UserId.
int po_extract_session_uid_fuzzy(DWORD pid, unsigned long long players_va, unsigned long long uid_hint,
                                 unsigned int off_uid_hint, unsigned int off_parent_hint, int span,
                                 PoFuzzyReport* out) {
    memset(out, 0, sizeof(*out));
    out->players_va = players_va; out->uid_hint = uid_hint;
    out->off_uid_hint = off_uid_hint; out->off_parent_hint = off_parent_hint; out->span = span;
    if (!players_va || !off_parent_hint || span < 0) { snprintf(out->why, sizeof(out->why), "parametros"); return 0; }
    HANDLE hp = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, pid);
    if (!hp) { snprintf(out->why, sizeof(out->why), "OpenProcess err=%lu", GetLastError()); return 0; }
    unsigned char* buf = (unsigned char*)malloc(0x8000);
    unsigned char* ob = (unsigned char*)malloc(0x2000);
    unsigned long long got = buf ? po_rd_best(hp, players_va, buf, 0x8000, 0x200) : 0;
    if (!got || !ob) { snprintf(out->why, sizeof(out->why), "janela do Players ilegivel"); free(buf); free(ob); CloseHandle(hp); return 0; }
    unsigned long long cands[128]; int nc = 0;
    for (unsigned long long o = 0; o + 8 <= got && nc < 128; o += 8) {
        unsigned long long v = 0; memcpy(&v, buf + o, 8);
        if (v < 0x10000 || v > 0x7FFFFFFFFFFFULL || v == players_va) continue;
        int dup = 0; for (int i = 0; i < nc; i++) if (cands[i] == v) { dup = 1; break; }
        if (!dup) cands[nc++] = v;
    }
    int hits = 0; unsigned long long best_obj = 0, best_uid = 0; unsigned int bo = 0, bp = 0; int best_dist = 1 << 30;
    for (int i = 0; i < nc; i++) {
        unsigned long long win = po_rd_best(hp, cands[i], ob, 0x2000, 0x100);
        if (!win) continue;
        // parent: qualquer qword == Players dentro da janela +-span do offset conhecido
        int par_off = -1, uid_off = -1; unsigned long long uid_val = 0;
        for (int d = -span; d <= span; d += 8) {
            long long q = (long long)off_parent_hint + d;
            if (q < 0 || (unsigned long long)q + 8 > win) continue;
            unsigned long long v = 0; memcpy(&v, ob + q, 8);
            if (v == players_va) { par_off = (int)q; break; }
        }
        if (par_off < 0) continue;
        for (int d = -span; d <= span; d += 8) {
            long long q = (long long)off_uid_hint + d;
            if (q < 0 || (unsigned long long)q + 8 > win) continue;
            unsigned long long v = 0; memcpy(&v, ob + q, 8);
            if (!v || v > 0xFFFFFFFFFFULL) continue;
            if (uid_hint && v != uid_hint) continue;      // com hint, o uid tem de bater
            uid_off = (int)q; uid_val = v; break;
        }
        if (uid_off < 0) continue;
        hits++;
        int dist = abs(uid_off - (int)off_uid_hint) + abs(par_off - (int)off_parent_hint);
        if (dist < best_dist) { best_dist = dist; best_obj = cands[i]; best_uid = uid_val; bo = (unsigned)uid_off; bp = (unsigned)par_off; }
    }
    free(ob); free(buf); CloseHandle(hp);
    out->candidates = hits; out->matched = hits;
    if (hits == 1) {
        out->ok = 1; out->player_va = best_obj; out->uid_memory = best_uid;
        out->off_uid = bo; out->off_parent = bp;
        out->drifted = (bo != off_uid_hint || bp != off_parent_hint) ? 1 : 0;
        snprintf(out->why, sizeof(out->why),
                 "LocalPlayer 0x%llX por CONTEUDO: uid=+0x%X (hint +0x%X) parent=+0x%X (hint +0x%X) drift=%d banda=%d",
                 best_obj, bo, off_uid_hint, bp, off_parent_hint, out->drifted, best_dist);
        printf("MEASURE fuzzy: %s\n", out->why);
    } else {
        snprintf(out->why, sizeof(out->why),
                 "nao certificado por conteudo: %d candidato(s) com (parent,uid) na janela de +-%d B", hits, span);
        printf("MEASURE fuzzy: %s\n", out->why);
    }
    return out->ok;
}

// ================== SESSION STATE MACHINE (mudanca de mundo) ==================
// Estados: 0=INIT, 1=WORLD (place conhecido), 2=RESETTING, 3=WORLD_NOVO.
// Ao ver place diferente: limpa as ancoras do place antigo, re-certifica o LocalPlayer e re-injeta o
// Core Runtime. O estado do script do usuario (globais) e' preservado quando o recert devolve o mesmo uid.
int po_session_step(PoSessionState* st, unsigned long long place_now,
                    int (*recert)(void*), int (*reinject)(void*), int (*clear_anchors)(void*),
                    void* ctx, char* why, size_t cap) {
    if (!st->state) { st->state = 1; st->place_id = place_now; st->recerts++; snprintf(why, cap, "INIT place=%llu", place_now); return 1; }
    if (place_now == st->place_id && st->state == 1) { st->stable_ticks++; snprintf(why, cap, "WORLD place=%llu estavel (%d ticks)", place_now, st->stable_ticks); return 1; }
    if (place_now != st->place_id) {
        st->state = 2; st->last_place = st->place_id; st->place_id = place_now; st->resets++;
        int anchors_old = clear_anchors ? clear_anchors(ctx) : 0;     // 1) limpa ancoras do mundo antigo (callback)
        int rc = recert ? recert(ctx) : 0;                            // 2) re-certifica o LocalPlayer
        int ri = reinject ? reinject(ctx) : 0;                        // 3) re-injeta o Core Runtime
        st->anchors_cleared += anchors_old; st->recerts += rc ? 1 : 0; st->reinjects += ri ? 1 : 0;
        st->state = (rc && ri) ? 3 : 4;                               // 3=WORLD_NOVO OK, 4=FAIL
        snprintf(why, cap, "%s place %llu -> %llu (ancoras_limpas=%d recert=%d reinject=%d)",
                 (rc && ri) ? "RESET_OK" : "RESET_FAIL", st->last_place, place_now, anchors_old, rc, ri);
        printf("MEASURE session: %s\n", why);
        return (rc && ri) ? 1 : 0;
    }
    snprintf(why, cap, "estado=%d sem mudanca de mundo", st->state);
    return 1;
}

// ================== ZERO-CONFIG: pre-processamento do script do usuario ==================
// O usuario escreve so' a logica. Se o blob NAO tiver o Core Runtime (target/lock/resolver), o loader
// injeta: marca core_injected=1 e liga os modulos do namespace no mapa, antes de executar.
int po_preproc_script(const unsigned char* blob, int len, PoPreprocReport* out) {
    memset(out, 0, sizeof(*out));
    if (!blob || len <= 0) { snprintf(out->why, sizeof(out->why), "sem blob"); return 0; }
    for (int i = 0; i + 4 < len; i++) {
        if (!out->has_target && !memcmp(blob + i, "_hv1_target_pos", 15)) out->has_target = 1;
        if (!out->has_lock && !memcmp(blob + i, "_hv1_lock", 9)) out->has_lock = 1;
        // o uso do lock tambem vale pelo NOME DO MODULO (require("_hv1_modules.cframe_lock"))
        if (!out->has_lock && !memcmp(blob + i, "cframe_lock", 11)) out->has_lock = 1;
        if (!out->has_resolver && !memcmp(blob + i, "_hv1_modules.", 13)) { out->has_resolver = 1; out->sites++; }
    }
    out->core_injected = (!out->has_target || !out->has_lock) ? 1 : 0;
    snprintf(out->why, sizeof(out->why),
             "target=%d lock=%d resolver=%d (sites=%d) -> core_injected=%d",
             out->has_target, out->has_lock, out->has_resolver, out->sites, out->core_injected);
    printf("MEASURE preproc: %s\n", out->why);
    return out->core_injected;
}// leitura guardada local: production_optimizer.cpp tambem e' compilado no state_scanner, que NAO
// linka lua_executor.cpp — entao o degrau 3 nao pode depender do sm_read de la.
static int po_safe_read(HANDLE hp, unsigned long long va, unsigned char* dst, size_t n) {
    MEMORY_BASIC_INFORMATION mbi; memset(&mbi, 0, sizeof(mbi));
    if (!VirtualQueryEx(hp, (LPCVOID)(ULONG_PTR)va, &mbi, sizeof(mbi))) return 0;
    if (mbi.State != MEM_COMMIT || (mbi.Protect & PAGE_NOACCESS) || (mbi.Protect & PAGE_GUARD)) return 0;
    unsigned long long b0 = (unsigned long long)(ULONG_PTR)mbi.BaseAddress, rs = (unsigned long long)mbi.RegionSize;
    if (va + n > b0 + rs) return 0;
    SIZE_T g = 0;
    return ReadProcessMemory(hp, (LPCVOID)(ULONG_PTR)va, dst, n, &g) && g == n;
}

// ================== SIGNATURE FALLBACK CHAIN ==================
// Tres degraus, do mais forte ao mais fraco, cada um com a SUA validacao:
//   1. AOB exata (15 B do luaD_throw)                      -> exige 1 hit
//   2. fingerprint estrutural (nucleo 48 83 EC 58 44 8B C2) -> exige 1 hit com <=2 bytes divergentes
//   3. anchored guess (ultimo RVA conhecido + drift 0..64)  -> exige prologo plausivel no destino
// O relatorio diz QUAL degrau venceu e por que os anteriores falharam — nada de "achou" sem criterio.
static int po_scan_bytes(HANDLE hp, unsigned long long base, unsigned long long size,
                         const unsigned char* pat, int plen, int maxdiff,
                         unsigned long long* hits, int maxhits) {
    int n = 0;
    unsigned char* chunk = (unsigned char*)malloc(0x10000 + 16);
    if (!chunk) return 0;
    unsigned long long a = base, end = base + size;
    while (a < end) {
        MEMORY_BASIC_INFORMATION mbi; memset(&mbi, 0, sizeof(mbi));
        if (!VirtualQueryEx(hp, (LPCVOID)(ULONG_PTR)a, &mbi, sizeof(mbi))) break;
        unsigned long long b0 = (unsigned long long)(ULONG_PTR)mbi.BaseAddress, rs = (unsigned long long)mbi.RegionSize;
        if (!rs) break;
        if (b0 + rs > end) rs = end - b0;
        if (mbi.State == MEM_COMMIT && !(mbi.Protect & PAGE_GUARD) && !(mbi.Protect & PAGE_NOACCESS)) {
            unsigned long long off = 0;
            while (off < rs) {
                size_t len = (size_t)((rs - off) < 0x10000 ? (rs - off) : 0x10000);
                SIZE_T g = 0;
                if (ReadProcessMemory(hp, (LPCVOID)(ULONG_PTR)(b0 + off), chunk, len, &g) && g == len) {
                    for (size_t i = 0; i + (size_t)plen <= len; i++) {
                        int diff = 0;
                        for (int k = 0; k < plen && diff <= maxdiff; k++) if (chunk[i + k] != pat[k]) diff++;
                        if (diff <= maxdiff) {
                            if (n < maxhits) hits[n] = (b0 + off + i) - base;
                            n++;
                        }
                    }
                }
                off += len;
            }
        }
        a = b0 + rs;
    }
    free(chunk);
    return n;
}

int po_sig_chain(DWORD pid, const char* module, unsigned long long last_known, PoSigChain* out) {
    memset(out, 0, sizeof(*out));
    unsigned long long lo = 0, hi = 0;
    if (!po_modrange(pid, module, &lo, &hi)) { snprintf(out->detail, sizeof(out->detail), "ERROR_MODULE"); return 0; }
    HANDLE hp = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, pid);
    if (!hp) { snprintf(out->detail, sizeof(out->detail), "ERROR_OPEN"); return 0; }
    unsigned long long hits[8];
    // degrau 1: AOB exata do luaD_throw
    static const unsigned char aob1[15] = {0x48,0x83,0xEC,0x58,0x44,0x8B,0xC2,0x48,0x8B,0xD1,0x48,0x8D,0x4C,0x24,0x20};
    int n1 = po_scan_bytes(hp, lo, hi - lo, aob1, 15, 0, hits, 8);
    out->hits = n1;
    if (n1 == 1) {
        out->tier = 1; out->value = hits[0];
        snprintf(out->detail, sizeof(out->detail), "AOB exata: 1 hit -> 0x%llX", hits[0]);
        CloseHandle(hp); return 1;
    }
    // degrau 2: fingerprint estrutural (nucleo 6 B, tolera 2 bytes divergentes nos 14 do prologo)
    static const unsigned char aob2[14] = {0x48,0x83,0xEC,0x58,0x44,0x8B,0xC2,0x48,0x8B,0xD1,0x48,0x8D,0x4C,0x24};
    int n2 = po_scan_bytes(hp, lo, hi - lo, aob2, 14, 2, hits, 8);
    if (n2 == 1) {
        out->tier = 2; out->value = hits[0]; out->hits = n2;
        snprintf(out->detail, sizeof(out->detail), "AOB exata falhou (%d hits); fingerprint estrutural (<=2 B diff): 1 hit -> 0x%llX", n1, hits[0]);
        CloseHandle(hp); return 1;
    }
    // degrau 3: anchored guess (ultimo RVA + drift 0..64, prologo plausivel)
    if (last_known) {
        for (int d = 0; d <= 64; d += 8) {
            for (int sign = 0; sign < 2; sign++) {
                long long va = (long long)last_known + (sign ? -(long long)d : (long long)d);
                if (va <= 0) continue;
                unsigned char p[5] = {0};
                if (!po_safe_read(hp, lo + (unsigned long long)va, p, 5)) continue;
                if (p[0] == 0x48 && p[1] == 0x83 && p[2] == 0xEC && p[3] >= 0x20 && p[3] <= 0x78) {
                    out->tier = 3; out->value = (unsigned long long)va; out->hits = 1; out->guessed = 1;
                    snprintf(out->detail, sizeof(out->detail),
                             "AOB exata (%d) e estrutural (%d) falharam; anchored guess: 0x%llX (drift %+lld) com prologo plausivel",
                             n1, n2, (unsigned long long)va, (long long)va - (long long)last_known);
                    CloseHandle(hp); return 1;
                }
            }
        }
    }
    snprintf(out->detail, sizeof(out->detail),
             "cadeia falhou: AOB exata=%d, estrutural=%d, anchored guess sem prologo plausivel", n1, n2);
    CloseHandle(hp);
    return 0;
}
// ================== SIGNATURE DRIFT DETECTOR (auto-healing para builds futuras) ==================
// Compara os offsets do MAPA com o que o cliente vivo realmente tem, POR CONTEUDO: procura o valor
// esperado numa janela de +-span ao redor do offset do mapa. delta != 0 -> WARNING_SIGNATURE_DRIFT com o
// delta exato, overlay local (arquivo em C:/hv, NAO no JSON de origem) e re-certificacao com os novos
// offsets. Nada e' "ajustado no chute": so' entra no overlay o campo cujo valor foi ACHADO na janela.
static long long po_find_qword_near(HANDLE hp, unsigned long long base, unsigned int off,
                                    unsigned long long want, int span) {
    if (!base || !want) return LLONG_MIN;
    for (int d = 0; d <= span; d += 8) {
        for (int s = 0; s < 2; s++) {
            long long q = (long long)off + (s ? -(long long)d : (long long)d);
            if (q < 0) continue;
            unsigned long long v = 0;
            if (po_safe_read(hp, base + (unsigned long long)q, (unsigned char*)&v, 8) && v == want)
                return (long long)q - (long long)off;
        }
    }
    return LLONG_MIN;
}

int po_detect_signature_drift(DWORD pid, unsigned long long dm_va, unsigned long long place_id,
                              unsigned long long players_va, unsigned long long uid,
                              const PoBuildSig* sig, PoDriftReport* out) {
    memset(out, 0, sizeof(*out));
    if (!sig) { snprintf(out->why, sizeof(out->why), "sem entrada de mapa"); return 0; }
    HANDLE hp = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, pid);
    if (!hp) { snprintf(out->why, sizeof(out->why), "OpenProcess err=%lu", GetLastError()); return 0; }
    const int span = 64;                       // janela do drift: +-64 B (8 qwords para cada lado)
    out->d_place = out->d_children = out->d_uid = out->d_parent = LLONG_MIN;

    if (dm_va && sig->has_place_id && place_id) {
        out->d_place = po_find_qword_near(hp, dm_va, (unsigned)sig->off_place_id, place_id, span);
        out->fields_checked++;
        if (out->d_place == LLONG_MIN) out->fields_failed++;
        else if (out->d_place) out->fields_drifted++;
    }
    if (dm_va && sig->has_children) {
        // vetor plausivel no offset? senao procura um par {start,end} plausivel na janela
        unsigned long long st = 0, en = 0;
        int ok = po_safe_read(hp, dm_va + sig->off_children, (unsigned char*)&st, 8) &&
                 po_safe_read(hp, dm_va + sig->off_children + 8, (unsigned char*)&en, 8) &&
                 st >= 0x10000 && en > st && ((en - st) % 8) == 0 && (en - st) <= 8ULL * 8192;
        out->fields_checked++;
        if (ok) out->d_children = 0;
        else {
            out->d_children = LLONG_MIN;
            for (int d = 0; d <= span && out->d_children == LLONG_MIN; d += 8) {
                for (int s = 0; s < 2; s++) {
                    long long q = (long long)sig->off_children + (s ? -(long long)d : (long long)d);
                    if (q < 0) continue;
                    if (po_safe_read(hp, dm_va + (unsigned long long)q, (unsigned char*)&st, 8) &&
                        po_safe_read(hp, dm_va + (unsigned long long)q + 8, (unsigned char*)&en, 8) &&
                        st >= 0x10000 && en > st && ((en - st) % 8) == 0 && (en - st) <= 8ULL * 8192) {
                        out->d_children = q - (long long)sig->off_children;
                        out->fields_drifted++;
                        break;
                    }
                }
            }
            if (out->d_children == LLONG_MIN) out->fields_failed++;
        }
    }
    if (players_va && uid && sig->has_uid) {
        // o LocalPlayer certifica por conteudo: procura o par (uid, parent) na janela e mede o delta
        // MEDE o drift: o extrator FUZZY procura (uid, parent) na janela e devolve os offsets REAIS; o delta
        // sai da diferenca para os do mapa. (Usar o extrator exato aqui so' diria "falhou", nao "quanto".)
        PoFuzzyReport fr; memset(&fr, 0, sizeof(fr));
        if (po_extract_session_uid_fuzzy(pid, players_va, uid, (unsigned)sig->off_uid,
                                         (unsigned)sig->off_parent, span, &fr) && fr.ok) {
            out->fields_checked++;
            out->d_uid = (long long)fr.off_uid - (long long)sig->off_uid;
            out->d_parent = (long long)fr.off_parent - (long long)sig->off_parent;
            if (out->d_uid || out->d_parent) out->fields_drifted++;
        } else {
            out->fields_checked++;
            out->fields_failed++;
        }
    }
    out->max_delta = 0;
    long long* ds[4] = {&out->d_place, &out->d_children, &out->d_uid, &out->d_parent};
    for (int i = 0; i < 4; i++) if (*ds[i] != LLONG_MIN) {
        long long a = (*ds[i] < 0) ? -*ds[i] : *ds[i];
        if (a > out->max_delta) out->max_delta = a;
    }
    out->detected = (out->max_delta > 0) ? 1 : 0;
    snprintf(out->why, sizeof(out->why),
             "campos=%d com drift=%d falharam=%d | d_place=%lld d_children=%lld d_uid=%lld d_parent=%lld max=%lld",
             out->fields_checked, out->fields_drifted, out->fields_failed,
             (out->d_place == LLONG_MIN ? -999 : out->d_place), (out->d_children == LLONG_MIN ? -999 : out->d_children),
             (out->d_uid == LLONG_MIN ? -999 : out->d_uid), (out->d_parent == LLONG_MIN ? -999 : out->d_parent),
             out->max_delta);
    if (out->detected) printf("MEASURE drift: WARNING_SIGNATURE_DRIFT %s\n", out->why);
    else printf("MEASURE drift: sem drift (%s)\n", out->why);
    CloseHandle(hp);
    return out->detected;
}

// Overlay local: offsets corrigidos por build, em arquivo proprio (C:/hv/signature_overlay.json).
// O JSON de ORIGEM nao e' tocado — e' isso que mantem o mapa auditavel.
int po_overlay_save(const char* path, const char* build_id, const PoDriftReport* d, const PoBuildSig* base) {
    if (!path || !build_id || !d || !base) return 0;
    FILE* f = fopen(path, "wb");
    if (!f) return 0;
    long long p = (d->d_place == LLONG_MIN || !base->has_place_id) ? 0 : d->d_place;
    long long c = (d->d_children == LLONG_MIN || !base->has_children) ? 0 : d->d_children;
    long long u = (d->d_uid == LLONG_MIN || !base->has_uid) ? 0 : d->d_uid;
    long long pa = (d->d_parent == LLONG_MIN || !base->has_parent) ? 0 : d->d_parent;
    fprintf(f, "{\n  \"_comment\": \"overlay LOCAL de offsets (micro-calibracao). O mapa de origem nao e' alterado.\",\n");
    fprintf(f, "  \"build_id\": \"%s\",\n  \"off_place_id\": %llu,\n  \"off_children\": %llu,\n  \"off_uid\": %llu,\n  \"off_parent\": %llu,\n",
            build_id,
            base->has_place_id ? (unsigned long long)((long long)base->off_place_id + p) : 0ULL,
            base->has_children ? (unsigned long long)((long long)base->off_children + c) : 0ULL,
            base->has_uid ? (unsigned long long)((long long)base->off_uid + u) : 0ULL,
            base->has_parent ? (unsigned long long)((long long)base->off_parent + pa) : 0ULL);
    fprintf(f, "  \"delta\": { \"place\": %lld, \"children\": %lld, \"uid\": %lld, \"parent\": %lld, \"max\": %lld }\n}\n",
            p, c, u, pa, d->max_delta);
    fclose(f);
    printf("MEASURE drift: overlay salvo em %s (deltas place=%lld children=%lld uid=%lld parent=%lld)\n",
           path, p, c, u, pa);
    return 1;
}

int po_overlay_load(const char* path, const char* build_id, PoBuildSig* out) {
    FILE* f = fopen(path, "rb");
    if (!f) return 0;
    fseek(f, 0, SEEK_END); long sz = ftell(f); fseek(f, 0, SEEK_SET);
    if (sz <= 0 || sz > 65536) { fclose(f); return 0; }
    char* buf = (char*)malloc((size_t)sz + 1);
    if (!buf) { fclose(f); return 0; }
    size_t got = fread(buf, 1, (size_t)sz, f); buf[got] = 0; fclose(f);
    char bid[40] = {0};
    int ok = 0;
    if (strstr(buf, "\"build_id\"") && po_json_str(buf, "build_id", bid, sizeof(bid)) && !strcmp(bid, build_id)) {
        memset(out, 0, sizeof(*out));
        snprintf(out->build_id, sizeof(out->build_id), "%s", bid);
        out->has_place_id = po_json_ull(buf, "off_place_id", &out->off_place_id);
        out->has_children = po_json_ull(buf, "off_children", &out->off_children);
        out->has_uid      = po_json_ull(buf, "off_uid", &out->off_uid);
        out->has_parent   = po_json_ull(buf, "off_parent", &out->off_parent);
        out->has_hash = po_json_str(buf, "hash", out->hash, sizeof(out->hash)) && out->hash[0];
        po_json_str(buf, "measured", out->measured, sizeof(out->measured));
        snprintf(out->measured, sizeof(out->measured), "overlay local (micro-calibracao)");
        ok = (out->has_place_id || out->has_uid);
        if (ok) printf("MEASURE drift: overlay aplicado para %s (place=0x%llX uid=0x%llX)\n",
                       bid, out->off_place_id, out->off_uid);
    }
    free(buf);
    return ok;
}
int po_census_gate(const PoCensusReport* rep, const char* vm_status, PoCensusGate* out) {
                memset(out, 0, sizeof(*out));
                if (rep && rep->go) {
                    out->allow = 1;
                    snprintf(out->status, sizeof(out->status), "ALLOW_GO");
                    snprintf(out->why, sizeof(out->why),
                             "censo GO: DataModel=0x%llX Players=0x%llX LocalPlayer=0x%llX", rep->dm, rep->players,
                             rep->localplayer);
                    return 1;
                }
                if (vm_status && !strcmp(vm_status, "VM_COM_ANCORA")) {
                    out->allow = 1;
                    snprintf(out->status, sizeof(out->status), "ALLOW_BY_VM_STATUS");
                    snprintf(out->why, sizeof(out->why),
                             "vm_status=VM_COM_ANCORA (contexto confirmado por outro caminho); censo=%s",
                             rep ? rep->status : "?");
                    return 1;
                }
                out->allow = 0;
                snprintf(out->status, sizeof(out->status), "DENY_%s", rep ? rep->status : "NO_CENSUS");
                snprintf(out->why, sizeof(out->why), "censo=%s (%s); vm_status=%s -> wave NAO executa",
                         rep ? rep->status : "?", rep ? rep->why : "-", vm_status ? vm_status : "(nao informado)");
                return 0;
            }