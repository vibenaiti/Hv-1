// rbx_composer.cpp — Wave Composer do hv-1 v1.2 ("No-Code" layer).
//
// Entrada: um arquivo JSON com uma lista de primitivas. Saida: um script Luau AUTOCONTIDO — o Core
// Runtime vai INLINED no arquivo gerado, entao o script roda sem `require` nenhum. Sem dependencia de
// Lua nesta unidade: ela e' linkada no hv_dr (CLI) e no host (VM), e a prova de compilacao sai do
// hv_compile (encoder do cliente) no gate.
//
// Primitivas aceitas (nome desconhecido = erro nomeado, nunca ignorado em silencio):
//   {"kind":"teleport", "target":[x,y,z], "lock":true}
//   {"kind":"afk",      "interval":5, "action":"jump"}      action: jump|move
//   {"kind":"mirror",   "players":true, "hud":true}
//
// Contrato:
//   compose_json() devolve 0 e o fonte; -1 erro de JSON; -2 erro de primitiva (com o nome).
//   O numero de primitivas e o tamanho do blob gerado sao MEDIDOS, nao estimados.
// SEM rbx_core.h de proposito: esta unidade e' linkada no hv_dr, que nao tem os headers do Luau.
#include "rbx_composer.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <vector>

#define COMPOSE_MAX_JSON (256 * 1024)

namespace rbx {

// ============================== JSON minimo ==============================
// Parser recursivo sem dependencia externa. Nao tenta ser JSON completo (sem \uXXXX fora do BMP),
// mas recusa lixo: um arquivo truncado NAO vira "wave vazia".
enum JType { J_NULL, J_BOOL, J_NUM, J_STR, J_ARR, J_OBJ };

struct JVal {
    JType type = J_NULL;
    bool  b = false;
    double num = 0;
    std::string str;
    std::vector<JVal> arr;
    std::vector<std::pair<std::string, JVal>> obj;

    const JVal* get(const char* k) const {
        for (size_t i = 0; i < obj.size(); i++) if (obj[i].first == k) return &obj[i].second;
        return NULL;
    }
};

struct JParser {
    const char* begin;
    const char* p;
    const char* end;
    char* err;
    size_t errcap;
    int depth = 0;

    JParser(const char* s, size_t n, char* e, size_t ec) : begin(s), p(s), end(s + n), err(e), errcap(ec) { if (errcap) err[0] = 0; }

