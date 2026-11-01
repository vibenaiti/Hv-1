// mo-wall.c — wall/radar v1 (modulo O): posicoes dos jogadores do Valorant
// via CE fisico (CR3-walk no driver; NAO usa APIs hooked pelo vgk).
// Offsets: iReignV/Valorant-Offsets (commit 2026-10-23, pos-patch 22/10).
// GWorld desde patch 12.10 = PONTEIRO DIRETO (decrypt key/state morreu).
// Uso: mo-wall.exe <pid> [interval_ms|scanworld|0x<WORLDVA>]
#include <windows.h>
#include <stdio.h>
#include <stdint.h>
#include <stdarg.h>
#include <math.h>
#include "mo_vanguard.h"

// --- offsets patch 22/10/2026 (iReignV) ---
#define OFF_GWORLD_RVA      0xD1CEB40   // world = *(base + RVA) (direto)
#define OFF_UWORLD_PTR      0xC0        // variante: world = *(*(base+RVA)+0xC0)
#define OFF_PERSISTENT_LVL  0x38
#define OFF_GAME_INSTANCE   0x1D8
#define OFF_LOCALPLAYERS    0x40
#define OFF_PLAYER_CTRL     0x38
#define OFF_PAWN            0x518
#define OFF_PLAYER_STATE    0x488
#define OFF_ROOT_COMPONENT  0x290
#define OFF_POSITION        0x170        // FVector float x3
#define OFF_TEAM_COMPONENT  0x6A8
#define OFF_TEAM_ID         0xE8
#define OFF_DORMANT         0x225
#define OFF_ACTOR_ARRAY     0xA0
#define OFF_ACTORS_COUNT    0xA8
#define OFF_DAMAGE_HANDLER  0xC70
#define OFF_HEALTH          0x200

static HANDLE g_h = INVALID_HANDLE_VALUE;
static uint32_t g_pid = 0;

static int mo_open(void)
{
    g_h = CreateFileA("\\\\.\\NUL", GENERIC_READ | GENERIC_WRITE,
                      FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                      OPEN_EXISTING, 0, NULL);
    return g_h != INVALID_HANDLE_VALUE;
}

static int mo_read(uint64_t va, void* out, uint32_t size)
{
    MO_CHEAT_RW_REQUEST* req;
    MO_CHEAT_RW_RESPONSE* res;
    uint32_t resSize = (uint32_t)(sizeof(MO_CHEAT_RW_RESPONSE) + size);
    DWORD ret = 0;
    BOOL ok;
    req = (MO_CHEAT_RW_REQUEST*)calloc(1, sizeof(*req) + size);
    res = (MO_CHEAT_RW_RESPONSE*)calloc(1, resSize);
    if (!req || !res) { free(req); free(res); return 0; }
    req->Magic = MO_REQUEST_MAGIC;
    req->ProcessId = g_pid;
    req->Address = va;
    req->Size = size;
    ok = DeviceIoControl(g_h, MO_IOCTL_CHEAT_READ, req, sizeof(*req) + size,
                         res, resSize, &ret, NULL);
    if (ok && res->Status == 0 && res->Transferred == size)
        memcpy(out, res->Data, size);
    else ok = FALSE;
    free(req);
    free(res);
    return ok == TRUE;
}

static uint64_t mo_read64(uint64_t va) { uint64_t v = 0; mo_read(va, &v, 8); return v; }
static uint8_t  mo_read8 (uint64_t va) { uint8_t v = 0;  mo_read(va, &v, 1); return v; }
static uint32_t mo_read32(uint64_t va) { uint32_t v = 0; mo_read(va, &v, 4); return v; }
static float    mo_readf (uint64_t va) { float v = 0;    mo_read(va, &v, 4); return v; }

static int is_ptr(uint64_t v) { return v > 0x10000 && v < 0x7FFFFFFFFFFF; }

static void usage(void)
{
    fprintf(stderr,
        "uso: mo-wall.exe <pid> [modo]\n"
        "  modos: (sem modo)        wall via gamestate/actors [interval_ms]\n"
        "         scanworld          varredura estrutural p/ achar UWorld\n"
        "         0x<WORLDVA>         world fornecido (pula resolucao)\n"
        "         radar 0x<arrayVA> [maxEntries]   loop 500ms, Ctrl+C sai\n"
        "         radar @<arquivo>    PAGINADO 4KiB (default): delta+resumo por tick;\n"
        "                             parse do arquivo ANTES do canal; Ctrl+C sai\n"
        "         radar @<arquivo> scalar   modo escalar legado (1 ioctl/12B por endereco)\n"
        "         radar @<arquivo> full     paginado, amostra completa a cada tick\n"
        "         findpos             sweep banda heap observada (atual 0x26100000000..0x26300000000),\n"
        "                             sem args; grava C:\\hv\\logs\\comps.txt\n"
        "         findarray           acha array de componentes (legado, v1 falhou)\n"
        "         tr <va> <size>      teste de leitura por tamanho\n"
        "         dumpall [full] <out>  dump da banda heap (full = 0x100..0x300)\n"
        "         graph <va> | graph2 <va>   BFS d3 de objetos -> graph.bin\n"
        "  sem pid: selftest        harness sintetico ST1..ST7 (sem canal/jogo)\n");
}

// ---- 004: radar @file paginado — agrupamento por pagina 4KiB ----
// enderecos parseados (global: parse ocorre ANTES de mo_open, uso apos attach)
static uint64_t g_raddrs[32768];
static const uint64_t* g_sort_addrs;

// comparador por pagina (addr>>12): subtracao apenas em uint64, ramificacao
// -1/0/1 — NUNCA (int)(a-b) (overflow de sinal).
static int cmp_page_idx(const void* pa, const void* pb)
{
    uint32_t ia = *(const uint32_t*)pa;
    uint32_t ib = *(const uint32_t*)pb;
    uint64_t a = g_sort_addrs[ia] >> 12;
    uint64_t b = g_sort_addrs[ib] >> 12;
    if (a < b) return -1;
    if (a > b) return 1;
    return 0;
}

// Constroi idx ordenado por pagina e a tabela de paginas (ordem de primeira
// ocorrencia apos o sort = paginas crescentes). Retorna uniquePages.
// Todo acesso guardado por n/cap (contadores reais).
static uint32_t build_page_table(const uint64_t* addrs, uint32_t n, uint32_t* idx,
                                 uint64_t* pageBase, uint32_t* pageStart,
                                 uint32_t* pageCount, uint32_t cap)
{
    uint32_t i, p = 0;
    for (i = 0; i < n; i++) idx[i] = i;
    g_sort_addrs = addrs;
    qsort(idx, n, sizeof(uint32_t), cmp_page_idx);
    for (i = 0; i < n && p < cap; i++) {
        uint64_t pg = addrs[idx[i]] >> 12;
        if (p == 0 || pg != (pageBase[p - 1] >> 12)) {
            pageBase[p] = pg << 12;
            pageStart[p] = i;
            pageCount[p] = 1;
            p++;
        } else {
            pageCount[p - 1]++;
        }
    }
    return p;
}

typedef int (*MO_READFN)(uint64_t va, void* out, uint32_t size);

