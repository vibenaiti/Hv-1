// hv2ctl.cpp — controlador unico do HV-2. Todas as operacoes de jogo passam por aqui;
// o MCP e o agente chamam este binario. Saida sempre JSON (uma linha por invocacao).
//
// Uso:
//   hv2ctl status
//   hv2ctl probe [--pid N]
//   hv2ctl read  <va-hex> <n> [--text]
//   hv2ctl write <va-hex> <hexbytes>
//   hv2ctl ws <valor> | jp <valor>
//   hv2ctl players
//   hv2ctl radar [--ticks N] [--interval ms]
//   hv2ctl scripts [--root <va>] [--depth N]
//   hv2ctl child <va> <nome> | class <va> | tree <va> [--depth N]
//   hv2ctl ui <arquivo.json>        (encaminha comando para o pipe da UI)
//   hv2ctl raw <arquivo.json>       (mesmo que ui, mas imprime o retorno cru)
#include "rbx_core.h"
#include "rbx_offsets.h"

#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <stdint.h>
#include <stdarg.h>
#include <math.h>
#include <tlhelp32.h>

static char  g_out[1 << 20];
static size_t g_outlen = 0;

static void out(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int n = _vsnprintf_s(g_out + g_outlen, sizeof(g_out) - g_outlen, _TRUNCATE, fmt, ap);
    va_end(ap);
    if (n > 0) g_outlen += (size_t)n;
}
#define SAY(...) out(__VA_ARGS__)

// v1.68 (#0.2): token de VA nao-hex nao pode virar 0xD silencioso (medido: 'dm' -> 0xD ->
// ERROR_READ_FISICA). Falha fechada e nomeada: VA_INVALIDO com o token e o motivo, sem tocar o alvo.
static int va_token_ok(const char* s) {
    if (!s || !*s) return 0;
    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) s += 2;
    if (!*s) return 0;
    size_t n = 0;
    for (const char* p = s; *p; p++, n++) {
        char c = *p;
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))) return 0;
    }
    return n >= 1 && n <= 16;
}
static int say_va_invalido(const char* tok) {
    SAY("{\"ok\":false,\"exit\":5,\"verdict\":\"instrumento_invalido\",\"error\":\"VA_INVALIDO\",\"va_token\":\"%s\",\"motivo\":\"token nao-hex (esperado [0x]hex de 1..16 digitos); nenhum byte foi lido/escrito\",\"target_touched\":false}\n", tok ? tok : "");
    return 5;
}

static const char* hexstr(const unsigned char* b, int n, char* dst, int dstsz) {
    int o = 0;
    for (int i = 0; i < n && o + 3 < dstsz; i++) o += _snprintf_s(dst + o, dstsz - o, _TRUNCATE, "%02X", b[i]);
    dst[o] = 0;
    return dst;
}

static uint32_t find_pid() {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return 0;
    PROCESSENTRY32 pe; pe.dwSize = sizeof(pe);
    uint32_t pid = 0;
    if (Process32First(snap, &pe)) do {
        if (!_stricmp(pe.szExeFile, "RobloxPlayerBeta.exe")) { pid = pe.th32ProcessID; break; }
    } while (Process32Next(snap, &pe));
    CloseHandle(snap);
    return pid;
}

// ---------- leitura de estruturas ----------
static uint64_t players_service() {
    uint64_t dm = rbx::datamodel();
    if (!rbx::is_ptr(dm)) return 0;
    uint64_t arr = rbx::r64(dm + OFF_INST_CHILDREN);
    if (!rbx::is_ptr(arr)) return 0;
    uint64_t s = rbx::r64(arr), e = rbx::r64(arr + OFF_INST_CHILD_END);
    if (!rbx::is_ptr(s) || !rbx::is_ptr(e) || e <= s) return 0;
    uint64_t n = (e - s) / 8; if (n > 4000) n = 4000;
    for (uint64_t i = 0; i < n; i++) {
        uint64_t c = rbx::r64(s + i * 8);
        if (!rbx::is_ptr(c)) continue;
        char nm[64] = {0};
        if (rbx::read_str(rbx::r64(c + OFF_INST_NAME), nm, sizeof(nm)) || rbx::read_str(c + OFF_INST_NAME, nm, sizeof(nm))) {
            if (!strcmp(nm, "Players")) return c;
        }
    }
    return 0;
}