    void fail(const char* m) {
        if (errcap && !err[0]) {
            int off = (int)(p - begin);
            _snprintf_s(err, errcap, _TRUNCATE, "%s (offset %d)", m, off);
        }
    }
    void ws() { while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++; }
    bool lit(const char* s) {
        size_t n = strlen(s);
        if ((size_t)(end - p) < n || strncmp(p, s, n) != 0) return false;
        p += n;
        return true;
    }
    bool str(std::string& out) {
        if (p >= end || *p != '"') { fail("esperava string"); return false; }
        p++;
        while (p < end && *p != '"') {
            if (*p == '\\') {
                p++;
                if (p >= end) { fail("escape truncado"); return false; }
                switch (*p) {
                    case '"': out += '"'; break;
                    case '\\': out += '\\'; break;
                    case '/': out += '/'; break;
                    case 'b': out += '\b'; break;
                    case 'f': out += '\f'; break;
                    case 'n': out += '\n'; break;
                    case 'r': out += '\r'; break;
                    case 't': out += '\t'; break;
                    default: { fail("escape nao suportado"); return false; }
                }
                p++;
            } else {
                out += *p++;
            }
        }
        if (p >= end) { fail("string sem fechamento"); return false; }
        p++;   // '"'
        return true;
    }
    bool num(double& v) {
        const char* s = p;
        bool neg = false;
        if (p < end && (*p == '-' || *p == '+')) { neg = (*p == '-'); p++; }
        bool any = false;
        double ip = 0;
        while (p < end && *p >= '0' && *p <= '9') { ip = ip * 10 + (*p - '0'); p++; any = true; }
        double frac = 0, scale = 1;
        if (p < end && *p == '.') { p++; while (p < end && *p >= '0' && *p <= '9') { frac = frac * 10 + (*p - '0'); scale *= 10; p++; any = true; } }
        if (!any) { p = s; return false; }
        v = ip + frac / scale;
        if (neg) v = -v;
        return true;
    }
    bool val(JVal& v) {
        if (++depth > 32) { fail("JSON profundo demais"); return false; }
        ws();
        if (p >= end) { fail("fim inesperado"); return false; }
        if (*p == '{') {
            p++; v.type = J_OBJ; ws();
            if (p < end && *p == '}') { p++; depth--; return true; }
            for (;;) {
                ws();
                std::string k;
                if (!str(k)) return false;
                ws();
                if (p >= end || *p != ':') { fail("esperava ':'"); return false; }
                p++;
                JVal nv;
                if (!val(nv)) return false;
                v.obj.push_back(std::make_pair(k, nv));
                ws();
                if (p < end && *p == ',') { p++; continue; }
                if (p < end && *p == '}') { p++; break; }
                fail("esperava ',' ou '}'"); return false;
            }
            depth--; return true;
        }
        if (*p == '[') {
            p++; v.type = J_ARR; ws();
            if (p < end && *p == ']') { p++; depth--; return true; }
            for (;;) {
                JVal nv;
                if (!val(nv)) return false;
                v.arr.push_back(nv);
                ws();
                if (p < end && *p == ',') { p++; continue; }
                if (p < end && *p == ']') { p++; break; }
                fail("esperava ',' ou ']'"); return false;
            }
            depth--; return true;
        }
        if (*p == '"') { v.type = J_STR; depth--; return str(v.str); }
        if (lit("true"))  { v.type = J_BOOL; v.b = true;  depth--; return true; }
        if (lit("false")) { v.type = J_BOOL; v.b = false; depth--; return true; }
        if (lit("null"))  { v.type = J_NULL; depth--; return true; }
        double d;
        if (num(d)) { v.type = J_NUM; v.num = d; depth--; return true; }
        fail("token inesperado");
        return false;
    }
};

// ============================== runtime Luau (inlined) ==============================
// E' o "Core Runtime injetado": o script gerado nao faz require de nada.
static const char* kRuntime = R"LUAU(-- Core Runtime hv-1 (inlined pelo Wave Composer v1.2)
local CORE = { primitives = PRIMITIVES, name = WAVE_NAME,
    state = { teleports = 0, afk_ticks = 0, mirror_snapshots = 0, errors = 0 }, conn = nil,
    dbg = (hv1 and hv1.wavedbg) or nil, paused_at = nil }
local function svc(n)
    local ok, v = pcall(function() return game:GetService(n) end)
    if ok then return v end
    return nil
end
-- v1.3: a telemetria conta no PONTO DE EXECUCAO, nao na declaracao do JSON
local function rec(k)
    local h = hv1
    if h and h.telemetry and h.telemetry.record then pcall(h.telemetry.record, k) end
end
local function root_of(p)
    local ch = p and p.Character
    local hrp = ch and ch:FindFirstChild("HumanoidRootPart")
    return hrp
end
local RT = {}
function RT.teleport(p)
    rec("teleport")
    local hrp = root_of(svc("Players") and svc("Players").LocalPlayer)
    if not hrp then return false end
    local t = p.target
    local pos = CFrame.new(t[1], t[2], t[3])
    local ok = pcall(function() hrp.CFrame = pos end)
    if ok then CORE.state.teleports = CORE.state.teleports + 1 end
    return ok
end
function RT.afk(p)
    rec("afk")
    local P = svc("Players")
    local lp = P and P.LocalPlayer
    local ch = lp and lp.Character
    local hum = ch and ch:FindFirstChildOfClass("Humanoid")
    if not hum then return false end
    if p.action == "jump" then
        local ok = pcall(function() hum.Jump = true end)
        if ok then CORE.state.afk_ticks = CORE.state.afk_ticks + 1 end
        return ok
    end
    local hrp = ch:FindFirstChild("HumanoidRootPart")
    if not hrp then return false end
    local ok = pcall(function() hrp.CFrame = hrp.CFrame + Vector3.new(0, 0, 0.1) end)
    if ok then CORE.state.afk_ticks = CORE.state.afk_ticks + 1 end
    return ok
end
function RT.mirror(p)
    rec("mirror")
    local P = svc("Players")
    if not P then return nil end
    local me = P.LocalPlayer
    local out = { players = {}, with_pos = 0 }
    for _, pl in ipairs(P:GetPlayers()) do
        local hrp = root_of(pl)
        local pos = hrp and hrp.Position
        out.players[#out.players + 1] = { name = pl.Name, uid = pl.UserId,
            local_p = (me ~= nil and pl == me) or false,
            pos = pos and { x = pos.X, y = pos.Y, z = pos.Z } or nil }
        if pos then out.with_pos = out.with_pos + 1 end
    end
    out.count = #out.players
    CORE.state.mirror_snapshots = CORE.state.mirror_snapshots + 1
    if p.hud then print(string.format("COMPOSE_MIRROR players=%d with_pos=%d", out.count, out.with_pos)) end
    return out
end
local _wave_registered = false
-- estado do node (os parametros sao as variaveis locais da primitiva) — e' o que o debugger inspeciona
local function state_of(p)
    if p.kind == "teleport" then
        return string.format("{x=%g, y=%g, z=%g, lock=%s}", p.target[1], p.target[2], p.target[3], tostring(p.lock ~= false))
    elseif p.kind == "afk" then
        return string.format("{interval=%g, action=%q}", p.interval or 5, p.action or "jump")
    end
    return string.format("{players=%s, hud=%s}", tostring(p.players ~= false), tostring(p.hud == true))
end

function CORE.tick(dt)
    if not _wave_registered then
        _wave_registered = true
        local h = hv1
        if h and h.telemetry and h.telemetry.wave then pcall(h.telemetry.wave, CORE.name) end
    end
    for i = 1, #CORE.primitives do
        local p = CORE.primitives[i]
        -- v1.6: breakpoint — o debugger para ANTES de executar o node
        if CORE.dbg and CORE.dbg.hit and CORE.dbg.hit(p.kind, state_of(p)) then
            CORE.paused_at = p.kind
            return CORE.state
        end
        local f = RT[p.kind]
        if f then
            local ok, err = pcall(f, p, dt)
            if not ok then CORE.state.errors = CORE.state.errors + 1 end
        end
    end
    return CORE.state
end
function CORE.start()
    local rs = svc("RunService")
    if not rs then return false, "sem RunService" end
    if CORE.conn then return true end
    local ok, c = pcall(function() return rs.Heartbeat:Connect(function(dt) CORE.tick(dt) end) end)
    if not ok or not c then return false, "Heartbeat indisponivel" end
    CORE.conn = c
    return true
end
function CORE.hud()
    local cpu = (hv1 and hv1.profiler and hv1.profiler.hud) and hv1.profiler.hud() or "HV_CPU: n/d"
    local tel = (hv1 and hv1.telemetry and hv1.telemetry.hud) and hv1.telemetry.hud() or "TELEMETRY: n/d"
    return string.format("%s | %s | err=%d", cpu, tel, CORE.state.errors)
end
)LUAU";

