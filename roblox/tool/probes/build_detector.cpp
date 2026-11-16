// build_detector.cpp — ver build_detector.h.
#include "build_detector.h"
#include <tlhelp32.h>
#include <psapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// Tabela de RVAs por build. Só entra aqui o que foi MEDIDO numa build concreta — e cada linha é
// fallback, nunca a fonte primária (a calibração estrutural é que manda).
static BdEntry g_table[] = {
    { "0.747.0.7471481", "4ea8e85481e34f46", 0x266A440ULL, 0x266A470ULL, 0x268D6F0ULL,
      "medido 2026-11-15 (P1.7/P1.8: rawrun 0x266A440, throw 0x266A470, f_call 0x268D6F0)" },
};

int bd_table_count(void) { return (int)(sizeof(g_table) / sizeof(g_table[0])); }
const BdEntry* bd_table_get(int idx) {
    if (idx < 0 || idx >= bd_table_count()) return NULL;
    return &g_table[idx];
}

int bd_table_find(const BdReport* r) {
    // casa por versão SÓ quando ela veio do próprio módulo: o nome do log do Roblox não diz nada
    // sobre um alvo que não é o cliente (medido: rcm_selftest.exe sem recurso de versão casava a
    // tabela da 0.747 pelo log e o fallback era aplicado ao alvo errado)
    for (int i = 0; i < bd_table_count(); i++) {
        if (r->version_trusted && r->version[0] && !strcmp(g_table[i].version, r->version)) return i;
        if (r->from_path && r->hash[0] && !_stricmp(g_table[i].hash, r->hash)) return i;
    }
    return -1;
}

static int bd_module_entry(DWORD pid, const char* name, MODULEENTRY32* out) {
    HANDLE ms = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
    if (ms == INVALID_HANDLE_VALUE) return 0;
    MODULEENTRY32 me; memset(&me, 0, sizeof(me)); me.dwSize = sizeof(me);
    int found = 0;
    if (Module32First(ms, &me)) do {
        if (!_stricmp(me.szModule, name)) { *out = me; found = 1; break; }
    } while (Module32Next(ms, &me));
    CloseHandle(ms);
    return found;
}

// "0.747.0.7471481" do recurso de versão do módulo (VS_FIXEDFILEINFO, 4 x WORD)
static int bd_version_from_resource(const char* path, char* out, size_t cap) {
    DWORD dummy = 0;
    DWORD sz = GetFileVersionInfoSizeA(path, &dummy);
    if (!sz) return 0;
    void* buf = malloc(sz);
    if (!buf) return 0;
    int ok = 0;
    if (GetFileVersionInfoA(path, 0, sz, buf)) {
        VS_FIXEDFILEINFO* fi = NULL; UINT len = 0;
        if (VerQueryValueA(buf, "\\", (void**)&fi, &len) && fi) {
            unsigned a = HIWORD(fi->dwFileVersionMS), b = LOWORD(fi->dwFileVersionMS);
            unsigned c = HIWORD(fi->dwFileVersionLS), d = LOWORD(fi->dwFileVersionLS);
            snprintf(out, cap, "%u.%u.%u.%u", a, b, c, d);
            ok = (a != 0 || b != 0 || c != 0);
        }
    }
    free(buf);
    return ok;
}

// hash do caminho do módulo, SEM o prefixo "version-" (a tabela guarda o hash puro; comparar com o
// prefixo dava tabela=-1 numa build que estava na tabela — medido no cliente 0.747.0.377)
static int bd_hash_from_path(const char* path, char* out, size_t cap) {
    const char* p = path;
    while (*p) p++;
    // procura o último "\version-" antes do nome do arquivo
    for (const char* q = path; *q; q++) {
        if ((q == path || q[-1] == '\\') && !_strnicmp(q, "version-", 8)) {
            const char* e = q;
            while (*e && *e != '\\') e++;
            const char* h = q;
            if (!_strnicmp(q, "version-", 8)) h = q + 8;      // descarta o prefixo
            size_t n = (size_t)(e - h);
            if (n >= cap) n = cap - 1;
            memcpy(out, h, n); out[n] = 0;
            return n > 0;
        }
    }
    (void)p;
    return 0;
}

// log mais recente: "<versao>_<timestamp>Z_Player_<pid>_last.log"
static int bd_version_from_log(char* out, size_t cap) {
    const char* la = getenv("LOCALAPPDATA");
    if (!la) return 0;
    char pat[512];
    snprintf(pat, sizeof(pat), "%s\\Roblox\\logs\\*_Player_*.log", la);
    WIN32_FIND_DATAA fd; memset(&fd, 0, sizeof(fd));
    HANDLE h = FindFirstFileA(pat, &fd);
    if (h == INVALID_HANDLE_VALUE) return 0;
    FILETIME best = {0, 0}; char name[260] = {0};
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        if (CompareFileTime(&fd.ftLastWriteTime, &best) > 0) {
            best = fd.ftLastWriteTime;
            snprintf(name, sizeof(name), "%s", fd.cFileName);
        }
    } while (FindNextFileA(h, &fd));
    FindClose(h);
    if (!name[0]) return 0;
    const char* us = strchr(name, '_');
    if (!us) return 0;
    size_t n = (size_t)(us - name);
    if (n >= cap) n = cap - 1;
    memcpy(out, name, n); out[n] = 0;
    return n > 0;
}

int bd_detect(DWORD pid, const char* module, BdReport* out) {
    memset(out, 0, sizeof(*out));
    out->table_entry = -1;
    unsigned long long t0 = GetTickCount64();
    MODULEENTRY32 me; memset(&me, 0, sizeof(me));
    if (!bd_module_entry(pid, module, &me)) {
        snprintf(out->note, sizeof(out->note), "modulo %s nao encontrado em pid %lu", module, pid);
        out->ms = GetTickCount64() - t0;
        return 0;
    }
    snprintf(out->module_path, sizeof(out->module_path), "%s", me.szExePath);
    out->from_version_resource = bd_version_from_resource(me.szExePath, out->version, sizeof(out->version));
    out->version_trusted = out->from_version_resource ? 1 : 0;
    snprintf(out->version_source, sizeof(out->version_source), "%s",
             out->from_version_resource ? "resource" : "none");
    out->from_path = bd_hash_from_path(me.szExePath, out->hash, sizeof(out->hash));
    if (!out->version[0]) {
        out->from_log = bd_version_from_log(out->version, sizeof(out->version));
        if (out->from_log) snprintf(out->version_source, sizeof(out->version_source), "log");
    }
    out->table_matches = (bd_table_find(out) >= 0) ? 1 : 0;
    out->table_entry = bd_table_find(out);
    snprintf(out->note, sizeof(out->note), "version_resource=%d path_hash=%d log=%d tabela=%d",
             out->from_version_resource, out->from_path, out->from_log, out->table_entry);
    out->ms = GetTickCount64() - t0;
    printf("MEASURE bd: versao=%s hash=%s tabela=%d (%d ms) path=%s\n",
           out->version[0] ? out->version : "?", out->hash[0] ? out->hash : "?", out->table_entry,
           (int)out->ms, out->module_path);
    return out->version[0] || out->hash[0];
}