static uint64_t child_by_name(uint64_t parent, const char* name) {
    uint64_t arr = rbx::r64(parent + OFF_INST_CHILDREN);
    if (!rbx::is_ptr(arr)) return 0;
    uint64_t s = rbx::r64(arr), e = rbx::r64(arr + OFF_INST_CHILD_END);
    if (!rbx::is_ptr(s) || !rbx::is_ptr(e) || e <= s) return 0;
    uint64_t n = (e - s) / 8; if (n > 4000) return 0;
    for (uint64_t i = 0; i < n; i++) {
        uint64_t c = rbx::r64(s + i * 8);
        if (!rbx::is_ptr(c)) continue;
        char nm[64] = {0};
        if (rbx::read_str(rbx::r64(c + OFF_INST_NAME), nm, sizeof(nm)) || rbx::read_str(c + OFF_INST_NAME, nm, sizeof(nm))) {
            if (!_stricmp(nm, name)) return c;
        }
    }
    return 0;
}

static bool inst_name(uint64_t inst, char* nm, int n) {
    return rbx::read_str(rbx::r64(inst + OFF_INST_NAME), nm, n) || rbx::read_str(inst + OFF_INST_NAME, nm, n);
}

static uint64_t local_player() {
    uint64_t pl = players_service();
    return rbx::is_ptr(pl) ? rbx::r64(pl + OFF_PLAYERS_LOCAL) : 0;
}

static uint64_t humanoid_of(uint64_t chr) { return child_by_name(chr, "Humanoid"); }
static uint64_t hrp_of(uint64_t chr) { return child_by_name(chr, "HumanoidRootPart"); }

static bool vec3_at(uint64_t base, uint64_t off, float* v) { return rbx::mem_read(base + off, v, 12); }

// ---------- comandos ----------
static int cmd_status() {
    SAY("{\"ok\":true,\"attached\":%s,\"pid\":%u,\"base\":\"0x%llX\",\"version\":\"" RBX_VERSION "\"",
        rbx::attached() ? "true" : "false", rbx::pid(), (unsigned long long)rbx::base());
    uint32_t live = find_pid();
    SAY(",\"roblox_pid\":%u", live);
    if (!rbx::attached() && live) SAY(",\"error\":\"%s\"", rbx::last_error());
    SAY("}\n");
    return 0;
}