// Fase de leitura de um tick paginado (mesma funcao do selftest — ST1..ST6
// exercitam ESTE codigo). Fail-closed: pagina falha/leitura falha/NaN =
// entrada sem valor (hasCur[i]=0); NUNCA zero-fill nem reuse de tick anterior.
static void radar_tick_read(MO_READFN rfn, const uint64_t* addrs, uint32_t n,
                            const uint32_t* idx, const uint64_t* pageBase,
                            const uint32_t* pageStart, const uint32_t* pageCount,
                            uint32_t uniquePages,
                            float (*cur)[3], uint8_t* hasCur,
                            uint32_t* pageReads, uint32_t* failedPages,
                            uint32_t* crossPage)
{
    static uint8_t page[4096];   // buffer estatico, sem malloc no hot path
    uint32_t p, k;
    *pageReads = 0;
    *failedPages = 0;
    *crossPage = 0;
    memset(hasCur, 0, n);
    for (p = 0; p < uniquePages; p++) {
        if (!rfn(pageBase[p], page, 4096)) {
            (*failedPages)++;
            continue;   // todos os membros da pagina ficam sem valor
        }
        (*pageReads)++;
        for (k = pageStart[p]; k < pageStart[p] + pageCount[p]; k++) {
            uint32_t i = idx[k];
            uint64_t a = addrs[i];
            uint32_t off = (uint32_t)(a & 0xFFF);
            float v[3];
            if (off + 12 <= 4096) {
                memcpy(v, page + off, 12);
            } else {
                // cross-page: 2 leituras escalares, nunca fora de [a, a+12)
                uint32_t b1 = 4096 - off;
                uint8_t tmp[12];
                (*crossPage)++;
                if (!rfn(a, tmp, b1)) continue;
                if (!rfn(a + b1, tmp + b1, 12 - b1)) continue;
                memcpy(v, tmp, 12);
            }
            if (!(v[0] == v[0]) || !(v[1] == v[1]) || !(v[2] == v[2]))
                continue;   // NaN = sem valor
            cur[i][0] = v[0];
            cur[i][1] = v[1];
            cur[i][2] = v[2];
            hasCur[i] = 1;
        }
    }
}

// 004R: stdout global permanece _IONBF para os comandos interativos. Somente o
// hot path textual do radar paginado agrega linhas em memoria; uma unica escrita
// por ~1MiB evita milhares de writes no pipe/arquivo sem mudar o formato.
#define RADAR_LOG_CAP   (1024U * 1024U)
#define RADAR_LOG_SLACK 512U
static char g_radarLog[RADAR_LOG_CAP];
static size_t g_radarLogLen;
static int g_radarLogError;

static void radar_log_flush(void)
{
    if (g_radarLogLen) {
        if (fwrite(g_radarLog, 1, g_radarLogLen, stdout) != g_radarLogLen)
            g_radarLogError = 1;
        g_radarLogLen = 0;
    }
}

static void radar_logf(const char* fmt, ...)
{
    size_t remaining;
    int written;
    va_list ap;
    if (g_radarLogLen > RADAR_LOG_CAP - RADAR_LOG_SLACK)
        radar_log_flush();
    remaining = RADAR_LOG_CAP - g_radarLogLen;
    va_start(ap, fmt);
    written = vsnprintf(g_radarLog + g_radarLogLen, remaining, fmt, ap);
    va_end(ap);
    if (written < 0 || (size_t)written >= remaining) {
        // Nunca aceitar linha truncada silenciosamente: o tick emite INVARIANT.
        g_radarLogError = 1;
        return;
    }
    g_radarLogLen += (size_t)written;
}

// valida candidato a UWorld — tolerante a 2 layouts (gi 0x1A8|0x1D8,
// count 0xA8|0xB8): o patch 22/10 diverge das fontes publicas.
static int valid_world(uint64_t w)
{
    uint64_t pl, gi, arr;
    uint32_t cntA8, cntB8;
    if (!is_ptr(w)) return 0;
    pl = mo_read64(w + OFF_PERSISTENT_LVL);
    if (!is_ptr(pl)) return 0;
    gi = mo_read64(w + OFF_GAME_INSTANCE);
    if (!is_ptr(gi)) {
        gi = mo_read64(w + 0x1A8);
        if (!is_ptr(gi)) return 0;
    }
    arr = mo_read64(pl + OFF_ACTOR_ARRAY);
    cntA8 = mo_read32(pl + 0xA8);
    cntB8 = mo_read32(pl + 0xB8);
    if (!is_ptr(arr)) return 0;
    if ((cntA8 > 0 && cntA8 < 20000) || (cntB8 > 0 && cntB8 < 20000)) return 1;
    return 0;
}

static uint64_t resolve_world(uint64_t base)
{
    uint64_t w1 = mo_read64(base + OFF_GWORLD_RVA);
    uint64_t w2 = is_ptr(w1) ? mo_read64(w1 + OFF_UWORLD_PTR) : 0;
    if (valid_world(w1)) { printf("world direto: 0x%llX\n", w1); return w1; }
    if (is_ptr(w2) && valid_world(w2)) { printf("world via +0xC0: 0x%llX\n", w2); return w2; }
    printf("gworld direto falhou (raw=0x%llX viaC0=0x%llX)\n", w1, w2);
    return 0;
}

// ---- 004: selftest — harness sintetico deterministico (sem canal/jogo) ----
// Paginas sinteticas: A=validos, B=NaN num offset, C=falha, D/E=cross-page.
#define ST_BASE 0x100000000ULL
static uint8_t st_pgA[4096], st_pgB[4096], st_pgD[4096], st_pgE[4096];
static uint32_t st_scalar_reads;

static int st_read(uint64_t va, void* out, uint32_t size)
{
    if (size < 4096) st_scalar_reads++;
    if (va >= ST_BASE && va + size <= ST_BASE + 0x1000) {
        memcpy(out, st_pgA + (va - ST_BASE), size); return 1;
    }
    if (va >= ST_BASE + 0x1000 && va + size <= ST_BASE + 0x2000) {
        memcpy(out, st_pgB + (va - ST_BASE - 0x1000), size); return 1;
    }
    if (va >= ST_BASE + 0x2000 && va < ST_BASE + 0x3000) return 0;  // pagina C: falha
    if (va >= ST_BASE + 0x3000 && va + size <= ST_BASE + 0x4000) {
        memcpy(out, st_pgD + (va - ST_BASE - 0x3000), size); return 1;
    }
    if (va >= ST_BASE + 0x4000 && va + size <= ST_BASE + 0x5000) {
        memcpy(out, st_pgE + (va - ST_BASE - 0x4000), size); return 1;
    }
    return 0;
}

static void st_put3(uint8_t* pg, uint32_t off, float x, float y, float z)
{
    memcpy(pg + off, &x, 4);
    memcpy(pg + off + 4, &y, 4);
    memcpy(pg + off + 8, &z, 4);
}

static int st_eq3(const float* v, float x, float y, float z)
{
    return memcmp(&v[0], &x, 4) == 0 && memcmp(&v[1], &y, 4) == 0 &&
           memcmp(&v[2], &z, 4) == 0;
}

