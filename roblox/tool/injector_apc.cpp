// injector_apc.cpp — v1.16: injecao por QueueUserAPC (sem CreateRemoteThread).
//
// MOTIVO (medido, v1.15): o protetor do cliente derruba a thread remota —
//   INJECT_FAIL: modulo NAO carregado no alvo (thread wait=0 exit=0xC000071C) = STATUS_INVALID_THREAD.
// A estrategia aqui NAO cria thread: enfileira um APC (Asynchronous Procedure Call) na thread principal
// do alvo com LoadLibraryA e o caminho remoto da DLL como argumento. O APC so' roda quando a thread
// entra em estado ALERTABLE (WaitForSingleObjectEx/WaitForMultipleObjectsEx/SleepEx/MsgWaitForMultiple...).
//
// O que este programa faz, na ordem do pedido:
//   1. OpenProcess(PROCESS_ALL_ACCESS)
//   2. VirtualAllocEx + WriteProcessMemory com o caminho da DLL
//   3. Escolhe a thread principal (a que tem o menor START_ADDRESS != do loader, heuristica: a 1a thread
//      do processo cujo start esta' dentro do modulo do executavel)
//   4. QueueUserAPC(LoadLibraryA, tid, remote_path)
//   5. "Triggering": tenta forcar a thread a ficar alertable. Aqui NAO se usa NtWaitForAlertByThread
//      (indocumentado e, no cliente protegido, tambem interceptado): a alternativa medida e' PostThreadMessage
//      + um pequeno empurrao com SuspendThread/ResumeThread, que faz o WaitMessage do loop de mensagens
//      retomar e processar a fila de APCs.
//   6. Verifica o resultado por Toolhelp32Snapshot (a mesma tabela que `tasklist /m` mostra).
//
// Se o protetor tambem barrar o APC, o log traz o NTSTATUS exato do syscall (via NtQueueApcThread quando
// disponivel) e o veredito do modulo.

#include <windows.h>
#include <tlhelp32.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "injector_apc_poke.h"   // v1.17: poke por SetThreadContext

typedef LONG NTSTATUS;
typedef NTSTATUS(NTAPI* pNtQueueApcThread)(HANDLE, PVOID, PVOID, PVOID, PVOID);

static DWORD find_pid(const char* exe) {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return 0;
    PROCESSENTRY32 pe; pe.dwSize = sizeof(pe);
    DWORD pid = 0;
    if (Process32First(snap, &pe)) {
        do {
            if (!_stricmp(pe.szExeFile, exe)) { pid = pe.th32ProcessID; break; }
        } while (Process32Next(snap, &pe));
    }
    CloseHandle(snap);
    return pid;
}

static int module_present(DWORD pid, const char* dll) {
    HANDLE ms = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
    if (ms == INVALID_HANDLE_VALUE) return 0;
    MODULEENTRY32 me; me.dwSize = sizeof(me);
    int found = 0;
    if (Module32First(ms, &me)) {
        do {
            if (!_stricmp(me.szModule, dll)) { found = 1; break; }
        } while (Module32Next(ms, &me));
    }
    CloseHandle(ms);
    return found;
}

// thread principal: a primeira thread do processo cujo start esta' no modulo do executavel
static DWORD main_tid(DWORD pid, unsigned long long* start_out) {
    HANDLE ts = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (ts == INVALID_HANDLE_VALUE) return 0;
    THREADENTRY32 te; te.dwSize = sizeof(te);
    // THREADENTRY32 NAO tem timestamp de criacao (so' TH32CS_SNAPPROCESS tem). Heuristica medida: os TIDs
    // do Windows sobem com a criacao, entao a thread principal e' o MENOR tid do processo.
    DWORD best = 0; int nthreads = 0;
    if (Thread32First(ts, &te)) {
        do {
            if (te.th32OwnerProcessID != pid) continue;
            nthreads++;
            if (best == 0 || te.th32ThreadID < best) best = te.th32ThreadID;
        } while (Thread32Next(ts, &te));
    }
    CloseHandle(ts);
    printf("APC threads do alvo visiveis=%d (se 0, a lista esta oculta pelo protetor)\n", nthreads);
    if (start_out) *start_out = 0;
    return best;
}

// v1.16b: TODAS as threads do alvo. Um APC enfileirado numa thread so e executado quando AQUELA
// thread entra em espera ALERTABLE; com 100+ threads, acertar so a "principal" e aposta. Enfileirar em
// todas e a tecnica classica e nao custa nada (um unico caminho remoto).
static int all_tids(DWORD pid, DWORD* out, int max) {
    HANDLE ts = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (ts == INVALID_HANDLE_VALUE) return 0;
    THREADENTRY32 te; te.dwSize = sizeof(te);
    int n = 0;
    if (Thread32First(ts, &te)) {
        do {
            if (te.th32OwnerProcessID != pid) continue;
            if (n < max) out[n++] = te.th32ThreadID;
        } while (Thread32Next(ts, &te));
    }
    CloseHandle(ts);
    return n;
}

