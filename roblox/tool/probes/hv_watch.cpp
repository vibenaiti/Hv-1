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
#include <dbghelp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#pragma comment(lib, "dbghelp.lib")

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

// Dump POR FORA. Medido 2026-11-14: MiniDumpWriteDump chamado do filtro de excecao DENTRO do
// processo que morre devolve 0 (0x800703E6, ERROR_NOACCESS) e o .dmp fica com 0 byte. Como
// depurador externo a mesma API funciona: os threads do alvo estao congelados no debug event.
static int g_dump_mode = -1;
static long long write_dump_outside(HANDLE hp, DWORD pid, DWORD code, DWORD tid,
                                    EXCEPTION_RECORD* er) {
    CreateDirectoryA("C:\\hv\\crash", NULL);
    char path[200];
    _snprintf_s(path, sizeof(path), _TRUNCATE, "C:\\hv\\crash\\dm-%lu-%08lX.dmp", pid, code);
    HANDLE f = CreateFileA(path, GENERIC_READ | GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) return -1;

    CONTEXT ctx; memset(&ctx, 0, sizeof(ctx));
    EXCEPTION_POINTERS ep; EXCEPTION_POINTERS* pep = NULL;
    HANDLE ht = OpenThread(THREAD_ALL_ACCESS, FALSE, tid);
    if (ht) {
        ctx.ContextFlags = CONTEXT_FULL;
        if (GetThreadContext(ht, &ctx)) {
            ep.ExceptionRecord = er;
            ep.ContextRecord = &ctx;
            pep = &ep;
        }
        CloseHandle(ht);
    }
    MINIDUMP_EXCEPTION_INFORMATION mei;
    mei.ThreadId = tid;
    mei.ExceptionPointers = pep;
    mei.ClientPointers = FALSE;

    // Tres estrategias, da mais informativa para a mais tolerante. Medido 2026-11-14: passar o
    // exception stream falha de forma intermitente com 0x800706F8 (ERROR_INVALID_USER_BUFFER),
    // mesmo com o alvo parado no AV; sem o exception stream o dump sai sempre.
    struct { int mode; MINIDUMP_TYPE flags; MINIDUMP_EXCEPTION_INFORMATION* mei; const char* name; } tries[3] = {
        { 0, MiniDumpNormal,            pep ? &mei : NULL, "normal+excecao" },
        { 1, MiniDumpNormal,            NULL,              "normal" },
        { 2, MiniDumpWithDataSegs,      NULL,              "segs" },
    };
    DWORD last_err = 0;
    long long szv = -1;
    for (int i = 0; i < 3; i++) {
        SetLastError(0);
        SetFilePointer(f, 0, NULL, FILE_BEGIN);
        SetEndOfFile(f);
        BOOL ok = MiniDumpWriteDump(hp, pid, f, tries[i].flags, tries[i].mei, NULL, NULL);
        LARGE_INTEGER sz; sz.QuadPart = 0;
        GetFileSizeEx(f, &sz);
        if (ok && sz.QuadPart > 0) { szv = sz.QuadPart; g_dump_mode = tries[i].mode; last_err = 0; break; }
        last_err = GetLastError();
    }
    CloseHandle(f);
    if (szv <= 0) { DeleteFileA(path); SetLastError(last_err); return -1; }
    SetLastError(0);
    return szv;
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
    int stall_sec = 20, max_sec = 0, dump = 0;
    for (int i = 2; i < argc; i++) {
        if (!strcmp(argv[i], "--stall-sec") && i + 1 < argc) stall_sec = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--max-sec") && i + 1 < argc) max_sec = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--dump")) dump = 1;
    }

    HANDLE h = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!h) { printf("{\"ok\":false,\"error\":\"OpenProcess err=%lu\"}\n", GetLastError()); return 1; }

    char body[600];
    _snprintf_s(body, sizeof(body), _TRUNCATE,
        "\"event\":\"watch_start\",\"pid\":%lu,\"stall_sec\":%d,\"proof_age_s\":%.1f", pid, stall_sec, proof_age_s());
    append_event(body);
    printf("{\"ok\":true,\"watching\":%lu,\"events\":\"C:/hv/crash/events.jsonl\",\"stall_sec\":%d}\n", pid, stall_sec);

    if (dump) {
        if (!DebugActiveProcess(pid)) {
            printf("{\"ok\":false,\"error\":\"DebugActiveProcess err=%lu\"}\n", GetLastError());
            CloseHandle(h);
            return 1;
        }
        DEBUG_EVENT de;
        DWORD dstart = GetTickCount();
        int dump_reported = 0;
        for (;;) {
            if (!WaitForDebugEvent(&de, 300)) {
                if (max_sec > 0 && (GetTickCount() - dstart) > (DWORD)max_sec * 1000) break;
                continue;
            }
            if (de.dwDebugEventCode == EXCEPTION_DEBUG_EVENT) {
                DWORD code = de.u.Exception.ExceptionRecord.ExceptionCode;
                // So na SEGUNDA chance (excecao nao tratada). Medido 2026-11-14: dumpar na 1a chance
                // dava MiniDumpWriteDump=0 com ERROR_INVALID_USER_BUFFER (0x800706F8) em 3 de 5 runs,
                // porque o processo ainda esta em estado parcial dentro do proprio dispatcher.
                if (code != EXCEPTION_BREAKPOINT && code != EXCEPTION_SINGLE_STEP &&
                    code != 0x40010006 /* DBG_PRINTEXCEPTION_C */ && !dump_reported &&
                    de.u.Exception.dwFirstChance == 0) {
                    // Alvo depurado: MiniDumpWriteDump pede PROCESS_ALL_ACCESS para andar stacks/threads.
                    // Medido 2026-11-14: com QUERY_INFORMATION|VM_READ falhava de forma intermitente.
                    HANDLE hp = OpenProcess(PROCESS_ALL_ACCESS, FALSE, pid);
                    if (!hp) hp = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, pid);
                    long long bytes = hp ? write_dump_outside(hp, pid, code, de.dwThreadId,
                                                              &de.u.Exception.ExceptionRecord) : -1;
                    if (hp) CloseHandle(hp);
                    _snprintf_s(body, sizeof(body), _TRUNCATE,
                        "\"event\":\"dump\",\"pid\":%lu,\"code\":%lu,\"hex\":\"0x%08lX\",\"bytes\":%lld,\"thread\":%lu,\"err\":%lu,\"mode\":%d",
                        pid, (unsigned long)code, (unsigned long)code, bytes,
                        (unsigned long)de.dwThreadId, (unsigned long)(bytes < 0 ? GetLastError() : 0), g_dump_mode);
                    append_event(body);
                    printf("DUMP pid=%lu code=0x%08lX bytes=%lld\n", pid, (unsigned long)code, bytes);
                    dump_reported = 1;
                }
                ContinueDebugEvent(de.dwProcessId, de.dwThreadId, DBG_EXCEPTION_NOT_HANDLED);
                continue;
            }
            if (de.dwDebugEventCode == EXIT_PROCESS_DEBUG_EVENT) {
                _snprintf_s(body, sizeof(body), _TRUNCATE,
                    "\"event\":\"exit\",\"pid\":%lu,\"code\":%lu,\"hex\":\"0x%08lX\",\"alive_ms\":%lu",
                    pid, (unsigned long)de.u.ExitProcess.dwExitCode,
                    (unsigned long)de.u.ExitProcess.dwExitCode, (unsigned long)(GetTickCount() - dstart));
                append_event(body);
                printf("EXIT pid=%lu code=0x%08lX (%lu ms)\n", pid,
                       (unsigned long)de.u.ExitProcess.dwExitCode,
                       (unsigned long)(GetTickCount() - dstart));
                ContinueDebugEvent(de.dwProcessId, de.dwThreadId, DBG_CONTINUE);
                CloseHandle(h);
                return 0;
            }
            ContinueDebugEvent(de.dwProcessId, de.dwThreadId, DBG_CONTINUE);
        }
        DebugActiveProcessStop(pid);
    }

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