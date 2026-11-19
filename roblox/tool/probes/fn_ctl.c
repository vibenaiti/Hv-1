// fn_ctl.c — CONTROLE POSITIVO do scanner de offsets (vm_dump_fn2, v1.35 P5).
// Funcao noinline que le [p+0x80] e [p+0x68]: o scanner tem de reportar exatamente esses dois offsets.
// Chamada por ponteiro volatile para o compilador nao inlinar nem remover.
#include <windows.h>
#include <stdio.h>

__declspec(noinline) unsigned long long probe_fields(unsigned char* p) {
    unsigned long long a = *(unsigned long long*)(p + 0x80);
    unsigned long long b = *(unsigned long long*)(p + 0x68);
    return a + b;
}

int main(void) {
    unsigned char buf[0x200];
    for (int i = 0; i < (int)sizeof(buf); i++) buf[i] = (unsigned char)i;
    volatile unsigned long long (*f)(unsigned char*) = probe_fields;   // impede inline/dobra
    unsigned long long r = f(buf);
    unsigned long long base = (unsigned long long)(uintptr_t)GetModuleHandleA(NULL);
    printf("FNCTL pid=%lu base=0x%llX fn_va=0x%llX rva=0x%llX resultado=0x%llX\n",
           GetCurrentProcessId(), base,
           (unsigned long long)(uintptr_t)probe_fields,
           (unsigned long long)(uintptr_t)probe_fields - base, r);
    fflush(stdout);
    Sleep(90000);
    return 0;
}