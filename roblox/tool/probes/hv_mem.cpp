// hv_mem.cpp — primitivas de memoria do alvo SEM painel e SEM driver, com escrita segura.
//
// Subcomandos (saida JSON em uma linha):
//   modules <pid>                      lista modulos relevantes (user32, kernel32, ntdll, win32u, kernelbase)
//   region  <pid> <va>                 QueryVirtualMemoryEx da regiao
//   read    <pid> <va> <n>             hex dos bytes
//   peek    <pid> <mod!export>         16 bytes do export + classificacao (original/thunk/patch14/jmp5)
//   write   <pid> <va> <hex> [--confirm]  SEM --confirm = dry-run. Com: backup -> patch -> verify -> ledger
//   undo    <id>                       restaura um backup do ledger
//
// Regras de seguranca da escrita (o "write secure" que o MCP expoe):
//   * dry-run por padrao; exige --confirm
//   * recusa se a regiao nao estiver comitada/legivel, se n>4096, ou se cruzar fronteira de regiao
//   * SEMPRE grava backup dos bytes originais em C:\hv\backups\<id>.bin + entrada no ledger
//   * SEMPRE le de volta e compara; falha de verificacao = erro explicito
//   * undo restaura pelo id do ledger, tambem com verify
#include <windows.h>
#include <winternl.h>
#include <tlhelp32.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// v1.68 (#0.2): token de VA nao-hex nao vira endereco silencioso (base 0 aceitava 'dm' -> 0).
// Falha fechada e nomeada: VA_INVALIDO com o token e o motivo, sem tocar o alvo.
static int mem_va_token_ok(const char* s) {
    if (!s || !*s) return 0;
    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) s += 2;
    if (!*s) return 0;
    size_t n = 0;
    for (const char* p = s; *p; p++, n++) {
        char c = *p;
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))) return 0;
    }
    return n >= 1 && n <= 16;
}
static int mem_va_invalido(const char* cmd, const char* tok) {
    printf("{\"ok\":false,\"exit\":5,\"verdict\":\"instrumento_invalido\",\"error\":\"VA_INVALIDO\",\"cmd\":\"%s\",\"va_token\":\"%s\",\"motivo\":\"token nao-hex (esperado [0x]hex de 1..16 digitos); nenhum byte foi lido/escrito\",\"target_touched\":false}\n", cmd, tok ? tok : "");
    return 5;
}

static DWORD find_pid(const char* name) {
    HANDLE s = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (s == INVALID_HANDLE_VALUE) return 0;
    PROCESSENTRY32 pe; pe.dwSize = sizeof(pe);
    DWORD pid = 0;
    if (Process32First(s, &pe)) do { if (!_stricmp(pe.szExeFile, name)) { pid = pe.th32ProcessID; break; } } while (Process32Next(s, &pe));
    CloseHandle(s);
    return pid;
}

static int module_range(DWORD pid, const char* dll, unsigned long long* lo, unsigned long long* hi) {
    HANDLE ms = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
    if (ms == INVALID_HANDLE_VALUE) return 0;
    int found = 0;
    MODULEENTRY32 me; memset(&me, 0, sizeof(me)); me.dwSize = sizeof(me);
    if (Module32First(ms, &me)) do {
        if (!_stricmp(me.szModule, dll)) { *lo = (unsigned long long)(ULONG_PTR)me.modBaseAddr; *hi = *lo + me.modBaseSize; found = 1; break; }
    } while (Module32Next(ms, &me));
    CloseHandle(ms);
    return found;
}

static HANDLE open_target(DWORD pid, DWORD access) {
    HANDLE h = OpenProcess(access, FALSE, pid);
    return h;
}