static int selftest(void)
{
    static uint64_t addrs[8];
    static uint32_t idx[8];
    static uint64_t pageBase[8];
    static uint32_t pageStart[8], pageCount[8];
    static float cur[8][3];
    static uint8_t hasCur[8];
    int seen[8] = { 0 };
    uint32_t n = 6, uniquePages, pageReads, failedPages, crossPage, k;
    float nanf;
    uint32_t nanbits = 0x7FC00000;
    memcpy(&nanf, &nanbits, 4);

    // buffers sinteticos zero-init antes de preencher os offsets usados
    memset(st_pgA, 0, sizeof(st_pgA));
    memset(st_pgB, 0, sizeof(st_pgB));
    memset(st_pgD, 0, sizeof(st_pgD));
    memset(st_pgE, 0, sizeof(st_pgE));
    st_scalar_reads = 0;

    st_put3(st_pgA, 0x000, 1000.0f, 2000.5f, 300.25f);    // addr[0]
    st_put3(st_pgA, 0x020, -5000.0f, 1500.0f, 999.0f);    // addr[2]
    st_put3(st_pgA, 0x040, 3.0f, -4.0f, 5.0f);            // addr[4]
    st_put3(st_pgB, 0x000, nanf, 1.0f, 2.0f);             // addr[3]: NaN
    // addr[5] cross-page em D+0xFF8: 8B em D (x,y), 4B em E (z)
    st_put3(st_pgD, 0xFF8, 7000.0f, -8000.0f, 0.0f);
    st_put3(st_pgE, 0x000, 123.5f, 0.0f, 0.0f);

    // ordem propositalmente nao ordenada por pagina (A, C, A, B, A, D)
    addrs[0] = ST_BASE + 0x000;
    addrs[1] = ST_BASE + 0x2000 + 0x010;   // pagina C (falha)
    addrs[2] = ST_BASE + 0x020;
    addrs[3] = ST_BASE + 0x1000 + 0x000;   // NaN
    addrs[4] = ST_BASE + 0x040;
    addrs[5] = ST_BASE + 0x3000 + 0xFF8;   // cross-page D->E

    uniquePages = build_page_table(addrs, n, idx, pageBase, pageStart,
                                   pageCount, 8);

    // ST1: indice original preservado — idx e' permutacao de 0..n-1 e a
    // ordenacao por pagina e' nao-decrescente; cobertura A,B,C,D = 4 paginas.
    for (k = 0; k < n; k++) {
        if (idx[k] >= n || seen[idx[k]]) {
            printf("selftest: ST1 FAIL (idx[%u]=%u invalido/duplicado)\n", k, idx[k]);
            return 1;
        }
        seen[idx[k]] = 1;
        if (k && (addrs[idx[k]] >> 12) < (addrs[idx[k - 1]] >> 12)) {
            printf("selftest: ST1 FAIL (ordem de pagina)\n");
            return 1;
        }
    }
    if (uniquePages != 4) {
        printf("selftest: ST1 FAIL (uniquePages=%u esperado 4)\n", uniquePages);
        return 1;
    }

    radar_tick_read(st_read, addrs, n, idx, pageBase, pageStart, pageCount,
                    uniquePages, cur, hasCur, &pageReads, &failedPages,
                    &crossPage);

    // ST2: extracao bit-a-bit contra os sinteticos (indices originais)
    if (!hasCur[0] || !st_eq3(cur[0], 1000.0f, 2000.5f, 300.25f) ||
        !hasCur[2] || !st_eq3(cur[2], -5000.0f, 1500.0f, 999.0f) ||
        !hasCur[4] || !st_eq3(cur[4], 3.0f, -4.0f, 5.0f)) {
        printf("selftest: ST2 FAIL (valor extraido diverge do sintetico)\n");
        return 1;
    }
    // ST3: entrada NaN descartada (sem valor)
    if (hasCur[3]) {
        printf("selftest: ST3 FAIL (NaN nao descartado)\n");
        return 1;
    }
    // ST4: pagina falha = nenhum membro com valor; failedPages==1 e o
    // invariante pageReads+failedPages==uniquePages vale
    if (hasCur[1] || failedPages != 1 || pageReads + failedPages != uniquePages) {
        printf("selftest: ST4 FAIL (hasCur[1]=%u failedPages=%u pageReads=%u uniquePages=%u)\n",
               hasCur[1], failedPages, pageReads, uniquePages);
        return 1;
    }
    // ST5: cross-page extraido corretamente via 2 leituras escalares
    if (!hasCur[5] || !st_eq3(cur[5], 7000.0f, -8000.0f, 123.5f) ||
        crossPage != 1 || st_scalar_reads != 2) {
        printf("selftest: ST5 FAIL (hasCur[5]=%u crossPage=%u scalarReads=%u)\n",
               hasCur[5], crossPage, st_scalar_reads);
        return 1;
    }
    // ST6: bounds por construcao — todo extraido em pagina tem off+12<=4096;
    // o cross-page (off+12>4096) NUNCA foi lido do buffer de pagina
    for (k = 0; k < n; k++) {
        uint32_t off = (uint32_t)(addrs[k] & 0xFFF);
        if (k == 5) {
            if (off + 12 <= 4096) {
                printf("selftest: ST6 FAIL (cross-page deveria exceder o bound)\n");
                return 1;
            }
        } else if (off + 12 > 4096) {
            printf("selftest: ST6 FAIL (off+12>4096 em entrada nao-cross)\n");
            return 1;
        }
    }
    // ST7: o buffer 004R preserva byte a byte o formato textual do radar e
    // nao escreve nada antes do flush (o teste restaura o estado sem I/O).
    {
        static const char expected[] =
            "[  3] 0x261C3521200 pos=(1000, 2001, 300)\n";
        size_t savedLen = g_radarLogLen;
        int savedError = g_radarLogError;
        g_radarLogLen = 0;
        g_radarLogError = 0;
        radar_logf("[%3d] 0x%llX pos=(%.0f, %.0f, %.0f)\n",
                   3, 0x261C3521200ULL, 1000.0f, 2001.0f, 300.0f);
        if (g_radarLogError || g_radarLogLen != sizeof(expected) - 1 ||
            memcmp(g_radarLog, expected, sizeof(expected) - 1) != 0) {
            printf("selftest: ST7 FAIL (formato do buffer divergente)\n");
            return 1;
        }
        g_radarLogLen = savedLen;
        g_radarLogError = savedError;
    }
    printf("selftest: ST1..ST7 PASS\n");
    return 0;
}