static int cmd_probe() {
    uint64_t dm = rbx::datamodel();
    if (!rbx::is_ptr(dm)) { SAY("{\"ok\":false,\"error\":\"datamodel nao resolveu\"}\n"); return 1; }
    SAY("{\"ok\":true,\"datamodel\":\"0x%llX\"", (unsigned long long)dm);
    SAY(",\"place_id\":%llu,\"game_id\":%llu", (unsigned long long)rbx::r64(dm + OFF_DM_PLACEID),
        (unsigned long long)rbx::r64(dm + OFF_DM_GAMEID));
    char job[96] = {0}, ip[64] = {0};
    rbx::read_str(dm + OFF_DM_JOBID, job, sizeof(job));
    rbx::read_str(dm + OFF_DM_SERVERIP, ip, sizeof(ip));
    SAY(",\"job_id\":\"%s\",\"server\":\"%s\"", job, ip);
    uint64_t ws = rbx::r64(dm + OFF_DM_WORKSPACE);
    SAY(",\"workspace\":\"0x%llX\"", (unsigned long long)ws);
    uint64_t lp = local_player();
    if (rbx::is_ptr(lp)) {
        char nm[64] = {0}, disp[64] = {0};
        inst_name(lp, nm, sizeof(nm));
        rbx::read_str(lp + OFF_PLAYER_DISPNAME, disp, sizeof(disp));
        uint64_t chr = rbx::r64(lp + OFF_PLAYER_CHAR);
        SAY(",\"local_player\":{\"name\":\"%s\",\"display\":\"%s\",\"user_id\":%llu,\"character\":\"0x%llX\"}",
            nm, disp, (unsigned long long)rbx::r64(lp + OFF_PLAYER_USERID), (unsigned long long)chr);
        uint64_t hrp = hrp_of(chr), hum = humanoid_of(chr);
        if (rbx::is_ptr(hrp)) {
            uint64_t prim = rbx::r64(hrp + OFF_PART_PRIM);
            float p[3] = {0};
            if (rbx::is_ptr(prim)) vec3_at(prim, OFF_PRIM_POS, p);
            SAY(",\"position\":[%.2f,%.2f,%.2f]", p[0], p[1], p[2]);
        }
        if (rbx::is_ptr(hum)) {
            SAY(",\"humanoid\":{\"health\":%.1f,\"max_health\":%.1f,\"walk_speed\":%.2f,\"jump_power\":%.2f,\"ws_check\":%.2f}",
                rbx::rf(hum + OFF_HUM_HEALTH), rbx::rf(hum + OFF_HUM_MAXHEALTH),
                rbx::rf(hum + OFF_HUM_WALKSPEED), rbx::rf(hum + OFF_HUM_JUMPPOWER),
                rbx::rf(hum + OFF_HUM_WSCHECK));
        }
    }
    uint64_t cam = rbx::is_ptr(ws) ? rbx::r64(ws + OFF_WS_CAMERA) : 0;
    if (rbx::is_ptr(cam)) {
        float vp[2] = {0}, pos[3] = {0}, fov = rbx::rf(cam + OFF_CAM_FOV);
        rbx::mem_read(cam + OFF_CAM_VIEWPORT, vp, 8);
        rbx::mem_read(cam + OFF_CAM_POS, pos, 12);
        if (fov > 0.0f && fov < 3.5f) fov = (float)(fov * 57.2957795);
        SAY(",\"camera\":{\"viewport\":[%.0f,%.0f],\"position\":[%.2f,%.2f,%.2f],\"fov_deg\":%.2f}", vp[0], vp[1], pos[0], pos[1], pos[2], fov);
    }
    SAY("}\n");
    return 0;
}

static int cmd_read(const char* vahex, int n, int as_text, int force_rpm) {
    if (n <= 0 || n > 4096) { SAY("{\"ok\":false,\"error\":\"n fora de 1..4096\"}\n"); return 2; }
    if (!va_token_ok(vahex)) return say_va_invalido(vahex);
    uint64_t va = _strtoui64(vahex, NULL, 16);
    unsigned char* buf = (unsigned char*)malloc((size_t)n + 1);
    if (!buf) { SAY("{\"ok\":false,\"error\":\"sem memoria\"}\n"); return 2; }
    // v1.65 (#3): o caminho fisico (CR3-walk) nao faz page-in. Se ele falhar, tenta ReadProcessMemory
    // (o SO resolve a pagina) e diz QUAL canal respondeu; --rwm forca o canal user-mode para o teste
    // positivo do fallback. A falha dos dois e' nomeada (ERROR_READ_FISICA + fallback_tried).
    const char* method = "cr3_walk";
    bool ok;
    if (force_rpm) { ok = rbx::rpm_read(va, buf, (uint32_t)n); method = "rpm"; }
    else {
        ok = rbx::mem_read(va, buf, (uint32_t)n);
        if (!ok) { ok = rbx::rpm_read(va, buf, (uint32_t)n); method = "rpm_fallback"; }
    }
    bool page_in = !strcmp(method, "rpm") || !strcmp(method, "rpm_fallback");
    if (!ok) { free(buf); SAY("{\"ok\":false,\"error\":\"ERROR_READ_FISICA\",\"method\":\"%s\",\"fallback_tried\":%s,\"va\":\"0x%llX\"}\n",
        method, force_rpm ? "false" : "true", (unsigned long long)va); return 1; }
    if (as_text) {
        char txt[4097]; int i = 0;
        for (int k = 0; k < n; k++) txt[i++] = (buf[k] >= 32 && buf[k] < 127) ? (char)buf[k] : '.';
        txt[i] = 0;
        SAY("{\"ok\":true,\"va\":\"0x%llX\",\"n\":%d,\"method\":\"%s\",\"page_in\":%s,\"text\":\"%s\"}\n", (unsigned long long)va, n, method, page_in ? "true" : "false", txt);
    } else {
        char hx[8300]; hexstr(buf, n, hx, sizeof(hx));
        SAY("{\"ok\":true,\"va\":\"0x%llX\",\"n\":%d,\"method\":\"%s\",\"page_in\":%s,\"hex\":\"%s\"}\n", (unsigned long long)va, n, method, page_in ? "true" : "false", hx);
    }
    free(buf);
    return 0;
}

