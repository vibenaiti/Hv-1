// lua_candidate_validator.cpp — chamada remota com GUARDA DE FALHAS + validacao de candidato.
//
// Por que a guarda e' obrigatoria: a diretiva manda chamar cada um dos 13 candidatos com
// (RCX=L, RDX=ptr, R8=0) e olhar RAX. Isso NAO e' seguro por construcao:
//   - lua_pcall(lua_State*, int nargs, int nresults, int errfunc) recebe INTEIROS em rdx/r8/r9,
//     nao ponteiros. Passar um ponteiro como nargs faz api_checknelems falhar -> luaG_runerror ->
//     luaD_throw -> longjmp sem errorJmp na thread -> processo morre;
//   - os outros 12 candidatos tem assinaturas diferentes (resume, closeprotected, parser): chamar
//     com argumentos de pcall e' uma chamada invalida que pode desreferenciar lixo.
// Entao: (1) o probe usa a assinatura REAL de pcall com um valor valido na pilha (typeof(game)),
// (2) toda chamada roda com uma guarda VEH armada que devolve o controle se houver excecao em
// qualquer ponto ABAIXO da nossa pilha, (3) a pilha do Lua e' restaurada em todos os caminhos.
#include "lua_candidate_validator.h"
#include "tobject_mapper.h"
#include "state_calibrator.h"
#include "hde64.h"
#include <tlhelp32.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// offsets do lua_State medidos (ver rbx_offsets_luau.h) e do CONTEXT x64
#define L_TOP       0x68
#define L_STACKLIM  0x50

// ---- bloco de dados do motor (dp) ----
#define DP_HITS     0x00
#define DP_RAX      0x08
#define DP_FN       0x10
#define DP_A1       0x18
#define DP_A2       0x20
#define DP_A3       0x28
#define DP_A4       0x30
#define DP_FAULT    0x38
#define DP_SAVEDRSP 0x40
#define DP_ARMED    0x48
#define DP_GLO      0x50
#define DP_GHI      0x58
#define DP_RECOV    0x60
#define DP_VEH      0x70
#define DP_A5       0x78
#define DP_A6       0x80
#define DP_EXCODE   0x88
#define DP_EXRIP    0x90
#define DP_EXRCX    0x98
#define DP_EXRDX    0xA0
#define DP_EXR8     0xA8
#define DP_EXR9     0xB0
#define DP_EXADDR   0xB8   // ExceptionInformation[1] (endereco inacessivel)
#define DP_EXNPAR   0xC0   // NumberParameters
#define DP_EXRAX    0xC8
#define DP_EXRBX    0xD0
#define DP_EXRSI    0xD8
#define DP_EXRDI    0xE0
#define DP_EXRBP    0xE8

// ---- offsets dentro da pagina de codigo ----
#define CO_TRAMP    0x000
#define CO_DETOUR   0x100
#define CO_GUARD    0x300

struct Emitter {
    unsigned char b[1024];
    int n;
    Emitter() : n(0) {}
    void u8(unsigned v) { b[n++] = (unsigned char)v; }
    void u32(unsigned v) { memcpy(b + n, &v, 4); n += 4; }
    void u64(unsigned long long v) { memcpy(b + n, &v, 8); n += 8; }
    void rax(unsigned long long v) { u8(0x48); u8(0xB8); u64(v); }
    void rcx(unsigned long long v) { u8(0x48); u8(0xB9); u64(v); }
    void rdx(unsigned long long v) { u8(0x48); u8(0xBA); u64(v); }
    void r9v(unsigned long long v) { u8(0x49); u8(0xB9); u64(v); }
};

static int rcm_modrange(DWORD pid, const char* name, unsigned long long* lo, unsigned long long* hi) {
    HANDLE ms = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
    if (ms == INVALID_HANDLE_VALUE) return 0;
    MODULEENTRY32 me; memset(&me, 0, sizeof(me)); me.dwSize = sizeof(me);
    int found = 0;
    if (Module32First(ms, &me)) do {
        if (!_stricmp(me.szModule, name)) {
            *lo = (unsigned long long)(ULONG_PTR)me.modBaseAddr;
            *hi = *lo + me.modBaseSize;
            found = 1; break;
        }
    } while (Module32Next(ms, &me));
    CloseHandle(ms);
    return found;
}

struct Pump { volatile long* stop; DWORD pid; unsigned long long posts; };
static DWORD WINAPI rcm_pump(LPVOID lp) {
    Pump* a = (Pump*)lp;
    while (!*a->stop) {
        EnumWindows([](HWND hw, LPARAM l) -> BOOL {
            Pump* a = (Pump*)l; DWORD op = 0;
            GetWindowThreadProcessId(hw, &op);
            if (op == a->pid) {
                for (int i = 0; i < 8 && !*a->stop; i++) { PostMessageA(hw, WM_NULL, 0, 0); a->posts++; Sleep(5); }
            }
            return TRUE;
        }, (LPARAM)a);
        Sleep(5);
    }
    return 0;
}

