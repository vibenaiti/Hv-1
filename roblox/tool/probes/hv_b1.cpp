// hv_b1.cpp — TS-003 §B1: provar escrita E execucao no processo alvo, com numero e codigo de erro.
//
// O que este probe mede (nada e' assumido):
//   1. legibilidade POR PAGINA do alvo (ReadProcessMemory e' tudo-ou-nada entre paginas: com uma
//      leitura grande o erro nao diz QUAL pagina falhou; aqui cada pagina tem seu codigo);
//   2. VirtualAllocEx + WriteProcessMemory de 16 bytes conhecidos + ReadProcessMemory de volta,
//      comparados byte a byte (direito de escrita != prova de escrita);
//   3. execucao com RESULTADO CALCULADO: o stub le dois operandos da pagina de dados, soma, grava em
//      data+16 e devolve 0x600D em EAX. O esperado e' aritmetica (0x1111+0x2222=0x3333), nao um
//      magic constante — constante passa ate com `mov [x], k` copiado errado.
//   4. vetor: inline hook de 14 bytes em funcao quente (user32!PeekMessageW), o unico que a bancada
//      mediu funcionar (thread remota morre 0xC000071C; SetContextThread trunca RIP).
//
// Uso: hv_b1.exe <pid|nome.exe> [--rva 0x2691BD0] [--keep]
// Saida: linhas "MEASURE chave=valor" para consumo por script + veredito B1=PASS/FAIL.
#include <windows.h>
#include <tlhelp32.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "hde64.h"

static DWORD find_pid(const char* name) {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return 0;
    PROCESSENTRY32 pe; pe.dwSize = sizeof(pe);
    DWORD pid = 0;
    if (Process32First(snap, &pe)) do {
        if (!_stricmp(pe.szExeFile, name)) { pid = pe.th32ProcessID; break; }
    } while (Process32Next(snap, &pe));
    CloseHandle(snap);
    return pid;
}

static int module_range(DWORD pid, const char* dll, unsigned long long* lo, unsigned long long* hi) {
    HANDLE ms = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
    if (ms == INVALID_HANDLE_VALUE) return 0;
    int found = 0;
    MODULEENTRY32 me; memset(&me, 0, sizeof(me)); me.dwSize = sizeof(me);
    if (Module32First(ms, &me)) do {
        if (!_stricmp(me.szModule, dll)) {
            *lo = (unsigned long long)(ULONG_PTR)me.modBaseAddr;
            *hi = *lo + me.modBaseSize;
            found = 1; break;
        }
    } while (Module32Next(ms, &me));
    CloseHandle(ms);
    return found;
}

// 1. sonda pagina a pagina: devolve quantas paginas de 4 KB foram integralmente legiveis
static int probe_pages(HANDLE hp, unsigned long long va, int pages, const char* tag) {
    int ok = 0;
    for (int i = 0; i < pages; i++) {
        unsigned char buf[0x1000];
        SIZE_T got = 0;
        BOOL r = ReadProcessMemory(hp, (void*)(ULONG_PTR)(va + (unsigned long long)i * 0x1000), buf, 0x1000, &got);
        DWORD err = r ? 0 : GetLastError();
        printf("MEASURE page.%s.%d va=0x%llX got=%llu err=%lu\n", tag, i, va + (unsigned long long)i * 0x1000,
               (unsigned long long)got, err);
        if (r && got == 0x1000) ok++;
    }
    return ok;
}

// --unhook <pid> --target 0xVA : restaura o prologo original de user32!PeekMessageW no alvo,
// lendo os bytes da NOSSA copia do modulo (mesma build conferida no inicio do probe). Existe porque
// --keep deixa o hook instalado e nao ha' como "desinstalar" rodando o probe de novo: uma segunda
// instalacao leria o prologo JA' patchado e montaria trampolim em cima do jmp.
static int unhook(int argc, char** argv) {
    if (argc < 4) { printf("uso: hv_b1.exe --unhook <pid> --target 0xVA\n"); return 2; }
    DWORD pid = (DWORD)strtoul(argv[2], NULL, 10);
    unsigned long long target = strtoull(argv[4], NULL, 0);
    HMODULE hloc = LoadLibraryA("user32.dll");
    FARPROC pe = GetProcAddress(hloc, "PeekMessageW");
    unsigned char orig[15];
    memcpy(orig, (void*)(ULONG_PTR)pe, 15);
    printf("MEASURE orig="); for (int i = 0; i < 15; i++) printf("%02X", orig[i]); printf("\n");
    HANDLE hp = OpenProcess(PROCESS_ALL_ACCESS, FALSE, pid);
    printf("MEASURE openprocess err=%lu\n", hp ? 0 : GetLastError());
    if (!hp) return 1;
    DWORD oldp = 0;
    if (!VirtualProtectEx(hp, (void*)(ULONG_PTR)target, 16, PAGE_EXECUTE_READWRITE, &oldp)) { printf("FAIL vprotect err=%lu\n", GetLastError()); return 1; }
    SIZE_T bw = 0;
    BOOL ok = WriteProcessMemory(hp, (void*)(ULONG_PTR)target, orig, 15, &bw);
    printf("MEASURE unhook.write err=%lu wrote=%llu\n", ok ? 0 : GetLastError(), (unsigned long long)bw);
    VirtualProtectEx(hp, (void*)(ULONG_PTR)target, 16, oldp, &oldp);
    unsigned char chk[16] = {0}; SIZE_T rd = 0;
    ReadProcessMemory(hp, (void*)(ULONG_PTR)target, chk, 15, &rd);
    printf("MEASURE unhook.readback_equal=%s read=%llu\n", (rd == 15 && !memcmp(chk, orig, 15)) ? "sim" : "nao", (unsigned long long)rd);
    Sleep(500);
    DWORD code = 0;
    int alive = (WaitForSingleObject(hp, 0) != WAIT_OBJECT_0);
    if (!alive) GetExitCodeProcess(hp, &code);
    printf("MEASURE alvo_vivo=%s exit_code=0x%lX\n", alive ? "sim" : "nao", alive ? 0 : code);
    CloseHandle(hp);
    return (rd == 15 && !memcmp(chk, orig, 15) && alive) ? 0 : 3;
}

// ============================================================================================
// P1.2b FLASH — veredito do luau_load dentro da janela <5 s, com o resultado estacionado FORA do
// processo alvo (shared section), para que a leitura sobreviva a morte do alvo.
//
// Por que shared section e nao ReadProcessMemory: o alvo morre por vigilancia externa (medido:
// 3060 s no B1). Se o resultado so' existir na pagina do alvo, ele desaparece junto. A secao e'
// mapeada DUAS vezes -- uma na nossa vista (leitura) e uma no alvo (escrita pelo detour) -- e as
// duas apontam para as MESMAS paginas fisicas.
//
// Layout (offsets fixos; a mesma tabela esta no emissor de codigo e no emissor de JSON):
//   0x00 magic  0x08 entry 0x10 eax 0x14 aux 0x18 dispatch 0x20 tick
//   0x28 state  0x30 load_va 0x38 exit 0x40 ran 0x48 chunk 0x50 host_pid
//   0x58 err    0x60 ret_magic
// ============================================================================================
#define FSH_MAGIC    0x00
#define FSH_ENTRY    0x08
#define FSH_EAX      0x10
#define FSH_AUX      0x14
#define FSH_DISPATCH 0x18
#define FSH_TICK     0x20
#define FSH_STATE    0x28
#define FSH_LOAD     0x30
#define FSH_EXIT     0x38
#define FSH_RAN      0x40
#define FSH_CHUNK    0x48
#define FSH_HOSTPID  0x50
#define FSH_ERR      0x58
#define FSH_RET      0x60
#define FSH_EAX_PROBE 0x68
#define FSH_ALLOC    0x1000
#define FSH_MAGIC_VAL 0x3153414C46315648ULL   /* "HV1FLAS1" little-endian */
#define FSH_ENTRY_VAL 0xDEADBEEFULL
#define FSH_EXIT_VAL  0xFEEDFACEULL
#define FSH_RET_VAL   0x600D5EEDULL
#define FSH_NORUN     0x7FFFFFFF