int main(int argc, char** argv)
{
    MO_CHEAT_ATTACH_REQUEST areq;
    MO_CHEAT_ATTACH_RESPONSE ares;
    DWORD ret = 0;
    uint64_t world = 0, gi, lp, pc, my_pawn;
    int my_team = -1;
    int interval = 500;
    int scanMode;
    int radarFile = 0, radarScalar = 0, radarFull = 0;
    const char* radarPath = NULL;
    int n = 0;

    if (argc < 2) {
        usage();
        return 1;
    }
    setvbuf(stdout, NULL, _IONBF, 0);
    if (_stricmp(argv[1], "selftest") == 0)
        return selftest();   // sem pid, sem canal, sem jogo
    scanMode = (argc > 2 && _stricmp(argv[2], "scanworld") == 0);
    g_pid = (uint32_t)strtoul(argv[1], NULL, 0);
    if (argc > 2 && argv[2][0] != '0' && !scanMode) interval = atoi(argv[2]);

    // 004: radar @file — ORDEM OBRIGATORIA: (0) validar argv[4]; (1) parsear
    // o arquivo; (2) so' entao abrir canal. Falha em (0)/(1) = exit 1 SEM canal.
    if (argc > 3 && _stricmp(argv[2], "radar") == 0 && argv[3][0] == '@') {
        radarFile = 1;
        radarPath = argv[3] + 1;
        if (argc > 5) { usage(); return 1; }
        if (argc == 5) {
            if (_stricmp(argv[4], "scalar") == 0) radarScalar = 1;
            else if (_stricmp(argv[4], "full") == 0) radarFull = 1;
            else { usage(); return 1; }
        }
        {
            FILE* f = fopen(radarPath, "r");
            char line[128];
            uint32_t ignored = 0;
            if (!f) { printf("sem arquivo %s\n", radarPath); return 1; }
            while (fgets(line, sizeof(line), f) && n < 32768) {
                uint64_t a = _strtoui64(line, NULL, 16);
                if (a) g_raddrs[n++] = a;
                else ignored++;
            }
            fclose(f);
            printf("radarfile: n=%d enderecos (%u linhas invalidas ignoradas) de %s\n",
                   n, ignored, radarPath);
        }
    }

    if (!mo_open()) { fprintf(stderr, "canal falhou\n"); return 1; }

    memset(&areq, 0, sizeof(areq));
    areq.Magic = MO_REQUEST_MAGIC;
    areq.ProcessId = g_pid;
    if (!DeviceIoControl(g_h, MO_IOCTL_CHEAT_ATTACH, &areq, sizeof(areq),
                         &ares, sizeof(ares), &ret, NULL) || ares.Status != 0) {
        fprintf(stderr, "attach falhou status=%u\n", ares.Status); return 1;
    }
    printf("attach ok base=0x%llX\n", ares.BaseAddress);

    if (radarFile && radarScalar) {
        // modo escalar (diagnostico): comportamento verbatim do e01ba00 —
        // 1 leitura de 12B por endereco por tick, amostra completa sempre.
        printf("radarfile-escalar: n=%d enderecos de %s (Ctrl+C sai)\n", n, radarPath);
        for (;;) {
            int i;
            printf("--- tick ---\n");
            for (i = 0; i < n; i++) {
                float v[3];
                if (!mo_read(g_raddrs[i], v, 12)) continue;
                if (!(v[0] == v[0]) || !(v[1] == v[1]) || !(v[2] == v[2])) continue;
                printf("[%3d] 0x%llX pos=(%.0f, %.0f, %.0f)\n", i, g_raddrs[i], v[0], v[1], v[2]);
            }
            Sleep(500);
        }
    }

    if (radarFile) {
        // radar PAGINADO (default; "full" forca amostra completa por tick):
        // 1 leitura de 4096B por pagina unica; extracao por offset; delta+resumo.
        static uint32_t idx[32768];
        static uint64_t pageBase[32768];
        static uint32_t pageStart[32768], pageCount[32768];
        static float cur[32768][3], prev[32768][3];   // static = zero-init
        static uint8_t hasCur[32768], hasPrev[32768];
        uint32_t uniquePages, tick = 0;
        LARGE_INTEGER freq, t0, t1, t2;
        uniquePages = build_page_table(g_raddrs, (uint32_t)n, idx, pageBase,
                                       pageStart, pageCount, 32768);
        printf("radarfile-paginas: uniquePages=%u modo=%s (Ctrl+C sai)\n",
               uniquePages, radarFull ? "full" : "delta");
        QueryPerformanceFrequency(&freq);
        for (;;) {
            uint32_t pageReads, failedPages, crossPage;
            uint32_t changed = 0, gained = 0, dropped = 0;
            double readMs, logMs, tickMs;
            int i;
            tick++;
            QueryPerformanceCounter(&t0);
            radar_tick_read(mo_read, g_raddrs, (uint32_t)n, idx, pageBase,
                            pageStart, pageCount, uniquePages, cur, hasCur,
                            &pageReads, &failedPages, &crossPage);
            QueryPerformanceCounter(&t1);
            readMs = (double)(t1.QuadPart - t0.QuadPart) * 1000.0 /
                     (double)freq.QuadPart;
            radar_logf("--- tick ---\n");
            for (i = 0; i < n; i++) {
                if (hasCur[i]) {
                    if (tick == 1 || radarFull) {
                        // amostra completa: formato identico ao escalar
                        radar_logf("[%3d] 0x%llX pos=(%.0f, %.0f, %.0f)\n",
                                   i, g_raddrs[i], cur[i][0], cur[i][1], cur[i][2]);
                        if (tick > 1) {
                            if (!hasPrev[i]) gained++;
                            else if (cur[i][0] != prev[i][0] ||
                                     cur[i][1] != prev[i][1] ||
                                     cur[i][2] != prev[i][2]) changed++;
                        }
                    } else if (!hasPrev[i]) {
                        radar_logf("[%3d] 0x%llX pos=? -> (%.0f, %.0f, %.0f)\n",
                                   i, g_raddrs[i], cur[i][0], cur[i][1], cur[i][2]);
                        gained++;
                    } else if (cur[i][0] != prev[i][0] ||
                               cur[i][1] != prev[i][1] ||
                               cur[i][2] != prev[i][2]) {
                        radar_logf("[%3d] 0x%llX pos=(%.0f, %.0f, %.0f) -> (%.0f, %.0f, %.0f)\n",
                                   i, g_raddrs[i], prev[i][0], prev[i][1], prev[i][2],
                                   cur[i][0], cur[i][1], cur[i][2]);
                        changed++;
                    }
                } else if (hasPrev[i]) {
                    dropped++;   // fail-closed: pulada, NUNCA impressa como zero
                }
                if (hasCur[i]) {
                    prev[i][0] = cur[i][0];
                    prev[i][1] = cur[i][1];
                    prev[i][2] = cur[i][2];
                }
                hasPrev[i] = hasCur[i];
            }
            radar_log_flush();  // I/O entra em logMs/tickMs; resumo fica fora, como antes.
            QueryPerformanceCounter(&t2);
            logMs = (double)(t2.QuadPart - t1.QuadPart) * 1000.0 /
                    (double)freq.QuadPart;
            tickMs = (double)(t2.QuadPart - t0.QuadPart) * 1000.0 /
                     (double)freq.QuadPart;
            if (g_radarLogError) {
                printf("INVARIANT: radar log format/I/O failure\n");
                g_radarLogError = 0;
            }
            if (pageReads + failedPages != uniquePages)
                printf("INVARIANT: pageReads(%u)+failedPages(%u)!=uniquePages(%u)\n",
                       pageReads, failedPages, uniquePages);
            if (pageReads > uniquePages)
                printf("INVARIANT: pageReads(%u)>uniquePages(%u)\n",
                       pageReads, uniquePages);
            printf("tick: addresses=%d uniquePages=%u scalarIoctlEquivalent=%d pageReads=%u failedPages=%u crossPage=%u changed=%u gained=%u dropped=%u readMs=%.1f logMs=%.1f tickMs=%.1f\n",
                   n, uniquePages, n, pageReads, failedPages, crossPage,
                   changed, gained, dropped, readMs, logMs, tickMs);
            Sleep(500);
        }
    }

    if (argc > 2 && _stricmp(argv[2], "radar") == 0 && argc > 3) {
        // radar v1: itera o array de componentes (descoberto via calibracao)
        // e imprime posicoes nao-zero. uso: mo-wall <pid> radar 0x<arrayVA> [maxEntries]
        uint64_t arr = _strtoui64(argv[3], NULL, 16);
        int maxE = (argc > 4) ? atoi(argv[4]) : 300;
        printf("radar: array=0x%llX max=%d (Ctrl+C sai)\n", arr, maxE);
        for (;;) {
            int i, n = 0;
            printf("--- tick ---\n");
            for (i = 0; i < maxE; i++) {
                uint64_t comp = mo_read64(arr + (uint64_t)i * 8);
                float x, y, z;
                if (!is_ptr(comp)) continue;
                x = mo_readf(comp + 0x3D0);
                y = mo_readf(comp + 0x3D4);
                z = mo_readf(comp + 0x3D8);
                if (x == 0.0f && y == 0.0f && z == 0.0f) continue;
                if (!(x==x) || !(y==y) || !(z==z)) continue;  // NaN
                if (fabsf(x) < 50 && fabsf(y) < 50 && fabsf(z) < 50) continue; // ~zero
                if (fabsf(x) > 50000 || fabsf(y) > 50000 || fabsf(z) > 50000) continue;
                printf("[%3d] comp=0x%llX pos=(%.0f, %.0f, %.0f)\n", i, comp, x, y, z);
                n++;
            }
            printf("tick: %d posicoes\n", n);
            Sleep(500);
        }
    }

    if (argc > 2 && _stricmp(argv[2], "findarray") == 0) {
        // Localiza o array de componentes SEM dump/diff:
        // pass1: sweep da banda em chunks de 1MB, achando runs de slots
        //        consecutivos (tolerancia 8 de gap) que apontam p/ a banda.
        // pass2: p/ cada run, probe float3 em target+0x3D0; run com >=5
        //        componentes validos = array do radar.
        uint64_t va, startVa = 0x26100000000ULL, endVa = 0x26300000000ULL;
        static uint8_t chunk[0x100000];
        struct { uint64_t slot; uint64_t target; } runs[4096];
        uint32_t runLen[4096];
        int nRuns = 0;
        uint64_t iter = 0;
        printf("findarray: sweep banda 0x%llX..0x%llX\n", startVa, endVa);
        for (va = startVa; va < endVa && nRuns < 4000; va += sizeof(chunk)) {
            uint64_t off;
            uint64_t runStart = 0, lastSlot = 0; uint32_t runN = 0;
            iter++;
            if ((iter & 0x3FF) == 0) printf("  ... 0x%llX runs=%d\n", va, nRuns);
            if (!mo_read(va, chunk, sizeof(chunk))) continue;
            for (off = 0; off + 8 <= sizeof(chunk); off += 8) {
                uint64_t v = *(uint64_t*)(chunk + off);
                int ok = (v >= 0x1B000000000ULL && v < 0x1C000000000ULL && (v & 7) == 0);
                if (ok) {
                    if (runN == 0) { runStart = va + off; runN = 1; }
                    else if (va + off - lastSlot <= 8 * 8) runN++;   // gap <=8 slots
                    else {
                        if (runN >= 8 && nRuns < 4096) { runs[nRuns].slot = runStart; runLen[nRuns] = runN; nRuns++; }
                        runStart = va + off; runN = 1;
                    }
                    lastSlot = va + off;
                }
            }
            if (runN >= 8 && nRuns < 4096) { runs[nRuns].slot = runStart; runLen[nRuns] = runN; nRuns++; }
        }
        printf("findarray: %d runs candidatos, probing +0x3D0...\n", nRuns);
        {
            int r, best = -1; uint32_t bestN = 0;
            for (r = 0; r < nRuns; r++) {
                uint32_t i, valid = 0;
                uint64_t firstComp = 0;
                for (i = 0; i < runLen[r] && i < 512; i++) {
                    uint64_t v = mo_read64(runs[r].slot + (uint64_t)i * 8);
                    float x, y, z;
                    if (!(v >= 0x1B000000000ULL && v < 0x1C000000000ULL && (v & 7) == 0)) continue;
                    x = mo_readf(v + 0x3D0); y = mo_readf(v + 0x3D4); z = mo_readf(v + 0x3D8);
                    if (!(x == x) || !(y == y) || !(z == z)) continue;
                    if (fabsf(x) < 50 || fabsf(y) < 50) continue;
                    if (fabsf(x) > 60000 || fabsf(y) > 60000) continue;
                    if (z < -2000 || z > 10000) continue;
                    if (!firstComp) firstComp = v;
                    valid++;
                }
                if (valid >= 5) {
                    printf("run slot=0x%llX len=%u valid=%u firstComp=0x%llX\n",
                           runs[r].slot, runLen[r], valid, firstComp);
                    if (valid > bestN) { bestN = valid; best = r; }
                }
            }
            if (best >= 0)
                printf("ARRAY=0x%llX n=%u  ->  rode: mo-wall %u radar 0x%llX\n",
                       runs[best].slot, bestN, g_pid, runs[best].slot);
            else
                printf("findarray: nenhum array com >=5 componentes\n");
        }
        return 0;
    }

    if (argc > 2 && _stricmp(argv[2], "findpos") == 0) {
        // Scan direto por POSICOES: sweep da banda; a cada 16 bytes le um
        // float3 e aplica a assinatura do Range (|x|,|y| 500..60000,
        // z 100..6000, finitos). Componentes de cena ficam alocados juntos,
        // entao o chunk com burst de hits = regiao das posicoes.
        // Saida: C:\hv\logs\comps.txt (enderecos p/ "radar @comps.txt").
        // Banda observada neste boot/PID via scandata (heap 0x261..0x262).
        // Nao e' constante entre entradas; recalibrar quando nao houver paginas.
        uint64_t va, startVa = 0x26100000000ULL, endVa = 0x26300000000ULL;
        static uint8_t chunk[0x100000];
        static uint32_t chunkHits[65536];
        static struct { uint64_t va; float x, y, z; } hits[32768];
        uint32_t nHits = 0, ci = 0;
        uint64_t iter = 0, readErrors = 0, chunkErrors = 0;
        uint64_t ioctls = 0, bytesRead = 0;   // 004: instrumentacao
        LARGE_INTEGER fq, s0, s1;
        double sweepMs;
        printf("findpos: sweep banda 0x%llX..0x%llX chunk=0x100000 fallback=0x1000\n", startVa, endVa);
        QueryPerformanceFrequency(&fq);
        QueryPerformanceCounter(&s0);
        for (va = startVa; va < endVa; va += sizeof(chunk), ci++) {
            uint32_t sub;
            int whole;
            iter++;
            ioctls++;   // 1 ioctl por chunk de 1MB (tentativa)
            whole = mo_read(va, chunk, sizeof(chunk));
            if (whole) bytesRead += sizeof(chunk);
            else chunkErrors++;
            if ((iter & 0x3FF) == 0)
                printf("  ... 0x%llX hits=%u pageErrs=%llu chunkErrs=%llu\n",
                       va, nHits, readErrors, chunkErrors);
            // O canal fisico falha o chunk inteiro se uma pagina nao existir.
            // Refazer apenas esses chunks pagina a pagina; nunca tratar falha
            // como bytes zero nem varrer fora da banda observada.
            for (sub = 0; sub < sizeof(chunk); sub += 0x1000) {
                uint64_t off, end = (uint64_t)sub + 0x1000;
                if (!whole) {
                    ioctls++;   // 1 ioctl por tentativa de pagina do fallback
                    if (!mo_read(va + sub, chunk + sub, 0x1000)) {
                        readErrors++;
                        continue;
                    }
                    bytesRead += 0x1000;
                }
                for (off = sub; off + 12 <= end; off += 16) {
                    float x = *(float*)(chunk + off);
                    float y = *(float*)(chunk + off + 4);
                    float z = *(float*)(chunk + off + 8);
                    float ax = fabsf(x), ay = fabsf(y);
                    if (!(x == x) || !(y == y) || !(z == z)) continue;
                    if (ax < 500 || ax > 60000) continue;
                    if (ay < 500 || ay > 60000) continue;
                    if (z < 100 || z > 6000) continue;
                    chunkHits[ci]++;
                    if (nHits < 32768) {
                        hits[nHits].va = va + off; hits[nHits].x = x;
                        hits[nHits].y = y; hits[nHits].z = z; nHits++;
                    }
                }
            }
        }
        QueryPerformanceCounter(&s1);
        sweepMs = (double)(s1.QuadPart - s0.QuadPart) * 1000.0 /
                  (double)fq.QuadPart;
        printf("findpos: %u hits, %llu paginas puladas, %llu chunks de 1MB com fallback sweepMs=%.1f ioctls=%llu bytesRead=%llu\n",
               nHits, readErrors, chunkErrors, sweepMs, ioctls, bytesRead);
        {
            // top chunks por hits
            uint32_t best[8] = {0}; uint32_t bestN[8] = {0};
            uint64_t c2; int k, w;
            for (c2 = 0; c2 < ci; c2++) {
                if (!chunkHits[c2]) continue;
                for (k = 0; k < 8; k++) {
                    if (chunkHits[c2] > bestN[k]) {
                        for (w = 7; w > k; w--) { bestN[w] = bestN[w-1]; best[w] = best[w-1]; }
                        bestN[k] = chunkHits[c2]; best[k] = c2;
                        break;
                    }
                }
            }
            for (k = 0; k < 8 && bestN[k]; k++)
                printf("chunk 0x%llX hits=%u\n",
                       startVa + (uint64_t)best[k] * 0x100000, bestN[k]);
        }
        {
            FILE* f = fopen("C:\\hv\\logs\\comps.txt", "w");
            uint32_t i, wr = 0;
            if (!f) { printf("sem comps.txt\n"); return 1; }
            for (i = 0; i < nHits; i++) {
                fprintf(f, "%llX\n", hits[i].va); wr++;
            }
            fclose(f);
            printf("comps.txt: %u enderecos  ->  mo-wall %u radar @C:\\hv\\logs\\comps.txt\n",
                   wr, g_pid);
            // amostra p/ validacao visual imediata
            for (i = 0; i < nHits && i < 40; i++)
                printf("  pos 0x%llX = (%.0f, %.0f, %.0f)\n",
                       hits[i].va, hits[i].x, hits[i].y, hits[i].z);
        }
        return 0;
    }

    if (argc > 3 && _stricmp(argv[2], "tr") == 0) {
        // teste de leitura: tr <va> <size> — imprime status por tamanho
        uint64_t va = _strtoui64(argv[3], NULL, 16);
        uint32_t sizes[] = { 16, 256, 512, 768, 1024, 2048, 3072, 4096, 8192, 65536, 1048576 };
        int i;
        for (i = 0; i < 11; i++) {
            uint8_t* buf = (uint8_t*)malloc(sizes[i]);
            int ok = mo_read(va, buf, sizes[i]);
            printf("size=%7u -> %s\n", sizes[i], ok ? "OK" : "FAIL");
            free(buf);
        }
        return 0;
    }

    if (argc > 2 && _stricmp(argv[2], "dumpall") == 0) {
        // dump de TODA a memoria comitada no range heap (1MB chunks):
        // arquivo: [u64 va][u32 len][bytes]... so' chunks que leem.
        // Dois dumps (parado / movendo) -> diff offline = posicoes.
        const char* out = (argc > 3) ? argv[3] : "C:\\hv\\logs\\heap1.bin";
        // default: so' a banda observada do heap do jogo (64 GiB, ~minutos).
        // "dumpall full <out>" = varredura completa 0x100-0x300 (legado).
        uint64_t va, startVa = 0x26100000000ULL, endVa = 0x26300000000ULL;
        if (argc > 3 && _stricmp(argv[3], "full") == 0) {
            startVa = 0x10000000000ULL; endVa = 0x30000000000ULL;
            out = (argc > 4) ? argv[4] : "C:\\hv\\logs\\heap1.bin";
        }
        static uint8_t chunk[0x100000];
        FILE* f = fopen(out, "wb");
        uint64_t saved = 0, iter = 0;
        if (!f) { printf("sem arquivo\n"); return 1; }
        printf("dumpall -> %s\n", out);
        for (va = startVa; va < endVa; va += sizeof(chunk)) {
            uint32_t len = sizeof(chunk);
            iter++;
            if ((iter & 0x3FF) == 0) printf("  ... 0x%llX (%llu MB salvos)\n", va, saved >> 20);
            if (!mo_read(va, chunk, sizeof(chunk))) {
                // fallback 4KB so' dentro da banda observada do heap do jogo
                // (0x1B0-0x1C0); fora dela, 1MB-fail = vazio mesmo.
                uint32_t sub;
                if (va < 0x1B000000000ULL || va >= 0x1C000000000ULL)
                    continue;
                for (sub = 0; sub < sizeof(chunk); sub += 0x1000) {
                    uint32_t slen = 0x1000;
                    if (mo_read(va + sub, chunk + sub, 0x1000)) {
                        uint64_t sva = va + sub;
                        fwrite(&sva, 8, 1, f);
                        fwrite(&slen, 4, 1, f);
                        fwrite(chunk + sub, 1, slen, f);
                        saved += slen;
                    }
                }
                continue;
            }
            fwrite(&va, 8, 1, f);
            fwrite(&len, 4, 1, f);
            fwrite(chunk, 1, len, f);
            saved += len;
        }
        fclose(f);
        printf("dumpall fim: %llu MB\n", saved >> 20);
        return 0;
    }

    if (argc > 2 && _stricmp(argv[2], "graph2") == 0 && argc > 3) {
        // resolve o world (direto->scandata forte) e faz graph do resolvido
        uint64_t w = resolve_world(ares.BaseAddress);
        if (!w) {
            // scandata inline (mesmo algoritmo do fluxo principal)
            uint8_t hdr[0x1000];
            if (mo_read(ares.BaseAddress, hdr, sizeof(hdr)) && hdr[0]=='M' && hdr[1]=='Z') {
                uint32_t peOff = *(uint32_t*)(hdr + 0x3C);
                uint8_t pe[0x400];
                if (mo_read(ares.BaseAddress + peOff, pe, sizeof(pe)) && pe[0]=='P' && pe[1]=='E') {
                    uint16_t nSec = *(uint16_t*)(pe + 6);
                    uint16_t optSz = *(uint16_t*)(pe + 20);
                    uint8_t* sec = pe + 24 + optSz;
                    uint16_t s;
                    for (s = 0; s < nSec && s < 8 && !w; s++) {
                        char sname[9] = {0};
                        uint32_t vsize, vaddr; uint64_t secVa, secEnd, p;
                        memcpy(sname, sec + s*40, 8);
                        if (strncmp(sname, ".data", 5) != 0) continue;
                        vsize = *(uint32_t*)(sec + s*40 + 8);
                        vaddr = *(uint32_t*)(sec + s*40 + 12);
                        secVa = ares.BaseAddress + vaddr; secEnd = secVa + vsize;
                        for (p = secVa; p + 8 <= secEnd && !w; p += 0x4000) {
                            static uint8_t blk[0x4000]; uint32_t off2;
                            if (!mo_read(p, blk, sizeof(blk))) continue;
                            for (off2 = 0; off2 + 8 <= sizeof(blk); off2 += 8) {
                                uint64_t cand = *(uint64_t*)(blk + off2);
                                if (!is_ptr(cand)) continue;
                                if (cand >= ares.BaseAddress && cand < ares.BaseAddress + ares.BaseSize) continue;
                                if (valid_world(cand)) {
                                    uint64_t gs = mo_read64(cand + 0x178);
                                    uint64_t psArr = is_ptr(gs) ? mo_read64(gs + 0x480) : 0;
                                    uint32_t psCnt = is_ptr(gs) ? mo_read32(gs + 0x488) : 0;
                                    if (is_ptr(psArr) && psCnt >= 1 && psCnt <= 64 && is_ptr(mo_read64(psArr))) {
                                        w = cand;
                                        printf("world resolvido: 0x%llX (slot RVA 0x%llX)\n",
                                               w, (p + off2) - ares.BaseAddress);
                                        break;
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
        if (!w) { printf("sem world p/ graph2\n"); return 1; }
        argv[2] = (char*)"graph"; argv[3] = (char*)malloc(32);
        sprintf(argv[3], "0x%llX", w);
        // cai no modo graph abaixo
    }

    if (argc > 2 && _stricmp(argv[2], "graph") == 0 && argc > 3) {
        // BFS depth<=3 a partir do candidato: baixa cada objeto heap (0x300B)
        // p/ C:\hv\logs\graph.bin: [u64 va][0x300 bytes]...
        uint64_t startVa = _strtoui64(argv[3], NULL, 16);
        uint64_t queue[512], visited[512];
        uint8_t depth[512];
        int qh = 0, qt = 0, nv = 0;
        FILE* f = fopen("C:\\hv\\logs\\graph.bin", "wb");
        int total = 0;
        if (!f) { printf("sem arquivo\n"); return 1; }
        queue[qt] = startVa; depth[qt] = 0; qt++;
        while (qh < qt && total < 400) {
            uint64_t cur = queue[qh]; uint8_t d = depth[qh]; qh++;
            static uint8_t obj[0x300];
            int k;
            if (!mo_read(cur, obj, sizeof(obj))) continue;
            fwrite(&cur, 8, 1, f);
            fwrite(obj, 1, sizeof(obj), f);
            total++;
            if (d >= 3) continue;
            for (k = 0; k + 8 <= 0x300; k += 8) {
                uint64_t v = *(uint64_t*)(obj + k);
                int seen = 0, j;
                if (!is_ptr(v)) continue;
                if (v >= ares.BaseAddress && v < ares.BaseAddress + ares.BaseSize) continue;
                for (j = 0; j < qt; j++) if (queue[j] == v) { seen = 1; break; }
                if (seen || qt >= 512) continue;
                queue[qt] = v; depth[qt] = (uint8_t)(d + 1); qt++;
            }
        }
        fclose(f);
        printf("graph: %d objetos d3 a partir de 0x%llX -> C:\\hv\\logs\\graph.bin\n", total, startVa);
        return 0;
    }

    if (argc > 2 && argv[2][0] == '0') {
        uint64_t w = _strtoui64(argv[2], NULL, 16);
        if (valid_world(w)) { world = w; printf("world fornecido valido: 0x%llX\n", w); }
    }
    if (!world && !scanMode)
        world = resolve_world(ares.BaseAddress);
    // scandata: varre as secoes .data/.rdata da IMAGEM procurando um qword
    // cujo VALOR valida como UWorld (GWorld e' ponteiro direto desde 12.10).
    if (!world && !scanMode) {
        // PE header da imagem alvo (via phys read)
        uint8_t hdr[0x1000];
        if (mo_read(ares.BaseAddress, hdr, sizeof(hdr)) && hdr[0] == 'M' && hdr[1] == 'Z') {
            uint32_t peOff = *(uint32_t*)(hdr + 0x3C);
            uint8_t pe[0x400];
            if (mo_read(ares.BaseAddress + peOff, pe, sizeof(pe)) && pe[0] == 'P' && pe[1] == 'E') {
                uint16_t nSec = *(uint16_t*)(pe + 6);
                uint16_t optSz = *(uint16_t*)(pe + 20);
                uint8_t* sec = pe + 24 + optSz;
                uint16_t s;
                for (s = 0; s < nSec && s < 8; s++) {
                    char sname[9] = {0};
                    uint32_t vsize, vaddr;
                    uint64_t secVa, secEnd, p;
                    memcpy(sname, sec + s * 40, 8);
                    vsize = *(uint32_t*)(sec + s * 40 + 8);
                    vaddr = *(uint32_t*)(sec + s * 40 + 12);
                    if (strncmp(sname, ".data", 5) != 0 && strncmp(sname, ".rdata", 6) != 0)
                        continue;
                    printf("scandata: %s VA=0x%X size=0x%X\n", sname, vaddr, vsize);
                    secVa = ares.BaseAddress + vaddr;
                    secEnd = secVa + vsize;
                    for (p = secVa; p + 8 <= secEnd; p += 0x1000 * 4) {
                        static uint8_t blk[0x1000 * 4];
                        uint32_t off2;
                        if (!mo_read(p, blk, sizeof(blk))) continue;
                        for (off2 = 0; off2 + 8 <= sizeof(blk); off2 += 8) {
                            uint64_t cand = *(uint64_t*)(blk + off2);
                            if (!is_ptr(cand)) continue;
                            if (cand >= ares.BaseAddress &&
                                cand < ares.BaseAddress + ares.BaseSize) continue; // self-image
                            if (valid_world(cand)) {
                                // fase 2 (forte): gamestate -> ps_array
                                uint64_t gs = mo_read64(cand + 0x178);
                                uint64_t psArr = is_ptr(gs) ? mo_read64(gs + 0x480) : 0;
                                uint32_t psCnt = is_ptr(gs) ? mo_read32(gs + 0x488) : 0;
                                int strong = is_ptr(psArr) && psCnt >= 1 && psCnt <= 64 &&
                                             is_ptr(mo_read64(psArr));
                                printf("cand slot=0x%llX world=0x%llX RVA=0x%llX gs=0x%llX psn=%u %s\n",
                                       p + off2, cand, (p + off2) - ares.BaseAddress,
                                       gs, psCnt, strong ? "<<< STRONG" : "");
                                if (strong && !world) {
                                    world = cand;
                                }
                            }
                        }
                    }
                }
            }
        }
        if (world)
            printf("GWORLD escolhido: 0x%llX\n", world);
    WorldOk:;
    }
    if (!world && !scanMode)
        scanMode = 1;  // fallback automatico: varredura estrutural

    if (scanMode) {
        // Varredura estrutural: acha UWorld pela FORMA. Cada qword alinhado
        // cujo VALOR aponta p/ um objeto level-like (arr+count sadios) tem o
        // world no endereco do slot - OFF_PERSISTENT_LVL.
        uint64_t va;
        // banda observada do heap do jogo (world/persistent level moram aqui);
        // o sweep completo 0x100-0x300 levava ~20min sem ganho.
        uint64_t startVa = 0x26100000000ULL;
        uint64_t endVa = 0x26300000000ULL;
        static uint8_t chunk[0x100000];
        uint64_t found = 0, iter = 0;
        printf("scanworld: varrendo 0x%llX..0x%llX (estrutural)...\n", startVa, endVa);
        for (va = startVa; va < endVa; va += sizeof(chunk)) {
            uint64_t off;
            iter++;
            if ((iter & 0xFF) == 0)
                printf("  ... 0x%llX\n", va);
            if (!mo_read(va, chunk, sizeof(chunk)))
                continue;
            for (off = 0; off + 8 <= sizeof(chunk); off += 8) {
                uint64_t pl = *(uint64_t*)(chunk + off);
                uint64_t arr, gi2;
                uint32_t cnt = 0;
                if (!is_ptr(pl)) continue;
                arr = mo_read64(pl + OFF_ACTOR_ARRAY);
                if (!is_ptr(arr)) continue;
                cnt = mo_read32(pl + OFF_ACTORS_COUNT);
                if (cnt < 10 || cnt > 20000) continue;
                if (!is_ptr(mo_read64(arr))) continue;
                {
                    uint64_t W = (va + off) - OFF_PERSISTENT_LVL;
                    gi2 = mo_read64(W + OFF_GAME_INSTANCE);
                    if (!is_ptr(gi2)) continue;
                    if (!is_ptr(mo_read64(gi2 + OFF_LOCALPLAYERS))) continue;
                    world = W;
                    printf("CANDIDATO world=0x%llX (pl=0x%llX gi=0x%llX count=%u)\n",
                           world, pl, gi2, cnt);
                    found = world;
                    goto WorldFound;
                }
            }
        }
    WorldFound:
        if (!found) { printf("scanworld: nenhum candidato\n"); return 1; }
    }

    // auto-detect do layout (o patch 22/10 diverge das fontes):
    uint64_t offPs = 0x488, offRc = 0x290, offPos = 0x170, offCount = 0xA8;
    uint64_t offTc = 0x6A8; uint32_t offTeamId = 0xE8;
    {
        uint64_t pl0 = mo_read64(world + OFF_PERSISTENT_LVL);
        uint64_t arr0 = mo_read64(pl0 + OFF_ACTOR_ARRAY);
        uint32_t i;
        for (i = 0; i < 10 && is_ptr(arr0); i++) {
            uint64_t actor = mo_read64(arr0 + (uint64_t)i * 8);
            if (!is_ptr(actor)) continue;
            if (is_ptr(mo_read64(actor + 0x488))) { offPs = 0x488; break; }
            if (is_ptr(mo_read64(actor + 0x3F0))) { offPs = 0x3F0; break; }
        }
        for (i = 0; i < 10 && is_ptr(arr0); i++) {
            uint64_t actor = mo_read64(arr0 + (uint64_t)i * 8);
            uint64_t ps;
            if (!is_ptr(actor)) continue;
            ps = mo_read64(actor + offPs);
            if (!is_ptr(ps)) continue;
            if (is_ptr(mo_read64(actor + 0x290))) { offRc = 0x290; }
            else if (is_ptr(mo_read64(actor + 0x230))) { offRc = 0x230; }
            if (is_ptr(mo_read64(ps + 0x6A8))) { offTc = 0x6A8; offTeamId = 0xE8; }
            else if (is_ptr(mo_read64(ps + 0x5A0))) { offTc = 0x5A0; offTeamId = 0xF8; }
            break;
        }
        {
            uint32_t cA = mo_read32(pl0 + 0xA8), cB = mo_read32(pl0 + 0xB8);
            if (cA > 0 && cA < 20000) offCount = 0xA8;
            else if (cB > 0 && cB < 20000) offCount = 0xB8;
        }
        printf("layout: ps=0x%llX rc=0x%llX pos=0x%llX tc=0x%llX tid=0x%X count=0x%llX\n",
               offPs, offRc, offPos, offTc, offTeamId, offCount);
    }

    gi = mo_read64(world + OFF_GAME_INSTANCE);
    if (!is_ptr(gi)) gi = mo_read64(world + 0x1A8);
    lp = mo_read64(mo_read64(gi + OFF_LOCALPLAYERS));
    pc = mo_read64(lp + OFF_PLAYER_CTRL);
    my_pawn = mo_read64(pc + OFF_PAWN);
    if (!is_ptr(my_pawn)) my_pawn = mo_read64(pc + 0x460);
    if (is_ptr(my_pawn)) {
        uint64_t ps = mo_read64(my_pawn + offPs);
        uint64_t tc = is_ptr(ps) ? mo_read64(ps + offTc) : 0;
        if (is_ptr(tc)) my_team = mo_read8(tc + offTeamId);
    }
    printf("local: pc=0x%llX pawn=0x%llX team=%d\n", pc, my_pawn, my_team);

    // path PRIMARIO: world -> gamestate(0x178) -> ps_array(0x480)/count(0x488)
    // (players reais; o persistent_level do lobby/Range nao tem pawns)
    {
        uint64_t gs = mo_read64(world + 0x178);
        uint64_t psArr = is_ptr(gs) ? mo_read64(gs + 0x480) : 0;
        uint32_t psCnt = is_ptr(gs) ? mo_read32(gs + 0x488) : 0;
        printf("gamestate=0x%llX ps_arr=0x%llX ps_count=%u\n", gs, psArr, psCnt);
        if (is_ptr(psArr) && psCnt > 0 && psCnt < 64) {
            for (;;) {
                uint32_t i;
                printf("--- tick ---\n");
                for (i = 0; i < psCnt; i++) {
                    uint64_t ps = mo_read64(psArr + (uint64_t)i * 8);
                    uint64_t tc, pawn = 0, rc;
                    uint64_t o;
                    float x, y, z;
                    int team = -1;
                    if (!is_ptr(ps)) continue;
                    tc = mo_read64(ps + offTc);
                    if (is_ptr(tc)) team = mo_read8(tc + offTeamId);
                    // achar o pawn: campo de PlayerState cujo valor aponta p/
                    // objeto com root component valido (posicao sana)
                    for (o = 0x200; o <= 0x700; o += 8) {
                        uint64_t cand = mo_read64(ps + o);
                        uint64_t rc2;
                        float px;
                        if (!is_ptr(cand)) continue;
                        rc2 = mo_read64(cand + offRc);
                        if (!is_ptr(rc2)) continue;
                        px = mo_readf(rc2 + offPos);
                        if (px > -100000.0f && px < 100000.0f && px != 0.0f) {
                            pawn = cand;
                            break;
                        }
                    }
                    if (!pawn) continue;
                    rc = mo_read64(pawn + offRc);
                    x = mo_readf(rc + offPos);
                    y = mo_readf(rc + offPos + 4);
                    z = mo_readf(rc + offPos + 8);
                    printf("ps[%u] team=%d pos=(%.0f, %.0f, %.0f) pawn=0x%llX\n",
                           i, team, x, y, z, pawn);
                }
                Sleep((DWORD)interval);
            }
        }
    }
    printf("gamestate path falhou — caindo no actor array\n");

    {
        uint64_t pl = mo_read64(world + OFF_PERSISTENT_LVL);
        uint64_t actors = mo_read64(pl + OFF_ACTOR_ARRAY);
        uint32_t count = mo_read32(pl + offCount);
        printf("level: actors=0x%llX count=%u\n\n", actors, count);
        if (is_ptr(actors) && count > 0 && count < 5000) {
            for (;;) {
                uint32_t i, nPs = 0, nPos = 0;
                printf("--- tick ---\n");
                for (i = 0; i < count; i++) {
                    uint64_t actor = mo_read64(actors + (uint64_t)i * 8);
                    uint64_t rc, ps, tc, dh;
                    float x, y, z, hp = -1;
                    int team;
                    if (!is_ptr(actor)) continue;
                    ps = mo_read64(actor + offPs);
                    if (!is_ptr(ps)) continue;
                    nPs++;
                    tc = mo_read64(ps + offTc);
                    team = is_ptr(tc) ? mo_read8(tc + offTeamId) : -1;
                    rc = mo_read64(actor + offRc);
                    if (!is_ptr(rc)) continue;
                    x = mo_readf(rc + offPos);
                    y = mo_readf(rc + offPos + 4);
                    z = mo_readf(rc + offPos + 8);
                    if (x == 0.0f && y == 0.0f && z == 0.0f) continue;
                    nPos++;
                    dh = mo_read64(actor + OFF_DAMAGE_HANDLER);
                    if (is_ptr(dh)) hp = mo_readf(dh + OFF_HEALTH);
                    printf("[%3u] team=%d%s pos=(%.0f, %.0f, %.0f) hp=%.0f%s\n",
                           i, team, team == my_team ? "(ally)" : "(ENEMY)",
                           x, y, z, hp,
                           (mo_read8(actor + OFF_DORMANT) & 1) ? " dormant" : "");
                }
                printf("tick: count=%u with_ps=%u with_pos=%u\n", count, nPs, nPos);
                Sleep((DWORD)interval);
            }
        }
    }
    return 0;
}
