// hv_probe.cpp — mede CADA primitiva cross-process contra o cliente vivo.
// Nao usa stubs de syscall: chama a ntdll DO NOSSO processo (a ntdll do alvo e que esta hookada;
// chamadas cross-process saem daqui, logo o SSN/hook do alvo nao participa).
// Saida: uma linha por primitiva com o NTSTATUS exato.
#include <windows.h>
#include <winternl.h>
#include <tlhelp32.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef NTSTATUS(NTAPI* pNtOpenProcess)(PHANDLE, ACCESS_MASK, POBJECT_ATTRIBUTES, PVOID);
typedef NTSTATUS(NTAPI* pNtAllocateVirtualMemory)(HANDLE, PVOID*, ULONG_PTR, PSIZE_T, ULONG, ULONG);
typedef NTSTATUS(NTAPI* pNtWriteVirtualMemory)(HANDLE, PVOID, PVOID, SIZE_T, PSIZE_T);
typedef NTSTATUS(NTAPI* pNtReadVirtualMemory)(HANDLE, PVOID, PVOID, SIZE_T, PSIZE_T);
typedef NTSTATUS(NTAPI* pNtProtectVirtualMemory)(HANDLE, PVOID*, PSIZE_T, ULONG, PULONG);
typedef NTSTATUS(NTAPI* pNtCreateThreadEx)(PHANDLE, ACCESS_MASK, PVOID, HANDLE, PVOID, PVOID, ULONG, SIZE_T, SIZE_T, SIZE_T, PVOID);
typedef NTSTATUS(NTAPI* pNtQueryInformationProcess)(HANDLE, ULONG, PVOID, ULONG, PULONG);
typedef NTSTATUS(NTAPI* pNtSuspendThread)(HANDLE, PULONG);
typedef NTSTATUS(NTAPI* pNtResumeThread)(HANDLE, PULONG);
typedef NTSTATUS(NTAPI* pNtGetContextThread)(HANDLE, PCONTEXT);
typedef NTSTATUS(NTAPI* pNtSetContextThread)(HANDLE, PCONTEXT);
typedef NTSTATUS(NTAPI* pRtlCreateUserThread2)(HANDLE, PVOID, BOOLEAN, ULONG, SIZE_T, SIZE_T, PVOID, PVOID, PHANDLE, PVOID);

static pNtOpenProcess        oNtOpenProcess;
static pNtAllocateVirtualMemory oNtAlloc;
static pNtWriteVirtualMemory oNtWrite;
static pNtReadVirtualMemory  oNtRead;
static pNtProtectVirtualMemory oNtProtect;
static pNtCreateThreadEx     oNtCreateThreadEx;
static pNtQueryInformationProcess oNtQIP;
static pNtSuspendThread      oNtSuspend;
static pNtResumeThread       oNtResume;
static pNtGetContextThread   oNtGetCtx;
static pNtSetContextThread   oNtSetCtx;
static pRtlCreateUserThread2 pRtlRet;

static DWORD find_pid(const char* name) {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return 0;
    PROCESSENTRY32 pe; pe.dwSize = sizeof(pe);
    DWORD pid = 0;
    if (Process32First(snap, &pe)) do {
        if (!_stricmp(pe.szExeFile, name)) { pid = pe.th32ProcessID; break; }
    } while (Process32Next(snap, &pe));
    CloseHandle(snap);
    return pid;
}

static void st(const char* what, NTSTATUS s) {
    printf("%-42s status=0x%08lX %s\n", what, (unsigned long)s, s >= 0 ? "OK" : "FAIL");
}

