// mo-rbx-host.cpp — host CLI HV-2 (Luau nativo). Substitui o host Lua 5.4 do 1.0:
// uma unica VM para CLI, UI e selftest, com os mesmos modulos registrados.
//
// Uso:
//   mo-rbx-host.exe --selftest [tests/selftest.luau]   roda a suite offline (canal nulo)
//   mo-rbx-host.exe --status                           imprime o manifesto de modulos
//   mo-rbx-host.exe --check <arquivo>                  compila sem executar
//   mo-rbx-host.exe --run <arquivo> [--attach [pid]]   executa (com ou sem canal HV)
//   mo-rbx-host.exe --exec "<codigo>"                  executa codigo inline
//   mo-rbx-host.exe <arquivo>                          atalho de --run
//   mo-rbx-host.exe --integrity                        veredito do Integrity Verifier (v1.3)
//   mo-rbx-host.exe --write-baseline [path]            grava o baseline da build (usado pelo build)
#include "rbx_core.h"
#include "rbx_bridge_api.h"
#include "rbx_slots_render.h"
#include "rbx_modules.h"
#include "rbx_update.h"

#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <tlhelp32.h>

#include "lua.h"
#include "lualib.h"

static lua_State* L = NULL;

static void host_log(const char* line) { printf("[log] %s\n", line); fflush(stdout); }

static uint32_t find_rbx_pid() {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return 0;
    PROCESSENTRY32 pe;
    pe.dwSize = sizeof(pe);
    uint32_t pid = 0;
    if (Process32First(snap, &pe)) {
        do {
            if (!_stricmp(pe.szExeFile, "RobloxPlayerBeta.exe")) { pid = pe.th32ProcessID; break; }
        } while (Process32Next(snap, &pe));
    }
    CloseHandle(snap);
    return pid;
}

static int read_file_all(const char* path, char** out, size_t* outlen) {
    HANDLE f = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) return 0;
    DWORD sz = GetFileSize(f, NULL);
    if (sz == INVALID_FILE_SIZE || sz > 32u * 1024u * 1024u) { CloseHandle(f); return 0; }
    char* buf = (char*)malloc(sz + 1);
    if (!buf) { CloseHandle(f); return 0; }
    DWORD rd = 0;
    BOOL ok = ReadFile(f, buf, sz, &rd, NULL);
    CloseHandle(f);
    if (!ok) { free(buf); return 0; }
    buf[rd] = 0;
    *out = buf;
    *outlen = rd;
    return 1;
}

static int run_file(const char* path, int with_ontick) {
    char* src = NULL;
    size_t len = 0;
    if (!read_file_all(path, &src, &len)) {
        printf("FAIL: nao foi possível ler %s (err=%lu)\n", path, GetLastError());
        return 2;
    }
    int r = rbx::exec_source(L, src, len, path);
    free(src);
    if (r != 0) {
        const char* e = lua_tostring(L, -1);
        printf("FAIL: %s\n", e ? e : "erro desconhecido");
        lua_pop(L, 1);
        return 1;
    }
    if (!with_ontick) return 0;

    lua_getglobal(L, "ontick");
    int has_tick = lua_isfunction(L, -1);
    lua_pop(L, 1);
    if (!has_tick) return 0;

    double t0 = (double)GetTickCount64() / 1000.0;
    double last = t0;
    for (;;) {
        double now = (double)GetTickCount64() / 1000.0;
        if ((GetAsyncKeyState(VK_F9) & 1)) { printf("F9: saindo\n"); break; }

        lua_getglobal(L, "ontick");
        lua_pushnumber(L, now - last);
        if (lua_pcall(L, 1, 0, 0)) {
            const char* e = lua_tostring(L, -1);
            printf("FAIL ontick: %s\n", e ? e : "?");
            lua_pop(L, 1);
            break;
        }
        last = now;
        rbx::task_step(now - t0);
        Sleep(50);
    }
    return 0;
}

