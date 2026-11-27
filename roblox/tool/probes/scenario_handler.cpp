// scenario_handler.cpp — ver scenario_handler.h.
#include "scenario_handler.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// "2026-11-16T11:20:37.992Z" -> segundos desde 1970 UTC (civil_from_days de Howard Hinnant)
static long long sh_iso_to_epoch(const char* s) {
    int Y = 0, M = 0, D = 0, h = 0, m = 0; double sec = 0;
    if (sscanf(s, "%d-%d-%dT%d:%d:%lfZ", &Y, &M, &D, &h, &m, &sec) < 5) return 0;
    long long y = Y - (M <= 2);
    long long era = (y >= 0 ? y : y - 399) / 400;
    unsigned long long yoe = (unsigned long long)(y - era * 400);
    unsigned long long doy = (153 * (M + (M > 2 ? -3 : 9)) + 2) / 5 + D - 1;
    unsigned long long doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    long long days = era * 146097LL + (long long)doe - 719468LL;
    return days * 86400LL + h * 3600LL + m * 60LL + (long long)sec;
}

int sh_net_probe(const char* log_dir, unsigned long long window_ms, int threshold, ShNet* out) {
    memset(out, 0, sizeof(*out));
    if (!window_ms) window_ms = 60000;
    if (threshold <= 0) threshold = 5;
    out->window_ms = window_ms;
    unsigned long long t0 = GetTickCount64();
    char dir[512];
    if (log_dir && log_dir[0]) snprintf(dir, sizeof(dir), "%s", log_dir);
    else {
        const char* la = getenv("LOCALAPPDATA");
        if (!la) { snprintf(out->reason, sizeof(out->reason), "LOCALAPPDATA ausente"); return 0; }
        snprintf(dir, sizeof(dir), "%s\\Roblox\\logs", la);
    }
    char pat[600];
    snprintf(pat, sizeof(pat), "%s\\*_Player_*.log", dir);
    WIN32_FIND_DATAA fd; memset(&fd, 0, sizeof(fd));
    HANDLE h = FindFirstFileA(pat, &fd);
    if (h == INVALID_HANDLE_VALUE) {
        snprintf(out->reason, sizeof(out->reason), "nenhum log de cliente em %s", dir);
        out->ms = GetTickCount64() - t0;
        return 0;
    }
    FILETIME best = {0, 0};
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        if (strstr(fd.cFileName, "CrashHandler")) continue;      // log do crash handler nao e' o do cliente
        if (CompareFileTime(&fd.ftLastWriteTime, &best) > 0) {
            best = fd.ftLastWriteTime;
            snprintf(out->log_path, sizeof(out->log_path), "%s\\%s", dir, fd.cFileName);
        }
    } while (FindNextFileA(h, &fd));
    FindClose(h);
    // idade do log
    SYSTEMTIME st; GetLocalTime(&st);
    FILETIME now; SystemTimeToFileTime(&st, &now);
    ULARGE_INTEGER a, b; a.LowPart = now.dwLowDateTime; a.HighPart = now.dwHighDateTime;
    b.LowPart = best.dwLowDateTime; b.HighPart = best.dwHighDateTime;
    out->newest_age_ms = (a.QuadPart > b.QuadPart) ? (a.QuadPart - b.QuadPart) / 10000ULL : 0;

    FILE* f = fopen(out->log_path, "rb");
    if (!f) { snprintf(out->reason, sizeof(out->reason), "log ilegivel"); out->ms = GetTickCount64() - t0; return 0; }
    fseek(f, 0, SEEK_END); long sz = ftell(f);
    long from = sz > 0x200000 ? sz - 0x200000 : 0;      // últimos 2 MB bastam para a janela
    fseek(f, from, SEEK_SET);
    char* buf = (char*)malloc((size_t)(sz - from) + 1);
    size_t got = fread(buf, 1, (size_t)(sz - from), f);
    buf[got] = 0; fclose(f);

    // referência: timestamp da ÚLTIMA linha com timestamp (relógio do cliente)
    long long last = 0;
    for (char* p = buf; *p; p++) {
        if (!(p[0] >= '0' && p[0] <= '9')) continue;
        if (!strchr(p, 'Z')) break;
        long long t = sh_iso_to_epoch(p);
        if (t > last) last = t;
        char* nl = strchr(p, '\n');
        if (!nl) break;
        p = nl;
    }
    long long cutoff = last ? last - (long long)(window_ms / 1000) : 0;
    for (char* line = buf; *line; ) {
        char* nl = strchr(line, '\n');
        size_t len = nl ? (size_t)(nl - line) : strlen(line);
        char tmp[4096];
        size_t cpy = len < sizeof(tmp) - 1 ? len : sizeof(tmp) - 1;
        memcpy(tmp, line, cpy); tmp[cpy] = 0;
        out->lines_scanned++;
        if (strstr(tmp, "HttpTraceError") || strstr(tmp, "WebSocketTraceError")) {
            long long t = 0;
            if (tmp[0] >= '0' && tmp[0] <= '9') t = sh_iso_to_epoch(tmp);
            if (!cutoff || (t && t >= cutoff)) out->errors_recent++;
        }
        if (!nl) break;
        line = nl + 1;
    }
    free(buf);
    out->unstable = (out->errors_recent >= threshold) ? 1 : 0;
    snprintf(out->reason, sizeof(out->reason),
             "log=%s janela=%llu ms erros_recentes=%d limiar=%d -> %s (linhas=%d, idade do log=%llu ms)",
             out->log_path, out->window_ms, out->errors_recent, threshold,
             out->unstable ? "INSTAVEL" : "estavel", out->lines_scanned, out->newest_age_ms);
    out->ms = GetTickCount64() - t0;
    printf("MEASURE sh: rede %s\n", out->reason);
    return out->unstable ? 0 : 1;
}