static int cmd_write(const char* vahex, const char* hex) {
    if (!va_token_ok(vahex)) return say_va_invalido(vahex);
    uint64_t va = _strtoui64(vahex, NULL, 16);
    size_t hl = strlen(hex);
    if (hl % 2 || hl == 0 || hl / 2 > 4096) { SAY("{\"ok\":false,\"error\":\"hex invalido\"}\n"); return 2; }
    unsigned char* buf = (unsigned char*)malloc(hl / 2 + 1);
    for (size_t i = 0; i < hl / 2; i++) {
        char b[3] = { hex[i * 2], hex[i * 2 + 1], 0 };
        buf[i] = (unsigned char)strtoul(b, NULL, 16);
    }
    bool ok = rbx::mem_write(va, buf, (uint32_t)(hl / 2));
    char rb[64]; hexstr(buf, (int)(hl / 2), rb, sizeof(rb));
    unsigned char back[16] = {0};
    bool rok = rbx::mem_read(va, back, (uint32_t)(hl / 2 > 16 ? 16 : hl / 2));
    char backh[64]; hexstr(back, (int)(hl / 2 > 16 ? 16 : hl / 2), backh, sizeof(backh));
    SAY("{\"ok\":%s,\"va\":\"0x%llX\",\"sent\":\"%s\",\"readback\":\"%s\"%s}\n",
        ok ? "true" : "false", (unsigned long long)va, rb, rok ? backh : "?", ok ? "" : ",\"error\":\"write falhou\"");
    free(buf);
    return ok ? 0 : 1;
}

static void write_humanoid_float(const char* which, double val) {
    uint64_t lp = local_player();
    uint64_t chr = rbx::is_ptr(lp) ? rbx::r64(lp + OFF_PLAYER_CHAR) : 0;
    uint64_t hum = humanoid_of(chr);
    if (!rbx::is_ptr(hum)) { SAY("{\"ok\":false,\"error\":\"humanoid nao encontrado\"}\n"); return; }
    float v = (float)val;
    bool a = false, b = true;
    if (!strcmp(which, "ws")) {
        float old = rbx::rf(hum + OFF_HUM_WALKSPEED);
        a = rbx::mem_write(hum + OFF_HUM_WALKSPEED, &v, 4);
        b = rbx::mem_write(hum + OFF_HUM_WSCHECK, &v, 4);
        SAY("{\"ok\":%s,\"field\":\"walkspeed\",\"old\":%.2f,\"new\":%.2f,\"readback\":%.2f,\"ws_check\":%.2f}\n",
            (a && b) ? "true" : "false", old, v, rbx::rf(hum + OFF_HUM_WALKSPEED), rbx::rf(hum + OFF_HUM_WSCHECK));
    } else {
        float old = rbx::rf(hum + OFF_HUM_JUMPPOWER);
        a = rbx::mem_write(hum + OFF_HUM_JUMPPOWER, &v, 4);
        SAY("{\"ok\":%s,\"field\":\"jump_power\",\"old\":%.2f,\"new\":%.2f,\"readback\":%.2f}\n",
            a ? "true" : "false", old, v, rbx::rf(hum + OFF_HUM_JUMPPOWER));
    }
}

static void push_player_json(uint64_t pl, const float* self, int* first) {
    char nm[64] = {0}, disp[64] = {0};
    inst_name(pl, nm, sizeof(nm));
    rbx::read_str(pl + OFF_PLAYER_DISPNAME, disp, sizeof(disp));
    uint64_t chr = rbx::r64(pl + OFF_PLAYER_CHAR);
    if (!rbx::is_ptr(chr)) return;
    uint64_t hrp = hrp_of(chr), hum = humanoid_of(chr);
    if (!rbx::is_ptr(hrp)) return;
    uint64_t prim = rbx::r64(hrp + OFF_PART_PRIM);
    if (!rbx::is_ptr(prim)) return;
    float p[3] = {0};
    if (!vec3_at(prim, OFF_PRIM_POS, p)) return;
    float dx = p[0] - self[0], dy = p[1] - self[1], dz = p[2] - self[2];
    float d = (float)sqrt(dx * dx + dy * dy + dz * dz);
    SAY("%s{\"name\":\"%s\",\"display\":\"%s\",\"user_id\":%llu,\"pos\":[%.1f,%.1f,%.1f],\"dist\":%.1f,\"health\":%.0f,\"char\":\"0x%llX\"}",
        *first ? "" : ",", nm, disp, (unsigned long long)rbx::r64(pl + OFF_PLAYER_USERID),
        p[0], p[1], p[2], d, rbx::is_ptr(hum) ? rbx::rf(hum + OFF_HUM_HEALTH) : -1.0f,
        (unsigned long long)chr);
    *first = 0;
}

