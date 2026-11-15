// dr_interceptor.cpp — DLL in-process do interceptor por hardware breakpoint (DR0..DR3).
//
// Por que DLL: EXCEPTION_SINGLE_STEP so' pode ser tratada DENTRO do processo (VEH). O caminho de
// injecao que o projeto JA' MEDIU funcionar e' o hook em user32!PeekMessageW (pagina gravavel) ->
// detour chama LoadLibraryA(nosso .dll). CreateRemoteThread morre 0xC000071C (medido no B1).
//
// O que esta DLL faz no PROCESS_ATTACH:
//   1. abre a secao compartilhada "Global\hv1_dr" (criada pelo controlador ANTES da injecao);
//   2. registra o VEH (RtlAddVectoredExceptionHandler, first=1);
//   3. escreve stage=READY no header da secao.
//
// O VEH (DrVeh) e' PASSIVO: so' copia registradores para a secao e desarma o DR que disparou. Nada
// no codigo do alvo e' modificado, nada do fluxo e' desviado — o alvo continua exatamente como
// estava. Se a excecao nao for de debug, devolve EXCEPTION_CONTINUE_SEARCH (nao engole nada).
//
// Interpretacao do ExceptionInformation (documentada tambem no README da entrega):
//   ExceptionCode                        == 0x80000004 (EXCEPTION_SINGLE_STEP)
//   ExceptionInformation[0] (dr6)        bits 0..3 dizem QUAL DR disparou
//   ExceptionInformation[1] (addr)       endereco que disparou (== Dr0..Dr3 quando exec)
//   ExceptionInformation[2] (dr7)        valor de Dr7 no momento
//   ContextRecord->Dr6                   idem ao [0]; precisa ser ZERADO antes de continuar, senao o
//                                        mesmo hit re-dispara indefinidamente.
//
// Este arquivo e' a metade IN-PROCESS. A metade de fora (armar/desarmar e ler) e' dr_manager.cpp.
#include <windows.h>
#include <stdio.h>
#include <string.h>

#define DR_MAGIC   0x52564E4956483121ULL   /* "!1HVINVR" little-endian marker */
#define DR_SHM     "Global\\hv1_dr"
#define DR_SLOTS   4
#define DR_SLOT_SZ 0x40
#define DR_HDR_SZ  0x100

#pragma pack(push, 8)
struct DrSlot {
    volatile unsigned long long hits;      // 0x00
    volatile unsigned long long dr_index;  // 0x08
    volatile unsigned long long addr;      // 0x10  (ExceptionInformation[1])
    volatile unsigned long long rcx;       // 0x18
    volatile unsigned long long rdx;       // 0x20
    volatile unsigned long long r8;        // 0x28
    volatile unsigned long long r9;        // 0x30
    volatile unsigned long long rip;       // 0x38
};
struct DrShm {
    volatile unsigned long long magic;     // 0x00
    volatile unsigned long long stage;     // 0x08  1=shm aberta 2=VEH instalado 3=hit
    volatile unsigned long long veh_token; // 0x10
    volatile unsigned long long hits;      // 0x18
    volatile unsigned long long err;       // 0x20
    volatile unsigned long long veh_calls; // 0x28 (entradas no VEH, antes de qualquer filtro)
    volatile unsigned long long last_code;  // 0x30 ExceptionCode da ultima entrada
    volatile unsigned long long last_npar;  // 0x38 NumberParameters
    volatile unsigned long long last_i0;    // 0x40 ExceptionInformation[0] (dr6)
    volatile unsigned long long last_i1;    // 0x48 ExceptionInformation[1] (addr)
    unsigned char pad[DR_HDR_SZ - 0x50];
    DrSlot slots[DR_SLOTS];
};
#pragma pack(pop)

static DrShm* g_shm = NULL;
static PVOID  g_veh = NULL;