static void print_status() {
    printf("%s %s — %d modulos, %d funcoes\n\n", RBX_EXECUTOR, RBX_VERSION, rbx::module_count(), rbx::func_count());
    rbx::push_status(L);
    lua_pushnil(L);
    while (lua_next(L, -2)) {
        const char* name = lua_tostring(L, -2);
        lua_getfield(L, -1, "state");
        const char* st = lua_tostring(L, -1);
        lua_getfield(L, -2, "note");
        const char* note = lua_tostring(L, -1);
        lua_getfield(L, -3, "funcs");
        int nf = lua_istable(L, -1) ? (int)lua_objlen(L, -1) : 0;
        printf("%-12s %-8s %2d funcs  %s\n", name ? name : "?", st ? st : "?", nf, note ? note : "");
        lua_pop(L, 3);
        lua_pop(L, 1);
    }
    lua_pop(L, 1);
}

static int selftest(const char* path) {
    char* src = NULL;
    size_t len = 0;
    if (!read_file_all(path, &src, &len)) {
        printf("FAIL: nao foi possível ler %s\n", path);
        return 2;
    }
    printf("== selftest HV-2 (%s) ==\n", path);
    int r = rbx::exec_source(L, src, len, "@selftest");
    free(src);
    if (r != 0) {
        const char* e = lua_tostring(L, -1);
        printf("FAIL: erro fatal no selftest: %s\n", e ? e : "?");
        return 1;
    }
    lua_getglobal(L, "__SELFTEST");
    if (!lua_istable(L, -1)) { printf("FAIL: suite nao publicou __SELFTEST\n"); return 1; }
    lua_getfield(L, -1, "pass"); int pass = (int)lua_tointeger(L, -1); lua_pop(L, 1);
    lua_getfield(L, -1, "fail"); int fail = (int)lua_tointeger(L, -1); lua_pop(L, 1);
    lua_getfield(L, -1, "ms");   double ms = lua_tonumber(L, -1);      lua_pop(L, 1);
    // Testes NATIVOS do encoder de opcode (P1.2a) entram no MESMO total: eles provam a lei no
    // codigo do binario (tabelas + macro), coisa que a suite Luau nao alcanca.
    int ep = 0, ef = 0;
    rbx::enc_selftest(&ep, &ef);
    printf("\nRESULT: %d pass / %d fail  (%.1f ms)\n", pass + ep, fail + ef, ms);
    printf("selftest: %d pass, %d fail, %.1f ms (luau %d/%d + encoder %d/%d)\n",
           pass + ep, fail + ef, ms, pass, fail, ep, ef);
    return (fail + ef) == 0 ? 0 : 1;
}