static void self_pos(float* self) {
    uint64_t lp = local_player();
    uint64_t chr = rbx::is_ptr(lp) ? rbx::r64(lp + OFF_PLAYER_CHAR) : 0;
    uint64_t hrp = hrp_of(chr);
    uint64_t prim = rbx::is_ptr(hrp) ? rbx::r64(hrp + OFF_PART_PRIM) : 0;
    self[0] = self[1] = self[2] = 0;
    if (rbx::is_ptr(prim)) vec3_at(prim, OFF_PRIM_POS, self);
}

static int cmd_players() {
    uint64_t pl = players_service();
    if (!rbx::is_ptr(pl)) { SAY("{\"ok\":false,\"error\":\"Players service nao encontrado\"}\n"); return 1; }
    float self[3]; self_pos(self);
    uint64_t lp = local_player();
    SAY("{\"ok\":true,\"self\":[%.1f,%.1f,%.1f],\"players\":[", self[0], self[1], self[2]);
    uint64_t arr = rbx::r64(pl + OFF_INST_CHILDREN);
    uint64_t s = rbx::is_ptr(arr) ? rbx::r64(arr) : 0, e = rbx::is_ptr(arr) ? rbx::r64(arr + OFF_INST_CHILD_END) : 0;
    int n = (rbx::is_ptr(s) && rbx::is_ptr(e) && e > s) ? (int)((e - s) / 8) : 0;
    if (n > 800) n = 800;
    int first = 1, count = 0;
    for (int i = 0; i < n; i++) {
        uint64_t p = rbx::r64(s + (uint64_t)i * 8);
        if (!rbx::is_ptr(p) || p == lp) continue;
        size_t before = g_outlen;
        push_player_json(p, self, &first);
        if (g_outlen != before) count++;
    }
    SAY("],\"count\":%d}\n", count);
    return 0;
}

static int cmd_radar(int ticks, int interval) {
    float self[3];
    int t = 0;
    while (ticks <= 0 || t < ticks) {
        self_pos(self);
        SAY("{\"tick\":%d,\"self\":[%.1f,%.1f,%.1f],\"players\":[", t, self[0], self[1], self[2]);
        uint64_t pl = players_service();
        uint64_t lp = local_player();
        uint64_t arr = rbx::is_ptr(pl) ? rbx::r64(pl + OFF_INST_CHILDREN) : 0;
        uint64_t s = rbx::is_ptr(arr) ? rbx::r64(arr) : 0, e = rbx::is_ptr(arr) ? rbx::r64(arr + OFF_INST_CHILD_END) : 0;
        int n = (rbx::is_ptr(s) && rbx::is_ptr(e) && e > s) ? (int)((e - s) / 8) : 0;
        if (n > 800) n = 800;
        int first = 1;
        for (int i = 0; i < n; i++) {
            uint64_t p = rbx::r64(s + (uint64_t)i * 8);
            if (!rbx::is_ptr(p) || p == lp) continue;
            push_player_json(p, self, &first);
        }
        SAY("]}\n");
        t++;
        if (ticks <= 0 || t < ticks) Sleep((DWORD)interval);
    }
    return 0;
}

