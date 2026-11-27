// production_runner.cpp — ver production_runner.h.
#include "production_runner.h"
#include "state_calibrator.h"
#include "pfunc_resolver.h"
#include "luau_xref_scanner.h"
#include <tlhelp32.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

static int pr_module_range(DWORD pid, const char* dll, unsigned long long* lo, unsigned long long* hi) {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
    if (snap == INVALID_HANDLE_VALUE) return 0;
    MODULEENTRY32 me; me.dwSize = sizeof(me);
    int found = 0;
    if (Module32First(snap, &me)) do {
        if (!_stricmp(me.szModule, dll)) {
            *lo = (unsigned long long)(ULONG_PTR)me.modBaseAddr;
            *hi = *lo + me.modBaseSize;
            found = 1;
            break;
        }
    } while (Module32Next(snap, &me));
    CloseHandle(snap);
    return found;
}

static void pr_stage(ProdReport* r, const char* name, int ok, unsigned long long ms, const char* note) {
    if (r->n_st >= PROD_MAX_STAGE) return;
    ProdStage* s = &r->st[r->n_st++];
    s->name = name; s->ok = ok; s->ms = ms;
    snprintf(s->note, sizeof(s->note), "%s", note ? note : "");
}

static int pr_rpm(HANDLE hp, unsigned long long va, void* b, size_t n) {
    SIZE_T g = 0;
    return ReadProcessMemory(hp, (void*)(ULONG_PTR)va, b, n, &g) && g == n;
}

// JSON: escapa \\ e aspas (medido: module_path com "C:\Users\..." gerava JSON inválido)
static void pr_esc(const char* in, char* out, size_t cap) {
    size_t o = 0;
    for (const char* p = in; p && *p && o + 2 < cap; p++) {
        if (*p == '\\' || *p == '"') out[o++] = '\\';
        out[o++] = *p;
    }
    out[o] = 0;
}

static void pr_add_layout(ProdReport* r, unsigned int off, unsigned long long val,
                          const char* field, const char* src, const char* ev) {
    if (r->n_layout >= PROD_MAX_LAYOUT) return;
    ProdLayoutField* f = &r->layout[r->n_layout++];
    f->offset = off; f->value = val; f->field = field; f->source = src;
    snprintf(f->evidence, sizeof(f->evidence), "%s", ev ? ev : "");
}

