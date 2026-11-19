// synth_vm.c — CONTROLE POSITIVO dos scanners de E2 (v1.35 P5).
//
// Aloca, no NOSSO processo, um alvo sintetico com exatamente os padroes que os scanners procuram:
//   - "lua_State" falso L:  [L+0x80] = &l_G ; [l_G+0x00] = L (mainthread) ; [L+0x68] legivel ; [L+0x18] alin.16
//   - TString falso: bytes "\0Signal\0" (identificador exato)
//   - array de balde falso com 2 ponteiros adjacentes para o TString
// Imprime os VAs para o operador conferir. Fica vivo N segundos.
#include <windows.h>
#include <stdio.h>
#include <string.h>

int main(int argc, char** argv) {
    int secs = (argc > 1) ? atoi(argv[1]) : 120;
    // L e l_G em memoria RW nossa
    unsigned char* L = (unsigned char*)VirtualAlloc(NULL, 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    unsigned char* G = (unsigned char*)VirtualAlloc(NULL, 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    unsigned char* TS = (unsigned char*)VirtualAlloc(NULL, 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    unsigned char* BUCKET = (unsigned char*)VirtualAlloc(NULL, 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!L || !G || !TS || !BUCKET) { printf("SYNTH FAIL alloc\n"); return 2; }

    memset(L, 0, 0x1000); memset(G, 0, 0x1000); memset(TS, 0, 0x1000); memset(BUCKET, 0, 0x1000);
    *(unsigned long long*)(G + 0x00) = (unsigned long long)L;          // mainthread em l_G+0x00
    *(unsigned long long*)(L + 0x80) = (unsigned long long)G;          // l_G
    *(unsigned long long*)(L + 0x68) = (unsigned long long)TS;         // campo lido pela funcao de erro
    *(unsigned long long*)(L + 0x18) = (unsigned long long)(TS + 0x40);// "top" alinhado a 16 e legivel

    // TString: bytes do identificador com NUL dos dois lados
    char* s = (char*)(TS + 0x40);
    s[0] = 0; memcpy(s + 1, "Signal", 6); s[7] = 0;
    *(unsigned long long*)(L + 0x18) = (unsigned long long)(TS + 0x40);

    // v1.35: TString FIEL ao layout medido (cabecalho binario 0x10 + texto em +0x10),
    // senao o controle de vm_states (I-S) nao tem o que detectar.
    unsigned char* T2 = (unsigned char*)VirtualAlloc(NULL, 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    memset(T2, 0, 0x1000);
    *(unsigned long long*)(T2 + 0x00) = (unsigned long long)BUCKET;      // ponteiro de modulo/next
    *(unsigned long long*)(T2 + 0x08) = 0x860042193C530676ULL;           // hash nao-ASCII
    memcpy(T2 + 0x10, "reservationToken", 16);                          // texto em +0x10
    *(unsigned long long*)(L + 0x68) = (unsigned long long)T2;           // campo que a funcao de erro le

    // balde: dois slots adjacentes apontando para o TString
    unsigned long long* b = (unsigned long long*)BUCKET;
    b[0] = (unsigned long long)(s + 1);       // VA do texto "Signal"
    b[1] = (unsigned long long)(s + 1);
    // v1.35 R5.2: o global_State tem de APONTAR para o balde, senao o controle nao testa a ligacao
    *(unsigned long long*)(G + 0x18) = (unsigned long long)BUCKET;

    printf("SYNTH pid=%lu L=0x%llX l_G=0x%llX tstring_texto=0x%llX bucket=0x%llX\n",
           GetCurrentProcessId(),
           (unsigned long long)(uintptr_t)L, (unsigned long long)(uintptr_t)G,
           (unsigned long long)(uintptr_t)(s + 1), (unsigned long long)(uintptr_t)BUCKET);
    fflush(stdout);
    Sleep((DWORD)secs * 1000);
    return 0;
}