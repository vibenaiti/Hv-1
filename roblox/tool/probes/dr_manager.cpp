// dr_manager.cpp — criacao da secao, armamento/desarmamento de DR0..DR3 e enumeracao de threads.
//
// Dr7 montado aqui (o que cada bit significa):
//   bit 0 / 2 / 4 / 6  = L0..L3  (Local Enable)  -> 1 = DR ativo NESTA thread
//   bit 1 / 3 / 5 / 7  = G0..G3  (Global Enable) -> fica 0 (nao queremos heranca/global)
//   bits 16-17, 18-19, 20-21, 22-23 = R/W e LEN de cada DR:
//       R/W=00 (execucao) e LEN=00 (byte) -> 0x55 cobre os 4 DRs em exec perfuravel
//   bits 8 (LE) e 9 (GE) sao obsoletos em x64 e ficam 0.
//
// Threads: hardware breakpoint e' POR THREAD. Este modulo arma em cada thread listada; quem dispara
// e' a thread que executar o alvo.
#include "dr_manager.h"
#include <tlhelp32.h>
#include <string.h>

DrShmOut* DrdCreateShm(const char* name, HANDLE* out_map) {
    HANDLE h = CreateFileMappingA(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0, 0x1000, name);
    if (!h) return NULL;
    DrShmOut* v = (DrShmOut*)MapViewOfFile(h, FILE_MAP_ALL_ACCESS, 0, 0, 0x1000);
    if (!v) { CloseHandle(h); return NULL; }
    memset(v, 0, 0x1000);
    v->magic = DRD_MAGIC;
    *out_map = h;
    return v;
}

void DrdDestroyShm(DrShmOut* view, HANDLE map) {
    if (view) UnmapViewOfFile(view);
    if (map) CloseHandle(map);
}

static int DrdApply(DWORD tid, int arm, const unsigned long long* targets, int n) {
    HANDLE h = OpenThread(THREAD_GET_CONTEXT | THREAD_SET_CONTEXT | THREAD_SUSPEND_RESUME, FALSE, tid);
    if (!h) return 0;
    // suspender para nao trocar contexto no meio da execucao da thread
    DWORD susp = SuspendThread(h);
    int ok = 0;
    CONTEXT c;
    memset(&c, 0, sizeof(c));
    c.ContextFlags = CONTEXT_DEBUG_REGISTERS | CONTEXT_CONTROL | CONTEXT_INTEGER;
    if (GetThreadContext(h, &c)) {
        if (arm) {
            for (int i = 0; i < 4; i++) {
                unsigned long long va = (i < n) ? targets[i] : 0;
                switch (i) {
                    case 0: c.Dr0 = va; break;
                    case 1: c.Dr1 = va; break;
                    case 2: c.Dr2 = va; break;
                    case 3: c.Dr3 = va; break;
                }
            }
            c.Dr6 = 0;
            // LE por DR presente; R/W=00 e LEN=00 ja' sao zero no contexto lido
            unsigned long long dr7 = 0;
            for (int i = 0; i < n && i < 4; i++) dr7 |= (1ULL << (i * 2));
            c.Dr7 = dr7;
        } else {
            c.Dr0 = c.Dr1 = c.Dr2 = c.Dr3 = 0;
            c.Dr6 = 0;
            c.Dr7 = 0;
        }
        ok = SetThreadContext(h, &c) ? 1 : 0;
    }
    if (susp != (DWORD)-1) ResumeThread(h);
    CloseHandle(h);
    return ok;
}

int DrdArmThread(DWORD tid, const unsigned long long* targets, int n) {
    return DrdApply(tid, 1, targets, n);
}

int DrdDisarmThread(DWORD tid) {
    return DrdApply(tid, 0, NULL, 0);
}

int DrdListThreads(DWORD pid, DWORD* tids, int max) {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snap == INVALID_HANDLE_VALUE) return 0;
    THREADENTRY32 te; memset(&te, 0, sizeof(te)); te.dwSize = sizeof(te);
    int n = 0;
    if (Thread32First(snap, &te)) do {
        if (te.th32OwnerProcessID == pid && n < max) tids[n++] = te.th32ThreadID;
    } while (Thread32Next(snap, &te));
    CloseHandle(snap);
    return n;
}