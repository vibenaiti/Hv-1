// mo-wall.c — wall/radar v1 (modulo O): posicoes dos jogadores do Valorant
// via CE fisico (CR3-walk no driver; NAO usa APIs hooked pelo vgk).
// Offsets: iReignV/Valorant-Offsets (commit 2026-10-23, pos-patch 22/10).
// GWorld desde patch 12.10 = PONTEIRO DIRETO (decrypt key/state morreu).
// Uso: mo-wall.exe <pid> [interval_ms|scanworld|0x<WORLDVA>]
#include <windows.h>
#include <stdio.h>
#include <stdint.h>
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

int main(int argc, char** argv)
{
    MO_CHEAT_ATTACH_REQUEST areq;
    MO_CHEAT_ATTACH_RESPONSE ares;
    DWORD ret = 0;
    uint64_t world = 0, gi, lp, pc, my_pawn;
    int my_team = -1;
    int interval = 500;
    int scanMode = (argc > 2 && _stricmp(argv[2], "scanworld") == 0);

    if (argc < 2) { fprintf(stderr, "uso: mo-wall.exe <pid> [interval_ms|scanworld|0x<WORLDVA>]\n"); return 1; }
    setvbuf(stdout, NULL, _IONBF, 0);
    g_pid = (uint32_t)strtoul(argv[1], NULL, 0);
    if (argc > 2 && argv[2][0] != '0' && !scanMode) interval = atoi(argv[2]);
    if (!mo_open()) { fprintf(stderr, "canal falhou\n"); return 1; }

    memset(&areq, 0, sizeof(areq));
    areq.Magic = MO_REQUEST_MAGIC;
    areq.ProcessId = g_pid;
    if (!DeviceIoControl(g_h, MO_IOCTL_CHEAT_ATTACH, &areq, sizeof(areq),
                         &ares, sizeof(ares), &ret, NULL) || ares.Status != 0) {
        fprintf(stderr, "attach falhou status=%u\n", ares.Status); return 1;
    }
    printf("attach ok base=0x%llX\n", ares.BaseAddress);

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

    if (argc > 2 && _stricmp(argv[2], "dumpall") == 0) {
        // dump de TODA a memoria comitada no range heap (1MB chunks):
        // arquivo: [u64 va][u32 len][bytes]... so' chunks que leem.
        // Dois dumps (parado / movendo) -> diff offline = posicoes.
        const char* out = (argc > 3) ? argv[3] : "C:\\hv\\logs\\heap1.bin";
        uint64_t va, startVa = 0x10000000000ULL, endVa = 0x30000000000ULL;
        static uint8_t chunk[0x100000];
        FILE* f = fopen(out, "wb");
        uint64_t saved = 0, iter = 0;
        if (!f) { printf("sem arquivo\n"); return 1; }
        printf("dumpall -> %s\n", out);
        for (va = startVa; va < endVa; va += sizeof(chunk)) {
            uint32_t len = sizeof(chunk);
            iter++;
            if ((iter & 0x3FF) == 0) printf("  ... 0x%llX (%llu MB salvos)\n", va, saved >> 20);
            if (!mo_read(va, chunk, sizeof(chunk))) continue;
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
        uint64_t startVa = 0x10000000000ULL;
        uint64_t endVa = 0x30000000000ULL;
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