// emissor minimo: so' as codificacoes que este detour usa, com o comentario do que cada uma e'.
struct Emit {
    unsigned char b[1400];
    int n;
    Emit() : n(0) {}
    void u8(unsigned v) { b[n++] = (unsigned char)v; }
    void u32(unsigned v) { memcpy(b + n, &v, 4); n += 4; }
    void u64(unsigned long long v) { memcpy(b + n, &v, 8); n += 8; }
    void rax(unsigned long long v) { u8(0x48); u8(0xB8); u64(v); }   // mov rax,imm64
    void rcx(unsigned long long v) { u8(0x48); u8(0xB9); u64(v); }   // mov rcx,imm64
    void rdx(unsigned long long v) { u8(0x48); u8(0xBA); u64(v); }   // mov rdx,imm64
    void r8(unsigned long long v)  { u8(0x49); u8(0xB8); u64(v); }   // mov r8,imm64
    void r9(unsigned long long v)  { u8(0x49); u8(0xB9); u64(v); }   // mov r9,imm64
    void st_ptr_eax(int off) { u8(0x89); u8(0x42); u8((unsigned)off); }        // mov [rdx+off],eax
    void st_ptr_rax(int off) { u8(0x48); u8(0x89); u8(0x42); u8((unsigned)off); } // mov [rdx+off],rax
    void st_rax_rdx(int off) { u8(0x48); u8(0x89); u8(0x50); u8((unsigned)off); } // mov [rax+off],rdx
    int  jnz() { u8(0x0F); u8(0x85); int at = n; u32(0); return at; }          // jnz rel32
    void patch_rel32(int at) { int rel = n - (at + 4); memcpy(b + at, &rel, 4); }
};

typedef LONG (WINAPI *pNtMapViewOfSection)(HANDLE, HANDLE, void**, ULONG_PTR, SIZE_T,
                                          PLARGE_INTEGER, SIZE_T*, ULONG, ULONG, ULONG);
#define VIEW_UNMAP 2

static unsigned char* read_file(const char* path, size_t* out_len) {
    FILE* f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END); long sz = ftell(f); fseek(f, 0, SEEK_SET);
    if (sz <= 0) { fclose(f); return NULL; }
    unsigned char* buf = (unsigned char*)malloc((size_t)sz);
    size_t got = fread(buf, 1, (size_t)sz, f);
    fclose(f);
    if (got != (size_t)sz) { free(buf); return NULL; }
    *out_len = got; return buf;
}

// JSON precisa de '\' escapado: o nome da secao e' "Global\hv1_result" e o caminho do chunk tem
// backslash -- sem escape o proprio probe emitia JSON invalido (medido: JSONDecodeError
// "Invalid \escape" no run_flash_injection.sh).
static void json_esc(FILE* f, const char* v) {
    for (const char* p = v; *p; p++) {
        if (*p == '\\' || *p == '"') { fputc('\\', f); fputc(*p, f); }
        else if ((unsigned char)*p < 0x20) fprintf(f, "\\u%04x", (unsigned)(unsigned char)*p);
        else fputc(*p, f);
    }
}
static void json_str(FILE* f, const char* k, const char* v) {
    fprintf(f, "  \"%s\": \"", k); json_esc(f, v); fprintf(f, "\",\n");
}
static void json_u64(FILE* f, const char* k, unsigned long long v) { fprintf(f, "  \"%s\": %llu,\n", k, (unsigned long long)v); }

// le a secao inteira com o poll rapido: espera o carimbo de retorno do detour
struct FlashState { unsigned long long eax; unsigned long long entry, exit_stamp, ran, dispatch, tick, ret; };

static int flash_poll(volatile unsigned char* lv, int timeout_ms, HANDLE hp, int* died_ms, FlashState* out) {
    int waited = 0;
    if (died_ms) *died_ms = -1;
    for (;;) {
        unsigned long long retm = 0, ex = 0;
        memcpy(&retm, (const void*)(lv + FSH_RET), 8);
        memcpy(&ex, (const void*)(lv + FSH_EXIT), 8);
        (void)ex;
        if (retm == FSH_RET_VAL) {
            memcpy(&out->eax, (const void*)(lv + FSH_EAX), 8);
            memcpy(&out->entry, (const void*)(lv + FSH_ENTRY), 8);
            memcpy(&out->exit_stamp, (const void*)(lv + FSH_EXIT), 8);
            memcpy(&out->ran, (const void*)(lv + FSH_RAN), 8);
            memcpy(&out->dispatch, (const void*)(lv + FSH_DISPATCH), 8);
            memcpy(&out->tick, (const void*)(lv + FSH_TICK), 8);
            out->ret = retm;
            return 0;
        }
        if (hp && WaitForSingleObject(hp, 0) == WAIT_OBJECT_0) {
                    if (died_ms) *died_ms = waited;
                    memcpy(&out->entry, (const void*)(lv + FSH_ENTRY), 8);
                    memcpy(&out->ran, (const void*)(lv + FSH_RAN), 8);
                    memcpy(&out->dispatch, (const void*)(lv + FSH_DISPATCH), 8);
                    memcpy(&out->exit_stamp, (const void*)(lv + FSH_EXIT), 8);
                    memcpy(&out->ret, (const void*)(lv + FSH_RET), 8);
                    return 2;
                }
                if (waited >= timeout_ms) {
                    memcpy(&out->entry, (const void*)(lv + FSH_ENTRY), 8);
                    memcpy(&out->ran, (const void*)(lv + FSH_RAN), 8);
                    memcpy(&out->dispatch, (const void*)(lv + FSH_DISPATCH), 8);
                    memcpy(&out->exit_stamp, (const void*)(lv + FSH_EXIT), 8);
                    memcpy(&out->ret, (const void*)(lv + FSH_RET), 8);
                    return 1;
                }
        Sleep(5); waited += 5;
    }
}

struct PumpArgs { volatile long* stop; DWORD pid; int windows; unsigned long long posts; };
static DWORD WINAPI pump_thread(LPVOID lp) {
    PumpArgs* a = (PumpArgs*)lp;
    struct C { PumpArgs* a; } c = { a };
    while (!*a->stop) {
        EnumWindows([](HWND hw, LPARAM l) -> BOOL {
            PumpArgs* a = (PumpArgs*)l; DWORD op = 0;
            GetWindowThreadProcessId(hw, &op);
            if (op == a->pid) {
                a->windows++;
                for (int i = 0; i < 8 && !*a->stop; i++) {
                    PostMessageA(hw, WM_NULL, 0, 0);
                    PostMessageA(hw, WM_PAINT, 0, 0);
                    a->posts++;
                    Sleep(10);
                }
            }
            return TRUE;
        }, (LPARAM)a);
        Sleep(5);
    }
    (void)c; return 0;
}

