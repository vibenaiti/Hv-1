// livedump.cpp — v1.70: dump de um processo VIVO por handle (MiniDumpWriteDump; sem debugger attach).
// Uso: livedump.exe <pid> <arquivo.dmp> [full]
// Normal = lista de modulos + TEB + STACKS de todas as threads (o que precisamos p/ achar thread travada).
#include <windows.h>
#include <dbghelp.h>
#include <stdio.h>
#include <stdlib.h>
#pragma comment(lib, "dbghelp.lib")

int main(int argc, char** argv) {
    if (argc < 3) { printf("uso: livedump.exe <pid> <arquivo.dmp> [full]\n"); return 2; }
    DWORD pid = (DWORD)strtoul(argv[1], NULL, 10);
    int full = (argc > 3) ? atoi(argv[3]) : 0;
    HANDLE hp = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, pid);
    if (!hp) { printf("OpenProcess falhou err=%lu\n", GetLastError()); return 1; }
    HANDLE f = CreateFileA(argv[2], GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) { printf("CreateFile falhou err=%lu\n", GetLastError()); return 1; }
    MINIDUMP_TYPE t = full ? MiniDumpWithFullMemory
                           : (MINIDUMP_TYPE)(MiniDumpNormal | MiniDumpWithThreadInfo);
    if (!MiniDumpWriteDump(hp, pid, f, t, NULL, NULL, NULL)) {
        printf("MiniDumpWriteDump falhou err=%lu (tenta full)\n", GetLastError());
        if (!MiniDumpWriteDump(hp, pid, f, MiniDumpWithFullMemory, NULL, NULL, NULL)) {
            printf("full tambem falhou err=%lu\n", GetLastError());
            CloseHandle(f); CloseHandle(hp);
            return 1;
        }
    }
    CloseHandle(f); CloseHandle(hp);
    printf("DUMP-OK %s (full=%d)\n", argv[2], full);
    return 0;
}
