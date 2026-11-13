// mo-rbx.c — Roblox external via hv-1 (canal Null + CR3-walk). Vertente 012.
// Offsets: offsets.imtheo.lol dump p/ version-5a21b87bbc2641cf (live 0.745.0.7451137).
// Uso: mo-rbx.exe <pid> probe | radar [ms] | walkspeed <f> | jump <f> | watch
#include <windows.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <tlhelp32.h>
#include "mo_vanguard.h"

// --- offsets version-5a21b87bbc2641cf ---
#define OFF_FDM_PTR        0x8d06600
#define OFF_FDM_REALDM     0x1f8
#define OFF_DM_PLACEID     0x180
#define OFF_DM_GAMEID      0x178
#define OFF_DM_WORKSPACE   0x148
#define OFF_DM_SERVERIP    0x570
#define OFF_DM_JOBID       0x108
#define OFF_DM_SCRCTX      0x440
#define OFF_INST_PARENT    0x60
#define OFF_INST_NAME      0x68
#define OFF_INST_CHILDREN  0x70
#define OFF_PLAYERS_LOCAL  0x118
#define OFF_PLAYER_CHAR    0x2a0
#define OFF_PLAYER_USERID  0xb8
#define OFF_PLAYER_TEAM    0x2e0
#define OFF_PART_PRIM      0x178
#define OFF_PRIM_POS       0xd4
#define OFF_PRIM_VEL       0xe0
#define OFF_HUM_HEALTH     0x184
#define OFF_HUM_WALKSPEED  0x1c4
#define OFF_HUM_JUMPPOWER  0x198
#define OFF_HUM_WSCHECK    0x39c
#define OFF_VE_PTR         0x879a218
#define OFF_VE_VIEWMATRIX  0x1b0
#define OFF_VE_DIMS        0xb10
#define OFF_WS_CAMERA      0x4a0

static HANDLE g_h = INVALID_HANDLE_VALUE;
static uint32_t g_pid = 0;
static uint64_t g_base = 0;