static void hexdump(const unsigned char* p, int n, char* out) {
    static const char* H = "0123456789ABCDEF";
    for (int i = 0; i < n; i++) { out[i * 2] = H[p[i] >> 4]; out[i * 2 + 1] = H[p[i] & 0xF]; }
    out[n * 2] = 0;
}
static void slashify(char* s) { for (; *s; s++) if (*s == 92) *s = '/'; }
static int unhex(const char* s, unsigned char* out, int cap) {
    int n = 0;
    for (const char* p = s; *p && n < cap; p += 2) {
        while (*p == ' ' || *p == ',') p++;
        if (!*p || !p[1]) break;
        char t[3] = { p[0], p[1], 0 };
        out[n++] = (unsigned char)strtoul(t, NULL, 16);
    }
    return n;
}

int main(int argc, char** argv) {
    setvbuf(stdout, NULL, _IONBF, 0);
    if (argc < 3) { printf("{\"ok\":false,\"error\":\"uso: hv_mem <modules|region|read|peek|write|undo> ...\"}\n"); return 2; }
    const char* cmd = argv[1];
    DWORD pid = 0;
    if (strcmp(cmd, "undo")) {           // undo identifica pid pelo proprio id do backup
        pid = (DWORD)strtoul(argv[2], NULL, 10);
        if (!pid) pid = find_pid(argv[2]);
        if (!pid) { printf("{\"ok\":false,\"error\":\"alvo nao encontrado\"}\n"); return 1; }
    }

    if (!strcmp(cmd, "modules")) {
        HANDLE ms = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
        if (ms == INVALID_HANDLE_VALUE) { printf("{\"ok\":false,\"error\":\"snapshot de modulos falhou err=%lu\"}\n", GetLastError()); return 1; }
        MODULEENTRY32 me; memset(&me, 0, sizeof(me)); me.dwSize = sizeof(me);
        printf("{\"ok\":true,\"pid\":%lu,\"modules\":[", pid);
        int first = 1;
        if (Module32First(ms, &me)) do {
            if (_stricmp(me.szModule, "user32.dll") && _stricmp(me.szModule, "kernel32.dll") &&
                _stricmp(me.szModule, "ntdll.dll") && _stricmp(me.szModule, "win32u.dll") &&
                _stricmp(me.szModule, "kernelbase.dll") && _stricmp(me.szModule, "d3d11.dll") &&
                _stricmp(me.szModule, "dxgi.dll")) continue;
            printf("%s{\"name\":\"%s\",\"base\":\"0x%llX\",\"size\":%lu}", first ? "" : ",",
                   me.szModule, (unsigned long long)(ULONG_PTR)me.modBaseAddr, (unsigned long)me.modBaseSize);
            first = 0;
        } while (Module32Next(ms, &me));
        printf("]}\n");
        CloseHandle(ms);
        return 0;
    }

    if (!strcmp(cmd, "region")) {
        if (argc < 4) { printf("{\"ok\":false,\"error\":\"falta va\"}\n"); return 2; }
        if (!mem_va_token_ok(argv[3])) return mem_va_invalido("region", argv[3]);
        unsigned long long va = _strtoui64(argv[3], NULL, 0);
        HANDLE h = open_target(pid, PROCESS_QUERY_INFORMATION);
        if (!h) { printf("{\"ok\":false,\"error\":\"OpenProcess err=%lu\"}\n", GetLastError()); return 1; }
        MEMORY_BASIC_INFORMATION mbi; memset(&mbi, 0, sizeof(mbi));
        SIZE_T r = VirtualQueryEx(h, (void*)(ULONG_PTR)va, &mbi, sizeof(mbi));
        CloseHandle(h);
        if (!r) { printf("{\"ok\":false,\"error\":\"VirtualQueryEx falhou\"}\n"); return 1; }
        printf("{\"ok\":true,\"va\":\"0x%llX\",\"base\":\"0x%llX\",\"size\":%llu,\"state\":%lu,\"protect\":%lu,\"type\":%lu}\n",
               va, (unsigned long long)(ULONG_PTR)mbi.BaseAddress, (unsigned long long)mbi.RegionSize,
               (unsigned long)mbi.State, (unsigned long)mbi.Protect, (unsigned long)mbi.Type);
        return 0;
    }

    if (!strcmp(cmd, "read") || !strcmp(cmd, "peek")) {
        unsigned long long va = 0; int n = 16;
        if (!strcmp(cmd, "read")) {
            if (argc < 5) { printf("{\"ok\":false,\"error\":\"falta va/size\"}\n"); return 2; }
            if (!mem_va_token_ok(argv[3])) return mem_va_invalido("read", argv[3]);
            va = _strtoui64(argv[3], NULL, 0);
            n = atoi(argv[4]); if (n <= 0 || n > 4096) { printf("{\"ok\":false,\"error\":\"size invalido\"}\n"); return 2; }
        } else {
            // peek <pid> <mod!export>: resolve o RVA na NOSSA copia e aplica na base do alvo
            char spec[128]; _snprintf_s(spec, sizeof(spec), _TRUNCATE, "%s", argv[3]);
            char* bang = strchr(spec, '!');
            if (!bang) { printf("{\"ok\":false,\"error\":\"formato mod!export\"}\n"); return 2; }
            *bang = 0;
            HMODULE hl = LoadLibraryA(spec);
            if (!hl) { printf("{\"ok\":false,\"error\":\"LoadLibrary %s err=%lu\"}\n", spec, GetLastError()); return 1; }
            FARPROC p = GetProcAddress(hl, bang + 1);
            if (!p) { printf("{\"ok\":false,\"error\":\"export %s nao existe\"}\n", bang + 1); return 1; }
            unsigned long long rva = (unsigned long long)((ULONG_PTR)p - (ULONG_PTR)hl);
            unsigned long long lo = 0, hi = 0;
            if (!module_range(pid, spec, &lo, &hi)) { printf("{\"ok\":false,\"error\":\"%s nao carregado no alvo (snapshot)\"}\n", spec); return 1; }
            va = lo + rva;
        }
        HANDLE h = open_target(pid, PROCESS_VM_READ | PROCESS_QUERY_INFORMATION);
        if (!h) { printf("{\"ok\":false,\"error\":\"OpenProcess err=%lu\"}\n", GetLastError()); return 1; }
        unsigned char buf[4096]; SIZE_T rd = 0;
        if (!ReadProcessMemory(h, (void*)(ULONG_PTR)va, buf, n, &rd) || rd != (SIZE_T)n) {
            printf("{\"ok\":false,\"error\":\"ReadProcessMemory err=%lu rd=%llu\"}\n", GetLastError(), (unsigned long long)rd);
            CloseHandle(h); return 1;
        }
        CloseHandle(h);
        char hex[4096 * 2 + 1]; hexdump(buf, n, hex);
        // classificacao quando for peek
        const char* kind = "";
        if (!strcmp(cmd, "peek")) {
            if (buf[0] == 0x48 && buf[1] == 0x89) kind = "prologo-original";
            else if (buf[0] == 0xE9) kind = "jmp-rel32 (MinHook)";
            else if (buf[0] == 0xFF && buf[1] == 0x25) {
                // FF25 00000000 <imm64> = nosso patch de 14 bytes; FF25 rel32 = thunk
                if (buf[2] == 0 && buf[3] == 0 && buf[4] == 0 && buf[5] == 0) kind = "patch14-nosso";
                else kind = "thunk-forwarder";
            } else kind = "desconhecido";
        }
        printf("{\"ok\":true,\"va\":\"0x%llX\",\"n\":%d,\"hex\":\"%s\",\"kind\":\"%s\"}\n", va, n, hex, kind);
        return 0;
    }

    if (!strcmp(cmd, "write")) {
        if (argc < 5) { printf("{\"ok\":false,\"error\":\"falta va/hex\"}\n"); return 2; }
        if (!mem_va_token_ok(argv[3])) return mem_va_invalido("write", argv[3]);
        unsigned long long va = _strtoui64(argv[3], NULL, 0);
        unsigned char nb[4096]; int n = unhex(argv[4], nb, sizeof(nb));
        int confirm = 0;
        for (int i = 5; i < argc; i++) if (!strcmp(argv[i], "--confirm")) confirm = 1;
        if (n <= 0) { printf("{\"ok\":false,\"error\":\"hex vazio\"}\n"); return 2; }
        if (n > 4096) { printf("{\"ok\":false,\"error\":\"n>4096\"}\n"); return 2; }

        HANDLE h = open_target(pid, PROCESS_ALL_ACCESS);
        if (!h) { printf("{\"ok\":false,\"error\":\"OpenProcess err=%lu\"}\n", GetLastError()); return 1; }

        MEMORY_BASIC_INFORMATION mbi; memset(&mbi, 0, sizeof(mbi));
        if (!VirtualQueryEx(h, (void*)(ULONG_PTR)va, &mbi, sizeof(mbi)) || mbi.State != MEM_COMMIT) {
            printf("{\"ok\":false,\"error\":\"regiao nao comitada\"}\n"); CloseHandle(h); return 1;
        }
        unsigned long long region_end = (unsigned long long)(ULONG_PTR)mbi.BaseAddress + mbi.RegionSize;
        if (va + n > region_end) { printf("{\"ok\":false,\"error\":\"cruzaria fronteira de regiao (fim=0x%llX)\"}\n", region_end); CloseHandle(h); return 1; }

        unsigned char old[4096]; SIZE_T rd = 0;
        if (!ReadProcessMemory(h, (void*)(ULONG_PTR)va, old, n, &rd) || rd != (SIZE_T)n) {
            printf("{\"ok\":false,\"error\":\"leitura previa falhou err=%lu\"}\n", GetLastError()); CloseHandle(h); return 1;
        }
        char oldhex[4096 * 2 + 1]; hexdump(old, n, oldhex);

        if (!confirm) {
            printf("{\"ok\":true,\"dry_run\":true,\"va\":\"0x%llX\",\"n\":%d,\"before\":\"%s\",\"after\":\"%s\",\"protect\":%lu}\n",
                   va, n, oldhex, argv[4], (unsigned long)mbi.Protect);
            CloseHandle(h); return 0;
        }

        // backup em disco antes de tocar em nada
        CreateDirectoryA("C:\\hv\\backups", NULL);
        char id[64]; _snprintf_s(id, sizeof(id), _TRUNCATE, "%lu-%llX-%lu", pid, va, GetTickCount());
        char bpath[256]; _snprintf_s(bpath, sizeof(bpath), _TRUNCATE, "C:\\hv\\backups\\%s.bin", id);
        HANDLE bf = CreateFileA(bpath, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        if (bf == INVALID_HANDLE_VALUE) { printf("{\"ok\":false,\"error\":\"backup falhou\"}\n"); CloseHandle(h); return 1; }
        DWORD bw = 0; WriteFile(bf, old, n, &bw, NULL); CloseHandle(bf);
        {   HANDLE lf = CreateFileA("C:\\hv\\backups\\ledger.jsonl", GENERIC_WRITE, FILE_SHARE_READ, NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
            if (lf != INVALID_HANDLE_VALUE) {
                SetFilePointer(lf, 0, NULL, FILE_END);
                char line[1024];
                int L = _snprintf_s(line, sizeof(line), _TRUNCATE,
                    "{\"id\":\"%s\",\"pid\":%lu,\"va\":\"0x%llX\",\"n\":%d,\"before\":\"%s\",\"after\":\"%s\",\"at\":%lu}\r\n",
                    id, pid, va, n, oldhex, argv[4], GetTickCount());
                WriteFile(lf, line, (DWORD)L, &bw, NULL); CloseHandle(lf);
            } }

        DWORD oldp = 0;
        if (!VirtualProtectEx(h, (void*)(ULONG_PTR)va, n, PAGE_EXECUTE_READWRITE, &oldp)) {
            printf("{\"ok\":false,\"error\":\"VirtualProtectEx err=%lu\"}\n", GetLastError()); CloseHandle(h); return 1;
        }
        SIZE_T wr = 0;
        BOOL ok = WriteProcessMemory(h, (void*)(ULONG_PTR)va, nb, n, &wr);
        DWORD werr = GetLastError();
        VirtualProtectEx(h, (void*)(ULONG_PTR)va, n, oldp, &oldp);
        if (!ok || wr != (SIZE_T)n) { printf("{\"ok\":false,\"error\":\"WriteProcessMemory err=%lu wr=%llu\"}\n", werr, (unsigned long long)wr); CloseHandle(h); return 1; }

        // verificacao obrigatoria
        unsigned char chk[4096]; SIZE_T r2 = 0;
        int verified = 0;
        if (ReadProcessMemory(h, (void*)(ULONG_PTR)va, chk, n, &r2) && r2 == (SIZE_T)n)
            verified = !memcmp(chk, nb, n);
        CloseHandle(h);
        slashify(bpath);
        printf("{\"ok\":%s,\"id\":\"%s\",\"va\":\"0x%llX\",\"n\":%d,\"before\":\"%s\",\"after\":\"%s\",\"verified\":%s,\"backup\":\"%s\"}\n",
               verified ? "true" : "false", id, va, n, oldhex, argv[4], verified ? "true" : "false", bpath);
        return verified ? 0 : 1;
    }

    if (!strcmp(cmd, "undo")) {
        if (argc < 3) { printf("{\"ok\":false,\"error\":\"falta id\"}\n"); return 2; }
        const char* id = argv[2];
        char bpath[256]; _snprintf_s(bpath, sizeof(bpath), _TRUNCATE, "C:\\hv\\backups\\%s.bin", id);
        HANDLE bf = CreateFileA(bpath, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
        if (bf == INVALID_HANDLE_VALUE) { slashify(bpath); printf("{\"ok\":false,\"error\":\"backup nao existe: %s\"}\n", bpath); return 1; }
        DWORD sz = GetFileSize(bf, NULL);
        unsigned char old[4096]; DWORD rd = 0;
        if (sz > sizeof(old)) { CloseHandle(bf); printf("{\"ok\":false,\"error\":\"backup grande\"}\n"); return 1; }
        ReadFile(bf, old, sz, &rd, NULL); CloseHandle(bf);
        // va vem do nome do id: pid-va-tick
        unsigned long long va = 0; unsigned long upid = 0;
        { char tmp[64]; _snprintf_s(tmp, sizeof(tmp), _TRUNCATE, "%s", id);
          char* d1 = strchr(tmp, '-'); if (d1) { *d1 = 0; upid = strtoul(tmp, NULL, 10); va = _strtoui64(d1 + 1, NULL, 16); } }
        if (!upid || !va) { printf("{\"ok\":false,\"error\":\"id invalido\"}\n"); return 1; }
        HANDLE h = open_target(upid, PROCESS_ALL_ACCESS);
        if (!h) { printf("{\"ok\":false,\"error\":\"OpenProcess err=%lu\"}\n", GetLastError()); return 1; }
        DWORD oldp = 0;
        VirtualProtectEx(h, (void*)(ULONG_PTR)va, sz, PAGE_EXECUTE_READWRITE, &oldp);
        SIZE_T wr = 0;
        BOOL ok = WriteProcessMemory(h, (void*)(ULONG_PTR)va, old, sz, &wr);
        VirtualProtectEx(h, (void*)(ULONG_PTR)va, sz, oldp, &oldp);
        unsigned char chk[4096]; SIZE_T r2 = 0; int verified = 0;
        if (ok && ReadProcessMemory(h, (void*)(ULONG_PTR)va, chk, sz, &r2) && r2 == sz) verified = !memcmp(chk, old, sz);
        CloseHandle(h);
        printf("{\"ok\":%s,\"restored\":%s,\"va\":\"0x%llX\",\"n\":%lu,\"verified\":%s}\n",
               (ok && verified) ? "true" : "false", ok ? "true" : "false", va, (unsigned long)sz, verified ? "true" : "false");
        return (ok && verified) ? 0 : 1;
    }

    printf("{\"ok\":false,\"error\":\"subcomando desconhecido: %s\"}\n", cmd);
    return 2;
}