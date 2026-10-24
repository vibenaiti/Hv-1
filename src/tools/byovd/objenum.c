// objenum.c — enumera diretorios do Object Manager (\??, \Device, \Driver)
// procurando objetos por substring (case-insensitive). Read-only, user-mode.
// Uso: objenum.exe [filtro]   (sem filtro = lista tudo)
#include <windows.h>
#include <stdio.h>
#include <winternl.h>

typedef NTSTATUS (NTAPI *PNtOpenDirectoryObject)(PHANDLE, ACCESS_MASK, POBJECT_ATTRIBUTES);
typedef NTSTATUS (NTAPI *PNtQueryDirectoryObject)(HANDLE, PVOID, ULONG, BOOLEAN, BOOLEAN, PULONG, PULONG);

#define DIRECTORY_QUERY 0x0001

// winternl.h nao traz OBJECT_DIRECTORY_INFORMATION
typedef struct _OBJ_DIR_INFO {
    UNICODE_STRING Name;
    UNICODE_STRING TypeName;
} OBJ_DIR_INFO, *POBJ_DIR_INFO;

static int ContainsCI(const char* hay, const char* needle)
{
    char h[512], n[128];
    int i;
    if (!needle[0]) return 1;
    for (i = 0; hay[i] && i < 511; i++) h[i] = (char)tolower((unsigned char)hay[i]);
    h[i] = 0;
    for (i = 0; needle[i] && i < 127; i++) n[i] = (char)tolower((unsigned char)needle[i]);
    n[i] = 0;
    return strstr(h, n) != NULL;
}

static void EnumDir(PNtOpenDirectoryObject pOpen, PNtQueryDirectoryObject pQuery,
                    const WCHAR* path, const char* filter)
{
    UNICODE_STRING us;
    OBJECT_ATTRIBUTES oa;
    HANDLE h = NULL;
    BYTE buf[4096];
    ULONG ctx = 0;
    POBJ_DIR_INFO info;
    char name[256];
    char type[64];

    RtlInitUnicodeString(&us, path);
    InitializeObjectAttributes(&oa, &us, OBJ_CASE_INSENSITIVE, NULL, NULL);
    if (pOpen(&h, DIRECTORY_QUERY, &oa) != 0)
        return;

    for (;;) {
        ULONG retLen = 0;
        NTSTATUS st = pQuery(h, buf, sizeof(buf), TRUE, FALSE, &ctx, &retLen);
        if (st != 0)
            break;
        info = (POBJ_DIR_INFO)buf;
        if (!info->Name.Buffer)
            break;
        memset(name, 0, sizeof(name));
        memset(type, 0, sizeof(type));
        WideCharToMultiByte(CP_UTF8, 0, info->Name.Buffer, info->Name.Length / 2,
                            name, sizeof(name) - 1, NULL, NULL);
        WideCharToMultiByte(CP_UTF8, 0, info->TypeName.Buffer, info->TypeName.Length / 2,
                            type, sizeof(type) - 1, NULL, NULL);
        if (ContainsCI(name, filter))
            printf("%-40s %s\n", name, type);
    }
    CloseHandle(h);
}

int main(int argc, char** argv)
{
    const char* filter = argc > 1 ? argv[1] : "";
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    PNtOpenDirectoryObject pOpen =
        (PNtOpenDirectoryObject)GetProcAddress(ntdll, "NtOpenDirectoryObject");
    PNtQueryDirectoryObject pQuery =
        (PNtQueryDirectoryObject)GetProcAddress(ntdll, "NtQueryDirectoryObject");
    if (!pOpen || !pQuery) {
        printf("ntdll syscalls ausentes\n");
        return 1;
    }
    printf("=== \\?? (symlinks) ===\n");
    EnumDir(pOpen, pQuery, L"\\??", filter);
    printf("=== \\Device ===\n");
    EnumDir(pOpen, pQuery, L"\\Device", filter);
    printf("=== \\Driver ===\n");
    EnumDir(pOpen, pQuery, L"\\Driver", filter);
    return 0;
}