static int g_script_count = 0;
static void walk_scripts(uint64_t inst, int depth, int maxdepth) {
    if (depth > maxdepth || !rbx::is_ptr(inst) || g_script_count > 5000) return;
    char cls[48] = {0}, nm[64] = {0};
    rbx::read_classname(inst, cls, sizeof(cls));
    if (!strcmp(cls, "LocalScript") || !strcmp(cls, "ModuleScript") || !strcmp(cls, "Script")) {
        inst_name(inst, nm, sizeof(nm));
        uint64_t bcp = rbx::r64(inst + OFF_SCR_BC_PTR);
        uint64_t hash = rbx::r64(inst + OFF_SCR_HASH);
        unsigned char hdr[8] = {0};
        bool hp = rbx::is_ptr(bcp) && rbx::mem_read(bcp, hdr, 8);
        char hh[32]; hexstr(hdr, 8, hh, sizeof(hh));
        SAY("%s{\"class\":\"%s\",\"name\":\"%s\",\"inst\":\"0x%llX\",\"bc\":\"0x%llX\",\"hash\":\"0x%llX\",\"hdr\":\"%s\"}",
            g_script_count ? "," : "", cls, nm, (unsigned long long)inst,
            (unsigned long long)bcp, (unsigned long long)hash, hp ? hh : "?");
        g_script_count++;
    }
    uint64_t arr = rbx::r64(inst + OFF_INST_CHILDREN);
    if (!rbx::is_ptr(arr)) return;
    uint64_t s = rbx::r64(arr), e = rbx::r64(arr + OFF_INST_CHILD_END);
    if (!rbx::is_ptr(s) || !rbx::is_ptr(e) || e <= s) return;
    uint64_t n = (e - s) / 8; if (n > 3000) n = 3000;
    for (uint64_t i = 0; i < n; i++) walk_scripts(rbx::r64(s + i * 8), depth + 1, maxdepth);
}

static int cmd_scripts(const char* roothex, int depth) {
    uint64_t root = 0;
    if (roothex) { if (!va_token_ok(roothex)) return say_va_invalido(roothex); root = _strtoui64(roothex, NULL, 16); }
    else {
        uint64_t lp = local_player();
        root = rbx::is_ptr(lp) ? child_by_name(lp, "PlayerScripts") : 0;
        if (!rbx::is_ptr(root)) { uint64_t dm = rbx::datamodel(); root = rbx::is_ptr(dm) ? rbx::r64(dm + OFF_DM_WORKSPACE) : 0; }
    }
    if (!rbx::is_ptr(root)) { SAY("{\"ok\":false,\"error\":\"raiz de scripts nao encontrada\"}\n"); return 1; }
    SAY("{\"ok\":true,\"root\":\"0x%llX\",\"max_depth\":%d,\"scripts\":[", (unsigned long long)root, depth);
    walk_scripts(root, 0, depth);
    SAY("],\"count\":%d}\n", g_script_count);
    return 0;
}

static int cmd_child(const char* vahex, const char* name) {
    if (!va_token_ok(vahex)) return say_va_invalido(vahex);
    uint64_t va = _strtoui64(vahex, NULL, 16);
    uint64_t c = child_by_name(va, name);
    SAY("{\"ok\":%s,\"parent\":\"0x%llX\",\"name\":\"%s\",\"va\":\"0x%llX\"}\n",
        rbx::is_ptr(c) ? "true" : "false", (unsigned long long)va, name, (unsigned long long)c);
    return rbx::is_ptr(c) ? 0 : 1;
}

static int cmd_class(const char* vahex) {
    if (!va_token_ok(vahex)) return say_va_invalido(vahex);
    uint64_t va = _strtoui64(vahex, NULL, 16);
    char cls[64] = {0}, nm[64] = {0};
    rbx::read_classname(va, cls, sizeof(cls));
    inst_name(va, nm, sizeof(nm));
    SAY("{\"ok\":true,\"va\":\"0x%llX\",\"class\":\"%s\",\"name\":\"%s\",\"parent\":\"0x%llX\"}\n",
        (unsigned long long)va, cls, nm, (unsigned long long)rbx::r64(va + OFF_INST_PARENT));
    return 0;
}

