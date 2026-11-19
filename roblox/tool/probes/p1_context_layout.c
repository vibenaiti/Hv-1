// p1_context_layout.c — teste da PREMISSA P1 (v1.33).
//
// Hipótese em uso ate' agora: "Rip truncado (bits altos zerados) = sanitizacao de contexto do protetor".
// CONTRA-HIPOTESE a testar: layout/alinhamento errado de CONTEXT produz EXATAMENTE esse sintoma.
//
// Em processo NOSSO (sem protetor), com CONTEXT_FULL:
//   A) GetThreadContext -> SetThreadContext(mesmo Rip) -> GetThreadContext: round-trip exato?
//   B) SetThreadContext(Rip = endereco conhecido da funcao do worker) -> readback == esse endereco?
//   C) BUFFER DESALINHADO (+8 bytes): mesmo GetThreadContext; registrar status e o Rip lido.
// A thread fica SUSPENSA o tempo todo e TerminateThread no fim: nada executa.
//
// Saida: 1 linha por teste, com %016llX (nunca truncado) e o status/err.
#include <windows.h>
#include <stdio.h>
#include <string.h>

static volatile LONG g_spin = 1;
static DWORD WINAPI worker(LPVOID p) { (void)p; while (g_spin) Sleep(1); return 0; }

int main(void) {
    printf("P1 pid=%lu (processo sem protetor)\n", GetCurrentProcessId());
    int fails = 0;
    for (int run = 1; run <= 3; run++) {
        HANDLE th = CreateThread(NULL, 0, worker, NULL, CREATE_SUSPENDED, NULL);
        if (!th) { printf("P1 run=%d ERRO CreateThread err=%lu\n", run, GetLastError()); return 2; }

        CONTEXT* c = (CONTEXT*)_aligned_malloc(sizeof(CONTEXT) + 16, 16);
        memset(c, 0, sizeof(CONTEXT));
        c->ContextFlags = CONTEXT_FULL;
        BOOL g1 = GetThreadContext(th, c);
        unsigned long long rip1 = (unsigned long long)c->Rip;

        // A) round-trip com o MESMO Rip
        c->ContextFlags = CONTEXT_FULL;
        BOOL s1 = SetThreadContext(th, c);
        CONTEXT* c2 = (CONTEXT*)_aligned_malloc(sizeof(CONTEXT) + 16, 16);
        memset(c2, 0, sizeof(CONTEXT));
        c2->ContextFlags = CONTEXT_FULL;
        BOOL g2 = GetThreadContext(th, c2);
        unsigned long long rip2 = (unsigned long long)c2->Rip;

        // B) Rip = endereco conhecido (inicio da funcao do worker)
        unsigned long long want = (unsigned long long)(uintptr_t)&worker;
        c2->ContextFlags = CONTEXT_FULL;
        c2->Rip = want;
        BOOL s2 = SetThreadContext(th, c2);
        CONTEXT* c3 = (CONTEXT*)_aligned_malloc(sizeof(CONTEXT) + 16, 16);
        memset(c3, 0, sizeof(CONTEXT));
        c3->ContextFlags = CONTEXT_FULL;
        BOOL g3 = GetThreadContext(th, c3);
        unsigned long long rip3 = (unsigned long long)c3->Rip;

        printf("P1 run=%d ALINHADO get1=%d rip_get=%016llX set_same=%d get2=%d rip_same=%016llX "
               "iguais=%d | set_want=%d get3=%d rip_want=%016llX want=%016llX match=%d\n",
               run, (int)g1, rip1, (int)s1, (int)g2, rip2, (int)(rip1 == rip2), (int)s2, (int)g3,
               rip3, want, (int)(rip3 == want));

        // C) buffer DESALINHADO (+8): o mesmo pedido, com o ponteiro torto
        unsigned char* raw = (unsigned char*)_aligned_malloc(sizeof(CONTEXT) + 32, 16);
        memset(raw, 0, sizeof(CONTEXT) + 32);
        CONTEXT* bad = (CONTEXT*)(raw + 8);           // 8-byte misaligned
        bad->ContextFlags = CONTEXT_FULL;
        SetLastError(0);
        BOOL gbad = GetThreadContext(th, bad);
        unsigned long long ripbad = (unsigned long long)bad->Rip;
        printf("P1 run=%d DESALINHADO ptr=%p mod16=%d get=%d err=%lu rip=%016llX\n",
               run, (void*)bad, (int)(((uintptr_t)bad) % 16), (int)gbad, GetLastError(), ripbad);

        if (!(g1 && s1 && g2 && rip1 == rip2 && s2 && g3 && rip3 == want)) fails++;
        TerminateThread(th, 0);
        CloseHandle(th);
        _aligned_free(c); _aligned_free(c2); _aligned_free(c3); _aligned_free(raw);
    }
    printf("P1 RESULT alinhado_roundtrip_fail=%d/3 (0 = layout alinhado NAO trunca)\n", fails);
    // Contraprova: se o alinhado nunca falha e o desalinhado devolve 0/erro, a contra-hipotese
    // "layout errado gera o sintoma" fica sustentada e "sanitizacao" NAO pode ser afirmada.
    return fails ? 1 : 0;
}