static int mo_open(void) {
    g_h = CreateFileA("\\\\.\\NUL", GENERIC_READ | GENERIC_WRITE,
                      FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    return g_h != INVALID_HANDLE_VALUE;
}
static int mo_attach(void) {
    MO_CHEAT_ATTACH_REQUEST req; MO_CHEAT_ATTACH_RESPONSE res; DWORD ret = 0;
    memset(&req, 0, sizeof(req)); memset(&res, 0, sizeof(res));
    req.Magic = MO_REQUEST_MAGIC; req.ProcessId = g_pid;
    BOOL ok = DeviceIoControl(g_h, MO_IOCTL_CHEAT_ATTACH, &req, sizeof(req), &res, sizeof(res), &ret, NULL);
    if (!ok || res.Status != 0) return 0;
    g_base = res.BaseAddress;
    fprintf(stderr, "attach: cr3=0x%llX peb=0x%llX base=0x%llX size=0x%llX\n", res.Cr3, res.Peb, res.BaseAddress, res.BaseSize);
    return g_base != 0;
}
static int mo_read(uint64_t va, void* out, uint32_t size) {
    MO_CHEAT_RW_REQUEST* req = (MO_CHEAT_RW_REQUEST*)calloc(1, sizeof(*req) + size);
    MO_CHEAT_RW_RESPONSE* res = (MO_CHEAT_RW_RESPONSE*)calloc(1, sizeof(*res) + size);
    DWORD ret = 0; BOOL ok;
    if (!req || !res) { free(req); free(res); return 0; }
    req->Magic = MO_REQUEST_MAGIC; req->ProcessId = g_pid; req->Address = va; req->Size = size;
    ok = DeviceIoControl(g_h, MO_IOCTL_CHEAT_READ, req, sizeof(*req) + size, res, (DWORD)(sizeof(*res) + size), &ret, NULL);
    if (ok && res->Status == 0 && res->Transferred == size) memcpy(out, res->Data, size);
    else ok = FALSE;
    free(req); free(res);
    return ok == TRUE;
}
static int mo_write(uint64_t va, const void* data, uint32_t size) {
    MO_CHEAT_RW_REQUEST* req = (MO_CHEAT_RW_REQUEST*)calloc(1, sizeof(*req) + size);
    MO_CHEAT_RW_RESPONSE* res = (MO_CHEAT_RW_RESPONSE*)calloc(1, sizeof(*res));
    DWORD ret = 0; BOOL ok;
    if (!req || !res) { free(req); free(res); return 0; }
    req->Magic = MO_REQUEST_MAGIC; req->ProcessId = g_pid; req->Address = va; req->Size = size;
    memcpy(req->Data, data, size);
    ok = DeviceIoControl(g_h, MO_IOCTL_CHEAT_WRITE, req, sizeof(*req) + size, res, sizeof(*res), &ret, NULL);
    if (!(ok && res->Status == 0)) ok = FALSE;
    free(req); free(res);
    return ok == TRUE;
}
static uint64_t r64(uint64_t va){ uint64_t v=0; mo_read(va,&v,8); return v; }
static uint32_t r32(uint64_t va){ uint32_t v=0; mo_read(va,&v,4); return v; }
static float rf(uint64_t va){ float v=0; mo_read(va,&v,4); return v; }
static int is_ptr(uint64_t v){ return v > 0x10000 && v < 0x7FFFFFFFFFFF; }

// std::string (VS2019 SSO: cap>=16 => ptr)
static int rstr(uint64_t addr, char* out, int maxn) {
    char buf[32] = {0};
    if (!mo_read(addr, buf, 32)) return 0;
    uint64_t ptr = *(uint64_t*)buf;
    uint64_t len = *(uint64_t*)(buf + 16);
    uint64_t cap = *(uint64_t*)(buf + 24);
    if (len == 0 || len > 256) return 0;
    if (cap >= 16) {
        if (!is_ptr(ptr) || !mo_read(ptr, out, (uint32_t)((len < (uint64_t)(maxn-1)) ? len : (uint64_t)(maxn-1)))) return 0;
    } else {
        memcpy(out, buf, (size_t)((len < 31) ? len : 31));
    }
    out[(len < (uint64_t)(maxn-1)) ? len : (maxn-1)] = 0;
    return 1;
}

static uint64_t datamodel(void) {
    uint64_t fdm = r64(g_base + OFF_FDM_PTR);
    if (!is_ptr(fdm)) return 0;
    return r64(fdm + OFF_FDM_REALDM);
}

// forward declaration: find_child usa rname antes da definicao (era warning C4013 na v1.0)
static int rname(uint64_t inst, char* out, int maxn);
static uint64_t find_child(uint64_t parent, const char* name) {
    uint64_t arr = r64(parent + OFF_INST_CHILDREN);
    if (!is_ptr(arr)) return 0;
    uint64_t start = r64(arr), end = r64(arr + 8);
    if (!is_ptr(start) || !is_ptr(end) || end <= start) return 0;
    uint64_t count = (end - start) / 8;
    if (count > 2000) return 0;
    for (uint64_t i = 0; i < count; i++) {
        uint64_t inst = r64(start + i * 8);
        if (!is_ptr(inst)) continue;
        char nm[64];
        if (rname(inst, nm, sizeof(nm)) && _stricmp(nm, name) == 0)
            return inst;
    }
    return 0;
}

static void vec3(uint64_t a, float* v) { mo_read(a, v, 12); }

// nome de Instance: +0x68 = ponteiro p/ NameContainer{std::string@+0x0}
static int rname(uint64_t inst, char* out, int maxn) {
    uint64_t nc = r64(inst + OFF_INST_NAME);
    if (!is_ptr(nc)) return 0;
    return rstr(nc, out, maxn);
}

static int probe(void) {
    uint64_t dm = datamodel();
    if (!is_ptr(dm)) { printf("PROBE FAIL datamodel\n"); return 1; }
    uint64_t place = r64(dm + OFF_DM_PLACEID);
    uint64_t game = r64(dm + OFF_DM_GAMEID);
    char ip[64] = {0}, job[64] = {0};
    rstr(dm + OFF_DM_SERVERIP, ip, sizeof(ip));
    rstr(dm + OFF_DM_JOBID, job, sizeof(job));
    printf("DM=0x%llX PlaceId=%llu GameId=%llu\n", dm, place, game);
    printf("ServerIP=%s JobId=%s\n", ip, job);
    uint64_t ws = r64(dm + OFF_DM_WORKSPACE);
    printf("Workspace=0x%llX\n", ws);
    uint64_t players = find_child(dm, "Players");
    printf("Players=0x%llX\n", players);
    if (is_ptr(players)) {
        uint64_t lp = r64(players + OFF_PLAYERS_LOCAL);
        printf("LocalPlayer=0x%llX\n", lp);
        if (is_ptr(lp)) {
            char nm[64] = {0}; rname(lp, nm, sizeof(nm));
            uint64_t chr = r64(lp + OFF_PLAYER_CHAR);
            printf("LocalName=%s UserId=%llu Character=0x%llX\n", nm, r64(lp + OFF_PLAYER_USERID), chr);
            if (is_ptr(chr)) {
                uint64_t hrp = find_child(chr, "HumanoidRootPart");
                uint64_t hum = find_child(chr, "Humanoid");
                if (is_ptr(hrp)) {
                    uint64_t prim = r64(hrp + OFF_PART_PRIM);
                    float p[3] = {0};
                    if (is_ptr(prim)) vec3(prim + OFF_PRIM_POS, p);
                    printf("HRP pos = %.2f %.2f %.2f\n", p[0], p[1], p[2]);
                }
                if (is_ptr(hum))
                    printf("Health=%.1f WalkSpeed=%.2f JumpPower=%.2f\n",
                           rf(hum + OFF_HUM_HEALTH), rf(hum + OFF_HUM_WALKSPEED), rf(hum + OFF_HUM_JUMPPOWER));
            }
        }
    }
    return 0;
}

static int radar(int ms) {
    uint64_t dm = datamodel();
    if (!is_ptr(dm)) { printf("RADAR FAIL datamodel\n"); return 1; }
    uint64_t players = find_child(dm, "Players");
    if (!is_ptr(players)) { printf("RADAR FAIL players\n"); return 1; }
    uint64_t lp = r64(players + OFF_PLAYERS_LOCAL);
    printf("radar: lp=0x%llX interval=%dms (Ctrl+C sai)\n", lp, ms);
    for (;;) {
        uint64_t lchr = r64(lp + OFF_PLAYER_CHAR);
        float self[3] = {0};
        if (is_ptr(lchr)) {
            uint64_t hrp = find_child(lchr, "HumanoidRootPart");
            if (is_ptr(hrp)) { uint64_t pr = r64(hrp + OFF_PART_PRIM); if (is_ptr(pr)) vec3(pr + OFF_PRIM_POS, self); }
        }
        uint64_t arr = r64(players + OFF_INST_CHILDREN);
        uint64_t start = is_ptr(arr) ? r64(arr) : 0, end = is_ptr(arr) ? r64(arr + 8) : 0;
        uint64_t count = (is_ptr(start) && is_ptr(end) && end > start) ? (end - start) / 8 : 0;
        if (count > 256) count = 256;
        printf("--- tick self=(%.1f,%.1f,%.1f) players=%llu\n", self[0], self[1], self[2], count);
        for (uint64_t i = 0; i < count; i++) {
            uint64_t pl = r64(start + i * 8);
            if (!is_ptr(pl) || pl == lp) continue;
            char nm[48] = {0}; rname(pl, nm, sizeof(nm));
            uint64_t chr = r64(pl + OFF_PLAYER_CHAR);
            if (!is_ptr(chr)) continue;
            uint64_t hrp = find_child(chr, "HumanoidRootPart");
            if (!is_ptr(hrp)) continue;
            uint64_t prim = r64(hrp + OFF_PART_PRIM);
            if (!is_ptr(prim)) continue;
            float p[3] = {0}, hp = -1;
            vec3(prim + OFF_PRIM_POS, p);
            uint64_t hum = find_child(chr, "Humanoid");
            if (is_ptr(hum)) hp = rf(hum + OFF_HUM_HEALTH);
            float dx = p[0]-self[0], dy = p[1]-self[1], dz = p[2]-self[2];
            float d = (float)sqrt(dx*dx + dy*dy + dz*dz);
            printf("  %-32s pos=(%8.1f,%7.1f,%8.1f) dist=%7.1f hp=%.0f\n", nm, p[0], p[1], p[2], d, hp);
        }
        Sleep((DWORD)ms);
    }
    return 0;
}


// diagnostico de children: cdump <inst_va> — testa interpretacoes comuns
static int cdump(const char* hexva) {
    uint64_t inst = _strtoui64(hexva, NULL, 16);
    char nm[64];
    if (rname(inst, nm, sizeof(nm))) printf("self name: %s\n", nm);
    uint64_t c70 = r64(inst + 0x70), c78 = r64(inst + 0x78);
    printf("[+0x70]=0x%llX [+0x78]=0x%llX\n", c70, c78);
    // interp A: +0x70 -> {start,end}; elementos 8B
    if (is_ptr(c70)) {
        uint64_t s = r64(c70), e = r64(c70 + 8);
        printf("A: start=0x%llX end=0x%llX n8=%llu n16=%llu\n", s, e,
               (e > s) ? (e - s) / 8 : 0, (e > s) ? (e - s) / 16 : 0);
        if (is_ptr(s) && is_ptr(e) && e > s && (e - s) / 8 <= 512) {
            for (uint64_t i = 0; i < (e - s) / 8 && i < 24; i++) {
                uint64_t p = r64(s + i * 8);
                char n2[48] = {0};
                int ok = is_ptr(p) && rname(p, n2, sizeof(n2));
                printf("  A[%llu] 0x%llX %s%s\n", i, p, ok ? "name=" : "", ok ? n2 : "");
            }
        }
    }
    // interp B: +0x70=start +0x78=end direto; elementos 8B
    if (is_ptr(c70) && is_ptr(c78) && c78 > c70 && (c78 - c70) / 8 <= 512) {
        for (uint64_t i = 0; i < (c78 - c70) / 8 && i < 24; i++) {
            uint64_t p = r64(c70 + i * 8);
            char n2[48] = {0};
            int ok = is_ptr(p) && rname(p, n2, sizeof(n2));
            printf("  B[%llu] 0x%llX %s%s\n", i, p, ok ? "name=" : "", ok ? n2 : "");
        }
    }
    // interp C: +0x70 -> {start,end}; elementos 16B (shared_ptr), ptr em +0
    if (is_ptr(c70)) {
        uint64_t s = r64(c70), e = r64(c70 + 8);
        if (is_ptr(s) && is_ptr(e) && e > s && (e - s) / 16 <= 512 && (e - s) % 16 == 0) {
            for (uint64_t i = 0; i < (e - s) / 16 && i < 24; i++) {
                uint64_t p = r64(s + i * 16);
                char n2[48] = {0};
                int ok = is_ptr(p) && rname(p, n2, sizeof(n2));
                printf("  C[%llu] 0x%llX %s%s\n", i, p, ok ? "name=" : "", ok ? n2 : "");
            }
        }
    }
    return 0;
}


// ---- R4: caca a scripts (execucao) ----
#define OFF_CLASSDESC  0x18
#define OFF_CLASSNAME  0x8
#define OFF_SCR_BC_PTR 0x10
#define OFF_SCR_BC_SZ  0x28

static int classname(uint64_t inst, char* out, int maxn) {
    uint64_t cd = r64(inst + OFF_CLASSDESC);
    if (!is_ptr(cd)) return 0;
    uint64_t cn = r64(cd + OFF_CLASSNAME);
    if (!is_ptr(cn)) return 0;
    return rstr(cn, out, maxn);
}

static long g_visited = 0;
static void walk_scripts(uint64_t inst, int depth, int maxdepth, int* found) {
    if (depth > maxdepth || !is_ptr(inst) || g_visited > 200000) return;
    g_visited++;
    char cls[48] = {0}, nm[64] = {0};
    classname(inst, cls, sizeof(cls));
    if (!strcmp(cls, "LocalScript") || !strcmp(cls, "ModuleScript")) {
        uint64_t bcp = r64(inst + OFF_SCR_BC_PTR);
        uint64_t bcs = r64(inst + OFF_SCR_BC_SZ);
        rname(inst, nm, sizeof(nm));
        uint8_t hdr[8] = {0};
        if (is_ptr(bcp) && bcs > 0 && bcs < 0x1000000) mo_read(bcp, hdr, 8);
        printf("%s '%s' bc=0x%llX size=%llu hdr=%02X %02X %02X %02X %02X %02X %02X %02X\n",
               cls, nm, bcp, bcs, hdr[0],hdr[1],hdr[2],hdr[3],hdr[4],hdr[5],hdr[6],hdr[7]);
        (*found)++;
    }
    uint64_t arr = r64(inst + OFF_INST_CHILDREN);
    if (!is_ptr(arr)) return;
    uint64_t s = r64(arr), e = r64(arr + 8);
    if (!is_ptr(s) || !is_ptr(e) || e <= s) return;
    uint64_t n = (e - s) / 8;
    if (n > 2000) return;
    for (uint64_t i = 0; i < n; i++) {
        uint64_t c = r64(s + i * 8);
        walk_scripts(c, depth + 1, maxdepth, found);
    }
}

static int scripts(const char* roothex, int maxdepth) {
    uint64_t root;
    if (roothex) root = _strtoui64(roothex, NULL, 16);
    else {
        uint64_t dm = datamodel();
        if (!is_ptr(dm)) { printf("dm?\n"); return 1; }
        // default: LocalPlayer -> PlayerScripts
        uint64_t players = find_child(dm, "Players");
        uint64_t lp = is_ptr(players) ? r64(players + OFF_PLAYERS_LOCAL) : 0;
        root = is_ptr(lp) ? find_child(lp, "PlayerScripts") : 0;
        if (!is_ptr(root)) { printf("PlayerScripts? tentando Workspace\n"); root = r64(dm + OFF_DM_WORKSPACE); }
    }
    char nm[64] = {0}, cls[48] = {0};
    rname(root, nm, sizeof(nm)); classname(root, cls, sizeof(cls));
    printf("root: %s [%s] depth<=%d\n", nm, cls, maxdepth);
    int found = 0;
    walk_scripts(root, 0, maxdepth, &found);
    printf("scripts found: %d\n", found);
    return 0;
}


// gbscan: dump da realidade do jogo (services, workspace 2 niveis, leaderstats, mobs)
static int classname2(uint64_t inst, char* out, int maxn) {
    uint64_t cd = r64(inst + 0x18);
    if (!is_ptr(cd)) return 0;
    uint64_t cn = r64(cd + 0x8);
    if (!is_ptr(cn)) return 0;
    return rstr(cn, out, maxn);
}
static void list_children(uint64_t parent, int depth, int maxd) {
    uint64_t arr = r64(parent + OFF_INST_CHILDREN);
    if (!is_ptr(arr)) return;
    uint64_t s = r64(arr), e = r64(arr + 8);
    if (!is_ptr(s) || !is_ptr(e) || e <= s) return;
    uint64_t n = (e - s) / 8; if (n > 3000) return;
    for (uint64_t i = 0; i < n; i++) {
        uint64_t c = r64(s + i * 8);
        if (!is_ptr(c)) continue;
        char nm[64] = {0}, cls[48] = {0};
        rname(c, nm, sizeof(nm));
        classname2(c, cls, sizeof(cls));
        for (int d = 0; d < depth; d++) printf("  ");
        // valor p/ ValueBase
        double val = 0; int hasval = 0;
        if (strstr(cls, "Value")) { mo_read(c + 0x48, &val, 8); hasval = 1; }
        printf("%s [%s]", nm, cls);
        if (hasval) printf(" = %.2f", val);
        printf(" (0x%llX)\n", c);
        if (depth + 1 < maxd) list_children(c, depth + 1, maxd);
    }
}
static int gbscan(void) {
    uint64_t dm = datamodel();
    if (!is_ptr(dm)) return 1;
    printf("=== SERVICES ===\n");
    list_children(dm, 0, 1);
    uint64_t ws = r64(dm + OFF_DM_WORKSPACE);
    printf("=== WORKSPACE (2 niveis) ===\n");
    list_children(ws, 0, 2);
    uint64_t players = find_child(dm, "Players");
    uint64_t lp = is_ptr(players) ? r64(players + OFF_PLAYERS_LOCAL) : 0;
    uint64_t ls = is_ptr(lp) ? find_child(lp, "leaderstats") : 0;
    printf("=== LEADERSTATS ===\n");
    if (is_ptr(ls)) list_children(ls, 0, 2);
    printf("=== PLAYERGUI (1 nivel) ===\n");
    uint64_t pg = is_ptr(lp) ? find_child(lp, "PlayerGui") : 0;
    if (is_ptr(pg)) list_children(pg, 0, 1);
    printf("=== REPLICATEDSTORAGE (1 nivel) ===\n");
    uint64_t rs = find_child(dm, "ReplicatedStorage");
    if (is_ptr(rs)) list_children(rs, 0, 1);
    return 0;
}


// fishdump: Fishing ScreenGui com Visible/AbsolutePosition/AbsoluteSize/Text
static void dump_gui(uint64_t inst, int depth, int maxd) {
    char nm[64] = {0}, cls[48] = {0};
    rname(inst, nm, sizeof(nm));
    classname2(inst, cls, sizeof(cls));
    uint8_t vis = 0; mo_read(inst + 0x575, &vis, 1);
    float ap[2] = {0}, as[2] = {0};
    mo_read(inst + 0xf4, ap, 8);
    mo_read(inst + 0xfc, as, 8);
    for (int d = 0; d < depth; d++) printf("  ");
    printf("%s [%s] vis=%d ap=%.0f,%.0f as=%.0f,%.0f", nm, cls, vis, ap[0], ap[1], as[0], as[1]);
    if (strstr(cls, "Text")) {
        uint64_t tp = r64(inst + 0xe08);
        char t[96] = {0};
        if (is_ptr(tp)) rstr(tp, t, sizeof(t));
        if (t[0]) printf(" text='%s'", t);
    }
    printf("\n");
    if (depth >= maxd) return;
    uint64_t arr = r64(inst + OFF_INST_CHILDREN);
    if (!is_ptr(arr)) return;
    uint64_t s = r64(arr), e = r64(arr + 8);
    if (!is_ptr(s) || !is_ptr(e) || e <= s) return;
    uint64_t n = (e - s) / 8; if (n > 2000) return;
    for (uint64_t i = 0; i < n; i++) {
        uint64_t c = r64(s + i * 8);
        if (is_ptr(c)) dump_gui(c, depth + 1, maxd);
    }
}
static int fishdump(void) {
    uint64_t dm = datamodel(); if (!is_ptr(dm)) return 1;
    uint64_t players = find_child(dm, "Players");
    uint64_t lp = is_ptr(players) ? r64(players + OFF_PLAYERS_LOCAL) : 0;
    uint64_t pg = is_ptr(lp) ? find_child(lp, "PlayerGui") : 0;
    if (!is_ptr(pg)) return 1;
    const char* guis[] = {"Fishing", "Hunter's Timing", "BaitPanel"};
    for (int i = 0; i < 3; i++) {
        uint64_t g = find_child(pg, guis[i]);
        if (!is_ptr(g)) { printf("== %s: NAO ACHADA\n", guis[i]); continue; }
        uint8_t en = 0; mo_read(g + 0x48c, &en, 1);
        printf("== %s enabled=%d\n", guis[i], en);
        dump_gui(g, 1, 4);
    }
    return 0;
}


// fishwatch: poll rapido dos valores-chave do minigame (200ms)
static int fishwatch(int seconds) {
    uint64_t dm0 = datamodel(); if (!is_ptr(dm0)) return 1;
    uint64_t players = find_child(dm0, "Players");
    uint64_t lp = is_ptr(players) ? r64(players + OFF_PLAYERS_LOCAL) : 0;
    uint64_t pg = is_ptr(lp) ? find_child(lp, "PlayerGui") : 0;
    if (!is_ptr(pg)) return 1;
    printf("t | fishEn | fishX | moveX | moveW | barW | htEn | goalX | bar2X\n");
    for (int i = 0; i < seconds * 5; i++) {
        uint64_t fg = find_child(pg, "Fishing");
        uint8_t fen = 0;
        float fishX = -1, moveX = -1, moveW = -1, barW = -1, goalX = -1, bar2X = -1;
        uint8_t hten = 0;
        if (is_ptr(fg)) {
            mo_read(fg + 0x48c, &fen, 1);
            uint64_t mainf = find_child(fg, "Main");
            uint64_t move = is_ptr(mainf) ? find_child(mainf, "Move") : 0;
            if (is_ptr(move)) mo_read(move + 0xf4, &moveX, 4), mo_read(move + 0xfc, &moveW, 4);
            uint64_t fish = is_ptr(mainf) ? find_child(mainf, "Fish") : 0;
            if (is_ptr(fish)) mo_read(fish + 0xf4, &fishX, 4);
            uint64_t pb = find_child(fg, "Progress Bar");
            uint64_t bar = is_ptr(pb) ? find_child(pb, "Bar") : 0;
            if (is_ptr(bar)) mo_read(bar + 0xfc, &barW, 4);
        }
        uint64_t ht = find_child(pg, "Hunter's Timing");
        if (is_ptr(ht)) {
            mo_read(ht + 0x48c, &hten, 1);
            uint64_t f1 = find_child(ht, "Frame");
            uint64_t f2 = is_ptr(f1) ? find_child(f1, "Frame") : 0;
            uint64_t goal = is_ptr(f2) ? find_child(f2, "Goal") : 0;
            uint64_t bar2 = is_ptr(f2) ? find_child(f2, "Bar") : 0;
            if (is_ptr(goal)) mo_read(goal + 0xf4, &goalX, 4);
            if (is_ptr(bar2)) mo_read(bar2 + 0xf4, &bar2X, 4);
        }
        printf("%.1f | %d | %.0f | %.0f | %.0f | %.0f | %d | %.0f | %.0f\n",
               i * 0.2, fen, fishX, moveX, moveW, barW, hten, goalX, bar2X);
        Sleep(200);
    }
    return 0;
}


// castwatch: scan de GUIs enabled + BillboardGui do char durante o cast
static int castwatch(int seconds) {
    uint64_t dm0 = datamodel(); if (!is_ptr(dm0)) return 1;
    uint64_t players = find_child(dm0, "Players");
    uint64_t lp = is_ptr(players) ? r64(players + OFF_PLAYERS_LOCAL) : 0;
    uint64_t pg = is_ptr(lp) ? find_child(lp, "PlayerGui") : 0;
    if (!is_ptr(pg)) return 1;
    for (int i = 0; i < seconds * 3; i++) {
        printf("--- t=%.1f\n", i * 0.33);
        // todas as ScreenGuis enabled=1
        uint64_t arr = r64(pg + OFF_INST_CHILDREN);
        if (is_ptr(arr)) {
            uint64_t s = r64(arr), e = r64(arr + 8);
            if (is_ptr(s) && is_ptr(e) && e > s) {
                uint64_t n = (e - s) / 8;
                for (uint64_t j = 0; j < n && j < 200; j++) {
                    uint64_t g = r64(s + j * 8);
                    if (!is_ptr(g)) continue;
                    uint8_t en = 0; mo_read(g + 0x48c, &en, 1);
                    if (en) {
                        char nm[64] = {0}, cls[40] = {0};
                        rname(g, nm, sizeof(nm)); classname2(g, cls, sizeof(cls));
                        printf("  GUI+ %s [%s]\n", nm, cls);
                    }
                }
            }
        }
        // BillboardGuis no personagem
        uint64_t chr = r64(lp + OFF_PLAYER_CHAR);
        if (is_ptr(chr)) {
            uint64_t arr2 = r64(chr + OFF_INST_CHILDREN);
            if (is_ptr(arr2)) {
                uint64_t s = r64(arr2), e = r64(arr2 + 8);
                if (is_ptr(s) && is_ptr(e) && e > s) {
                    uint64_t n = (e - s) / 8;
                    for (uint64_t j = 0; j < n && j < 100; j++) {
                        uint64_t c = r64(s + j * 8);
                        if (!is_ptr(c)) continue;
                        char cls[40] = {0}, nm[64] = {0};
                        classname2(c, cls, sizeof(cls));
                        if (strstr(cls, "Gui")) {
                            rname(c, nm, sizeof(nm));
                            printf("  CHAR-GUI %s [%s]\n", nm, cls);
                        }
                    }
                }
            }
        }
        Sleep(300);
    }
    return 0;
}


// qtewatch: observa children de QuickTimeEvents/Minigame/Fishing durante cast+shake
static void listkids(uint64_t parent, const char* tag) {
    uint64_t arr = r64(parent + OFF_INST_CHILDREN);
    if (!is_ptr(arr)) return;
    uint64_t s = r64(arr), e = r64(arr + 8);
    if (!is_ptr(s) || !is_ptr(e) || e <= s) return;
    uint64_t n = (e - s) / 8; if (n > 300) return;
    for (uint64_t i = 0; i < n; i++) {
        uint64_t c = r64(s + i * 8);
        if (!is_ptr(c)) continue;
        char nm[64] = {0}, cls[40] = {0};
        rname(c, nm, sizeof(nm)); classname2(c, cls, sizeof(cls));
        uint8_t vis = 0; mo_read(c + 0x575, &vis, 1);
        float ap[2] = {0}; mo_read(c + 0xf4, ap, 8);
        printf("   %s %s [%s] vis=%d ap=%.0f,%.0f\n", tag, nm, cls, vis, ap[0], ap[1]);
    }
}
static int qtewatch(int seconds) {
    uint64_t dm0 = datamodel(); if (!is_ptr(dm0)) return 1;
    uint64_t players = find_child(dm0, "Players");
    uint64_t lp = is_ptr(players) ? r64(players + OFF_PLAYERS_LOCAL) : 0;
    uint64_t pg = is_ptr(lp) ? find_child(lp, "PlayerGui") : 0;
    if (!is_ptr(pg)) return 1;
    for (int i = 0; i < seconds * 3; i++) {
        uint64_t qte = find_child(pg, "QuickTimeEvents");
        uint64_t mg = find_child(pg, "Minigame");
        printf("--- t=%.1f\n", i * 0.33);
        if (is_ptr(qte)) listkids(qte, "QTE");
        if (is_ptr(mg)) listkids(mg, "MG ");
        Sleep(300);
    }
    return 0;
}


// chargui: dump dos children do Character (procura OverheadGui e barras de cast)
static int chargui(int seconds) {
    uint64_t dm0 = datamodel(); if (!is_ptr(dm0)) return 1;
    uint64_t players = find_child(dm0, "Players");
    uint64_t lp = is_ptr(players) ? r64(players + OFF_PLAYERS_LOCAL) : 0;
    if (!is_ptr(lp)) return 1;
    for (int i = 0; i < seconds * 3; i++) {
        uint64_t chr = r64(lp + OFF_PLAYER_CHAR);
        if (!is_ptr(chr)) { Sleep(330); continue; }
        uint64_t oh = find_child(chr, "OverheadGui");
        if (is_ptr(oh)) {
            uint64_t arr = r64(oh + OFF_INST_CHILDREN);
            if (is_ptr(arr)) {
                uint64_t s = r64(arr), e = r64(arr + 8);
                if (is_ptr(s) && is_ptr(e) && e > s) {
                    uint64_t n = (e - s) / 8;
                    if (n > 0) printf("--- t=%.1f (%llu kids)\n", i * 0.33, n);
                    for (uint64_t j = 0; j < n && j < 50; j++) {
                        uint64_t c = r64(s + j * 8);
                        if (!is_ptr(c)) continue;
                        char nm[64] = {0}, cls[40] = {0};
                        rname(c, nm, sizeof(nm)); classname2(c, cls, sizeof(cls));
                        uint8_t vis = 0; mo_read(c + 0x575, &vis, 1);
                        float ap[2] = {0}, as[2] = {0};
                        mo_read(c + 0xf4, ap, 8); mo_read(c + 0xfc, as, 8);
                        printf("   %s [%s] vis=%d ap=%.0f,%.0f as=%.0f,%.0f\n", nm, cls, vis, ap[0], ap[1], as[0], as[1]);
                    }
                }
            }
        }
        Sleep(300);
    }
    return 0;
}


// fishlock: forca barW=818 e fish=move durante o minigame (50ms)
static int fishlock(int seconds, int instant) {
    uint64_t dm0 = datamodel(); if (!is_ptr(dm0)) return 1;
    uint64_t players = find_child(dm0, "Players");
    uint64_t lp = is_ptr(players) ? r64(players + OFF_PLAYERS_LOCAL) : 0;
    uint64_t pg = is_ptr(lp) ? find_child(lp, "PlayerGui") : 0;
    if (!is_ptr(pg)) return 1;
    printf("fishlock %ds instant=%d (50ms)\n", seconds, instant);
    for (int i = 0; i < seconds * 20; i++) {
        uint64_t fg = find_child(pg, "Fishing");
        if (is_ptr(fg)) {
            uint8_t fen = 0; mo_read(fg + 0x48c, &fen, 1);
            if (fen) {
                uint64_t pb = find_child(fg, "Progress Bar");
                uint64_t bar = is_ptr(pb) ? find_child(pb, "Bar") : 0;
                if (is_ptr(bar)) {
                    float target = 818.0f;
                    if (instant) mo_write(bar + 0xfc, &target, 4);
                }
                uint64_t mainf = find_child(fg, "Main");
                uint64_t move = is_ptr(mainf) ? find_child(mainf, "Move") : 0;
                uint64_t fish = is_ptr(mainf) ? find_child(mainf, "Fish") : 0;
                if (is_ptr(move) && is_ptr(fish)) {
                    float mx = 0, mw = 0;
                    mo_read(move + 0xf4, &mx, 4); mo_read(move + 0xfc, &mw, 4);
                    float center = mx + mw / 2.0f - 30.0f; // fish tem 60 de largura
                    mo_write(fish + 0xf4, &center, 4);
                }
            }
        }
        Sleep(50);
    }
    return 0;
}


// ---- SendInput primitives (roda na sessao 1) ----
static void inp_mousedown(void) {
    INPUT in = {0};
    in.type = INPUT_MOUSE;
    in.mi.dwFlags = MOUSEEVENTF_LEFTDOWN;
    SendInput(1, &in, sizeof(in));
}
static void inp_mouseup(void) {
    INPUT in = {0};
    in.type = INPUT_MOUSE;
    in.mi.dwFlags = MOUSEEVENTF_LEFTUP;
    SendInput(1, &in, sizeof(in));
}
static void inp_click(int x, int y) {
    // clique-fantasma: salva pos, move, clica, restaura (~10ms)
    POINT cur; GetCursorPos(&cur);
    SetCursorPos(x, y);
    inp_mousedown(); Sleep(12); inp_mouseup();
    SetCursorPos(cur.x, cur.y);
}

// fishauto: controle 3 zonas (fisica gravidade/inercia do Fisch):
// longe = hold/release; perto = pulso (60/50ms); nunca bater nas bordas
static int fishauto(int seconds) {
    uint64_t dm0 = datamodel(); if (!is_ptr(dm0)) return 1;
    uint64_t players = find_child(dm0, "Players");
    uint64_t lp = is_ptr(players) ? r64(players + OFF_PLAYERS_LOCAL) : 0;
    uint64_t pg = is_ptr(lp) ? find_child(lp, "PlayerGui") : 0;
    if (!is_ptr(pg)) { printf("pg?\n"); return 1; }
    printf("fishauto v4 %ds (PD+FF+predicao, 20ms) — Ctrl+C sai\n", seconds);
    FILE* lg = fopen("C:\\hv\\logs\\fishauto.log", "w");
    if (lg) { fprintf(lg, "fishauto v2 start\n"); fclose(lg); }
    int holding = 0;
    DWORD t0 = GetTickCount();
    float lastZone = -1, lastFish = -1, zoneVel = 0, fishVel = 0;
    const float KP = 0.28f;      // ganho erro->velocidade desejada (1/tick)
    const float VMAX = 12.0f;    // vel desejada max px/tick
    const float LEAD = 2.5f;     // ticks de predicao do peixe
    for (int i = 0; i < seconds * 50; i++) {
        uint64_t fg = find_child(pg, "Fishing");
        uint8_t fen = 0;
        if (is_ptr(fg)) mo_read(fg + 0x48c, &fen, 1);
        // shake: botao do QTE -> clica no centro (spam a 20ms, qq estado)
        {
            uint64_t qte = find_child(pg, "QuickTimeEvents");
            if (is_ptr(qte)) {
                uint64_t arr = r64(qte + OFF_INST_CHILDREN);
                if (is_ptr(arr)) {
                    uint64_t s = r64(arr), e = r64(arr + 8);
                    if (is_ptr(s) && is_ptr(e) && e > s) {
                        uint64_t n = (e - s) / 8; if (n > 100) n = 100;
                        for (uint64_t j = 0; j < n; j++) {
                            uint64_t c = r64(s + j * 8);
                            if (!is_ptr(c)) continue;
                            char cl2[40] = {0}; classname2(c, cl2, sizeof(cl2));
                            if (!strcmp(cl2, "ImageButton")) {
                                float ap[2] = {0}, as[2] = {0};
                                mo_read(c + 0xf4, ap, 8); mo_read(c + 0xfc, as, 8);
                                if (as[0] > 4 && as[1] > 4)
                                    inp_click((int)(ap[0] + as[0] / 2), (int)(ap[1] + as[1] / 2));
                            }
                        }
                    }
                }
            }
        }
        if (!fen) {
            if (holding) { inp_mouseup(); holding = 0; }
            Sleep(60);
            continue;
        }
        uint64_t mainf = find_child(fg, "Main");
        uint64_t move = is_ptr(mainf) ? find_child(mainf, "Move") : 0;
        uint64_t fish = is_ptr(mainf) ? find_child(mainf, "Fish") : 0;
        if (!is_ptr(move) || !is_ptr(fish)) { Sleep(60); continue; }
        float mx = 0, mw = 0, fx = 0, tx0 = 0, tw = 0;
        mo_read(move + 0xf4, &mx, 4); mo_read(move + 0xfc, &mw, 4);
        mo_read(fish + 0xf4, &fx, 4);
        mo_read(mainf + 0xf4, &tx0, 4); mo_read(mainf + 0xfc, &tw, 4);
        float zone = mx + mw / 2.0f;
        float target = fx + 30.0f;
        float err = target - zone;
        if (lastZone >= 0) zoneVel = 0.25f * zoneVel + 0.75f * (zone - lastZone);
        if (lastFish >= 0) fishVel = 0.25f * fishVel + 0.75f * (target - lastFish);
        lastZone = zone;
        lastFish = target;
        // predicao do peixe (compensa latencia de leitura+input)
        float targetP = target + fishVel * LEAD;
        float errP = targetP - zone;
        // velocidade desejada = correcao do erro previsto + feedforward (clamp)
        float v_des = errP * KP + fishVel;
        if (v_des > VMAX) v_des = VMAX;
        if (v_des < -VMAX) v_des = -VMAX;
        // guarda de borda
        if (zone < tx0 + tw * 0.05f && zoneVel < 0) v_des = 0;
        if (zone > tx0 + tw * 0.95f && zoneVel > 0) v_des = 0;
        // deadband adaptativa (aperta quando o peixe ta rapido)
        float dband = 0.35f;
        float fv = fishVel < 0 ? -fishVel : fishVel;
        if (fv > 3.0f) dband = 0.2f;
        // decisao hold/release pela velocidade
        int want;
        if (zoneVel < v_des - dband) want = 1;
        else if (zoneVel > v_des + dband) want = 0;
        else want = holding;
        if (want && !holding) { inp_mousedown(); holding = 1; }
        else if (!want && holding) { inp_mouseup(); holding = 0; }
        if ((i % 33) == 0) {
            lg = fopen("C:\\hv\\logs\\fishauto.log", "a");
            if (lg) { fprintf(lg, "t=%.1f zone=%.0f fish=%.0f err=%.0f vel=%.1f vdes=%.1f hold=%d\n",
                              (GetTickCount() - t0) / 1000.0, zone, target, err, zoneVel, v_des, holding); fclose(lg); }
        }
        Sleep(20);
    }
    if (holding) inp_mouseup();
    return 0;
}


// scan helper: retorna ate 16 matches na faixa
static int scan_range(uint64_t start, uint64_t end, const void* pat, uint32_t plen, uint64_t* out, int maxout) {
    MO_CHEAT_SCAN_REQUEST* req = (MO_CHEAT_SCAN_REQUEST*)calloc(1, sizeof(*req) + plen);
    MO_CHEAT_SCAN_RESULT res; DWORD ret = 0;
    req->Magic = MO_REQUEST_MAGIC; req->ProcessId = g_pid;
    req->StartVa = start; req->EndVa = end; req->PatternLength = plen; req->Flags = 0;
    memcpy(req->Pattern, pat, plen);
    memset(&res, 0, sizeof(res));
    BOOL ok = DeviceIoControl(g_h, MO_IOCTL_CHEAT_SCAN, req, sizeof(*req) + plen, &res, sizeof(res), &ret, NULL);
    int n = 0;
    if (ok && res.Status == 0) {
        n = (int)res.MatchCount;
        if (n > maxout) n = maxout;
        for (int i = 0; i < n; i++) out[i] = res.Matches[i];
    }
    free(req);
    return n;
}

// progscan <sub>: hunt progress interno — 6 padroes x ranges amplas (paralelo)
static float read_barw(uint64_t pg) {
    uint64_t fg = find_child(pg, "Fishing");
    if (!is_ptr(fg)) return -1;
    uint64_t pb = find_child(fg, "Progress Bar");
    uint64_t bar = is_ptr(pb) ? find_child(pb, "Bar") : 0;
    if (!is_ptr(bar)) return -1;
    float bw = 0; mo_read(bar + 0xfc, &bw, 4);
    return bw;
}
static FILE* pslg;
#define PSLOG(...) do { fprintf(pslg, __VA_ARGS__); fflush(pslg); } while(0)
// cobertura total ~80GB em 6 subs
static const uint64_t PS_RANGES[6][2][2] = {
    {{0x10000000000ULL, 0x12000000000ULL}, {0x12000000000ULL, 0x14000000000ULL}}, // 0x100-0x140
    {{0x14000000000ULL, 0x16000000000ULL}, {0x16000000000ULL, 0x18000000000ULL}}, // 0x140-0x180
    {{0x18000000000ULL, 0x1A000000000ULL}, {0x1A000000000ULL, 0x1C000000000ULL}}, // 0x180-0x1C0
    {{0x1C000000000ULL, 0x1E000000000ULL}, {0x1E000000000ULL, 0x20000000000ULL}}, // 0x1C0-0x200
    {{0x20000000000ULL, 0x28000000000ULL}, {0x28000000000ULL, 0x30000000000ULL}}, // 0x200-0x300
    {{0x30000000000ULL, 0x40000000000ULL}, {0xC0000000000ULL, 0xC8000000000ULL}}, // 0x300-0x400 + 0xC00
};
static int progscan(int sub) {
    char lp[64];
    _snprintf(lp, sizeof(lp), "C:\\hv\\logs\\progscan%d.log", sub);
    pslg = fopen(lp, "w");
    uint64_t dm0 = datamodel(); if (!is_ptr(dm0)) return 1;
    uint64_t players = find_child(dm0, "Players");
    uint64_t lp2 = is_ptr(players) ? r64(players + OFF_PLAYERS_LOCAL) : 0;
    uint64_t pg = is_ptr(lp2) ? find_child(lp2, "PlayerGui") : 0;
    if (!is_ptr(pg)) return 1;
    PSLOG("progscan sub%d pid=%u\n", sub, g_pid);
    int round = 0;
    for (;;) {
        for (;;) {
            uint64_t fg = find_child(pg, "Fishing");
            uint8_t fen = 0;
            if (is_ptr(fg)) mo_read(fg + 0x48c, &fen, 1);
            if (fen) break;
            Sleep(80);
        }
        round++;
        Sleep(600);
        float bw1 = read_barw(pg);
        if (bw1 < 260) goto next;
        PSLOG("=== LUTA #%d === bw1=%.0f\n", round, bw1);
        {
            // 6 padroes
            double dA = bw1 / 818.0, dB = (bw1 - 249.0) / 570.0, dR = (double)bw1;
            float fA = (float)dA, fB = (float)dB, fR = (float)bw1;
            struct { const void* p; uint32_t len; const char* tag; double map; } pats[6] = {
                { &dA, 8, "dA", 0 }, { &fA, 4, "fA", 0 },
                { &dB, 8, "dB", 1 }, { &fB, 4, "fB", 1 },
                { &dR, 8, "dR", 2 }, { &fR, 4, "fR", 2 },
            };
            uint64_t hits[256]; int tags[256]; int total = 0;
            for (int r = 0; r < 2 && total < 240; r++) {
                for (int pt = 0; pt < 6 && total < 240; pt++) {
                    uint64_t m[16];
                    int n = scan_range(PS_RANGES[sub][r][0], PS_RANGES[sub][r][1], pats[pt].p, pats[pt].len, m, 16);
                    if (n) PSLOG("  %s @%llx: %d\n", pats[pt].tag, PS_RANGES[sub][r][0] >> 32, n);
                    for (int i = 0; i < n && total < 256; i++) { hits[total] = m[i]; tags[total] = pt; total++; }
                }
            }
            PSLOG("  total=%d; p2...\n", total);
            Sleep(1200);
            float bw2 = read_barw(pg);
            PSLOG("  bw2=%.0f\n", bw2);
            int finals = 0;
            for (int i = 0; i < total; i++) {
                double v = 0; float fv = 0; double want;
                int isf = (tags[i] & 1);
                if (isf) { if (!mo_read(hits[i], &fv, 4)) continue; v = fv; }
                else { if (!mo_read(hits[i], &v, 8)) continue; }
                int mp = tags[i] / 2;
                want = (mp == 0) ? bw2 / 818.0 : (mp == 1) ? (bw2 - 249.0) / 570.0 : (double)bw2;
                double d = v - want; if (d < 0) d = -d;
                double tol = (mp == 2) ? 8.0 : 0.02;
                if (d < tol) { PSLOG("  FINALISTA 0x%llX (%s)=%.4f\n", hits[i], pats[tags[i]].tag, v); finals++; }
            }
            PSLOG("  %d finalistas\n", finals);
        }
        next:
        for (;;) {
            uint64_t fg = find_child(pg, "Fishing");
            uint8_t fen = 0;
            if (is_ptr(fg)) mo_read(fg + 0x48c, &fen, 1);
            if (!fen) break;
            Sleep(300);
        }
        PSLOG("rearmado\n");
    }
    return 0;
}


// dumpbc <nome>: acha script por nome (recursivo em PlayerScripts) e despeja bytecode (+0x1C0)
static uint64_t dbc_visited[60000]; static int dbc_nv;
static uint64_t find_script_rec(uint64_t inst, const char* want, const char* wantcls, int depth) {
    if (!is_ptr(inst) || depth > 12) return 0;
    if (dbc_nv > 59000) return 0;
    for (int i = 0; i < dbc_nv; i++) if (dbc_visited[i] == inst) return 0;
    dbc_visited[dbc_nv++] = inst;
    char cls[40] = {0}; classname2(inst, cls, sizeof(cls));
    if (!strcmp(cls, wantcls)) {
        char nm[64] = {0};
        rname(inst, nm, sizeof(nm));
        if (!_stricmp(nm, want)) return inst;
    }
    uint64_t arr = r64(inst + OFF_INST_CHILDREN);
    if (is_ptr(arr)) {
        uint64_t s = r64(arr), e = r64(arr + 8);
        if (is_ptr(s) && is_ptr(e) && e > s) {
            uint64_t n = (e - s) / 8; if (n > 2000) n = 2000;
            for (uint64_t i = 0; i < n; i++) {
                uint64_t r = find_script_rec(r64(s + i * 8), want, wantcls, depth + 1);
                if (r) return r;
            }
        }
    }
    return 0;
}
static int dumpbc(const char* name) {
    uint64_t dm0 = datamodel(); if (!is_ptr(dm0)) return 1;
    uint64_t players = find_child(dm0, "Players");
    uint64_t lp = is_ptr(players) ? r64(players + OFF_PLAYERS_LOCAL) : 0;
    uint64_t ps = is_ptr(lp) ? find_child(lp, "PlayerScripts") : 0;
    uint64_t pg = is_ptr(lp) ? find_child(lp, "PlayerGui") : 0;
    const char* clss[2] = { "ModuleScript", "LocalScript" };
    uint64_t sc = 0;
    // caminho direto: PlayerGui>QuickTimeEvents>Events>nome
    if (is_ptr(pg)) {
        uint64_t qte = find_child(pg, "QuickTimeEvents");
        uint64_t ev = is_ptr(qte) ? find_child(qte, "Events") : 0;
        if (is_ptr(ev)) sc = find_child(ev, name);
    }
    for (int c = 0; c < 2 && !sc; c++) {
        if (is_ptr(ps)) { dbc_nv = 0; sc = find_script_rec(ps, name, clss[c], 0); }
        if (!sc && is_ptr(pg)) { dbc_nv = 0; sc = find_script_rec(pg, name, clss[c], 0); }
    }
    if (!sc) { printf("script %s nao achado\n", name); return 1; }
    printf("script %s @ 0x%llX\n", name, sc);
    uint64_t bcp = r64(sc + 0x1C0);
    printf("bytecode ptr(+0x1C0) = 0x%llX\n", bcp);
    if (!is_ptr(bcp)) {
        // tenta vizinhos
        for (uint64_t off = 0x1A0; off <= 0x200; off += 8) {
            uint64_t p = r64(sc + off);
            if (is_ptr(p)) printf("  +0x%llX = 0x%llX\n", off, p);
        }
        return 1;
    }
    // dump 512KB
    FILE* f = fopen("C:\\hv\\logs\\reelfish.bc", "wb");
    uint8_t buf[4096];
    for (int off = 0; off < 524288; off += sizeof(buf)) {
        if (!mo_read(bcp + off, buf, sizeof(buf))) break;
        fwrite(buf, 1, sizeof(buf), f);
    }
    fclose(f);
    printf("dump ok\n");
    return 0;
}


// castfind: procura BillboardGui (CastMeter) no char/PlayerGui durante o hold
static void dump_billboard(uint64_t bb, const char* path, int depth) {
    if (depth > 4 || !is_ptr(bb)) return;
    char nm[64] = {0}, cls[40] = {0};
    rname(bb, nm, sizeof(nm)); classname2(bb, cls, sizeof(cls));
    uint8_t vis = 0; mo_read(bb + 0x575, &vis, 1);
    float ap[2] = {0}, as[2] = {0};
    mo_read(bb + 0xf4, ap, 8); mo_read(bb + 0xfc, as, 8);
    printf("  %s%s [%s] vis=%d ap=%.0f,%.0f as=%.1f,%.1f\n", path, nm, cls, vis, ap[0], ap[1], as[0], as[1]);
    uint64_t arr = r64(bb + OFF_INST_CHILDREN);
    if (!is_ptr(arr)) return;
    uint64_t s = r64(arr), e = r64(arr + 8);
    if (!is_ptr(s) || !is_ptr(e) || e <= s) return;
    uint64_t n = (e - s) / 8; if (n > 30) n = 30;
    for (uint64_t i = 0; i < n; i++) {
        char p2[128];
        _snprintf(p2, sizeof(p2), "%s%s/", path, nm);
        dump_billboard(r64(s + i * 8), p2, depth + 1);
    }
}
static int castfind(int seconds) {
    uint64_t dm0 = datamodel(); if (!is_ptr(dm0)) return 1;
    uint64_t players = find_child(dm0, "Players");
    uint64_t lp = is_ptr(players) ? r64(players + OFF_PLAYERS_LOCAL) : 0;
    uint64_t pg = is_ptr(lp) ? find_child(lp, "PlayerGui") : 0;
    if (!is_ptr(lp)) return 1;
    for (int i = 0; i < seconds * 5; i++) {
        uint64_t chr = r64(lp + OFF_PLAYER_CHAR);
        printf("--- t=%.1f\n", i * 0.2);
        // BillboardGuis no char
        if (is_ptr(chr)) {
            uint64_t arr = r64(chr + OFF_INST_CHILDREN);
            if (is_ptr(arr)) {
                uint64_t s = r64(arr), e = r64(arr + 8);
                if (is_ptr(s) && is_ptr(e) && e > s) {
                    uint64_t n = (e - s) / 8; if (n > 100) n = 100;
                    for (uint64_t j = 0; j < n; j++) {
                        uint64_t c = r64(s + j * 8);
                        if (!is_ptr(c)) continue;
                        char cls[40] = {0}; classname2(c, cls, sizeof(cls));
                        if (strstr(cls, "Gui")) dump_billboard(c, "CHAR/", 0);
                    }
                }
            }
        }
        // BillboardGuis direto no PlayerGui
        if (is_ptr(pg)) {
            uint64_t arr = r64(pg + OFF_INST_CHILDREN);
            if (is_ptr(arr)) {
                uint64_t s = r64(arr), e = r64(arr + 8);
                if (is_ptr(s) && is_ptr(e) && e > s) {
                    uint64_t n = (e - s) / 8; if (n > 200) n = 200;
                    for (uint64_t j = 0; j < n; j++) {
                        uint64_t c = r64(s + j * 8);
                        if (!is_ptr(c)) continue;
                        char cls[40] = {0}; classname2(c, cls, sizeof(cls));
                        if (strstr(cls, "Billboard") || strstr(cls, "SurfaceGui")) dump_billboard(c, "PG/", 0);
                    }
                }
            }
        }
        Sleep(200);
    }
    return 0;
}


// oscillfind: acha elementos cujo AbsoluteSize oscila durante o hold (a barra de carga)
#define OSC_MAX 4000
static uint64_t osc_va[OSC_MAX];
static float osc_size[OSC_MAX][2];
static int osc_chg[OSC_MAX];
static int osc_n;
static void osc_walk(uint64_t inst, int depth) {
    if (!is_ptr(inst) || depth > 9 || osc_n >= OSC_MAX) return;
    char cls[40] = {0}; classname2(inst, cls, sizeof(cls));
    if (strstr(cls, "Frame") || strstr(cls, "Image") || strstr(cls, "Bar") || strstr(cls, "Label")) {
        int idx = osc_n++;
        if (idx < OSC_MAX) {
            osc_va[idx] = inst;
            mo_read(inst + 0xfc, osc_size[idx], 8);
        }
    }
    uint64_t arr = r64(inst + OFF_INST_CHILDREN);
    if (!is_ptr(arr)) return;
    uint64_t s = r64(arr), e = r64(arr + 8);
    if (!is_ptr(s) || !is_ptr(e) || e <= s) return;
    uint64_t n = (e - s) / 8; if (n > 300) n = 300;
    for (uint64_t i = 0; i < n; i++) osc_walk(r64(s + i * 8), depth + 1);
}
static int oscillfind(int seconds) {
    uint64_t dm0 = datamodel(); if (!is_ptr(dm0)) return 1;
    uint64_t players = find_child(dm0, "Players");
    uint64_t lp = is_ptr(players) ? r64(players + OFF_PLAYERS_LOCAL) : 0;
    uint64_t pg = is_ptr(lp) ? find_child(lp, "PlayerGui") : 0;
    if (!is_ptr(pg)) return 1;
    memset(osc_chg, 0, sizeof(osc_chg));
    // snapshot inicial
    osc_n = 0;
    osc_walk(pg, 0);
    int total = osc_n;
    printf("oscillfind: %d elementos; monitorando %ds (segura a carga!)\n", total, seconds);
    for (int it = 0; it < seconds * 10; it++) {
        for (int i = 0; i < total; i++) {
            float cur[2] = {0};
            if (!mo_read(osc_va[i] + 0xfc, cur, 8)) continue;
            float dx = cur[0] - osc_size[i][0], dy = cur[1] - osc_size[i][1];
            if (dx < 0) dx = -dx; if (dy < 0) dy = -dy;
            if (dx > 1.5f || dy > 1.5f) {
                osc_chg[i]++;
                osc_size[i][0] = cur[0]; osc_size[i][1] = cur[1];
            }
        }
        Sleep(100);
    }
    // reporta os que mais mudaram
    for (int i = 0; i < total; i++) {
        if (osc_chg[i] >= 3) {
            char nm[64] = {0}, cls[40] = {0};
            rname(osc_va[i], nm, sizeof(nm)); classname2(osc_va[i], cls, sizeof(cls));
            uint64_t par = r64(osc_va[i] + 0x60);
            char pn[64] = {0}; if (is_ptr(par)) rname(par, pn, sizeof(pn));
            uint64_t gp = is_ptr(par) ? r64(par + 0x60) : 0;
            char gn[64] = {0}; if (is_ptr(gp)) rname(gp, gn, sizeof(gn));
            printf("OSC x%d %s/%s/%s [%s] size=%.0f,%.0f va=0x%llX\n",
                   osc_chg[i], gn, pn, nm, cls, osc_size[i][0], osc_size[i][1], osc_va[i]);
        }
    }
    printf("fim\n");
    return 0;
}


// wsfind: procura *Gui na Workspace/Camera durante o hold (a barra eh BillboardGui la)
static void wsf_walk(uint64_t inst, int depth, int* count) {
    if (!is_ptr(inst) || depth > 8 || *count > 3000) return;
    (*count)++;
    char cls[40] = {0}, nm[64] = {0};
    classname2(inst, cls, sizeof(cls));
    if (strstr(cls, "Billboard") || strstr(cls, "SurfaceGui")) {
        rname(inst, nm, sizeof(nm));
        printf("GUI %s [%s] @0x%llX\n", nm, cls, inst);
        // dump filhos (frames da barra)
        uint64_t arr = r64(inst + OFF_INST_CHILDREN);
        if (is_ptr(arr)) {
            uint64_t s = r64(arr), e = r64(arr + 8);
            if (is_ptr(s) && is_ptr(e) && e > s) {
                uint64_t n = (e - s) / 8; if (n > 20) n = 20;
                for (uint64_t i = 0; i < n; i++) {
                    uint64_t c = r64(s + i * 8);
                    if (!is_ptr(c)) continue;
                    char cn[64] = {0}, cc[40] = {0};
                    rname(c, cn, sizeof(cn)); classname2(c, cc, sizeof(cc));
                    float as[2] = {0}; mo_read(c + 0xfc, as, 8);
                    printf("   %s [%s] as=%.1f,%.1f\n", cn, cc, as[0], as[1]);
                }
            }
        }
    }
    uint64_t arr = r64(inst + OFF_INST_CHILDREN);
    if (!is_ptr(arr)) return;
    uint64_t s = r64(arr), e = r64(arr + 8);
    if (!is_ptr(s) || !is_ptr(e) || e <= s) return;
    uint64_t n = (e - s) / 8; if (n > 400) n = 400;
    for (uint64_t i = 0; i < n; i++) wsf_walk(r64(s + i * 8), depth + 1, count);
}
static int wsfind(void) {
    uint64_t dm0 = datamodel(); if (!is_ptr(dm0)) return 1;
    uint64_t ws = r64(dm0 + OFF_DM_WORKSPACE);
    if (!is_ptr(ws)) { printf("ws?\n"); return 1; }
    int count = 0;
    wsf_walk(ws, 0, &count);
    printf("wsfind: %d nos\n", count);
    return 0;
}


// pgdiff <espera>: snapshot T0, espera N s (ele segura a carga), T1, lista elementos NOVOS
static int pgdiff(int waitS) {
    uint64_t dm0 = datamodel(); if (!is_ptr(dm0)) return 1;
    uint64_t players = find_child(dm0, "Players");
    uint64_t lp = is_ptr(players) ? r64(players + OFF_PLAYERS_LOCAL) : 0;
    uint64_t pg = is_ptr(lp) ? find_child(lp, "PlayerGui") : 0;
    if (!is_ptr(pg)) return 1;
    // T0
    osc_n = 0;
    osc_walk(pg, 0);
    int t0n = osc_n;
    printf("T0: %d elementos (idle). Esperando %ds...\n", t0n, waitS);
    Sleep(waitS * 1000);
    // T1: re-walk e compara
    static uint64_t t1va[OSC_MAX];
    int t1n = 0;
    // walk manual coletando
    uint64_t stack[8192]; int sp = 0;
    stack[sp++] = pg;
    while (sp > 0 && t1n < OSC_MAX) {
        uint64_t inst = stack[--sp];
        if (!is_ptr(inst)) continue;
        // esta em T0?
        int found = 0;
        for (int i = 0; i < t0n; i++) if (osc_va[i] == inst) { found = 1; break; }
        if (!found) {
            char nm[64] = {0}, cls[40] = {0};
            rname(inst, nm, sizeof(nm)); classname2(inst, cls, sizeof(cls));
            if (strstr(cls, "Frame") || strstr(cls, "Image") || strstr(cls, "Label") || strstr(cls, "Gui")) {
                uint64_t par = r64(inst + 0x60);
                char pn[64] = {0}; if (is_ptr(par)) rname(par, pn, sizeof(pn));
                uint64_t gp = is_ptr(par) ? r64(par + 0x60) : 0;
                char gn[64] = {0}; if (is_ptr(gp)) rname(gp, gn, sizeof(gn));
                float ap[2] = {0}, as[2] = {0};
                mo_read(inst + 0xf4, ap, 8); mo_read(inst + 0xfc, as, 8);
                printf("NOVO %s/%s/%s [%s] ap=%.0f,%.0f as=%.1f,%.1f va=0x%llX\n",
                       gn, pn, nm, cls, ap[0], ap[1], as[0], as[1], inst);
                t1n++;
            }
        }
        uint64_t arr = r64(inst + OFF_INST_CHILDREN);
        if (is_ptr(arr)) {
            uint64_t s = r64(arr), e = r64(arr + 8);
            if (is_ptr(s) && is_ptr(e) && e > s) {
                uint64_t n = (e - s) / 8; if (n > 400) n = 400;
                for (uint64_t i = 0; i < n && sp < 8000; i++) stack[sp++] = r64(s + i * 8);
            }
        }
    }
    printf("T1: %d novos\n", t1n);
    return 0;
}



static HWND g_rbxHwnd;
static BOOL CALLBACK enum_hwnd(HWND w, LPARAM lp) {
    DWORD pid = 0; GetWindowThreadProcessId(w, &pid);
    if (pid == (DWORD)lp && IsWindowVisible(w)) {
        char t[128] = {0}; GetWindowTextA(w, t, sizeof(t));
        if (strstr(t, "Roblox")) { g_rbxHwnd = w; return FALSE; }
    }
    return TRUE;
}
static int pmclick(int x, int y, int hold) {
    g_rbxHwnd = NULL;
    EnumWindows(enum_hwnd, (LPARAM)g_pid);
    if (!g_rbxHwnd) { printf("hwnd?\n"); return 1; }
    LPARAM lp2 = MAKELPARAM(x, y);
    PostMessageA(g_rbxHwnd, WM_LBUTTONDOWN, MK_LBUTTON, lp2);
    Sleep(hold);
    PostMessageA(g_rbxHwnd, WM_LBUTTONUP, 0, lp2);
    printf("pmclick %d,%d -> hwnd=0x%p\n", x, y, g_rbxHwnd);
    return 0;
}

// fishloop: ciclo completo autonomo — cast -> shake -> minigame -> recast (sem Lua)
// maquina unica de estado do mouse: nunca deixa o botao travado
static int fishloop(int seconds) {
    uint64_t dm0 = datamodel(); if (!is_ptr(dm0)) return 1;
    uint64_t players = find_child(dm0, "Players");
    uint64_t lp = is_ptr(players) ? r64(players + OFF_PLAYERS_LOCAL) : 0;
    uint64_t pg = is_ptr(lp) ? find_child(lp, "PlayerGui") : 0;
    if (!is_ptr(pg)) { printf("pg?\n"); return 1; }
    g_rbxHwnd = NULL;
    EnumWindows(enum_hwnd, (LPARAM)g_pid);
    enum { ST_CAST_DOWN, ST_CAST_HOLD, ST_WAIT_SHAKE, ST_SHAKE, ST_MINIGAME, ST_RECOVER } st = ST_CAST_DOWN;
    DWORD tState = GetTickCount(), t0 = tState;
    int holding = 0;
    float lastZone = -1, lastFish = -1, zoneVel = 0, fishVel = 0;
    const float KP = 0.28f, VMAX = 12.0f, LEAD = 2.5f;
    printf("fishloop %ds\n", seconds);
    #define MOUSE_DOWN() do { if (!holding) { inp_mousedown(); holding = 1; } } while(0)
    #define MOUSE_UP() do { if (holding) { inp_mouseup(); holding = 0; } } while(0)
    for (int i = 0; i < seconds * 50 && GetTickCount() - t0 < (DWORD)seconds * 1000; i++) {
        uint64_t fg = find_child(pg, "Fishing");
        uint8_t fen = 0;
        if (is_ptr(fg)) mo_read(fg + 0x48c, &fen, 1);
        uint64_t qte = find_child(pg, "QuickTimeEvents");
        uint64_t btn = 0;
        if (is_ptr(qte)) {
            uint64_t arr = r64(qte + OFF_INST_CHILDREN);
            if (is_ptr(arr)) {
                uint64_t s = r64(arr), e = r64(arr + 8);
                if (is_ptr(s) && is_ptr(e) && e > s) {
                    uint64_t n = (e - s) / 8; if (n > 100) n = 100;
                    for (uint64_t j = 0; j < n; j++) {
                        uint64_t c = r64(s + j * 8);
                        if (!is_ptr(c)) continue;
                        char cl2[40] = {0}; classname2(c, cl2, sizeof(cl2));
                        if (!strcmp(cl2, "ImageButton")) { btn = c; break; }
                    }
                }
            }
        }
        DWORD el = GetTickCount() - tState;
        switch (st) {
        case ST_CAST_DOWN:
            MOUSE_DOWN();
            tState = GetTickCount();
            st = ST_CAST_HOLD;
            break;
        case ST_CAST_HOLD:
            if (el >= 1000) { MOUSE_UP(); tState = GetTickCount(); st = ST_WAIT_SHAKE; }
            break;
        case ST_WAIT_SHAKE:
            if (btn) { st = ST_SHAKE; break; }
            if (fen) { tState = GetTickCount(); st = ST_MINIGAME; break; }
            if (el > 12000) { st = ST_CAST_DOWN; } // nao mordeu: recast
            break;
        case ST_SHAKE:
            if (btn) {
                float ap[2] = {0}, as[2] = {0};
                mo_read(btn + 0xf4, ap, 8); mo_read(btn + 0xfc, as, 8);
                if (as[0] > 4 && as[1] > 4) {
                    int cx = (int)(ap[0] + as[0] / 2), cy = (int)(ap[1] + as[1] / 2);
                    if (el < 4000 && g_rbxHwnd) {
                        // PostMessage: sem mover o cursor
                        LPARAM lp3 = MAKELPARAM(cx, cy);
                        PostMessageA(g_rbxHwnd, WM_LBUTTONDOWN, MK_LBUTTON, lp3);
                        Sleep(10);
                        PostMessageA(g_rbxHwnd, WM_LBUTTONUP, 0, lp3);
                    } else {
                        // fallback: ghost-click SendInput
                        POINT cur; GetCursorPos(&cur);
                        SetCursorPos(cx, cy);
                        INPUT in2 = {0}; in2.type = INPUT_MOUSE; in2.mi.dwFlags = MOUSEEVENTF_LEFTDOWN;
                        SendInput(1, &in2, sizeof(in2)); Sleep(8);
                        in2.mi.dwFlags = MOUSEEVENTF_LEFTUP; SendInput(1, &in2, sizeof(in2));
                        SetCursorPos(cur.x, cur.y);
                    }
                }
                Sleep(40);
            } else {
                tState = GetTickCount();
                st = fen ? ST_MINIGAME : ST_CAST_DOWN;
            }
            break;
        case ST_MINIGAME: {
            if (!fen) { MOUSE_UP(); tState = GetTickCount(); st = ST_RECOVER; break; }
            if (el > 40000) { MOUSE_UP(); tState = GetTickCount(); st = ST_CAST_DOWN; break; } // watchdog
            uint64_t mainf = find_child(fg, "Main");
            uint64_t move = is_ptr(mainf) ? find_child(mainf, "Move") : 0;
            uint64_t fish = is_ptr(mainf) ? find_child(mainf, "Fish") : 0;
            if (!is_ptr(move) || !is_ptr(fish)) break;
            float mx = 0, mw = 0, fx = 0, tx0 = 0, tw = 0;
            mo_read(move + 0xf4, &mx, 4); mo_read(move + 0xfc, &mw, 4);
            mo_read(fish + 0xf4, &fx, 4);
            mo_read(mainf + 0xf4, &tx0, 4); mo_read(mainf + 0xfc, &tw, 4);
            float zone = mx + mw / 2.0f, target = fx + 30.0f;
            if (lastZone >= 0) zoneVel = 0.25f * zoneVel + 0.75f * (zone - lastZone);
            if (lastFish >= 0) fishVel = 0.25f * fishVel + 0.75f * (target - lastFish);
            lastZone = zone; lastFish = target;
            float errP = (target + fishVel * LEAD) - zone;
            float v_des = errP * KP + fishVel;
            if (v_des > VMAX) v_des = VMAX;
            if (v_des < -VMAX) v_des = -VMAX;
            if (zone < tx0 + tw * 0.05f && zoneVel < 0) v_des = 0;
            if (zone > tx0 + tw * 0.95f && zoneVel > 0) v_des = 0;
            float fv = fishVel < 0 ? -fishVel : fishVel;
            float dband = fv > 3.0f ? 0.2f : 0.35f;
            if (zoneVel < v_des - dband) MOUSE_DOWN();
            else if (zoneVel > v_des + dband) MOUSE_UP();
            break;
        }
        case ST_RECOVER:
            if (el > 1500) st = ST_CAST_DOWN;
            break;
        }
        Sleep(20);
    }
    if (holding) inp_mouseup();
    return 0;
}


// pmclick <x> <y>: PostMessage WM_LBUTTON na janela do Roblox (sem mover cursor)


// caminfo: dump camera CFrame+FOV candidates (valida offsets p/ W2S)
static int caminfo(void) {
    uint64_t dm0 = datamodel(); if (!is_ptr(dm0)) return 1;
    uint64_t ws = r64(dm0 + OFF_DM_WORKSPACE);
    if (!is_ptr(ws)) return 1;
    uint64_t cam = r64(ws + 0x438); // CurrentCamera? tentativa
    // tenta achar por nome/classe via children
    uint64_t arr = r64(ws + OFF_INST_CHILDREN);
    if (is_ptr(arr)) {
        uint64_t s = r64(arr), e = r64(arr + 8);
        if (is_ptr(s) && is_ptr(e) && e > s) {
            uint64_t n = (e - s) / 8; if (n > 200) n = 200;
            for (uint64_t i = 0; i < n; i++) {
                uint64_t c = r64(s + i * 8);
                if (!is_ptr(c)) continue;
                char cls[40] = {0}; classname2(c, cls, sizeof(cls));
                if (!strcmp(cls, "Camera")) { cam = c; break; }
            }
        }
    }
    if (!is_ptr(cam)) { printf("camera?\n"); return 1; }
    printf("camera @ 0x%llX\n", cam);
    // CFrame candidato +0xC0 (12 floats) e FOV varredura
    float cf[12]; mo_read(cam + 0xc0, cf, sizeof(cf));
    printf("cf@0xc0: ");
    for (int i = 0; i < 12; i++) printf("%.2f ", cf[i]);
    printf("\n");
    // pos deve estar perto do char; scan floats 0.5..120 como FOV candidato
    for (uint64_t off = 0x100; off < 0x400; off += 4) {
        float f = 0; mo_read(cam + off, &f, 4);
        if (f > 20.0f && f < 120.0f && f == (float)(int)f && f >= 50.0f && f <= 90.0f)
            printf("  fov? +0x%llX = %.1f\n", off, f);
    }
    return 0;
}


// vetest: valida o VE do header (0x879a218, matrix+0x1b0, dims+0xb10)
static int vetest(void) {
    uint64_t ve = r64(g_base + 0x879a218ULL);
    printf("VE(header)=0x%llX\n", ve);
    if (!is_ptr(ve)) return 1;
    float m[16];
    mo_read(ve + 0x1b0, m, sizeof(m));
    printf("vm+0x1b0:\n  %.4f %.4f %.4f %.4f\n  %.4f %.4f %.4f %.4f\n  %.4f %.4f %.4f %.4f\n  %.4f %.4f %.4f %.4f\n",
           m[0],m[1],m[2],m[3], m[4],m[5],m[6],m[7], m[8],m[9],m[10],m[11], m[12],m[13],m[14],m[15]);
    int dims[2] = {0}; mo_read(ve + 0xb10, dims, 8);
    printf("dims+0xb10 = %d x %d\n", dims[0], dims[1]);
    // valida: projeta o LocalPlayer p/ ver se cai na tela
    uint64_t dm0 = datamodel();
    uint64_t players = find_child(dm0, "Players");
    uint64_t lp = is_ptr(players) ? r64(players + OFF_PLAYERS_LOCAL) : 0;
    uint64_t chr = is_ptr(lp) ? r64(lp + OFF_PLAYER_CHAR) : 0;
    uint64_t hrp = is_ptr(chr) ? find_child(chr, "HumanoidRootPart") : 0;
    uint64_t prim = is_ptr(hrp) ? r64(hrp + OFF_PART_PRIM) : 0;
    float p[3] = {0}; if (is_ptr(prim)) mo_read(prim + OFF_PRIM_POS, p, 12);
    printf("me=(%.1f %.1f %.1f)\n", p[0], p[1], p[2]);
    float qx = p[0]*m[0] + p[1]*m[1] + p[2]*m[2] + m[3];
    float qy = p[0]*m[4] + p[1]*m[5] + p[2]*m[6] + m[7];
    float qw = p[0]*m[12] + p[1]*m[13] + p[2]*m[14] + m[15];
    printf("ndc=(%.3f %.3f) qw=%.3f\n", qx/qw, qy/qw, qw);
    return 0;
}


// wstop: lista children top-level do Workspace (nome/classe/contagem) p/ escolher categorias de ESP
static int wstop(void) {
    uint64_t dm0 = datamodel(); if (!is_ptr(dm0)) return 1;
    uint64_t ws = r64(dm0 + OFF_DM_WORKSPACE);
    if (!is_ptr(ws)) return 1;
    uint64_t arr = r64(ws + OFF_INST_CHILDREN);
    if (!is_ptr(arr)) return 1;
    uint64_t s = r64(arr), e = r64(arr + 8);
    if (!is_ptr(s) || !is_ptr(e) || e <= s) return 1;
    uint64_t n = (e - s) / 8; if (n > 3000) n = 3000;
    for (uint64_t i = 0; i < n; i++) {
        uint64_t c = r64(s + i * 8);
        if (!is_ptr(c)) continue;
        char nm[80] = {0}, cls[48] = {0};
        rname(c, nm, sizeof(nm)); classname2(c, cls, sizeof(cls));
        // conta filhos
        uint64_t a2 = r64(c + OFF_INST_CHILDREN);
        int kids = 0;
        if (is_ptr(a2)) { uint64_t s2 = r64(a2), e2 = r64(a2 + 8); if (is_ptr(s2) && is_ptr(e2) && e2 > s2) kids = (int)((e2 - s2) / 8); }
        printf("%s [%s] kids=%d\n", nm, cls, kids);
    }
    return 0;
}


// oredump: mostra a estrutura de 2 filhos da pasta Ores/Drops (3 niveis)
static void od_walk(uint64_t inst, int depth) {
    if (!is_ptr(inst) || depth > 4) return;
    char nm[64] = {0}, cls[40] = {0};
    rname(inst, nm, sizeof(nm)); classname2(inst, cls, sizeof(cls));
    for (int i = 0; i < depth; i++) printf("  ");
    printf("%s [%s]\n", nm, cls);
    uint64_t arr = r64(inst + OFF_INST_CHILDREN);
    if (!is_ptr(arr)) return;
    uint64_t s = r64(arr), e = r64(arr + 8);
    if (!is_ptr(s) || !is_ptr(e) || e <= s) return;
    uint64_t n = (e - s) / 8; if (n > 6) n = 6;
    for (uint64_t i = 0; i < n; i++) od_walk(r64(s + i * 8), depth + 1);
}
static int oredump(const char* folder) {
    uint64_t dm0 = datamodel(); if (!is_ptr(dm0)) return 1;
    uint64_t ws = r64(dm0 + OFF_DM_WORKSPACE);
    uint64_t f = is_ptr(ws) ? find_child(ws, folder) : 0;
    if (!is_ptr(f)) { printf("pasta %s?\n", folder); return 1; }
    printf("== %s ==\n", folder);
    uint64_t arr = r64(f + OFF_INST_CHILDREN);
    if (!is_ptr(arr)) return 1;
    uint64_t s = r64(arr), e = r64(arr + 8);
    if (!is_ptr(s) || !is_ptr(e) || e <= s) return 1;
    uint64_t n = (e - s) / 8;
    printf("(%llu filhos)\n", n);
    if (n > 2) n = 2;
    for (uint64_t i = 0; i < n; i++) od_walk(r64(s + i * 8), 0);
    return 0;
}


// farmdbg: lista filhos das pastas do farm com parte e posicao (o que o Lua ve)
static void farmdbg1(const char* folder) {
    uint64_t dm0 = datamodel(); if (!is_ptr(dm0)) return;
    uint64_t ws = r64(dm0 + OFF_DM_WORKSPACE);
    uint64_t f = is_ptr(ws) ? find_child(ws, folder) : 0;
    if (!is_ptr(f)) { printf("%s: vazio/inexistente\n", folder); return; }
    uint64_t arr = r64(f + OFF_INST_CHILDREN);
    if (!is_ptr(arr)) { printf("%s: sem filhos\n", folder); return; }
    uint64_t s = r64(arr), e = r64(arr + 8);
    if (!is_ptr(s) || !is_ptr(e) || e <= s) { printf("%s: 0 filhos\n", folder); return; }
    uint64_t n = (e - s) / 8;
    printf("== %s (%llu filhos) ==\n", folder, n);
    if (n > 8) n = 8;
    for (uint64_t i = 0; i < n; i++) {
        uint64_t c = r64(s + i * 8);
        if (!is_ptr(c)) continue;
        char nm[64] = {0}, cls[40] = {0};
        rname(c, nm, sizeof(nm)); classname2(c, cls, sizeof(cls));
        // cheapPart 2 niveis
        uint64_t part = 0;
        uint64_t a1 = r64(c + OFF_INST_CHILDREN);
        if (is_ptr(a1)) {
            uint64_t s1 = r64(a1), e1 = r64(a1 + 8);
            if (is_ptr(s1) && is_ptr(e1) && e1 > s1) {
                uint64_t n1 = (e1 - s1) / 8; if (n1 > 20) n1 = 20;
                for (uint64_t j = 0; j < n1 && !part; j++) {
                    uint64_t c1 = r64(s1 + j * 8);
                    if (!is_ptr(c1)) continue;
                    char cl1[40] = {0}; classname2(c1, cl1, sizeof(cl1));
                    if (!strcmp(cl1, "Part") || !strcmp(cl1, "MeshPart") || !strcmp(cl1, "UnionOperation")) part = c1;
                    else {
                        uint64_t a2 = r64(c1 + OFF_INST_CHILDREN);
                        if (is_ptr(a2)) {
                            uint64_t s2 = r64(a2), e2 = r64(a2 + 8);
                            if (is_ptr(s2) && is_ptr(e2) && e2 > s2) {
                                uint64_t n2 = (e2 - s2) / 8; if (n2 > 20) n2 = 20;
                                for (uint64_t k = 0; k < n2 && !part; k++) {
                                    uint64_t c2 = r64(s2 + k * 8);
                                    if (!is_ptr(c2)) continue;
                                    char cl2[40] = {0}; classname2(c2, cl2, sizeof(cl2));
                                    if (!strcmp(cl2, "Part") || !strcmp(cl2, "MeshPart") || !strcmp(cl2, "UnionOperation")) part = c2;
                                }
                            }
                        }
                    }
                }
            }
        }
        float p[3] = {0};
        if (is_ptr(part)) {
            uint64_t prim = r64(part + OFF_PART_PRIM);
            if (is_ptr(prim)) mo_read(prim + OFF_PRIM_POS, p, 12);
        }
        printf("  %s [%s] part=%s pos=%.0f,%.0f,%.0f\n", nm, cls, is_ptr(part) ? "OK" : "NENHUMA", p[0], p[1], p[2]);
    }
}
static int farmdbg(void) {
    farmdbg1("Ores");
    farmdbg1("Drops");
    farmdbg1("Fruit Chests");
    farmdbg1("Entities");
    return 0;
}


// orescan: varre workspace procurando Models com nome de ore e imprime posicoes
static int orescan(void) {
    uint64_t dm0 = datamodel(); if (!is_ptr(dm0)) return 1;
    uint64_t ws = r64(dm0 + OFF_DM_WORKSPACE);
    if (!is_ptr(ws)) return 1;
    const char* pats[] = { "Copper", "Iron", "Gold", "Silver", "Bronze", "Tin", "Vein", "Deposit", "Mineral", "Celest", "Bronze", "Coal", "ore", "Ore", "Rock", "Node", "Crystal", "Stone" };
    int found = 0;
    uint64_t stack[4096]; int sp = 0;
    stack[sp++] = ws;
    int nodes = 0;
    while (sp > 0 && nodes < 30000 && found < 40) {
        uint64_t inst = stack[--sp];
        if (!is_ptr(inst)) continue;
        nodes++;
        char nm[80] = {0}, cls[40] = {0};
        rname(inst, nm, sizeof(nm)); classname2(inst, cls, sizeof(cls));
        for (int p = 0; p < 18; p++) {
            if (nm[0] && strstr(nm, pats[p])) {
                // posicao via primeiro BasePart ate 2 niveis
                float pos[3] = {0};
                uint64_t part = 0;
                uint64_t a1 = r64(inst + OFF_INST_CHILDREN);
                if (is_ptr(a1)) {
                    uint64_t s1 = r64(a1), e1 = r64(a1 + 8);
                    if (is_ptr(s1) && is_ptr(e1) && e1 > s1) {
                        uint64_t n1 = (e1 - s1) / 8; if (n1 > 30) n1 = 30;
                        for (uint64_t j = 0; j < n1 && !part; j++) {
                            uint64_t c1 = r64(s1 + j * 8);
                            if (!is_ptr(c1)) continue;
                            char cl1[40] = {0}; classname2(c1, cl1, sizeof(cl1));
                            if (!strcmp(cl1, "Part") || !strcmp(cl1, "MeshPart") || !strcmp(cl1, "UnionOperation")) part = c1;
                        }
                    }
                }
                if (is_ptr(part)) {
                    uint64_t prim = r64(part + OFF_PART_PRIM);
                    if (is_ptr(prim)) mo_read(prim + OFF_PRIM_POS, pos, 12);
                }
                // caminho: pai
                uint64_t par = r64(inst + 0x60);
                char pn[64] = {0}; if (is_ptr(par)) rname(par, pn, sizeof(pn));
                printf("%s/%s [%s] pos=%.0f,%.0f,%.0f\n", pn, nm, cls, pos[0], pos[1], pos[2]);
                found++;
                break;
            }
        }
        uint64_t arr = r64(inst + OFF_INST_CHILDREN);
        if (is_ptr(arr)) {
            uint64_t s = r64(arr), e = r64(arr + 8);
            if (is_ptr(s) && is_ptr(e) && e > s) {
                uint64_t n = (e - s) / 8; if (n > 500) n = 500;
                for (uint64_t i = 0; i < n && sp < 4000; i++) stack[sp++] = r64(s + i * 8);
            }
        }
    }
    printf("orescan: %d nodes, %d matches\n", nodes, found);
    return 0;
}


// around: lista tudo num raio de N studs do player (nome/classe/dist)
static int around(int radius) {
    uint64_t dm0 = datamodel(); if (!is_ptr(dm0)) return 1;
    uint64_t players = find_child(dm0, "Players");
    uint64_t lp = is_ptr(players) ? r64(players + OFF_PLAYERS_LOCAL) : 0;
    uint64_t chr = is_ptr(lp) ? r64(lp + OFF_PLAYER_CHAR) : 0;
    uint64_t hrp = is_ptr(chr) ? find_child(chr, "HumanoidRootPart") : 0;
    uint64_t prim = is_ptr(hrp) ? r64(hrp + OFF_PART_PRIM) : 0;
    float me[3] = {0}; if (is_ptr(prim)) mo_read(prim + OFF_PRIM_POS, me, 12);
    printf("eu=(%.0f %.0f %.0f) raio=%d\n", me[0], me[1], me[2], radius);
    uint64_t ws = r64(dm0 + OFF_DM_WORKSPACE);
    uint64_t stack[8192]; int sp = 0;
    stack[sp++] = ws;
    int nodes = 0, found = 0;
    while (sp > 0 && nodes < 60000) {
        uint64_t inst = stack[--sp];
        if (!is_ptr(inst)) continue;
        nodes++;
        char cls[40] = {0}; classname2(inst, cls, sizeof(cls));
        if (!strcmp(cls, "Part") || !strcmp(cls, "MeshPart") || !strcmp(cls, "UnionOperation")) {
            uint64_t prim2 = r64(inst + OFF_PART_PRIM);
            float p[3] = {0};
            if (is_ptr(prim2)) mo_read(prim2 + OFF_PRIM_POS, p, 12);
            float dx = p[0]-me[0], dy = p[1]-me[1], dz = p[2]-me[2];
            float d = dx*dx + dy*dy + dz*dz;
            if (d < (float)(radius*radius) && is_ptr(prim2)) {
                char nm[64] = {0}; rname(inst, nm, sizeof(nm));
                uint64_t par = r64(inst + 0x60);
                char pn[64] = {0}; if (is_ptr(par)) rname(par, pn, sizeof(pn));
                uint64_t gp = is_ptr(par) ? r64(par + 0x60) : 0;
                char gn[64] = {0}; if (is_ptr(gp)) rname(gp, gn, sizeof(gn));
                printf("%s/%s/%s [%s] d=%.0f pos=%.0f,%.0f,%.0f\n", gn, pn, nm, cls, d > 0 ? sqrtf(d) : 0, p[0], p[1], p[2]);
                found++;
                if (found > 60) break;
            }
        }
        uint64_t arr = r64(inst + OFF_INST_CHILDREN);
        if (is_ptr(arr)) {
            uint64_t s = r64(arr), e = r64(arr + 8);
            if (is_ptr(s) && is_ptr(e) && e > s) {
                uint64_t n = (e - s) / 8; if (n > 600) n = 600;
                for (uint64_t i = 0; i < n && sp < 8100; i++) stack[sp++] = r64(s + i * 8);
            }
        }
    }
    printf("around: %d nodes, %d proximos\n", nodes, found);
    return 0;
}


// islands: lista children de Islands e conta parts proximas do player em cada um
static void count_near(uint64_t inst, float* me, float radius, int* cnt, int* nodes) {
    if (!is_ptr(inst) || *nodes > 40000) return;
    (*nodes)++;
    char cls[40] = {0}; classname2(inst, cls, sizeof(cls));
    if (!strcmp(cls, "Part") || !strcmp(cls, "MeshPart") || !strcmp(cls, "UnionOperation")) {
        uint64_t prim = r64(inst + OFF_PART_PRIM);
        float p[3] = {0};
        if (is_ptr(prim) && mo_read(prim + OFF_PRIM_POS, p, 12)) {
            float dx = p[0]-me[0], dy = p[1]-me[1], dz = p[2]-me[2];
            if (dx*dx + dy*dy + dz*dz < radius*radius) (*cnt)++;
        }
    }
    uint64_t arr = r64(inst + OFF_INST_CHILDREN);
    if (!is_ptr(arr)) return;
    uint64_t s = r64(arr), e = r64(arr + 8);
    if (!is_ptr(s) || !is_ptr(e) || e <= s) return;
    uint64_t n = (e - s) / 8; if (n > 500) n = 500;
    for (uint64_t i = 0; i < n; i++) count_near(r64(s + i * 8), me, radius, cnt, nodes);
}
static int islands(void) {
    uint64_t dm0 = datamodel(); if (!is_ptr(dm0)) return 1;
    uint64_t players = find_child(dm0, "Players");
    uint64_t lp = is_ptr(players) ? r64(players + OFF_PLAYERS_LOCAL) : 0;
    uint64_t chr = is_ptr(lp) ? r64(lp + OFF_PLAYER_CHAR) : 0;
    uint64_t hrp = is_ptr(chr) ? find_child(chr, "HumanoidRootPart") : 0;
    uint64_t prim = is_ptr(hrp) ? r64(hrp + OFF_PART_PRIM) : 0;
    float me[3] = {0}; if (is_ptr(prim)) mo_read(prim + OFF_PRIM_POS, me, 12);
    printf("eu=(%.0f %.0f %.0f)\n", me[0], me[1], me[2]);
    uint64_t ws = r64(dm0 + OFF_DM_WORKSPACE);
    uint64_t isl2 = is_ptr(ws) ? find_child(ws, "Islands") : 0;
    if (!is_ptr(isl2)) { printf("Islands?\n"); return 1; }
    uint64_t arr = r64(isl2 + OFF_INST_CHILDREN);
    if (!is_ptr(arr)) return 1;
    uint64_t s = r64(arr), e = r64(arr + 8);
    if (!is_ptr(s) || !is_ptr(e) || e <= s) return 1;
    uint64_t n = (e - s) / 8; if (n > 50) n = 50;
    for (uint64_t i = 0; i < n; i++) {
        uint64_t c = r64(s + i * 8);
        if (!is_ptr(c)) continue;
        char nm[64] = {0}; rname(c, nm, sizeof(nm));
        int cnt = 0, nodes = 0;
        count_near(c, me, 300.0f, &cnt, &nodes);
        printf("%s: %d parts <300m (%d nodes)\n", nm, cnt, nodes);
    }
    return 0;
}

int main(int argc, char** argv) {
    if (argc < 3) {
        fprintf(stderr, "uso: mo-rbx.exe <pid> probe | radar [ms] | walkspeed <f> | jump <f> | cdump <vahex>\n");
        return 2;
    }
    setvbuf(stdout, NULL, _IONBF, 0);
    g_pid = (uint32_t)strtoul(argv[1], NULL, 10);
    if (!g_pid) {
        HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        PROCESSENTRY32 pe; pe.dwSize = sizeof(pe);
        if (Process32First(snap, &pe)) do {
            if (!_stricmp(pe.szExeFile, "RobloxPlayerBeta.exe")) { g_pid = pe.th32ProcessID; break; }
        } while (Process32Next(snap, &pe));
        CloseHandle(snap);
        if (!g_pid) { fprintf(stderr, "RobloxPlayerBeta.exe nao achado\n"); return 1; }
        fprintf(stderr, "auto pid=%u\n", g_pid);
    }
    if (!mo_open()) { fprintf(stderr, "canal Null falhou\n"); return 1; }
    if (!mo_attach()) { fprintf(stderr, "attach falhou\n"); return 1; }
    if (!strcmp(argv[2], "probe")) return probe();
    if (!strcmp(argv[2], "cdump") && argc > 3) return cdump(argv[3]);
    if (!strcmp(argv[2], "scripts")) return scripts(argc > 3 ? argv[3] : NULL, argc > 4 ? atoi(argv[4]) : 8);
    if (!strcmp(argv[2], "gbscan")) return gbscan();
    if (!strcmp(argv[2], "fishdump")) return fishdump();
    if (!strcmp(argv[2], "fishwatch")) return fishwatch(argc > 3 ? atoi(argv[3]) : 30);
    if (!strcmp(argv[2], "castwatch")) return castwatch(argc > 3 ? atoi(argv[3]) : 20);
    if (!strcmp(argv[2], "qtewatch")) return qtewatch(argc > 3 ? atoi(argv[3]) : 30);
    if (!strcmp(argv[2], "chargui")) return chargui(argc > 3 ? atoi(argv[3]) : 20);
    if (!strcmp(argv[2], "fishlock")) return fishlock(argc > 3 ? atoi(argv[3]) : 30, argc > 4 ? atoi(argv[4]) : 1);
    if (!strcmp(argv[2], "fishauto")) return fishauto(argc > 3 ? atoi(argv[3]) : 30);
    if (!strcmp(argv[2], "fishloop")) return fishloop(argc > 3 ? atoi(argv[3]) : 3600);
    if (!strcmp(argv[2], "pmclick") && argc > 4) return pmclick(atoi(argv[3]), atoi(argv[4]), argc > 5 ? atoi(argv[5]) : 30);
    if (!strcmp(argv[2], "progscan")) return progscan(argc > 3 ? atoi(argv[3]) : 0);
    if (!strcmp(argv[2], "dumpbc") && argc > 3) return dumpbc(argv[3]);
    if (!strcmp(argv[2], "castfind")) return castfind(argc > 3 ? atoi(argv[3]) : 10);
    if (!strcmp(argv[2], "oscillfind")) return oscillfind(argc > 3 ? atoi(argv[3]) : 8);
    if (!strcmp(argv[2], "wsfind")) return wsfind();
    if (!strcmp(argv[2], "caminfo")) return caminfo();
    if (!strcmp(argv[2], "vetest")) return vetest();
    if (!strcmp(argv[2], "wstop")) return wstop();
    if (!strcmp(argv[2], "oredump") && argc > 3) return oredump(argv[3]);
    if (!strcmp(argv[2], "farmdbg")) return farmdbg();
    if (!strcmp(argv[2], "orescan")) return orescan();
    if (!strcmp(argv[2], "around")) return around(argc > 3 ? atoi(argv[3]) : 300);
    if (!strcmp(argv[2], "islands")) return islands();
    if (!strcmp(argv[2], "pgdiff")) return pgdiff(argc > 3 ? atoi(argv[3]) : 5);
    if (!strcmp(argv[2], "pgdump") && argc > 3) {
        uint64_t dm = datamodel(); if (!is_ptr(dm)) return 1;
        uint64_t players = find_child(dm, "Players");
        uint64_t lp = is_ptr(players) ? r64(players + OFF_PLAYERS_LOCAL) : 0;
        uint64_t pg = is_ptr(lp) ? find_child(lp, "PlayerGui") : 0;
        if (!is_ptr(pg)) { printf("PlayerGui?\n"); return 1; }
        uint64_t g = find_child(pg, argv[3]);
        if (!is_ptr(g)) { printf("gui %s nao achada\n", argv[3]); return 1; }
        char nm[64] = {0}, cls[48] = {0};
        rname(g, nm, sizeof(nm)); classname2(g, cls, sizeof(cls));
        printf("=== %s [%s] ===\n", nm, cls);
        list_children(g, 0, argc > 4 ? atoi(argv[4]) : 3);
        return 0;
    }
    if (!strcmp(argv[2], "radar")) return radar(argc > 3 ? atoi(argv[3]) : 500);
    if (!strcmp(argv[2], "walkspeed") && argc > 3) {
        uint64_t dm = datamodel(); if (!is_ptr(dm)) return 1;
        uint64_t players = find_child(dm, "Players");
        uint64_t lp = is_ptr(players) ? r64(players + OFF_PLAYERS_LOCAL) : 0;
        uint64_t chr = is_ptr(lp) ? r64(lp + OFF_PLAYER_CHAR) : 0;
        uint64_t hum = is_ptr(chr) ? find_child(chr, "Humanoid") : 0;
        if (!is_ptr(hum)) { printf("humanoid?\n"); return 1; }
        float v = (float)atof(argv[3]);
        float old = rf(hum + OFF_HUM_WALKSPEED);
        int ok = mo_write(hum + OFF_HUM_WALKSPEED, &v, 4);
        printf("walkspeed %.2f -> %.2f write=%d readback=%.2f\n", old, v, ok, rf(hum + OFF_HUM_WALKSPEED));
        return ok ? 0 : 1;
    }
    if (!strcmp(argv[2], "jump") && argc > 3) {
        uint64_t dm = datamodel(); if (!is_ptr(dm)) return 1;
        uint64_t players = find_child(dm, "Players");
        uint64_t lp = is_ptr(players) ? r64(players + OFF_PLAYERS_LOCAL) : 0;
        uint64_t chr = is_ptr(lp) ? r64(lp + OFF_PLAYER_CHAR) : 0;
        uint64_t hum = is_ptr(chr) ? find_child(chr, "Humanoid") : 0;
        if (!is_ptr(hum)) { printf("humanoid?\n"); return 1; }
        float v = (float)atof(argv[3]);
        float old = rf(hum + OFF_HUM_JUMPPOWER);
        int ok = mo_write(hum + OFF_HUM_JUMPPOWER, &v, 4);
        printf("jumppower %.2f -> %.2f write=%d readback=%.2f\n", old, v, ok, rf(hum + OFF_HUM_JUMPPOWER));
        return ok ? 0 : 1;
    }
    if (!strcmp(argv[2], "ws2") && argc > 3) {
        uint64_t dm = datamodel(); if (!is_ptr(dm)) return 1;
        uint64_t players = find_child(dm, "Players");
        uint64_t lp = is_ptr(players) ? r64(players + OFF_PLAYERS_LOCAL) : 0;
        uint64_t chr = is_ptr(lp) ? r64(lp + OFF_PLAYER_CHAR) : 0;
        uint64_t hum = is_ptr(chr) ? find_child(chr, "Humanoid") : 0;
        if (!is_ptr(hum)) { printf("humanoid?\n"); return 1; }
        float v = (float)atof(argv[3]);
        float old = rf(hum + OFF_HUM_WALKSPEED), oldc = rf(hum + OFF_HUM_WSCHECK);
        int ok1 = mo_write(hum + OFF_HUM_WALKSPEED, &v, 4);
        int ok2 = mo_write(hum + OFF_HUM_WSCHECK, &v, 4);
        printf("ws %.2f->%.2f (ok=%d rb=%.2f) | check %.2f->%.2f (ok=%d rb=%.2f)\n",
               old, v, ok1, rf(hum + OFF_HUM_WALKSPEED), oldc, v, ok2, rf(hum + OFF_HUM_WSCHECK));
        return (ok1 && ok2) ? 0 : 1;
    }

    if (!strcmp(argv[2], "wslock") && argc > 3) {
        float v = (float)atof(argv[3]);
        int ms = argc > 4 ? atoi(argv[4]) : 200;
        printf("wslock %.2f a cada %dms (Ctrl+C sai)\n", v, ms);
        for (;;) {
            uint64_t dm = datamodel();
            uint64_t players = is_ptr(dm) ? find_child(dm, "Players") : 0;
            uint64_t lp = is_ptr(players) ? r64(players + OFF_PLAYERS_LOCAL) : 0;
            uint64_t chr = is_ptr(lp) ? r64(lp + OFF_PLAYER_CHAR) : 0;
            uint64_t hum = is_ptr(chr) ? find_child(chr, "Humanoid") : 0;
            if (is_ptr(hum)) {
                float cur = rf(hum + OFF_HUM_WALKSPEED);
                if (cur != v) {
                    mo_write(hum + OFF_HUM_WALKSPEED, &v, 4);
                    mo_write(hum + OFF_HUM_WSCHECK, &v, 4);
                }
            }
            Sleep((DWORD)ms);
        }
    }
    fprintf(stderr, "modo?\n");
    return 2;
}
