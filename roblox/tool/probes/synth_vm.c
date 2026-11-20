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

// v1.36 R1: funcao "identica por fora" a de erro do Luau — 3 argumentos, mesma convencao.
// Volatile nos parametros + noinline para o compilador NAO dobrar os registradores.
__declspec(noinline) unsigned long long synth_errorlike(unsigned char* estado, const char* fmt, unsigned long long extra) {
    volatile unsigned char* e = estado;
    volatile const char* f = fmt;
    volatile unsigned long long x = extra;
    unsigned long long acc = (unsigned long long)(uintptr_t)e + (unsigned long long)(uintptr_t)f + x;
    for (int i = 0; i < 600; i++) {           // mantem o quadro vivo por ~60 s (janela do controle)
        acc += (unsigned long long)(uintptr_t)e;
        Sleep(100);
    }
    return acc;
}

static unsigned long long g_fnptr[2];
static DWORD WINAPI synth_thread(LPVOID p) {
    unsigned char* L = (unsigned char*)p;
    volatile unsigned long long r = synth_errorlike(L, "stack overflow", 0x1234);
    (void)r;
    return 0;
}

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

    // v1.35: Proto sintetico — controle positivo do vm_proto (k/sizek/code/sizecode/source)
    unsigned char* PR = (unsigned char*)VirtualAlloc(NULL, 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    unsigned char* PK = (unsigned char*)VirtualAlloc(NULL, 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    unsigned char* PC = (unsigned char*)VirtualAlloc(NULL, 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    unsigned char* PS = (unsigned char*)VirtualAlloc(NULL, 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    memset(PR, 0, 0x1000); memset(PK, 0, 0x1000); memset(PC, 0, 0x1000); memset(PS, 0, 0x1000);
    *(unsigned long long*)(PK + 0x00) = 0;                 // TValue 1: tag 0
    *(unsigned long long*)(PK + 0x10) = 0;                 // TValue 2: tag 0
    *(unsigned int*)(PR + 0x10) = 2;                       // sizek
    *(unsigned long long*)(PR + 0x08) = (unsigned long long)PK;
    *(unsigned long long*)(PR + 0x18) = (unsigned long long)PC;
    *(unsigned int*)(PR + 0x20) = 2;                       // sizecode
    *(unsigned long long*)(PR + 0x28) = (unsigned long long)PS;
    memcpy(PS + 0x10, "@SynthScript", 12);                 // source imprimivel
    printf("SYNTH pid=%lu proto=0x%llX source=\"@SynthScript\"\n",
           GetCurrentProcessId(), (unsigned long long)(uintptr_t)PR);
    fflush(stdout);

    // v1.36 R1: funcao "identica por fora" a de erro (3 args: estado, fmt, extra) chamada de 2 threads.
    // Controle positivo do scanner de PILHA: o scanner tem de achar o 1o argumento (L) nos 2 quadros.
    {
        HANDLE t[2];
        for (int i = 0; i < 2; i++) t[i] = CreateThread(NULL, 0, synth_thread, L, 0, NULL);
        Sleep(2500);
        printf("SYNTH pid=%lu threads_chamando=%d L_esperado=0x%llX\n",
               GetCurrentProcessId(), 2, (unsigned long long)(uintptr_t)L);
        fflush(stdout);
        {   // v1.36 R3: RVA da funcao-alvo para o CONTROLE do scanner de chamadores
            unsigned long long b = (unsigned long long)(uintptr_t)GetModuleHandleA(NULL);
            printf("SYNTH pid=%lu erro_like_va=0x%llX erro_like_rva=0x%llX base=0x%llX\n",
                   GetCurrentProcessId(), (unsigned long long)(uintptr_t)&synth_errorlike,
                   (unsigned long long)(uintptr_t)&synth_errorlike - b, b);
            fflush(stdout);
        }
        // v1.36 R3': CONTROLE do scanner de XREF DE DADOS — guarda o ponteiro da funcao num array global
        g_fnptr[0] = (unsigned long long)(uintptr_t)&synth_errorlike;
        g_fnptr[1] = (unsigned long long)(uintptr_t)&synth_errorlike;
        printf("SYNTH pid=%lu fnptr_array=0x%llX n=2\n",
               GetCurrentProcessId(), (unsigned long long)(uintptr_t)g_fnptr);
        fflush(stdout);
        WaitForMultipleObjects(2, t, TRUE, 60000);
    }
    fflush(stdout);
    Sleep((DWORD)secs * 1000);
    return 0;
}