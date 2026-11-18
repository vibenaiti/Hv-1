// rbx_adapter_lua.cpp — Wave Adapter Universal, arestas 2 e 3 (v1.8): interceptor + modo parcial.
//
// Fluxo de `hv1.run(script, opts)`:
//   1. ADAPTER (aresta 1, rbx_adapter.cpp): AST -> mapeia loadstring/require/GetService por splice.
//   2. INTERCEPTOR (aresta 2): decide quais features do Core Runtime o script PRECISA (por analise do
//      proprio fonte) e injeta o preludio que as ativa. Medido no script: `.CFrame` -> CFrame Lock;
//      `Instance.new`/`ScreenGui` -> Telemetry HUD.
//   3. PARTIAL MODE (aresta 3): `opts = {cframe_lock=false, telemetry=true}` desliga features. O
//      preludio so' contem as ativas e o log diz o que ficou de fora.
//
// O preludio e' Luau gerado aqui (nao um blob pre-compilado) para que o log e as flags andem juntos.
#include "rbx_core.h"
#include "rbx_adapter.h"

#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>

#include "lua.h"
#include "lualib.h"

namespace rbx {

static int g_modules_resolved = 0;
static int g_services_hits = 0;
static int g_services_cached = 0;
static char g_last_features[128] = {0};

// ---------------- feature detection ----------------
struct FeatureSet { int cframe_lock, telemetry, character; };

static FeatureSet features_for(const AdapterReport& rep, int lock_opt, int tel_opt) {
    FeatureSet f;
    // "injeta o que o script precisa": deteccao por conteudo (`.CFrame`, `Instance.new`/`ScreenGui`),
    // e a flag do usuario manda — flag explicita sempre vence a deteccao.
    f.cframe_lock = (lock_opt >= 0) ? lock_opt : rep.uses_cframe;
    f.telemetry   = (tel_opt  >= 0) ? tel_opt  : rep.uses_gui;
    f.character   = rep.uses_character;
    return f;
}

// ---------------- preludio do Core Runtime ----------------
static const char* kPreludeHead =
    "-- ===== hv-1 Wave Adapter: Core Runtime injetado (v1.8) =====\n"
    "if not hv1 then hv1 = {} end\n"
    "hv1.__adapter = { modules = 0, services = 0, hits = 0, cached = {} }\n"
    "function hv1.services_at(name)\n"
    "    local a = hv1.__adapter\n"
    "    a.hits = a.hits + 1\n"
    "    if a.cached[name] then return a.cached[name] end\n"
    "    local ok, svc = pcall(function() return game:GetService(name) end)\n"
    "    if ok and svc then a.cached[name] = svc; a.services = a.services + 1 end\n"
    "    return a.cached[name]\n"
    "end\n"
    "hv1.services = setmetatable({}, { __index = function(_, k) return hv1.services_at(k) end })\n"
    "if not hv1.modules then hv1.modules = {} end\n"
    "function hv1.modules.resolve(path)\n"
    "    local a = hv1.__adapter\n"
    "    a.modules = a.modules + 1\n"
    "    if type(path) ~= \"string\" then return nil, \"MODULE_BAD_PATH\" end\n"
    "    -- 1) modulo ja' resolvido nesta sessao\n"
    "    local m = hv1.__adapter.modcache and hv1.__adapter.modcache[path]\n"
    "    if m ~= nil then return m end\n"
    "    -- 2) caminho de arquivo: sandbox do executor (readfile)\n"
    "    local src = nil\n"
    "    if readfile then\n"
    "        local ok, content = pcall(readfile, path)\n"
    "        if ok and type(content) == \"string\" then src = content end\n"
    "        if not src and not path:find(\"%.luau$\") then\n"
    "            local ok2, c2 = pcall(readfile, path .. \".luau\")\n"
    "            if ok2 and type(c2) == \"string\" then src = c2 end\n"
    "        end\n"
    "    end\n"
    "    -- 3) nome simples: tenta o hub (marketplace)\n"
    "    if not src and type(hv1.marketplace) == \"table\" and not path:find(\"/\") then\n"
    "        local nm = path:gsub(\"%.luau$\", \"\"):gsub(\"^%./\", \"\")\n"
    "        local ok, mod = pcall(require, \"hv1://marketplace/\" .. nm)\n"
    "        if ok and mod ~= nil then\n"
    "            hv1.__adapter.modcache = hv1.__adapter.modcache or {}\n"
    "            hv1.__adapter.modcache[path] = mod\n"
    "            return mod\n"
    "        end\n"
    "    end\n"
    "    if not src then return nil, \"MODULE_NOT_FOUND: \" .. tostring(path) end\n"
    "    local chunk, err = loadstring(src, \"@\" .. path)\n"
    "    if not chunk then return nil, \"MODULE_COMPILE_FAIL: \" .. tostring(err) end\n"
    "    local mod = chunk()\n"
    "    hv1.__adapter.modcache = hv1.__adapter.modcache or {}\n"
    "    hv1.__adapter.modcache[path] = mod\n"
    "    return mod\n"
    "end\n";

// v1.15: POLYFILL syn.* - compatibilidade com scripts do Wave sem modificacao. Lua PURO no preludio
// (decisao do pedido): o usuario pode sobrescrever cada funcao depois. Os defaults delegam para
// primitivas reais da Ponte (protect / protect_index / adopt / on) - nada aqui e' stub.
static const char* kPreludeSyn =
    "do\n"
    "    if type(hv1) ~= \"table\" then hv1 = {} end\n"
    "    if type(syn) ~= \"table\" then syn = {} end\n"
    "    hv1.__syn = hv1.__syn or { protected = 0, addgui = 0, refusals = 0 }\n"
    "    -- hv1.bridge e hv1.__syn sao resolvidos NA CHAMADA: este preludio roda no bootstrap do ambiente,\n"
    "    -- antes de a Ponte registrar suas tabelas (capturar a referencia aqui deixava B = nil).\n"
    "    local function BR() return hv1 and hv1.bridge end\n"
    "    local function SY() return hv1 and hv1.__syn end\n"
    "    local function isinst(v)\n"
    "        if type(v) ~= \"userdata\" then return false end\n"
    "        local ok, t = pcall(function() return typeof(v) end)\n"
    "        return ok and (t == \"Instance\")\n"
    "    end\n"
    "    if not syn.protect_gui then\n"
    "        syn.protect_gui = function(gui)\n"
    "            local B, S = BR(), SY()\n"
    "            if B and isinst(gui) then local ok = B.protect(gui); if ok and S then S.protected = S.protected + 1 end end\n"
    "            return gui\n"
    "        end\n"
    "    end\n"
    "    if not syn.addgui then\n"
    "        syn.addgui = function(gui)\n"
    "            local B, S = BR(), SY()\n"
    "            if B and isinst(gui) then local ok = B.adopt(gui); if ok and S then S.addgui = S.addgui + 1 end end\n"
    "            return gui\n"
    "        end\n"
    "    end\n"
    "    if not syn.protect_index then\n"
    "        syn.protect_index = function(obj, key)\n"
    "            local B = BR()\n"
    "            if B and isinst(obj) and key ~= nil then B.protect_index(obj, tostring(key)) end\n"
    "            return obj\n"
    "        end\n"
    "    end\n"
    "    if not syn.connect then\n"
    "        syn.connect = function(sig, fn)\n"
    "            if type(fn) ~= \"function\" then return { Disconnect = function() end } end\n"
    "            local B = BR()\n"
    "            if type(sig) == \"string\" and B and B.on then\n"
    "                local h = B.on(sig, function(payload)\n"
    "                    if type(payload) == \"table\" then fn(payload.player or payload.value or payload) else fn(payload) end\n"
    "                end)\n"
    "                if type(h) == \"table\" or type(h) == \"userdata\" then return h end\n"
    "                return { Disconnect = function() end }\n"
    "            end\n"
    "            local ok, c = pcall(function() return sig.Connect end)\n"
    "            if ok and c then\n"
    "                local ok2, h = pcall(c, sig, fn)\n"
    "                if ok2 and h then return h end\n"
    "            end\n"
    "            return { Disconnect = function() end }\n"
    "        end\n"
    "    end\n"
    "end\n";

// v1.15: o mesmo preludio e' aplicado por mod_env no bootstrap do ambiente — um script rodado por
// `hv1.run`/--run (que NAO passa pelo adapter) tambem tem syn.*. Fonte unica: nao existe segunda copia.
extern "C" const char* rbx_syn_prelude() { return kPreludeSyn; }

// v1.16: JSON plano + hv1.save_settings/load_settings. FONTE: roblox/tool/prelude/json_settings.luau
// (o build embute o texto; nao existe copia separada para divergir).
static const char* kPreludeJson =
    "-- json_settings.luau — v1.16: JSON plano (encoder/decoder) + hv1.save_settings/load_settings.\n"
    "-- Dono: este arquivo; o build embute o texto como kPreludeJson em rbx_adapter_lua.cpp (mesma fonte, sem\n"
    "-- copia separada). Roda no ambiente (mod_env) e no preludio do adapter.\n"
    "--\n"
    "-- SEGURANCA (pedido): o decoder constroi tabelas PURAS — nunca chama setmetatable, load, loadstring nem\n"
    "-- qualquer funcao. Chaves de objeto so' viram string; valores so' podem ser number/string/boolean/table.\n"
    "-- Qualquer coisa fora disso (funcao, userdata, thread) e' recusada na codificacao E na decodificacao.\n"
    "do\n"
    "    if type(hv1) ~= \"table\" then hv1 = {} end\n"
    "    hv1.json = hv1.json or {}\n"
    "    local J = hv1.json\n"
    "    local BS = string.char(92)\n"
    "    local NL = string.char(10)\n"
    "    local TAB = string.char(9)\n"
    "    local CR = string.char(13)\n"
    "    local QU = string.char(34)\n"
    "    local VALID = { number = true, string = true, boolean = true, table = true }   -- nil nao pode ser chave em Lua\n"
    "\n"
    "    local function esc(s)\n"
    "        s = s:gsub(BS, BS .. BS)\n"
    "        s = s:gsub(QU, BS .. QU)\n"
    "        s = s:gsub(NL, BS .. \"n\"):gsub(CR, BS .. \"r\"):gsub(TAB, BS .. \"t\")\n"
    "        return QU .. s .. QU\n"
    "    end\n"
    "\n"
    "    function J.encode(v)\n"
    "        local function enc(x, d)\n"
    "            local t = type(x)\n"
    "            if t == \"nil\" then return \"null\" end\n"
    "            if not VALID[t] then error(\"json: tipo nao serializavel: \" .. tostring(t), 0) end\n"
    "            if d > 16 then error(\"json: profundidade > 16\", 0) end\n"
    "            if t == \"nil\" then return \"null\" end\n"
    "            if t == \"boolean\" then return x and \"true\" or \"false\" end\n"
    "            if t == \"number\" then\n"
    "                if x ~= x or x == math.huge or x == -math.huge then error(\"json: numero nao finito\", 0) end\n"
    "                if math.floor(x) == x and math.abs(x) < 1e15 then return string.format(\"%d\", x) end\n"
    "                return string.format(\"%.14g\", x)\n"
    "            end\n"
    "            if t == \"string\" then return esc(x) end\n"
    "            if getmetatable(x) ~= nil then error(\"json: tabela com metatable recusada (payload tem de ser plano)\", 0) end\n"
    "            local keys, n = {}, 0\n"
    "            for k in pairs(x) do n = n + 1; keys[n] = k end\n"
    "            if n == 0 then return \"{}\" end\n"
    "            table.sort(keys, function(a, b) return tostring(a) < tostring(b) end)\n"
    "            local isarr = true\n"
    "            for i = 1, n do\n"
    "                if type(keys[i]) ~= \"number\" or keys[i] ~= i then isarr = false; break end\n"
    "            end\n"
    "            local out = {}\n"
    "            if isarr then\n"
    "                for i = 1, n do out[i] = enc(x[i], d + 1) end\n"
    "                return \"[\" .. table.concat(out, \",\") .. \"]\"\n"
    "            end\n"
    "            for i = 1, n do\n"
    "                local k = keys[i]\n"
    "                if type(k) ~= \"string\" and type(k) ~= \"number\" then\n"
    "                    error(\"json: chave invalida: \" .. tostring(type(k)), 0)\n"
    "                end\n"
    "                local val = x[k]\n"
    "                if not VALID[type(val)] then error(\"json: valor nao serializavel em \" .. tostring(k), 0) end\n"
    "                out[#out + 1] = esc(tostring(k)) .. \":\" .. enc(val, d + 1)\n"
    "            end\n"
    "            return \"{\" .. table.concat(out, \",\") .. \"}\"\n"
    "        end\n"
    "        return enc(v, 0)\n"
    "    end\n"
    "\n"
    "    local function skipw(s, i)\n"
    "        while i <= #s do\n"
    "            local c = s:sub(i, i)\n"
    "            if c == \" \" or c == TAB or c == NL or c == CR then i = i + 1 else break end\n"
    "        end\n"
    "        return i\n"
    "    end\n"
    "\n"
    "    local ESCMAP = { [QU] = QU, [BS] = BS, [\"/\"] = \"/\", [\"n\"] = NL, [\"t\"] = TAB, [\"r\"] = CR,\n"
    "                     [\"b\"] = string.char(8), [\"f\"] = string.char(12) }\n"
    "\n"
    "    local function pstring(s, i)\n"
    "        i = i + 1\n"
    "        local out = {}\n"
    "        while i <= #s do\n"
    "            local c = s:sub(i, i)\n"
    "            if c == QU then return table.concat(out), i + 1 end\n"
    "            if c == BS then\n"
    "                local e = s:sub(i + 1, i + 1)\n"
    "                local m = ESCMAP[e]\n"
    "                if m then out[#out + 1] = m; i = i + 2\n"
    "                elseif e == \"u\" then\n"
    "                    local hex = s:sub(i + 2, i + 5)\n"
    "                    local n = tonumber(hex, 16)\n"
    "                    if not n then error(\"json: \\\\u invalido\", 0) end\n"
    "                    out[#out + 1] = utf8 and utf8.char(n) or \"?\"\n"
    "                    i = i + 6\n"
    "                else error(\"json: escape invalido: \" .. tostring(e), 0) end\n"
    "            else\n"
    "                out[#out + 1] = c; i = i + 1\n"
    "            end\n"
    "        end\n"
    "        error(\"json: string sem fechamento\", 0)\n"
    "    end\n"
    "\n"
    "    local function pvalue(s, i, d)\n"
    "        if d > 16 then error(\"json: profundidade > 16\", 0) end\n"
    "        i = skipw(s, i)\n"
    "        local c = s:sub(i, i)\n"
    "        if c == \"\" then error(\"json: fim inesperado\", 0) end\n"
    "        if c == \"{\" then\n"
    "            local t = {}\n"
    "            i = skipw(s, i + 1)\n"
    "            if s:sub(i, i) == \"}\" then return t, i + 1 end\n"
    "            while true do\n"
    "                i = skipw(s, i)\n"
    "                if s:sub(i, i) ~= QU then error(\"json: chave string esperada\", 0) end\n"
    "                local k\n"
    "                k, i = pstring(s, i)\n"
    "                i = skipw(s, i)\n"
    "                if s:sub(i, i) ~= \":\" then error(\"json: ':' esperado\", 0) end\n"
    "                local v\n"
    "                v, i = pvalue(s, i + 1, d + 1)\n"
    "                t[k] = v                      -- tabela PURA: sem metatable, sem execucao\n"
    "                i = skipw(s, i)\n"
    "                local sep = s:sub(i, i)\n"
    "                if sep == \",\" then i = i + 1\n"
    "                elseif sep == \"}\" then return t, i + 1\n"
    "                else error(\"json: ',' ou '}' esperado\", 0) end\n"
    "            end\n"
    "        end\n"
    "        if c == \"[\" then\n"
    "            local t = {}\n"
    "            local n = 0\n"
    "            i = skipw(s, i + 1)\n"
    "            if s:sub(i, i) == \"]\" then return t, i + 1 end\n"
    "            while true do\n"
    "                local v\n"
    "                v, i = pvalue(s, i, d + 1)\n"
    "                n = n + 1\n"
    "                t[n] = v\n"
    "                i = skipw(s, i)\n"
    "                local c2 = s:sub(i, i)\n"
    "                if c2 == \",\" then i = i + 1\n"
    "                elseif c2 == \"]\" then return t, i + 1\n"
    "                else error(\"json: ',' ou ']' esperado\", 0) end\n"
    "            end\n"
    "        end\n"
    "        if c == QU then return pstring(s, i) end\n"
    "        if s:sub(i, i + 3) == \"true\" then return true, i + 4 end\n"
    "        if s:sub(i, i + 4) == \"false\" then return false, i + 5 end\n"
    "        if s:sub(i, i + 3) == \"null\" then return nil, i + 4 end\n"
    "        local num = s:match(\"^-?%d+%.?%d*[eE]?[-+]?%d*\", i)\n"
    "        if not num then error(\"json: valor invalido em \" .. tostring(i), 0) end\n"
    "        local n = tonumber(num)\n"
    "        if not n then error(\"json: numero invalido\", 0) end\n"
    "        return n, i + #num\n"
    "    end\n"
    "\n"
    "    function J.decode(s)\n"
    "        if type(s) ~= \"string\" then error(\"json: decode espera string\", 0) end\n"
    "        local v, i = pvalue(s, 1, 0)\n"
    "        i = skipw(s, i)\n"
    "        if i <= #s then error(\"json: lixo apos o valor (pos \" .. tostring(i) .. \")\", 0) end\n"
    "        return v\n"
    "    end\n"
    "\n"
    "    -- merge raso-profundo: sobrescreve o que veio, preserva o resto (pedido: deep merge)\n"
    "    local function deepmerge(dst, src)\n"
    "        for k, v in pairs(src) do\n"
    "            if type(v) == \"table\" and type(dst[k]) == \"table\" then deepmerge(dst[k], v)\n"
    "            else dst[k] = v end\n"
    "        end\n"
    "        return dst\n"
    "    end\n"
    "\n"
    "    local DEF = \"settings.json\"\n"
    "    function hv1.save_settings(path)\n"
    "        local env = getgenv and getgenv() or _G\n"
    "        local cfg = env.config\n"
    "        if type(cfg) ~= \"table\" then error(\"save_settings: getgenv().config nao e' tabela\", 0) end\n"
    "        local payload = J.encode(cfg)\n"
    "        local f = path or DEF\n"
    "        if type(writefile) ~= \"function\" then error(\"save_settings: writefile indisponivel\", 0) end\n"
    "        -- v1.17: ESCRITA ATOMICA (write-through): grava no .tmp, fecha, e RENOMEIA por cima. Se o processo\n"
    "        -- morrer no meio, o settings.json antigo continua intacto (nunca fica parcial).\n"
    "        local tmp = f .. \".tmp\"\n"
    "        local wrote, werr = pcall(writefile, tmp, payload)\n"
    "        if not wrote then\n"
    "            error(\"FS_LOCKED: file in use (\" .. tostring(werr) .. \")\", 0)\n"
    "        end\n"
    "        local mv = hv1 and hv1.fs_move\n"
    "        if type(mv) == \"function\" then\n"
    "            local ok, err = pcall(mv, tmp, f)\n"
    "            if not ok then\n"
    "                -- sem rename: cai para o caminho direto, mas DECLARA no retorno que nao foi atomico\n"
    "                writefile(f, payload)\n"
    "                if type(delfile) == \"function\" then pcall(delfile, tmp) end\n"
    "                return #payload, f, \"nao-atomico: \" .. tostring(err)\n"
    "            end\n"
    "            return #payload, f, \"atomico\"\n"
    "        end\n"
    "        writefile(f, payload)\n"
    "        if type(delfile) == \"function\" then pcall(delfile, tmp) end\n"
    "        return #payload, f, \"nao-atomico: fs_move ausente\"\n"
    "    end\n"
    "    function hv1.load_settings(path)\n"
    "        local env = getgenv and getgenv() or _G\n"
    "        if type(readfile) ~= \"function\" then error(\"load_settings: readfile indisponivel\", 0) end\n"
    "        local f = path or DEF\n"
    "        local body = readfile(f)\n"
    "        if type(body) ~= \"string\" then error(\"load_settings: arquivo ausente ou ilegivel: \" .. tostring(f), 0) end\n"
    "        local data = J.decode(body)\n"
    "        if type(data) ~= \"table\" then error(\"load_settings: JSON nao e' objeto\", 0) end\n"
    "        if type(env.config) ~= \"table\" then env.config = {} end\n"
    "        deepmerge(env.config, data)\n"
    "        return env.config\n"
    "    end\n"
    "end\n";
extern "C" const char* rbx_json_prelude() { return kPreludeJson; }





// feature: CFrame Lock (so' entra quando ativa)
static const char* kPreludeLock =
    "hv1.__adapter.cframe_lock = { enabled = true, applied = 0, corrections = 0 }\n"
    "_G._hv1_target_pos = _G._hv1_target_pos or Vector3.new(0, 100, 0)\n"
    "do\n"
    "    local rs = hv1.services_at(\"RunService\")\n"
    "    if rs and rs.Heartbeat and hv1.__adapter.lock_conn == nil then\n"
    "        local ok, conn = pcall(function()\n"
    "            return rs.Heartbeat:Connect(function()\n"
    "                local P = hv1.services_at(\"Players\")\n"
    "                local lp = P and P.LocalPlayer\n"
    "                local ch = lp and lp.Character\n"
    "                local hrp = ch and ch:FindFirstChild(\"HumanoidRootPart\")\n"
    "                if not hrp then return end\n"
    "                local alvo = _G._hv1_target_pos\n"
    "                local pos = hrp.CFrame.Position\n"
    "                if (pos - alvo).Magnitude > 0.01 then\n"
    "                    hv1.__adapter.cframe_lock.corrections = hv1.__adapter.cframe_lock.corrections + 1\n"
    "                    hrp.CFrame = CFrame.new(alvo)\n"
    "                end\n"
    "                hv1.__adapter.cframe_lock.applied = hv1.__adapter.cframe_lock.applied + 1\n"
    "            end)\n"
    "        end)\n"
    "        if ok then hv1.__adapter.lock_conn = conn end\n"
    "    end\n"
    "end\n";

// feature: Telemetry HUD (so' entra quando ativa)
static const char* kPreludeHud =
    "hv1.__adapter.hud = { active = true, mode = \"console\", text = \"\" }\n"
    "do\n"
    "    local ok, gui = pcall(function()\n"
    "        local sg = Instance.new(\"ScreenGui\")\n"
    "        sg.Name = \"hv1_telemetry_hud\"\n"
    "        local lb = Instance.new(\"TextLabel\")\n"
    "        lb.Size = UDim2.new(0, 420, 0, 22)\n"
    "        lb.Text = \"hv1 telemetry\"\n"
    "        lb.Parent = sg\n"
    "        local P = hv1.services_at(\"Players\")\n"
    "        sg.Parent = P.LocalPlayer:FindFirstChild(\"PlayerGui\")\n"
    "        return lb\n"
    "    end)\n"
    "    -- a FEATURE esta' ativa nos dois casos; o que muda e' ONDE ela desenha. No menu (sem heap de\n"
    "    -- instancias) o HUD vai para o console e o modo fica declarado — em vez de dizer 'inativo'.\n"
    "    if ok and gui then\n"
    "        hv1.__adapter.hud.mode = \"gui\"\n"
    "        hv1.__adapter.hud.label = gui\n"
    "        if hv1.profiler and hv1.profiler.hud then gui.Text = hv1.profiler.hud() end\n"
    "    else\n"
    "        hv1.__adapter.hud.mode = \"console\"\n"
    "        print(\"[hv1-hud] telemetry HUD ativo em modo console (sem heap de instancias)\")" "\n"
    "    end\n"
    "end\n";

// ---------------- API Luau ----------------
// hv1.run(script [, opts]) — fonte do script externo
static int l_hv1_run(lua_State* L) {
    size_t len = 0;
    const char* src = luaL_checklstring(L, 1, &len);
    int lock_opt = -1, tel_opt = -1;
    if (lua_istable(L, 2)) {
        lua_getfield(L, 2, "cframe_lock"); if (!lua_isnil(L, -1)) lock_opt = lua_toboolean(L, -1) ? 1 : 0; lua_pop(L, 1);
        lua_getfield(L, 2, "telemetry");   if (!lua_isnil(L, -1)) tel_opt  = lua_toboolean(L, -1) ? 1 : 0; lua_pop(L, 1);
    }

    AdapterReport rep;
    char err[256] = {0};
    char* mapped = NULL;
    size_t mlen = 0;
    if (adapter_transform(src, len, &rep, &mapped, &mlen, err, sizeof(err)) != 0) {
        return RBX_ERR(L, "%s", err[0] ? err : "ADAPTER_FAIL");
    }

    FeatureSet f = features_for(rep, lock_opt, tel_opt);

    std::string code;
    code.reserve(mlen + 4096);
    code += kPreludeHead;
    code += kPreludeSyn;
    if (f.cframe_lock) code += kPreludeLock;
    if (f.telemetry)   code += kPreludeHud;
    code += "-- ===== script externo (adaptado) =====\n";
    code.append(mapped, mlen);
    free(mapped);

    // INTERCEPTOR: o que foi injetado, dito em voz alta
    char feats[128] = {0};
    if (f.cframe_lock) strncat_s(feats, sizeof(feats), "CFrame Lock", _TRUNCATE);
    if (f.telemetry)   strncat_s(feats, sizeof(feats), feats[0] ? ", Telemetry HUD" : "Telemetry HUD", _TRUNCATE);
    log("INTERCEPTOR: %s injected, %s", f.cframe_lock ? "CFrame Lock" : "(cframe lock off)",
        f.telemetry ? "Telemetry HUD active" : "(telemetry off)");
    if (!f.cframe_lock)
        log("PARTIAL_MODE: CFrame Lock disabled, Telemetry %s", f.telemetry ? "active" : "disabled");
    strncpy_s(g_last_features, sizeof(g_last_features), feats, _TRUNCATE);

    g_modules_resolved = 0;
    g_services_hits = 0;
    int base = lua_gettop(L);
    int rc = exec_source(L, code.c_str(), code.size(), "=adapted");
    // o contador de modulos resolvidos vive no proprio script (hv1.__adapter); le de volta
    int mods = 0, hits = 0, cached = 0;
    lua_getglobal(L, "hv1");
    if (lua_istable(L, -1)) {
        lua_getfield(L, -1, "__adapter");
        if (lua_istable(L, -1)) {
            lua_getfield(L, -1, "modules");  mods = (int)lua_tointeger(L, -1); lua_pop(L, 1);
            lua_getfield(L, -1, "hits");     hits = (int)lua_tointeger(L, -1); lua_pop(L, 1);
            lua_getfield(L, -1, "services"); cached = (int)lua_tointeger(L, -1); lua_pop(L, 1);
        }
        lua_pop(L, 1);
    }
    lua_pop(L, 1);
    g_modules_resolved = mods;
    g_services_hits = hits;
    g_services_cached = cached;

    if (rc == 0) log("ADAPTER_OK: %d APIs mapped, %d module resolved", rep.apis_mapped, mods);
    else         log("ADAPTER_RUN_ERROR: %d APIs mapped, %d module resolved", rep.apis_mapped, mods);

    lua_settop(L, base);
    lua_newtable(L);
    lua_pushstring(L, "apis_mapped");     lua_pushinteger(L, rep.apis_mapped);     lua_settable(L, -3);
    lua_pushstring(L, "mapped_loadstring"); lua_pushinteger(L, rep.loadstring_calls); lua_settable(L, -3);
    lua_pushstring(L, "mapped_require");  lua_pushinteger(L, rep.require_calls);   lua_settable(L, -3);
    lua_pushstring(L, "mapped_getservice"); lua_pushinteger(L, rep.getservice_calls); lua_settable(L, -3);
    lua_pushstring(L, "modules_resolved"); lua_pushinteger(L, mods);               lua_settable(L, -3);
    lua_pushstring(L, "services_hits");   lua_pushinteger(L, hits);                lua_settable(L, -3);
    lua_pushstring(L, "services_cached"); lua_pushinteger(L, cached);              lua_settable(L, -3);
    lua_pushstring(L, "cframe_lock");     lua_pushboolean(L, f.cframe_lock);       lua_settable(L, -3);
    lua_pushstring(L, "telemetry");       lua_pushboolean(L, f.telemetry);         lua_settable(L, -3);
    lua_pushstring(L, "decided_by");      lua_pushstring(L, (lock_opt >= 0 || tel_opt >= 0) ? "flags" : "analysis"); lua_settable(L, -3);
    lua_pushstring(L, "run_ok");          lua_pushboolean(L, rc == 0);             lua_settable(L, -3);
    return 1;
}

// hv1.load(codigo [,nome]) -> CHUNK (funcao). E' o alvo do mapeamento de loadstring: preserva a
// semantica (quem chama faz `loadstring(x)()`), o que `hv1.run` NAO faria — ele devolve o relatorio.
static int l_hv1_load(lua_State* L) {
    size_t len = 0;
    const char* src = luaL_checklstring(L, 1, &len);
    const char* nm = luaL_optstring(L, 2, "=externo");
    char* blob = NULL;
    size_t blen = 0;
    if (compile_source_level(src, len, 1, &blob, &blen) != 0 || !blob) {
        lua_pushnil(L);
        lua_pushstring(L, "LOAD_COMPILE_FAIL");
        return 2;
    }
    debugger_register_chunk(nm, src, len);
    int st = lua_gettop(L);
    int lr = luau_load(L, nm, blob, blen, 0);
    free(blob);
    if (lr != 0) {
        const char* e = lua_tostring(L, -1);
        lua_settop(L, st);
        lua_pushnil(L);
        lua_pushstring(L, e ? e : "LOAD_FAIL");
        return 2;
    }
    lua_remove(L, st);      // remove os argumentos: devolve so' a funcao
    return 1;
}

// hv1.adapter.analyze(src) — so' o laudo estatico (sem executar)
static int l_hv1_analyze(lua_State* L) {
    size_t len = 0;
    const char* src = luaL_checklstring(L, 1, &len);
    AdapterReport rep;
    char err[256] = {0};
    if (adapter_analyze(src, len, &rep, err, sizeof(err)) != 0) {
        lua_pushnil(L);
        lua_pushstring(L, err[0] ? err : "ADAPTER_FAIL");
        return 2;
    }
    lua_newtable(L);
    lua_pushstring(L, "apis_mapped");       lua_pushinteger(L, rep.apis_mapped);       lua_settable(L, -3);
    lua_pushstring(L, "loadstring_calls");  lua_pushinteger(L, rep.loadstring_calls);  lua_settable(L, -3);
    lua_pushstring(L, "require_calls");     lua_pushinteger(L, rep.require_calls);     lua_settable(L, -3);
    lua_pushstring(L, "getservice_calls");  lua_pushinteger(L, rep.getservice_calls);  lua_settable(L, -3);
    lua_pushstring(L, "uses_cframe");       lua_pushboolean(L, rep.uses_cframe);       lua_settable(L, -3);
    lua_pushstring(L, "uses_gui");          lua_pushboolean(L, rep.uses_gui);          lua_settable(L, -3);
    return 1;
}

void register_adapter(lua_State* L) {
    lua_getglobal(L, "hv1");
    if (!lua_istable(L, -1)) { lua_pop(L, 1); lua_newtable(L); lua_pushvalue(L, -1); lua_setglobal(L, "hv1"); }
    // hv1.run (adaptador+interceptor+flags) e hv1.load (chunk cru, alvo do loadstring)
    lua_pushcclosurek(L, l_hv1_run, "run", 0, NULL);
    lua_setfield(L, -2, "run");
    lua_pushcclosurek(L, l_hv1_load, "load", 0, NULL);
    lua_setfield(L, -2, "load");
    // hv1.adapter.*
    lua_newtable(L);
    RBX_REG(L, "analyze", l_hv1_analyze);
    lua_setfield(L, -2, "adapter");
    lua_pop(L, 1);
}

} // namespace rbx