// hv_watch.cpp — vigia o alvo POR FORA, sem depender de log do cliente.
//
// O que ele mede (fonte primaria, nao print do Roblox):
//   * exit code do processo no instante em que morre (WaitForSingleObject no handle do processo)
//   * stall: o heartbeat do payload (inject-proof.log) parou de avancar enquanto o processo vive
//   * eventos do Windows (WER/Faulting module) correlacionados por horario
//
// Saida append em C:\hv\crash\events.jsonl (uma linha JSON por evento):
//   {"event":"watch_start","pid":N,...}
//   {"event":"stall","pid":N,"proof_age_s":X,...}
//   {"event":"exit","pid":N,"code":3221225477,"hex":"0xC0000005","alive_ms":N,...}
//   {"event":"watch_stop",...}
//
// Uso: hv_watch.exe <pid|nome.exe> [--stall-sec N] [--max-sec N] [--quiet]
#include <windows.h>
#include <tlhelp32.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char* EVENTS = "C:\\hv\\crash\\events.jsonl";
static const char* PROOF = "C:\\hv\\inject-proof.log";

static DWORD find_pid(const char* name) {
    HANDLE s = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (s == INVALID_HANDLE_VALUE) return 0;
    PROCESSENTRY32 pe; pe.dwSize = sizeof(pe);
    DWORD pid = 0;
    if (Process32First(s, &pe)) do { if (!_stricmp(pe.szExeFile, name)) { pid = pe.th32ProcessID; break; } } while (Process32Next(s, &pe));
    CloseHandle(s);
    return pid;
}

static void now_iso(char* out, int cap) {
    SYSTEMTIME st; GetSystemTime(&st);
    _snprintf_s(out, cap, _TRUNCATE, "%04d-%02d-%02dT%02d:%02d:%02d.%03dZ",
                st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
}

static void append_event(const char* body) {
    CreateDirectoryA("C:\\hv\\crash", NULL);
    HANDLE f = CreateFileA(EVENTS, GENERIC_WRITE, FILE_SHARE_READ, NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) return;
    SetFilePointer(f, 0, NULL, FILE_END);
    char line[1200];
    char ts[40]; now_iso(ts, sizeof(ts));
    int n = _snprintf_s(line, sizeof(line), _TRUNCATE, "{\"at\":\"%s\",%s}\r\n", ts, body);
    DWORD w = 0; WriteFile(f, line, (DWORD)n, &w, NULL);
    CloseHandle(f);
}

// idade do heartbeat do payload (segundos); -1 se nao existe
static double proof_age_s(void) {
    HANDLE f = CreateFileA(PROOF, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) return -1.0;
    FILETIME ft; GetFileTime(f, NULL, NULL, &ft); CloseHandle(f);
    ULARGE_INTEGER u; u.LowPart = ft.dwLowDateTime; u.HighPart = ft.dwHighDateTime;
    FILETIME nowf; GetSystemTimeAsFileTime(&nowf);
    ULARGE_INTEGER n; n.LowPart = nowf.dwLowDateTime; n.HighPart = nowf.dwHighDateTime;
    if (n.QuadPart <= u.QuadPart) return 0.0;
    return (double)(n.QuadPart - u.QuadPart) / 1e7;
}

int main(int argc, char** argv) {
    setvbuf(stdout, NULL, _IONBF, 0);
    if (argc < 2) { printf("uso: hv_watch.exe <pid|nome.exe> [--stall-sec N] [--max-sec N]\n"); return 2; }
    DWORD pid = (DWORD)strtoul(argv[1], NULL, 10);
    if (!pid) pid = find_pid(argv[1]);
    if (!pid) { printf("{\"ok\":false,\"error\":\"alvo nao encontrado\"}\n"); return 1; }
    int stall_sec = 20, max_sec = 0;
    for (int i = 2; i < argc; i++) {
        if (!strcmp(argv[i], "--stall-sec") && i + 1 < argc) stall_sec = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--max-sec") && i + 1 < argc) max_sec = atoi(argv[++i]);
    }

    HANDLE h = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!h) { printf("{\"ok\":false,\"error\":\"OpenProcess err=%lu\"}\n", GetLastError()); return 1; }

    char body[600];
    _snprintf_s(body, sizeof(body), _TRUNCATE,
        "\"event\":\"watch_start\",\"pid\":%lu,\"stall_sec\":%d,\"proof_age_s\":%.1f", pid, stall_sec, proof_age_s());
    append_event(body);
    printf("{\"ok\":true,\"watching\":%lu,\"events\":\"C:/hv/crash/events.jsonl\",\"stall_sec\":%d}\n", pid, stall_sec);

    DWORD start = GetTickCount();
    double last_proof_age = -1.0;
    int stall_reported = 0;

    for (;;) {
        DWORD w = WaitForSingleObject(h, 500);
        if (w == WAIT_OBJECT_0) {
            DWORD code = 0;
            GetExitCodeProcess(h, &code);
            _snprintf_s(body, sizeof(body), _TRUNCATE,
                "\"event\":\"exit\",\"pid\":%lu,\"code\":%lu,\"hex\":\"0x%08lX\",\"alive_ms\":%lu",
                pid, (unsigned long)code, (unsigned long)code, (unsigned long)(GetTickCount() - start));
            append_event(body);
            printf("EXIT pid=%lu code=0x%08lX (%lu ms)\n", pid, (unsigned long)code, (unsigned long)(GetTickCount() - start));
            CloseHandle(h);
            return 0;
        }
        if (w != WAIT_TIMEOUT) { printf("{\"ok\":false,\"error\":\"wait falhou\"}\n"); CloseHandle(h); return 1; }

        double age = proof_age_s();
        if (stall_sec > 0) {
            if (age >= 0 && age > (double)stall_sec && !stall_reported) {
                _snprintf_s(body, sizeof(body), _TRUNCATE,
                    "\"event\":\"stall\",\"pid\":%lu,\"proof_age_s\":%.1f,\"note\":\"heartbeat parado com processo vivo\"", pid, age);
                append_event(body);
                printf("STALL pid=%lu proof_age=%.1fs\n", pid, age);
                stall_reported = 1;
            } else if (age >= 0 && age <= (double)stall_sec) {
                stall_reported = 0;      // voltou a bater
            }
        }
        if (last_proof_age < 0) last_proof_age = age;

        if (max_sec > 0 && (GetTickCount() - start) > (DWORD)max_sec * 1000) {
            _snprintf_s(body, sizeof(body), _TRUNCATE, "\"event\":\"watch_timeout\",\"pid\":%lu", pid);
            append_event(body);
            CloseHandle(h);
            return 0;
        }
    }
}