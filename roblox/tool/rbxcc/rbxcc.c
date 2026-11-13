// rbxcc.c — ponte CLI para o darklua (compilador/transformador Luau do projeto).
// Subcomandos:
//   downlevel <in.luau> <out.lua>   Luau -> Lua 5.1/5.4 (runtime legado)
//   bundle    <in.luau> <out.lua>   resolve require("./x") num arquivo unico
//   minify    <in.luau> <out.lua>   so minifica
//
// O binario do darklua NAO e' embutido: procure em RBXCC_DARKLUA, ao lado deste exe,
// ou em C:\hv\darklua\darklua.exe. Versao pinada: v0.19.0 (ver docs/COMPILER.md).
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#define MAXP 1024

static char g_exe_dir[MAXP] = {0};

static void exe_dir(void) {
    GetModuleFileNameA(NULL, g_exe_dir, MAXP);
    char* p = strrchr(g_exe_dir, '\\');
    if (p) *p = 0;
}

static int find_darklua(char* out) {
    char env[MAXP];
    DWORD n = GetEnvironmentVariableA("RBXCC_DARKLUA", env, sizeof(env));
    if (n > 0 && GetFileAttributesA(env) != INVALID_FILE_ATTRIBUTES) { strncpy_s(out, MAXP, env, _TRUNCATE); return 1; }

    _snprintf_s(out, MAXP, _TRUNCATE, "%s\\darklua.exe", g_exe_dir);
    if (GetFileAttributesA(out) != INVALID_FILE_ATTRIBUTES) return 1;

    strncpy_s(out, MAXP, "C:\\hv\\darklua\\darklua.exe", _TRUNCATE);
    if (GetFileAttributesA(out) != INVALID_FILE_ATTRIBUTES) return 1;

    return 0;
}

static int find_config(const char* name, char* out) {
    _snprintf_s(out, MAXP, _TRUNCATE, "%s\\%s", g_exe_dir, name);
    if (GetFileAttributesA(out) != INVALID_FILE_ATTRIBUTES) return 1;
    return 0;
}

static int run(char* cmdline) {
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    memset(&pi, 0, sizeof(pi));
    if (!CreateProcessA(NULL, cmdline, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi)) {
        fprintf(stderr, "rbxcc: CreateProcess falhou (err=%lu)\n", GetLastError());
        return -1;
    }
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    return (int)code;
}

int main(int argc, char** argv) {
    printf("rbxcc 2.0.0 (darklua bridge)\n");
    if (argc < 4) {
        fprintf(stderr,
            "uso: rbxcc downlevel|bundle|minify <entrada> <saida>\n"
            "     RBXCC_DARKLUA=<caminho do darklua.exe> sobrescreve a busca padrao\n");
        return 2;
    }
    exe_dir();

    char darklua[MAXP];
    if (!find_darklua(darklua)) {
        fprintf(stderr, "rbxcc: darklua.exe nao encontrado (defina RBXCC_DARKLUA)\n");
        return 3;
    }

    const char* mode = argv[1];
    const char* in   = argv[2];
    const char* out  = argv[3];
    if (GetFileAttributesA(in) == INVALID_FILE_ATTRIBUTES) {
        fprintf(stderr, "rbxcc: entrada nao existe: %s\n", in);
        return 4;
    }

    char cfg[MAXP] = {0};
    char cmd[MAXP * 4];
    if (!strcmp(mode, "minify")) {
        _snprintf_s(cmd, sizeof(cmd), _TRUNCATE,
                    "\"%s\" minify \"%s\" \"%s\"", darklua, in, out);
    } else if (!strcmp(mode, "downlevel")) {
        if (!find_config("luau2lua.json5", cfg)) { fprintf(stderr, "rbxcc: luau2lua.json5 ausente\n"); return 5; }
        _snprintf_s(cmd, sizeof(cmd), _TRUNCATE,
                    "\"%s\" process \"%s\" \"%s\" --config \"%s\"", darklua, in, out, cfg);
    } else if (!strcmp(mode, "bundle")) {
        if (!find_config("bundle.json5", cfg)) { fprintf(stderr, "rbxcc: bundle.json5 ausente\n"); return 5; }
        _snprintf_s(cmd, sizeof(cmd), _TRUNCATE,
                    "\"%s\" process \"%s\" \"%s\" --config \"%s\"", darklua, in, out, cfg);
    } else {
        fprintf(stderr, "rbxcc: modo desconhecido '%s'\n", mode);
        return 2;
    }

    int rc = run(cmd);
    if (rc != 0) {
        fprintf(stderr, "rbxcc: darklua terminou com codigo %d\n", rc);
        return rc;
    }
    WIN32_FILE_ATTRIBUTE_DATA fa;
    if (!GetFileAttributesExA(out, GetFileExInfoStandard, &fa)) {
        fprintf(stderr, "rbxcc: saida nao foi criada: %s\n", out);
        return 6;
    }
    printf("rbxcc: ok %s -> %s (%lu bytes)\n", in, out,
           (unsigned long)(fa.nFileSizeHigh ? 0 : fa.nFileSizeLow));
    return 0;
}