int sh_wait_net_stable(const char* log_dir, unsigned long long window_ms, int threshold,
                       unsigned long long max_wait_ms, unsigned long long poll_ms, ShNet* out) {
    if (!max_wait_ms) max_wait_ms = 30000;
    if (!poll_ms) poll_ms = 3000;
    unsigned long long t0 = GetTickCount64();
    for (;;) {
        ShNet n; memset(&n, 0, sizeof(n));
        int ok = sh_net_probe(log_dir, window_ms, threshold, &n);
        if (out) *out = n;
        if (ok) return 1;
        unsigned long long el = GetTickCount64() - t0;
        printf("MEASURE sh: rede instavel (%d erros na janela), esperando (%.0f/%.0f ms)\n",
               n.errors_recent, (double)el, (double)max_wait_ms);
        if (el >= max_wait_ms) return 0;
        unsigned long long left = max_wait_ms - el;
        Sleep((DWORD)((left < poll_ms) ? left : poll_ms));
    }
}

int sh_detect(int build_known, int dm_present, const ShNet* net, ShReport* out) {
    memset(out, 0, sizeof(*out));
    unsigned long long t0 = GetTickCount64();
    if (net) out->net = *net;
    if (dm_present) {
        snprintf(out->scenario, sizeof(out->scenario), "DM_PRESENT");
        snprintf(out->status, sizeof(out->status), "SUCCESS");
        snprintf(out->reason, sizeof(out->reason), "DataModel detectado: cadeia completa (calibracao/reconstrucao/execucao)");
    } else if (!build_known) {
        snprintf(out->scenario, sizeof(out->scenario), "UNKNOWN_BUILD");
        snprintf(out->status, sizeof(out->status), "FAILED");
        snprintf(out->reason, sizeof(out->reason),
                 "sem RVA calibrada e sem entrada de tabela para a build -> a calibracao estrutural tinha de fechar");
    } else if (net && net->unstable) {
        snprintf(out->scenario, sizeof(out->scenario), "UNSTABLE_NETWORK");
        snprintf(out->status, sizeof(out->status), "WAIT");
        snprintf(out->reason, sizeof(out->reason),
                 "sem DM e %d erros de transporte na janela de %llu ms: espera a estabilizacao antes de prosseguir",
                 net->errors_recent, net->window_ms);
    } else {
        snprintf(out->scenario, sizeof(out->scenario), "DM_ABSENT");
        snprintf(out->status, sizeof(out->status), "WAIT");
        snprintf(out->reason, sizeof(out->reason),
                 "build conhecida, sem DM e rede sem erros recentes: espera o BootstrapWaiter");
    }
    out->ms = GetTickCount64() - t0;
    printf("MEASURE sh: cenario=%s status=%s (%s)\n", out->scenario, out->status, out->reason);
    return dm_present ? 1 : 0;
}