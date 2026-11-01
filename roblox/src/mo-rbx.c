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