// Emite a guarda VEH. Entrada rcx = EXCEPTION_POINTERS*. Aceita QUALQUER excecao 0xC00000xx
// (menos stack overflow) enquanto ARMED==1 e o RSP do contexto estiver na janela abaixo do nosso
// RSP salvo -- ou seja: a excecao aconteceu DENTRO da chamada que nos armamos, mesmo que o RIP
// esteja na imagem do cliente (o candidato errado morre dentro do callee, nao no nosso stub).
static void emit_guard(Emitter* e, unsigned long long dp) {
    int fix[8]; int nf = 0;
    auto J = [&](int c1, int c2) { e->u8(c1); e->u8(c2); int at = e->n; e->u32(0); fix[nf] = at; return nf++; };
    auto BIND = [&](int id) { int rel = e->n - (fix[id] + 4); memcpy(e->b + fix[id], &rel, 4); };
    e->u8(0x49); e->u8(0x89); e->u8(0xCB);                       // mov r11,rcx  (guarda o EXCEPTION_POINTERS*)
    e->u8(0x48); e->u8(0x8B); e->u8(0x01);                       // mov rax,[rcx]  ExceptionRecord
    e->u8(0x8B); e->u8(0x10);                                    // mov edx,[rax]  ExceptionCode
    e->u8(0x41); e->u8(0x89); e->u8(0xD0);                       // mov r8d,edx
    e->u8(0x41); e->u8(0x81); e->u8(0xE0); e->u32(0xFFFF0000);   // and r8d,0xFFFF0000
    e->u8(0x41); e->u8(0x81); e->u8(0xF8); e->u32(0xC0000000);   // cmp r8d,0xC0000000
    int j1 = J(0x0F, 0x85);                                      // jne .search
    e->u8(0x81); e->u8(0xFA); e->u32(0xC00000FD);                // cmp edx,STATUS_STACK_OVERFLOW
    int j2 = J(0x0F, 0x84);                                      // je .search
    e->r9v(dp);                                                  // mov r9,dp
    e->u8(0x49); e->u8(0x83); e->u8(0x79); e->u8(DP_ARMED); e->u8(1); // cmp qword [r9+ARMED],1
    int j3 = J(0x0F, 0x85);                                      // jne .search
    e->u8(0x4C); e->u8(0x8B); e->u8(0x41); e->u8(0x08);          // mov r8,[rcx+8] ContextRecord
    e->u8(0x4D); e->u8(0x8B); e->u8(0x90); e->u32(0x98);         // mov r10,[r8+0x98] Rsp
    e->u8(0x49); e->u8(0x8B); e->u8(0x41); e->u8(DP_SAVEDRSP);   // mov rax,[r9+SAVEDRSP]
    e->u8(0x49); e->u8(0x39); e->u8(0xC2);                       // cmp r10,rax  (Rsp > saved?)
    int j4 = J(0x0F, 0x87);                                      // ja .search
    e->u8(0x48); e->u8(0x89); e->u8(0xC1);                       // mov rcx,rax
    e->u8(0x48); e->u8(0x81); e->u8(0xE9); e->u32(0x00080000);   // sub rcx,0x80000 (512 KB)
    e->u8(0x49); e->u8(0x39); e->u8(0xCA);                       // cmp r10,rcx
    int j5 = J(0x0F, 0x82);                                      // jb .search
    e->u8(0x49); e->u8(0xC7); e->u8(0x41); e->u8(DP_FAULT);
    e->u32(1);                                                   // mov qword [r9+FAULT],1
    e->u8(0x49); e->u8(0x89); e->u8(0x91); e->u32(DP_EXCODE);    // mov [r9+EXCODE],rdx (ExceptionCode)
    // rcx JÁ foi reaproveitado no teste de janela de RSP, então recarrega o ExceptionRecord a
    // partir do r11 (guardado na entrada). Ler [rax+0x28] com rax==saved_rsp dava addr=0 sempre.
    e->u8(0x49); e->u8(0x8B); e->u8(0x03);                       // mov rax,[r11]  ExceptionRecord
    e->u8(0x4C); e->u8(0x8B); e->u8(0x50); e->u8(0x28);          // mov r10,[rax+0x28] info[1]
    e->u8(0x4D); e->u8(0x89); e->u8(0x91); e->u32(DP_EXADDR);    // mov [r9+EXADDR],r10
    e->u8(0x4C); e->u8(0x8B); e->u8(0x50); e->u8(0x18);          // mov r10,[rax+0x18] NumberParameters
    e->u8(0x4D); e->u8(0x89); e->u8(0x91); e->u32(DP_EXNPAR);
    // Os demais GPRs: com eles o isolador calcula o endereço a partir da própria instrução quando
    // o sistema não preenche ExceptionInformation (medido: veio NumberParameters=0 e info[1]=-1).
    const unsigned int ctx[5] = { 0x78, 0x90, 0xA8, 0xB0, 0xA0 };   // Rax,Rbx,Rsi,Rdi,Rbp
    const unsigned int dpo[5] = { DP_EXRAX, DP_EXRBX, DP_EXRSI, DP_EXRDI, DP_EXRBP };
    for (int k = 0; k < 5; k++) {
        e->u8(0x4D); e->u8(0x8B); e->u8(0x90); e->u32(ctx[k]);    // mov r10,[r8+ctx]
        e->u8(0x4D); e->u8(0x89); e->u8(0x91); e->u32(dpo[k]);    // mov [r9+dpo],r10
    }
    e->u8(0x4D); e->u8(0x8B); e->u8(0x90); e->u32(0xF8);         // mov r10,[r8+0xF8] Rip
    e->u8(0x4D); e->u8(0x89); e->u8(0x91); e->u32(DP_EXRIP);     // mov [r9+EXRIP],r10
    // registros no instante da falha: sem eles o isolador não sabe QUAL base estourou
    e->u8(0x4D); e->u8(0x8B); e->u8(0x90); e->u32(0x80);         // mov r10,[r8+0x80] Rcx
    e->u8(0x4D); e->u8(0x89); e->u8(0x91); e->u32(DP_EXRCX);
    e->u8(0x4D); e->u8(0x8B); e->u8(0x90); e->u32(0x88);         // mov r10,[r8+0x88] Rdx
    e->u8(0x4D); e->u8(0x89); e->u8(0x91); e->u32(DP_EXRDX);
    e->u8(0x4D); e->u8(0x8B); e->u8(0x90); e->u32(0xB8);         // mov r10,[r8+0xB8] R8
    e->u8(0x4D); e->u8(0x89); e->u8(0x91); e->u32(DP_EXR8);
    e->u8(0x4D); e->u8(0x8B); e->u8(0x90); e->u32(0xC0);         // mov r10,[r8+0xC0] R9
    e->u8(0x4D); e->u8(0x89); e->u8(0x91); e->u32(DP_EXR9);
    e->u8(0x49); e->u8(0x8B); e->u8(0x41); e->u8(DP_RECOV);      // mov rax,[r9+RECOV]
    e->u8(0x49); e->u8(0x89); e->u8(0x80); e->u32(0xF8);         // mov [r8+0xF8],rax  Rip
    e->u8(0x49); e->u8(0x8B); e->u8(0x41); e->u8(DP_SAVEDRSP);   // mov rax,[r9+SAVEDRSP]
    e->u8(0x49); e->u8(0x89); e->u8(0x80); e->u32(0x98);         // mov [r8+0x98],rax  Rsp
    e->u8(0xB8); e->u32(0xFFFFFFFF);                             // mov eax,-1 CONTINUE_EXECUTION
    e->u8(0xC3);                                                 // ret
    BIND(j1); BIND(j2); BIND(j3); BIND(j4); BIND(j5);            // .search:
    e->u8(0x31); e->u8(0xC0);                                    // xor eax,eax CONTINUE_SEARCH
    e->u8(0xC3);
}

