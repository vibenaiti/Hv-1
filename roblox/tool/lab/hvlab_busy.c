// hvlab_busy.c — controle de bancada: processo que gira em USER MODE (sem syscall no loop),
// para provar que o hijack de contexto executa o stub imediatamente.
#include <windows.h>
int main(void) {
    volatile unsigned long long x = 0;
    for (;;) { x++; if ((x & 0xFFFFFF) == 0) Sleep(0); }
    return 0;
}