// ============================== emissor ==============================
static void json_escape(std::string& o, const std::string& s) {
    o += '"';
    for (size_t i = 0; i < s.size(); i++) {
        char c = s[i];
        if (c == '"' || c == '\\') { o += '\\'; o += c; }
        else if ((unsigned char)c < 0x20) { char b[8]; _snprintf_s(b, sizeof(b), _TRUNCATE, "\\%03d", (int)(unsigned char)c); o += b; }
        else o += c;
    }
    o += '"';
}

static void luau_str(std::string& o, const std::string& s) {
    o += '"';
    for (size_t i = 0; i < s.size(); i++) {
        char c = s[i];
        if (c == '"' || c == '\\') { o += '\\'; o += c; }
        else if (c == '\n') o += "\\n";
        else if (c == '\r') o += "\\r";
        else if ((unsigned char)c < 0x20) o += ' ';
        else o += c;
    }
    o += '"';
}

static bool num_arg(const JVal* v, double* out) {
    if (!v || v->type != J_NUM) return false;
    *out = v->num;
    return true;
}

// kind -> tabela Luau. Erro nomeado se faltar campo obrigatorio.
static bool emit_primitive(std::string& o, const JVal& p, int idx, char* err, size_t errcap) {
    const JVal* k = p.get("kind");
    if (!k || k->type != J_STR || k->str.empty()) {
        _snprintf_s(err, errcap, _TRUNCATE, "primitiva #%d sem 'kind'", idx);
        return false;
    }
    const std::string& kind = k->str;
    o += "  { kind = ";
    luau_str(o, kind);

    if (kind == "teleport") {
        const JVal* t = p.get("target");
        if (!t || t->type != J_ARR || t->arr.size() != 3) {
            _snprintf_s(err, errcap, _TRUNCATE, "primitiva #%d (teleport): 'target' precisa ser [x,y,z]", idx);
            return false;
        }
        double c[3];
        for (int i = 0; i < 3; i++) {
            if (!num_arg(&t->arr[i], &c[i])) {
                _snprintf_s(err, errcap, _TRUNCATE, "primitiva #%d (teleport): target[%d] nao e' numero", idx, i);
                return false;
            }
        }
        char b[160];
        _snprintf_s(b, sizeof(b), _TRUNCATE, ", target = { %.4g, %.4g, %.4g }", c[0], c[1], c[2]);
        o += b;
        const JVal* lk = p.get("lock");
        o += ", lock = ";
        o += (lk && lk->type == J_BOOL && lk->b) ? "true" : "false";
    } else if (kind == "afk") {
        double iv = 5;
        const JVal* i2 = p.get("interval");
        if (i2 && !num_arg(i2, &iv)) {
            _snprintf_s(err, errcap, _TRUNCATE, "primitiva #%d (afk): 'interval' nao e' numero", idx);
            return false;
        }
        if (iv <= 0) iv = 1;
        char b[128];
        _snprintf_s(b, sizeof(b), _TRUNCATE, ", interval = %.4g", iv);
        o += b;
        const JVal* a = p.get("action");
        o += ", action = ";
        luau_str(o, (a && a->type == J_STR && !a->str.empty()) ? a->str : std::string("jump"));
    } else if (kind == "mirror") {
        const JVal* pl = p.get("players");
        const JVal* hd = p.get("hud");
        o += ", players = ";
        o += (pl && pl->type == J_BOOL && pl->b) ? "true" : "false";
        o += ", hud = ";
        o += (hd && hd->type == J_BOOL && hd->b) ? "true" : "false";
    } else {
        _snprintf_s(err, errcap, _TRUNCATE, "primitiva #%d: kind desconhecido '%s'", idx, kind.c_str());
        return false;
    }
    o += " },\n";
    return true;
}