int prod_run(const ProdOpts* o, ProdReport* R) {
    if (!R) return 0;
    memset(R, 0, sizeof(*R));
    R->pid = o->pid;
    po_snippet_register(o->snippet_name ? o->snippet_name : "hv_snippet", o->snippet, &R->snip);
    R->target_alive = 1;
    R->stack_intact = -1;             // desconhecido até a sonda dizer (0 = alterado, 1 = intacto)
    unsigned long long t0 = GetTickCount64();
    HANDLE hp = NULL;
    RcEngine eng; memset(&eng, 0, sizeof(eng));
    int engine_open = 0;

    // ---------- estágio 1: processo e módulo
    unsigned long long st = GetTickCount64();
    hp = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ | PROCESS_VM_WRITE |
                     PROCESS_VM_OPERATION | SYNCHRONIZE, FALSE, o->pid);
    char note[160];
    if (!hp) {
        snprintf(R->error, sizeof(R->error), "%s", PROD_E_OPEN_PROCESS);
        snprintf(note, sizeof(note), "OpenProcess err=%lu", GetLastError());
        pr_stage(R, "open_process", 0, GetTickCount64() - st, note);
        snprintf(R->status, sizeof(R->status), "FAILED");
        prod_write_json(o, R);
        return 0;
    }
    unsigned long long bend = 0;
    if (!pr_module_range(o->pid, o->module, &R->base, &bend)) R->base = 0;
    if (!R->base) {
        snprintf(R->error, sizeof(R->error), "%s", PROD_E_NO_MODULE);
        pr_stage(R, "open_process", 0, GetTickCount64() - st, "modulo alvo nao encontrado");
        snprintf(R->status, sizeof(R->status), "FAILED");
        CloseHandle(hp);
        prod_write_json(o, R);
        return 0;
    }
    snprintf(note, sizeof(note), "base=0x%llX", R->base);
        pr_stage(R, "open_process", 1, GetTickCount64() - st, note);

        // ---------- estágio 1b: LOCAL_BOOTSTRAP (só quando --local-place é passado) ----------
        // A fase é READ-ONLY por construção: procura o loader interno de place no .text vivo e publica
        // o que achou. Sem assinatura validada (READY) ela não chama nada e nomeia o motivo — em vez de
        // "tentar e ver", que num cliente protegido custa a sessão.
        if (o->local_place && o->local_place[0]) {
            st = GetTickCount64();
            po_local_bootstrap_probe(o->pid, o->module, o->local_place, &R->lb);
            snprintf(note, sizeof(note), "%s hits=%u/%u place=%s", R->lb.status, R->lb.hits_ascii,
                     R->lb.hits_utf16, R->lb.place_file_ok ? "ok" : "ilegivel");
            pr_stage(R, "local_bootstrap", R->lb.ready, R->lb.ms, note);
            if (!R->lb.ready && !R->error[0]) snprintf(R->error, sizeof(R->error), "%s", PROD_E_LB_UNAVAIL);
        }

    // ---------- estágio 2b: detecção de build (informativa) ----------
    st = GetTickCount64();
    bd_detect(o->pid, o->module, &R->bd);
    R->table_loaded = R->bd.table_entry >= 0;
    R->table_entry = R->bd.table_entry;
    snprintf(note, sizeof(note), "versao=%s hash=%s tabela=%d",
             R->bd.version[0] ? R->bd.version : "?", R->bd.hash[0] ? R->bd.hash : "?", R->bd.table_entry);
    pr_stage(R, "build_detect", 1, GetTickCount64() - st, note);

    // ---------- estágio 2b2: cache de RVAs (só vale depois de re-validado por leitura) ----------
    st = GetTickCount64();
    if (!o->f_call_rva && o->use_cache >= 0) {
        po_rva_cache_load((o->rva_cache_path && o->rva_cache_path[0]) ? o->rva_cache_path : PO_PATH_RVA, &R->rvaca);
        if (R->rvaca.loaded && po_rva_cache_validate(o->pid, o->module, &R->rvaca)) {
            R->rvaca.used = 1;
            snprintf(note, sizeof(note), "%s -> throw=0x%llX f_call=0x%llX", R->rvaca.reason,
                     R->rvaca.throw_rva, R->rvaca.f_call_rva);
            pr_stage(R, "rva_cache", 1, R->rvaca.ms_load + R->rvaca.ms_validate, note);
        } else {
            snprintf(note, sizeof(note), "%s", R->rvaca.loaded ? R->rvaca.reason : "sem cache");
            pr_stage(R, "rva_cache", 0, R->rvaca.ms_load, note);
        }
    }

    // ---------- estágio 2c: calibração estrutural das RVAs ----------
    st = GetTickCount64();
    if (o->f_call_rva) {
        snprintf(R->cal_status, sizeof(R->cal_status), "SKIPPED");
        snprintf(R->rva_source, sizeof(R->rva_source), "explicit");
        pr_stage(R, "rva_calibration", 1, GetTickCount64() - st, "RVA explícita fornecida: calibração dispensada");
    } else if (R->rvaca.used) {
        R->cal_ok = 1;
        R->cal_ms = 0;                                  // não gastou calibração nesta execução
        R->cal_anchors_found = 1; R->cal_anchors_validated = 1;
        snprintf(R->cal_status, sizeof(R->cal_status), "CALIBRATED");
        snprintf(R->rva_source, sizeof(R->rva_source), "cache");
        R->f_call_rva = R->rvaca.f_call_rva;
        R->f_call_va = R->base + R->f_call_rva;
        snprintf(R->fcall_source, sizeof(R->fcall_source), "rva_cache");
        snprintf(R->fcall_why, sizeof(R->fcall_why), "%s", R->rvaca.reason);
        R->static_qword_0 = 1; R->static_dword_8 = 1;
        pr_stage(R, "rva_calibration", 1, 0, "dispensada: cache validado por AOB da ancora + perfil CallS");
    } else {
        R->cal_attempted = 1;
        R->cal_ok = rva_calibrate(o->pid, o->module, &R->cal);
        R->cal_ms = R->cal.ms;
        R->cal_anchors_found = R->cal.n_anchor;
        for (int i = 0; i < R->cal.n_anchor; i++) if (R->cal.anchor[i].validated) R->cal_anchors_validated++;
        snprintf(R->cal_status, sizeof(R->cal_status), "%s", R->cal_ok ? "CALIBRATED" : "FAILED");
        snprintf(note, sizeof(note), "ancoras=%d validadas=%d f_call=0x%llX delta=%lld (%s) %.0f ms",
                 R->cal_anchors_found, R->cal_anchors_validated, R->cal.f_call_rva,
                 R->cal.delta_rawrun_throw, R->cal.error[0] ? R->cal.error : "ok", (double)R->cal_ms);
        pr_stage(R, "rva_calibration", R->cal_ok, R->cal_ms, note);
        if (!R->cal_ok) R->cal_failures++;
        if (R->cal_ok && o->use_cache >= 0 && R->cal.f_call_rva && R->cal.rawrun_rva)
            po_rva_cache_save((o->rva_cache_path && o->rva_cache_path[0]) ? o->rva_cache_path : PO_PATH_RVA,
                              &R->cal, &R->bd, o->module, R->base, po_get_luau_load());
        if (R->cal_ok && R->cal.f_call_rva) {   // publica já aqui: o JSON não depende do estágio seguinte
            R->f_call_rva = R->cal.f_call_rva;
            R->f_call_va = R->base + R->f_call_rva;
            snprintf(R->fcall_source, sizeof(R->fcall_source), "rva_calibrator");
            snprintf(R->fcall_why, sizeof(R->fcall_why), "%s", R->cal.verdict);
            if (!R->rva_source[0]) snprintf(R->rva_source, sizeof(R->rva_source), "calibrator");
        }
    }

    // ---------- cenário parcial: com o RVA resolvido ou não, já se sabe se a build é conhecida
    {
        int build_known_pre = (o->f_call_rva != 0) || R->cal_ok || R->rvaca.used || (R->table_entry >= 0);
        sh_detect(build_known_pre, 0, &R->sh.net, &R->sh);
    }

    // ---------- estágio 2: lua_State
    st = GetTickCount64();
    unsigned long long state_eff = o->state_va;
    int state_from_caller = (o->state_va != 0);
    int gt_done = 0;
    // cache de estado (gt + lua_State): só usa depois de re-validar por leitura no MESMO processo
    if (!state_eff && o->use_cache >= 0) {
        unsigned long long cs = GetTickCount64();
        po_state_cache_load((o->state_cache_path && o->state_cache_path[0]) ? o->state_cache_path : PO_PATH_STATE, &R->stca);
        if (R->stca.loaded && po_state_cache_validate(o->pid, o->module, &R->stca)) {
            R->stca.used = 1;
            state_eff = R->stca.state;
            R->state_va = R->stca.state;
            R->gt = R->stca.gt;
            R->gt_ok = 1; gt_done = 1;
            snprintf(R->gt_status, sizeof(R->gt_status), "RECONSTRUCTED");
            snprintf(R->state_source, sizeof(R->state_source), "state_cache");
            pr_stage(R, "state_cache", 1, GetTickCount64() - cs, R->stca.reason);
        } else {
            pr_stage(R, "state_cache", 0, GetTickCount64() - cs,
                     R->stca.loaded ? R->stca.reason : "sem cache de estado");
        }
    }
    if (!state_eff && o->wait_dm != -1) {
        // espera o DataModel: num cliente em bootstrapping não existe ambiente global, logo não há
        // âncora de conteúdo. O waiter consulta o estado e só desiste no teto, com erro nomeado.
        // cenário de rede ANTES de esperar o DM: o log do cliente é a fonte de "rede instável"
        unsigned long long ns = GetTickCount64();
        ShNet net; memset(&net, 0, sizeof(net));
        sh_net_probe(o->log_dir, 60000, 5, &net);
        R->sh = ShReport{};                                  // zera; classificação final no fim
        pr_stage(R, "network_probe", !net.unstable, GetTickCount64() - ns, net.reason);
        R->sh.net = net;
        if (net.unstable) {
            unsigned long long wt = o->net_wait_ms ? o->net_wait_ms : 30000;
            int stok = sh_wait_net_stable(o->log_dir, 60000, 5, wt, 3000, &net);
            R->net_waited = 1;
            R->sh.net = net;
            pr_stage(R, "network_wait", stok, GetTickCount64() - ns,
                     stok ? "rede estabilizou dentro do teto" : "teto da espera de rede atingido");
        }
        unsigned long long gtw = 0, stw = 0;
        int okw = bw_wait_dm(o->pid, o->module, o->dm_timeout_ms, o->dm_poll_ms, &gtw, &stw, &R->bw);
        R->bootstrap_present = okw;
        pr_stage(R, "bootstrap_wait", okw, R->bw.wait_ms, R->bw.verdict);
        if (!okw) {
            // timeout: o cliente segue sem DataModel. Roda o diagnóstico mesmo assim — as métricas
            // (ocorrências, contagens por layout) são o que separa "sem VM" de "cabeçalho mudou".
            st = GetTickCount64();
            sf_diagnose(o->pid, o->module, NULL, o->fp_needle, NULL, 0, 0, 0, &R->sf);
            snprintf(R->sf_status, sizeof(R->sf_status), "%s", R->sf.diagnosis);
            pr_stage(R, "state_fingerprint", 1, R->sf.ms, R->sf.note);
            snprintf(R->error, sizeof(R->error), "%s", PROD_E_BOOTSTRAP);
            snprintf(R->status, sizeof(R->status), "FAILED");
            CloseHandle(hp);
            prod_write_json(o, R);
            return 0;
        }
        if (R->bw.gt_ok && R->bw.gt) {
            R->gtrep = R->bw.gtrep;                 // a checagem já reconstruiu: reaproveita
            R->gt_ok = 1; gt_done = 1;
            snprintf(R->gt_status, sizeof(R->gt_status), "RECONSTRUCTED");
            if (stw) { state_eff = stw; R->state_va = stw;
                       snprintf(R->state_source, sizeof(R->state_source), "gt_reconstructor"); }
        }
    }
    if (!state_eff && !gt_done) {
        // reconstrói o gt pela âncora de conteúdo ("typeof") e navega até o estado
        R->gt_attempted = 1;
        R->gt_ok = gt_reconstruct(o->pid, o->module, &R->gtrep);
        snprintf(R->gt_status, sizeof(R->gt_status), "%s", R->gt_ok ? "RECONSTRUCTED" : "FAILED");
        pr_stage(R, "gt_reconstruction", R->gt_ok, R->gtrep.ms, R->gtrep.verdict);
        if (R->gt_ok && R->gtrep.state) {
            state_eff = R->gtrep.state;
            R->state_va = R->gtrep.state;
            snprintf(R->state_source, sizeof(R->state_source), "gt_reconstructor");
        }
    } else if (state_from_caller) {
        snprintf(R->gt_status, sizeof(R->gt_status), "%s", R->gt_ok ? "RECONSTRUCTED" : "SKIPPED");
        if (!R->state_source[0]) snprintf(R->state_source, sizeof(R->state_source), "caller");
        snprintf(R->bw.verdict, sizeof(R->bw.verdict),
                 "state fornecido pelo chamador: espera do DM dispensada");
        R->bw.dm_present = -1;                        // -1 = nao verificado (nao confundir com ausente)
        pr_stage(R, "bootstrap_wait", 1, 0, R->bw.verdict);
    }

    // ---------- diagnóstico quando a reconstrução falha
    if (!state_eff) {
        st = GetTickCount64();
        sf_diagnose(o->pid, o->module, R->gt_attempted ? &R->gtrep.ca : NULL, o->fp_needle, NULL,
                    R->bootstrap_present, R->gt_ok, R->state_valid, &R->sf);
        snprintf(R->sf_status, sizeof(R->sf_status), "%s", R->sf.diagnosis);
        pr_stage(R, "state_fingerprint", strcmp(R->sf.diagnosis, "OK") == 0, R->sf.ms, R->sf.note);
        if (!strcmp(R->sf.diagnosis, "NO_VM")) snprintf(R->error, sizeof(R->error), "%s", PROD_E_NO_DM);
        else if (!strcmp(R->sf.diagnosis, "VM_SEM_ANCORA")) snprintf(R->error, sizeof(R->error), "%s", PROD_E_NO_ANCORA);
        else if (!strcmp(R->sf.diagnosis, "GT_LAYOUT")) snprintf(R->error, sizeof(R->error), "%s", PROD_E_GT_LAYOUT);
        else snprintf(R->error, sizeof(R->error), "%s", PROD_E_NO_VALID_GT);
        snprintf(R->status, sizeof(R->status), "FAILED");
        CloseHandle(hp);
        prod_write_json(o, R);
        return 0;
    }
    st = GetTickCount64();
    if (!state_eff) {
        snprintf(R->error, sizeof(R->error), "%s",
                 (R->gt_attempted && !R->gt_ok) ? PROD_E_NO_VALID_GT : PROD_E_NO_STATE);
        pr_stage(R, "lua_state", 0, GetTickCount64() - st,
                 R->gt_attempted ? "gt nao reconstruido (sem ancora de conteudo valida)"
                                 : "state_va=0 (nao resolvido pelo chamador)");
        snprintf(R->status, sizeof(R->status), "FAILED");
        CloseHandle(hp);
        prod_write_json(o, R);
        return 0;
    }
    R->state_va = state_eff;
    ScReport sc; memset(&sc, 0, sizeof(sc));
    R->state_valid = sc_validate(hp, R->state_va, &sc);
    unsigned long long gtv = 0;
    if (pr_rpm(hp, R->state_va + 0x78, &gtv, 8)) R->gt = gtv;
    snprintf(note, sizeof(note), "lua_state=%d gt=%d tstring=%d (%s) top=0x%llX fonte=%s",
             sc.lua_state_ok, sc.gt_ok, sc.tstring_ok, sc.reason[0] ? sc.reason : "ok", sc.top,
             R->state_source[0] ? R->state_source : "?");
    pr_stage(R, "lua_state", R->state_valid, GetTickCount64() - st, note);
    if (!R->state_valid) {
        snprintf(R->error, sizeof(R->error), "%s", PROD_E_INVALID_VM);
        snprintf(R->status, sizeof(R->status), "FAILED");
        CloseHandle(hp);
        prod_write_json(o, R);
        return 0;
    }

    // ---------- estágio 3: resolver f_call
    unsigned long long t_chain0 = GetTickCount64();
    st = GetTickCount64();
    if (o->f_call_rva) {
        R->f_call_rva = o->f_call_rva;
        snprintf(R->fcall_source, sizeof(R->fcall_source), "explicit");
        snprintf(R->fcall_why, sizeof(R->fcall_why), "RVA fornecido pelo chamador (alvo de controle)");
        pr_stage(R, "resolve_f_call", 1, GetTickCount64() - st, R->fcall_why);
    } else if (R->rvaca.used && R->rvaca.f_call_rva) {
        // RVA do cache (já re-validada por AOB + perfil no processo vivo)
        R->f_call_rva = R->rvaca.f_call_rva;
        snprintf(R->fcall_source, sizeof(R->fcall_source), "rva_cache");
        snprintf(R->fcall_why, sizeof(R->fcall_why), "%s", R->rvaca.reason);
        R->static_qword_0 = 1;
        R->static_dword_8 = 1;
        pr_stage(R, "resolve_f_call", 1, GetTickCount64() - st, "RVA do cache (ancora + perfil re-conferidos)");
    } else if (R->cal_ok && R->cal.f_call_rva) {
        R->f_call_rva = R->cal.f_call_rva;
        snprintf(R->fcall_source, sizeof(R->fcall_source), "rva_calibrator");
        snprintf(R->fcall_why, sizeof(R->fcall_why), "%s", R->cal.verdict);
        R->static_qword_0 = 1;
        R->static_dword_8 = 1;                       // perfil CallS exigido na calibração
        pr_stage(R, "resolve_f_call", 1, GetTickCount64() - st, "calibrado por estrutura (CallS único)");
    } else if (R->table_entry >= 0) {
        // FALLBACK declarado: RVA da tabela, mas SÓ se o perfil batêr de novo agora
        const BdEntry* ent = bd_table_get(R->table_entry);
        R->f_call_rva = ent->f_call_rva;
        R->fallback_used = 1;
        unsigned char b[32] = {0};
        {
            HANDLE h2 = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, o->pid);
            SIZE_T g = 0;
            if (h2 && ReadProcessMemory(h2, (void*)(ULONG_PTR)(R->base + ent->f_call_rva), b, 32, &g) && g == 32) {
                PrEntry e; memset(&e, 0, sizeof(e));
                pr_classify_bytes(b, 32, &e);
                R->fallback_profile_ok = (e.reads_qword_at_0 && !e.reads_dword_at_0 &&
                                          (e.reads_dword_at_8 || e.reads_qword_at_8)) ? 1 : 0;
            }
            if (h2) CloseHandle(h2);
        }
        // evidência estrutural extra: a AOB de luaD_throw casando na RVA da tabela prova que é o
        // MESMO binário (medido no cliente vivo: AOB em 0x266A470 = valor da tabela)
        {
            static const unsigned char AOB_TH[16] = {0x48,0x83,0xEC,0x58,0x44,0x8B,0xC2,0x48,0x8B,0xD1,
                                                     0x48,0x8D,0x4C,0x24,0x20,0xE8};
            unsigned char b16[16] = {0};
            HANDLE h3 = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, o->pid);
            SIZE_T g3 = 0;
            R->fallback_anchor_match = (h3 && ReadProcessMemory(h3, (void*)(ULONG_PTR)(R->base + ent->throw_rva),
                                                               b16, 16, &g3) && g3 == 16 &&
                                        !memcmp(b16, AOB_TH, 16)) ? 1 : 0;
            if (h3) CloseHandle(h3);
        }
        snprintf(R->fcall_source, sizeof(R->fcall_source), "table_fallback");
        snprintf(R->fcall_why, sizeof(R->fcall_why),
                 "build %s/%s na tabela (%s); perfil re-conferido=%d; AOB de luaD_throw em 0x%llX casa=%d",
                 ent->version, ent->hash, ent->source, R->fallback_profile_ok, ent->throw_rva,
                 R->fallback_anchor_match);
        if (!R->fallback_profile_ok) {
            snprintf(R->error, sizeof(R->error), "%s", PROD_E_NO_VALID_RVA);
            char hint[160];
            snprintf(hint, sizeof(hint),
                     "fallback nao re-classificou como CallS (bytes em 0x%llX nao legiveis? ancora AOB casa=%d)",
                     ent->f_call_rva, R->fallback_anchor_match);
            pr_stage(R, "resolve_f_call", 0, GetTickCount64() - st, hint);
            snprintf(R->status, sizeof(R->status), "FAILED");
            CloseHandle(hp);
            prod_write_json(o, R);
            return 0;
        }
        pr_stage(R, "resolve_f_call", 1, GetTickCount64() - st, "RVA da tabela por build (fallback validado)");
    } else if (o->use_pfunc_resolver) {
        XsReport xs; memset(&xs, 0, sizeof(xs));
        int ok_xs = luau_xref_scan(o->pid, o->module, &xs);
        PrReport prn; memset(&prn, 0, sizeof(prn));
        pr_resolve(o->pid, o->module, &xs, &prn);
        R->f_call_rva = prn.f_call_rva;
        snprintf(R->fcall_source, sizeof(R->fcall_source), "pfunc_resolver");
        for (int i = 0; i < prn.n; i++) {
            if (prn.e[i].pfunc_rva != prn.f_call_rva) continue;
            R->static_qword_0 = prn.e[i].reads_qword_at_0;
            R->static_dword_8 = prn.e[i].reads_dword_at_8;
            snprintf(R->fcall_why, sizeof(R->fcall_why), "%s", prn.e[i].verdict);
        }
        snprintf(note, sizeof(note), "xref_ok=%d nos=%d f_call_rva=0x%llX (%s) q0=%d d8=%d",
                 ok_xs, prn.n, prn.f_call_rva, R->fcall_why, R->static_qword_0, R->static_dword_8);
        pr_stage(R, "resolve_f_call", prn.f_call_rva ? 1 : 0, GetTickCount64() - st, note);
        if (!R->f_call_rva) {
            snprintf(R->error, sizeof(R->error), "%s", PROD_E_NO_PFUNC);
            snprintf(R->status, sizeof(R->status), "FAILED");
            CloseHandle(hp);
            prod_write_json(o, R);
            return 0;
        }
    } else {
        // calibração falhou, sem entrada na tabela para a build: NÃO existe RVA válida
        snprintf(R->error, sizeof(R->error), "%s", PROD_E_NO_VALID_RVA);
        snprintf(note, sizeof(note), "calibracao=%s (ancoras=%d) e sem entrada de tabela para a build %s",
                 R->cal_status, R->cal_anchors_validated, R->bd.version[0] ? R->bd.version : "?");
        pr_stage(R, "resolve_f_call", 0, GetTickCount64() - st, note);
        snprintf(R->status, sizeof(R->status), "FAILED");
        CloseHandle(hp);
        prod_write_json(o, R);
        return 0;
    }
    R->f_call_va = R->base + R->f_call_rva;
    // cenário final (fatos medidos) + gravação do cache de estado quando o gt/estado existem
    {
        int build_known = R->f_call_rva != 0;
        int dm_present = (R->bw.dm_present == 1) || (R->gtrep.has_game) || R->stca.used;
        if (R->state_valid || state_eff) dm_present = dm_present || 1;
        sh_detect(build_known, dm_present, &R->sh.net, &R->sh);
        if (R->gtrep.gt && state_eff && o->use_cache >= 0 && !R->stca.used)
            po_state_cache_save((o->state_cache_path && o->state_cache_path[0]) ? o->state_cache_path : PO_PATH_STATE, o->pid,
                                o->module, R->bd.version, R->base, state_eff, R->gtrep.gt);
    }
    // estado valido mas gt nao reconstruido: diagnostico informativo (caso medido no 0.747 em
    // bootstrapping — a VM existe, o ambiente global ainda nao registrou "typeof")
    if (R->state_valid && !R->gt_ok && !R->gt_attempted) {
        unsigned long long ts = GetTickCount64();
        sf_diagnose(o->pid, o->module, NULL, o->fp_needle, NULL, R->bootstrap_present, 0, R->state_valid, &R->sf);
        snprintf(R->sf_status, sizeof(R->sf_status), "%s", R->sf.diagnosis);
        pr_stage(R, "state_fingerprint", !R->sf.abort, GetTickCount64() - ts, R->sf.note);
        if (R->sf.abort) {
            // VM viva sem âncora de conteúdo (ex.: bootstrapping): não há ambiente global para
            // carregar chunk nenhum. Aborta aqui, antes de tocar em f_call.
            snprintf(R->error, sizeof(R->error), "%s",
                     !strcmp(R->sf.diagnosis, "VM_SEM_ANCORA") ? PROD_E_NO_ANCORA :
                     !strcmp(R->sf.diagnosis, "NO_VM") ? PROD_E_NO_DM :
                     !strcmp(R->sf.diagnosis, "GT_LAYOUT") ? PROD_E_GT_LAYOUT : PROD_E_NO_VALID_GT);
            snprintf(R->status, sizeof(R->status), "FAILED");
            CloseHandle(hp);
            prod_write_json(o, R);
            return 0;
        }
    }

    // ---------- estágio 4: motor de chamada
    st = GetTickCount64();
    engine_open = rcm_open(&eng, o->pid, o->module);
    pr_stage(R, "call_engine", engine_open, GetTickCount64() - st,
             engine_open ? "detour em user32!PeekMessageW armado" : "rcm_open falhou");
    if (!engine_open) {
        snprintf(R->error, sizeof(R->error), "%s", PROD_E_ENGINE);
        snprintf(R->status, sizeof(R->status), "FAILED");
        CloseHandle(hp);
        prod_write_json(o, R);
        return 0;
    }

    if (!o->armed) {
        snprintf(R->status, sizeof(R->status), "READY_NOT_ARMED");
        pr_stage(R, "lua_exec", 0, 0, "sem --exec-armed: nenhuma chamada feita");
        rcm_close(&eng);
        CloseHandle(hp);
        prod_write_json(o, R);
        R->total_ms = GetTickCount64() - t0;
        return 0;
    }

    // ---------- estágio 5+6: isolar ABI e executar o snippet (mesma passada, mesma CallS)
    st = GetTickCount64();
    unsigned int mask = o->poison_mask ? o->poison_mask : 1u;       // default: só ci+0x00
    unsigned long long window = o->window ? o->window : 0x80;
    // ---------- resolução do carregador de bytecode (luau_load) via cadeia do global loadstring
    {
        char why[256] = {0};
        unsigned long long lr = 0;
        if (R->gt) lr = po_resolve_luau_load(o->pid, o->module, R->gt, why, sizeof(why));
        else snprintf(why, sizeof(why), "gt nao reconstruido: sem ambiente global para achar \"loadstring\"");
        if (lr) { po_set_luau_load(lr); R->snip.bytecode_available = 0; }
        snprintf(R->luau_why, sizeof(R->luau_why), "%s", why);
        pr_stage(R, "luau_load", lr != 0, 0, why);
    }

    // cache do layout da ABI (abi_cache.json): validado na struct viva por lx
    if (o->use_cache >= 0) {
        unsigned long long cs2 = GetTickCount64();
        po_abi_cache_load((o->abi_cache_path && o->abi_cache_path[0]) ? o->abi_cache_path : PO_PATH_ABI, &R->abica);
        pr_stage(R, "abi_cache", R->abica.loaded, GetTickCount64() - cs2,
                 R->abica.loaded ? "cache de layout carregado (validação na struct viva)" : "sem cache de layout");
        printf("MEASURE prod: abi_cache path=%s loaded=%d fields=%d\n",
               (o->abi_cache_path && o->abi_cache_path[0]) ? o->abi_cache_path : PO_PATH_ABI,
               R->abica.loaded, R->abica.n_field);
    }
    LxReport lx; memset(&lx, 0, sizeof(lx));
    AfiReport abi; memset(&abi, 0, sizeof(abi));
    int exec_ret = lx_execute_abi_cached(&eng, o->module, R->state_va, R->gt, R->f_call_va, o->snippet,
                                        o->log_dir, o->derive_abi, mask, window, &R->abica, &abi, &lx);
    R->abi = abi;
    R->abi_attempted = lx.abi_attempted;
    R->abi_derived = abi.derived;
    R->abi_iterations = abi.iterations;
    R->abi_probes = abi.n_probe;
    R->abi_ms = abi.ms;
    snprintf(R->abi_status, sizeof(R->abi_status), "%s", abi.status[0] ? abi.status : lx.abi_status);
    snprintf(note, sizeof(note), "offsets=%d sondas=%d top=%s derivada=%d",
             abi.n_derived_offsets, abi.n_probe,
             abi.stack_intact == 0 ? "ALTERADO" : (abi.stack_intact == 1 ? "intacto" : "desconhecido"), abi.derived);
    pr_stage(R, "derive_abi", abi.derived || !o->derive_abi, R->abi_ms, note);

    R->target_dead = abi.target_dead;
    R->stack_intact = abi.stack_intact;
    R->loaded = lx.loaded; R->ran = lx.ran; R->ret_tt = lx.ret_tt;
    R->lx_ok = (lx.loaded && lx.ran) ? 1 : 0;
    R->exec_aborted = lx.abi_abort;
    R->exec_ms = lx.ms;
    snprintf(R->test_output, sizeof(R->test_output), "%s", lx.test_output);
    if (R->lx_ok) snprintf(R->lua_exec_status, sizeof(R->lua_exec_status), "SUCCESS");
    else if (lx.abi_abort)
        snprintf(R->lua_exec_status, sizeof(R->lua_exec_status),
                 "ERROR: execucao abortada - isolamento da ABI nao validou a CallS (%s)",
                 lx.abi_status[0] ? lx.abi_status : "sem detalhe");
    else if (abi.target_dead)
        snprintf(R->lua_exec_status, sizeof(R->lua_exec_status),
                 "ERROR: alvo morreu durante o isolamento da ABI (chamada de execucao nao feita)");
    else if (!lx.loaded)
        snprintf(R->lua_exec_status, sizeof(R->lua_exec_status), "ERROR: f_call(loadstring) nao devolveu funcao%s%s",
                 lx.load_err[0] ? ": " : "", lx.load_err);
    else
        snprintf(R->lua_exec_status, sizeof(R->lua_exec_status),
                 "ERROR: chunk executou sem retorno legivel (ret_tt=%d)", lx.ret_tt);
    pr_stage(R, "lua_exec", R->lx_ok, lx.ms, R->lua_exec_status);

    // ---------- layout: sonda (fault) + classificação estática do Pfunc
    for (int i = 0; i < abi.n_probe; i++) {
        if (abi.probe[i].status != 1) continue;
        unsigned int off = abi.probe[i].offset;
        const char* field = (off == 0 && R->static_qword_0) ? "func (StkId)"
                          : (off == 8 && R->static_dword_8) ? "nresults (int)"
                          : "+0x00 (ponteiro desreferenciado)";
        char ev[96];
        snprintf(ev, sizeof(ev), "%s", abi.probe[i].attrib);
        pr_add_layout(R, off, abi.probe[i].orig, field, "fault", ev);
    }
    if (R->static_qword_0 && !abi.n_derived_offsets)
        pr_add_layout(R, 0, 0, "func (StkId)", "static", "classificacao do Pfunc: le [rdx] como ponteiro");
    if (R->static_dword_8)
        pr_add_layout(R, 8, 0, "nresults (int)", "static", "classificacao do Pfunc: le [rdx+8] como dword");

    // ---------- sobrevivência e veredito
    HANDLE hz = OpenProcess(SYNCHRONIZE, FALSE, o->pid);
    R->target_alive = hz ? (WaitForSingleObject(hz, 0) == WAIT_TIMEOUT) : 0;
    if (hz) CloseHandle(hz);
    if (!R->target_alive) {
        R->target_dead = 1;
        snprintf(R->error, sizeof(R->error), "%s", PROD_E_TARGET_DIED);
        snprintf(R->status, sizeof(R->status), "FAILED");
    } else if (abi.stack_intact == 0) {
        snprintf(R->error, sizeof(R->error), "%s", PROD_E_STACK_DIRTY);
        snprintf(R->status, sizeof(R->status), "FAILED");
    } else {
        snprintf(R->status, sizeof(R->status), "%s", R->lx_ok ? "SUCCESS" : "FAILED");
    }
    R->chain_ms = GetTickCount64() - t_chain0;
    printf("MEASURE prod: abi_cache loaded=%d valid=%d used=%d fields=%d\n", R->abica.loaded,
           R->abica.valid, R->abica.used, R->abica.n_field);
    rcm_close(&eng);
    CloseHandle(hp);
    R->total_ms = GetTickCount64() - t0;
    if (o->timeout_ms && R->total_ms > o->timeout_ms)
        printf("MEASURE prod: AVISO total %llu ms > teto %llu ms\n", R->total_ms, o->timeout_ms);
    prod_write_json(o, R);
    printf("MEASURE prod: pid=%lu lua_state=0x%llX f_call=0x%llX(%s) abi=%s offsets=%d fills=%d "
           "exec=%s out=\"%s\" alive=%d total=%llu ms ms=%d\n",
           R->pid, R->state_va, R->f_call_va, R->fcall_source,
           R->abi_derived ? "DERIVED" : (R->abi_attempted ? "FAILED" : "SKIPPED"),
           abi.n_derived_offsets, abi.n_fill, R->lua_exec_status, R->test_output,
           R->target_alive, R->total_ms, exec_ret);
    return R->lx_ok && R->target_alive;
}

