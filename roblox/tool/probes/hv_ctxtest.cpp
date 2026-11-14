// hv_ctxtest.cpp — isola a API de contexto: mesmo processo, thread propria.
// 1) le o contexto de uma thread nossa; 2) troca o RIP para um stub nosso com valor
// ALTAMENTE distintivo (0x7FF6...); 3) le de volta ainda suspensa; 4) retoma e verifica o magic.
#include <windows.h>
#include <winternl.h>
#include <stdio.h>
#include <string.h>

typedef NTSTATUS(NTAPI* pNtSuspendThread)(HANDLE, PULONG);
typedef NTSTATUS(NTAPI* pNtResumeThread)(HANDLE, PULONG);
typedef NTSTATUS(NTAPI* pNtGetContextThread)(HANDLE, PCONTEXT);
typedef NTSTATUS(NTAPI* pNtSetContextThread)(HANDLE, PCONTEXT);

static volatile LONG g_stop = 0;
static unsigned long long g_magic = 0;

static DWORD WINAPI worker(LPVOID) {
    while (!g_stop) Sleep(10);
    return 0;
}

int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    HMODULE nt = GetModuleHandleA("ntdll.dll");
    pNtSuspendThread oS = (pNtSuspendThread)GetProcAddress(nt, "NtSuspendThread");
    pNtResumeThread oR = (pNtResumeThread)GetProcAddress(nt, "NtResumeThread");
    pNtGetContextThread oG = (pNtGetContextThread)GetProcAddress(nt, "NtGetContextThread");
    pNtSetContextThread oS2 = (pNtSetContextThread)GetProcAddress(nt, "NtSetContextThread");

    printf("sizeof(CONTEXT)=0x%llX off(Rip)=0x%llX off(Rsp)=0x%llX\n",
           (unsigned long long)sizeof(CONTEXT),
           (unsigned long long)offsetof(CONTEXT, Rip),
           (unsigned long long)offsetof(CONTEXT, Rsp));

    DWORD tid = 0;
    HANDLE t = CreateThread(NULL, 0, worker, NULL, 0, &tid);
    printf("worker tid=%lu\n", tid);
    Sleep(150);

    ULONG prev = 0;
    printf("suspend status=0x%lX\n", (unsigned long)oS(t, &prev));
    printf("suspend count before=%lu\n", (unsigned long)prev);

    alignas(16) CONTEXT c1; memset(&c1, 0, sizeof(c1)); c1.ContextFlags = CONTEXT_FULL;
    printf("getctx=0x%lX rip=%p rsp=%p\n", (unsigned long)oG(t, &c1), (void*)c1.Rip, (void*)c1.Rsp);

    // stub: escreve g_magic = 0xFEEDFACE12345678 e retorna ao fluxo original via jmp
    unsigned char code[] = {
        0x48, 0xB8, 0x78,0x56,0x34,0x12,0xCE,0xFA,0xED,0xFE,   // mov rax, imm64
        0x48, 0xBB, 0,0,0,0,0,0,0,0,                            // mov rbx, &g_magic
        0x48, 0x89, 0x03,                                        // mov [rbx], rax
        0xEB, 0xFE                                               // jmp $ (nao retorna: isola a API)  (volta pelo ret salvo no topo? nao: ver stub)
    };
    void* pmagic = (void*)&g_magic;
    memcpy(code + 12, &pmagic, 8);

    // stub de retomada: restaura contexto salvo e volta ao rip original
    // (montado em asm inline abaixo, para nao depender do emissor)
    printf("endereco do stub (code) = %p\n", (void*)code);

    alignas(16) CONTEXT c2; memset(&c2, 0, sizeof(c2));
    c2.ContextFlags = CONTEXT_CONTROL;
    c2.Rip = (DWORD64)(ULONG_PTR)code;
    c2.Rsp = c1.Rsp;   // mesma pilha: o stub faz ret e volta para quem chamou? nao: ver comentario
    c2.EFlags = c1.EFlags;
    NTSTATUS st = oS2(t, &c2);
    printf("setctx=0x%lX (pedido rip=%p rsp=%p)\n", (unsigned long)st, (void*)c2.Rip, (void*)c2.Rsp);

    alignas(16) CONTEXT c3; memset(&c3, 0, sizeof(c3)); c3.ContextFlags = CONTEXT_FULL;
    printf("readback=0x%lX rip=%p rsp=%p\n", (unsigned long)oG(t, &c3), (void*)c3.Rip, (void*)c3.Rsp);

    // compara byte a byte o campo Rip que o kernel devolveu
    printf("bytes do Rip devolvido:");
    for (int i = 0; i < 8; i++) printf(" %02X", ((unsigned char*)&c3.Rip)[i]);
    printf("\n");

    oR(t, &prev);
    Sleep(200);
    printf("magic=0x%016llX\n", g_magic);
    g_stop = 1;
    WaitForSingleObject(t, 2000);
    CloseHandle(t);
    return 0;
}