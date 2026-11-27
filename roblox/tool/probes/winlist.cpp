// winlist.cpp — v1.70: lista janelas top-level de um pid (classe/titulo/visivel/icone) e foca/restaura.
// Uso: winlist.exe <pid>            -> lista
//      winlist.exe <pid> focus      -> ShowWindow(SW_RESTORE) + SetForegroundWindow em todas
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct Ctx { DWORD pid; int n; int focus; };
static BOOL CALLBACK cb(HWND h, LPARAM lp) {
    Ctx* c = (Ctx*)lp; DWORD wp = 0;
    GetWindowThreadProcessId(h, &wp);
    if (c->pid != 0 && wp != c->pid) return TRUE;
    char cls[128] = {0}, ttl[256] = {0};
    GetClassNameA(h, cls, sizeof(cls) - 1);
    GetWindowTextA(h, ttl, sizeof(ttl) - 1);
    printf("hwnd=0x%llX pid=%lu class=%s vis=%d iconic=%d title=[%s]\n",
           (unsigned long long)(ULONG_PTR)h, (unsigned long)wp, cls,
           IsWindowVisible(h) ? 1 : 0, IsIconic(h) ? 1 : 0, ttl);
    if (c->focus) { ShowWindow(h, SW_RESTORE); SetForegroundWindow(h); }
    c->n++;
    return TRUE;
}
int main(int argc, char** argv) {
    if (argc < 2) { printf("uso: winlist.exe <pid> [focus]\n"); return 2; }
    Ctx c; c.pid = (DWORD)strtoul(argv[1], NULL, 10); c.n = 0; c.focus = (argc > 2 && !strcmp(argv[2], "focus"));
    EnumWindows(cb, (LPARAM)&c);
    printf("total=%d pid=%lu focus=%d\n", c.n, (unsigned long)c.pid, c.focus);
    return 0;
}
