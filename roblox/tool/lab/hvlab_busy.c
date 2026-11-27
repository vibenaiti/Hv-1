// hvlab_busy.c — controle de bancada: processo que gira em USER MODE (sem syscall no loop),
// para provar que o hijack de contexto executa o stub imediatamente.
#include <windows.h>
int main(void) {
    CRITICAL_SECTION cs;
    volatile unsigned long long x = 0;
    InitializeCriticalSection(&cs);
    for (;;) {
        EnterCriticalSection(&cs);
        x++;
        LeaveCriticalSection(&cs);
        if ((x & 0xFFFFF) == 0) Sleep(0);
    }
    return 0;
}