// compose_json: JSON -> fonte Luau autocontido.
//   retorno 0 = ok | -1 = JSON invalido | -2 = primitiva invalida | -3 = sem primitivas
int compose_json(const char* json, size_t len, const char* name,
                 char** out_src, size_t* out_len, int* n_prims, char* err, size_t errcap) {
    if (out_src) *out_src = NULL;
    if (out_len) *out_len = 0;
    if (n_prims) *n_prims = 0;
    if (err && errcap) err[0] = 0;
    if (!json || len == 0) { if (err) _snprintf_s(err, errcap, _TRUNCATE, "JSON vazio"); return -1; }
    if (len > COMPOSE_MAX_JSON) { if (err) _snprintf_s(err, errcap, _TRUNCATE, "JSON grande demais (%zu B)", len); return -1; }

    JVal root;
    JParser jp(json, len, err, errcap);
    if (!jp.val(root)) return -1;
    if (root.type != J_OBJ) { if (err) _snprintf_s(err, errcap, _TRUNCATE, "raiz do JSON precisa ser objeto {\"wave\":...}"); return -1; }

    std::string wname = name ? name : "wave";
    const JVal* nm = root.get("name");
    if (nm && nm->type == J_STR && !nm->str.empty()) wname = nm->str;

    const JVal* prims = root.get("primitives");
    if (!prims) {
        const JVal* alt = root.get("wave");           // forma { "wave": { "primitives": [...] } }
        if (alt && alt->type == J_OBJ) prims = alt->get("primitives");
        if (alt && alt->type == J_ARR) prims = alt;
    }
    if (!prims || prims->type != J_ARR) {
        if (err) _snprintf_s(err, errcap, _TRUNCATE, "campo 'primitives' ausente ou nao e' array");
        return -2;
    }
    if (prims->arr.empty()) { if (err) _snprintf_s(err, errcap, _TRUNCATE, "nenhuma primitiva"); return -3; }

    std::string o;
    o += "-- gerado por hv-1 Wave Composer v1.2 — NAO EDITE A MAO\n-- wave: ";
    luau_str(o, wname);
    o += " | primitivas: ";
    char nb[24];
    _snprintf_s(nb, sizeof(nb), _TRUNCATE, "%d", (int)prims->arr.size());
    o += nb;
    o += "\nlocal WAVE_NAME = ";
    luau_str(o, wname);
    o += "\nlocal PRIMITIVES = {\n";
    for (size_t i = 0; i < prims->arr.size(); i++) {
        if (!emit_primitive(o, prims->arr[i], (int)(i + 1), err, errcap)) return -2;
    }
    o += "}\n";
    o += kRuntime;
    o += "\n-- fim do Core Runtime injetado\n";
    o += "return CORE\n";

    char* buf = (char*)malloc(o.size() ? o.size() : 1);
    if (!buf) { if (err) _snprintf_s(err, errcap, _TRUNCATE, "sem memoria"); return -2; }
    memcpy(buf, o.data(), o.size());
    *out_src = buf;
    *out_len = o.size();
    if (n_prims) *n_prims = (int)prims->arr.size();
    return 0;
}

} // namespace rbx