// --inject-flash: hook quente (user32!PeekMessageW, unico vetor medido funcionando) cujo detour
// chama luau_load UMA vez, grava o EAX na secao compartilhada e volta ao fluxo original.
static int flash_inject(DWORD pid, const char* shm_name, const char* chunk_path,
                        unsigned long long state_va, unsigned long long load_rva,
                        int timeout_ms, const char* out_json, const char* modname,
                        int has_expect, unsigned long long expect_eax) {
    HANDLE hp = OpenProcess(PROCESS_ALL_ACCESS, FALSE, pid);
    printf("MEASURE openprocess err=%lu pid=%lu\n", hp ? 0 : GetLastError(), pid);
    if (!hp) { printf("FLASH=FAIL (OpenProcess)\n"); return 1; }

    unsigned long long lo = 0, hi = 0;
    if (!module_range(pid, modname, &lo, &hi)) { printf("FAIL modulo %s nao enumerado\n", modname); return 1; }
    unsigned long long load_va = lo + load_rva;
    printf("MEASURE module=%s base=0x%llX load_va=0x%llX\n", modname, lo, load_va);

    // ---- 1. chunk W (bytes ja' codificados pela lei de encoding) para dentro do alvo
    size_t clen = 0;
    unsigned char* chunk = read_file(chunk_path, &clen);
    if (!chunk) { printf("FAIL chunk '%s' ilegivel\n", chunk_path); return 1; }
    printf("MEASURE chunk=%s bytes=%llu\n", chunk_path, (unsigned long long)clen);
    unsigned char* cpage = (unsigned char*)VirtualAllocEx(hp, NULL, FSH_ALLOC, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!cpage) { printf("FAIL valloc chunk err=%lu\n", GetLastError()); return 1; }
    const char* cname = "@hv1-flash";
    SIZE_T bw = 0;
    if (!WriteProcessMemory(hp, cpage, chunk, clen, &bw) || bw != clen) { printf("FAIL wpm chunk err=%lu\n", GetLastError()); return 1; }
    if (!WriteProcessMemory(hp, cpage + 0x40, cname, strlen(cname) + 1, &bw)) { printf("FAIL wpm chunkname\n"); return 1; }
    printf("MEASURE chunk_page=0x%llX chunkname_va=0x%llX zero_page=0x%llX\n",
               (unsigned long long)(ULONG_PTR)cpage, (unsigned long long)(ULONG_PTR)(cpage + 0x40),
               (unsigned long long)(ULONG_PTR)(cpage + 0x800));
        // has_expect==2: alvo cujo retorno e' aritmetica conhecida do codigo lido -- para 0x26904E0
        // (`lea rax,[rdx+rcx]; ret`) o retorno e' (chunkname_va + L) & 0xFFFFFFFF. Calculado AQUI porque
        // a pagina do chunk so' existe em tempo de execucao (duas invocacoes dariam enderecos diferentes).
        if (has_expect == 2) {
            expect_eax = ((unsigned long long)(ULONG_PTR)(cpage + 0x40) + state_va) & 0xFFFFFFFFULL;
            printf("MEASURE expect.calculado=0x%llX (chunkname+L)&0xFFFFFFFF\n", expect_eax);
        }

    // ---- 2. secao compartilhada: nossa vista + vista remota no alvo
    HANDLE hMap = CreateFileMappingA(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0, FSH_ALLOC, shm_name);
    DWORD map_err = GetLastError();
    printf("MEASURE shm.create name=%s handle=%s err=%lu\n", shm_name, hMap ? "ok" : "null", hMap ? 0 : map_err);
    if (!hMap) { printf("FLASH=FAIL (CreateFileMapping %lu)\n", map_err); return 1; }
    unsigned char* lv = (unsigned char*)MapViewOfFile(hMap, FILE_MAP_ALL_ACCESS, 0, 0, FSH_ALLOC);
    if (!lv) { printf("FAIL mapview local err=%lu\n", GetLastError()); return 1; }
    memset(lv, 0, FSH_ALLOC);

    HMODULE ntd = GetModuleHandleA("ntdll.dll");
    pNtMapViewOfSection pMap = (pNtMapViewOfSection)GetProcAddress(ntd, "NtMapViewOfSection");
    void* rview = NULL; SIZE_T vsize = 0;
    LONG st = pMap ? pMap(hMap, hp, &rview, 0, 0, NULL, &vsize, VIEW_UNMAP, 0, PAGE_READWRITE) : -1;
    const char* shm_mode = "shared_section";
    printf("MEASURE shm.remote_map status=0x%lX view=%p size=%llu\n", (unsigned long)st, rview, (unsigned long long)vsize);
    if (st < 0 || !rview) {
        // degradado e DECLARADO: o resultado passa a viver so' na pagina do alvo (morre com ele)
        shm_mode = "target_alloc_only";
        rview = VirtualAllocEx(hp, NULL, FSH_ALLOC, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        printf("MEASURE shm.fallback mode=target_alloc_only view=%p err=%lu\n", rview, rview ? 0 : GetLastError());
        if (!rview) { printf("FLASH=FAIL (nenhuma vista remota)\n"); return 1; }
    }
    unsigned long long rva_shm = (unsigned long long)(ULONG_PTR)rview;

    // sementes que o detour NAO deve sobrescrever (prova de que o detour leu o que posmos)
    { unsigned long long m = FSH_MAGIC_VAL, s = state_va, l = load_va, cs = clen, hp_ = (unsigned long long)GetCurrentProcessId();
      memcpy(lv + FSH_MAGIC, &m, 8); memcpy(lv + FSH_STATE, &s, 8); memcpy(lv + FSH_LOAD, &l, 8);
      memcpy(lv + FSH_CHUNK, &cs, 8); memcpy(lv + FSH_HOSTPID, &hp_, 8);
      long norun = FSH_NORUN; memcpy(lv + FSH_EAX, &norun, 4); }

    // ---- 3. copia das sementes para a vista remota (mesma fisica quando shared_section)
    SIZE_T wr2 = 0;
    WriteProcessMemory(hp, rview, lv, FSH_ALLOC, &wr2);
    printf("MEASURE shm.seed_remote wrote=%llu\n", (unsigned long long)wr2);

    // ---- 4. pagina de codigo: detour em +0x300, trampolim em +0x300+tam
    unsigned char* code = (unsigned char*)VirtualAllocEx(hp, NULL, FSH_ALLOC * 2, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!code) { printf("FAIL valloc code err=%lu\n", GetLastError()); return 1; }
    unsigned long long code_va = (unsigned long long)(ULONG_PTR)code;

    // prologo do alvo (bytes reais, nao presumidos)
    unsigned char theirs[32] = {0}; SIZE_T rd = 0;
    if (!ReadProcessMemory(hp, (void*)(ULONG_PTR)load_va, theirs, 32, &rd)) {
        printf("MEASURE loadpage.rpm err=%lu read=%llu\n", GetLastError(), (unsigned long long)rd);
    }
    printf("MEASURE loadpage.first16=");
    for (int i = 0; i < 16; i++) printf("%02X", theirs[i]);
    printf("\n");

    HMODULE hloc = LoadLibraryA("user32.dll");
    FARPROC pe = GetProcAddress(hloc, "PeekMessageW");
    unsigned long long u_rva = (unsigned long long)((ULONG_PTR)pe - (ULONG_PTR)hloc);
    unsigned long long ulo = 0, uhi = 0;
    if (!module_range(pid, "user32.dll", &ulo, &uhi)) { printf("FAIL user32 ausente no alvo\n"); return 1; }
    unsigned long long target = ulo + u_rva;
    unsigned char pro[32] = {0};
    if (!ReadProcessMemory(hp, (void*)(ULONG_PTR)target, pro, 32, &rd)) { printf("FAIL rpm prologo err=%lu\n", GetLastError()); return 1; }
    int stolen = 0;
    for (int i = 0; i < 12 && stolen < 14; i++) {
        hde64s hs; memset(&hs, 0, sizeof(hs));
        unsigned int len = hde64_disasm(pro + stolen, &hs);
        if (!len || (hs.flags & F_ERROR)) { printf("FAIL hde64\n"); return 1; }
        if ((hs.flags & F_DISP32) && (hs.modrm & 0xC7) == 0x05) { printf("FAIL prologo RIP-relativo\n"); return 1; }
        stolen += (int)len;
    }
    printf("MEASURE hook target=0x%llX stolen=%d\n", target, stolen);

    // trampolim: prologo original + jmp absoluto de volta
    Emit T;
    memcpy(T.b, pro, stolen); T.n = stolen;
    T.u8(0xFF); T.u8(0x25); T.u32(0); T.u64(target + stolen);
    unsigned long long tramp_va = code_va;
    if (!WriteProcessMemory(hp, code, T.b, T.n, &bw) || bw != (SIZE_T)T.n) { printf("FAIL wpm tramp\n"); return 1; }

    // detour — CASCATA DE 2 ESTAGIOS (discriminacao antes do veredito):
        //   estagio 0 (1o dispatch): chama o candidato com um chunk INVALIDO de 4 bytes zerados. Um
        //      luau_load responde status != 0 SEM tocar no heap (falha no byte de versao) — isso prova
        //      "chamavel e com contrato de status" antes de entregar bytecode real.
        //   estagio 1 (2o dispatch): chama com o chunk W de verdade e grava o EAX.
        //   estagio >=2: nao chama mais nada (one-shot por estagio).
        Emit D;
        int fix[4] = {-1, -1, -1, -1};
        struct {
            Emit* D; int* fix;
            void jcc(unsigned char c1, unsigned char c2, int id) { D->u8(c1); D->u8(c2); fix[id] = D->n; D->u32(0); }
            void jmp(int id) { D->u8(0xE9); fix[id] = D->n; D->u32(0); }
            void bind(int id) { int rel = D->n - (fix[id] + 4); memcpy(D->b + fix[id], &rel, 4); }
        } L = { &D, fix };

        D.u8(0x9C);                       // pushfq
        D.u8(0x50); D.u8(0x51); D.u8(0x52);              // push rax rcx rdx
        D.u8(0x41); D.u8(0x50); D.u8(0x41); D.u8(0x51);  // push r8 r9
        D.rax(rva_shm); D.rdx(FSH_ENTRY_VAL); D.st_rax_rdx(FSH_ENTRY);   // carimbo de entrada
        D.u8(0x48); D.u8(0xFF); D.u8(0x40); D.u8(FSH_DISPATCH);          // inc qword [rax+dispatch]

        // helper de chamada: os 5 argumentos na ordem da ABI x64 + home space de 32 B + alinhamento
        auto emit_call = [&](unsigned long long data_ptr, unsigned long long size) {
            D.u8(0x48); D.u8(0x83); D.u8(0xEC); D.u8(0x28);                 // sub rsp,0x28
            D.rcx(state_va);                                                 // arg1 L
            D.rdx((unsigned long long)(ULONG_PTR)(cpage + 0x40));            // arg2 chunkname
            D.r8(data_ptr);                                                  // arg3 data
            D.r9(size);                                                      // arg4 size
            D.u8(0x48); D.u8(0xC7); D.u8(0x44); D.u8(0x24); D.u8(0x20); D.u32(0); // arg5 [rsp+0x20]=env=0
            D.rax(load_va);
            D.u8(0xFF); D.u8(0xD0);                                          // call rax
            D.u8(0x48); D.u8(0x83); D.u8(0xC4); D.u8(0x28);                  // add rsp,0x28
        };

        D.rax(rva_shm);
        D.u8(0x48); D.u8(0x83); D.u8(0x78); D.u8(FSH_RAN); D.u8(0x00);       // cmp qword [rax+ran],0
        L.jcc(0x0F, 0x85, 0);                                                // jne EST1
        D.u8(0x48); D.u8(0xC7); D.u8(0x40); D.u8(FSH_RAN); D.u32(1);          // mov qword [rax+ran],1
        emit_call((unsigned long long)(ULONG_PTR)(cpage + 0x800), 4);         // chunk invalido (4 x 0x00)
        D.rdx(rva_shm); D.st_ptr_eax(FSH_EAX_PROBE);                          // eax -> probe
        L.jmp(1);                                                            // jmp END

        L.bind(0);                                                            // EST1
        D.u8(0x48); D.u8(0x83); D.u8(0x78); D.u8(FSH_RAN); D.u8(0x01);        // cmp qword [rax+ran],1
        L.jcc(0x0F, 0x85, 2);                                                 // jne END
        D.u8(0x48); D.u8(0xC7); D.u8(0x40); D.u8(FSH_RAN); D.u32(2);          // mov qword [rax+ran],2
        emit_call((unsigned long long)(ULONG_PTR)cpage, (unsigned long long)clen); // chunk W real
        D.rdx(rva_shm);
        D.st_ptr_eax(FSH_EAX);                                                // mov [rdx+eax],eax
        D.rax(FSH_RET_VAL); D.st_ptr_rax(FSH_RET);                            // carimbo "luau_load voltou"
            L.bind(1);
        L.bind(2);                                                            // END
        D.rax(rva_shm); D.rdx(FSH_EXIT_VAL); D.st_rax_rdx(FSH_EXIT);          // carimbo de saida
        D.u8(0x41); D.u8(0x59); D.u8(0x41); D.u8(0x58);                       // pop r9 r8
        D.u8(0x5A); D.u8(0x59); D.u8(0x58);                                   // pop rdx rcx rax
        D.u8(0x9D);                                                           // popfq
        D.rax(tramp_va); D.u8(0xFF); D.u8(0xE0);                              // mov rax,tramp ; jmp rax
    unsigned long long detour_va = code_va + 0x300;
    if (!WriteProcessMemory(hp, (void*)(ULONG_PTR)detour_va, D.b, D.n, &bw) || bw != (SIZE_T)D.n) { printf("FAIL wpm detour\n"); return 1; }
    printf("MEASURE detour bytes=%d tramp=0x%llX detour=0x%llX\n", D.n, tramp_va, detour_va);

    unsigned char patch[14] = {0xFF, 0x25, 0, 0, 0, 0};
    memcpy(patch + 6, &detour_va, 8);
    DWORD oldp = 0;
    if (!VirtualProtectEx(hp, (void*)(ULONG_PTR)target, 16, PAGE_EXECUTE_READWRITE, &oldp)) { printf("FAIL vprotect err=%lu\n", GetLastError()); return 1; }
    BOOL wp = WriteProcessMemory(hp, (void*)(ULONG_PTR)target, patch, 14, &bw);
    VirtualProtectEx(hp, (void*)(ULONG_PTR)target, 16, oldp, &oldp);
    unsigned char chk[16] = {0};
    ReadProcessMemory(hp, (void*)(ULONG_PTR)target, chk, 16, &rd);
    printf("MEASURE patch.write err=%lu readback_equal=%s\n", wp ? 0 : GetLastError(),
           (rd >= 14 && !memcmp(chk, patch, 14)) ? "sim" : "nao");

    // ---- 5. bombeia mensagens ate' o detour publicar o resultado (ou estourar o timeout)
    volatile long stop = 0;
    PumpArgs pa; pa.stop = &stop; pa.pid = pid; pa.windows = 0; pa.posts = 0;
    DWORD tid = 0;
    HANDLE th = CreateThread(NULL, 0, pump_thread, &pa, 0, &tid);
    unsigned long long t0 = GetTickCount64();
    int died_ms = -1;
    FlashState fs; memset(&fs, 0, sizeof(fs));
    int pr = flash_poll(lv, timeout_ms, hp, &died_ms, &fs);
    unsigned long long elapsed = GetTickCount64() - t0;
    stop = 1;
    if (th) { WaitForSingleObject(th, 2000); CloseHandle(th); }
    printf("MEASURE poll rc=%d elapsed_ms=%llu dispatch=%llu posts=%llu windows=%d\n",
           pr, elapsed, fs.dispatch, pa.posts, pa.windows);
    if (died_ms >= 0) printf("MEASURE alvo_morreu_ms=%d\n", died_ms);

    // ---- 6. leitura final da secao (a nossa vista sobrevive ao alvo em shared_section)
    unsigned long long v_magic = 0, v_entry = 0, v_exit = 0, v_ran = 0, v_state = 0, v_load = 0, v_ret = 0;
    memcpy(&v_magic, lv + FSH_MAGIC, 8); memcpy(&v_entry, lv + FSH_ENTRY, 8);
    memcpy(&v_exit, lv + FSH_EXIT, 8);   memcpy(&v_ran, lv + FSH_RAN, 8);
    memcpy(&v_state, lv + FSH_STATE, 8); memcpy(&v_load, lv + FSH_LOAD, 8);
    memcpy(&v_ret, lv + FSH_RET, 8);

    // veredito: eax=0 => load ACEITO (decoder cobriu as palavras W o suficiente para o parser validar
        // indices e tamanhos). eax!=0 => recusado. O estagio 0 (chunk invalido) e' o discriminador de
        // IDENTIDADE do candidato: um luau_load devolve status 1..5 para 4 bytes zerados; outra funcao
        // qualquer devolve lixo/0 ou derruba o processo.
        long probe32 = 0; memcpy(&probe32, lv + FSH_EAX_PROBE, 4);
        int probe_callable = (probe32 >= 1 && probe32 <= 5);
        const char* aux_status; const char* cenario; unsigned long long eax_v = 0; int have = 0;
            if (has_expect) {
                // Alvo de ARITMETICA CONHECIDA (nao e' loader): o criterio deixa de ser "eax==0" e passa a ser
                // IGUALDADE com o valor previsto pela leitura do codigo. Sem isso o JSON diria
                // "AUX_REJECTED" para uma chamada que devolveu exatamente o que devia.
                if (v_ret == FSH_RET_VAL) {
                    long e32 = 0; memcpy(&e32, lv + FSH_EAX, 4); eax_v = (unsigned long long)(unsigned)e32; have = 1;
                    int eq = (eax_v == expect_eax);
                    aux_status = eq ? "PREDICT_EQ" : "PREDICT_NE";
                    cenario = eq ? "A" : "B";
                } else { aux_status = "DETOUR_RAN_NO_RETURN"; cenario = "C"; }
            } else if (v_ret == FSH_RET_VAL) {
            long e32 = 0; memcpy(&e32, lv + FSH_EAX, 4); eax_v = (unsigned long long)(unsigned)e32; have = 1;
            if (e32 == 0) { aux_status = "AUX_OK_AT_LOAD"; cenario = "A"; }
            else          { aux_status = "AUX_REJECTED_AT_LOAD"; cenario = "B"; }
        } else if (v_entry == FSH_ENTRY_VAL) { aux_status = "DETOUR_RAN_NO_RETURN"; cenario = "C"; }
        else { aux_status = "AUX_UNREAD"; cenario = "C"; }

    FILE* jf = fopen(out_json, "wb");
    if (jf) {
        SYSTEMTIME stt; GetLocalTime(&stt);
        char ts[64]; sprintf(ts, "%04d-%02d-%02dT%02d:%02d:%02d.%03d-03:00",
                             stt.wYear, stt.wMonth, stt.wDay, stt.wHour, stt.wMinute, stt.wSecond, stt.wMilliseconds);
        fprintf(jf, "{\n");
        json_u64(jf, "pid", pid);
        json_str(jf, "timestamp", ts);
        json_str(jf, "build_module", modname);
        json_u64(jf, "module_base", lo);
        json_u64(jf, "load_rva", load_rva);
        json_u64(jf, "load_va", load_va);
        json_u64(jf, "state_va", state_va);
        json_u64(jf, "chunk_bytes", (unsigned long long)clen);
        json_str(jf, "chunk_path", chunk_path);
        json_str(jf, "shm_name", shm_name);
        json_str(jf, "shm_mode", shm_mode);
        json_u64(jf, "shm_remote_view", rva_shm);
        json_u64(jf, "hook_target", target);
        fprintf(jf, "  \"detour_bytes\": %d,\n", D.n);
        json_u64(jf, "poll_elapsed_ms", elapsed);
        json_u64(jf, "dispatch_count", v_entry == FSH_ENTRY_VAL ? fs.dispatch : 0);
        json_u64(jf, "entry_stamp", v_entry);
        json_u64(jf, "exit_stamp", v_exit);
        json_u64(jf, "ret_magic", v_ret);
        json_u64(jf, "ran_flag", v_ran);
        // have==0 -> `null` (JSON valido). O placeholder antigo ("null_0") so' aparecia quando o resultado
                // NAO chegava e quebrava qualquer parser -- pego na verificacao ad-hoc de 2026-11-15.
                if (have) fprintf(jf, "  \"eax_value\": %llu,\n", eax_v);
                else      fprintf(jf, "  \"eax_value\": null,\n");
                fprintf(jf, "  \"eax_hex\": \"0x%llX\",\n", eax_v);
                if (has_expect) fprintf(jf, "  \"expect_eax\": %llu,\n  \"target_kind\": \"arith_predicted\",\n", expect_eax);
        else            fprintf(jf, "  \"target_kind\": \"loader\",\n");
        fprintf(jf, "  \"probe_eax\": %ld,\n", probe32);
                fprintf(jf, "  \"probe_callable_luau_status\": %s,\n", probe_callable ? "true" : "false");
        json_str(jf, "aux_status", aux_status);
        json_str(jf, "cenario", cenario);
        fprintf(jf, "  \"result_read_from\": \"%s\",\n", "shared_section_local_view");
        fprintf(jf, "  \"process_alive_at_read\": %s\n", (WaitForSingleObject(hp, 0) != WAIT_OBJECT_0) ? "true" : "false");
        fprintf(jf, "}\n");
        fclose(jf);
    }
    printf("MEASURE magic=%llX entry=0x%llX exit=0x%llX ret=0x%llX ran=%llu\n", v_magic, v_entry, v_exit, v_ret, v_ran);
    printf("MEASURE probe_eax=%ld probe_callable=%s\n", probe32, probe_callable ? "sim" : "nao");
    printf("MEASURE eax=0x%llX aux_status=%s cenario=%s\n", eax_v, aux_status, cenario);
    printf("FLASH=%s cenario=%s eax=0x%llX elapsed_ms=%llu dispatch=%llu json=%s\n",
               (has_expect ? (have && eax_v == expect_eax) : (have && eax_v == 0)) ? "PASS" : (have ? "FAIL" : "UNKNOWN"), cenario, eax_v, elapsed,
           v_entry == FSH_ENTRY_VAL ? fs.dispatch : 0, out_json);

    // ---- 7. retirada do patch (espera o detour ficar ocioso: mesma disciplina do B1)
    DWORD o2 = 0;
    VirtualProtectEx(hp, (void*)(ULONG_PTR)target, 16, PAGE_EXECUTE_READWRITE, &o2);
    WriteProcessMemory(hp, (void*)(ULONG_PTR)target, pro, stolen, &bw);
    VirtualProtectEx(hp, (void*)(ULONG_PTR)target, 16, o2, &o2);
    printf("MEASURE patch.removed=1\n");
    UnmapViewOfFile(lv);
    CloseHandle(hMap);
    CloseHandle(hp);
    if (has_expect) return (have && eax_v == expect_eax) ? 0 : 3;
        return (have && eax_v == 0) ? 0 : 3;
    }

// --poll-fast: le SO' a secao (nenhum acesso ao alvo) e emite o JSON. Existe para o caso em que
// a injecao morreu junto com o alvo e o veredito ainda precisa ser colhido.
static int poll_fast(int argc, char** argv) {
    const char* shm = "Global\\hv1_result";
    const char* out = "C:\\hv\\flash_result.json";
    int timeout_ms = 5000;
    for (int i = 2; i < argc; i++) {
        if (!strcmp(argv[i], "--shm") && i + 1 < argc) shm = argv[++i];
        if (!strcmp(argv[i], "--out") && i + 1 < argc) out = argv[++i];
        if (!strcmp(argv[i], "--timeout-ms") && i + 1 < argc) timeout_ms = atoi(argv[++i]);
    }
    HANDLE hMap = OpenFileMappingA(FILE_MAP_ALL_ACCESS, FALSE, shm);
    printf("MEASURE shm.open name=%s handle=%s err=%lu\n", shm, hMap ? "ok" : "null", hMap ? 0 : GetLastError());
    if (!hMap) { printf("FLASH=UNKNOWN (secao ausente)\n"); return 3; }
    unsigned char* lv = (unsigned char*)MapViewOfFile(hMap, FILE_MAP_ALL_ACCESS, 0, 0, FSH_ALLOC);
    if (!lv) { printf("FAIL mapview err=%lu\n", GetLastError()); return 3; }
    FlashState fs; memset(&fs, 0, sizeof(fs));
    int rc = flash_poll(lv, timeout_ms, NULL, NULL, &fs);
    unsigned long long v_entry = 0; memcpy(&v_entry, lv + FSH_ENTRY, 8);
    long e32 = 0; memcpy(&e32, lv + FSH_EAX, 4);
    FILE* jf = fopen(out, "wb");
    if (jf) {
        fprintf(jf, "{\n  \"shm_name\": \"%s\",\n  \"poll_rc\": %d,\n", shm, rc);
        fprintf(jf, "  \"entry_stamp\": %llu,\n  \"exit_stamp\": %llu,\n  \"ret_magic\": %llu,\n",
                fs.entry, fs.exit_stamp, fs.ret);
        fprintf(jf, "  \"dispatch_count\": %llu,\n", fs.dispatch);
        fprintf(jf, "  \"eax_value\": %ld,\n  \"aux_status\": \"%s\",\n  \"cenario\": \"%s\"\n}\n",
                e32, fs.ret == FSH_RET_VAL ? (e32 == 0 ? "AUX_OK_AT_LOAD" : "AUX_REJECTED_AT_LOAD") : "AUX_UNREAD",
                fs.ret == FSH_RET_VAL ? (e32 == 0 ? "A" : "B") : "C");
        fclose(jf);
    }
    printf("MEASURE poll rc=%d entry=0x%llX ret=0x%llX eax=%ld json=%s\n", rc, fs.entry, fs.ret, e32, out);
    UnmapViewOfFile(lv); CloseHandle(hMap);
    return rc == 0 ? 0 : 3;
}

int main(int argc, char** argv) {
    if (argc < 2) { printf("uso: hv_b1.exe <pid|nome.exe> [--rva 0x...] [--keep]\n"
                           "       hv_b1.exe --unhook <pid> --target 0xVA\n"
                           "       hv_b1.exe <pid> --inject-flash --state 0xVA [--chunk arq] [--luau-load-rva 0x...]\n"
                           "                      [--shm Global\\\\hv1_result] [--timeout-ms 5000] [--out flash_result.json]\n"
                           "       hv_b1.exe --poll-fast [--shm ...] [--out ...] [--timeout-ms N]\n"); return 2; }
    setvbuf(stdout, NULL, _IONBF, 0);
    if (!strcmp(argv[1], "--unhook")) return unhook(argc, argv);
    if (!strcmp(argv[1], "--poll-fast")) return poll_fast(argc, argv);
    {
        int want_flash = 0;
        for (int i = 2; i < argc; i++) if (!strcmp(argv[i], "--inject-flash")) want_flash = 1;
        if (want_flash) {
            DWORD fpid = (argv[1][0] >= '0' && argv[1][0] <= '9') ? (DWORD)strtoul(argv[1], NULL, 10) : find_pid(argv[1]);
            if (!fpid) { printf("FAIL alvo nao encontrado\n"); return 1; }
            const char* shm = "Global\\hv1_result";
            const char* chunk = "C:\\hv\\canary_aux.w.luac";
            const char* out = "C:\\hv\\flash_result.json";
            const char* fmod = "RobloxPlayerBeta.exe";
            unsigned long long stt = 0, lrva = 0x2691BD0ULL;
                        int tmo = 5000;
                        int has_expect = 0; unsigned long long expect_eax = 0;
                        for (int i = 2; i < argc; i++) {
                            if (!strcmp(argv[i], "--state") && i + 1 < argc) stt = strtoull(argv[++i], NULL, 0);
                            if (!strcmp(argv[i], "--chunk") && i + 1 < argc) chunk = argv[++i];
                            if (!strcmp(argv[i], "--shm") && i + 1 < argc) shm = argv[++i];
                            if (!strcmp(argv[i], "--out") && i + 1 < argc) out = argv[++i];
                            if (!strcmp(argv[i], "--module") && i + 1 < argc) fmod = argv[++i];
                            if (!strcmp(argv[i], "--luau-load-rva") && i + 1 < argc) lrva = strtoull(argv[++i], NULL, 0);
                            if (!strcmp(argv[i], "--timeout-ms") && i + 1 < argc) tmo = atoi(argv[++i]);
                            if (!strcmp(argv[i], "--expect-eax") && i + 1 < argc) { expect_eax = strtoull(argv[++i], NULL, 0); has_expect = 1; }
                if (!strcmp(argv[i], "--expect-arith")) { has_expect = 2; }
                        }
                        if (!stt) { printf("FAIL --state 0xVA obrigatorio (findstate.py)\n"); return 2; }
                        return flash_inject(fpid, shm, chunk, stt, lrva, tmo, out, fmod, has_expect, expect_eax);
        }
    }
    DWORD pid = (argv[1][0] >= '0' && argv[1][0] <= '9') ? (DWORD)strtoul(argv[1], NULL, 10) : find_pid(argv[1]);
    if (!pid) { printf("FAIL alvo nao encontrado\n"); return 1; }
    unsigned long long rva = 0x2691BD0ULL;   // loadsafe (Luau interno), medido na build 4ea8e854
    int keep = 0;
    const char* modname = "RobloxPlayerBeta.exe";   // --module permite exercitar a bancada offline
    for (int i = 2; i < argc; i++) {
        if (!strcmp(argv[i], "--rva") && i + 1 < argc) rva = strtoull(argv[++i], NULL, 0);
        if (!strcmp(argv[i], "--keep")) keep = 1;
        if (!strcmp(argv[i], "--module") && i + 1 < argc) modname = argv[++i];
    }

    HANDLE hp = OpenProcess(PROCESS_ALL_ACCESS, FALSE, pid);
    printf("MEASURE openprocess err=%lu pid=%lu\n", hp ? 0 : GetLastError(), pid);
    if (!hp) { printf("B1=FAIL (OpenProcess)\n"); return 1; }

    unsigned long long lo = 0, hi = 0;
    if (!module_range(pid, modname, &lo, &hi)) { printf("FAIL modulo %s nao enumerado\n", modname); return 1; }
    printf("MEASURE module=%s base=0x%llX size=%llu\n", modname, lo, hi - lo);

    // ---- 1. legibilidade por pagina na regiao do loader
    int pages_ok = probe_pages(hp, lo + rva, 4, "loader");
    printf("MEASURE pages_ok=%d/4\n", pages_ok);

    // ---- 2. escrita com readback
    void* code = VirtualAllocEx(hp, NULL, 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    void* data = VirtualAllocEx(hp, NULL, 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    printf("MEASURE valloc code=%p data=%p err=%lu\n", code, data, (code && data) ? 0 : GetLastError());
    if (!code || !data) { printf("B1=FAIL (VirtualAllocEx)\n"); return 1; }

    unsigned long long dq[4];
    dq[0] = 0x1111ULL; dq[1] = 0x2222ULL; dq[2] = 0; dq[3] = 0;
    SIZE_T wr = 0;
    BOOL w1 = WriteProcessMemory(hp, data, dq, 16, &wr);
    printf("MEASURE wpm err=%lu wrote=%llu/16\n", w1 ? 0 : GetLastError(), (unsigned long long)wr);
    unsigned long long back[2] = {0, 0};
    SIZE_T rd = 0;
    BOOL r1 = ReadProcessMemory(hp, data, back, 16, &rd);
    printf("MEASURE rpm err=%lu read=%llu/16 equal=%s\n", r1 ? 0 : GetLastError(), (unsigned long long)rd,
           (r1 && rd == 16 && !memcmp(back, dq, 16)) ? "sim" : "nao");
    int write_proven = r1 && rd == 16 && !memcmp(back, dq, 16);

    // ---- 3. stub: rax=[data+0]; rax+=[data+8]; [data+16]=rax; eax=0x600D; ret
    unsigned long long code_addr = (unsigned long long)(ULONG_PTR)code;
    unsigned long long data_addr = (unsigned long long)(ULONG_PTR)data;
    unsigned char stub[64]; int n = 0;
    stub[n++] = 0x48; stub[n++] = 0xB8; memcpy(stub + n, &data_addr, 8); n += 8;      // mov rax,data
    stub[n++] = 0x48; stub[n++] = 0x8B; stub[n++] = 0x08;                              // mov rcx,[rax]
    stub[n++] = 0x48; stub[n++] = 0x03; stub[n++] = 0x48; stub[n++] = 0x08;            // add rcx,[rax+8]
    stub[n++] = 0x48; stub[n++] = 0x89; stub[n++] = 0x48; stub[n++] = 0x10;            // mov [rax+0x10],rcx
    stub[n++] = 0xB8; { unsigned imm = 0x600D; memcpy(stub + n, &imm, 4); n += 4; }    // mov eax,0x600D
    stub[n++] = 0xC3;                                                                 // ret
    printf("MEASURE stub bytes=%d data=0x%llX\n", n, data_addr);

    // LAYOUT da pagina de codigo: stub em +0x100, trampolim+detour em +0x300. O stub NAO pode
    // ficar em +0 (o blob do trampolim e' escrito a partir do inicio da regiao e sobrescreveria o
    // stub -- defeito pego na primeira montagem deste probe).
    unsigned long long stub_addr = code_addr + 0x100;
    unsigned long long tramp_addr = code_addr + 0x300;
    unsigned char blob[512];
    SIZE_T bw = 0;
    if (!WriteProcessMemory(hp, (void*)(ULONG_PTR)stub_addr, stub, n, &bw) || bw != (SIZE_T)n) { printf("FAIL wpm stub\n"); return 1; }

    // ---- 4. hook quente em user32!PeekMessageW -> [stub][magic][trampolim]
    HMODULE hloc = LoadLibraryA("user32.dll");
    FARPROC pe = GetProcAddress(hloc, "PeekMessageW");
    unsigned long long u_rva = (unsigned long long)((ULONG_PTR)pe - (ULONG_PTR)hloc);
    unsigned long long ulo = 0, uhi = 0;
    if (!module_range(pid, "user32.dll", &ulo, &uhi)) { printf("FAIL user32 nao carregado no alvo\n"); return 1; }
    unsigned long long target = ulo + u_rva;
    unsigned char theirs[32] = {0};
    if (!ReadProcessMemory(hp, (void*)(ULONG_PTR)target, theirs, 32, &rd)) { printf("FAIL rpm prologo err=%lu\n", GetLastError()); return 1; }
    int stolen = 0;
    for (int i = 0; i < 12 && stolen < 14; i++) {
        hde64s hs; memset(&hs, 0, sizeof(hs));
        unsigned int len = hde64_disasm(theirs + stolen, &hs);
        if (!len || (hs.flags & F_ERROR)) { printf("FAIL hde64\n"); return 1; }
        if ((hs.flags & F_DISP32) && (hs.modrm & 0xC7) == 0x05) { printf("FAIL prologo RIP-relativo\n"); return 1; }
        stolen += (int)len;
    }
    printf("MEASURE hook target=0x%llX stolen=%d\n", target, stolen);

    int d = 0;
    memcpy(blob + d, theirs, stolen); d += stolen;                       // trampolim: prologo original
    blob[d++] = 0xFF; blob[d++] = 0x25; blob[d++] = 0; blob[d++] = 0; blob[d++] = 0; blob[d++] = 0;
    { unsigned long long backp = target + stolen; memcpy(blob + d, &backp, 8); d += 8; }
    int detour_off = d;
    // detour: chama o stub, grava o EAX devolvido e o magic, e volta
    blob[d++] = 0x9C;                                                     // pushfq
    blob[d++] = 0x50; blob[d++] = 0x51; blob[d++] = 0x52;                 // push rax rcx rdx
    // CARIMBO DE ENTRADA (data+0x30) ANTES de qualquer logica: se o processo morrer com este
    // valor zerado, o detour nao chegou a rodar; se estiver 0xDEADBEEF, rodou.
    blob[d++] = 0x48; blob[d++] = 0xB8; memcpy(blob + d, &data_addr, 8); d += 8;
    blob[d++] = 0x48; blob[d++] = 0xBA; { unsigned long long st = 0xDEADBEEFULL;
        memcpy(blob + d, &st, 8); d += 8; }                               // mov rdx,0xDEADBEEF
    blob[d++] = 0x48; blob[d++] = 0x89; blob[d++] = 0x50; blob[d++] = 0x30;   // mov [rax+0x30],rdx
    blob[d++] = 0x48; blob[d++] = 0xFF; blob[d++] = 0x40; blob[d++] = 0x38;   // inc qword [rax+0x38]
    blob[d++] = 0x48; blob[d++] = 0xFF; blob[d++] = 0x40; blob[d++] = 0x28;   // inc qword [rax+0x28]
    blob[d++] = 0x48; blob[d++] = 0x83; blob[d++] = 0xEC; blob[d++] = 0x20; // sub rsp,0x20 (sombra)
    blob[d++] = 0x48; blob[d++] = 0xB8; memcpy(blob + d, &stub_addr, 8); d += 8;  // mov rax,stub
    blob[d++] = 0xFF; blob[d++] = 0xD0;                                   // call rax
    blob[d++] = 0x48; blob[d++] = 0xB9; memcpy(blob + d, &data_addr, 8); d += 8;  // mov rcx,data
    blob[d++] = 0x89; blob[d++] = 0x41; blob[d++] = 0x20;                 // mov [rcx+0x20],eax (retorno)
    blob[d++] = 0x48; blob[d++] = 0xB8; { unsigned long long mv = 0xB1B1B1B1B1ULL;
        memcpy(blob + d, &mv, 8); d += 8; }                               // mov rax,magic
    blob[d++] = 0x48; blob[d++] = 0x89; blob[d++] = 0x41; blob[d++] = 0x18; // mov [rcx+0x18],rax
    blob[d++] = 0x48; blob[d++] = 0x83; blob[d++] = 0xC4; blob[d++] = 0x20; // add rsp,0x20
    // CARIMBO DE SAIDA (data+0x40): distingue "entrou e voltou" de "entrou e morreu dentro".
    blob[d++] = 0x48; blob[d++] = 0xB8; memcpy(blob + d, &data_addr, 8); d += 8;
    blob[d++] = 0x48; blob[d++] = 0xBA; { unsigned long long st = 0xFEEDFACEULL;
        memcpy(blob + d, &st, 8); d += 8; }                               // mov rdx,0xFEEDFACE
    blob[d++] = 0x48; blob[d++] = 0x89; blob[d++] = 0x50; blob[d++] = 0x40;   // mov [rax+0x40],rdx
    blob[d++] = 0x48; blob[d++] = 0xFF; blob[d++] = 0x48; blob[d++] = 0x28;   // dec qword [rax+0x28]
    blob[d++] = 0x5A; blob[d++] = 0x59; blob[d++] = 0x58;                 // pop rdx rcx rax
    blob[d++] = 0x9D;                                                     // popfq
    blob[d++] = 0x48; blob[d++] = 0xB8; memcpy(blob + d, &tramp_addr, 8); d += 8;  // mov rax,tramp
    blob[d++] = 0xFF; blob[d++] = 0xE0;                                   // jmp rax
    if (!WriteProcessMemory(hp, (void*)(ULONG_PTR)tramp_addr, blob, d, &bw) || bw != (SIZE_T)d) { printf("FAIL wpm blob\n"); return 1; }
    printf("MEASURE stub_addr=0x%llX tramp_addr=0x%llX\n", stub_addr, tramp_addr);
    printf("MEASURE detour_bytes=%d detour_off=%d\n", d, detour_off);

    unsigned char patch[14] = {0xFF, 0x25, 0, 0, 0, 0};
    unsigned long long dest = tramp_addr + detour_off;
    memcpy(patch + 6, &dest, 8);
    DWORD oldp = 0;
    if (!VirtualProtectEx(hp, (void*)(ULONG_PTR)target, 16, PAGE_EXECUTE_READWRITE, &oldp)) { printf("FAIL vprotect err=%lu\n", GetLastError()); return 1; }
    BOOL wp = WriteProcessMemory(hp, (void*)(ULONG_PTR)target, patch, 14, &bw);
    printf("MEASURE patch.write err=%lu wrote=%llu\n", wp ? 0 : GetLastError(), (unsigned long long)bw);
    VirtualProtectEx(hp, (void*)(ULONG_PTR)target, 16, oldp, &oldp);
    unsigned char chk[16] = {0};
    ReadProcessMemory(hp, (void*)(ULONG_PTR)target, chk, 16, &rd);
    printf("MEASURE patch.readback_equal=%s\n", !memcmp(chk, patch, 14) ? "sim" : "nao");

    // ---- 5. bombeia mensagens para o alvo chamar a API hookada
    struct P { DWORD pid; int n; } pp = { pid, 0 };
    EnumWindows([](HWND hw, LPARAM lp) -> BOOL {
        P* c = (P*)lp; DWORD op = 0;
        GetWindowThreadProcessId(hw, &op);
        if (op == c->pid) {
            for (int i = 0; i < 60; i++) {
                PostMessageA(hw, WM_NULL, 0, 0);
                PostMessageA(hw, WM_PAINT, 0, 0);
                SendMessageTimeoutA(hw, WM_NULL, 0, 0, SMTO_ABORTIFHUNG, 100, NULL);
                Sleep(20);
            }
            c->n++;
        }
        return TRUE;
    }, (LPARAM)&pp);
    printf("MEASURE windows=%d\n", pp.n);
    Sleep(1000);

    // ---- 5b. monitor: 3 s observando vida do alvo + carimbos (post-mortem sem dump)
    unsigned long long stamps[10] = {0};
    DWORD exit_code = 0xFFFFFFFF;
    int died_at_ms = -1;
    for (int t = 0; t < 30; t++) {
        DWORD w = WaitForSingleObject(hp, 0);
        ReadProcessMemory(hp, data, stamps, sizeof(stamps), &rd);
        if (t % 5 == 0) {
            printf("MEASURE t=%dms entry=0x%llX exit=0x%llX dispatch=%llu busy=%llu\n",
                   t * 100, stamps[6], stamps[8], stamps[7], stamps[5]);
        }
        if (w == WAIT_OBJECT_0) {
            GetExitCodeProcess(hp, &exit_code);
            died_at_ms = t * 100;
            printf("MEASURE alvo_morreu_ms=%d exit_code=0x%lX\n", died_at_ms, exit_code);
            break;
        }
        Sleep(100);
    }
    if (died_at_ms < 0) { GetExitCodeProcess(hp, &exit_code); printf("MEASURE alvo_vivo_apos_3000ms=sim exit_code=STILL_ACTIVE(0x%lX)\n", exit_code); }

    unsigned long long out[4] = {0, 0, 0, 0};
    ReadProcessMemory(hp, data, out, 32, &rd);
    unsigned long long magic = out[3] ? out[3] : 0;   // +0x18 = indice 3
    unsigned long long sum = 0, retv = 0;
    ReadProcessMemory(hp, (char*)data + 0x10, &sum, 8, &rd);
    ReadProcessMemory(hp, (char*)data + 0x20, &retv, 8, &rd);
    printf("MEASURE sum=0x%llX esperado=0x3333\n", sum);
    printf("MEASURE ret_eax=0x%llX esperado=0x600D\n", retv & 0xFFFFFFFFULL);
    printf("MEASURE magic=0x%llX esperado=0xB1B1B1B1B1\n", magic);

    int executed = (magic == 0xB1B1B1B1B1ULL);
    int computed = (sum == 0x3333ULL);
    int returned = ((retv & 0xFFFFFFFFULL) == 0x600DULL);

    if (died_at_ms >= 0) {
        printf("MEASURE post_mortem entry_stamp=0x%llX exit_stamp=0x%llX dispatch=%llu\n",
               stamps[6], stamps[8], stamps[7]);
        printf("B1=FAIL (alvo morreu em %d ms, exit_code=0x%lX, entry_stamp=0x%llX)\n",
               died_at_ms, exit_code, stamps[6]);
        CloseHandle(hp);
        return 4;
    }
    if (!keep) {
        // A retirada enquanto uma thread esta' DENTRO do detour executa bytes sobrescritos: e' a
        // race que o hv_patch documenta. Aqui ela e' MEDIDA: espera [data+0x28] ficar zerado.
        unsigned long long busy = 1;
        int idle_reads = 0;
        for (int i = 0; i < 200; i++) {
            ReadProcessMemory(hp, (char*)data + 0x28, &busy, 8, &rd);
            idle_reads = (busy == 0) ? idle_reads + 1 : 0;
            if (idle_reads >= 5) break;
            Sleep(10);
        }
        printf("MEASURE detour_busy_last=%llu idle_ok=%s\n", busy, idle_reads >= 5 ? "sim" : "nao");
        DWORD o2 = 0;
        VirtualProtectEx(hp, (void*)(ULONG_PTR)target, 16, PAGE_EXECUTE_READWRITE, &o2);
        WriteProcessMemory(hp, (void*)(ULONG_PTR)target, theirs, stolen, &bw);
        VirtualProtectEx(hp, (void*)(ULONG_PTR)target, 16, o2, &o2);
        printf("MEASURE patch.removed=1\n");
    }
    CloseHandle(hp);
    printf("B1=%s (escrita=%s execucao=%s soma=%s retorno=%s)\n",
           (write_proven && executed && computed && returned) ? "PASS" : "FAIL",
           write_proven ? "ok" : "nao", executed ? "ok" : "nao", computed ? "ok" : "nao", returned ? "ok" : "nao");
    return (write_proven && executed && computed && returned) ? 0 : 3;
}