// Emite o detour: registra a guarda uma vez, e executa NO MAXIMO uma chamada armada.
// A funcao alvo vem do bloco de dados (DP_FN) -> um unico hook serve para todos os candidatos.
static void emit_detour(Emitter* e, unsigned long long dp, unsigned long long guard_va,
                        unsigned long long regveh_va, unsigned long long tramp_va,
                        unsigned long long recover_va) {
    int fix[8]; int nf = 0;
    auto J = [&](int c1, int c2) { e->u8(c1); e->u8(c2); int at = e->n; e->u32(0); fix[nf] = at; return nf++; };
    auto BIND = [&](int id) { int rel = e->n - (fix[id] + 4); memcpy(e->b + fix[id], &rel, 4); };
    e->u8(0x9C);                                                  // pushfq
    e->u8(0x50); e->u8(0x51); e->u8(0x52);                        // push rax rcx rdx
    e->u8(0x41); e->u8(0x50); e->u8(0x41); e->u8(0x51);           // push r8 r9
    e->rax(dp);                                                   // mov rax,dp
    e->u8(0x48); e->u8(0x83); e->u8(0x78); e->u8(DP_VEH); e->u8(0);  // cmp qword [rax+VEH],0
    int jv = J(0x0F, 0x85);                                       // jne .haveveh
    e->u8(0x48); e->u8(0xC7); e->u8(0x40); e->u8(DP_VEH); e->u32(1); // mov qword [rax+VEH],1
    e->u8(0x48); e->u8(0xC7); e->u8(0xC1); e->u32(1);             // mov rcx,1  (First)
    e->rdx(guard_va);                                             // mov rdx,guard
    e->u8(0x49); e->u8(0xBB); e->u64(regveh_va);                  // mov r11,RtlAddVectored...
    e->u8(0x48); e->u8(0x83); e->u8(0xEC); e->u8(0x28);           // sub rsp,0x28
    e->u8(0x41); e->u8(0xFF); e->u8(0xD3);                        // call r11
    e->u8(0x48); e->u8(0x83); e->u8(0xC4); e->u8(0x28);           // add rsp,0x28
    BIND(jv);
    e->rax(dp);
    e->u8(0x48); e->u8(0x83); e->u8(0x78); e->u8(DP_FN); e->u8(0);   // cmp qword [rax+FN],0
    int jd = J(0x0F, 0x84);                                       // je .done
    e->u8(0x48); e->u8(0x8B); e->u8(0x48); e->u8(DP_A1);          // mov rcx,[rax+A1]
    e->u8(0x48); e->u8(0x8B); e->u8(0x50); e->u8(DP_A2);          // mov rdx,[rax+A2]
    e->u8(0x4C); e->u8(0x8B); e->u8(0x40); e->u8(DP_A3);          // mov r8,[rax+A3]
    e->u8(0x4C); e->u8(0x8B); e->u8(0x48); e->u8(DP_A4);          // mov r9,[rax+A4]
    e->u8(0x48); e->u8(0xC7); e->u8(0x40); e->u8(DP_ARMED); e->u32(1); // arm
    // FRAME 0x28 (4 args). O experimento de 6 args (5o/6o na pilha, para lua_pcallk ctx/k) foi
    // REVERTIDO: com ele, uma chamada trivial (soma4) passou a dar AV 0xC0000005 com Rip dentro
    // deste detour (detour+0x89) no selftest de controle. Sem o experimento, 4/4 PASS.
    e->u8(0x48); e->u8(0x83); e->u8(0xEC); e->u8(0x28);           // sub rsp,0x28
    e->u8(0x48); e->u8(0x89); e->u8(0x60); e->u8(DP_SAVEDRSP);    // mov [rax+SAVEDRSP],rsp
    e->u8(0xFF); e->u8(0x50); e->u8(DP_FN);                       // call qword [rax+FN]
    // --- recover_va aponta AQUI (o guarda devolve Rsp = SAVEDRSP e Rip = este ponto) ---
    e->u8(0x48); e->u8(0x83); e->u8(0xC4); e->u8(0x28);           // add rsp,0x28
    e->rdx(dp);
    e->u8(0x48); e->u8(0x89); e->u8(0x42); e->u8(DP_RAX);         // mov [rdx+RAX],rax
    e->u8(0x48); e->u8(0xFF); e->u8(0x02);                        // inc qword [rdx+HITS]
    e->u8(0x48); e->u8(0xC7); e->u8(0x42); e->u8(DP_ARMED); e->u32(0);
    e->u8(0x48); e->u8(0xC7); e->u8(0x42); e->u8(DP_FN); e->u32(0);
    BIND(jd);                                                     // .done:
    e->u8(0x41); e->u8(0x59); e->u8(0x41); e->u8(0x58);           // pop r9 r8
    e->u8(0x5A); e->u8(0x59); e->u8(0x58);                        // pop rdx rcx rax
    e->u8(0x9D);                                                  // popfq
    e->rax(tramp_va); e->u8(0xFF); e->u8(0xE0);                   // jmp tramp
    (void)recover_va;
}