static void tree_walk(uint64_t inst, int depth, int maxdepth, int* first) {
    if (depth > maxdepth || !rbx::is_ptr(inst) || *first < 0) return;
    char cls[48] = {0}, nm[64] = {0};
    rbx::read_classname(inst, cls, sizeof(cls));
    inst_name(inst, nm, sizeof(nm));
    SAY("%s{\"class\":\"%s\",\"name\":\"%s\",\"inst\":\"0x%llX\"}", *first ? "" : ",", cls, nm, (unsigned long long)inst);
    *first = 0;
    uint64_t arr = rbx::r64(inst + OFF_INST_CHILDREN);
    if (!rbx::is_ptr(arr)) return;
    uint64_t s = rbx::r64(arr), e = rbx::r64(arr + OFF_INST_CHILD_END);
    if (!rbx::is_ptr(s) || !rbx::is_ptr(e) || e <= s) return;
    uint64_t n = (e - s) / 8; if (n > 500) n = 500;
    for (uint64_t i = 0; i < n; i++) tree_walk(rbx::r64(s + i * 8), depth + 1, maxdepth, first);
}

static int cmd_tree(const char* vahex, int depth) {
    if (!va_token_ok(vahex)) return say_va_invalido(vahex);
    uint64_t va = _strtoui64(vahex, NULL, 16);
    int first = 1;
    SAY("{\"ok\":true,\"root\":\"0x%llX\",\"nodes\":[", (unsigned long long)va);
    tree_walk(va, 0, depth, &first);
    SAY("]}\n");
    return 0;
}

// ---------- pipe da UI ----------
static int pipe_call(const char* request, int raw) {
    HANDLE h = CreateFileA("\\\\.\\pipe\\hv2-ctl", GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        SAY("{\"ok\":false,\"error\":\"pipe hv2-ctl indisponivel (executor nao esta rodando)\"}\n");
        return 1;
    }
    DWORD wr = 0;
    WriteFile(h, request, (DWORD)strlen(request), &wr, NULL);
    WriteFile(h, "\n", 1, &wr, NULL);
    char buf[1 << 18];
    DWORD rd = 0;
    if (!ReadFile(h, buf, sizeof(buf) - 1, &rd, NULL)) { CloseHandle(h); SAY("{\"ok\":false,\"error\":\"sem resposta do pipe\"}\n"); return 1; }
    buf[rd] = 0;
    CloseHandle(h);
    if (raw) fputs(buf, stdout);
    else     SAY("%s", buf);
    return 0;
}

