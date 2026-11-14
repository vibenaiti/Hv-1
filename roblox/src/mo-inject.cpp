// mo-inject.cpp — injecao user-mode via LoadLibrary remoto.
// SEM driver, SEM BYOVD: OpenProcess + VirtualAllocEx + WriteProcessMemory + CreateRemoteThread.
// Uso: mo-inject.exe <pid|nome.exe> <dll>
#include <windows.h>
#include <tlhelp32.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static DWORD find_pid(const char* name) {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return 0;
    PROCESSENTRY32 pe;
    pe.dwSize = sizeof(pe);
    DWORD pid = 0;
    if (Process32First(snap, &pe)) {
        do {
            if (!_stricmp(pe.szExeFile, name)) { pid = pe.th32ProcessID; break; }
        } while (Process32Next(snap, &pe));
    }
    CloseHandle(snap);
    return pid;
}

int main(int argc, char** argv) {
    if (argc < 3) { printf("uso: mo-inject.exe <pid|nome.exe> <dll>\n"); return 2; }

    DWORD pid = 0;
    if (argv[1][0] >= '0' && argv[1][0] <= '9') pid = (DWORD)strtoul(argv[1], NULL, 10);
    else pid = find_pid(argv[1]);
    if (!pid) { printf("FAIL: alvo nao encontrado (%s)\n", argv[1]); return 1; }

    HANDLE h = OpenProcess(PROCESS_ALL_ACCESS, FALSE, pid);
    if (!h) {
        h = OpenProcess(PROCESS_CREATE_THREAD | PROCESS_VM_OPERATION | PROCESS_VM_WRITE |
                        PROCESS_VM_READ | PROCESS_QUERY_INFORMATION, FALSE, pid);
    }
    if (!h) { printf("FAIL: OpenProcess pid=%lu (err=%lu)\n", pid, GetLastError()); return 1; }

    char full[MAX_PATH];
    if (!GetFullPathNameA(argv[2], MAX_PATH, full, NULL)) { printf("FAIL: caminho invalido\n"); return 1; }
    if (GetFileAttributesA(full) == INVALID_FILE_ATTRIBUTES) { printf("FAIL: dll nao existe: %s\n", full); return 1; }
    SIZE_T len = strlen(full) + 1;

    void* remote = VirtualAllocEx(h, NULL, len, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!remote) { printf("FAIL: VirtualAllocEx (err=%lu)\n", GetLastError()); CloseHandle(h); return 1; }

    SIZE_T wrote = 0;
    if (!WriteProcessMemory(h, remote, full, len, &wrote) || wrote != len) {
        printf("FAIL: WriteProcessMemory (err=%lu)\n", GetLastError());
        VirtualFreeEx(h, remote, 0, MEM_RELEASE); CloseHandle(h); return 1;
    }

    LPTHREAD_START_ROUTINE load = (LPTHREAD_START_ROUTINE)GetProcAddress(GetModuleHandleA("kernel32.dll"), "LoadLibraryA");
    if (!load) { printf("FAIL: LoadLibraryA nao resolvido\n"); CloseHandle(h); return 1; }

    HANDLE th = CreateRemoteThread(h, NULL, 0, load, remote, 0, NULL);
    if (!th) { printf("FAIL: CreateRemoteThread (err=%lu)\n", GetLastError()); CloseHandle(h); return 1; }

    WaitForSingleObject(th, 15000);
    DWORD code = 0;
    GetExitCodeThread(th, &code);
    printf("OK pid=%lu dll=%s remote=%p LoadLibrary=0x%lX\n", pid, full, remote, code);
    CloseHandle(th);
    CloseHandle(h);
    return code ? 0 : 1;
}