int rcm_open(RcEngine* e, DWORD pid, const char* modname) {
    memset(e, 0, sizeof(*e));
    e->pid = pid;
    if (!rcm_modrange(pid, modname, &e->base, &e->bend)) { printf("RCM=FAIL modulo\n"); return 0; }
    e->hp = OpenProcess(PROCESS_ALL_ACCESS, FALSE, pid);
    if (!e->hp) { printf("RCM=FAIL OpenProcess err=%lu\n", GetLastError()); return 0; }

    unsigned long long ulo = 0, uhi = 0, nlo = 0, nhi = 0;
    if (!rcm_modrange(pid, "user32.dll", &ulo, &uhi)) { printf("RCM=FAIL user32\n"); return 0; }
    if (!rcm_modrange(pid, "ntdll.dll", &nlo, &nhi)) { printf("RCM=FAIL ntdll\n"); return 0; }
    HMODULE hloc = LoadLibraryA("user32.dll");
    unsigned long long u_rva = (unsigned long long)((ULONG_PTR)GetProcAddress(hloc, "PeekMessageW") - (ULONG_PTR)hloc);
    HMODULE nloc = GetModuleHandleA("ntdll.dll");
    unsigned long long rv_rva = (unsigned long long)((ULONG_PTR)GetProcAddress(nloc, "RtlAddVectoredExceptionHandler") - (ULONG_PTR)nloc);
    e->hook_va = ulo + u_rva;

    SIZE_T rd = 0;
    if (!ReadProcessMemory(e->hp, (void*)(ULONG_PTR)e->hook_va, e->orig, 32, &rd)) { printf("RCM=FAIL rpm prologo\n"); return 0; }
    e->stolen = 0;
    for (int i = 0; i < 12 && e->stolen < 14; i++) {
        hde64s hs; memset(&hs, 0, sizeof(hs));
        unsigned int len = hde64_disasm(e->orig + e->stolen, &hs);
        if (!len || (hs.flags & F_ERROR)) { printf("RCM=FAIL hde64\n"); return 0; }
        if ((hs.flags & F_DISP32) && (hs.modrm & 0xC7) == 0x05) { printf("RCM=FAIL prologo rip-rel\n"); return 0; }
        e->stolen += (int)len;
    }
    unsigned char* dp = (unsigned char*)VirtualAllocEx(e->hp, NULL, 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    unsigned char* code = (unsigned char*)VirtualAllocEx(e->hp, NULL, 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!dp || !code) { printf("RCM=FAIL valloc err=%lu\n", GetLastError()); return 0; }
    e->dp = (unsigned long long)(ULONG_PTR)dp;
    e->code = (unsigned long long)(ULONG_PTR)code;
    unsigned long long tramp_va = e->code + CO_TRAMP, detour_va = e->code + CO_DETOUR, guard_va = e->code + CO_GUARD;
    SIZE_T bw = 0;

    // guarda primeiro (para saber recover_va = detour + offset do add rsp apos o call)
    Emitter g; emit_guard(&g, e->dp);

    Emitter t; memcpy(t.b, e->orig, e->stolen); t.n = e->stolen;
    t.u8(0xFF); t.u8(0x25); t.u32(0); t.u64(e->hook_va + e->stolen);

    // o recover precisa do endereco absoluto de "add rsp,0x28" apos o call -> emitimos duas vezes:
    // uma para medir o offset, outra com o valor certo.
    Emitter d0; emit_detour(&d0, e->dp, guard_va, nlo + rv_rva, tramp_va, 0);
    // localiza a instrucao `add rsp,0x28` (48 83 C4 28) imediatamente apos `call [rax+FN]` (FF 50 10)
    unsigned long long recover_va = 0;
    for (int i = 0; i + 4 <= d0.n; i++)
        if (d0.b[i] == 0xFF && d0.b[i + 1] == 0x50 && d0.b[i + 2] == DP_FN) { recover_va = detour_va + i + 3; break; }
    if (!recover_va) { printf("RCM=FAIL recover nao localizado\n"); return 0; }
    {   // GLO/GHI/recover no bloco de dados
        unsigned long long glo = e->code, ghi = e->code + 0x1000;
        WriteProcessMemory(e->hp, (void*)(ULONG_PTR)(e->dp + DP_GLO), &glo, 8, &bw);
        WriteProcessMemory(e->hp, (void*)(ULONG_PTR)(e->dp + DP_GHI), &ghi, 8, &bw);
        WriteProcessMemory(e->hp, (void*)(ULONG_PTR)(e->dp + DP_RECOV), &recover_va, 8, &bw);
    }
    printf("MEASURE rcm: dp=0x%llX code=0x%llX detour=0x%llX guard=0x%llX recover=0x%llX guard_bytes=%d\n",
           e->dp, e->code, detour_va, guard_va, recover_va, g.n);
    {   // dump do detour: sem isto, um erro de encoding vira "fault" e a causa fica invisivel
        printf("MEASURE rcm: detour bytes=");
        for (int i = 0; i < d0.n; i++) printf("%02X", d0.b[i]);
        printf("\n");
    }

    Emitter d; emit_detour(&d, e->dp, guard_va, nlo + rv_rva, tramp_va, recover_va);
    if (!WriteProcessMemory(e->hp, (void*)(ULONG_PTR)tramp_va, t.b, t.n, &bw)) { printf("RCM=FAIL wpm tramp\n"); return 0; }
    if (!WriteProcessMemory(e->hp, (void*)(ULONG_PTR)detour_va, d.b, d.n, &bw)) { printf("RCM=FAIL wpm detour\n"); return 0; }
    if (!WriteProcessMemory(e->hp, (void*)(ULONG_PTR)guard_va, g.b, g.n, &bw)) { printf("RCM=FAIL wpm guard\n"); return 0; }

    unsigned char patch[14] = { 0xFF, 0x25, 0, 0, 0, 0 };
    memcpy(patch + 6, &detour_va, 8);
    DWORD oldp = 0;
    if (!VirtualProtectEx(e->hp, (void*)(ULONG_PTR)e->hook_va, 16, PAGE_EXECUTE_READWRITE, &oldp)) {
        printf("RCM=FAIL vprotect err=%lu\n", GetLastError()); return 0;
    }
    WriteProcessMemory(e->hp, (void*)(ULONG_PTR)e->hook_va, patch, 14, &bw);
    VirtualProtectEx(e->hp, (void*)(ULONG_PTR)e->hook_va, 0x10, oldp, &oldp);
    {   // ctx=0 e k=NULL: lua_pcallk de Roblox recebe 6 args; k=NULL faz o caminho de continuacao
        // ser ignorado, entao a MESMA chamada serve para lua_pcall (4) e pcallk (6).
        unsigned long long z2[2] = { 0, 0 };
        WriteProcessMemory(e->hp, (void*)(ULONG_PTR)(e->dp + DP_A5), z2, 16, &bw);
    }
    e->opened = 1;
    printf("MEASURE rcm: hook instalado rva=0x%llX stolen=%d detour_bytes=%d (frame 0x28, 4 args)\n",
           u_rva, e->stolen, d.n);
    return 1;
}

void rcm_close(RcEngine* e) {
    if (!e->opened) return;
    // desarma e retira o hook: um hook vazado travava a execucao seguinte (defeito ja' medido)
    unsigned long long zero = 0; SIZE_T bw = 0;
    WriteProcessMemory(e->hp, (void*)(ULONG_PTR)(e->dp + DP_FN), &zero, 8, &bw);
    DWORD oldp = 0;
    if (VirtualProtectEx(e->hp, (void*)(ULONG_PTR)e->hook_va, 16, PAGE_EXECUTE_READWRITE, &oldp)) {
        WriteProcessMemory(e->hp, (void*)(ULONG_PTR)e->hook_va, e->orig, e->stolen, &bw);
        VirtualProtectEx(e->hp, (void*)(ULONG_PTR)e->hook_va, 16, oldp, &oldp);
    }
    if (e->hp) CloseHandle(e->hp);
    e->opened = 0;
}

static int rpm_u64(HANDLE hp, unsigned long long va, unsigned long long* v) {
    SIZE_T g = 0;
    return ReadProcessMemory(hp, (void*)(ULONG_PTR)va, v, 8, &g) && g == 8;
}

int rcm_call(RcEngine* e, unsigned long long fn, unsigned long long a1, unsigned long long a2,
             unsigned long long a3, unsigned long long a4, RcResult* out, int timeout_ms) {
    memset(out, 0, sizeof(*out));
    unsigned long long t0 = GetTickCount64(), hits0 = 0;
    rpm_u64(e->hp, e->dp + DP_HITS, &hits0);
    unsigned long long f[4] = { a1, a2, a3, a4 };
    SIZE_T bw = 0;
    // zera fault e arma a funcao: o detour roda UMA vez e limpa FN sozinho
    unsigned long long zero = 0;
    WriteProcessMemory(e->hp, (void*)(ULONG_PTR)(e->dp + DP_FAULT), &zero, 8, &bw);
    WriteProcessMemory(e->hp, (void*)(ULONG_PTR)(e->dp + DP_A1), f, 32, &bw);
    WriteProcessMemory(e->hp, (void*)(ULONG_PTR)(e->dp + DP_FN), &fn, 8, &bw);

    volatile long stop = 0;
    Pump pa = { &stop, e->pid, 0 };
    HANDLE th = CreateThread(NULL, 0, rcm_pump, &pa, 0, NULL);
    int hit = 0;
    while (GetTickCount64() - t0 < (unsigned long long)timeout_ms) {
        unsigned long long h = 0;
        if (rpm_u64(e->hp, e->dp + DP_HITS, &h) && h != hits0) { hit = 1; break; }
        if (WaitForSingleObject(e->hp, 0) == WAIT_OBJECT_0) break;
        Sleep(2);
    }
    stop = 1; if (th) { WaitForSingleObject(th, 1000); CloseHandle(th); }
    if (!hit) { WriteProcessMemory(e->hp, (void*)(ULONG_PTR)(e->dp + DP_FN), &zero, 8, &bw); }
    unsigned long long rx = 0, fl = 0, ec = 0, er = 0, e1 = 0, e2 = 0, e3 = 0, e4 = 0;
    rpm_u64(e->hp, e->dp + DP_EXRCX, &e1);
    rpm_u64(e->hp, e->dp + DP_EXRDX, &e2);
    rpm_u64(e->hp, e->dp + DP_EXR8, &e3);
    rpm_u64(e->hp, e->dp + DP_EXR9, &e4);
    out->ex_rcx = e1; out->ex_rdx = e2; out->ex_r8 = e3; out->ex_r9 = e4;
    rpm_u64(e->hp, e->dp + DP_EXADDR, &out->ex_addr);
    rpm_u64(e->hp, e->dp + DP_EXNPAR, &out->ex_nparams);
    rpm_u64(e->hp, e->dp + DP_EXRAX, &out->ex_rax);
    rpm_u64(e->hp, e->dp + DP_EXRBX, &out->ex_rbx);
    rpm_u64(e->hp, e->dp + DP_EXRSI, &out->ex_rsi);
    rpm_u64(e->hp, e->dp + DP_EXRDI, &out->ex_rdi);
    rpm_u64(e->hp, e->dp + DP_EXRBP, &out->ex_rbp);
    rpm_u64(e->hp, e->dp + DP_RAX, &rx);
    rpm_u64(e->hp, e->dp + DP_FAULT, &fl);
    rpm_u64(e->hp, e->dp + DP_EXCODE, &ec);
    rpm_u64(e->hp, e->dp + DP_EXRIP, &er);
    out->ex_code = ec; out->ex_rip = er;
    out->hits = hit;
    out->faulted = (int)fl;
    /* ex_code/ex_rip ja' copiados acima */
    out->rax = rx;
    out->elapsed_ms = GetTickCount64() - t0;
    return hit;
}

// ---- validacao ----
// Probe: typeof(game). Uma chamada pcall-valida precisa de 1 argumento na pilha e devolve 1
// resultado. Se o candidato for mesmo lua_pcall: empilha typeof+game, chama, rax==0 e o TValue do
// resultado e' a string "Instance". Qualquer outro desfecho (rax != 0, excecao, retorno nao-string)
// => candidato INVALIDO. Nada e' inferido por prologue.
static int cv_push_pair(HANDLE hp, unsigned long long L, unsigned long long tv_fn,
                        unsigned long long tv_arg, unsigned long long* saved_top) {
    unsigned long long top = 0;
    if (!rpm_u64(hp, L + L_TOP, &top) || !top) return 0;
    *saved_top = top;
    unsigned char fn16[16], arg16[16];
    SIZE_T g = 0;
    if (!ReadProcessMemory(hp, (void*)(ULONG_PTR)tv_fn, fn16, 16, &g) || g != 16) return 0;
    if (!ReadProcessMemory(hp, (void*)(ULONG_PTR)tv_arg, arg16, 16, &g) || g != 16) return 0;
    SIZE_T bw = 0;
    if (!WriteProcessMemory(hp, (void*)(ULONG_PTR)top, fn16, 16, &bw)) return 0;
    if (!WriteProcessMemory(hp, (void*)(ULONG_PTR)(top + 16), arg16, 16, &bw)) return 0;
    top += 32;
    if (!WriteProcessMemory(hp, (void*)(ULONG_PTR)(L + L_TOP), &top, 8, &bw)) return 0;
    return 1;
}

static void cv_pop(HANDLE hp, unsigned long long L, unsigned long long saved_top) {
    SIZE_T bw = 0;
    WriteProcessMemory(hp, (void*)(ULONG_PTR)(L + L_TOP), &saved_top, 8, &bw);
}

// le TValue string no endereco e copia ate' 63 bytes
static int cv_read_string(HANDLE hp, unsigned long long tv, char* out, size_t cap) {
    unsigned char b[16];
    SIZE_T g = 0;
    if (!ReadProcessMemory(hp, (void*)(ULONG_PTR)tv, b, 16, &g) || g != 16) return 0;
    int tt = 0; unsigned long long p = 0;
    memcpy(&p, b, 8); memcpy(&tt, b + 0x0C, 4);
    if (tt != 5 || !p) return 0;
    unsigned int len = 0;
    if (!ReadProcessMemory(hp, (void*)(ULONG_PTR)(p + 0x14), &len, 4, &g) || g != 4) return 0;
    if (len >= cap) len = (unsigned int)cap - 1;
    if (!ReadProcessMemory(hp, (void*)(ULONG_PTR)(p + 0x18), out, len, &g) || g != len) return 0;
    out[len] = 0;
    return 1;
}

int cv_validate_ex(RcEngine* e, const XsReport* xs, unsigned long long L, unsigned long long gt,
                   unsigned long long game_obj, const unsigned long long* only, int n_only,
                   CvReport* out);
int cv_validate(RcEngine* e, const XsReport* xs, unsigned long long L, unsigned long long gt,
                unsigned long long game_obj, CvReport* out) {
    return cv_validate_ex(e, xs, L, gt, game_obj, NULL, 0, out);
}
int cv_validate_ex(RcEngine* e, const XsReport* xs, unsigned long long L, unsigned long long gt,
                   unsigned long long game_obj, const unsigned long long* only, int n_only,
                   CvReport* out) {
    return cv_validate_mod(e, xs, "RobloxPlayerBeta.exe", L, gt, game_obj, only, n_only, out);
}

// Diagnostico: cada sonda registra rax, codigo de excecao, L, top antes/depois, e os 16 bytes crus
// do TValue de retorno. Foi assim que "fault=1" parou de ser caixa-preta (ver docs/P1.4 §8).
int cv_validate_mod(RcEngine* e, const XsReport* xs, const char* module, unsigned long long L,
                    unsigned long long gt, unsigned long long game_obj,
                    const unsigned long long* only, int n_only, CvReport* out) {
    if (!out) return 0;
    memset(out, 0, sizeof(*out));
    unsigned long long t0 = GetTickCount64();
    unsigned long long tv_typeof = 0, fnv = 0; int ftt = 0;
    unsigned long long tv_game = 0, gv = 0; int gtt = 0;
    if (!tobject_find_global(e->pid, module, gt, "typeof", &tv_typeof, &fnv, &ftt)) {
        snprintf(out->probes[0].note, sizeof(out->probes[0].note), "FAIL global 'typeof' ausente");
        printf("MEASURE cv: global 'typeof' NAO encontrado em gt=0x%llX (modulo %s)\n", gt, module);
        return 0;
    }
    if (!tobject_find_global(e->pid, module, gt, "game", &tv_game, &gv, &gtt)) {
        printf("MEASURE cv: global 'game' NAO encontrado\n");
        return 0;
    }
    printf("MEASURE cv: L=0x%llX gt=0x%llX | sonda typeof tt=%d (TValue 0x%llX) | game: TValue 0x%llX valor 0x%llX tt=%d\n",
           L, gt, ftt, tv_typeof, tv_game, gv, gtt);

    // ---- CALIBRAÇÃO (antes de qualquer chamada): todo campo por leitura, nada chutado
    ScReport sc; memset(&sc, 0, sizeof(sc));
    int sc_ok = sc_validate(e->hp, L, &sc);
    if (sc_ok) {
        sc_validate_sample_tstring(e->pid, module, gt, &sc);
        if (sc.tstring_ok == 0) sc_ok = 0;   // TString inválido também barra a chamada
    }
    printf("MEASURE cal: lua_state=%s gt=%s tstring=%s L=0x%llX tt=%u top=0x%llX gt=0x%llX tt=%u "
           "lsizenode=%u nos=%llu node=0x%llX %s %llu ms%s%s\n",
           sc.lua_state_ok ? "VALID" : "INVALID", sc.gt_ok ? "VALID" : "INVALID",
           sc.tstring_ok == 1 ? "VALID" : (sc.tstring_ok == 0 ? "INVALID" : "N/A"),
           sc.L, sc.tt_byte, sc.top, sc.gt, sc.gt_tt, sc.lsizenode, sc.node_count, sc.node,
           sc.reason[0] ? sc.reason : "ok", sc.ms,
           sc.tstring_info[0] ? " | " : "", sc.tstring_info);
    out->cal_lua_state_ok = sc.lua_state_ok;
    out->cal_gt_ok = sc.gt_ok;
    out->cal_tstring_ok = sc.tstring_ok;
    out->cal_ms = sc.ms;
    snprintf(out->cal_reason, sizeof(out->cal_reason), "%s", sc.reason);
    out->cal_top = sc.top;
    if (!sc_ok) {
        printf("MEASURE cv: estado INVALIDO (%s) -> nenhuma chamada sera feita\n", sc.reason);
        out->total_ms = GetTickCount64() - t0;
        return 0;
    }

    // Lista de trabalho.
    //   - sem `only`: os nos do scanner, ordem por score desc (camada de API primeiro). Medido:
    //     sondar em ordem de endereco gastou a unica chamada util no candidato mais improvavel.
    //   - com `only`: EXATAMENTE os RVAs pedidos, inclusive os que o scanner nao listou nesta
    //     execucao (o conjunto de paginas legiveis muda entre rodadas -- um RVA pedido era
    //     silenciosamente descartado e a rodada saia com "candidatos=0").
    XsNode work[RCM_MAX_CAND]; int nord = 0;
    if (only && n_only) {
        for (int q = 0; q < n_only && nord < RCM_MAX_CAND; q++) {
            memset(&work[nord], 0, sizeof(XsNode));
            work[nord].func_rva = only[q];
            for (int k = 0; k < xs->nodes; k++)
                if (xs->list[k].func_rva == only[q]) { work[nord] = xs->list[k]; break; }
            nord++;
        }
    } else {
        for (int i = 0; i < xs->nodes && i < RCM_MAX_CAND; i++) work[nord++] = xs->list[i];
        for (int a = 0; a < nord; a++)
            for (int b = a + 1; b < nord; b++)
                if (work[b].score > work[a].score) { XsNode t = work[a]; work[a] = work[b]; work[b] = t; }
    }

    for (int oi = 0; oi < nord; oi++) {
        int i = oi;
        const XsNode* n = &work[i];
        CvProbe* p = &out->probes[out->n_cand];
        memset(p, 0, sizeof(*p));
        p->rva = n->func_rva;
        p->va = e->base + n->func_rva;
        p->score = n->score;
        // gate RELAXADO (pedido): chama rawrun + prologue com sub rsp. Medimos a faixa da .text
        // inteira; a faixa 38-40 MB da diretiva e' contada em separado porque nela caem 0 dos 13.
        if (n->func_rva >= 0x2600000ULL && n->func_rva < 0x2800000ULL) out->range_only_38_40mb++;
        out->n_cand++;

        unsigned long long saved_top = 0;
        p->gt = gt;
        if (!cv_push_pair(e->hp, L, tv_typeof, tv_game, &saved_top)) {
            snprintf(p->note, sizeof(p->note), "FAIL push na pilha do Lua (L->top ilegivel)");
            printf("MEASURE cv[%02d] rva=0x%llX L=0x%llX PUSH-FALHOU %s\n", i, p->rva, L, p->note);
            continue;
        }
        p->top_before = saved_top;
        RcResult r;
        rcm_call(e, p->va, L, 1, 1, 0, &r, 200);   // lua_pcall(L, nargs=1, nresults=1, errfunc=0)
        if (!r.hits) {
            // o probe depende de o cliente chamar user32!PeekMessageW (o unico ponto gravavel).
            // Medido: cliente ocupado (4.8 GB carregando) nao bombeia em 200 ms -> timeout.
            // Uma segunda janela maior separa "candidato invalido" de "sem medicao".
            printf("MEASURE cv[%02d] sem hit em 200 ms, repetindo com 800 ms\n", i);
            rcm_call(e, p->va, L, 1, 1, 0, &r, 800);
        }
        p->called = r.hits;
        p->measured = r.hits ? 1 : 0;
        p->faulted = r.faulted;
        p->rax = r.rax;
        p->ex_code = r.ex_code;
        p->ex_rip = r.ex_rip;
        p->ms = r.elapsed_ms;
        {   // diagnostico do TValue de retorno: 16 bytes crus, sem interpretar antes de ler
            unsigned char raw[16];
            SIZE_T g = 0;
            if (ReadProcessMemory(e->hp, (void*)(ULONG_PTR)saved_top, raw, 16, &g) && g == 16) {
                memcpy(&p->ret_raw0, raw, 8);
                memcpy(&p->ret_raw1, raw + 8, 8);
                memcpy(&p->ret_tt, raw + 0x0C, 4);
            } else p->ret_tt = -1;
        }
        rpm_u64(e->hp, L + L_TOP, &p->top_after);
        // diagnóstico de rax estranho: re-lê top/gt e despeja os últimos 4 TValues da pilha
        if (r.hits && !r.faulted && r.rax != 0) {
            ScReport sc2; memset(&sc2, 0, sizeof(sc2));
            int ok2 = sc_validate(e->hp, L, &sc2);
            char dump[384] = {0};
            sc_dump_stack(e->hp, L, 4, dump, sizeof(dump));
            printf("MEASURE cv[%02d] rax!=0 DIAG: estado_apos=%s top=0x%llX gt=0x%llX tt_gt=%u | %s\n",
                   i, ok2 ? "VALID" : (sc2.reason[0] ? sc2.reason : "INVALID"),
                   sc2.top, sc2.gt, sc2.gt_tt, dump);
            snprintf(p->stack_dump, sizeof(p->stack_dump), "%s", dump);
        }
        p->status_lua_ok = (r.hits && !r.faulted && r.rax == 0);
        if (p->status_lua_ok && cv_read_string(e->hp, saved_top, p->ret_str, sizeof(p->ret_str))) {
            p->ret_is_string = 1;
        }
        if (p->faulted) {
            // classifica a excecao: AV em leitura/escrita e' assinatura errada; ILLEGAL_INSTRUCTION
            // costuma ser salto para dado (Pfunc/continuacao lida como codigo).
            const char* k = "excecao";
            switch (p->ex_code) {
            case 0xC0000005: k = "AV (acesso invalido)"; break;
            case 0xC000001D: k = "ILLEGAL_INSTRUCTION (salto p/ dado)"; break;
            case 0xC0000096: k = "PRIVILEGED_INSTRUCTION"; break;
            case 0xC0000094: k = "INT_DIVIDE_BY_ZERO"; break;
            case 0xC00000FD: k = "STACK_OVERFLOW"; break;
            default: break;
            }
            snprintf(p->note, sizeof(p->note), "EXCECAO 0x%llX (%s) em 0x%llX", p->ex_code, k, p->ex_rip);
        } else if (!p->called) snprintf(p->note, sizeof(p->note),
                                        "SEM MEDICAO: cliente nao bombeou PeekMessageW (2 janelas)");
        else if (!p->status_lua_ok) snprintf(p->note, sizeof(p->note),
                                            "RAX=0x%llX (status Luau != LUA_OK)", p->rax);
        else if (!p->ret_is_string) snprintf(p->note, sizeof(p->note),
                                            "RAX=0 mas retorno tt=%d (esperado 5=string)", p->ret_tt);
        else snprintf(p->note, sizeof(p->note), "OK");
        // log pedido pela diretiva: RAX, lua_State, topo da pilha, retorno cru e excecao
        printf("MEASURE cv[%02d] rva=0x%llX L=0x%llX rax=0x%llX exc=0x%llX exc_rip=0x%llX "
               "top:0x%llX->0x%llX ret_tt=%d ret_raw=%02X%02X%02X%02X%02X%02X%02X%02X..%02X%02X%02X%02X "
               "ret=\"%s\" %llu ms %s\n",
               i, p->rva, L, p->rax, p->ex_code, p->ex_rip, p->top_before, p->top_after, p->ret_tt,
               (unsigned)((p->ret_raw0 >> 0) & 0xFF), (unsigned)((p->ret_raw0 >> 8) & 0xFF),
               (unsigned)((p->ret_raw0 >> 16) & 0xFF), (unsigned)((p->ret_raw0 >> 24) & 0xFF),
               (unsigned)((p->ret_raw0 >> 32) & 0xFF), (unsigned)((p->ret_raw0 >> 40) & 0xFF),
               (unsigned)((p->ret_raw0 >> 48) & 0xFF), (unsigned)((p->ret_raw0 >> 56) & 0xFF),
               (unsigned)((p->ret_raw1 >> 0) & 0xFF), (unsigned)((p->ret_raw1 >> 8) & 0xFF),
               (unsigned)((p->ret_raw1 >> 16) & 0xFF), (unsigned)((p->ret_raw1 >> 24) & 0xFF),
               p->ret_str, p->ms, p->note);
        if (p->faulted) {
            // excecao = este candidato nao aceita a assinatura. O checkpoint de sanidade acima ja'
            // confirmou que gt continua tabela; medido: o cliente SOBREVIVE ao fault quando paramos
            // de chamar o grupo errado. Segue para o proximo candidato da lista.
            printf("MEASURE cv: fault em 0x%llX (VM ainda sã), seguindo\n", p->rva);
        }

        cv_pop(e->hp, L, saved_top);   // a pilha do Lua volta ao topo de antes em TODOS os caminhos

        // SANIDADE OBRIGATORIA: uma chamada que gerou excecao pode ter deixado o VM inconsistente.
        // Se gt deixou de ser tabela, parar IMEDIATAMENTE (nao sondar mais nada).
        {
            unsigned long long top2 = 0, gt2 = 0; unsigned char tb = 0;
            int ok = rpm_u64(e->hp, L + L_TOP, &top2) && top2 &&
                     rpm_u64(e->hp, L + 0x78, &gt2) && gt2 &&
                     ReadProcessMemory(e->hp, (void*)(ULONG_PTR)gt2, &tb, 1, NULL) && tb == 6;
            if (!ok) {
                snprintf(p->note, sizeof(p->note), "ABORTADO: estado do VM inconsistente apos a chamada");
                printf("MEASURE cv: ABORTANDO - gt/L->top invalidos apos 0x%llX (top=0x%llX gt=0x%llX tt=%d)\n",
                       p->rva, top2, gt2, (int)tb);
                out->n_probed++;
                break;
            }
        }
        out->n_probed++;
        if (p->status_lua_ok && p->ret_is_string) {
            if (!out->valid_rva) out->valid_rva = p->rva;
            out->n_valid++;      // conta UMA vez por candidato (bug proprio: contava duas)
        }
    }
    out->total_ms = GetTickCount64() - t0;
    printf("MEASURE cv: candidatos=%d sondados=%d validos=%d melhor=0x%llX total=%llu ms\n",
           out->n_cand, out->n_probed, out->n_valid, out->valid_rva, out->total_ms);
    return out->n_valid > 0;
}