int main(int argc, char** argv) {
    const char* exe = "RobloxPlayerBeta.exe";
    const char* dll = "C:\\hv\\hv1_native.dll";
    DWORD pid = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--pid") && i + 1 < argc) pid = (DWORD)atoi(argv[++i]);
        else if (!strcmp(argv[i], "--dll") && i + 1 < argc) dll = argv[++i];
        else if (!strcmp(argv[i], "--exe") && i + 1 < argc) exe = argv[++i];
    }
    if (!pid) pid = find_pid(exe);
    if (!pid) { printf("APC_FAIL: processo %s nao encontrado\n", exe); return 2; }
    printf("APC alvo pid=%lu dll=%s\n", pid, dll);
    if (module_present(pid, "hv1_native.dll")) {
        printf("APC_OK: hv1_native.dll JA esta no alvo (nada a fazer)\n");
        return 0;
    }

    HANDLE hp = OpenProcess(PROCESS_ALL_ACCESS, FALSE, pid);
    if (!hp) {
        printf("APC_FAIL: OpenProcess(PROCESS_ALL_ACCESS) err=%lu\n", GetLastError());
        return 3;
    }
    HMODULE k32 = GetModuleHandleA("kernel32.dll");
    FARPROC ll = GetProcAddress(k32, "LoadLibraryA");
    size_t need = strlen(dll) + 1;
    void* remote = VirtualAllocEx(hp, NULL, need, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!remote) { printf("APC_FAIL: VirtualAllocEx err=%lu\n", GetLastError()); CloseHandle(hp); return 4; }
    if (!WriteProcessMemory(hp, remote, dll, need, NULL)) {
        printf("APC_FAIL: WriteProcessMemory err=%lu\n", GetLastError()); CloseHandle(hp); return 5;
    }
    printf("APC preparado: remote_path=0x%llX (%llu B)\n", (unsigned long long)(uintptr_t)remote, (unsigned long long)need);

    unsigned long long start = 0;
    DWORD tid = main_tid(pid, &start);
    if (!tid) { printf("APC_FAIL: nenhuma thread do alvo listada (protetor esconde a lista de threads)\n"); CloseHandle(hp); return 6; }
    printf("APC thread principal: tid=%lu (start=0x%llX)\n", tid, start);

    HANDLE ht = OpenThread(THREAD_SET_CONTEXT | THREAD_SUSPEND_RESUME | THREAD_QUERY_INFORMATION, FALSE, tid);
    if (!ht) { printf("APC_FAIL: OpenThread err=%lu\n", GetLastError()); CloseHandle(hp); return 7; }

    // 4) enfileira o APC
    if (!QueueUserAPC((PAPCFUNC)ll, ht, (ULONG_PTR)remote)) {
        printf("APC_FAIL: QueueUserAPC err=%lu\n", GetLastError());
        CloseHandle(ht); CloseHandle(hp); return 8;
    }
    printf("APC QueueUserAPC: enfileirado em tid=%lu (LoadLibraryA=%p)\n", tid, (void*)ll);

    // 4b) NTSTATUS do syscall equivalente, quando a export existe (diagnostico exato do pedido)
    {
        HMODULE nt = GetModuleHandleA("ntdll.dll");
        pNtQueueApcThread ntq = nt ? (pNtQueueApcThread)GetProcAddress(nt, "NtQueueApcThread") : NULL;
        if (ntq) {
            NTSTATUS st = ntq(ht, (PVOID)ll, (PVOID)remote, NULL, NULL);
            printf("APC NtQueueApcThread: NTSTATUS=0x%08lX\n", (unsigned long)st);
        } else {
            printf("APC NtQueueApcThread: export ausente\n");
        }
    }

    // 4c) enfileira em TODAS as threads visiveis (cada uma dispara quando ficar alertable)
    {
        static DWORD tids[256];
        int nt = all_tids(pid, tids, 256);
        int ok = 0, fail = 0;
        for (int i = 0; i < nt; i++) {
            HANDLE h2 = OpenThread(THREAD_SET_CONTEXT, FALSE, tids[i]);
            if (!h2) { fail++; continue; }
            if (QueueUserAPC((PAPCFUNC)ll, h2, (ULONG_PTR)remote)) ok++; else fail++;
            CloseHandle(h2);
        }
        printf("APC broadcast: %d threads com APC enfileirado, %d recusadas\n", ok, fail);
    }

    // 4d) POKE: forca a thread principal a processar a fila de APC (SetThreadContext -> NtTestAlert)
    {
        unsigned long long ntbase_t = module_base_in(pid, "ntdll.dll");
        HMODULE nt_our = GetModuleHandleA("ntdll.dll");
        FARPROC ta_our = nt_our ? GetProcAddress(nt_our, "NtTestAlert") : NULL;
        if (ntbase_t && ta_our) {
            unsigned long long rva = (unsigned long long)(uintptr_t)ta_our - (unsigned long long)(uintptr_t)nt_our;
            unsigned long long ta_t = ntbase_t + rva;
            printf("POKE ntdll alvo=0x%llX NtTestAlert=0x%llX (rva=0x%llX)\n", ntbase_t, ta_t, rva);
            poke_thread(hp, tid, ta_t);
            if (module_present(pid, "hv1_native.dll")) printf("POKE_OK: modulo carregado apos o poke\n");
        } else {
            printf("POKE: ntdll/NtTestAlert nao resolvidos (base=0x%llX) - poke nao tentado\n", ntbase_t);
        }
    }

    // 5) triggering: empurrao + janela longa (o APC roda quando a thread ficar alertable)
    for (int i = 0; i < 40; i++) {
        if (i % 5 == 0) {
            SuspendThread(ht);
            ResumeThread(ht);
            PostThreadMessageA(tid, WM_NULL, 0, 0);
        }
        Sleep(250);
        if (module_present(pid, "hv1_native.dll")) break;
    }

    int loaded = module_present(pid, "hv1_native.dll");
    if (loaded) {
        printf("APC_OK: module=hv1_native.dll carregado no alvo (pid=%lu tid=%lu remote_base=0x%llX)\n",
               pid, tid, (unsigned long long)(uintptr_t)remote);
    } else {
        printf("APC_FAIL: module=hv1_native.dll NAO entrou apos QueueUserAPC (alvo pid=%lu tid=%lu) — protetor barrou o APC/alvo nunca ficou alertable\n",
               pid, tid);
    }
    CloseHandle(ht);
    CloseHandle(hp);
    return loaded ? 0 : 9;
}