int prod_write_json(const ProdOpts* o, const ProdReport* r) {
    if (!o->out_json) return 0;
    FILE* jf = fopen(o->out_json, "wb");
    if (!jf) return 0;
    char esc_path[1100], esc_note[512], esc_verdict0[512], esc_status[640], esc_out[1100];
    pr_esc(r->bd.module_path, esc_path, sizeof(esc_path));
    pr_esc(r->fcall_why, esc_note, sizeof(esc_note));
    pr_esc(r->cal.verdict, esc_verdict0, sizeof(esc_verdict0));
    pr_esc(r->lua_exec_status, esc_status, sizeof(esc_status));
    pr_esc(r->test_output, esc_out, sizeof(esc_out));
    fprintf(jf, "{\n");
    fprintf(jf, "  \"production_run\": {\n");
    fprintf(jf, "    \"pid\": %lu,\n    \"module\": \"%s\",\n", r->pid, o->module);
    fprintf(jf, "    \"lua_state\": \"0x%llX\",\n    \"gt\": \"0x%llX\",\n", r->state_va, r->gt);
    fprintf(jf, "    \"base\": \"0x%llX\",\n", r->base);
    fprintf(jf, "    \"f_call_rva\": \"0x%llX\",\n    \"f_call_va\": \"0x%llX\",\n",
            r->f_call_rva, r->f_call_va);
    fprintf(jf, "    \"f_call_source\": \"%s\",\n    \"f_call_verdict\": \"%s\",\n",
            r->fcall_source, esc_note);
    fprintf(jf, "    \"state_calibration\": \"%s\",\n", r->state_valid ? "VALID" : "INVALID");
    fprintf(jf, "    \"armed\": %s,\n    \"status\": \"%s\",\n    \"error\": \"%s\",\n",
            o->armed ? "true" : "false", r->status, r->error);
    fprintf(jf, "    \"target_alive\": %s,\n    \"stages\": [\n", r->target_alive ? "true" : "false");
    for (int i = 0; i < r->n_st; i++) {
        char ev[400]; pr_esc(r->st[i].note, ev, sizeof(ev));
        fprintf(jf, "%s      {\"name\": \"%s\", \"ok\": %s, \"ms\": %llu, \"note\": \"%s\"}",
                i ? ",\n" : "", r->st[i].name, r->st[i].ok ? "true" : "false", r->st[i].ms, ev);
    }
    fprintf(jf, "\n    ]\n  },\n");

    {
        char esc_why[512], esc_place[600];
        pr_esc(r->lb.why, esc_why, sizeof(esc_why));
        pr_esc(r->lb.place_path, esc_place, sizeof(esc_place));
        fprintf(jf, "  \"local_bootstrap\": {\"attempted\": %s, \"status\": \"%s\", \"ready\": %s,"
                            " \"target\": \"%s\", \"role\": \"%s\", \"xref_lea\": %u, \"xref_qword\": %u,"
                            " \"xref_rva0\": \"0x%llX\","
                            " \"hits_ascii\": %u, \"hits_utf16\": %u, \"bytes_scanned\": \"0x%llX\","
                            " \"string_rva0\": \"0x%llX\", \"place_file_ok\": %s, \"place_path\": \"%s\","
                            " \"ms\": %llu, \"why\": \"%s\"},\n",
                        r->lb.attempted ? "true" : "false", r->lb.status, r->lb.ready ? "true" : "false",
                        r->lb.target, r->lb.role, r->lb.xref_lea, r->lb.xref_qword,
                        r->lb.n_xref ? r->lb.xref_rva[0] : 0ULL,
                        r->lb.hits_ascii, r->lb.hits_utf16, r->lb.bytes_scanned,
                        r->lb.n_string_hits ? r->lb.string_rva[0] : 0ULL,
                        r->lb.place_file_ok ? "true" : "false", esc_place, r->lb.ms, esc_why);
    }

    fprintf(jf, "  \"build_detection\": {\"version\": \"%s\", \"version_source\": \"%s\","
                " \"version_trusted\": %s, \"hash\": \"%s\", \"rva_table_loaded\": %s,"
                " \"rva_table_entry\": %d, \"from_version_resource\": %s, \"from_path\": %s, \"from_log\": %s,"
                " \"ms\": %llu, \"module_path\": \"%s\"},\n",
            r->bd.version, r->bd.version_source, r->bd.version_trusted ? "true" : "false",
            r->bd.hash, r->table_loaded ? "true" : "false", r->bd.table_entry,
            r->bd.from_version_resource ? "true" : "false", r->bd.from_path ? "true" : "false",
            r->bd.from_log ? "true" : "false", r->bd.ms, esc_path);

    fprintf(jf, "  \"rva_calibration\": {\"attempted\": %s, \"build\": \"%s\", \"anchors_found\": %d,"
                " \"anchors_validated\": %d, \"status\": \"%s\", \"f_call_rva\": \"0x%llX\","
                " \"rawrun_rva\": \"0x%llX\", \"throw_rva\": \"0x%llX\", \"delta_rawrun_throw\": %lld,"
                " \"delta_matches_reference\": %s, \"pfuncs\": %d, \"f_call_candidates\": %d,"
                " \"ambiguous\": %s, \"rawrun_callsites\": %d, \"rawrun_alvo_lea_sites\": %d,"
                " \"e8_sites\": %d, \"call_targets\": %d, \"text_rva\": \"0x%llX\", \"text_size\": \"0x%llX\","
                " \"text_readable\": \"0x%llX\", \"ms\": %llu, \"error\": \"%s\", \"note\": \"%s\"},\n",
            r->cal_attempted ? "true" : "false", r->bd.version, r->cal_anchors_found,
            r->cal_anchors_validated, r->cal_status, r->cal.f_call_rva, r->cal.rawrun_rva,
            r->cal.throw_rva, r->cal.delta_rawrun_throw,
            r->cal.delta_matches_reference ? "true" : "false", r->cal.n_pfunc,
            r->cal.f_call_candidates, r->cal.ambiguous ? "true" : "false", r->cal.rawrun_callsites,
            r->cal.rawrun_lea_sites, r->cal.e8_sites, r->cal.call_targets, r->cal.text_rva,
            r->cal.text_size, r->cal.scanned, r->cal_ms, r->cal.error, esc_verdict0);

    {
        BwReport* b = (BwReport*)&r->bw;
        char ev[400]; pr_esc(b->verdict, ev, sizeof(ev));
        fprintf(jf, "  \"bootstrap_wait\": {\"dm_present\": %s, \"wait_ms\": %llu, \"timeout_ms\": %llu,"
                    " \"polls\": %d, \"first_hit_ms\": %llu, \"how\": \"%s\", \"gt\": \"0x%llX\","
                    " \"error\": \"%s\", \"note\": \"%s\"},\n",
                b->dm_present == 1 ? "true" : (b->dm_present == -1 ? "null" : "false"),
                b->wait_ms, b->timeout_ms, b->polls, b->first_hit_ms, b->how, b->gt, b->error, ev);
    }
    {
        GtReport* g = (GtReport*)&r->gtrep;
        char esc_verdict[512]; pr_esc(g->verdict, esc_verdict, sizeof(esc_verdict));
        fprintf(jf, "  \"gt_reconstruction\": {\"attempted\": %s, \"status\": \"%s\","
                    " \"method\": \"%s\", \"window_used\": %s, \"window\": \"0x%llX..0x%llX\","
                    " \"ms_anchor\": %llu, \"ms_nav\": %llu, \"anchor_found\": %s,"
                    " \"anchor_ts\": \"0x%llX\", \"anchor_data\": \"0x%llX\", \"anchor_layout\": \"data+0x%X len+0x%X\","
                    " \"needle_hits\": %llu, \"key_refs\": %d, \"node_array\": \"0x%llX\", \"node_slots\": %d,"
                    " \"gt_addr\": \"0x%llX\", \"gt_node_off\": \"0x%X\", \"gt_lsizenode\": %d,"
                    " \"keys_found\": %d, \"has_typeof\": %s, \"has_game\": %s, \"state\": \"0x%llX\","
                    " \"state_gt_off\": \"0x%X\", \"state_tt\": %d, \"state_stack_ok\": %s,"
                    " \"scanned\": \"0x%llX\", \"ms\": %llu, \"error\": \"%s\", \"note\": \"%s\"},\n",
                r->gt_attempted ? "true" : "false", r->gt_status,
                g->method_name[0] ? g->method_name : "-", g->window_used ? "true" : "false",
                g->window_lo, g->window_hi, g->ms_anchor, g->ms_nav,
                g->anchor_ts ? "true" : "false",
                g->anchor_ts, g->anchor_data,
                g->ca.n_anchor ? g->ca.lay[g->anchor_layout].data_off : 0,
                g->ca.n_anchor ? g->ca.lay[g->anchor_layout].len_off : 0,
                g->ca.raw_hits, g->key_refs, g->node_start, g->node_slots, g->gt, g->gt_node_off,
                g->gt_lsizenode, g->keys_found, g->has_typeof ? "true" : "false",
                g->has_game ? "true" : "false", g->state, g->state_gt_off, g->state_tt_value,
                g->state_stack_ok ? "true" : "false", g->scanned, g->ms, g->error, esc_verdict);
    }
    {
        SfReport* f = (SfReport*)&r->sf;
        char ev[600]; pr_esc(f->note, ev, sizeof(ev));
        fprintf(jf, "  \"state_fingerprint\": {\"needle\": \"%s\", \"needle_hits\": %llu, \"layout_counts\": [",
                f->needle ? f->needle : "typeof", f->needle_hits);
        for (int i = 0; i < f->n_layout && i < SF_MAX_LAYOUT; i++)
            fprintf(jf, "%s%d", i ? "," : "", f->layout_counts[i]);
        fprintf(jf, "], \"layout_matches_total\": %d, \"valid_tstrings\": %d, \"needle2\": \"%s\","
                    " \"needle2_hits\": %llu, \"needle2_valid_tstrings\": %d, \"dm_present\": %s,"
                    " \"gt_ok\": %s, \"diagnosis\": \"%s\", \"ms\": %llu, \"note\": \"%s\"},\n",
                f->layout_matches_total, f->valid_tstrings, f->needle2 ? f->needle2 : "print",
                f->needle2_hits, f->needle2_valid_tstrings, f->dm_present ? "true" : "false",
                f->gt_ok ? "true" : "false", f->diagnosis[0] ? f->diagnosis : "SKIPPED", f->ms, ev);
    }
    {
        PoRvaCache* rc = (PoRvaCache*)&r->rvaca;
        PoStateCache* sc = (PoStateCache*)&r->stca;
        char e1[260], e2[260];
        pr_esc(rc->reason, e1, sizeof(e1));
        pr_esc(sc->reason, e2, sizeof(e2));
        fprintf(jf, "  \"production_optimizer\": {\"cache_loaded\": %s, \"cache_valid\": %s,"
                    " \"rva_cache\": {\"loaded\": %s, \"valid\": %s, \"used\": %s, \"anchor_ok\": %s,"
                    " \"profile_ok\": %s, \"throw_rva\": \"0x%llX\", \"f_call_rva\": \"0x%llX\","
                    " \"ms_load\": %llu, \"ms_validate\": %llu, \"note\": \"%s\"},"
                    " \"state_cache\": {\"loaded\": %s, \"valid\": %s, \"used\": %s, \"tt_ok\": %s,"
                    " \"gt_field_ok\": %s, \"key_typeof_ok\": %s, \"state\": \"0x%llX\", \"gt\": \"0x%llX\","
                    " \"ms_validate\": %llu, \"note\": \"%s\"},"
                    " \"snippet\": {\"name\": \"%s\", \"src_len\": %llu, \"digest\": \"%s\","
                    " \"bytecode_available\": %s, \"why\": \"%s\"}},\n",
                (rc->loaded || sc->loaded) ? "true" : "false",
                (rc->valid || rc->used || sc->valid || sc->used) ? "true" : "false",
                rc->loaded ? "true" : "false", rc->valid ? "true" : "false", rc->used ? "true" : "false",
                rc->anchor_ok ? "true" : "false", rc->profile_ok ? "true" : "false",
                rc->throw_rva, rc->f_call_rva, rc->ms_load, rc->ms_validate, e1,
                sc->loaded ? "true" : "false", sc->valid ? "true" : "false", sc->used ? "true" : "false",
                sc->tt_ok ? "true" : "false", sc->gt_field_ok ? "true" : "false",
                sc->key_typeof_ok ? "true" : "false", sc->state, sc->gt, sc->ms_validate, e2,
                r->snip.name, r->snip.src_len, r->snip.digest,
                r->snip.bytecode_available ? "true" : "false", r->snip.why);
        ShReport* sh = (ShReport*)&r->sh;
        char e3[300]; pr_esc(sh->reason, e3, sizeof(e3));
        fprintf(jf, "  \"scenario_handler\": {\"scenario\": \"%s\", \"status\": \"%s\","
                    " \"net_errors_recent\": %d, \"net_window_ms\": %llu, \"net_unstable\": %s,"
                    " \"net_waited\": %s, \"ms\": %llu, \"note\": \"%s\"},\n",
                sh->scenario[0] ? sh->scenario : "UNKNOWN", sh->status[0] ? sh->status : "UNKNOWN",
                sh->net.errors_recent, sh->net.window_ms, sh->net.unstable ? "true" : "false",
                r->net_waited ? "true" : "false", sh->ms, e3);
        // telemetria: monta a partir do que cada estágio mediu (nada estimado)
        TcInput in; memset(&in, 0, sizeof(in));
        in.cal_ms = r->cal_ms;
        in.gt_ms = r->gtrep.ms;
        in.abi_ms = r->abi_ms;
        in.exec_ms = r->exec_ms;
        in.total_ms = r->total_ms;
        in.abi_iterations = r->abi_iterations;
        in.abi_probes = r->abi_probes;
        in.cal_failures = r->cal_failures;
        in.gt_failures = r->gt_failures;
        in.exec_aborted = r->exec_aborted;
        in.dm_polls = r->bw.polls;
        in.needle_hits = r->sf.needle_hits;
        in.valid_tstrings = r->sf.valid_tstrings;
        in.diagnosis = r->sf_status;
        in.rva_cache_used = r->rvaca.used;
        in.gt_cache_used = r->stca.used;
        in.snippet_digest = r->snip.digest;
        tc_fill((Telemetry*)&r->tele, &in);
        Telemetry* t = (Telemetry*)&r->tele;
        char e4[220]; pr_esc(t->note, e4, sizeof(e4));
        fprintf(jf, "  \"telemetry\": {\"calibration_ms\": %llu, \"gt_reconstruction_ms\": %llu,"
                    " \"abi_derivation_ms\": %llu, \"lua_execution_ms\": %llu, \"total_ms\": %llu,"
                    " \"chain_ms\": %llu, \"latency_sum_ms\": %llu,"
                    " \"abi_iterations\": %d, \"abi_probes\": %d, \"calibration_failures\": %d,"
                    " \"gt_failures\": %d, \"exec_aborted\": %s, \"dm_polls\": %d,"
                    " \"needle_hits\": %llu, \"valid_tstrings\": %llu, \"diagnosis\": \"%s\","
                    " \"rva_cache_used\": %s, \"gt_cache_used\": %s, \"snippet_digest\": \"%s\","
                    " \"note\": \"%s\"},\n",
                t->calibration_ms, t->gt_reconstruction_ms, t->abi_derivation_ms, t->lua_execution_ms,
                t->total_ms, r->chain_ms, t->latency_sum_ms, t->abi_iterations, t->abi_probes,
                t->calibration_failures, t->gt_failures, t->exec_aborted ? "true" : "false",
                t->dm_polls, t->needle_hits, t->valid_tstrings, t->diagnosis,
                t->rva_cache_used ? "true" : "false", t->gt_cache_used ? "true" : "false",
                t->snippet_digest, e4);
    }
    {
        PoRvaCache* rc = (PoRvaCache*)&r->rvaca;
        PoAbiCache* ac = (PoAbiCache*)&r->abica;
        char e5[260]; pr_esc(ac->reason, e5, sizeof(e5));
        unsigned long long lr = po_get_luau_load();
        char e6[300]; pr_esc(r->luau_why, e6, sizeof(e6));
        fprintf(jf, "  \"luau_load_resolution\": {\"rva\": \"0x%llX\", \"cache_rva\": \"0x%llX\","
                    " \"status\": \"%s\", \"bytecode_available\": %s, \"why\": \"%s\"},\n",
                lr, rc->luau_load_rva, lr ? "CANDIDATE" : "FAILED",
                lr ? "false" : "false",      // bytecode só com validação por execução (pendente)
                lr ? e6 : (r->snip.bytecode_available ? e6 : "sem RVA de luau_load: caminho de bytecode desligado"));
        fprintf(jf, "  \"rva_cache_validation\": {\"build_version\": \"%s\", \"cache_build_version\": \"%s\","
                    " \"base_address\": \"0x%llX\", \"cache_base\": \"0x%llX\", \"version_ok\": %s,"
                    " \"base_ok\": %s, \"cache_used\": %s, \"calibration_ms\": %llu},\n",
                r->bd.version, rc->build_version, r->base, rc->base_address,
                (rc->build_version[0] && !strcmp(rc->build_version, r->bd.version)) ? "true" : "false",
                rc->base_ok ? "true" : "false", rc->used ? "true" : "false", r->cal_ms);
        fprintf(jf, "  \"abi_cache_validation\": {\"loaded\": %s, \"valid\": %s, \"layout_used\": %s,"
                    " \"fields\": %d, \"derivation_ms\": %llu, \"note\": \"%s\"},\n",
                ac->loaded ? "true" : "false", ac->valid ? "true" : "false", ac->used ? "true" : "false",
                ac->n_field, r->abi_ms, e5);
    }
    fprintf(jf, "  \"state_scanner\": {\"lua_state\": \"0x%llX\", \"status\": \"%s\", \"source\": \"%s\","
                " \"gt\": \"0x%llX\"},\n",
            r->state_va, r->state_valid ? "VALID" : "INVALID",
            r->state_source[0] ? r->state_source : "-", r->gt);

    fprintf(jf, "  \"abi_derivation\": {\"attempted\": %s, \"iterations\": %d, \"fills\": %d,"
                " \"probes\": %d, \"offsets_derived\": %d, \"status\": \"%s\", \"ms\": %llu,"
                " \"stack_intact\": %s, \"target_dead\": %s, \"note\": \"%s\"},\n",
            r->abi_attempted ? "true" : "false", r->abi_iterations, r->abi.n_fill,
            r->abi_probes, r->abi.n_derived_offsets,
            r->abi_attempted ? (r->abi_derived ? "DERIVED" : "FAILED") : "SKIPPED",
            r->abi_ms, (r->abi_attempted && r->abi.stack_intact == 0) ? "false" : "true",
            r->target_dead ? "true" : "false", r->abi_status);

    fprintf(jf, "  \"callinfo_layout\": [");
    for (int i = 0; i < r->n_layout; i++)
        fprintf(jf, "%s\n    {\"offset\": \"0x%02X\", \"field\": \"%s\", \"value\": \"0x%llX\","
                    " \"source\": \"%s\", \"evidence\": \"%s\"}",
                i ? "," : "", r->layout[i].offset, r->layout[i].field, r->layout[i].value,
                r->layout[i].source, r->layout[i].evidence);
    fprintf(jf, "%s],\n", r->n_layout ? "\n  " : "");

    fprintf(jf, "  \"lua_exec_status\": \"%s\",\n  \"test_output\": \"%s\",\n  \"exec_aborted\": %s,\n",
            esc_status, esc_out, r->exec_aborted ? "true" : "false");
    fprintf(jf, "  \"execution_ms\": %llu,\n  \"total_ms\": %llu,\n", r->exec_ms, r->total_ms);
    // estado parcial explícito: o que foi medido até a falha
    fprintf(jf, "  \"partial_state\": {\"inflight\": %s, \"probes\": [",
            (r->status[0] && strcmp(r->status, "SUCCESS") && strcmp(r->status, "READY_NOT_ARMED")) ? "true" : "false");
    for (int i = 0; i < r->abi.n_probe; i++) {
        AfiProbe* p = (AfiProbe*)&r->abi.probe[i];   // acesso somente-leitura
        fprintf(jf, "%s{\"offset\": %u, \"faulted\": %s, \"status\": %d, \"rip\": \"0x%llX\","
                    " \"addr\": \"0x%llX\", \"attrib\": \"%s\"}",
                i ? "," : "", p->offset, p->faulted ? "true" : "false", p->status, p->rip, p->addr, p->attrib);
    }
    fprintf(jf, "], \"fills\": [");
    for (int i = 0; i < r->abi.n_fill; i++)
        fprintf(jf, "%s{\"offset\": %u, \"value\": \"0x%llX\", \"why\": \"%s\"}",
                i ? "," : "", r->abi.fill[i].offset, r->abi.fill[i].value, r->abi.fill[i].why);
    fprintf(jf, "], \"last_fault\": ");
    if (r->abi.n_fault) {
        AfiFault* f = (AfiFault*)&r->abi.fault[r->abi.n_fault - 1];
        fprintf(jf, "{\"code\": \"0x%llX\", \"rip\": \"0x%llX\", \"access\": \"%s\", \"addr\": \"0x%llX\"}",
                f->code, f->rip, f->text, f->addr);
    } else fprintf(jf, "null");
    fprintf(jf, "},\n  \"magic\": \"hv1-production\"\n}\n");
    fclose(jf);
    printf("MEASURE json=%s\n", o->out_json);
    return 1;
}