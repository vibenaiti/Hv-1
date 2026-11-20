// rbx_anchored.h — v1.38 D1: resolvedor de DataModel ANCORADO e NAO-CIRCULAR, para uso IN-PROCESS.
//
// Motivo (medido): a cadeia fixa `*(base+0x8f8e968) -> +0x1f8` morreu neste build — o valor lido e'
// 0xB15E... (implausivel) e a forma modulo->fake nao existe mais (236 candidatos a fake, 0 apontados pelo
// modulo). Nao existe offset novo para colocar no header.
//
// Estrategia (a mesma validada em Python, `aob_live.py`):
//   1. placeId/universeId vem do LOG do proprio cliente (fonte INDEPENDENTE da memoria);
//   2. varre as regioes MEM_COMMIT/MEM_PRIVATE/RW do PROPRIO processo atras do qword do placeId;
//   3. valida (a) [dm+off_game]==universeId e (b) o nome do objeto em [dm+off_ws] le "Workspace".
// Nada do esperado sai do proprio acerto -> nao e' circular.
//
// Incluir depois de <windows.h>, <stdio.h>, <string.h>, <stdlib.h>.
#pragma once
// v1.40: o header passou a ser AUTO-SUFICIENTE. Medido: `build-native.bat` quebrava com C3861/C2065
// (getenv, MAX_PATH, HANDLE, FindFirstFileA, _snprintf_s...) porque `hv1_native.cpp` inclui este header
// ANTES de <windows.h>. Um header de include publico que depende da ORDEM de inclusao do chamador
// quebra o gate inteiro em silencio (a suite native rodava verde porque o canonico ia com --no-build,
// que pula justamente o passo de build). Inclua o que o header USA.
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// Le placeid/universeid do log mais recente do cliente. Retorna 1 em sucesso.
static int rbx_anchored_log_ids(unsigned long long* place, unsigned long long* game) {
    const char* la = getenv("LOCALAPPDATA");
    if (!la) return 0;
    char dir[MAX_PATH], pat[MAX_PATH];
    _snprintf_s(dir, sizeof(dir), _TRUNCATE, "%s\\Roblox\\logs", la);
    _snprintf_s(pat, sizeof(pat), _TRUNCATE, "%s\\*_Player_*_last.log", dir);
    WIN32_FIND_DATAA fd;
    HANDLE hf = FindFirstFileA(pat, &fd);
    if (hf == INVALID_HANDLE_VALUE) return 0;
    char best[MAX_PATH] = {0};
    FILETIME newest = {0, 0};
    do {
        if (CompareFileTime(&fd.ftLastWriteTime, &newest) > 0) {
            newest = fd.ftLastWriteTime;
            strncpy_s(best, sizeof(best), fd.cFileName, _TRUNCATE);
        }
    } while (FindNextFileA(hf, &fd));
    FindClose(hf);
    if (!best[0]) return 0;
    char full[MAX_PATH];
    _snprintf_s(full, sizeof(full), _TRUNCATE, "%s\\%s", dir, best);
    // o cliente mantem o log aberto: fopen falha (medido), CreateFile com FILE_SHARE_* funciona
    HANDLE h = CreateFileA(full, GENERIC_READ,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return 0;
    static char buf[1 << 22];
    DWORD n = 0;
    BOOL ro = ReadFile(h, buf, (DWORD)sizeof(buf) - 1, &n, NULL);
    CloseHandle(h);
    if (!ro || !n) return 0;
    buf[n] = 0;
    char* last = 0;
    for (char* p = buf; (p = strstr(p, "GameJoinLoadTime")) != 0; p++) last = p;
    if (!last) return 0;
    char* pp = strstr(last, "placeid:");
    char* pg = strstr(last, "universeid:");
    if (!pp || !pg) return 0;
    *place = _strtoui64(pp + 8, 0, 10);
    *game = _strtoui64(pg + 11, 0, 10);
    return (*place != 0 && *game != 0) ? 1 : 0;
}

// Le o nome da instancia: [inst+off] -> bloco com tamanho u32 + bytes, senao NUL-terminado.
static int rbx_anchored_name_is(unsigned long long inst, unsigned long long off_name, const char* want) {
    const unsigned char* p = (const unsigned char*)(uintptr_t)(inst + off_name);
    unsigned long long ptr = 0;
    __try {
        ptr = *(volatile unsigned long long*)p;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        ptr = 0;
    }
    const unsigned char* s = (ptr > 0x10000 && ptr < 0x00007FFFFFFFFFFFULL)
                                 ? (const unsigned char*)(uintptr_t)ptr : p;
    unsigned int len = 0;
    char nm[64] = {0};
    __try {
        len = *(volatile unsigned int*)s;
        if (len >= 1 && len <= 63) {
            for (unsigned int i = 0; i < len; i++) nm[i] = (char)s[4 + i];
        } else {
            for (int i = 0; i < 63; i++) {
                char c = (char)s[i];
                if (!c) break;
                nm[i] = c;
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
    return _stricmp(nm, want) == 0 ? 1 : 0;
}

// Varredura IN-PROCESS: regioes MEM_COMMIT/MEM_PRIVATE/RW do proprio processo atras do placeId.
static unsigned long long rbx_anchored_scan_self(unsigned long long place, unsigned long long game,
                                                 unsigned long long off_place, unsigned long long off_game,
                                                 unsigned long long off_ws, unsigned long long off_name) {
    MEMORY_BASIC_INFORMATION mbi;
    unsigned long long addr = 0;
    while (VirtualQuery((LPCVOID)(uintptr_t)addr, &mbi, sizeof(mbi))) {
        if (mbi.State == MEM_COMMIT && mbi.Type == MEM_PRIVATE && mbi.RegionSize >= 0x1000 &&
            (mbi.Protect & (PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READWRITE))) {
            const unsigned long long* p = (const unsigned long long*)(uintptr_t)addr;
            size_t n = mbi.RegionSize / 8;
            for (size_t i = 0; i + 1 < n; i++) {
                if (p[i] != place) continue;
                unsigned long long dm = addr + (unsigned long long)i * 8 - off_place;
                __try {
                    if (*(volatile unsigned long long*)(uintptr_t)(dm + off_place) != place) continue;
                    if (*(volatile unsigned long long*)(uintptr_t)(dm + off_game) != game) continue;
                    unsigned long long ws = *(volatile unsigned long long*)(uintptr_t)(dm + off_ws);
                    if (ws > 0x10000 && ws < 0x00007FFFFFFFFFFFULL &&
                        rbx_anchored_name_is(ws, off_name, "Workspace")) {
                        return dm;
                    }
                } __except (EXCEPTION_EXECUTE_HANDLER) {
                    continue;
                }
            }
        }
        addr = (unsigned long long)(uintptr_t)mbi.BaseAddress + mbi.RegionSize;
        if (addr > 0x00007FFFFFFFFFFFULL) break;
    }
    return 0;
}