int main(int argc, char** argv) {
    setvbuf(stdout, NULL, _IONBF, 0);
    if (argc < 2) {
        printf("{\"ok\":false,\"error\":\"uso: hv2ctl <status|probe|read|write|ws|jp|players|radar|scripts|child|class|tree|ui|smap|protmap|needle|chain|valid|offsets|threads|tick|snap|diff|restore|ts|dm> ...\"}\n");
        return 2;
    }
    const char* cmd = argv[1];
    uint32_t pid = 0;
    for (int i = 2; i < argc; i++) if (!strcmp(argv[i], "--pid") && i + 1 < argc) pid = (uint32_t)strtoul(argv[i + 1], NULL, 10);

    if (!strcmp(cmd, "caps")) {         // manifesto de capacidades em JSON (via pipe)
        int rc = pipe_call("{\"cmd\":\"modules\"}", 0);
        if (g_outlen) fputs(g_out, stdout);
        return rc;
    }
    if (!strcmp(cmd, "uis")) {          // JSON direto na linha de comando (uso do MCP)
        if (argc < 3) { printf("{\"ok\":false,\"error\":\"uso: hv2ctl uis <json>\"}\n"); return 2; }
        int rc = pipe_call(argv[2], 0);
        if (g_outlen) fputs(g_out, stdout);
        return rc;
    }
    if (!strcmp(cmd, "raws")) {
        if (argc < 3) { printf("{\"ok\":false,\"error\":\"uso: hv2ctl raws <json>\"}\n"); return 2; }
        return pipe_call(argv[2], 1);
    }
    if (!strcmp(cmd, "ui") || !strcmp(cmd, "raw")) {
        if (argc < 3) { printf("{\"ok\":false,\"error\":\"uso: hv2ctl ui <arquivo.json>\"}\n"); return 2; }
        FILE* f = fopen(argv[2], "rb");
        if (!f) { printf("{\"ok\":false,\"error\":\"arquivo nao lido: %s\"}\n", argv[2]); return 2; }
        static char req[1 << 16];
        size_t n = fread(req, 1, sizeof(req) - 1, f);
        fclose(f);
        req[n] = 0;
        int rc = pipe_call(req, !strcmp(cmd, "raw"));
        if (g_outlen) fputs(g_out, stdout);      // o buffer SAY so' e' impresso aqui
        return rc;
    }

    if (!rbx::attached()) {
        uint32_t target = pid ? pid : find_pid();
        if (!target) { printf("{\"ok\":false,\"error\":\"RobloxPlayerBeta.exe nao encontrado\"}\n"); return 1; }
        // Canal: primeiro user-mode (OpenProcess + ReadProcessMemory). A arquitetura abandonou o
                // driver em 2026-11; CHAN_HV fica apenas como tentativa secundaria. Sem esta ordem,
                // probe/players/class/child/tree morriam com "attach falhou (status=0, err=1)" em host
                // sem driver carregado (medido 2026-11-14: painel e cliente vivos, IOCTL err=1).
                char umerr[256]; umerr[0] = 0;
                if (!rbx::chan_open(rbx::CHAN_UM, target)) {
                    const char* e = rbx::last_error();
                    size_t k = 0; while (e && e[k] && k < sizeof(umerr) - 1) { umerr[k] = e[k]; k++; }
                    umerr[k] = 0;
                    if (!rbx::chan_open(rbx::CHAN_HV, target)) {
                        printf("{\"ok\":false,\"error\":\"um: %s | driver: %s\"}\n", umerr, rbx::last_error());
                        return 1;
                    }
                }
    }

    // v1.46: primitivas forenses (needle/chain/valid/offsets/threads/protmap/tick/diff/snap/restore/smap/dm)
    {
        extern int hvops_dispatch(const char* cmd, int argc, char** argv);
        int ops_rc = hvops_dispatch(cmd, argc, argv);
        if (ops_rc != -1000000) { rbx::chan_close(); return ops_rc; }
    }

    int rc = 0;
    if      (!strcmp(cmd, "status"))  rc = cmd_status();
    else if (!strcmp(cmd, "probe"))   rc = cmd_probe();
    else if (!strcmp(cmd, "read")) {
        int n = (argc > 3) ? atoi(argv[3]) : 16;
        int text = 0, rwm = 0;
        for (int i = 2; i < argc; i++) {
            if (!strcmp(argv[i], "--text")) text = 1;
            if (!strcmp(argv[i], "--rwm")) rwm = 1;
        }
        rc = cmd_read(argv[2], n, text, rwm);
    }
    else if (!strcmp(cmd, "write"))   rc = cmd_write(argv[2], argv[3]);
    else if (!strcmp(cmd, "ws"))      { write_humanoid_float("ws", atof(argv[2])); rc = 0; }
    else if (!strcmp(cmd, "jp"))      { write_humanoid_float("jp", atof(argv[2])); rc = 0; }
    else if (!strcmp(cmd, "players")) rc = cmd_players();
    else if (!strcmp(cmd, "radar")) {
        int ticks = 1, interval = 500;
        for (int i = 2; i < argc; i++) {
            if (!strcmp(argv[i], "--ticks") && i + 1 < argc) ticks = atoi(argv[i + 1]);
            if (!strcmp(argv[i], "--interval") && i + 1 < argc) interval = atoi(argv[i + 1]);
        }
        rc = cmd_radar(ticks, interval);
    }
    else if (!strcmp(cmd, "scripts")) {
        const char* root = NULL; int depth = 8;
        for (int i = 2; i < argc; i++) {
            if (!strcmp(argv[i], "--root") && i + 1 < argc) root = argv[i + 1];
            if (!strcmp(argv[i], "--depth") && i + 1 < argc) depth = atoi(argv[i + 1]);
        }
        rc = cmd_scripts(root, depth);
    }
    else if (!strcmp(cmd, "child"))   rc = cmd_child(argv[2], argv[3]);
    else if (!strcmp(cmd, "class"))   rc = cmd_class(argv[2]);
    else if (!strcmp(cmd, "tree"))    rc = cmd_tree(argv[2], (argc > 3) ? atoi(argv[3]) : 2);
    else { printf("{\"ok\":false,\"error\":\"comando desconhecido: %s\"}\n", cmd); return 2; }

    if (g_outlen) fputs(g_out, stdout);
    rbx::chan_close();
    return rc;
}