int main(int argc, char** argv) {
    if (argc < 2) { printf("uso: hv_probe.exe <pid|nome.exe>\n"); return 2; }
    DWORD pid = (argv[1][0] >= '0' && argv[1][0] <= '9') ? (DWORD)strtoul(argv[1], NULL, 10) : find_pid(argv[1]);
    if (!pid) { printf("FAIL alvo nao encontrado\n"); return 1; }

    HMODULE nt = GetModuleHandleA("ntdll.dll");
    oNtOpenProcess = (pNtOpenProcess)GetProcAddress(nt, "NtOpenProcess");
    oNtAlloc       = (pNtAllocateVirtualMemory)GetProcAddress(nt, "NtAllocateVirtualMemory");
    oNtWrite       = (pNtWriteVirtualMemory)GetProcAddress(nt, "NtWriteVirtualMemory");
    oNtRead        = (pNtReadVirtualMemory)GetProcAddress(nt, "NtReadVirtualMemory");
    oNtProtect     = (pNtProtectVirtualMemory)GetProcAddress(nt, "NtProtectVirtualMemory");
    oNtCreateThreadEx = (pNtCreateThreadEx)GetProcAddress(nt, "NtCreateThreadEx");
    oNtQIP         = (pNtQueryInformationProcess)GetProcAddress(nt, "NtQueryInformationProcess");
    oNtSuspend     = (pNtSuspendThread)GetProcAddress(nt, "NtSuspendThread");
    oNtResume      = (pNtResumeThread)GetProcAddress(nt, "NtResumeThread");
    oNtGetCtx      = (pNtGetContextThread)GetProcAddress(nt, "NtGetContextThread");
    oNtSetCtx      = (pNtSetContextThread)GetProcAddress(nt, "NtSetContextThread");
    pRtlRet = (pRtlCreateUserThread2)GetProcAddress(nt, "RtlCreateUserThread");

    printf("ALVO pid=%lu\n", pid);

    // ---- 1. OpenProcess: com ALL_ACCESS e depois so leitura ----
    HANDLE h = OpenProcess(PROCESS_ALL_ACCESS, FALSE, pid);
    printf("%-42s handle=%p err=%lu\n", "OpenProcess(PROCESS_ALL_ACCESS)", (void*)h, h ? 0 : GetLastError());
    if (!h) {
        h = OpenProcess(PROCESS_VM_READ | PROCESS_QUERY_INFORMATION, FALSE, pid);
        printf("%-42s handle=%p err=%lu\n", "OpenProcess(R|QUERY)", (void*)h, h ? 0 : GetLastError());
    }
    if (!h) { printf("SEM HANDLE: para aqui\n"); return 1; }

    // ---- 2. Nivel de protecao REAL (PPL?) ----
    {   // ProcessProtectionInformation = 61
        UCHAR buf[8] = {0}; ULONG ret = 0;
        NTSTATUS s = oNtQIP(h, 61, buf, sizeof(buf), &ret);
        printf("%-42s level=%u type=%u status=0x%08lX\n", "ProtectionLevel", buf[0], buf[1], (unsigned long)s);
    }
    {
        ULONG_PTR d = 0; ULONG ret = 0;
        oNtQIP(h, 0x1C /*ProcessDebugFlags*/, &d, sizeof(d), &ret);
        printf("%-42s debugflags=%llu\n", "ProcessDebugFlags", (unsigned long long)d);
    }

    // ---- 3. Alocacao remota + escrita ----
    void* rem = NULL; SIZE_T rsz = 0x1000;
    NTSTATUS s = oNtAlloc(h, &rem, 0, &rsz, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    st("NtAllocateVirtualMemory(RWX 0x1000)", s);
    printf("    addr=%p\n", rem);

    // stub: mov eax,0x1111; ret
    unsigned char code[16] = {0xB8, 0x11, 0x11, 0x00, 0x00, 0xC3};
    SIZE_T wrote = 0;
    s = oNtWrite(h, rem, code, 6, &wrote);
    st("NtWriteVirtualMemory(6 bytes)", s);
    printf("    wrote=%llu\n", (unsigned long long)wrote);

    // leitura de volta
    unsigned char back[8] = {0}; SIZE_T rd = 0;
    s = oNtRead(h, rem, back, 6, &rd);
    st("NtReadVirtualMemory(readback)", s);

    // ---- 4. NtCreateThreadEx com stub trivial ----
    HANDLE th = NULL;
    s = oNtCreateThreadEx(&th, THREAD_ALL_ACCESS, NULL, h, rem, NULL, 0, 0, 0, 0, NULL);
    st("NtCreateThreadEx(stub ret)", s);
    if (th) {
        DWORD w = WaitForSingleObject(th, 5000);
        DWORD ec = 0xDEAD; GetExitCodeThread(th, &ec);
        printf("    thread=%p wait=%lu exit=0x%lX\n", (void*)th, w, ec);
        CloseHandle(th);
    }

    // ---- 5. RtlCreateUserThread (mesmo efeito, outro caminho) ----
    HANDLE th2 = NULL;
    s = pRtlRet(h, NULL, FALSE, 0, 0, 0, rem, NULL, &th2, NULL);
    st("RtlCreateUserThread(stub ret)", s);
    if (th2) {
        DWORD w = WaitForSingleObject(th2, 5000); DWORD ec = 0xDEAD;
        GetExitCodeThread(th2, &ec);
        printf("    thread=%p wait=%lu exit=0x%lX\n", (void*)th2, w, ec);
        CloseHandle(th2);
    }

    // ---- 6. Contexto de thread existente: suspend / get / set / resume ----
    {
        HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
        THREADENTRY32 te; memset(&te, 0, sizeof(te)); te.dwSize = sizeof(te);
        int n = 0;
        if (Thread32First(snap, &te)) do {
            if (te.th32OwnerProcessID != pid) continue;
            if (n >= 2) break;   // mede 2 threads
            HANDLE ht = OpenThread(THREAD_ALL_ACCESS, FALSE, te.th32ThreadID);
            printf("-- thread %lu handle=%p\n", te.th32ThreadID, (void*)ht);
            if (ht) {
                ULONG prev = 0;
                NTSTATUS s1 = oNtSuspend(ht, &prev);
                st("  NtSuspendThread", s1);
                CONTEXT cx; memset(&cx, 0, sizeof(cx));
                cx.ContextFlags = CONTEXT_FULL;
                NTSTATUS s2 = oNtGetCtx(ht, &cx);
                st("  NtGetContextThread(FULL)", s2);
                if (s2 >= 0) printf("    rip=%p rsp=%p rbp=%p rax=%p\n", (void*)cx.Rip, (void*)cx.Rsp, (void*)cx.Rbp, (void*)cx.Rax);
                NTSTATUS s3 = oNtSetCtx(ht, &cx);   // reescreve o mesmo contexto: testa a permissao
                st("  NtSetContextThread(identidade)", s3);
                NTSTATUS s4 = oNtResume(ht, &prev);
                st("  NtResumeThread", s4);
                CloseHandle(ht);
            }
            n++;
        } while (Thread32Next(snap, &te));
        CloseHandle(snap);
    }

    // ---- 7. Liberar memoria remota (nao deixa RWX no alvo) ----
    { SIZE_T z = 0; NTSTATUS s7 = 0;
      typedef NTSTATUS(NTAPI* pFree)(HANDLE, PVOID*, PSIZE_T, ULONG);
      pFree f = (pFree)GetProcAddress(nt, "NtFreeVirtualMemory");
      s7 = f(h, &rem, &z, MEM_RELEASE);
      st("NtFreeVirtualMemory(release)", s7); }

    CloseHandle(h);
    return 0;
}