static LONG CALLBACK DrVeh(EXCEPTION_POINTERS* ep) {
    if (g_shm) g_shm->veh_calls++;
    if (!ep || !ep->ExceptionRecord) return EXCEPTION_CONTINUE_SEARCH;
    // registra o que chegou ANTES de filtrar: sem isso o filtro vira caixa preta
    if (g_shm) {
        g_shm->last_code = ep->ExceptionRecord->ExceptionCode;
        g_shm->last_npar = ep->ExceptionRecord->NumberParameters;
        g_shm->last_i0 = ep->ExceptionRecord->NumberParameters > 0 ? ep->ExceptionRecord->ExceptionInformation[0] : 0;
        g_shm->last_i1 = ep->ExceptionRecord->NumberParameters > 1 ? ep->ExceptionRecord->ExceptionInformation[1] : 0;
    }
    if (ep->ExceptionRecord->ExceptionCode != (DWORD)EXCEPTION_SINGLE_STEP) return EXCEPTION_CONTINUE_SEARCH;
    if (!g_shm) return EXCEPTION_CONTINUE_SEARCH;

    // MEDIDO nesta plataforma: EXECUTE breakpoint chega com NumberParameters=0 e
    // ExceptionInformation zerado. Quem diz QUAL DR disparou e' ContextRecord->Dr6 (bits 0..3), e o
    // endereco e' o VA armado (Dr0..Dr3) / o proprio Rip. Filtrar por NumberParameters >= 2 matava
    // o alvo (era o defeito da 1a versao deste handler).
    CONTEXT* c = ep->ContextRecord;
    unsigned long long dr6 = c->Dr6;
    int idx = -1;
    for (int i = 0; i < 4; i++) if (dr6 & (1ULL << i)) { idx = i; break; }
    if (idx < 0) return EXCEPTION_CONTINUE_SEARCH;   // nao e' um DR nosso (ex.: trap flag)
    unsigned long long addr = (idx == 0) ? c->Dr0 : (idx == 1) ? c->Dr1 : (idx == 2) ? c->Dr2 : c->Dr3;

    DrSlot* s = &g_shm->slots[idx];
    s->hits++;
    s->dr_index = (unsigned long long)idx;
    s->addr = addr;
    s->rcx = c->Rcx;
    s->rdx = c->Rdx;
    s->r8 = c->R8;
    s->r9 = c->R9;
    s->rip = c->Rip;
    g_shm->hits++;
    g_shm->stage = 3;

    // ONE-SHOT: desarma este DR no contexto da thread (bit LE/GE do Dr7) e limpa Dr6. Sem isso a
    // excecao volta antes de cada execucao da mesma instrucao.
    c->Dr7 &= ~(0x3ULL << (idx * 2));
    c->Dr6 = 0;
    return EXCEPTION_CONTINUE_EXECUTION;
}

extern "C" __declspec(dllexport) unsigned long long DrHandlerInit() {
    if (g_veh) return 1;
    HANDLE h = OpenFileMappingA(FILE_MAP_ALL_ACCESS, FALSE, DR_SHM);
    if (!h) {
        // 3 = secao nao abriu. Grava o codigo num bloco fixo (CreateFileMapping) para diagnostico:
        // sem a secao nao ha' onde escrever, entao usamos o proprio GetLastError via OutputDebugString
        // e um arquivo-flag em %TEMP% seria caro no DllMain -> registramos num pequeno mapa proprio.
        HANDLE d = CreateFileMappingA(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0, 0x1000, "Global\hv1_dr_err");
        if (d) {
            unsigned long long* v = (unsigned long long*)MapViewOfFile(d, FILE_MAP_ALL_ACCESS, 0, 0, 0x1000);
            if (v) { v[0] = 3; v[1] = (unsigned long long)GetLastError(); }
        }
        return 0;
    }
    g_shm = (DrShm*)MapViewOfFile(h, FILE_MAP_ALL_ACCESS, 0, 0, 0);
    if (!g_shm) { CloseHandle(h); return 0; }
    g_shm->stage = 1;

    // RtlAddVectoredExceptionHandler(First=1, Handler)
    HMODULE ntd = GetModuleHandleA("ntdll.dll");
    typedef PVOID (NTAPI* pAddVeh)(ULONG, PVOID);
    pAddVeh add = (pAddVeh)GetProcAddress(ntd, "RtlAddVectoredExceptionHandler");
    if (!add) { g_shm->err = 1; return 0; }
    g_veh = add(1, (PVOID)DrVeh);
    if (!g_veh) { g_shm->err = 2; return 0; }
    g_shm->veh_token = (unsigned long long)(ULONG_PTR)g_veh;
    g_shm->stage = 2;
    return 1;
}

// Inicializacao com vista JA' MAPEADA no alvo pelo controlador (NtMapViewOfSection).
// Necessario porque o cliente roda em IL menor: OpenFileMapping de um objeto criado por processo
// elevado falha por politica de integridade (medido: stage ficava 0 e a DLL carregava).
extern "C" __declspec(dllexport) unsigned long long DrHandlerInitAt(void* shm_view) {
    if (g_veh) return 1;
    if (!shm_view) return 0;
    g_shm = (DrShm*)shm_view;
    g_shm->stage = 1;
    HMODULE ntd = GetModuleHandleA("ntdll.dll");
    typedef PVOID (NTAPI* pAddVeh)(ULONG, PVOID);
    pAddVeh add = (pAddVeh)GetProcAddress(ntd, "RtlAddVectoredExceptionHandler");
    if (!add) { g_shm->err = 1; return 0; }
    g_veh = add(1, (PVOID)DrVeh);
    if (!g_veh) { g_shm->err = 2; return 0; }
    g_shm->veh_token = (unsigned long long)(ULONG_PTR)g_veh;
    g_shm->stage = 2;
    return 1;
}

extern "C" __declspec(dllexport) unsigned long long DrHandlerHits() {
    return g_shm ? g_shm->hits : 0;
}

BOOL APIENTRY DllMain(HMODULE, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        // trabalho minimo em DllMain: so' mapear a secao e registrar o VEH
        DrHandlerInit();
    }
    return TRUE;
}