int main(int argc, char** argv) {
    setvbuf(stdout, NULL, _IONBF, 0);
    rbx::set_log(host_log);

    const char* mode     = NULL;
    const char* file     = NULL;
    const char* inline_  = NULL;
    const char* enc      = "raw";
    const char* outpath  = NULL;
    int         attach   = 0;
    int         um       = 0;
    int         hv       = 0;
    uint32_t    want_pid = 0;

    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--selftest"))  { mode = "selftest"; if (i + 1 < argc && argv[i+1][0] != '-') file = argv[++i]; }
        else if (!strcmp(argv[i], "--status")) { mode = "status"; }
        else if (!strcmp(argv[i], "--check"))  { mode = "check";  if (i + 1 < argc) file = argv[++i]; }
        else if (!strcmp(argv[i], "--run"))    { mode = "run";    if (i + 1 < argc && argv[i+1][0] != '-') file = argv[++i]; }
        else if (!strcmp(argv[i], "--exec"))   { mode = "exec";   if (i + 1 < argc) inline_ = argv[++i]; }
        else if (!strcmp(argv[i], "--integrity")) { mode = "integrity"; }
        else if (!strcmp(argv[i], "--version")) { mode = "version"; }
        else if (!strcmp(argv[i], "--sandbox-child")) {
            mode = "sandbox-child";
            if (i + 2 < argc) { file = argv[++i]; enc = argv[++i]; if (i + 1 < argc && argv[i+1][0] != '-') outpath = argv[++i]; }
        }
        else if (!strcmp(argv[i], "--write-baseline")) { mode = "write-baseline"; if (i + 1 < argc && argv[i+1][0] != '-') file = argv[++i]; }
        else if (!strcmp(argv[i], "--write-baseline-for")) { mode = "write-baseline-for"; if (i + 1 < argc) file = argv[++i]; }
        else if (!strcmp(argv[i], "--emit-bytecode")) { mode = "emit"; if (i + 1 < argc) file = argv[++i]; }
        else if (!strcmp(argv[i], "--run-bc"))  { mode = "runbc"; if (i + 1 < argc) file = argv[++i]; }
        else if (!strcmp(argv[i], "--enc"))     { if (i + 1 < argc) enc = argv[++i]; }
        else if (!strcmp(argv[i], "--out"))     { if (i + 1 < argc) outpath = argv[++i]; }
        else if (!strcmp(argv[i], "--attach")) { attach = 1; if (i + 1 < argc && argv[i+1][0] != '-') want_pid = (uint32_t)strtoul(argv[++i], NULL, 10); }
        else if (!strcmp(argv[i], "--um"))     { um = 1; }
        else if (!strcmp(argv[i], "--hv"))     { hv = 1; }
        else if (!strcmp(argv[i], "--no-tick")) { /* ignora ontick loop */ }
        else if (argv[i][0] != '-') { if (!mode) { mode = "run"; file = argv[i]; } }
    }
    if (!mode) {
        printf("HV-2 host\n  --selftest [arquivo]\n  --status\n  --check <arquivo>\n  --run <arquivo> [--attach [pid]]\n  --exec \"<codigo>\"\n  --integrity\n  --write-baseline [path]\n  --write-baseline-for <binario>\n  --sandbox-child <src> <out> [budget_ms]\n  --emit-bytecode <arquivo> [--enc raw|w|o|a] [--out <destino>]\n  --run-bc <arquivo>\n");
        return 2;
    }

    // ---- v1.6: AUTO-UPDATE: swap pendente e limpeza do .old -----------------------
    // O updater grava <exe>.new e verifica o sha; a TROCA so' pode acontecer fora da execucao do
    // arquivo mapeado, entao acontece aqui, no primeiro start depois do download. `--selftest` tambem
    // passa por aqui (o binario novo tem de assumir antes de qualquer diagnostico).
    {
        char self[MAX_PATH] = {0};
        GetModuleFileNameA(NULL, self, MAX_PATH);
        char staged[600] = {0};
        if (rbx::update_pending(self, staged, sizeof(staged)) && strcmp(mode, "version") != 0) {
            char line[512];
            int arc = rbx::update_apply(self, line, sizeof(line));
            printf("%s\n", line);
            if (arc == 0) {
                printf("UPDATE_APPLIED: reinicie para usar o binario novo (esta execucao continua a antiga)\n");
            }
            rbx::update_cleanup_old(self, line, sizeof(line));
            fflush(stdout);
        } else {
            char line[512];
            rbx::update_cleanup_old(self, line, sizeof(line));
        }
    }

    // ---- v1.3: INTEGRITY VERIFIER ------------------------------------------------
    // Roda antes do canal e do luaL_newstate: binario adulterado nao abre VM, nao le o alvo e nao
    // executa script. `--selftest` e' isento de proposito (e' o caminho de diagnostico que precisa
    // funcionar mesmo quando a integridade nao pode ser estabelecida); os dois modos abaixo tambem.
    if (strcmp(mode, "write-baseline-for") == 0) {
        if (!file) { printf("BASELINE_FAIL: --write-baseline-for exige o caminho do binario\n"); return 2; }
        int rc = rbx::integrity_write_baseline_for(file, NULL);
        char why[512];
        rbx::integrity_self_ok(why, sizeof(why));
        printf("%s\n", rc == 0 ? "BASELINE_ENTRY_WRITTEN" : "BASELINE_FAIL");
        return rc == 0 ? 0 : 1;
    }
    if (strcmp(mode, "write-baseline") == 0) {
        int rc = rbx::integrity_write_baseline(file);
        char why[512];
        rbx::integrity_self_ok(why, sizeof(why));
        printf("%s\n", rc == 0 ? "BASELINE_WRITTEN" : "BASELINE_FAIL");
        printf("%s\n", why);
        return rc == 0 ? 0 : 1;
    }
    if (strcmp(mode, "version") == 0) {
        printf("%s %s\n", RBX_EXECUTOR, RBX_EXECUTOR_VERSION);
        return 0;
    }
    if (strcmp(mode, "integrity") == 0) {
        char why[512];
        int ok = rbx::integrity_self_ok(why, sizeof(why));
        printf("%s\n", why);
        return ok ? 0 : 9;
    }
    if (strcmp(mode, "selftest") != 0) {
        char why[512];
        int ok = rbx::integrity_self_ok(why, sizeof(why));
        if (!ok) {
            printf("%s\n", why);
            printf("REFUSED: execucao recusada pelo Integrity Verifier (binario nao confere com o baseline)\n");
            return 9;
        }
        if (strcmp(mode, "sandbox-child") != 0) host_log(why);   // o filho fala por arquivo
    }

    // v1.3: mode filho do sandbox roda DEPOIS do gate (binario adulterado nao roda wave nenhum)
    if (strcmp(mode, "sandbox-child") == 0) {
        return rbx::sandbox_child_main(file, enc, outpath ? atoi(outpath) : 200);
    }

    // CANAL PRIMEIRO, registrador depois: mod_instance resolve o global `workspace` (e o
    // DataModel) no momento do registro. Registrar antes de abrir o canal deixava
    // `workspace = nil` no CLI (medido 2026-11-14) porque datamodel() respondia 0.
    if (attach) {
        uint32_t pid = want_pid ? want_pid : find_rbx_pid();
        if (!pid) { printf("FAIL: RobloxPlayerBeta.exe nao encontrado\n"); return 1; }
        char e_um[220] = "nao tentado", e_hv[220] = "nao tentado";
        const char* live = NULL;
        if (!hv) {
            if (rbx::chan_open(rbx::CHAN_UM, pid)) live = "UM";
            else { strncpy_s(e_um, sizeof(e_um), rbx::last_error() ? rbx::last_error() : "?", _TRUNCATE); }
        }
        if (!live && !um) {
            if (rbx::chan_open(rbx::CHAN_HV, pid)) live = "HV";
            else { strncpy_s(e_hv, sizeof(e_hv), rbx::last_error() ? rbx::last_error() : "?", _TRUNCATE); }
        }
        if (!live) {
            printf("FAIL: nenhum canal abriu (pid=%u) UM=\"%s\" HV=\"%s\"\n", pid, e_um, e_hv);
            return 1;
        }
        printf("canal=%s pid=%u\n", live, pid);
    } else {
        rbx::chan_open(rbx::CHAN_NULL, 0);
    }

    L = luaL_newstate();
    if (!L) { printf("FAIL: luaL_newstate\n"); return 2; }
    luaL_openlibs(L);
    rbx::register_all(L);
    // v1.59: o renderer GDI e' registrado AQUI (o DLL nativo nao linka GDI).
    rbx::bridge_set_slot_render((int (*)(void*, int, int, void*))&slots_render);

    if (strcmp(mode, "selftest") == 0) {
        rbx::chan_open(rbx::CHAN_NULL, 0);       // offline: leitura de jogo falha por desenho
        // tempo da suite: sem rede externa, timeout curto evita 12 s de espera por teste
        SetEnvironmentVariableA("RBX_HTTP_TIMEOUT_MS", "400");
        return selftest(file ? file : "tests/selftest.luau");
    }
    if (strcmp(mode, "status") == 0) { print_status(); return 0; }

    if (strcmp(mode, "check") == 0) {
        if (!file) { printf("FAIL: --check exige arquivo\n"); return 2; }
        char* src = NULL; size_t len = 0;
        if (!read_file_all(file, &src, &len)) { printf("FAIL: nao foi possível ler %s\n", file); return 2; }
        int r = rbx::check_source(L, src, len, file);
        free(src);
        if (r != 0) { printf("SYNTAX-FAIL: %s\n", lua_tostring(L, -1)); return 1; }
        printf("SYNTAX-OK %s\n", file);
        return 0;
    }

    if (strcmp(mode, "emit") == 0) {
        if (!file) { printf("FAIL: --emit-bytecode exige arquivo\n"); return 2; }
        char* src = NULL; size_t len = 0;
        if (!read_file_all(file, &src, &len)) { printf("FAIL: nao foi possível ler %s (err=%lu)\n", file, GetLastError()); return 2; }
        int variant = !strcmp(enc, "w") ? 1 : !strcmp(enc, "o") ? 2 : !strcmp(enc, "a") ? 3 : !strcmp(enc, "raw") ? 0 : -1;
        if (variant < 0) { printf("FAIL: --enc desconhecido %s (raw|w|o|a)\n", enc); free(src); return 2; }
        char* blob = NULL; size_t bloblen = 0, iw = 0, aw = 0;
        int rc = rbx::compile_source_variant(src, len, variant, &blob, &bloblen, &iw, &aw);
        free(src);
        if (rc != 0 || !blob) { printf("FAIL: compile rc=%d\n", rc); return 1; }
        char dest[512];
        if (outpath) snprintf(dest, sizeof(dest), "%s", outpath);
        else snprintf(dest, sizeof(dest), "%s.luac", file);
        HANDLE f = CreateFileA(dest, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
        if (f == INVALID_HANDLE_VALUE) { printf("FAIL: nao foi possível criar %s (err=%lu)\n", dest, GetLastError()); free(blob); return 2; }
        DWORD wr = 0;
        BOOL okw = WriteFile(f, blob, (DWORD)bloblen, &wr, NULL);
        CloseHandle(f);
        free(blob);
        if (!okw || wr != bloblen) { printf("FAIL: escrita parcial %lu/%zu\n", (unsigned long)wr, bloblen); return 2; }
        printf("EMIT enc=%s bytes=%zu inst_words=%zu aux_words=%zu out=%s\n",
               enc, bloblen, iw, aw, dest);
        return 0;
    }

    if (strcmp(mode, "runbc") == 0) {
        if (!file) { printf("FAIL: --run-bc exige arquivo\n"); return 2; }
        char* bc = NULL; size_t blen = 0;
        if (!read_file_all(file, &bc, &blen)) { printf("FAIL: nao foi possível ler %s (err=%lu)\n", file, GetLastError()); return 2; }
        // Guarda de sanidade: luau_load NAO valida o container. Um blob truncado faz a VM abortar
        // (medido na revisao: rc=3 em 3400/3505/3500/2000 B, SIGSEGV em 3000/100 B). Recusar antes
        // de entrar no loader e' o unico jeito de o modo nao matar o processo sem diagnostico.
        if (blen < 32 || ((unsigned char)bc[0]) == 0 || ((unsigned char)bc[0]) > 64) {
            printf("FAIL: %s nao parece bytecode Luau (bytes=%zu, primeiro=0x%02x)\n",
                   file, blen, blen ? (unsigned char)bc[0] : 0);
            free(bc);
            return 2;
        }
        int r = luau_load(L, file, bc, blen, 0);
        free(bc);
        if (r != 0) {
            const char* e = lua_tostring(L, -1);
            printf("BC-LOAD status=%d erro=%s\n", r, e ? e : "?");
            return 1;
        }
        int c = lua_pcall(L, 0, 1, 0);
        if (c != 0) {
            const char* e = lua_tostring(L, -1);
            printf("BC-RUN status=%d erro=%s\n", c, e ? e : "?");
            return 1;
        }
        printf("BC-RESULT type=%s value=%s\n", luaL_typename(L, -1), lua_tostring(L, -1) ? lua_tostring(L, -1) : "nil");
        return 0;
    }

    if (strcmp(mode, "exec") == 0) {
        if (!inline_) { printf("FAIL: --exec sem codigo\n"); return 2; }
        int r = rbx::exec_source(L, inline_, strlen(inline_), "=exec");
        if (r != 0) { printf("FAIL: %s\n", lua_tostring(L, -1)); return 1; }
        printf("OK\n");
        return 0;
    }
    if (!file) { printf("FAIL: modo %s sem arquivo\n", mode); return 2; }
    return run_file(file, 1);
}